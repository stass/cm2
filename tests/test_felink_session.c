/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * felink session tests against a scripted front end and a scripted
 * program on the control channel.
 *
 * Most cases write the frames a front end would send into one end of a
 * real socket pair, all at once (the machine only answers, so a script
 * can be written ahead when the stub machine's replies are known), then
 * serve the session on the other end with a funnel over the stub machine,
 * and read back what the machine sent on felink and on the control
 * channel. Every script shuts its writing side once written, BYE scripts
 * included, so every session reaches an end and no case can wait
 * forever, even one in which the machine reads on after BYE.
 *
 * A request the program sends while a frame is served comes from the
 * stub machine's operation hook, at the operation the case names. The
 * session and the control channel make their socket calls through the
 * world's stand-in (io_script_t), which a case scripts to make a send
 * short or failed, a wait fail, or the program move at an exact point of
 * the session's progress, and which logs what the program had received
 * when each frame began, so the order of a report and a reply, and where
 * a request lands while a reply or the rest of a frame is awaited, need
 * no timing. The case about a request in a wait between frames runs the
 * front end and the program on a thread of their own, which moves only on
 * what it can see of the session, the answers it has read; its reads
 * time out after
 * THREAD_TIMEOUT_S, and on any failure it shuts both channels, so the
 * session ends and the case fails instead of hanging.
 *
 * The launch every case uses: a window of two units at VME address
 * 0x800000 answering modifiers 0x39 and 0x3d, a quantum of 1 ms, the
 * 600MP's bus timer, no time reports, and posting as the fast-path set of
 * the run says. The peer's HELLO reports a sample front-end instruction
 * time of 64 ns, which the machine takes as it is.
 */

#include <sys/types.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/sha256.h>

#include "felink/control.h"
#include "felink/felink.h"
#include "felink/session.h"
#include "frontend/frontend.h"
#include "frontend/observer.h"
#include "frontend/port.h"
#include "frontend/recording.h"
#include "support/fe_stub.h"
#include "support/machine_drive.h"
#include "harness.h"
#include "platform/socket.h"

#define BASE		0x800000u
#define UNITS		2
#define AM_MASK		((UINT64_C(1) << 0x39) | (UINT64_C(1) << 0x3d))
#define QUANTUM_NS	1000000
#define START_NS	5000
#define INSTRUCTION_NS	64
#define BUS_TIMEOUT_NS	204800		/* a 600MP's VME bus timer */
#define FIFO_OFFSET	0x4000u
#define MAX_REPLIES	64
#define CONTROL_TEXT_MAX 8192
#define THREAD_TIMEOUT_S 20

/* The front end: its socket end and its next sequence number. */
typedef struct peer {
	int		fd;
	uint64_t	next_seq;
	uint64_t	bytes_sent;	/* by peer_send() and the case */
} peer_t;

/* What the program does on the control channel. */
typedef enum control_move {
	MOVE_SEND,		/* send a line */
	MOVE_CLOSE,		/* close its end */
	MOVE_STOP_SENDING	/* shut down its sending side, reading on */
} control_move_t;

/*
 * The program's move on the control channel from the stub machine's
 * operation hook, when the machine has performed at_operation operations.
 */
typedef struct control_action {
	bool		armed;
	uint64_t	at_operation;
	control_move_t	move;
	const char	*line;		/* MOVE_SEND's */
} control_action_t;

typedef struct world world_t;

/*
 * One scripted result of a send: a short send of at most bytes bytes, or
 * a failure with error.
 */
typedef struct io_step {
	size_t		bytes;		/* when error is 0 */
	int		error;
} io_step_t;

#define IO_STEPS_MAX	8
#define IO_FRAMES_MAX	MAX_REPLIES

/* A frame the machine began to send, and what the program had by then. */
typedef struct io_frame {
	uint64_t	seq;
	uint8_t		type;
	size_t		control_length;	/* of world_t.control_text */
} io_frame_t;

/*
 * The test's stand-in for the socket calls of the session and the
 * control channel (felink/io.h), which every case uses: each call goes to
 * the system unless the case's script changes it. A script can make
 * sends short or failed, from a given felink send on and from the first
 * control send on; fail the session's next wait for room on felink; act
 * at the start of each wait for room, of each wait that watches the
 * control channel, or of each wait without a time limit for input on
 * felink, the case's hooks; and log every frame the machine
 * begins to send with what the program had received by then, which the
 * stand-in takes from the channel at that moment. Every hook runs on the
 * session's own thread, at an exact point of its progress, so the cases
 * that use them need no timing.
 */
typedef struct io_script {
	io_step_t	felink_steps[IO_STEPS_MAX];
	size_t		felink_step_count;
	size_t		felink_step_next;
	uint64_t	felink_steps_from;	/* the felink send, from 1 */
	io_step_t	control_steps[IO_STEPS_MAX];
	size_t		control_step_count;
	size_t		control_step_next;
	int		room_wait_error;	/* 0: none */
	/* Waits for room on felink that report no room, from the first. */
	unsigned int	room_withheld;
	void		(*on_room_wait)(world_t *world);
	void		(*on_control_watched)(world_t *world);
	void		(*on_felink_input_wait)(world_t *world);
	bool		log_frames;
	/* What the calls saw. */
	uint64_t	felink_sends;
	uint64_t	felink_bytes_read;
	/* Waits of any kind that watched the channel after the run ended. */
	unsigned int	waits_watching_after_end;
	unsigned int	room_waits;
	unsigned int	room_waits_after_end;
	/* Of those, the waits that watched the control channel. */
	unsigned int	room_waits_watching_after_end;
	unsigned int	control_watched;
	size_t		frame_left;	/* bytes of the frame being sent */
	io_frame_t	frames[IO_FRAMES_MAX];
	size_t		frame_count;
} io_script_t;

/*
 * One session's world: the stub, the funnel, the felink socket ends, the
 * control channel's two ends (the machine's, which the session uses, and
 * the program's), the diagnostics file, what the program read, and the
 * stand-in for the socket calls.
 */
struct world {
	fe_stub_t		stub;
	fe_funnel_t		*funnel;
	felink_launch_t		launch;
	felink_outcome_t	outcome;
	felink_control_t	control;
	peer_t			peer;
	control_action_t	action;
	FILE			*diagnostics;
	int			cm2_fd;
	int			program_fd;
	size_t			control_length;
	char			control_text[CONTROL_TEXT_MAX];
	char			record_path[PATH_MAX];
	felink_io_t		io_calls;
	io_script_t		io;
};

/* What the machine sent back on felink, as bytes and decoded. */
typedef struct answers {
	uint8_t		bytes[MAX_REPLIES * FELINK_MAX_FRAME_BYTES];
	size_t		length;
	felink_frame_t	frames[MAX_REPLIES];
	size_t		count;
	bool		garbage;	/* bytes that are not a whole frame */
} answers_t;

static bool
posting_enabled(const test_context_t *context)
{
	return (cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_FE_POSTING));
}

static void	world_destroy(world_t *world);

/* The stub machine's operation hook: the program's scheduled action. */
static void
act_on_control(void *context, uint64_t operations)
{
	world_t *world = context;

	if (!world->action.armed || operations != world->action.at_operation)
		return;
	world->action.armed = false;
	switch (world->action.move) {
	case MOVE_SEND:
		(void)cm2_socket_send(world->program_fd, world->action.line,
		    strlen(world->action.line));
		return;
	case MOVE_CLOSE:
		(void)close(world->program_fd);
		world->program_fd = -1;
		return;
	case MOVE_STOP_SENDING:
		(void)shutdown(world->program_fd, SHUT_WR);
		return;
	}
}

/*
 * Take what the program has received on the control channel now, without
 * waiting, into the world's text.
 */
static void
program_take_control(world_t *world)
{
	ssize_t got;

	while (world->program_fd >= 0 &&
	    world->control_length + 1 < sizeof(world->control_text)) {
		got = recv(world->program_fd, world->control_text +
		    world->control_length, sizeof(world->control_text) - 1 -
		    world->control_length, MSG_DONTWAIT);
		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0)
			break;
		world->control_length += (size_t)got;
	}
	world->control_text[world->control_length] = '\0';
}

/*
 * The next scripted step of a send, if the script has one for it: a
 * failure (-1, errno set), or the send made short. Returns false when
 * the send goes to the system as it is.
 */
static bool
take_step(io_step_t *steps, size_t count, size_t *next, size_t *length,
    ssize_t *result)
{
	io_step_t step;

	if (*next == count)
		return (false);
	step = steps[(*next)++];
	if (step.error != 0) {
		errno = step.error;
		*result = -1;
		return (true);
	}
	if (step.bytes < *length)
		*length = step.bytes;
	return (false);
}

/* Log the frame bytes begin, when a frame begins there. */
static void
log_frame(world_t *world, const void *bytes, size_t length)
{
	io_script_t *io = &world->io;
	felink_header_t header;
	cm2_error_t error;

	if (io->frame_left != 0 || length < FELINK_HEADER_BYTES)
		return;
	cm2_error_clear(&error);
	if (felink_decode_header(bytes, &header, &error) != CM2_OK)
		return;
	io->frame_left = header.length;
	if (!io->log_frames || io->frame_count == IO_FRAMES_MAX)
		return;
	program_take_control(world);
	io->frames[io->frame_count++] = (io_frame_t){ .seq = header.seq,
	    .type = (uint8_t)header.type,
	    .control_length = world->control_length };
}

static ssize_t
world_send(void *context, int fd, const void *bytes, size_t length)
{
	world_t *world = context;
	io_script_t *io = &world->io;
	ssize_t sent;

	if (fd == world->control.fd) {
		if (take_step(io->control_steps, io->control_step_count,
		    &io->control_step_next, &length, &sent))
			return (sent);
		return (cm2_socket_send(fd, bytes, length));
	}
	io->felink_sends++;
	log_frame(world, bytes, length);
	if (io->felink_steps_from != 0 &&
	    io->felink_sends >= io->felink_steps_from &&
	    take_step(io->felink_steps, io->felink_step_count,
	    &io->felink_step_next, &length, &sent))
		return (sent);
	sent = cm2_socket_send(fd, bytes, length);
	if (sent > 0)
		io->frame_left -= (size_t)sent;
	return (sent);
}

static ssize_t
world_recv(void *context, int fd, void *bytes, size_t length)
{
	world_t *world = context;
	ssize_t got;

	got = read(fd, bytes, length);
	if (fd == world->cm2_fd && got > 0)
		world->io.felink_bytes_read += (uint64_t)got;
	return (got);
}

static int
world_poll(void *context, struct pollfd *fds, nfds_t count, int timeout_ms)
{
	world_t *world = context;
	io_script_t *io = &world->io;
	bool room_wait = false, watched = false, withhold;
	int ready;

	for (nfds_t i = 0; i < count; i++) {
		if (fds[i].fd == world->cm2_fd && (fds[i].events & POLLOUT))
			room_wait = true;
		if (fds[i].fd == world->cm2_fd && (fds[i].events & POLLIN) &&
		    timeout_ms < 0 && io->on_felink_input_wait != NULL)
			io->on_felink_input_wait(world);
		if (fds[i].fd == world->control.fd && fds[i].fd >= 0 &&
		    (fds[i].events & POLLIN)) {
			watched = true;
			io->control_watched++;
			if (io->on_control_watched != NULL)
				io->on_control_watched(world);
		}
	}
	if (watched && fe_ended(world->funnel) != NULL)
		io->waits_watching_after_end++;
	withhold = false;
	if (room_wait) {
		io->room_waits++;
		if (fe_ended(world->funnel) != NULL) {
			io->room_waits_after_end++;
			if (watched)
				io->room_waits_watching_after_end++;
		}
		if (io->room_wait_error != 0) {
			errno = io->room_wait_error;
			io->room_wait_error = 0;
			return (-1);
		}
		if (io->on_room_wait != NULL)
			io->on_room_wait(world);
		withhold = io->room_withheld > 0;
		if (withhold)
			io->room_withheld--;
	}
	ready = poll(fds, count, timeout_ms);
	if (ready <= 0 || !withhold)
		return (ready);
	for (nfds_t i = 0; i < count; i++) {
		if (fds[i].fd == world->cm2_fd && fds[i].revents != 0) {
			fds[i].revents = 0;
			ready--;
		}
	}
	return (ready);
}

/*
 * Build a world; on failure, nothing of it is left to destroy. The stub's
 * operation hook is the world's control action, armed by the case. The
 * session and the control channel make their socket calls through the
 * world's stand-in.
 */
static bool
world_create(test_context_t *context, world_t *world,
    const fe_stub_params_t *params, bool record)
{
	fe_stub_params_t stub_params = *params;
	cm2_error_t error;
	fe_port_t port;
	int fds[2];

	bzero(world, sizeof(*world));
	world->cm2_fd = -1;
	world->peer.fd = -1;
	world->control.fd = -1;
	world->program_fd = -1;
	world->launch.record_fd = -1;
	stub_params.on_operation = act_on_control;
	stub_params.hook_context = world;
	fe_stub_init(&world->stub, &stub_params);
	fe_stub_port(&world->stub, &port);
	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, fe_funnel_create(&port,
	    &world->funnel, &error), CM2_OK, &error))
		return (false);
	if (!TEST_REQUIRE_STATUS(context, cm2_socketpair_stream(fds, &error),
	    CM2_OK, &error)) {
		world_destroy(world);
		return (false);
	}
	world->cm2_fd = fds[0];
	world->peer.fd = fds[1];
	if (!TEST_REQUIRE_STATUS(context, cm2_socket_nonblocking(world->cm2_fd,
	    &error), CM2_OK, &error)) {
		world_destroy(world);
		return (false);
	}
	world->peer.next_seq = 1;
	if (!TEST_REQUIRE_STATUS(context, cm2_socketpair_stream(fds, &error),
	    CM2_OK, &error)) {
		world_destroy(world);
		return (false);
	}
	felink_control_open(&world->control, fds[0]);
	world->program_fd = fds[1];
	world->io_calls = (felink_io_t){ .recv = world_recv,
	    .send = world_send, .poll = world_poll, .context = world };
	world->control.io = &world->io_calls;
	world->diagnostics = tmpfile();
	if (!TEST_REQUIRE(context, world->diagnostics != NULL,
	    "no diagnostics file")) {
		world_destroy(world);
		return (false);
	}

	world->launch.control = &world->control;
	world->launch.diagnostics = world->diagnostics;
	world->launch.machine.am_mask = AM_MASK;
	world->launch.machine.quantum_ns = QUANTUM_NS;
	world->launch.machine.base = BASE;
	world->launch.machine.size = UNITS * FE_UNIT_BYTES;
	world->launch.bus_timeout_ns = BUS_TIMEOUT_NS;
	world->launch.posting = posting_enabled(context);
	if (!record)
		return (true);

	if (!test_write_temp_file(context, "", 0, world->record_path)) {
		world_destroy(world);
		return (false);
	}
	world->launch.record_fd = open(world->record_path, O_WRONLY | O_TRUNC);
	if (!TEST_REQUIRE(context, world->launch.record_fd >= 0,
	    "cannot open the recording")) {
		world_destroy(world);
		return (false);
	}
	return (true);
}

/*
 * Free what the world holds. The recording descriptor is the session's
 * once felink_serve() has been called, so it is not closed here.
 */
static void
world_destroy(world_t *world)
{
	fe_funnel_free(world->funnel);
	world->funnel = NULL;
	if (world->cm2_fd >= 0)
		(void)close(world->cm2_fd);
	if (world->peer.fd >= 0)
		(void)close(world->peer.fd);
	if (world->control.fd >= 0)
		(void)close(world->control.fd);
	if (world->program_fd >= 0)
		(void)close(world->program_fd);
	world->cm2_fd = -1;
	world->peer.fd = -1;
	world->control.fd = -1;
	world->program_fd = -1;
	if (world->diagnostics != NULL)
		(void)fclose(world->diagnostics);
	world->diagnostics = NULL;
	if (world->record_path[0] != '\0')
		(void)unlink(world->record_path);
	world->record_path[0] = '\0';
}

/* Have the program make move at operation n, sending line for MOVE_SEND. */
static void
arm_control(world_t *world, uint64_t at_operation, control_move_t move,
    const char *line)
{
	world->action = (control_action_t){ .armed = true,
	    .at_operation = at_operation, .move = move, .line = line };
}

/* The program sends line before the session starts. */
static void
program_send(world_t *world, const char *line)
{
	(void)cm2_socket_send(world->program_fd, line, strlen(line));
}

/* Send a frame with the peer's next sequence number. */
static void
peer_send(peer_t *peer, felink_frame_t *frame)
{
	uint8_t bytes[FELINK_MAX_FRAME_BYTES];
	size_t length;

	frame->seq = peer->next_seq++;
	length = felink_encode(frame, bytes);
	(void)cm2_socket_send(peer->fd, bytes, length);
	peer->bytes_sent += length;
}

static felink_frame_t
hello_frame(void)
{
	felink_frame_t frame;

	bzero(&frame, sizeof(frame));
	frame.type = FELINK_HELLO;
	frame.u.hello.major = 1;
	frame.u.hello.minor = 1;
	frame.u.hello.instruction_ns = INSTRUCTION_NS;
	frame.u.hello.am_mask = AM_MASK;
	frame.u.hello.base = BASE;
	frame.u.hello.size = UNITS * FE_UNIT_BYTES;
	frame.u.hello.bus_timeout_ns = BUS_TIMEOUT_NS;
	frame.u.hello.quantum_ns = QUANTUM_NS;
	frame.u.hello.start_ns = START_NS;
	memcpy(frame.u.hello.version, "QEMU test peer", 14);
	return (frame);
}

static void
send_hello(peer_t *peer)
{
	felink_frame_t frame = hello_frame();

	peer_send(peer, &frame);
}

static felink_frame_t
access_frame(fe_kind_t kind, uint64_t stamp_ns, uint32_t address,
    uint8_t width, uint32_t data, bool posted)
{
	felink_frame_t frame;

	bzero(&frame, sizeof(frame));
	frame.type = FELINK_ACCESS;
	frame.u.access.stamp_ns = stamp_ns;
	frame.u.access.kind = kind;
	frame.u.access.width = width;
	frame.u.access.address = address;
	frame.u.access.data = data;
	frame.u.access.posted = posted;
	if (kind == FE_READ || kind == FE_WRITE)
		frame.u.access.am = 0x3d;
	return (frame);
}

static void
send_access(peer_t *peer, fe_kind_t kind, uint64_t stamp_ns,
    uint32_t address, uint8_t width, uint32_t data, bool posted)
{
	felink_frame_t frame = access_frame(kind, stamp_ns, address, width,
	    data, posted);

	peer_send(peer, &frame);
}

static void
send_reset(peer_t *peer, uint64_t stamp_ns)
{
	send_access(peer, FE_RESET, stamp_ns, 0, 0, 0, false);
}

static void
send_iack(peer_t *peer, uint64_t stamp_ns, uint8_t level)
{
	felink_frame_t frame;

	bzero(&frame, sizeof(frame));
	frame.type = FELINK_ACCESS;
	frame.u.access.stamp_ns = stamp_ns;
	frame.u.access.kind = FE_IACK;
	frame.u.access.width = 1;
	frame.u.access.level = level;
	peer_send(peer, &frame);
}

static felink_frame_t
simple_frame(felink_type_t type, uint64_t time_ns, bool pausable)
{
	felink_frame_t frame;

	bzero(&frame, sizeof(frame));
	frame.type = type;
	switch (type) {
	case FELINK_YIELD:
		frame.u.yield.stamp_ns = time_ns;
		frame.u.yield.pausable = pausable;
		break;
	case FELINK_DETACH:
		frame.u.detach.stamp_ns = time_ns;
		frame.u.detach.reason = FELINK_DETACH_COMPLETION;
		break;
	case FELINK_BYE:
		frame.u.bye.final_ns = time_ns;
		break;
	case FELINK_HELLO:
	case FELINK_ACCESS:
	case FELINK_HELLO_REPLY:
	case FELINK_REPLY:
		break;
	}
	return (frame);
}

static void
send_simple(peer_t *peer, felink_type_t type, uint64_t time_ns,
    bool pausable)
{
	felink_frame_t frame = simple_frame(type, time_ns, pausable);

	peer_send(peer, &frame);
}

/* The script is complete: the machine reads end of file after it. */
static void
peer_done(peer_t *peer)
{
	(void)shutdown(peer->fd, SHUT_WR);
}

/* Run the session, then close the machine's felink end, as serve does. */
static bool
run_session(test_context_t *context, world_t *world)
{
	cm2_error_t error;

	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, felink_serve(world->cm2_fd,
	    world->funnel, &world->launch, &world->outcome, &error), CM2_OK,
	    &error))
		return (false);
	(void)close(world->cm2_fd);
	world->cm2_fd = -1;
	return (true);
}

/* Everything the machine sent on felink, as bytes and decoded. */
static void
collect_answers(world_t *world, answers_t *answers)
{
	const uint8_t *bytes = answers->bytes;
	felink_header_t header;
	size_t length, offset;
	cm2_error_t error;
	ssize_t got;

	bzero(answers, sizeof(*answers));
	length = 0;
	while (world->peer.fd >= 0 && length < sizeof(answers->bytes)) {
		got = read(world->peer.fd, answers->bytes + length,
		    sizeof(answers->bytes) - length);
		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0)
			break;
		length += (size_t)got;
	}
	answers->length = length;

	for (offset = 0; offset < length && answers->count < MAX_REPLIES;) {
		if (length - offset < FELINK_HEADER_BYTES ||
		    felink_decode_header(bytes + offset, &header, &error) !=
		    CM2_OK || length - offset < header.length ||
		    felink_decode(&header, bytes + offset, 1,
		    &answers->frames[answers->count], &error) != CM2_OK) {
			answers->garbage = true;
			break;
		}
		answers->count++;
		offset += header.length;
	}
}

/*
 * Close the machine's end of the control channel, as serve does once the
 * session is over, and add every line still unread to the program's.
 */
static void
collect_control(world_t *world)
{
	ssize_t got;

	if (world->control.fd >= 0)
		(void)close(world->control.fd);
	world->control.fd = -1;
	while (world->program_fd >= 0 &&
	    world->control_length + 1 < sizeof(world->control_text)) {
		got = read(world->program_fd, world->control_text +
		    world->control_length, sizeof(world->control_text) - 1 -
		    world->control_length);
		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0)
			break;
		world->control_length += (size_t)got;
	}
	world->control_text[world->control_length] = '\0';
}

/* Serve the session, then collect what the machine sent on both. */
static bool
serve(test_context_t *context, world_t *world, answers_t *answers)
{
	if (!run_session(context, world))
		return (false);
	collect_answers(world, answers);
	collect_control(world);
	return (true);
}

/* The session's diagnostics, NUL-terminated. */
static void
read_diagnostics(world_t *world, char *text, size_t size)
{
	size_t length;

	rewind(world->diagnostics);
	length = fread(text, 1, size - 1, world->diagnostics);
	text[length] = '\0';
}

/* Whether text holds line as one whole line of its own. */
static bool
has_line(const char *text, const char *line)
{
	size_t length = strlen(line);
	const char *at;

	for (at = text; (at = strstr(at, line)) != NULL; at++) {
		if ((at == text || at[-1] == '\n') && at[length] == '\n')
			return (true);
	}
	return (false);
}

/* Whether text holds a whole line that begins with prefix. */
static bool
has_line_starting(const char *text, const char *prefix)
{
	const char *at;

	for (at = text; (at = strstr(at, prefix)) != NULL; at++) {
		if ((at == text || at[-1] == '\n') && strchr(at, '\n') != NULL)
			return (true);
	}
	return (false);
}

/*
 * The program read one "ended" line, and it is "ended WORDS TEXT", TEXT
 * the free-text word of text, or none when text is NULL.
 */
static void
check_ended_line(test_context_t *context, const world_t *world,
    const char *words, const char *text)
{
	char line[FELINK_CONTROL_LINE_MAX], word[FELINK_CONTROL_WORD_MAX];
	const char *first;

	if (text != NULL)
		felink_control_escape(text, strlen(text), word);
	else
		(void)strlcpy(word, "none", sizeof(word));
	(void)snprintf(line, sizeof(line), "ended %s %s", words, word);
	TEST_CHECK(context, has_line(world->control_text, line),
	    "the program did not read \"%s\" in \"%s\"", line,
	    world->control_text);
	first = strstr(world->control_text, "ended ");
	TEST_CHECK(context, first != NULL &&
	    strstr(first + 1, "\nended ") == NULL,
	    "the program read other than one \"ended\" in \"%s\"",
	    world->control_text);
}

static const fe_end_info_t *
run_end(const world_t *world)
{
	return (fe_ended(world->funnel));
}

/*
 * The run ended for why, with the clock as clock_clean says. A session's
 * stream is a full-system one, so an end after HELLO began it selects the
 * disconnected image once unless the front end exited, and a session
 * that began no stream selects nothing.
 */
static void
check_end(test_context_t *context, const world_t *world, fe_end_t why,
    bool clock_clean)
{
	const fe_end_info_t *end = run_end(world);
	uint64_t selections = world->outcome.accepted && why != FE_END_EXIT ?
	    1 : 0;

	if (!TEST_REQUIRE(context, end != NULL, "the run did not end (%s)",
	    world->outcome.end.text))
		return;
	TEST_CHECK(context, end->why == why, "ended %s, expected %s: %s",
	    fe_end_name(end->why), fe_end_name(why),
	    world->outcome.end.text);
	TEST_CHECK(context, world->outcome.clock_clean == clock_clean,
	    "clock %s, expected %s: %s",
	    world->outcome.clock_clean ? "clean" : "unclean",
	    clock_clean ? "clean" : "unclean",
	    world->outcome.end.text);
	TEST_CHECK(context, world->stub.image_selections == selections,
	    "ended %s: the disconnected image was selected %llu times, "
	    "expected %llu", fe_end_name(end->why),
	    (unsigned long long)world->stub.image_selections,
	    (unsigned long long)selections);
}

/* Answer n is a REPLY with this status, answering sequence seq. */
static bool
check_reply(test_context_t *context, const answers_t *answers, size_t n,
    uint64_t seq, fe_status_t status)
{
	const felink_frame_t *frame = &answers->frames[n];

	if (!TEST_REQUIRE(context, n < answers->count,
	    "only %zu answers, expected at least %zu", answers->count, n + 1))
		return (false);
	return (TEST_REQUIRE(context, frame->type == FELINK_REPLY &&
	    frame->seq == seq && frame->u.reply.status == status,
	    "answer %zu: %s seq %llu status %s, expected REPLY seq %llu %s",
	    n, felink_type_name((uint8_t)frame->type),
	    (unsigned long long)frame->seq,
	    fe_status_name(frame->u.reply.status), (unsigned long long)seq,
	    fe_status_name(status)));
}

/*
 * Read the recording back: its header and its records. A recording
 * shorter than its header fails the test, leaving *header zeroed.
 */
static size_t
read_records(test_context_t *context, const world_t *world,
    fe_record_header_t *header, fe_record_t *records, size_t max)
{
	uint8_t header_bytes[FE_RECORD_HEADER_BYTES], bytes[FE_RECORD_BYTES];
	cm2_error_t error;
	ssize_t header_read;
	size_t count;
	int fd;

	bzero(header, sizeof(*header));
	fd = open(world->record_path, O_RDONLY);
	if (!TEST_REQUIRE(context, fd >= 0, "cannot reopen the recording"))
		return (0);
	count = 0;
	cm2_error_clear(&error);
	header_read = read(fd, header_bytes, sizeof(header_bytes));
	if (TEST_REQUIRE(context, header_read == (ssize_t)sizeof(header_bytes),
	    "the recording's header: read %zd of %zu bytes", header_read,
	    sizeof(header_bytes)) && TEST_REQUIRE_STATUS(context,
	    fe_record_header_decode(header_bytes, header, NULL, &error), CM2_OK,
	    &error)) {
		while (count < max && read(fd, bytes, sizeof(bytes)) ==
		    (ssize_t)sizeof(bytes) && fe_record_decode(bytes,
		    &records[count], &error) == CM2_OK)
			count++;
	}
	(void)close(fd);
	return (count);
}

static void
test_hello_is_accepted_with_the_image(test_context_t *context)
{
	const fe_image_t *image;
	const felink_hello_reply_t *reply;
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	params.credit = 8;
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_simple(&world.peer, FELINK_BYE, START_NS, false);
	peer_done(&world.peer);
	if (!serve(context, &world, &answers) ||
	    !TEST_REQUIRE(context, answers.count == 2 &&
	    answers.frames[0].type == FELINK_HELLO_REPLY,
	    "%zu answers", answers.count)) {
		world_destroy(&world);
		return;
	}

	reply = &answers.frames[0].u.hello_reply;
	image = fe_disconnected_image(world.funnel);
	TEST_CHECK(context, answers.frames[0].seq == 1 &&
	    reply->status == FELINK_ACCEPTED && reply->major == 1 &&
	    reply->minor == 1, "HELLO_REPLY status %u minor %u",
	    (unsigned int)reply->status, reply->minor);
	TEST_CHECK(context, memcmp(&reply->image, image,
	    sizeof(*image)) == 0 && reply->image.count == 2 &&
	    reply->image.entries[0].value == 0xf0200000,
	    "HELLO_REPLY does not carry the disconnected image");
	if (posting_enabled(context)) {
		TEST_CHECK(context, reply->window_count == UNITS &&
		    reply->windows[0].base == BASE + FIFO_OFFSET &&
		    reply->windows[1].base == BASE + FE_UNIT_BYTES +
		    FIFO_OFFSET && reply->windows[1].size == 0x400 &&
		    reply->credit == 8, "posting windows %u, credit %u",
		    reply->window_count, reply->credit);
	} else {
		TEST_CHECK(context, reply->window_count == 0 &&
		    reply->credit == 0, "posting off: windows %u, credit %u",
		    reply->window_count, reply->credit);
	}
	TEST_CHECK(context, world.outcome.accepted &&
	    world.outcome.have_final && world.outcome.final_ns == START_NS,
	    "outcome after BYE");
	check_end(context, &world, FE_END_EXIT, true);
	/* The front end's exit has no text, and no store digest was given. */
	check_ended_line(context, &world, "exit none none", NULL);
	TEST_CHECK(context, strcmp(world.control_text,
	    "ended exit none none none\n") == 0,
	    "the session wrote more than \"ended\": \"%s\"",
	    world.control_text);
	world_destroy(&world);
}

/*
 * The first frame after HELLO is served whatever it is: the stream
 * began at HELLO, and a front end need not start with a RESET.
 */
static void
test_first_frame_after_hello_is_served(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_access(&world.peer, FE_WRITE, START_NS, BASE, 4, 0x01020304,
	    false);
	send_simple(&world.peer, FELINK_BYE, START_NS, false);
	peer_done(&world.peer);
	if (serve(context, &world, &answers))
		(void)check_reply(context, &answers, 1, 2, FE_OK);
	check_end(context, &world, FE_END_EXIT, true);
	TEST_CHECK(context, world.stub.operations == 1 &&
	    world.stub.words[0][0] == 0x01020304, "the WRITE did not reach "
	    "the machine");
	world_destroy(&world);
}

/* The lower minor wins; under minor 0 there is no posting at all. */
static void
test_minor_is_negotiated(test_context_t *context)
{
	const uint16_t minors[] = { 0, 1, 7 };
	fe_stub_params_t params;
	felink_frame_t hello;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	params.credit = 8;
	for (size_t i = 0; i < CM2_NITEMS(minors); i++) {
		if (!world_create(context, &world, &params, false))
			return;
		world.launch.posting = true;
		hello = hello_frame();
		hello.u.hello.minor = minors[i];
		peer_send(&world.peer, &hello);
		peer_done(&world.peer);
		if (serve(context, &world, &answers) && TEST_REQUIRE(context,
		    answers.count == 1, "%zu answers", answers.count)) {
			const felink_hello_reply_t *reply =
			    &answers.frames[0].u.hello_reply;
			uint16_t expected = minors[i] < 1 ? minors[i] : 1;

			TEST_CHECK(context, reply->minor == expected &&
			    world.outcome.minor == expected,
			    "front end minor %u: negotiated %u", minors[i],
			    reply->minor);
			TEST_CHECK(context, expected == 1 ||
			    (reply->window_count == 0 && reply->credit == 0),
			    "posting under minor 0");
		}
		world_destroy(&world);
	}
}

/* Each refusal's change to an accepted HELLO. */
static void
other_major(felink_hello_t *hello)
{
	hello->major = 2;
}

/* The major is refused before any other field is read. */
static void
other_major_and_flags(felink_hello_t *hello)
{
	hello->major = 2;
	hello->flags = FELINK_FLAG_RESUME;
}

/*
 * Another major whose client speaks minor 0 of it: the refusal still
 * names the machine's highest minor, 1, under its major, 1.
 */
static void
other_major_minor_0(felink_hello_t *hello)
{
	hello->major = 2;
	hello->minor = 0;
}

/* A refused value under minor 0: the refusal names the lower minor, 0. */
static void
other_am_mask_minor_0(felink_hello_t *hello)
{
	hello->minor = 0;
	hello->am_mask |= UINT64_C(1) << 0x09;
}

/* Without -r, RESUME is a flag the machine does not expect. */
static void
resume_flag(felink_hello_t *hello)
{
	hello->flags = FELINK_FLAG_RESUME;
}

/* A mode the machine does not implement. */
static void
mode_flag(felink_hello_t *hello)
{
	hello->flags = 0x10;
}

static void
other_am_mask(felink_hello_t *hello)
{
	hello->am_mask |= UINT64_C(1) << 0x09;
}

static void
other_base(felink_hello_t *hello)
{
	hello->base += FE_UNIT_BYTES;
}

static void
other_size(felink_hello_t *hello)
{
	hello->size -= FE_UNIT_BYTES;
}

static void
other_quantum(felink_hello_t *hello)
{
	hello->quantum_ns++;
}

static void
other_bus_timer(felink_hello_t *hello)
{
	hello->bus_timeout_ns--;
}

/* Two differences: the refusal names the lower offset, 24. */
static void
other_am_mask_and_base(felink_hello_t *hello)
{
	other_am_mask(hello);
	other_base(hello);
}

/* Two differences: the refusal names the lower offset, 40. */
static void
other_quantum_and_bus_timer(felink_hello_t *hello)
{
	other_quantum(hello);
	other_bus_timer(hello);
}

/* Two differences: the refusal names the lower offset, 5. */
static void
resume_flag_and_am_mask(felink_hello_t *hello)
{
	resume_flag(hello);
	other_am_mask(hello);
}

/*
 * A HELLO of another major is refused with status 1. One that differs
 * from the machine otherwise is refused with status 2 and the offset of
 * the first field, in offset order, that differs, flags included, and
 * nothing after the field. Either way the session ends without a stream,
 * and "ended" says not-begun with the field and both values.
 */
static void
test_hello_refusals(test_context_t *context)
{
	const struct {
		const char		*name;
		felink_hello_status_t	 status;
		felink_hello_field_t	 field;
		void			(*change)(felink_hello_t *);
		const char		*text;
	} cases[] = {
		{ "major", FELINK_REFUSED_MAJOR, FELINK_FIELD_NONE,
		    other_major, "HELLO refused with status 1: major: front "
		    "end 2, machine 1" },
		{ "major and flags", FELINK_REFUSED_MAJOR, FELINK_FIELD_NONE,
		    other_major_and_flags, "HELLO refused with status 1: "
		    "major: front end 2, machine 1" },
		{ "major, minor 0", FELINK_REFUSED_MAJOR, FELINK_FIELD_NONE,
		    other_major_minor_0, "HELLO refused with status 1: "
		    "major: front end 2, machine 1" },
		{ "am mask, minor 0", FELINK_REFUSED_FIELD,
		    FELINK_FIELD_AM_MASK, other_am_mask_minor_0,
		    "HELLO refused with status 2, field 24: am_mask: front end "
		    "0x2200000000000200, machine 0x2200000000000000" },
		{ "RESUME", FELINK_REFUSED_FIELD, FELINK_FIELD_FLAGS,
		    resume_flag, "HELLO refused with status 2, field 5: "
		    "flags: front end 0x08, machine 0x00" },
		{ "a mode", FELINK_REFUSED_FIELD, FELINK_FIELD_FLAGS,
		    mode_flag, "HELLO refused with status 2, field 5: "
		    "flags: front end 0x10, machine 0x00" },
		{ "am mask", FELINK_REFUSED_FIELD, FELINK_FIELD_AM_MASK,
		    other_am_mask, "HELLO refused with status 2, field 24: "
		    "am_mask: front end 0x2200000000000200, machine "
		    "0x2200000000000000" },
		{ "base", FELINK_REFUSED_FIELD, FELINK_FIELD_BASE, other_base,
		    "HELLO refused with status 2, field 32: base: front end "
		    "8454144, machine 8388608" },
		{ "size", FELINK_REFUSED_FIELD, FELINK_FIELD_SIZE, other_size,
		    "HELLO refused with status 2, field 36: size: front end "
		    "65536, machine 131072" },
		{ "bus timer", FELINK_REFUSED_FIELD, FELINK_FIELD_BUS_TIMEOUT,
		    other_bus_timer, "HELLO refused with status 2, field 40: "
		    "bus_timeout_ns: front end 204799, -E 204800" },
		{ "quantum", FELINK_REFUSED_FIELD, FELINK_FIELD_QUANTUM,
		    other_quantum, "HELLO refused with status 2, field 48: "
		    "quantum_ns: front end 1000001, machine 1000000" },
		{ "RESUME and am mask", FELINK_REFUSED_FIELD,
		    FELINK_FIELD_FLAGS, resume_flag_and_am_mask,
		    "HELLO refused with status 2, field 5: flags: front end "
		    "0x08, machine 0x00" },
		{ "am mask and base", FELINK_REFUSED_FIELD,
		    FELINK_FIELD_AM_MASK, other_am_mask_and_base,
		    "HELLO refused with status 2, field 24: am_mask: front end "
		    "0x2200000000000200, machine 0x2200000000000000" },
		{ "quantum and bus timer", FELINK_REFUSED_FIELD,
		    FELINK_FIELD_BUS_TIMEOUT, other_quantum_and_bus_timer,
		    "HELLO refused with status 2, field 40: bus_timeout_ns: "
		    "front end 204799, -E 204800" },
	};
	const felink_hello_reply_t *reply;
	fe_stub_params_t params;
	felink_frame_t hello;
	answers_t answers;
	uint16_t expected_minor;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		if (!world_create(context, &world, &params, false))
			return;
		hello = hello_frame();
		cases[i].change(&hello.u.hello);
		peer_send(&world.peer, &hello);
		peer_done(&world.peer);
		if (serve(context, &world, &answers) && TEST_REQUIRE(context,
		    answers.count == 1 && !answers.garbage, "%s: %zu answers",
		    cases[i].name, answers.count)) {
			reply = &answers.frames[0].u.hello_reply;
			TEST_CHECK(context, reply->status == cases[i].status &&
			    reply->field == cases[i].field &&
			    world.outcome.refused &&
			    world.outcome.refusal == cases[i].status &&
			    world.outcome.refused_field == cases[i].field,
			    "%s: status %u field %u, expected %u and %u",
			    cases[i].name, (unsigned int)reply->status,
			    (unsigned int)reply->field,
			    (unsigned int)cases[i].status,
			    (unsigned int)cases[i].field);
			/*
			 * Status 1 names the machine's highest minor, status
			 * 2 the lower of the two (cm2-qemu
			 * docs/interop/vme-remote.rst, HELLO_REPLY). The codec has checked that the rest
			 * is zero.
			 */
			if (cases[i].status == FELINK_REFUSED_MAJOR ||
			    hello.u.hello.minor >= FELINK_MINOR)
				expected_minor = FELINK_MINOR;
			else
				expected_minor = hello.u.hello.minor;
			TEST_CHECK(context, reply->major == 1 &&
			    reply->minor == expected_minor,
			    "%s: major %u minor %u, expected 1 and %u",
			    cases[i].name, reply->major, reply->minor,
			    expected_minor);
			TEST_CHECK(context, reply->irq_levels == 0 &&
			    reply->window_count == 0 && reply->credit == 0 &&
			    reply->image.count == 0 &&
			    reply->image.default_value == 0,
			    "%s: a refusal carries more than its field",
			    cases[i].name);
		}
		TEST_CHECK(context, !world.outcome.accepted,
		    "%s: a refused session began a stream", cases[i].name);
		check_ended_line(context, &world, "not-begun none none",
		    cases[i].text);
		world_destroy(&world);
	}
}

/*
 * Any instruction time is accepted: 0, which a front end that counts no
 * instructions says, the powers of two QEMU's instruction counting runs
 * at, from 1 to 1,024 ns, and values QEMU never sends, 3 and 2^32 - 1.
 * The machine computes nothing from it, and the stream that fe_begin()
 * gets holds it as HELLO sent it; the recording's header, which the
 * funnel writes from that stream, shows it.
 */
static void
test_any_instruction_time_is_accepted(test_context_t *context)
{
	static const uint32_t instruction_times_ns[] = {
		0, 1, 16, 64, 1024, 3, UINT32_MAX
	};
	fe_record_header_t header;
	fe_record_ident_t ident;
	fe_record_t records[4];
	fe_stub_params_t params;
	felink_frame_t hello;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	machine_drive_config_ident(&ident);
	for (size_t i = 0; i < CM2_NITEMS(instruction_times_ns); i++) {
		uint32_t instruction_ns = instruction_times_ns[i];

		if (!world_create(context, &world, &params, true))
			return;
		world.launch.record_ident = &ident;
		hello = hello_frame();
		hello.u.hello.instruction_ns = instruction_ns;
		peer_send(&world.peer, &hello);
		send_simple(&world.peer, FELINK_BYE, START_NS, false);
		peer_done(&world.peer);
		if (serve(context, &world, &answers) && TEST_REQUIRE(context,
		    answers.count == 1, "%" PRIu32 " ns: %zu answers",
		    instruction_ns, answers.count))
			TEST_CHECK(context,
			    answers.frames[0].u.hello_reply.status ==
			    FELINK_ACCEPTED, "instruction_ns %" PRIu32 " was "
			    "refused: %s", instruction_ns,
			    world.outcome.end.text);
		check_end(context, &world, FE_END_EXIT, true);
		(void)read_records(context, &world, &header, records,
		    CM2_NITEMS(records));
		TEST_CHECK(context, header.stream.instruction_ns ==
		    instruction_ns, "HELLO's %" PRIu32 " ns, the recording's "
		    "header %" PRIu32 " ns", instruction_ns,
		    header.stream.instruction_ns);
		world_destroy(&world);
	}
}

/* The first frame must be HELLO, and HELLO comes once. */
static void
test_hello_first_and_once(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	send_reset(&world.peer, START_NS);
	peer_done(&world.peer);
	if (serve(context, &world, &answers))
		TEST_CHECK(context, answers.count == 0 && !answers.garbage,
		    "a session that began without HELLO answered");
	check_end(context, &world, FE_END_PROTOCOL_ERROR, false);
	TEST_CHECK(context, !world.outcome.accepted, "accepted without HELLO");
	world_destroy(&world);

	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_hello(&world.peer);
	send_simple(&world.peer, FELINK_BYE, START_NS, false);
	peer_done(&world.peer);
	if (serve(context, &world, &answers)) {
		TEST_CHECK(context, answers.count == 2,
		    "a second HELLO was answered: %zu answers", answers.count);
		(void)check_reply(context, &answers, 1, 2, FE_OK);
	}
	check_end(context, &world, FE_END_PROTOCOL_ERROR, false);
	check_ended_line(context, &world, "protocol-error none none",
	    "frame 3: a HELLO frame while serving");
	world_destroy(&world);
}

/*
 * A read or write reaches unit (a - base) / 64 KB at offset
 * (a - base) % 64 KB: the window's first byte, both sides of the unit
 * boundary and its last halfword. The stub keeps one word per 1 KB, so a
 * write shows where it landed.
 */
static void
test_translation(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	world_t world;
	uint64_t t = START_NS;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, t);
	send_access(&world.peer, FE_WRITE, t, BASE, 4, 0x01010101, false);
	send_access(&world.peer, FE_WRITE, t, BASE + 0xfffc, 4, 0x02020202,
	    false);
	send_access(&world.peer, FE_WRITE, t, BASE + 0x10000, 4, 0x03030303,
	    false);
	send_access(&world.peer, FE_WRITE, t, BASE + 0x1fffe, 2, 0x0404,
	    false);
	send_access(&world.peer, FE_READ, t, BASE + 0x1fffc, 4, 0, false);
	send_simple(&world.peer, FELINK_BYE, t, false);
	peer_done(&world.peer);
	if (serve(context, &world, &answers) &&
	    check_reply(context, &answers, 6, 7, FE_OK)) {
		TEST_CHECK(context, world.stub.words[0][0] == 0x01010101 &&
		    world.stub.words[0][63] == 0x02020202 &&
		    world.stub.words[1][0] == 0x03030303 &&
		    answers.frames[6].u.reply.data == 0x00000404,
		    "translated writes landed at %08x %08x %08x, read %08x",
		    world.stub.words[0][0], world.stub.words[0][63],
		    world.stub.words[1][0], answers.frames[6].u.reply.data);
	}
	check_end(context, &world, FE_END_EXIT, true);
	world_destroy(&world);
}

/* Each frame that breaks a session rule closes the channel unanswered. */
static void
test_window_and_modifier_rules(test_context_t *context)
{
	const struct {
		const char	*name;
		uint32_t	 address;
		uint8_t		 width;
		uint8_t		 am;
		uint8_t		 level;		/* nonzero: an IACK */
	} cases[] = {
		{ "below the window", BASE - 4, 4, 0x3d, 0 },
		{ "past the window", BASE + UNITS * FE_UNIT_BYTES, 4, 0x3d, 0 },
		{ "a modifier outside the mask", BASE, 4, 0x09, 0 },
		{ "IACK level 0", 0, 1, 0, 0xff },
		{ "IACK level 8", 0, 1, 0, 8 },
	};
	fe_stub_params_t params;
	felink_frame_t frame;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		if (!world_create(context, &world, &params, false))
			return;
		send_hello(&world.peer);
		send_reset(&world.peer, START_NS);
		bzero(&frame, sizeof(frame));
		frame.type = FELINK_ACCESS;
		frame.u.access.stamp_ns = START_NS;
		if (cases[i].level != 0) {
			frame.u.access.kind = FE_IACK;
			frame.u.access.level = cases[i].level == 0xff ? 0 :
			    cases[i].level;
		} else {
			frame.u.access.kind = FE_READ;
			frame.u.access.am = cases[i].am;
			frame.u.access.address = cases[i].address;
		}
		frame.u.access.width = cases[i].width;
		peer_send(&world.peer, &frame);
		send_simple(&world.peer, FELINK_BYE, START_NS, false);
		peer_done(&world.peer);
		if (serve(context, &world, &answers))
			TEST_CHECK(context, answers.count == 2,
			    "%s: %zu answers", cases[i].name, answers.count);
		check_end(context, &world, FE_END_PROTOCOL_ERROR, false);
		TEST_CHECK(context, world.stub.operations == 1,
		    "%s reached the machine", cases[i].name);
		world_destroy(&world);
	}
}

static void
test_sequence_gap_closes(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	world.peer.next_seq++;			/* skip 2 */
	send_reset(&world.peer, START_NS);
	peer_done(&world.peer);
	if (serve(context, &world, &answers))
		TEST_CHECK(context, answers.count == 1,
		    "a frame after a gap was answered");
	check_end(context, &world, FE_END_PROTOCOL_ERROR, false);
	TEST_CHECK(context, strstr(world.outcome.end.text,
	    "sequence number 3, expected 2") != NULL, "diagnostic \"%s\"",
	    world.outcome.end.text);
	world_destroy(&world);
}

/* A malformed frame mid-session: no reply, the channel shut at once. */
static void
test_malformed_frame_closes_at_once(test_context_t *context)
{
	const uint8_t garbage[FELINK_YIELD_BYTES] = { 'V', 'M', 'E', 'X' };
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	(void)cm2_socket_send(world.peer.fd, garbage, sizeof(garbage));
	send_simple(&world.peer, FELINK_BYE, START_NS, false);
	peer_done(&world.peer);
	if (serve(context, &world, &answers)) {
		TEST_CHECK(context, answers.count == 2 && !answers.garbage,
		    "%zu answers to a stream with a malformed frame",
		    answers.count);
	}
	check_end(context, &world, FE_END_PROTOCOL_ERROR, false);
	TEST_CHECK(context, !world.outcome.have_final,
	    "the session read on after a malformed frame");
	world_destroy(&world);
}

/*
 * After a modeled stop the first frame that awaits a reply gets
 * DISCONNECT; posted writes before it are dropped and not recorded; BYE
 * then ends the session with a clean clock. Here the stop is the posting
 * stop of a refused posted write. The recording's header names the
 * full-system route, the session's.
 */
static void
test_stop_then_disconnect_then_bye(test_context_t *context)
{
	fe_record_header_t header;
	fe_record_ident_t ident;
	fe_record_t records[8];
	fe_stub_params_t params;
	answers_t answers;
	world_t world;
	size_t count;

	if (!posting_enabled(context))
		return;
	fe_stub_default_params(&params, UNITS);
	params.credit = 3;
	params.accept_posts = false;
	if (!world_create(context, &world, &params, true))
		return;
	machine_drive_config_ident(&ident);
	world.launch.record_ident = &ident;

	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_access(&world.peer, FE_WRITE, START_NS + 10, BASE + FIFO_OFFSET,
	    4, 1, true);
	send_access(&world.peer, FE_WRITE, START_NS + 20, BASE + FIFO_OFFSET,
	    4, 2, true);
	send_access(&world.peer, FE_WRITE, START_NS + 30, BASE + FIFO_OFFSET,
	    4, 3, true);
	send_access(&world.peer, FE_READ, START_NS + 40, BASE, 4, 0, false);
	send_simple(&world.peer, FELINK_BYE, START_NS + 999999999, false);
	peer_done(&world.peer);
	if (serve(context, &world, &answers) &&
	    TEST_REQUIRE(context, answers.count == 3, "%zu answers",
	    answers.count))
		(void)check_reply(context, &answers, 2, 6, FE_DISCONNECT);
	check_end(context, &world, FE_END_STOP, true);
	TEST_CHECK(context, run_end(&world)->stop_code == FE_STOP_POSTING,
	    "stop code 0x%x", run_end(&world)->stop_code);

	count = read_records(context, &world, &header, records,
	    CM2_NITEMS(records));
	TEST_CHECK(context, count == 4 &&
	    records[2].type == FE_RECORD_ACCESS &&
	    records[2].u.access.posted && records[3].type == FE_RECORD_END,
	    "%zu records: the dropped writes were recorded", count);
	TEST_CHECK(context, header.stream.route == FE_ROUTE_FULL_SYSTEM,
	    "the session's recording names route %d",
	    (int)header.stream.route);
	world_destroy(&world);
}

/*
 * After a stop, posted writes up to the credit QEMU last received are
 * dropped, and one more closes the channel.
 */
static void
test_posted_writes_beyond_credit_after_stop(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	if (!posting_enabled(context))
		return;
	fe_stub_default_params(&params, UNITS);
	params.credit = 2;
	params.stop_at_ns = START_NS + 100;
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_access(&world.peer, FE_WRITE, START_NS + 100, BASE + FIFO_OFFSET,
	    4, 1, true);		/* stops: the machine is at its stop */
	send_access(&world.peer, FE_WRITE, START_NS + 110, BASE + FIFO_OFFSET,
	    4, 2, true);		/* dropped: the last credit */
	send_access(&world.peer, FE_WRITE, START_NS + 120, BASE + FIFO_OFFSET,
	    4, 3, true);		/* one beyond: closes */
	send_access(&world.peer, FE_READ, START_NS + 130, BASE, 4, 0, false);
	peer_done(&world.peer);
	if (serve(context, &world, &answers))
		TEST_CHECK(context, answers.count == 2, "%zu answers",
		    answers.count);
	check_end(context, &world, FE_END_STOP, false);
	TEST_CHECK(context, strstr(world.outcome.end.text,
	    "stop") != NULL, "the first end noted is \"%s\"",
	    world.outcome.end.text);
	world_destroy(&world);
}

/* QEMU detaching while cm2 lives: END DETACHED, and BYE sets the clock. */
static void
test_detach_then_bye(test_context_t *context)
{
	char expected[CM2_ERROR_MESSAGE_MAX];
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	/*
	 * DETACH carries the stamp of the request whose reply QEMU rejects
	 * (vme-remote.rst, DETACH): here the reset's.
	 */
	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS + 50);
	send_simple(&world.peer, FELINK_DETACH, START_NS + 50, false);
	send_simple(&world.peer, FELINK_BYE, START_NS + 999999999999, false);
	peer_done(&world.peer);
	(void)serve(context, &world, &answers);
	check_end(context, &world, FE_END_DETACHED, true);
	TEST_CHECK(context, run_end(&world) != NULL &&
	    run_end(&world)->time_ns == START_NS + 50, "END's time");
	world_destroy(&world);

	/* QEMU's clock was at the DETACH's stamp: a BYE before it spoils it. */
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS + 50);
	send_simple(&world.peer, FELINK_DETACH, START_NS + 50, false);
	send_simple(&world.peer, FELINK_BYE, START_NS + 40, false);
	peer_done(&world.peer);
	(void)serve(context, &world, &answers);
	check_end(context, &world, FE_END_DETACHED, false);
	world_destroy(&world);

	/*
	 * A DETACH stamped other than the rejected request is a breach and
	 * spoils the clock, even within the bounds that held before the
	 * reply.
	 */
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_simple(&world.peer, FELINK_DETACH, START_NS + 50, false);
	send_simple(&world.peer, FELINK_BYE, START_NS + 999999999999, false);
	peer_done(&world.peer);
	(void)serve(context, &world, &answers);
	check_end(context, &world, FE_END_PROTOCOL_ERROR, false);
	(void)snprintf(expected, sizeof(expected), "not %llu ns, the stamp "
	    "of the request", (unsigned long long)START_NS);
	TEST_CHECK(context, strstr(world.outcome.end.text, expected) != NULL,
	    "the end noted is \"%s\"", world.outcome.end.text);
	world_destroy(&world);

	/*
	 * The latest reply is the one a DETACH rejects: after the reset's
	 * reply, a yield's closes the reset's window and opens its own.
	 */
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_simple(&world.peer, FELINK_YIELD, START_NS + QUANTUM_NS, false);
	send_simple(&world.peer, FELINK_DETACH, START_NS, false);
	send_simple(&world.peer, FELINK_BYE, START_NS + 999999999999, false);
	peer_done(&world.peer);
	(void)serve(context, &world, &answers);
	check_end(context, &world, FE_END_PROTOCOL_ERROR, false);
	world_destroy(&world);

	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_simple(&world.peer, FELINK_YIELD, START_NS + QUANTUM_NS, false);
	send_simple(&world.peer, FELINK_DETACH, START_NS + QUANTUM_NS, false);
	send_simple(&world.peer, FELINK_BYE, START_NS + QUANTUM_NS, false);
	peer_done(&world.peer);
	(void)serve(context, &world, &answers);
	check_end(context, &world, FE_END_DETACHED, true);
	TEST_CHECK(context, run_end(&world) != NULL &&
	    run_end(&world)->time_ns == START_NS + QUANTUM_NS,
	    "END's time after a rejected yield");
	world_destroy(&world);

	/* A DETACH outside the bounds before the reply is a breach too. */
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_simple(&world.peer, FELINK_DETACH, START_NS + QUANTUM_NS + 1,
	    false);
	send_simple(&world.peer, FELINK_BYE, START_NS + QUANTUM_NS + 1,
	    false);
	peer_done(&world.peer);
	(void)serve(context, &world, &answers);
	check_end(context, &world, FE_END_PROTOCOL_ERROR, false);
	world_destroy(&world);

	/* With no reply yet, there is none to reject: HELLO has no stamp. */
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_simple(&world.peer, FELINK_DETACH, START_NS, false);
	send_simple(&world.peer, FELINK_BYE, START_NS + 999999999999, false);
	peer_done(&world.peer);
	(void)serve(context, &world, &answers);
	check_end(context, &world, FE_END_PROTOCOL_ERROR, false);
	world_destroy(&world);

	/*
	 * A frame after a reply says QEMU accepted it, a posted write's
	 * included: a DETACH at the reset's stamp after a write posted
	 * later is a breach, and the BYE that follows is not clean.
	 */
	if (posting_enabled(context)) {
		params.credit = 2;
		params.accept_posts = true;
		if (!world_create(context, &world, &params, false))
			return;
		send_hello(&world.peer);
		send_reset(&world.peer, START_NS);
		send_access(&world.peer, FE_WRITE, START_NS + 1000,
		    BASE + FIFO_OFFSET, 4, 1, true);
		send_simple(&world.peer, FELINK_DETACH, START_NS, false);
		send_simple(&world.peer, FELINK_BYE, START_NS + 2000, false);
		peer_done(&world.peer);
		(void)serve(context, &world, &answers);
		check_end(context, &world, FE_END_PROTOCOL_ERROR, false);
		TEST_CHECK(context, strstr(world.outcome.end.text,
		    "does not directly follow a REPLY") != NULL,
		    "the end noted is \"%s\"", world.outcome.end.text);
		world_destroy(&world);
		fe_stub_default_params(&params, UNITS);
	}

	/*
	 * QEMU rejects the reply to a read that stalled 1,000 ns, so its
	 * clock and its last completion leave that reply out: it detaches at
	 * the read's stamp, before the rejected completion, and says BYE
	 * there too. Both keep the bounds as they stood before that reply.
	 */
	params.stall_window = 0;
	params.stall_ns = 1000;
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_access(&world.peer, FE_READ, START_NS + 10, BASE, 4, 0, false);
	send_simple(&world.peer, FELINK_DETACH, START_NS + 10, false);
	send_simple(&world.peer, FELINK_BYE, START_NS + 10, false);
	peer_done(&world.peer);
	(void)serve(context, &world, &answers);
	check_end(context, &world, FE_END_DETACHED, true);
	world_destroy(&world);
}

static void
test_end_of_file_is_lost(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	peer_done(&world.peer);
	(void)serve(context, &world, &answers);
	check_end(context, &world, FE_END_LOST, false);
	world_destroy(&world);

	/* End of file inside a frame is the same. */
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	(void)cm2_socket_send(world.peer.fd, "VMER", 4);
	peer_done(&world.peer);
	(void)serve(context, &world, &answers);
	check_end(context, &world, FE_END_LOST, false);
	world_destroy(&world);
}

/*
 * A reply that cannot be sent, the front end having closed its end with
 * frames it sent still unread, loses felink at once: the run ends LOST
 * with the send's error as its text, and no later frame is served.
 */
static void
test_a_failed_send_loses_felink(test_context_t *context)
{
	const char *text;
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_access(&world.peer, FE_WRITE, START_NS + 10, BASE, 4, 0x01020304,
	    false);
	(void)close(world.peer.fd);
	world.peer.fd = -1;
	(void)serve(context, &world, &answers);
	check_end(context, &world, FE_END_LOST, false);
	text = world.outcome.end.text;
	TEST_CHECK(context, strcmp(text, strerror(EPIPE)) == 0 ||
	    strcmp(text, strerror(ECONNRESET)) == 0, "the end's text is "
	    "\"%s\"", text);
	TEST_CHECK(context, world.stub.words[0][0] == 0,
	    "the WRITE after the failed send was served");
	world_destroy(&world);
}

/* After DISCONNECT, any frame but BYE closes the channel. */
static void
test_frame_after_disconnect_closes(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	params.stop_at_ns = START_NS + 10;
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_access(&world.peer, FE_READ, START_NS + 10, BASE, 4, 0, false);
	send_access(&world.peer, FE_READ, START_NS + 20, BASE, 4, 0, false);
	send_simple(&world.peer, FELINK_BYE, START_NS + 30, false);
	peer_done(&world.peer);
	if (serve(context, &world, &answers) &&
	    TEST_REQUIRE(context, answers.count == 3, "%zu answers",
	    answers.count))
		(void)check_reply(context, &answers, 2, 3, FE_DISCONNECT);
	check_end(context, &world, FE_END_STOP, false);
	TEST_CHECK(context, !world.outcome.have_final,
	    "BYE was read after the channel closed");
	TEST_CHECK(context, strstr(world.outcome.end.text,
	    "stop") != NULL, "diagnostic \"%s\"",
	    world.outcome.end.text);
	world_destroy(&world);
}

/*
 * BYE's bounds: while serving, one nanosecond past one quantum after the
 * last reply is a breach; after DISCONNECT, a clock before the last time
 * the front end is known to have reached spoils the clock.
 */
static void	check_bye_at_the_floor(test_context_t *context,
		    uint64_t below_ns, bool clean);

static void
test_bye_bounds(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_simple(&world.peer, FELINK_BYE, START_NS + QUANTUM_NS + 1, false);
	peer_done(&world.peer);
	(void)serve(context, &world, &answers);
	check_end(context, &world, FE_END_PROTOCOL_ERROR, false);
	TEST_CHECK(context, world.outcome.have_final, "BYE was not read");
	world_destroy(&world);

	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_simple(&world.peer, FELINK_BYE, START_NS + QUANTUM_NS, false);
	peer_done(&world.peer);
	(void)serve(context, &world, &answers);
	check_end(context, &world, FE_END_EXIT, true);
	world_destroy(&world);

	/*
	 * After a DISCONNECT, a clock before that DISCONNECT's completion,
	 * which QEMU has received: the read at START_NS + 10 that stops.
	 */
	params.stop_at_ns = START_NS + 10;
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_access(&world.peer, FE_READ, START_NS + 10, BASE, 4, 0, false);
	send_simple(&world.peer, FELINK_BYE, START_NS + 5, false);
	peer_done(&world.peer);
	(void)serve(context, &world, &answers);
	check_end(context, &world, FE_END_STOP, false);
	world_destroy(&world);

	/* After a DISCONNECT, a clock before the last completion. */
	params.stop_at_ns = START_NS + 10;
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_access(&world.peer, FE_READ, START_NS + 10, BASE, 4, 0, false);
	send_simple(&world.peer, FELINK_BYE, START_NS - 1, false);
	peer_done(&world.peer);
	(void)serve(context, &world, &answers);
	check_end(context, &world, FE_END_STOP, false);
	world_destroy(&world);

	/* After a DISCONNECT, a BYE at the floor is clean, one below not. */
	check_bye_at_the_floor(context, 0, true);
	check_bye_at_the_floor(context, 1, false);
}

/*
 * A read that stops gets DISCONNECT, whose completion is the floor of
 * BYE's clock (the reset's completion is earlier); then a BYE below the
 * floor by below_ns ends the clock clean or not.
 */
static void
check_bye_at_the_floor(test_context_t *context, uint64_t below_ns,
    bool clean)
{
	fe_stub_params_t params;
	answers_t answers;
	uint64_t floor_ns;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	params.stop_at_ns = START_NS + 10;
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_access(&world.peer, FE_READ, START_NS + 10, BASE, 4, 0, false);
	/* The stub's stop completes the read at its stamp. */
	floor_ns = START_NS + 10;
	send_simple(&world.peer, FELINK_BYE, floor_ns - below_ns, false);
	peer_done(&world.peer);
	if (serve(context, &world, &answers) &&
	    TEST_REQUIRE(context, answers.count == 3, "%zu answers",
	    answers.count))
		TEST_CHECK(context, answers.frames[2].u.reply.status ==
		    FE_DISCONNECT && answers.frames[2].u.reply.completion_ns ==
		    floor_ns, "the read's reply: status %u, completion %llu",
		    (unsigned int)answers.frames[2].u.reply.status,
		    (unsigned long long)
		    answers.frames[2].u.reply.completion_ns);
	check_end(context, &world, FE_END_STOP, clean);
	world_destroy(&world);
}

/*
 * Posting through the session: within the windows and credit with the
 * switch on. With it off, the credit is 0 and a posted write is a breach,
 * answered at the next frame that awaits a reply; a second posted write
 * would be beyond the credit after the end, which closes the channel.
 */
static void
test_posting_through_the_session(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	params.credit = 2;
	params.accept_posts = true;
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_access(&world.peer, FE_WRITE, START_NS + 10,
	    BASE + FE_UNIT_BYTES + FIFO_OFFSET, 4, 0xaa, true);
	if (posting_enabled(context))
		send_access(&world.peer, FE_WRITE, START_NS + 20,
		    BASE + FIFO_OFFSET, 4, 0xbb, true);
	send_simple(&world.peer, FELINK_YIELD, START_NS + QUANTUM_NS, true);
	send_simple(&world.peer, FELINK_BYE, START_NS + QUANTUM_NS, false);
	peer_done(&world.peer);
	if (serve(context, &world, &answers) &&
	    TEST_REQUIRE(context, answers.count == 3, "%zu answers",
	    answers.count)) {
		if (posting_enabled(context)) {
			(void)check_reply(context, &answers, 2, 5, FE_OK);
			TEST_CHECK(context, world.stub.fifo_writes == 2 &&
			    answers.frames[2].u.reply.credit == 2,
			    "%llu FIFO writes, credit %u",
			    (unsigned long long)world.stub.fifo_writes,
			    answers.frames[2].u.reply.credit);
		} else {
			(void)check_reply(context, &answers, 2, 4,
			    FE_DISCONNECT);
			TEST_CHECK(context, world.stub.fifo_writes == 0,
			    "a posted write with posting off took effect");
		}
	}
	if (posting_enabled(context))
		check_end(context, &world, FE_END_EXIT, true);
	else
		check_end(context, &world, FE_END_PROTOCOL_ERROR, true);
	world_destroy(&world);
}

/* POSTED is meaningless under minor 0: the frame is malformed. */
static void
test_posted_under_minor_zero(test_context_t *context)
{
	fe_stub_params_t params;
	felink_frame_t hello;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	hello = hello_frame();
	hello.u.hello.minor = 0;
	peer_send(&world.peer, &hello);
	send_reset(&world.peer, START_NS);
	send_access(&world.peer, FE_WRITE, START_NS, BASE + FIFO_OFFSET, 4, 1,
	    true);
	peer_done(&world.peer);
	if (serve(context, &world, &answers))
		TEST_CHECK(context, answers.count == 2, "%zu answers",
		    answers.count);
	check_end(context, &world, FE_END_PROTOCOL_ERROR, false);
	world_destroy(&world);
}

/*
 * The protocol's time range (cm2-qemu docs/interop/vme-remote.rst, Frames):
 * HELLO's start, every stamp and BYE's clock are below 2^62. A stream that
 * starts just below it serves a reset at its start and ends cleanly with a
 * BYE there; a BYE at 2^62 is malformed and closes felink with no answer; and
 * a HELLO that starts at 2^62 is malformed, so the session ends without a
 * stream and without an answer.
 */
static void
test_time_limit(test_context_t *context)
{
	const uint64_t last_ns = FELINK_STAMP_LIMIT - 1;
	fe_stub_params_t params;
	felink_frame_t hello;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	for (uint64_t past_ns = 0; past_ns <= 1; past_ns++) {
		if (!world_create(context, &world, &params, false))
			return;
		hello = hello_frame();
		hello.u.hello.start_ns = last_ns;
		peer_send(&world.peer, &hello);
		send_reset(&world.peer, last_ns);
		send_simple(&world.peer, FELINK_BYE, last_ns + past_ns, false);
		peer_done(&world.peer);
		if (serve(context, &world, &answers))
			(void)check_reply(context, &answers, 1, 2, FE_OK);
		TEST_CHECK(context, answers.count == 2 && !answers.garbage,
		    "BYE at 2^62 - 1 + %llu: %zu answers",
		    (unsigned long long)past_ns, answers.count);
		check_end(context, &world, past_ns == 0 ? FE_END_EXIT :
		    FE_END_PROTOCOL_ERROR, past_ns == 0);
		TEST_CHECK(context, world.outcome.have_final == (past_ns == 0),
		    "BYE at 2^62 - 1 + %llu was taken as a final clock: %s",
		    (unsigned long long)past_ns, world.outcome.end.text);
		world_destroy(&world);
	}

	if (!world_create(context, &world, &params, false))
		return;
	hello = hello_frame();
	hello.u.hello.start_ns = FELINK_STAMP_LIMIT;
	peer_send(&world.peer, &hello);
	peer_done(&world.peer);
	if (serve(context, &world, &answers))
		TEST_CHECK(context, answers.count == 0 && !answers.garbage,
		    "a HELLO starting at 2^62 was answered");
	TEST_CHECK(context, !world.outcome.accepted &&
	    !world.outcome.refused, "a HELLO starting at 2^62 was taken");
	check_ended_line(context, &world, "not-begun none none",
	    "frame 1: HELLO: start 4611686018427387904 ns is not below 2^62 "
	    "ns");
	world_destroy(&world);
}

/*
 * "end" read while a frame is served: that frame is answered as usual,
 * the run then ends as INTERRUPTED at the last completion, later frames
 * that await a reply get DISCONNECT and BYE still sets the clock. "ended"
 * has no text: the program asked, so it knows why.
 */
static void
test_end_during_a_frame(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	/* In the read after the reset. */
	arm_control(&world, 1, MOVE_SEND, "end\n");
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_access(&world.peer, FE_READ, START_NS + 10, BASE, 4, 0, false);
	send_iack(&world.peer, START_NS + 20, 3);
	send_simple(&world.peer, FELINK_BYE, START_NS + 30, false);
	peer_done(&world.peer);
	if (serve(context, &world, &answers) &&
	    TEST_REQUIRE(context, answers.count == 4, "%zu answers",
	    answers.count)) {
		(void)check_reply(context, &answers, 2, 3, FE_OK);
		(void)check_reply(context, &answers, 3, 4, FE_DISCONNECT);
	}
	check_end(context, &world, FE_END_INTERRUPTED, true);
	TEST_CHECK(context, run_end(&world) != NULL &&
	    run_end(&world)->time_ns == START_NS + 10, "END not at the read's "
	    "completion");
	check_ended_line(context, &world, "interrupted none none", NULL);
	world_destroy(&world);
}

/*
 * "end" before HELLO, or the program's end of the channel closed: no
 * stream begins, felink is shut down at once without an answer, and
 * "ended" says not-begun (when it can still be written).
 */
static void
test_end_before_hello(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	program_send(&world, "end\n");
	send_hello(&world.peer);
	peer_done(&world.peer);
	if (serve(context, &world, &answers))
		TEST_CHECK(context, answers.count == 0 && !answers.garbage,
		    "%zu answers after end", answers.count);
	TEST_CHECK(context, !world.outcome.accepted,
	    "a stream began after end");
	check_ended_line(context, &world, "not-begun none none", NULL);
	world_destroy(&world);

	if (!world_create(context, &world, &params, false))
		return;
	(void)close(world.program_fd);
	world.program_fd = -1;
	send_hello(&world.peer);
	peer_done(&world.peer);
	if (serve(context, &world, &answers))
		TEST_CHECK(context, answers.count == 0 && !answers.garbage,
		    "%zu answers after the channel closed", answers.count);
	TEST_CHECK(context, !world.outcome.accepted,
	    "a stream began without a channel");
	TEST_CHECK(context, strcmp(world.outcome.end.text,
	    "control channel closed") == 0, "the end noted is \"%s\"",
	    world.outcome.end.text);
	world_destroy(&world);
}

/*
 * The program's end closed while a frame is served: the frame is
 * answered, the run ends as by "end", and the "ended" that can no longer
 * be read is not written. The process takes no SIGPIPE from the failed
 * write; if it did, the suite would die here.
 */
static void
test_control_channel_closed_while_serving(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	world.launch.report_interval_ns = 5;	/* a report per frame */
	arm_control(&world, 1, MOVE_CLOSE, NULL);	/* in the read */
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_access(&world.peer, FE_READ, START_NS + 10, BASE, 4, 0, false);
	send_iack(&world.peer, START_NS + 20, 3);
	send_simple(&world.peer, FELINK_BYE, START_NS + 30, false);
	peer_done(&world.peer);
	if (serve(context, &world, &answers) &&
	    TEST_REQUIRE(context, answers.count == 4, "%zu answers",
	    answers.count)) {
		(void)check_reply(context, &answers, 2, 3, FE_OK);
		(void)check_reply(context, &answers, 3, 4, FE_DISCONNECT);
	}
	check_end(context, &world, FE_END_INTERRUPTED, true);
	TEST_CHECK(context, strcmp(world.outcome.end.text,
	    "control channel closed") == 0 &&
	    felink_control_write_failed(&world.control),
	    "the end noted is \"%s\"", world.outcome.end.text);
	world_destroy(&world);
}

/*
 * A program that shuts down its sending side and reads on has ended the
 * channel's requests, not its reports: the run ends as by "end", and the
 * program still reads "ended", which names the channel's end.
 */
static void
test_control_channel_half_closed(test_context_t *context)
{
	static const char ended[] =
	    "ended interrupted none none control\\x20channel\\x20closed\n";
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	arm_control(&world, 1, MOVE_STOP_SENDING, NULL);	/* in the read */
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_access(&world.peer, FE_READ, START_NS + 10, BASE, 4, 0, false);
	send_iack(&world.peer, START_NS + 20, 3);
	send_simple(&world.peer, FELINK_BYE, START_NS + 30, false);
	peer_done(&world.peer);
	if (serve(context, &world, &answers) &&
	    TEST_REQUIRE(context, answers.count == 4, "%zu answers",
	    answers.count)) {
		(void)check_reply(context, &answers, 2, 3, FE_OK);
		(void)check_reply(context, &answers, 3, 4, FE_DISCONNECT);
	}
	check_end(context, &world, FE_END_INTERRUPTED, true);
	TEST_CHECK(context, strcmp(world.control_text, ended) == 0,
	    "the program read \"%s\"", world.control_text);
	world_destroy(&world);
}

/*
 * A malformed frame after "ended" has gone out, while the session still
 * serves (the run ended by "end", and no frame has been answered with
 * DISCONNECT), is named on the diagnostics, since "ended" cannot name it.
 */
static void
test_malformed_frame_after_ended(test_context_t *context)
{
	static const char expected[] =
	    "malformed frame: address 0x00820000 is outside the window\n";
	char diagnostics[256];
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	arm_control(&world, 1, MOVE_SEND, "end\n");	/* in the read */
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_access(&world.peer, FE_READ, START_NS + 10, BASE, 4, 0, false);
	send_access(&world.peer, FE_READ, START_NS + 20,
	    BASE + UNITS * FE_UNIT_BYTES, 4, 0, false);
	peer_done(&world.peer);
	(void)serve(context, &world, &answers);
	check_end(context, &world, FE_END_INTERRUPTED, false);
	check_ended_line(context, &world, "interrupted none none", NULL);
	read_diagnostics(&world, diagnostics, sizeof(diagnostics));
	TEST_CHECK(context, strcmp(diagnostics, expected) == 0,
	    "diagnostics \"%s\"", diagnostics);
	world_destroy(&world);
}

/*
 * A malformed or misplaced request is the program's bug: its first bytes
 * go to the diagnostics, reading stops, and the run ends as by "end",
 * with "ended" naming the cause. pause and check are misplaced in a
 * session started without a snapshot file or a pause.
 */
static void
test_malformed_requests(test_context_t *context)
{
	static const struct {
		const char	*line;
		const char	*shown;
	} cases[] = {
		{ "pause\n", "pause" },
		{ "check\n", "check" },
		{ "halt\n", "halt" },
		{ "end now\n", "end\\x20now" },
		{ "\n", "none" },
	};
	char diagnostics[512], expected[128];
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		if (!world_create(context, &world, &params, false))
			return;
		arm_control(&world, 1, MOVE_SEND, cases[i].line);
		send_hello(&world.peer);
		send_reset(&world.peer, START_NS);
		send_access(&world.peer, FE_READ, START_NS + 10, BASE, 4, 0,
		    false);
		send_iack(&world.peer, START_NS + 20, 3);
		send_simple(&world.peer, FELINK_BYE, START_NS + 30, false);
		peer_done(&world.peer);
		if (serve(context, &world, &answers))
			(void)check_reply(context, &answers, 3, 4,
			    FE_DISCONNECT);
		check_end(context, &world, FE_END_INTERRUPTED, true);
		check_ended_line(context, &world, "interrupted none none",
		    "malformed control request");
		read_diagnostics(&world, diagnostics, sizeof(diagnostics));
		(void)snprintf(expected, sizeof(expected),
		    "malformed control request: %s\n", cases[i].shown);
		TEST_CHECK(context, strcmp(diagnostics, expected) == 0,
		    "%s: diagnostics \"%s\"", cases[i].shown, diagnostics);
		world_destroy(&world);
	}

	/* Before HELLO: no stream, and felink shut down. */
	if (!world_create(context, &world, &params, false))
		return;
	program_send(&world, "pause\n");
	send_hello(&world.peer);
	peer_done(&world.peer);
	if (serve(context, &world, &answers))
		TEST_CHECK(context, answers.count == 0, "%zu answers",
		    answers.count);
	TEST_CHECK(context, !world.outcome.accepted, "a stream began");
	check_ended_line(context, &world, "not-begun none none",
	    "malformed control request");
	world_destroy(&world);
}

/*
 * A request the program sent before it read "ended" may arrive after the
 * run has ended: no request is read then, so pause, check and an unknown
 * word are not taken as malformed, and a second "end" adds nothing. No
 * wait after the end watches the channel at all.
 */
static void
test_requests_after_the_end_are_not_read(test_context_t *context)
{
	char diagnostics[512];
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	arm_control(&world, 1, MOVE_SEND,
	    "end\npause\ncheck\nhalt\nend\n");
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_access(&world.peer, FE_READ, START_NS + 10, BASE, 4, 0, false);
	send_simple(&world.peer, FELINK_BYE, START_NS + 10, false);
	peer_done(&world.peer);
	(void)serve(context, &world, &answers);
	check_end(context, &world, FE_END_INTERRUPTED, true);
	check_ended_line(context, &world, "interrupted none none", NULL);
	read_diagnostics(&world, diagnostics, sizeof(diagnostics));
	TEST_CHECK(context, diagnostics[0] == '\0', "diagnostics \"%s\"",
	    diagnostics);
	TEST_CHECK(context, world.io.waits_watching_after_end == 0,
	    "%u waits after the end watched the channel",
	    world.io.waits_watching_after_end);
	world_destroy(&world);
}

/* A stand-in for a machine of one sequencer: 32 bytes of 0xab. */
static bool
store_digests_one(void *context CM2_UNUSED, felink_store_digests_t *digests)
{
	digests->count = 1;
	memset(digests->digest[0].bytes, 0xab,
	    sizeof(digests->digest[0].bytes));
	return (true);
}

/*
 * A stand-in for a machine of four sequencers, whose stores differ:
 * sequencer s's digest is 32 bytes of 0x10 + s.
 */
static bool
store_digests_four(void *context CM2_UNUSED, felink_store_digests_t *digests)
{
	digests->count = 4;
	for (uint32_t s = 0; s < digests->count; s++)
		memset(digests->digest[s].bytes, (uint8_t)(0x10 + s),
		    sizeof(digests->digest[s].bytes));
	return (true);
}

/* A machine whose store digests cannot be had. */
static bool
store_digests_unavailable(void *context CM2_UNUSED,
    felink_store_digests_t *digests CM2_UNUSED)
{
	return (false);
}

/*
 * The session runs to a modeled stop with store_digests as the caller's
 * callback, and its "ended" reads "ended stop CODE STORE TEXT".
 */
static void
check_stop_store(test_context_t *context,
    bool (*store_digests)(void *, felink_store_digests_t *),
    const char *store)
{
	char stop_words[512];
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	params.stop_at_ns = START_NS + 10;
	if (!world_create(context, &world, &params, false))
		return;
	world.launch.store_digests = store_digests;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_access(&world.peer, FE_READ, START_NS + 10, BASE, 4, 0, false);
	send_simple(&world.peer, FELINK_BYE, START_NS + 10, false);
	peer_done(&world.peer);
	(void)serve(context, &world, &answers);
	(void)snprintf(stop_words, sizeof(stop_words), "stop %u %s",
	    (unsigned int)FE_STUB_STOP_CODE, store);
	check_ended_line(context, &world, stop_words,
	    "stub machine: scripted stop at 5010 ns");
	world_destroy(&world);
}

/*
 * The ended texts of the session's own ends, each the first end: a
 * malformed frame names the frame and the rule, end of file says so, a
 * DETACH names its reason, a modeled stop gives its code and
 * explanation, and a store digest the caller gives goes into STORE.
 */
static void
test_ended_texts(test_context_t *context)
{
	const uint8_t garbage[FELINK_YIELD_BYTES] = { 'V', 'M', 'E', 'X' };
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	(void)cm2_socket_send(world.peer.fd, garbage, sizeof(garbage));
	peer_done(&world.peer);
	(void)serve(context, &world, &answers);
	check_ended_line(context, &world, "protocol-error none none",
	    "frame 3: felink header: wrong magic");
	world_destroy(&world);

	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	peer_done(&world.peer);
	(void)serve(context, &world, &answers);
	check_ended_line(context, &world, "lost none none",
	    "end of file without BYE");
	world_destroy(&world);

	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS + 50);
	send_simple(&world.peer, FELINK_DETACH, START_NS + 50, false);
	send_simple(&world.peer, FELINK_BYE, START_NS + 50, false);
	peer_done(&world.peer);
	(void)serve(context, &world, &answers);
	check_ended_line(context, &world, "detached none none",
	    "reason 3: a completion outside the stamp-to-deadline range");
	world_destroy(&world);

	check_stop_store(context, store_digests_one, "abababababababababababab"
	    "abababababababababababababababababababab");
}

/*
 * STORE carries each sequencer's digest in sequencer order, joined by
 * commas, as the caller's callback gives them; when the callback cannot
 * give them, STORE is none.
 */
static void
test_ended_store_lists(test_context_t *context)
{
	char four[FELINK_STORE_WORD_MAX];
	size_t length = 0;

	for (unsigned int s = 0; s < 4; s++) {
		if (s > 0)
			four[length++] = ',';
		for (size_t i = 0; i < CM2_SHA256_DIGEST_SIZE; i++)
			length += (size_t)snprintf(four + length,
			    sizeof(four) - length, "%02x", 0x10 + s);
	}
	check_stop_store(context, store_digests_four, four);
	check_stop_store(context, store_digests_unavailable, "none");
}

/*
 * The cases below stand between the session and its sockets
 * (io_script_t), so where a report lands among the replies, where a
 * request lands among the frames and how a send fails are each set or
 * seen at an exact point of the session's progress, with no thread and
 * no timing.
 */

/*
 * Whether the program had received exactly expected, and nothing more,
 * when the machine began to send the frame answering seq.
 */
static bool
had_before_reply(test_context_t *context, const world_t *world,
    uint64_t seq, const char *expected)
{
	const io_frame_t *frame = NULL;
	bool had;

	for (size_t i = 0; i < world->io.frame_count; i++) {
		if (world->io.frames[i].seq == seq)
			frame = &world->io.frames[i];
	}
	if (!TEST_REQUIRE(context, frame != NULL, "no answer to %llu was "
	    "sent", (unsigned long long)seq))
		return (false);
	had = frame->control_length == strlen(expected) &&
	    strncmp(world->control_text, expected, frame->control_length) == 0;
	TEST_CHECK(context, had, "before the answer to %llu the program had "
	    "\"%.*s\", not \"%s\"", (unsigned long long)seq,
	    (int)frame->control_length, world->control_text, expected);
	return (had);
}

/* One yield per quantum from START_NS, at 1 to count quanta, then BYE. */
static void
send_yields_and_bye(peer_t *peer, unsigned int count)
{
	for (unsigned int k = 1; k <= count; k++)
		send_simple(peer, FELINK_YIELD, START_NS + k * QUANTUM_NS,
		    false);
	send_simple(peer, FELINK_BYE, START_NS + count * QUANTUM_NS, false);
}

/*
 * Time reports, with a report interval of 3 ms and a yield per quantum
 * from START_NS: the yields at 3 and 6 quanta (sequence numbers 5 and 8)
 * make a report due, which the program has before their replies begin,
 * and the yields before them make none.
 */
static void
test_time_reports(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	world.launch.report_interval_ns = 3 * QUANTUM_NS;
	world.io.log_frames = true;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_yields_and_bye(&world.peer, 7);
	peer_done(&world.peer);
	if (serve(context, &world, &answers)) {
		(void)had_before_reply(context, &world, 4, "");
		(void)had_before_reply(context, &world, 5, "time 3005000\n");
		(void)had_before_reply(context, &world, 7, "time 3005000\n");
		(void)had_before_reply(context, &world, 8,
		    "time 3005000\ntime 6005000\n");
		TEST_CHECK(context, strcmp(world.control_text, "time 3005000\n"
		    "time 6005000\nended exit none none none\n") == 0,
		    "the program read \"%s\"", world.control_text);
	}
	check_end(context, &world, FE_END_EXIT, true);
	world_destroy(&world);

	/* With no interval, no reports. */
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_yields_and_bye(&world.peer, 7);
	peer_done(&world.peer);
	if (serve(context, &world, &answers))
		TEST_CHECK(context, strcmp(world.control_text,
		    "ended exit none none none\n") == 0,
		    "the program read \"%s\"", world.control_text);
	world_destroy(&world);
}

/*
 * The frame that ended the run owes "ended" before its reply: the
 * program has it before the DISCONNECT of a modeled stop begins, and had
 * nothing before the reply ahead of it.
 */
static void
test_ended_comes_before_the_reply(test_context_t *context)
{
	char ended[128];
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	params.stop_at_ns = START_NS + 10;
	if (!world_create(context, &world, &params, false))
		return;
	world.io.log_frames = true;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_access(&world.peer, FE_READ, START_NS + 10, BASE, 4, 0, false);
	send_simple(&world.peer, FELINK_BYE, START_NS + 10, false);
	peer_done(&world.peer);
	(void)snprintf(ended, sizeof(ended), "ended stop %u none "
	    "stub\\x20machine:\\x20scripted\\x20stop\\x20at\\x205010\\x20ns\n",
	    (unsigned int)FE_STUB_STOP_CODE);
	if (serve(context, &world, &answers) &&
	    check_reply(context, &answers, 2, 3, FE_DISCONNECT)) {
		(void)had_before_reply(context, &world, 2, "");
		(void)had_before_reply(context, &world, 3, ended);
	}
	check_end(context, &world, FE_END_STOP, true);
	world_destroy(&world);
}

/* The program sends "end", once, at the session's first wait for room. */
static void
send_end_once(world_t *world)
{
	if (world->io.room_waits == 1)
		(void)cm2_socket_send(world->program_fd, "end\n", 4);
}

/*
 * A time report and "ended" due on one frame: the yield at 3 quanta
 * reaches the report interval, and the program's "end" ends the run at
 * that yield's completion, read while its reply waits for room. The
 * report goes out before the reply begins, "ended" before the next reply,
 * and no later frame makes a report. A frame that ends the run in a stop
 * makes no report: its completion is not one the front end reached.
 */
static void
test_time_report_and_ended_on_one_frame(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	world.launch.report_interval_ns = 3 * QUANTUM_NS;
	world.io.log_frames = true;
	world.io.felink_steps_from = 5;		/* the third yield's reply */
	world.io.felink_steps[0] = (io_step_t){ .error = EAGAIN };
	world.io.felink_step_count = 1;
	world.io.room_withheld = 1;
	world.io.on_room_wait = send_end_once;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_yields_and_bye(&world.peer, 4);
	peer_done(&world.peer);
	if (serve(context, &world, &answers) &&
	    check_reply(context, &answers, 4, 5, FE_OK) &&
	    check_reply(context, &answers, 5, 6, FE_DISCONNECT)) {
		(void)had_before_reply(context, &world, 5, "time 3005000\n");
		(void)had_before_reply(context, &world, 6,
		    "time 3005000\nended interrupted none none none\n");
		TEST_CHECK(context, strcmp(world.control_text, "time 3005000\n"
		    "ended interrupted none none none\n") == 0,
		    "the program read \"%s\"", world.control_text);
	}
	check_end(context, &world, FE_END_INTERRUPTED, true);
	TEST_CHECK(context, run_end(&world) != NULL &&
	    run_end(&world)->time_ns == START_NS + 3 * QUANTUM_NS,
	    "END not at the third yield's completion");
	world_destroy(&world);
}

/*
 * A reply that finds no room on felink waits for it, and the wait
 * watches the control channel, so a front end that stops reading cannot
 * keep "end" from ending the run. Here the reply to the first yield
 * finds no room, and the program sends "end" in that wait, before the
 * wait reports any room: the run ends at that yield's completion, the
 * reply still goes out whole, and the program has "ended" before the
 * next reply, DISCONNECT, begins.
 */
static void
test_end_while_sending(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	world.io.log_frames = true;
	world.io.felink_steps_from = 3;		/* the first yield's reply */
	world.io.felink_steps[0] = (io_step_t){ .error = EAGAIN };
	world.io.felink_step_count = 1;
	world.io.room_withheld = 1;
	world.io.on_room_wait = send_end_once;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_yields_and_bye(&world.peer, 2);
	peer_done(&world.peer);
	if (serve(context, &world, &answers) &&
	    check_reply(context, &answers, 2, 3, FE_OK) &&
	    check_reply(context, &answers, 3, 4, FE_DISCONNECT)) {
		TEST_CHECK(context, world.io.room_waits >= 1 &&
		    !answers.garbage, "%u waits for room", world.io.room_waits);
		(void)had_before_reply(context, &world, 3, "");
		(void)had_before_reply(context, &world, 4,
		    "ended interrupted none none none\n");
	}
	check_end(context, &world, FE_END_INTERRUPTED, true);
	TEST_CHECK(context, run_end(&world) != NULL &&
	    run_end(&world)->time_ns == START_NS + QUANTUM_NS,
	    "END not at the first yield's completion");
	world_destroy(&world);
}

/*
 * A refusal that finds no room on felink waits for it and then goes out
 * whole: the session has ended, but a frame half sent is never dropped.
 * An "end" the program sends in that wait is not read, the session
 * having ended, and the refusal stays the first end and what "ended"
 * names.
 */
static void
test_a_refusal_waits_for_room(test_context_t *context)
{
	static const char ended[] =
	    "ended not-begun none none HELLO\\x20refused\\x20with\\x20status";
	fe_stub_params_t params;
	felink_frame_t hello;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	world.io.felink_steps_from = 1;
	world.io.felink_steps[0] = (io_step_t){ .error = EAGAIN };
	world.io.felink_step_count = 1;
	world.io.on_room_wait = send_end_once;
	hello = hello_frame();
	hello.u.hello.major = 2;
	peer_send(&world.peer, &hello);
	peer_done(&world.peer);
	if (serve(context, &world, &answers))
		TEST_CHECK(context, answers.count == 1 && !answers.garbage &&
		    answers.frames[0].type == FELINK_HELLO_REPLY &&
		    answers.frames[0].u.hello_reply.status ==
		    FELINK_REFUSED_MAJOR && world.io.room_waits >= 1,
		    "%zu answers%s after %u waits for room", answers.count,
		    answers.garbage ? " and a cut frame" : "",
		    world.io.room_waits);
	TEST_CHECK(context, world.outcome.refused &&
	    strncmp(world.control_text, ended, strlen(ended)) == 0,
	    "the program read \"%s\"", world.control_text);
	world_destroy(&world);
}

/*
 * A wait for room on felink that fails loses felink at once, as a send
 * that fails does: the run ends LOST with the wait's error as its text,
 * and no later frame is served.
 */
static void
test_a_failed_wait_for_room_loses_felink(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	world.io.felink_steps_from = 2;		/* the RESET's reply */
	world.io.felink_steps[0] = (io_step_t){ .error = EAGAIN };
	world.io.felink_step_count = 1;
	world.io.room_wait_error = ENOMEM;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_access(&world.peer, FE_WRITE, START_NS + 10, BASE, 4, 0x01020304,
	    false);
	send_simple(&world.peer, FELINK_BYE, START_NS + 10, false);
	peer_done(&world.peer);
	if (serve(context, &world, &answers))
		TEST_CHECK(context, answers.count == 1, "%zu answers",
		    answers.count);
	check_end(context, &world, FE_END_LOST, false);
	TEST_CHECK(context, strcmp(world.outcome.end.text,
	    strerror(ENOMEM)) == 0, "the end's text is \"%s\"",
	    world.outcome.end.text);
	TEST_CHECK(context, world.stub.words[0][0] == 0,
	    "the WRITE after the failed wait was served");
	world_destroy(&world);
}

/*
 * A front end that closes felink while a reply is half sent loses
 * felink: the send's error ends the run LOST with that error as its
 * text, the front end has the frame's first bytes and nothing more, and
 * no later frame is served.
 */
static void
test_a_peer_that_closes_mid_frame(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	world.io.felink_steps_from = 2;		/* the RESET's reply */
	world.io.felink_steps[0] = (io_step_t){ .bytes = 3 };
	world.io.felink_steps[1] = (io_step_t){ .error = EPIPE };
	world.io.felink_step_count = 2;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_access(&world.peer, FE_WRITE, START_NS + 10, BASE, 4, 0x01020304,
	    false);
	send_simple(&world.peer, FELINK_BYE, START_NS + 10, false);
	peer_done(&world.peer);
	if (serve(context, &world, &answers))
		TEST_CHECK(context, answers.count == 1 && answers.garbage,
		    "%zu answers%s", answers.count,
		    answers.garbage ? " and a cut frame" : ", none cut");
	check_end(context, &world, FE_END_LOST, false);
	check_ended_line(context, &world, "lost none none", strerror(EPIPE));
	TEST_CHECK(context, world.stub.words[0][0] == 0,
	    "the WRITE after the lost reply was served");
	world_destroy(&world);
}

/*
 * A report that cannot be written inside a frame ends the channel, which
 * ends the run as "end" does: the time report due on the third yield
 * fails, that yield's reply still goes out whole, and the run ends at its
 * completion, so the next yield gets DISCONNECT.
 */
static void
test_a_failed_report_inside_a_frame(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	world.launch.report_interval_ns = 3 * QUANTUM_NS;
	world.io.control_steps[0] = (io_step_t){ .error = EPIPE };
	world.io.control_step_count = 1;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_yields_and_bye(&world.peer, 4);
	peer_done(&world.peer);
	if (serve(context, &world, &answers)) {
		(void)check_reply(context, &answers, 4, 5, FE_OK);
		(void)check_reply(context, &answers, 5, 6, FE_DISCONNECT);
	}
	check_end(context, &world, FE_END_INTERRUPTED, true);
	TEST_CHECK(context, run_end(&world) != NULL &&
	    run_end(&world)->time_ns == START_NS + 3 * QUANTUM_NS,
	    "END not at the third yield's completion");
	TEST_CHECK(context, world.outcome.end.reason != NULL &&
	    strcmp(world.outcome.end.reason, "interrupted") == 0 &&
	    strcmp(world.outcome.end.text, "control channel closed") == 0,
	    "the end noted is %s: \"%s\"", world.outcome.end.reason != NULL ?
	    world.outcome.end.reason : "none", world.outcome.end.text);
	TEST_CHECK(context, world.control_text[0] == '\0',
	    "the program read \"%s\"", world.control_text);
	world_destroy(&world);
}

/*
 * Once the run has ended, a wait for room reads no request either: the
 * program's "end", read while the first yield's reply waits for room,
 * ends the run, and the wait that follows, for the next yield's
 * DISCONNECT, leaves the channel out.
 */
static void
test_waits_for_room_after_the_end_read_no_request(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	world.io.felink_steps_from = 3;		/* the first yield's reply */
	world.io.felink_steps[0] = (io_step_t){ .error = EAGAIN };
	world.io.felink_steps[1] = (io_step_t){ .bytes = SIZE_MAX };
	world.io.felink_steps[2] = (io_step_t){ .error = EAGAIN };
	world.io.felink_step_count = 3;
	world.io.room_withheld = 1;
	world.io.on_room_wait = send_end_once;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_yields_and_bye(&world.peer, 2);
	peer_done(&world.peer);
	if (serve(context, &world, &answers)) {
		(void)check_reply(context, &answers, 2, 3, FE_OK);
		(void)check_reply(context, &answers, 3, 4, FE_DISCONNECT);
	}
	check_end(context, &world, FE_END_INTERRUPTED, true);
	TEST_CHECK(context, world.io.felink_step_next == 3 &&
	    world.io.room_waits_after_end >= 1 &&
	    world.io.room_waits_watching_after_end == 0,
	    "%zu steps taken; of %u waits for room after the end, %u watched "
	    "the channel", world.io.felink_step_next,
	    world.io.room_waits_after_end,
	    world.io.room_waits_watching_after_end);
	world_destroy(&world);
}

/*
 * The rest of the frame the front end began to send, whether it was
 * sent, and the felink bytes read and sent when the program sent "end".
 */
static uint8_t frame_rest[FELINK_MAX_FRAME_BYTES];
static size_t frame_rest_length;
static bool frame_rest_sent;
static uint64_t read_at_end, sent_at_end;

/*
 * At the first wait for felink after HELLO and the RESET are answered,
 * which waits for the rest of a frame, the program sends "end" and the
 * front end the rest of the frame, then BYE.
 */
static void
end_then_finish_the_frame(world_t *world)
{
	if (frame_rest_sent || world->io.felink_sends < 2)
		return;
	frame_rest_sent = true;
	read_at_end = world->io.felink_bytes_read;
	sent_at_end = world->peer.bytes_sent;
	(void)cm2_socket_send(world->program_fd, "end\n", 4);
	(void)cm2_socket_send(world->peer.fd, frame_rest, frame_rest_length);
	send_simple(&world->peer, FELINK_BYE, START_NS + QUANTUM_NS, false);
	peer_done(&world->peer);
}

/*
 * A front end that has sent one byte of a frame cannot keep an "end"
 * from ending the run: the wait for the rest of the frame reads the
 * request, the run ends at the RESET's completion, the program has
 * "ended" before any later reply begins, and the frame, read whole once
 * it comes, gets DISCONNECT. The session had read every byte the front
 * end sent, the frame's first included, when the program sent "end", so
 * the wait that read it was the wait for the rest of the frame.
 */
static void
test_end_inside_a_frame(test_context_t *context)
{
	uint8_t bytes[FELINK_MAX_FRAME_BYTES];
	felink_frame_t yield;
	fe_stub_params_t params;
	answers_t answers;
	world_t world;
	size_t length;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	world.io.log_frames = true;
	world.io.on_felink_input_wait = end_then_finish_the_frame;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	yield = simple_frame(FELINK_YIELD, START_NS + QUANTUM_NS, false);
	yield.seq = world.peer.next_seq++;
	length = felink_encode(&yield, bytes);
	(void)cm2_socket_send(world.peer.fd, bytes, 1);
	world.peer.bytes_sent++;
	frame_rest_length = length - 1;
	bcopy(bytes + 1, frame_rest, frame_rest_length);
	frame_rest_sent = false;
	if (serve(context, &world, &answers) &&
	    check_reply(context, &answers, 2, 3, FE_DISCONNECT))
		(void)had_before_reply(context, &world, 3,
		    "ended interrupted none none none\n");
	TEST_CHECK(context, frame_rest_sent && read_at_end == sent_at_end,
	    "\"end\" %s after %llu of %llu felink bytes were read",
	    frame_rest_sent ? "went out" : "never went out",
	    (unsigned long long)read_at_end, (unsigned long long)sent_at_end);
	check_end(context, &world, FE_END_INTERRUPTED, true);
	TEST_CHECK(context, run_end(&world) != NULL &&
	    run_end(&world)->time_ns == START_NS,
	    "END not at the RESET's completion");
	world_destroy(&world);
}

/*
 * Sends that go out in pieces, with EAGAIN and EINTR between them, on
 * felink and on the control channel, still deliver every frame and every
 * report whole.
 */
static void
test_short_sends_on_both_channels(test_context_t *context)
{
	const io_step_t steps[] = {
		{ .bytes = 3 }, { .error = EAGAIN }, { .bytes = 5 },
		{ .error = EINTR }, { .bytes = 1 }, { .error = EAGAIN },
	};
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	world.io.felink_steps_from = 1;
	bcopy(steps, world.io.felink_steps, sizeof(steps));
	world.io.felink_step_count = CM2_NITEMS(steps);
	bcopy(steps, world.io.control_steps, sizeof(steps));
	world.io.control_step_count = CM2_NITEMS(steps);
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_simple(&world.peer, FELINK_BYE, START_NS, false);
	peer_done(&world.peer);
	if (serve(context, &world, &answers)) {
		TEST_CHECK(context, answers.count == 2 && !answers.garbage &&
		    answers.frames[0].type == FELINK_HELLO_REPLY,
		    "%zu answers%s", answers.count,
		    answers.garbage ? " and a cut frame" : "");
		(void)check_reply(context, &answers, 1, 2, FE_OK);
		TEST_CHECK(context, world.io.felink_step_next ==
		    CM2_NITEMS(steps) && world.io.control_step_next ==
		    CM2_NITEMS(steps), "steps taken: felink %zu, control %zu",
		    world.io.felink_step_next, world.io.control_step_next);
		TEST_CHECK(context, strcmp(world.control_text,
		    "ended exit none none none\n") == 0,
		    "the program read \"%s\"", world.control_text);
	}
	check_end(context, &world, FE_END_EXIT, true);
	world_destroy(&world);
}

/* Waits that watched the control channel since the program began. */
static unsigned int program_moves;

/*
 * The program floods the channel with "end", 64 at a time, at each wait
 * that watches it, once HELLO and the RESET are answered; it gives up
 * after 1,000 waits, which only a session that keeps reading requests
 * reaches.
 */
static void
flood_with_end(world_t *world)
{
	char lines[64 * 4];

	if (world->io.felink_sends < 2 || program_moves == 1000)
		return;
	program_moves++;
	for (size_t i = 0; i < sizeof(lines); i += 4)
		memcpy(lines + i, "end\n", 4);
	(void)cm2_socket_send(world->program_fd, lines, sizeof(lines));
}

/*
 * A program that floods the channel with "end" while BYE waits on felink
 * cannot keep the session from it: the first "end" ends the run, the
 * session reads no request after the end, and BYE then ends the session
 * with the end reported once.
 */
static void
test_a_flood_of_end_cannot_hold_off_bye(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	program_moves = 0;
	world.io.on_control_watched = flood_with_end;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_simple(&world.peer, FELINK_BYE, START_NS, false);
	peer_done(&world.peer);
	(void)serve(context, &world, &answers);
	TEST_CHECK(context, program_moves == 1, "the session watched the "
	    "flooded channel %u times", program_moves);
	TEST_CHECK(context, world.outcome.have_final,
	    "BYE was not read");
	check_end(context, &world, FE_END_INTERRUPTED, true);
	check_ended_line(context, &world, "interrupted none none", NULL);
	world_destroy(&world);
}

/*
 * The program trickles one byte of a line at each wait that watches the
 * channel, once HELLO and the RESET are answered, up to the line limit,
 * which makes the line malformed.
 */
static void
trickle_a_line(world_t *world)
{
	if (world->io.felink_sends < 2 ||
	    program_moves == FELINK_CONTROL_LINE_MAX)
		return;
	program_moves++;
	(void)cm2_socket_send(world->program_fd, "x", 1);
}

/*
 * felink and the channel take turns when both are ready: a program
 * whose bytes are always ready cannot hold the frames off. The front end
 * sends three reads and BYE; the program trickles a line that becomes
 * malformed at the limit, which would end the run if the session served
 * the channel at every wait. Taking turns, the reads are answered and
 * BYE ends the session after a handful of the line's bytes.
 */
static void
test_felink_and_the_channel_take_turns(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	program_moves = 0;
	world.io.on_control_watched = trickle_a_line;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	for (unsigned int i = 1; i <= 3; i++)
		send_access(&world.peer, FE_READ, START_NS + 10 * i, BASE, 4, 0,
		    false);
	send_simple(&world.peer, FELINK_BYE, START_NS + 30, false);
	peer_done(&world.peer);
	if (serve(context, &world, &answers)) {
		for (size_t n = 2; n <= 4; n++)
			(void)check_reply(context, &answers, n, n + 1, FE_OK);
	}
	TEST_CHECK(context, program_moves < 16, "%u bytes of the line came "
	    "before BYE", program_moves);
	check_end(context, &world, FE_END_EXIT, true);
	world_destroy(&world);
}

/*
 * A modeled stop while HELLO begins the stream is the run's first end,
 * named by its explanation, whatever ends the session after it: end of
 * file, or BYE.
 */
static void
test_a_stop_inside_hello(test_context_t *context)
{
	static const char text[] = "stub machine: scripted stop at 5000 ns";
	char words[32];
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	params.stop_at_ns = START_NS;
	(void)snprintf(words, sizeof(words), "stop %u none",
	    (unsigned int)FE_STUB_STOP_CODE);
	for (int with_bye = 0; with_bye < 2; with_bye++) {
		if (!world_create(context, &world, &params, false))
			return;
		send_hello(&world.peer);
		if (with_bye)
			send_simple(&world.peer, FELINK_BYE, START_NS, false);
		peer_done(&world.peer);
		(void)serve(context, &world, &answers);
		check_ended_line(context, &world, words, text);
		TEST_CHECK(context, strcmp(world.outcome.end.text,
		    text) == 0, "%s: the first end is \"%s\"", with_bye ?
		    "BYE" : "end of file", world.outcome.end.text);
		world_destroy(&world);
	}
}

/*
 * A breach in a posted write, which gets no reply, is named by its frame
 * once the frame is done, before anything that follows: here end of
 * file.
 */
static void
test_a_breach_in_a_posted_write(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	if (!posting_enabled(context))
		return;
	fe_stub_default_params(&params, UNITS);
	params.credit = 2;
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_access(&world.peer, FE_WRITE, START_NS - 1, BASE + FIFO_OFFSET,
	    4, 1, true);
	peer_done(&world.peer);
	if (serve(context, &world, &answers))
		TEST_CHECK(context, answers.count == 2, "%zu answers",
		    answers.count);
	check_ended_line(context, &world, "protocol-error none none",
	    "ACCESS 3: stamp 4999 ns is before the last completion at 5000 ns");
	world_destroy(&world);
}

/*
 * A yield that breaks the contract ends the run as the funnel's own end,
 * which "ended" names by the frame and the rule.
 */
static void
test_a_breach_in_a_yield(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	send_simple(&world.peer, FELINK_YIELD, START_NS - 1, false);
	peer_done(&world.peer);
	if (serve(context, &world, &answers))
		(void)check_reply(context, &answers, 2, 3, FE_DISCONNECT);
	check_ended_line(context, &world, "protocol-error none none",
	    "YIELD 3: yield at 4999 ns is not one quantum (1000000 ns) after "
	    "the last reply at 5000 ns");
	world_destroy(&world);
}

/*
 * The front end and the program of the threaded cases. The thread plays
 * both against a session that the case's own thread serves; it records
 * what it saw, and the case checks it once the thread has finished.
 */
typedef struct player {
	world_t		*world;
	bool		 failed;	/* a read timed out or a check failed */
	char		 why[128];
	size_t		 control_length;
	char		 control_text[CONTROL_TEXT_MAX];
} player_t;

/*
 * The front end exits: its end of felink closes, which makes the
 * session's sends fail and its next read see end of file. Closing, not
 * shutting down: a wait for room to send sees only the close.
 */
static void
player_close_peer(player_t *player)
{
	(void)close(player->world->peer.fd);
	player->world->peer.fd = -1;
}

/*
 * Give up: note why, close the front end's end and shut the program's,
 * which ends the session.
 */
static void *
player_give_up(player_t *player, const char *why)
{
	player->failed = true;
	(void)strlcpy(player->why, why, sizeof(player->why));
	player_close_peer(player);
	(void)shutdown(player->world->program_fd, SHUT_RDWR);
	return (NULL);
}

static void
player_init(player_t *player, world_t *world)
{
	struct timeval timeout = { .tv_sec = THREAD_TIMEOUT_S };

	bzero(player, sizeof(*player));
	player->world = world;
	(void)setsockopt(world->peer.fd, SOL_SOCKET, SO_RCVTIMEO, &timeout,
	    sizeof(timeout));
	(void)setsockopt(world->program_fd, SOL_SOCKET, SO_RCVTIMEO,
	    &timeout, sizeof(timeout));
}

/* Read the machine's next frame on felink; false on timeout or EOF. */
static bool
player_read_frame(player_t *player, felink_frame_t *frame)
{
	uint8_t bytes[FELINK_MAX_FRAME_BYTES];
	felink_header_t header;
	cm2_error_t error;
	size_t want, have;
	ssize_t got;

	want = FELINK_HEADER_BYTES;
	for (have = 0; have < want;) {
		got = read(player->world->peer.fd, bytes + have, want - have);
		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0)
			return (false);
		have += (size_t)got;
		if (want == FELINK_HEADER_BYTES &&
		    have == FELINK_HEADER_BYTES) {
			if (felink_decode_header(bytes, &header, &error) !=
			    CM2_OK)
				return (false);
			want = header.length;
		}
	}
	return (felink_decode(&header, bytes, 1, frame, &error) == CM2_OK);
}

/* Read the control channel until a line beginning with until arrives. */
static bool
player_read_control(player_t *player, const char *until)
{
	size_t room;
	ssize_t got;

	for (;;) {
		room = sizeof(player->control_text) - 1 -
		    player->control_length;
		if (room == 0)
			return (false);
		got = recv(player->world->program_fd, player->control_text +
		    player->control_length, room, 0);
		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0)
			return (false);
		player->control_length += (size_t)got;
		player->control_text[player->control_length] = '\0';
		if (has_line_starting(player->control_text, until))
			return (true);
	}
}

/* Run the player's thread around one session served here. */
static bool
serve_with_player(test_context_t *context, world_t *world,
    player_t *player, void *(*play)(void *), answers_t *answers)
{
	pthread_t thread;
	bool served;

	if (!TEST_REQUIRE(context, pthread_create(&thread, NULL, play,
	    player) == 0, "no player thread"))
		return (false);
	served = run_session(context, world);
	(void)pthread_join(thread, NULL);
	collect_answers(world, answers);
	collect_control(world);
	TEST_CHECK(context, !player->failed, "the player gave up: %s",
	    player->why);
	return (served && !player->failed);
}

/*
 * "end" while the session waits for the front end, between frames: the
 * wait ends, the run ends at the last completion, "ended" goes out, and
 * the front end, told by the program, says BYE.
 */
static void *
play_end_while_waiting(void *argument)
{
	player_t *player = argument;
	peer_t *peer = &player->world->peer;
	felink_frame_t answer;

	if (!player_read_frame(player, &answer) ||
	    !player_read_frame(player, &answer))
		return (player_give_up(player, "no answer to HELLO or RESET"));
	(void)cm2_socket_send(player->world->program_fd, "end\n", 4);
	if (!player_read_control(player, "ended "))
		return (player_give_up(player, "no \"ended\" after end"));
	send_simple(peer, FELINK_BYE, START_NS + 7, false);
	peer_done(peer);
	return (NULL);
}

static void
test_end_while_waiting(test_context_t *context)
{
	fe_stub_params_t params;
	answers_t answers;
	player_t player;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	send_hello(&world.peer);
	send_reset(&world.peer, START_NS);
	player_init(&player, &world);
	(void)serve_with_player(context, &world, &player,
	    play_end_while_waiting, &answers);
	check_end(context, &world, FE_END_INTERRUPTED, true);
	TEST_CHECK(context, run_end(&world) != NULL &&
	    run_end(&world)->time_ns == START_NS, "END at %llu",
	    run_end(&world) != NULL ?
	    (unsigned long long)run_end(&world)->time_ns : 0ULL);
	TEST_CHECK(context, strcmp(player.control_text,
	    "ended interrupted none none none\n") == 0,
	    "the program read \"%s\"", player.control_text);
	world_destroy(&world);
}

/*
 * An observer that logs its calls, 'b' for before_reply, 'a' for
 * after_reply and 'e' for ended. A before_reply notes the bytes the front
 * end could read then and the reply's time; the after_reply that follows
 * must find more bytes readable and the same time, so the two calls lie
 * on either side of one reply's send.
 */
typedef struct watch_log {
	char		calls[2 * MAX_REPLIES + 2];
	size_t		count;
	int		peer_fd;
	int		readable_before;
	uint64_t	time_before_ns;
	/* The largest step between before_reply times, from HELLO's start. */
	uint64_t	largest_step_ns;
	bool		unpaired;	/* an after_reply broke the rule */
	fe_end_t	why;
	char		reason[FELINK_CONTROL_WORD_MAX];
	bool		ended_with_handle;
} watch_log_t;

/* The bytes waiting to be read on fd, or -1. */
static int
readable_bytes(int fd)
{
	int bytes = 0;

	return (ioctl(fd, FIONREAD, &bytes) == 0 ? bytes : -1);
}

static void
log_call(watch_log_t *log, char call)
{
	if (log->count + 1 < sizeof(log->calls))
		log->calls[log->count++] = call;
}

static void
watch_before_reply(void *context, uint64_t time_ns)
{
	watch_log_t *log = context;

	log_call(log, 'b');
	log->readable_before = readable_bytes(log->peer_fd);
	if (time_ns > log->time_before_ns &&
	    time_ns - log->time_before_ns > log->largest_step_ns)
		log->largest_step_ns = time_ns - log->time_before_ns;
	log->time_before_ns = time_ns;
}

static void
watch_after_reply(void *context, cm2_inspection_t *inspection,
    uint64_t time_ns)
{
	watch_log_t *log = context;

	(void)inspection;
	log_call(log, 'a');
	if (readable_bytes(log->peer_fd) <= log->readable_before ||
	    time_ns != log->time_before_ns)
		log->unpaired = true;
}

static void
watch_ended(void *context, cm2_inspection_t *inspection, fe_end_t why,
    const char *reason)
{
	watch_log_t *log = context;

	log_call(log, 'e');
	log->ended_with_handle = inspection != NULL;
	log->why = why;
	(void)strlcpy(log->reason, reason, sizeof(log->reason));
}

/* The front end's side of each session the observer watches. */
static void
watched_whole_run(world_t *world)
{
	send_hello(&world->peer);
	send_reset(&world->peer, START_NS);
	send_access(&world->peer, FE_WRITE, START_NS + 10, BASE, 4, 0x01020304,
	    false);
	send_access(&world->peer, FE_READ, START_NS + 20, BASE, 4, 0, false);
	send_simple(&world->peer, FELINK_YIELD, START_NS + 20 + QUANTUM_NS,
	    false);
	send_simple(&world->peer, FELINK_BYE, START_NS + 20 + QUANTUM_NS,
	    false);
	peer_done(&world->peer);
}

static void
watched_end_in_a_frame(world_t *world)
{
	/* In the read after the reset. */
	arm_control(world, 1, MOVE_SEND, "end\n");
	send_hello(&world->peer);
	send_reset(&world->peer, START_NS);
	send_access(&world->peer, FE_READ, START_NS + 10, BASE, 4, 0, false);
	send_iack(&world->peer, START_NS + 20, 3);
	send_simple(&world->peer, FELINK_BYE, START_NS + 30, false);
	peer_done(&world->peer);
}

static void
watched_detach(world_t *world)
{
	send_hello(&world->peer);
	send_reset(&world->peer, START_NS);
	send_simple(&world->peer, FELINK_YIELD, START_NS + QUANTUM_NS, false);
	send_simple(&world->peer, FELINK_DETACH, START_NS + QUANTUM_NS, false);
	send_simple(&world->peer, FELINK_BYE, START_NS + QUANTUM_NS, false);
	peer_done(&world->peer);
}

/* A YIELD stamped three seconds on: a breach, which the funnel ends. */
static void
watched_breach(world_t *world)
{
	send_hello(&world->peer);
	send_reset(&world->peer, START_NS);
	send_simple(&world->peer, FELINK_YIELD, START_NS + UINT64_C(3000000000),
	    false);
	send_simple(&world->peer, FELINK_BYE, START_NS, false);
	peer_done(&world->peer);
}

static void
watched_no_hello(world_t *world)
{
	peer_done(&world->peer);
}

/*
 * One session served twice, without an observer and with the logging
 * one: the observer changes no byte the front end or the program
 * receives and no end, it is called around every reply of the run, the
 * one that ends it included, and not around a reply after the end, and
 * it gets ended once, after the reply that carries the end. A session
 * that began no stream ends as not-begun.
 */
static void
test_an_observer_changes_no_reply(test_context_t *context)
{
	static const struct {
		const char	*name;
		void		(*script)(world_t *world);
		const char	*calls;
		fe_end_t	 why;
		const char	*reason;
	} sessions[] = {
		{ "a whole run", watched_whole_run, "babababae", FE_END_EXIT,
		    "exit" },
		{ "an end inside a frame", watched_end_in_a_frame, "babae",
		    FE_END_INTERRUPTED, "interrupted" },
		{ "a DETACH", watched_detach, "babae", FE_END_DETACHED,
		    "detached" },
		{ "a breach", watched_breach, "babae",
		    FE_END_PROTOCOL_ERROR, "protocol-error" },
		{ "no HELLO", watched_no_hello, "e", FE_END_LOST,
		    "not-begun" },
	};
	static answers_t plain_answers, watched_answers;
	static char plain_control[CONTROL_TEXT_MAX];
	fe_stub_params_t params;
	fe_observer_t observer;
	watch_log_t log;
	world_t world;
	fe_end_t plain_why;
	bool served;

	fe_stub_default_params(&params, UNITS);
	for (size_t i = 0; i < CM2_NITEMS(sessions); i++) {
		if (!world_create(context, &world, &params, false))
			return;
		sessions[i].script(&world);
		served = serve(context, &world, &plain_answers);
		plain_why = run_end(&world) != NULL ? run_end(&world)->why :
		    FE_END_EXIT;
		bcopy(world.control_text, plain_control, sizeof(plain_control));
		world_destroy(&world);
		if (!served)
			return;

		if (!world_create(context, &world, &params, false))
			return;
		bzero(&log, sizeof(log));
		log.peer_fd = world.peer.fd;
		log.time_before_ns = START_NS;
		observer = (fe_observer_t){ .before_reply = watch_before_reply,
		    .after_reply = watch_after_reply, .ended = watch_ended,
		    .context = &log };
		world.launch.observer = &observer;
		sessions[i].script(&world);
		served = serve(context, &world, &watched_answers);
		if (!served) {
			world_destroy(&world);
			return;
		}

		TEST_CHECK(context, watched_answers.length ==
		    plain_answers.length && bcmp(watched_answers.bytes,
		    plain_answers.bytes, plain_answers.length) == 0,
		    "%s: the front end received other bytes with the observer",
		    sessions[i].name);
		TEST_CHECK(context, strcmp(world.control_text, plain_control) ==
		    0, "%s: the program read \"%s\" with the observer, \"%s\" "
		    "without", sessions[i].name, world.control_text,
		    plain_control);
		TEST_CHECK(context, run_end(&world) != NULL &&
		    run_end(&world)->why == plain_why && plain_why ==
		    sessions[i].why, "%s: the run ended otherwise: %s",
		    sessions[i].name, world.outcome.end.text);
		TEST_CHECK(context, strcmp(log.calls, sessions[i].calls) == 0,
		    "%s: the observer's calls were \"%s\", expected \"%s\"",
		    sessions[i].name, log.calls, sessions[i].calls);
		TEST_CHECK(context, !log.unpaired, "%s: an after_reply did not "
		    "follow its reply's send", sessions[i].name);
		TEST_CHECK(context, log.largest_step_ns <= QUANTUM_NS +
		    BUS_TIMEOUT_NS, "%s: before_reply's time moved %llu ns at "
		    "once, more than a quantum and a bus timeout",
		    sessions[i].name,
		    (unsigned long long)log.largest_step_ns);
		TEST_CHECK(context, log.ended_with_handle ==
		    (strcmp(sessions[i].reason, "not-begun") != 0),
		    "%s: ended got %s handle", sessions[i].name,
		    log.ended_with_handle ? "a" : "no");
		TEST_CHECK(context, log.why == sessions[i].why &&
		    strcmp(log.reason, sessions[i].reason) == 0,
		    "%s: ended said %s, \"%s\"", sessions[i].name,
		    fe_end_name(log.why), log.reason);
		world_destroy(&world);
	}
}

/* Each break of a launch rule, applied to a good launch. */
static void
unaligned_window(felink_launch_t *launch)
{
	launch->machine.base = BASE + 0x100;
}

static void
window_past_4_gb(felink_launch_t *launch)
{
	launch->machine.base = 0xffff0000u;
}

static void
window_of_other_units(felink_launch_t *launch)
{
	launch->machine.size = FE_UNIT_BYTES;
}

static void
zero_bus_timer(felink_launch_t *launch)
{
	launch->bus_timeout_ns = 0;
}

static void
no_control_channel(felink_launch_t *launch)
{
	launch->control = NULL;
}

/* A launch that breaks a rule serves nothing. */
static void
test_launch_is_checked(test_context_t *context)
{
	static const struct {
		const char	*name;
		void		(*change)(felink_launch_t *);
	} cases[] = {
		{ "an unaligned window", unaligned_window },
		{ "a window past 4 GB", window_past_4_gb },
		{ "a window of other units", window_of_other_units },
		{ "a zero bus timer", zero_bus_timer },
		{ "no control channel", no_control_channel },
	};
	fe_stub_params_t params;
	cm2_error_t error;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		if (!world_create(context, &world, &params, false))
			return;
		cases[i].change(&world.launch);
		cm2_error_clear(&error);
		TEST_CHECK(context, felink_serve(world.cm2_fd, world.funnel,
		    &world.launch, &world.outcome, &error) == CM2_ERR_INVALID,
		    "%s was accepted", cases[i].name);
		world_destroy(&world);
	}
}

/*
 * felink must be non-blocking, so that a front end that stops reading
 * cannot stop the machine inside send(); a blocking one is refused before
 * anything is read.
 */
static void
test_a_blocking_descriptor_is_refused(test_context_t *context)
{
	fe_stub_params_t params;
	cm2_error_t error;
	world_t world;

	fe_stub_default_params(&params, UNITS);
	if (!world_create(context, &world, &params, false))
		return;
	(void)fcntl(world.cm2_fd, F_SETFL,
	    fcntl(world.cm2_fd, F_GETFL) & ~O_NONBLOCK);
	cm2_error_clear(&error);
	TEST_CHECK(context, felink_serve(world.cm2_fd, world.funnel,
	    &world.launch, &world.outcome, &error) == CM2_ERR_INVALID &&
	    strstr(error.message, "non-blocking") != NULL,
	    "a blocking descriptor: \"%s\"", error.message);
	world_destroy(&world);
}

static const test_case_t cases[] = {
	TEST_CASE(test_hello_is_accepted_with_the_image),
	TEST_CASE(test_first_frame_after_hello_is_served),
	TEST_CASE(test_minor_is_negotiated),
	TEST_CASE(test_hello_refusals),
	TEST_CASE(test_any_instruction_time_is_accepted),
	TEST_CASE(test_hello_first_and_once),
	TEST_CASE(test_translation),
	TEST_CASE(test_window_and_modifier_rules),
	TEST_CASE(test_sequence_gap_closes),
	TEST_CASE(test_malformed_frame_closes_at_once),
	TEST_CASE(test_stop_then_disconnect_then_bye),
	TEST_CASE(test_posted_writes_beyond_credit_after_stop),
	TEST_CASE(test_detach_then_bye),
	TEST_CASE(test_end_of_file_is_lost),
	TEST_CASE(test_a_failed_send_loses_felink),
	TEST_CASE(test_frame_after_disconnect_closes),
	TEST_CASE(test_bye_bounds),
	TEST_CASE(test_posting_through_the_session),
	TEST_CASE(test_posted_under_minor_zero),
	TEST_CASE(test_time_limit),
	TEST_CASE(test_end_during_a_frame),
	TEST_CASE(test_end_before_hello),
	TEST_CASE(test_control_channel_closed_while_serving),
	TEST_CASE(test_control_channel_half_closed),
	TEST_CASE(test_malformed_frame_after_ended),
	TEST_CASE(test_malformed_requests),
	TEST_CASE(test_requests_after_the_end_are_not_read),
	TEST_CASE(test_ended_texts),
	TEST_CASE(test_ended_store_lists),
	TEST_CASE(test_time_reports),
	TEST_CASE(test_ended_comes_before_the_reply),
	TEST_CASE(test_time_report_and_ended_on_one_frame),
	TEST_CASE(test_end_while_sending),
	TEST_CASE(test_a_refusal_waits_for_room),
	TEST_CASE(test_a_failed_wait_for_room_loses_felink),
	TEST_CASE(test_short_sends_on_both_channels),
	TEST_CASE(test_a_peer_that_closes_mid_frame),
	TEST_CASE(test_a_failed_report_inside_a_frame),
	TEST_CASE(test_waits_for_room_after_the_end_read_no_request),
	TEST_CASE(test_a_flood_of_end_cannot_hold_off_bye),
	TEST_CASE(test_felink_and_the_channel_take_turns),
	TEST_CASE(test_a_stop_inside_hello),
	TEST_CASE(test_a_breach_in_a_posted_write),
	TEST_CASE(test_a_breach_in_a_yield),
	TEST_CASE(test_end_while_waiting),
	TEST_CASE(test_an_observer_changes_no_reply),
	TEST_CASE(test_end_inside_a_frame),
	TEST_CASE(test_launch_is_checked),
	TEST_CASE(test_a_blocking_descriptor_is_refused),
};

int
main(void)
{
	return (test_main("felink_session", cases, CM2_NITEMS(cases)));
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The felink session over the real machine.
 *
 * The session and fuzz tests serve felink over the stand-in machine of
 * support/fe_stub.h; here the funnel is the one machine_create_unbegun()
 * builds, so the FEBI model computes the disconnected image, the credit
 * and the interrupt levels that cross the wire, and its record is the one
 * the selection of the disconnected image goes into (design-frontend.md
 * 6.5, "Ending a run"; design-febi.md 16.1).
 *
 * Each case writes a QEMU side's frames into one end of a socket pair
 * ahead of the session, as tests/test_felink_session.c does: cm2 only
 * answers, and every stamp is STEP_NS after the one before, longer than
 * the bus timer, so it follows every completion the machine can give,
 * and well within the quantum. Every script ends by shutting the
 * writing side, so a session that reads on after BYE ends instead of
 * waiting. The control channel stays open and sends no request. Each
 * session that begins a stream is recorded, and the recording replayed
 * into a fresh machine, which must give every reply again and leave the
 * same machine record and stop. The recording names
 * the machine by its configuration hash, initial FEBI EEPROM digest and
 * cost model, and a machine built with another EEPROM refuses to replay
 * it.
 *
 * The machine is the 8,192-processor CM-2 of support/machine_drive.h, one
 * FEBI unit at VME 0x800000 answering modifiers 0x39 and 0x3d, behind a
 * 600MP's bus timer with a quantum of 1 ms.
 */

#include <sys/types.h>
#include <sys/socket.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/febi.h>
#include <cm2/inference.h>
#include <cm2/machine.h>
#include <cm2/sha256.h>
#include <cm2/timing.h>

#include "core/machine_impl.h"
#include "febi/febi.h"
#include "felink/felink.h"
#include "felink/session.h"
#include "frontend/frontend.h"
#include "frontend/recording.h"
#include "support/machine_drive.h"
#include "harness.h"
#include "platform/socket.h"

#define BASE		0x800000u
#define UNITS		1
#define AM_MASK		((UINT64_C(1) << 0x39) | (UINT64_C(1) << 0x3d))
#define QUANTUM_NS	1000000
#define START_NS	5000
#define STEP_NS		250000
#define INSTRUCTION_NS	64		/* a sample front-end rate */
#define BUS_TIMEOUT_NS	204800		/* a 600MP's VME bus timer */
#define MICROCYCLES	UINT64_C(10000000)
#define MAX_ANSWERS	32
#define MAX_RECORDS	64
#define MAX_SENT	32

/*
 * The CSR's set-up word with the input-empty enable (bit 8) added: after
 * a reset the input FIFO is empty, so the unit requests interrupt level
 * 3, a request that rests on febi-irq-latched (design-febi.md 9.1).
 */
#define CSR_SETUP_INPUT_EMPTY	(MACHINE_DRIVE_CSR_SETUP | 0x100u)
#define SETUP_LEVEL_BIT		0x04u	/* level 3 */

/*
 * The credit once the set-up word has enabled the HBUS: the input FIFO's
 * guaranteed capacity, 512 less the words in it, none after a reset
 * (design-febi.md 6.5, 7.2). Before it, with the HBUS enable a reset
 * leaves clear (design-febi.md 10.1), a FIFO write is no immediate push,
 * and the credit is zero.
 */
#define SETUP_CREDIT		512u

/*
 * The QEMU side: its socket end, next sequence number and next stamp,
 * and every frame it sent, in order, which the oracle holds the wire and
 * the recording against.
 */
typedef struct peer {
	felink_frame_t	sent[MAX_SENT];
	size_t		sent_count;
	bool		overflow;	/* a script longer than MAX_SENT */
	int		fd;
	uint64_t	next_seq;
	uint64_t	stamp_ns;
} peer_t;

/* One session over a machine, recorded into a temporary file. */
typedef struct world {
	cm2_machine_t		*m;
	fe_funnel_t		*funnel;
	fe_record_ident_t	 ident;
	felink_launch_t		 launch;
	felink_control_t	 control;
	/* The control channel's other end, the program's. */
	int			 program_fd;
	felink_outcome_t	 outcome;
	peer_t			 peer;
	int			 cm2_fd;
	char			 record_path[PATH_MAX];
} world_t;

/* What cm2 sent back, decoded. */
typedef struct answers {
	felink_frame_t	frames[MAX_ANSWERS];
	size_t		count;
	bool		garbage;	/* bytes that are not a whole frame */
} answers_t;

/*
 * Where each answer stands in what cm2 sent back to a script that begins
 * with HELLO and send_reset_and_yield(): HELLO_REPLY, the RESET's REPLY,
 * the yield's, then one REPLY for each synchronous access in turn.
 */
enum {
	ANSWER_HELLO = 0,
	ANSWER_RESET = 1,
	ANSWER_YIELD = 2,
	ANSWER_FIRST_ACCESS = 3
};

/* A recording read back. */
typedef struct recording {
	fe_record_header_t	header;
	fe_record_t		records[MAX_RECORDS];
	size_t			count;
} recording_t;

static bool
posting_enabled(const test_context_t *context)
{
	return (cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_FE_POSTING));
}

static void	check_replay_as(test_context_t *context,
		    const world_t *world, bool synchronous);
static bool	create_replay_machine(test_context_t *context, int fd,
		    cm2_machine_t **m, fe_funnel_t **funnel);
static void	world_destroy(world_t *world);

/* A strict or lenient machine with the context's fast paths. */
static cm2_status_t
create_machine(const test_context_t *context, bool strict,
    cm2_machine_t **m, fe_funnel_t **funnel, cm2_error_t *error)
{
	cm2_machine_params_t params;
	cm2_config_t config;

	machine_drive_config(&config);
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	params.strict = strict;
	return (machine_create_unbegun(&config, &params, m, funnel, error));
}

/* Build a world; on failure, nothing of it is left to destroy. */
static bool
world_create(test_context_t *context, world_t *world, bool strict)
{
	cm2_error_t error;
	int fds[2];

	bzero(world, sizeof(*world));
	world->cm2_fd = -1;
	world->peer.fd = -1;
	world->control.fd = -1;
	world->program_fd = -1;
	world->launch.record_fd = -1;
	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, create_machine(context, strict,
	    &world->m, &world->funnel, &error), CM2_OK, &error))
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
	world->peer.stamp_ns = START_NS;
	if (!TEST_REQUIRE_STATUS(context, cm2_socketpair_stream(fds, &error),
	    CM2_OK, &error)) {
		world_destroy(world);
		return (false);
	}
	felink_control_open(&world->control, fds[0]);
	world->program_fd = fds[1];

	machine_record_ident(world->m, &world->ident);
	world->launch.record_ident = &world->ident;
	world->launch.control = &world->control;
	world->launch.machine.am_mask = AM_MASK;
	world->launch.machine.quantum_ns = QUANTUM_NS;
	world->launch.machine.base = BASE;
	world->launch.machine.size = UNITS * FE_UNIT_BYTES;
	world->launch.bus_timeout_ns = BUS_TIMEOUT_NS;
	world->launch.posting = posting_enabled(context);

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
	cm2_machine_destroy(world->m);
	world->m = NULL;
	world->funnel = NULL;
	if (world->cm2_fd >= 0)
		(void)close(world->cm2_fd);
	if (world->peer.fd >= 0)
		(void)close(world->peer.fd);
	world->cm2_fd = -1;
	world->peer.fd = -1;
	if (world->control.fd >= 0)
		(void)close(world->control.fd);
	if (world->program_fd >= 0)
		(void)close(world->program_fd);
	world->control.fd = -1;
	world->program_fd = -1;
	if (world->record_path[0] != '\0')
		(void)unlink(world->record_path);
	world->record_path[0] = '\0';
}

/* Send a frame with the peer's next sequence number, and keep it. */
static void
peer_send(peer_t *peer, felink_frame_t *frame)
{
	uint8_t bytes[FELINK_MAX_FRAME_BYTES];
	size_t length;

	frame->seq = peer->next_seq++;
	if (peer->sent_count < MAX_SENT)
		peer->sent[peer->sent_count++] = *frame;
	else
		peer->overflow = true;
	length = felink_encode(frame, bytes);
	(void)cm2_socket_send(peer->fd, bytes, length);
}

static void
send_hello(peer_t *peer)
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
	memcpy(frame.u.hello.version, "QEMU machine test", 17);
	peer_send(peer, &frame);
}

/* An access at the peer's stamp, which then moves on by STEP_NS. */
static void
send_access(peer_t *peer, fe_kind_t kind, uint32_t offset, uint32_t data,
    uint8_t level)
{
	felink_frame_t frame;

	bzero(&frame, sizeof(frame));
	frame.type = FELINK_ACCESS;
	frame.u.access.stamp_ns = peer->stamp_ns;
	frame.u.access.kind = kind;
	switch (kind) {
	case FE_READ:
	case FE_WRITE:
		frame.u.access.width = 4;
		frame.u.access.address = BASE + offset;
		frame.u.access.data = data;
		frame.u.access.am = 0x3d;
		break;
	case FE_IACK:
		frame.u.access.width = 1;
		frame.u.access.level = level;
		break;
	case FE_RESET:
		break;
	}
	peer_send(peer, &frame);
	peer->stamp_ns += STEP_NS;
}

/* A posted write of a word to the input FIFO at the peer's stamp. */
static void
send_posted_push(peer_t *peer, uint32_t word)
{
	felink_frame_t frame;

	bzero(&frame, sizeof(frame));
	frame.type = FELINK_ACCESS;
	frame.u.access.stamp_ns = peer->stamp_ns;
	frame.u.access.kind = FE_WRITE;
	frame.u.access.width = 4;
	frame.u.access.address = BASE + MACHINE_DRIVE_FIFO;
	frame.u.access.data = word;
	frame.u.access.am = 0x3d;
	frame.u.access.posted = true;
	peer_send(peer, &frame);
	peer->stamp_ns += STEP_NS;
}

/*
 * The RESET with which QEMU starts the machine, at the stream's start,
 * and the yield one quantum later, which the reset's reply at the start
 * sets; the peer's next stamp is the yield's.
 */
static void
send_reset_and_yield(peer_t *peer)
{
	felink_frame_t frame;

	send_access(peer, FE_RESET, 0, 0, 0);
	bzero(&frame, sizeof(frame));
	frame.type = FELINK_YIELD;
	frame.u.yield.stamp_ns = START_NS + QUANTUM_NS;
	peer_send(peer, &frame);
	peer->stamp_ns = START_NS + QUANTUM_NS;
}

/* DETACH or BYE at time_ns. */
static void
send_end(peer_t *peer, felink_type_t type, uint64_t time_ns)
{
	felink_frame_t frame;

	bzero(&frame, sizeof(frame));
	frame.type = type;
	if (type == FELINK_DETACH) {
		frame.u.detach.stamp_ns = time_ns;
		frame.u.detach.reason = FELINK_DETACH_COMPLETION;
	} else {
		frame.u.bye.final_ns = time_ns;
	}
	peer_send(peer, &frame);
}

/* The script is complete: cm2 reads end of file after it. */
static void
peer_done(peer_t *peer)
{
	(void)shutdown(peer->fd, SHUT_WR);
}

/* Serve the session, then collect everything cm2 sent. */
static bool
serve(test_context_t *context, world_t *world, answers_t *answers)
{
	uint8_t bytes[MAX_ANSWERS * FELINK_HELLO_REPLY_BYTES];
	felink_header_t header;
	size_t length, offset;
	cm2_error_t error;
	ssize_t got;

	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, felink_serve(world->cm2_fd,
	    world->funnel, &world->launch, &world->outcome, &error), CM2_OK,
	    &error))
		return (false);
	(void)close(world->cm2_fd);
	world->cm2_fd = -1;

	length = 0;
	while (length < sizeof(bytes)) {
		got = read(world->peer.fd, bytes + length,
		    sizeof(bytes) - length);
		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0)
			break;
		length += (size_t)got;
	}

	bzero(answers, sizeof(*answers));
	for (offset = 0; offset < length && answers->count < MAX_ANSWERS;) {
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
	return (TEST_REQUIRE(context, !answers->garbage,
	    "cm2 sent bytes that are not a frame"));
}

/*
 * Read the recording back: its header, then whole records up to the end
 * of the file. A short header or record, a read error, a record that
 * does not decode and a recording longer than MAX_RECORDS each fail the
 * read, saying which.
 */
static bool
read_recording(test_context_t *context, const char *path,
    recording_t *recording)
{
	uint8_t header[FE_RECORD_HEADER_BYTES], bytes[FE_RECORD_BYTES];
	cm2_error_t error;
	cm2_status_t status;
	bool complete;
	ssize_t got;
	int fd;

	bzero(recording, sizeof(*recording));
	fd = open(path, O_RDONLY);
	if (!TEST_REQUIRE(context, fd >= 0, "cannot reopen the recording"))
		return (false);

	got = read(fd, header, sizeof(header));
	complete = TEST_REQUIRE(context, got == (ssize_t)sizeof(header),
	    "recording header: read %zd bytes", got);
	if (complete) {
		cm2_error_clear(&error);
		status = fe_record_header_decode(header, &recording->header, NULL,
		    &error);
		complete = TEST_REQUIRE_STATUS(context, status, CM2_OK,
		    &error);
	}

	while (complete) {
		got = read(fd, bytes, sizeof(bytes));
		if (got == 0)
			break;		/* the end of the file, after a record */
		if (!TEST_REQUIRE(context, got > 0, "record %zu: read error",
		    recording->count) ||
		    !TEST_REQUIRE(context, got == (ssize_t)sizeof(bytes),
		    "record %zu: a short read of %zd bytes", recording->count,
		    got) ||
		    !TEST_REQUIRE(context, recording->count < MAX_RECORDS,
		    "the recording holds more than %d records", MAX_RECORDS)) {
			complete = false;
			break;
		}
		cm2_error_clear(&error);
		status = fe_record_decode(bytes,
		    &recording->records[recording->count], &error);
		complete = TEST_REQUIRE_STATUS(context, status, CM2_OK,
		    &error);
		if (complete)
			recording->count++;
	}
	(void)close(fd);
	return (complete);
}

/* Whether the machine's record holds the selection of the image. */
static bool
image_selected(test_context_t *context, cm2_machine_t *m)
{
	cm2_inference_record_t record;
	cm2_error_t error;

	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, machine_inferences(m, &record,
	    &error), CM2_OK, &error))
		return (false);
	return (cm2_inference_exercised(&record,
	    CM2_INFERENCE_FEBI_DISCONNECTED_IMAGE, NULL));
}

/*
 * Whether a recorded request is the one the peer sent: an ACCESS with
 * the frame's stamp and fields, its address translated to the unit and
 * offset in the window, or a YIELD with the frame's stamp and no pause
 * requested.
 */
static bool
request_matches(const fe_record_t *record, const felink_frame_t *frame)
{
	const felink_access_t *sent = &frame->u.access;
	const fe_access_t *kept = &record->u.access;
	uint32_t window_offset;

	if (frame->type == FELINK_YIELD)
		return (record->type == FE_RECORD_YIELD &&
		    record->u.yield.stamp_ns == frame->u.yield.stamp_ns &&
		    record->u.yield.pausable == frame->u.yield.pausable &&
		    !record->u.yield.pause);
	if (record->type != FE_RECORD_ACCESS ||
	    kept->stamp_ns != sent->stamp_ns || kept->kind != sent->kind ||
	    kept->width != sent->width || kept->level != sent->level ||
	    kept->data != sent->data || kept->posted != sent->posted)
		return (false);
	if (sent->kind != FE_READ && sent->kind != FE_WRITE)
		return (kept->unit == 0 && kept->offset == 0);
	window_offset = sent->address - BASE;
	return (kept->unit == window_offset / FE_UNIT_BYTES &&
	    kept->offset == window_offset % FE_UNIT_BYTES);
}

/* Whether a REPLY on the wire carries every field of a recorded one. */
static bool
reply_matches(const felink_reply_t *sent, const fe_reply_t *kept)
{
	return (sent->completion_ns == kept->completion_ns &&
	    sent->status == kept->status && sent->data == kept->data &&
	    sent->credit == kept->credit &&
	    sent->irq_levels == kept->irq_levels &&
	    sent->pause == kept->pause);
}

/*
 * The script, the wire and the recording correspond one to one. The
 * HELLO_REPLY answers HELLO and carries the FEBI model's disconnected
 * image. Then, for each frame the peer sent, in order:
 *  - while the run goes on, an ACCESS or a YIELD is the recording's next
 *    request. A posted write has no reply anywhere. Any other request is
 *    followed in the recording by its REPLY, which the wire's next answer
 *    carries field by field under the frame's sequence number, or by END
 *    when it ended the run, and then the wire answers it DISCONNECT;
 *  - once the run has ended nothing more is recorded, a posted write is
 *    dropped, and every other request is answered DISCONNECT;
 *  - DETACH and BYE get no answer and no record of their own.
 * The recording then holds END and nothing after it, and the wire holds
 * nothing more, so a request or answer missing on either side fails.
 */
static void
check_wire_is_recorded(test_context_t *context, const world_t *world,
    const answers_t *answers)
{
	const felink_frame_t *sent = world->peer.sent;
	const felink_hello_reply_t *hello_reply;
	recording_t recording;
	fe_image_t image;
	size_t record = 0, answer = ANSWER_HELLO + 1;

	if (!TEST_REQUIRE(context, !world->peer.overflow &&
	    world->peer.sent_count > 0 && sent[0].type == FELINK_HELLO,
	    "the script does not begin with HELLO") ||
	    !TEST_REQUIRE(context, answers->count > 0 &&
	    answers->frames[ANSWER_HELLO].type == FELINK_HELLO_REPLY &&
	    answers->frames[ANSWER_HELLO].seq == sent[0].seq,
	    "no HELLO_REPLY to HELLO") ||
	    !read_recording(context, world->record_path, &recording))
		return;
	hello_reply = &answers->frames[ANSWER_HELLO].u.hello_reply;
	febi_disconnected_image(&image);
	TEST_CHECK(context, hello_reply->status == FELINK_ACCEPTED &&
	    memcmp(&hello_reply->image, &image, sizeof(image)) == 0,
	    "HELLO_REPLY does not carry the FEBI's disconnected image");
	TEST_CHECK(context, recording.header.stream.route ==
	    FE_ROUTE_FULL_SYSTEM && recording.header.stream.start_ns ==
	    START_NS, "the recording's stream: route %d, start %llu",
	    (int)recording.header.stream.route,
	    (unsigned long long)recording.header.stream.start_ns);

	for (size_t n = 1; n < world->peer.sent_count; n++) {
		const felink_frame_t *frame = &sent[n];
		const felink_frame_t *reply;
		bool going;

		if (frame->type != FELINK_ACCESS &&
		    frame->type != FELINK_YIELD)
			continue;
		going = record < recording.count &&
		    recording.records[record].type != FE_RECORD_END;
		if (going) {
			if (!TEST_REQUIRE(context, request_matches(
			    &recording.records[record], frame), "frame %zu "
			    "(seq %llu) is not record %zu", n,
			    (unsigned long long)frame->seq, record))
				return;
			record++;
		}
		if (frame->type == FELINK_ACCESS && frame->u.access.posted)
			continue;

		if (!TEST_REQUIRE(context, answer < answers->count,
		    "frame %zu (seq %llu) got no answer", n,
		    (unsigned long long)frame->seq))
			return;
		reply = &answers->frames[answer++];
		if (!TEST_REQUIRE(context, reply->type == FELINK_REPLY &&
		    reply->seq == frame->seq, "answer %zu is %s seq %llu, not "
		    "the REPLY to seq %llu", answer - 1,
		    felink_type_name((uint8_t)reply->type),
		    (unsigned long long)reply->seq,
		    (unsigned long long)frame->seq) ||
		    !TEST_REQUIRE(context, record < recording.count,
		    "the recording ends without END"))
			return;
		if (going && recording.records[record].type ==
		    FE_RECORD_REPLY) {
			TEST_CHECK(context, reply_matches(&reply->u.reply,
			    &recording.records[record].u.reply), "answer %zu "
			    "differs from record %zu", answer - 1, record);
			record++;
		} else {
			TEST_CHECK(context, recording.records[record].type ==
			    FE_RECORD_END && reply->u.reply.status ==
			    FE_DISCONNECT, "answer %zu: %s where the run had "
			    "ended", answer - 1,
			    fe_status_name(reply->u.reply.status));
		}
	}
	TEST_CHECK(context, record + 1 == recording.count &&
	    recording.records[record].type == FE_RECORD_END,
	    "%zu records; record %zu, after the script, is not the last or "
	    "not END", recording.count, record);
	TEST_CHECK(context, answer == answers->count, "%zu answers, %zu of "
	    "them for the script", answers->count, answer);
}

/*
 * Replay the world's recording into a fresh machine of the same kind,
 * plainly and with every posted write sent synchronously: each must give
 * every reply again and leave the same end, stop record (code, cycle and
 * time) and machine record, the selection of the disconnected image
 * included. A stop is never after END.
 */
static void
check_replay(test_context_t *context, const world_t *world)
{
	check_replay_as(context, world, false);
	check_replay_as(context, world, true);
}

static void
check_replay_as(test_context_t *context, const world_t *world,
    bool synchronous)
{
	cm2_inference_record_t recorded, replayed;
	cm2_machine_stop_t stop_a, stop_b;
	fe_replay_options_t options;
	fe_divergence_t divergence;
	const fe_end_info_t *end_a, *end_b;
	fe_funnel_t *funnel;
	cm2_machine_t *m;
	cm2_error_t error;
	cm2_status_t status_a, status_b;
	int fd;

	fd = open(world->record_path, O_RDONLY);
	if (!TEST_REQUIRE(context, fd >= 0, "cannot reopen the recording"))
		return;
	if (!create_replay_machine(context, fd, &m, &funnel)) {
		(void)close(fd);
		return;
	}
	bzero(&options, sizeof(options));
	machine_drive_replay_options(m, &options);
	options.synchronous = synchronous;
	TEST_CHECK(context, fe_replay(funnel, fd, &options, &divergence) ==
	    CM2_OK, "%s replay: %s", synchronous ? "synchronous" : "plain",
	    divergence.error.message);
	(void)close(fd);

	end_a = fe_ended(world->funnel);
	end_b = fe_ended(funnel);
	TEST_CHECK(context, end_a != NULL && end_b != NULL &&
	    end_a->why == end_b->why && end_a->stop_code == end_b->stop_code &&
	    end_a->time_ns == end_b->time_ns, "replay ended another way");
	status_a = cm2_machine_stop(world->m, &stop_a, &error);
	cm2_error_clear(&error);
	status_b = cm2_machine_stop(m, &stop_b, &error);
	cm2_error_clear(&error);
	TEST_CHECK(context, status_a == status_b && (status_a != CM2_OK ||
	    (cm2_machine_stop_code(&stop_a) == cm2_machine_stop_code(&stop_b) &&
	    stop_a.cycle == stop_b.cycle && stop_a.time_ns == stop_b.time_ns)),
	    "replay left another stop record");
	if (status_a == CM2_OK && end_a != NULL)
		TEST_CHECK(context, stop_a.time_ns <= end_a->time_ns, "the "
		    "stop at %llu ns follows END at %llu ns",
		    (unsigned long long)stop_a.time_ns,
		    (unsigned long long)end_a->time_ns);
	if (TEST_REQUIRE_STATUS(context, machine_inferences(world->m,
	    &recorded, &error), CM2_OK, &error) &&
	    TEST_REQUIRE_STATUS(context, machine_inferences(m, &replayed,
	    &error), CM2_OK, &error))
		TEST_CHECK(context, memcmp(&recorded, &replayed,
		    sizeof(recorded)) == 0, "replay left another machine "
		    "record");
	cm2_machine_destroy(m);
}

/*
 * The machine to replay the recording open on fd into, built from the
 * recording's header alone, as "cm2-emu replay" builds it: its
 * configuration and its run parameters, the strict switch among them,
 * with the context's fast paths, which cannot change the run.
 */
static bool
create_replay_machine(test_context_t *context, int fd, cm2_machine_t **m,
    fe_funnel_t **funnel)
{
	uint8_t bytes[FE_RECORD_HEADER_BYTES];
	cm2_machine_params_t params;
	fe_record_header_t header;
	cm2_config_t config;
	cm2_error_t error;

	cm2_error_clear(&error);
	if (!TEST_REQUIRE(context, pread(fd, bytes, sizeof(bytes), 0) ==
	    (ssize_t)sizeof(bytes), "the recording has no whole header") ||
	    !TEST_REQUIRE_STATUS(context, fe_record_header_decode(bytes,
	    &header, &config, &error), CM2_OK, &error))
		return (false);
	machine_params_of_recording(&header.ident, &params);
	params.fastpaths = context->fastpaths;
	return (TEST_REQUIRE_STATUS(context, machine_create_unbegun(&config,
	    &params, m, funnel, &error), CM2_OK, &error));
}

/* The run ended for why, and the record holds the selection or not. */
static void
check_end(test_context_t *context, world_t *world, fe_end_t why,
    bool selected)
{
	const fe_end_info_t *end = fe_ended(world->funnel);

	if (!TEST_REQUIRE(context, end != NULL, "the run did not end (%s)",
	    world->outcome.end.text))
		return;
	TEST_CHECK(context, end->why == why, "ended %s, expected %s: %s",
	    fe_end_name(end->why), fe_end_name(why), end->error.message);
	TEST_CHECK(context, image_selected(context, world->m) == selected,
	    "ended %s: the record %s the disconnected image's selection",
	    fe_end_name(end->why), selected ? "lacks" : "holds");
}

/*
 * A session that QEMU ends with BYE: the image is not selected. On the
 * way the CSR's set-up word with the input-empty enable makes the unit
 * request level 3, which the write's reply and a read's carry and an
 * acknowledge at level 3 claims.
 */
static void
test_exit_selects_nothing(test_context_t *context)
{
	/* The answers to the three accesses, in the order they are sent. */
	const size_t setup = ANSWER_FIRST_ACCESS, hstat = setup + 1,
	    iack = setup + 2;
	answers_t answers;
	world_t world;

	if (!world_create(context, &world, false))
		return;
	send_hello(&world.peer);
	send_reset_and_yield(&world.peer);
	send_access(&world.peer, FE_WRITE, MACHINE_DRIVE_CSR,
	    CSR_SETUP_INPUT_EMPTY, 0);
	send_access(&world.peer, FE_READ, MACHINE_DRIVE_HSTAT, 0, 0);
	send_access(&world.peer, FE_IACK, 0, 0, 3);
	send_end(&world.peer, FELINK_BYE, world.peer.stamp_ns);
	peer_done(&world.peer);
	if (serve(context, &world, &answers) && TEST_REQUIRE(context,
	    answers.count == iack + 1, "%zu answers", answers.count)) {
		TEST_CHECK(context, answers.frames[setup].u.reply.irq_levels ==
		    SETUP_LEVEL_BIT &&
		    answers.frames[hstat].u.reply.irq_levels ==
		    SETUP_LEVEL_BIT, "levels 0x%02x and 0x%02x after the "
		    "set-up", answers.frames[setup].u.reply.irq_levels,
		    answers.frames[hstat].u.reply.irq_levels);
		TEST_CHECK(context, answers.frames[iack].u.reply.status ==
		    FE_OK, "the acknowledge at level 3: %s",
		    fe_status_name(answers.frames[iack].u.reply.status));
		TEST_CHECK(context, answers.frames[setup].u.reply.credit ==
		    (posting_enabled(context) ? SETUP_CREDIT : 0),
		    "credit %u after the set-up",
		    answers.frames[setup].u.reply.credit);
		check_wire_is_recorded(context, &world, &answers);
	}
	check_end(context, &world, FE_END_EXIT, false);
	check_replay(context, &world);
	world_destroy(&world);
}

/*
 * With posting on, the credit the FEBI computes crosses the wire: zero in
 * HELLO_REPLY, before the set-up word, the FIFO's capacity in the set-up
 * write's reply, and one less once a posted word is in the FIFO, which
 * gets no reply. Replay with the posted word sent synchronously agrees.
 */
static void
test_posted_write_crosses_the_wire(test_context_t *context)
{
	/* The answers to the two synchronous accesses; the post has none. */
	const size_t setup = ANSWER_FIRST_ACCESS, hstat = setup + 1;
	answers_t answers;
	world_t world;

	if (!posting_enabled(context) || !world_create(context, &world, false))
		return;
	send_hello(&world.peer);
	send_reset_and_yield(&world.peer);
	send_access(&world.peer, FE_WRITE, MACHINE_DRIVE_CSR,
	    CSR_SETUP_INPUT_EMPTY, 0);
	send_posted_push(&world.peer, 0x12345678);
	send_access(&world.peer, FE_READ, MACHINE_DRIVE_HSTAT, 0, 0);
	send_end(&world.peer, FELINK_BYE, world.peer.stamp_ns);
	peer_done(&world.peer);
	if (serve(context, &world, &answers) && TEST_REQUIRE(context,
	    answers.count == hstat + 1, "%zu answers", answers.count)) {
		const felink_hello_reply_t *hello =
		    &answers.frames[ANSWER_HELLO].u.hello_reply;

		TEST_CHECK(context, hello->credit == 0 &&
		    hello->window_count == UNITS,
		    "HELLO_REPLY: credit %u, %u windows", hello->credit,
		    hello->window_count);
		TEST_CHECK(context, answers.frames[setup].u.reply.credit ==
		    SETUP_CREDIT && answers.frames[hstat].u.reply.credit ==
		    SETUP_CREDIT - 1, "credits %u and %u around the posted "
		    "word", answers.frames[setup].u.reply.credit,
		    answers.frames[hstat].u.reply.credit);
		check_wire_is_recorded(context, &world, &answers);
	}
	check_end(context, &world, FE_END_EXIT, false);
	check_replay(context, &world);
	world_destroy(&world);
}

/*
 * In strict mode the level 3 request the set-up word makes rests on
 * febi-irq-latched, which the record lacks, so collecting the levels for
 * the write's reply stops the run (design-febi.md 9.1): the write gets
 * DISCONNECT, and QEMU answers from the disconnected image. The record
 * holds the selection although strict mode refuses every other entry, and
 * the selection, and whatever QEMU sends next (after_stop: BYE, or a
 * DETACH, which the session takes as a frame out of place once the run
 * has ended), leave the strict stop as the run's end and as the machine's
 * stop record, at the write's stamp.
 */
static void
check_strict_stop(test_context_t *context, felink_type_t after_stop)
{
	const uint32_t strict_code = CM2_STOP_CODE(CM2_STOP_FEBI,
	    FEBI_STOP_STRICT_INFERENCE);
	const uint64_t write_ns = START_NS + QUANTUM_NS;
	const fe_end_info_t *end;
	cm2_machine_stop_t stop;
	answers_t answers;
	cm2_error_t error;
	world_t world;

	if (!world_create(context, &world, true))
		return;
	send_hello(&world.peer);
	send_reset_and_yield(&world.peer);
	send_access(&world.peer, FE_WRITE, MACHINE_DRIVE_CSR,
	    CSR_SETUP_INPUT_EMPTY, 0);
	send_end(&world.peer, after_stop, write_ns);
	peer_done(&world.peer);
	if (serve(context, &world, &answers) && TEST_REQUIRE(context,
	    answers.count == ANSWER_FIRST_ACCESS + 1, "%zu answers",
	    answers.count)) {
		const felink_reply_t *setup =
		    &answers.frames[ANSWER_FIRST_ACCESS].u.reply;

		TEST_CHECK(context, setup->status == FE_DISCONNECT,
		    "the stopped write's reply: %s",
		    fe_status_name(setup->status));
		check_wire_is_recorded(context, &world, &answers);
	}
	check_end(context, &world, FE_END_STOP, true);
	end = fe_ended(world.funnel);
	TEST_CHECK(context, end != NULL && end->stop_code == strict_code &&
	    end->time_ns == write_ns, "the strict stop: 0x%08x at %llu ns",
	    end != NULL ? end->stop_code : 0,
	    end != NULL ? (unsigned long long)end->time_ns : 0);
	cm2_error_clear(&error);
	if (TEST_REQUIRE_STATUS(context, cm2_machine_stop(world.m, &stop,
	    &error), CM2_OK, &error))
		TEST_CHECK(context, cm2_machine_stop_code(&stop) ==
		    strict_code && stop.time_ns == write_ns, "the stop record "
		    "0x%08x at %llu ns, not the strict stop",
		    cm2_machine_stop_code(&stop),
		    (unsigned long long)stop.time_ns);
	check_replay(context, &world);
	world_destroy(&world);
}

static void
test_strict_stop_selects_the_image(test_context_t *context)
{
	check_strict_stop(context, FELINK_BYE);
}

/* A DETACH after the stop changes neither the end nor the stop record. */
static void
test_strict_stop_outlasts_a_detach(test_context_t *context)
{
	check_strict_stop(context, FELINK_DETACH);
}

/*
 * The answers to a script of HELLO, the RESET, the yield and one read of
 * the CSR: HELLO_REPLY and three REPLYs, the read's OK, whatever QEMU
 * did after it. Every frame before the read is answered, so the read
 * stands in the script where its answer stands among the answers.
 */
static bool
check_read_answered(test_context_t *context, const world_t *world,
    const answers_t *answers)
{
	const felink_frame_t *read = &world->peer.sent[ANSWER_FIRST_ACCESS];
	const felink_frame_t *reply;

	if (!TEST_REQUIRE(context, answers->count == ANSWER_FIRST_ACCESS + 1,
	    "%zu answers to a script with one read", answers->count))
		return (false);
	reply = &answers->frames[ANSWER_FIRST_ACCESS];
	return (TEST_REQUIRE(context, read->type == FELINK_ACCESS &&
	    read->u.access.kind == FE_READ && reply->type == FELINK_REPLY &&
	    reply->seq == read->seq && reply->u.reply.status == FE_OK,
	    "the read's answer: %s seq %llu status %s",
	    felink_type_name((uint8_t)reply->type),
	    (unsigned long long)reply->seq,
	    fe_status_name(reply->u.reply.status)));
}

/*
 * QEMU rejects the reply to a read and detaches at the read's stamp; it
 * answers from the image from then on, so the record holds the
 * selection.
 */
static void
test_detach_selects_the_image(test_context_t *context)
{
	answers_t answers;
	world_t world;
	uint64_t read_ns;

	if (!world_create(context, &world, false))
		return;
	send_hello(&world.peer);
	send_reset_and_yield(&world.peer);
	read_ns = world.peer.stamp_ns;
	send_access(&world.peer, FE_READ, MACHINE_DRIVE_CSR, 0, 0);
	send_end(&world.peer, FELINK_DETACH, read_ns);
	send_end(&world.peer, FELINK_BYE, read_ns);
	peer_done(&world.peer);
	if (serve(context, &world, &answers) &&
	    check_read_answered(context, &world, &answers))
		check_wire_is_recorded(context, &world, &answers);
	check_end(context, &world, FE_END_DETACHED, true);
	check_replay(context, &world);
	world_destroy(&world);
}

/* The channel ends without BYE: the record holds the selection. */
static void
test_lost_channel_selects_the_image(test_context_t *context)
{
	answers_t answers;
	world_t world;

	if (!world_create(context, &world, false))
		return;
	send_hello(&world.peer);
	send_reset_and_yield(&world.peer);
	send_access(&world.peer, FE_READ, MACHINE_DRIVE_CSR, 0, 0);
	peer_done(&world.peer);
	if (serve(context, &world, &answers) &&
	    check_read_answered(context, &world, &answers))
		check_wire_is_recorded(context, &world, &answers);
	check_end(context, &world, FE_END_LOST, true);
	check_replay(context, &world);
	world_destroy(&world);
}

/*
 * A run that ends before its stream begins selects nothing: here the
 * channel ends before HELLO, and the stream never begins.
 */
static void
test_end_before_hello_selects_nothing(test_context_t *context)
{
	answers_t answers;
	world_t world;

	if (!world_create(context, &world, false))
		return;
	peer_done(&world.peer);
	if (serve(context, &world, &answers))
		TEST_CHECK(context, answers.count == 0 &&
		    !world.outcome.accepted, "%zu answers to no HELLO",
		    answers.count);
	check_end(context, &world, FE_END_LOST, false);
	world_destroy(&world);
}

/*
 * The native stream serves no image: a strict machine stopped by the
 * FEBI through the native API (the set-up word's request, as above)
 * records no selection.
 */
static void
test_native_stop_selects_nothing(test_context_t *context)
{
	cm2_machine_params_t params;
	cm2_machine_reply_t reply;
	const fe_end_info_t *end;
	cm2_config_t config;
	cm2_machine_t *m;
	cm2_error_t error;

	machine_drive_config(&config);
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	params.strict = true;
	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_create(&config,
	    &params, &m, &error), CM2_OK, &error))
		return;
	TEST_CHECK_STATUS(context, cm2_machine_write(m, 0, MACHINE_DRIVE_CSR,
	    CSR_SETUP_INPUT_EMPTY, &reply, &error), CM2_OK, &error);
	end = fe_ended(machine_funnel(m));
	TEST_CHECK(context, reply.run == CM2_MACHINE_STOPPED &&
	    end != NULL && end->why == FE_END_STOP, "the native write did "
	    "not stop the run");
	TEST_CHECK(context, !image_selected(context, m), "a native stream's "
	    "stop selected the disconnected image");
	cm2_machine_destroy(m);
}

/*
 * A recording names the machine it ran on: the header holds the
 * configuration's hash and the initial digest of the empty-log EEPROM
 * the machine was built with. A replay into a machine built with another
 * EEPROM input is refused before the first access, naming both digests,
 * and leaves that machine's stream unbegun.
 */
static void
test_replay_refuses_another_eeprom(test_context_t *context)
{
	char recorded_hex[CM2_SHA256_HEX_SIZE], replay_hex[CM2_SHA256_HEX_SIZE];
	cm2_machine_identity_t recorded_identity;
	cm2_sha256_digest_t config_digest;
	cm2_febi_eeprom_image_t image;
	cm2_machine_params_t params;
	fe_replay_options_t options;
	fe_divergence_t divergence;
	cm2_config_t config;
	recording_t recording;
	answers_t answers;
	fe_funnel_t *funnel;
	cm2_machine_t *m;
	cm2_error_t error;
	world_t world;
	int fd;

	if (!world_create(context, &world, false))
		return;
	send_hello(&world.peer);
	send_reset_and_yield(&world.peer);
	send_end(&world.peer, FELINK_BYE, world.peer.stamp_ns);
	peer_done(&world.peer);
	machine_drive_config(&config);
	cm2_error_clear(&error);
	if (!serve(context, &world, &answers) ||
	    !TEST_REQUIRE_STATUS(context, cm2_config_hash(&config,
	    context->fastpaths, &config_digest, &error), CM2_OK, &error) ||
	    !read_recording(context, world.record_path, &recording)) {
		world_destroy(&world);
		return;
	}
	cm2_machine_identity(world.m, &recorded_identity);
	TEST_CHECK(context, bcmp(recording.header.ident.config_sha256,
	    config_digest.bytes, sizeof(config_digest.bytes)) == 0,
	    "the header does not name the configuration hash");
	TEST_CHECK(context, bcmp(recording.header.ident.febi_eeprom_sha256,
	    recorded_identity.febi_eeprom_digest.bytes,
	    sizeof(recorded_identity.febi_eeprom_digest.bytes)) == 0,
	    "the header does not name the empty log's digest");

	memset(image.bytes, 0x5a, sizeof(image.bytes));
	cm2_sha256(image.bytes, sizeof(image.bytes), context->fastpaths,
	    &image.digest);
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	params.febi_eeprom = &image;
	if (!TEST_REQUIRE_STATUS(context, machine_create_unbegun(&config,
	    &params, &m, &funnel, &error), CM2_OK, &error)) {
		world_destroy(&world);
		return;
	}
	fd = open(world.record_path, O_RDONLY);
	if (TEST_REQUIRE(context, fd >= 0, "cannot reopen the recording")) {
		bzero(&options, sizeof(options));
		machine_drive_replay_options(m, &options);
		cm2_sha256_format_hex(&recorded_identity.febi_eeprom_digest,
		    recorded_hex);
		cm2_sha256_format_hex(&image.digest, replay_hex);
		TEST_CHECK(context, fe_replay(funnel, fd, &options,
		    &divergence) == CM2_ERR_MISMATCH &&
		    divergence.failure == FE_REPLAY_REFUSED &&
		    strstr(divergence.error.message, recorded_hex) != NULL &&
		    strstr(divergence.error.message, replay_hex) != NULL,
		    "replay with another EEPROM: %s",
		    divergence.error.message);
		TEST_CHECK(context, fe_ended(funnel) == NULL &&
		    fe_last_completion(funnel) == 0,
		    "the refused replay began its stream");
		(void)close(fd);
	}
	cm2_machine_destroy(m);
	world_destroy(&world);
}

static const test_case_t cases[] = {
	TEST_CASE(test_replay_refuses_another_eeprom),
	TEST_CASE(test_exit_selects_nothing),
	TEST_CASE(test_posted_write_crosses_the_wire),
	TEST_CASE(test_strict_stop_selects_the_image),
	TEST_CASE(test_strict_stop_outlasts_a_detach),
	TEST_CASE(test_detach_selects_the_image),
	TEST_CASE(test_lost_channel_selects_the_image),
	TEST_CASE(test_end_before_hello_selects_nothing),
	TEST_CASE(test_native_stop_selects_nothing),
};

int
main(void)
{
	return (test_main("felink_machine", cases, CM2_NITEMS(cases)));
}

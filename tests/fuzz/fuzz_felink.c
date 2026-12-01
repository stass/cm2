/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Fuzz target for the felink codec, the session, the control channel and
 * the contract funnel.
 *
 * An input is a 20-byte control block that scripts the stub machine
 * behind the funnel and the program on the control channel, then the
 * bytes the program sends, then the bytes a hostile front end sends:
 *
 *   0       units, (byte & 3) + 1
 *   1       bit 0 posting on, bit 1 posted writes accepted, bit 2 the
 *           program sends "end" at the operation in byte 14, bit 3
 *           recording, bit 4 the program closes its end after its bytes
 *   2..3    posting credit, little-endian
 *   4, 5    stall and bus-error windows: byte * 1 KB below 64, else none
 *   6, 7    interrupt levels (bit 7 dropped) and vector
 *   8..11   the time of the machine's stop in ns; all ones for none
 *   12..13  how late the stall window's cycles end, in units of 16 ns
 *   14      the operation at which the program sends "end"
 *   15      trace allowance in units of 32 bytes; 0 for none
 *   16..17  how many program bytes follow the block, little-endian, at
 *           most PROGRAM_MAX
 *   18      the time-report interval in units of 100 us; 0 for none
 *   19      reserved
 *
 * Both byte streams are written into socket pairs whose buffers hold all
 * of them and everything the machine sends back, and the front end's
 * writing side is shut, so the session reads end of file after its bytes
 * and the single-threaded target cannot block. The launch is the one
 * tests/test_felink_session.c uses, with the units byte 0 gives: a window
 * at VME 0x800000 answering modifiers 0x39 and 0x3d, a quantum of 1 ms
 * and the 600MP's bus timer. The session takes any instruction time a
 * HELLO brings.
 *
 * Besides "no crash, no sanitizer report", every input must end in a
 * well-formed outcome:
 * - the session returns CM2_OK and every message it leaves is printable;
 * - an accepted session ended its run, with a reason from 1 to 6, and a
 *   refused one began none;
 * - everything the machine sent on felink decodes as whole frames: at
 *   most one HELLO_REPLY, first, then REPLYs with increasing sequence
 *   numbers;
 * - everything it sent on the control channel is whole lines of
 *   printable ASCII within the line limit: "time" reports, increasing,
 *   then, unless the program closed its end, exactly one "ended", last,
 *   whose reason is the run's END reason, or not-begun for a session
 *   that began no stream;
 * - the disconnected image was selected at most once, and never by a
 *   session that began no stream or whose front end exited;
 * - a recorded session replays, on a fresh stub with the same script and
 *   no program, with no divergence and the same number of selections,
 *   unless its trace allowance could not admit the header, when the
 *   recording is empty and its end says it is not whole.
 */

#include <sys/types.h>
#include <sys/socket.h>

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/cdefs.h>
#include <cm2/error.h>

#include "felink/control.h"
#include "felink/felink.h"
#include "felink/session.h"
#include "frontend/frontend.h"
#include "frontend/port.h"
#include "support/fe_stub.h"
#include "support/machine_drive.h"
#include "fuzz.h"
#include "platform/socket.h"

#define CONTROL_BYTES		20
/* At most this many program bytes, and front-end bytes after them. */
#define PROGRAM_MAX		8192
#define STREAM_MAX		65536
/*
 * Socket buffers that hold the whole stream and every reply: each frame
 * of at least 24 bytes gets at most one 40-byte reply, and HELLO (112
 * bytes) one of 296; and on the control channel, a time report per frame
 * and one "ended".
 */
#define SOCKET_BUFFER_BYTES	(1 << 20)

#define BASE			0x800000u
#define AM_MASK			((UINT64_C(1) << 0x39) | (UINT64_C(1) << 0x3d))
#define QUANTUM_NS		1000000
#define BUS_TIMEOUT_NS		204800	/* a 600MP's VME bus timer */
#define REPORT_UNIT_NS		100000
#define COST_MODEL_VERSION	1
#define EEPROM_DIGEST_BYTE	0xee	/* every byte of the EEPROM digest */

#define FLAG_POSTING		0x01
#define FLAG_ACCEPT_POSTS	0x02
#define FLAG_END		0x04
#define FLAG_RECORD		0x08
#define FLAG_CLOSE_PROGRAM	0x10

typedef struct script {
	fe_stub_params_t	params;
	int			program_fd;	/* the program's end */
	uint64_t		end_at;
	uint64_t		report_interval_ns;
	size_t			program_bytes;
	bool			posting;
	bool			end;
	bool			record;
	bool			close_program;
} script_t;

static void	check_answers(int fd, uint16_t minor);
static void	check_control(int fd, const script_t *script,
		    const felink_outcome_t *outcome, const fe_end_info_t *end);
static void	check_recording_empty(int record_fd);
static void	check_replay(const script_t *script, int record_fd,
		    uint64_t selections);
static void	fail_input(const char *what, const char *message)
		    CM2_NORETURN;
static void	make_funnel(fe_stub_t *stub, const fe_stub_params_t *params,
		    fe_funnel_t **funnel);
static void	open_channel(int fds[2]);
static void	read_script(const uint8_t *control, script_t *script);
static void	send_end(void *context, uint64_t operations);
static void	send_stream(int fd, const uint8_t *bytes, size_t length,
		    bool shut);
static bool	text_is_clean(const char *text, size_t limit);

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const fe_end_info_t *end;
	felink_control_t control;
	felink_outcome_t outcome;
	fe_record_ident_t ident;
	felink_launch_t launch;
	fe_funnel_t *funnel;
	cm2_error_t error;
	script_t script;
	fe_stub_t stub;
	int fds[2], control_fds[2], record_fds[2];
	const uint8_t *stream;
	size_t stream_bytes;
	bool recording_whole;

	if (size < CONTROL_BYTES)
		return (0);
	read_script(data, &script);
	if (script.program_bytes > PROGRAM_MAX ||
	    script.program_bytes > size - CONTROL_BYTES)
		return (0);
	stream = data + CONTROL_BYTES + script.program_bytes;
	stream_bytes = size - CONTROL_BYTES - script.program_bytes;
	if (stream_bytes > STREAM_MAX)
		return (0);

	machine_drive_config_ident(&ident);
	ident.cost_model_version = COST_MODEL_VERSION;
	memset(ident.febi_eeprom_sha256, EEPROM_DIGEST_BYTE,
	    sizeof(ident.febi_eeprom_sha256));
	open_channel(control_fds);
	script.program_fd = control_fds[1];
	make_funnel(&stub, &script.params, &funnel);
	open_channel(fds);
	cm2_error_clear(&error);
	if (cm2_socket_nonblocking(fds[0], &error) != CM2_OK)
		fail_input("cannot make felink non-blocking", error.message);
	send_stream(fds[1], stream, stream_bytes, true);
	send_stream(control_fds[1], data + CONTROL_BYTES,
	    script.program_bytes, script.close_program);
	felink_control_open(&control, control_fds[0]);

	bzero(&launch, sizeof(launch));
	launch.control = &control;
	launch.machine.am_mask = AM_MASK;
	launch.machine.quantum_ns = QUANTUM_NS;
	launch.machine.base = BASE;
	launch.machine.size = (uint32_t)fe_units(funnel) * FE_UNIT_BYTES;
	launch.bus_timeout_ns = BUS_TIMEOUT_NS;
	launch.report_interval_ns = script.report_interval_ns;
	launch.posting = script.posting;
	launch.record_fd = -1;
	record_fds[1] = -1;
	if (script.record) {
		/* The session writes into [0]; replay reads from [1]. */
		open_channel(record_fds);
		launch.record_ident = &ident;
		launch.record_fd = record_fds[0];
	}

	cm2_error_clear(&error);
	if (felink_serve(fds[0], funnel, &launch, &outcome, &error) != CM2_OK)
		fail_input("the session refused its launch", error.message);
	if (outcome.end.reason == NULL)
		fail_input("the session ended with no end recorded", "");
	if (!text_is_clean(outcome.end.text, sizeof(outcome.end.text)))
		fail_input("the end's text is not printable", "");

	end = fe_ended(funnel);
	if (outcome.accepted && outcome.refused)
		fail_input("HELLO both accepted and refused", "");
	if (outcome.accepted && end == NULL)
		fail_input("an accepted session left its run going", "");
	if (end != NULL && (end->why < FE_END_EXIT || end->why > FE_END_LOST))
		fail_input("the run ended for no reason", "");
	if (end != NULL && !text_is_clean(end->error.message,
	    sizeof(end->error.message)))
		fail_input("the end's message is not printable", "");
	if (outcome.clock_clean && !outcome.have_final)
		fail_input("a clean clock without BYE", "");
	recording_whole = end != NULL && end->recording.status == CM2_OK;
	if (stub.image_selections > 1 || (stub.image_selections == 1 &&
	    (!outcome.accepted || end->why == FE_END_EXIT)))
		fail_input("the disconnected image was selected out of turn",
		    "");

	(void)close(fds[0]);
	check_answers(fds[1], outcome.accepted ? outcome.minor : FELINK_MINOR);
	(void)close(fds[1]);
	(void)close(control_fds[0]);
	check_control(control_fds[1], &script, &outcome, end);
	(void)close(control_fds[1]);

	if (record_fds[1] >= 0) {
		fe_funnel_free(funnel);		/* closes record_fds[0] */
		funnel = NULL;
		if (outcome.accepted && recording_whole)
			check_replay(&script, record_fds[1],
			    stub.image_selections);
		else if (outcome.accepted)
			check_recording_empty(record_fds[1]);
		(void)close(record_fds[1]);
	}
	fe_funnel_free(funnel);
	return (0);
}

static void
read_script(const uint8_t *control, script_t *script)
{
	uint32_t stop_at;

	bzero(script, sizeof(*script));
	script->program_fd = -1;
	fe_stub_default_params(&script->params, (uint8_t)((control[0] & 3) + 1));
	script->posting = (control[1] & FLAG_POSTING) != 0;
	script->params.accept_posts = (control[1] & FLAG_ACCEPT_POSTS) != 0;
	script->end = (control[1] & FLAG_END) != 0;
	script->record = (control[1] & FLAG_RECORD) != 0;
	script->close_program = (control[1] & FLAG_CLOSE_PROGRAM) != 0;
	script->params.credit = (uint32_t)control[2] |
	    (uint32_t)control[3] << 8;
	if (control[4] < FE_STUB_WINDOWS)
		script->params.stall_window = (uint32_t)control[4] << 10;
	if (control[5] < FE_STUB_WINDOWS)
		script->params.berr_window = (uint32_t)control[5] << 10;
	script->params.irq_levels = control[6] & FE_IRQ_LEVEL_MASK;
	script->params.irq_at_ns = 0;
	script->params.vector = control[7];
	stop_at = (uint32_t)control[8] | (uint32_t)control[9] << 8 |
	    (uint32_t)control[10] << 16 | (uint32_t)control[11] << 24;
	if (stop_at != UINT32_MAX)
		script->params.stop_at_ns = stop_at;
	script->params.stall_ns = 16 * ((uint64_t)control[12] |
	    (uint64_t)control[13] << 8);
	script->end_at = control[14];
	if (control[15] != 0)
		script->params.trace_allowance = 32 * (uint64_t)control[15];
	script->program_bytes = (size_t)control[16] |
	    (size_t)control[17] << 8;
	script->report_interval_ns = REPORT_UNIT_NS * (uint64_t)control[18];
	if (script->end) {
		script->params.on_operation = send_end;
		script->params.hook_context = script;
	}
}

/* The program's "end", sent while the machine serves a frame. */
static void
send_end(void *context, uint64_t operations)
{
	const script_t *script = context;

	if (operations == script->end_at && !script->close_program)
		(void)cm2_socket_send(script->program_fd, "end\n", 4);
}

static void
make_funnel(fe_stub_t *stub, const fe_stub_params_t *params,
    fe_funnel_t **funnel)
{
	cm2_error_t error;
	fe_port_t port;

	fe_stub_init(stub, params);
	fe_stub_port(stub, &port);
	cm2_error_clear(&error);
	if (fe_funnel_create(&port, funnel, &error) != CM2_OK)
		fail_input("cannot make the funnel", error.message);
}

/*
 * A socket pair whose buffers hold a whole session: fds[0] is the
 * machine's end (felink, the control channel, or the recording it
 * writes), fds[1] the target's, which never blocks.
 */
static void
open_channel(int fds[2])
{
	const int buffer = SOCKET_BUFFER_BYTES;
	cm2_error_t error;

	cm2_error_clear(&error);
	if (cm2_socketpair_stream(fds, &error) != CM2_OK)
		fail_input("cannot make the socket pair", error.message);
	for (int i = 0; i < 2; i++) {
		if (setsockopt(fds[i], SOL_SOCKET, SO_SNDBUF, &buffer,
		    sizeof(buffer)) != 0 || setsockopt(fds[i], SOL_SOCKET,
		    SO_RCVBUF, &buffer, sizeof(buffer)) != 0)
			fail_input("cannot size the socket buffers",
			    strerror(errno));
	}
	if (fcntl(fds[1], F_SETFL, O_NONBLOCK) != 0)
		fail_input("cannot make the target's end non-blocking",
		    strerror(errno));
}

/* Write bytes whole into fd and, when shut is set, shut its writing. */
static void
send_stream(int fd, const uint8_t *bytes, size_t length, bool shut)
{
	size_t sent;
	ssize_t got;

	for (sent = 0; sent < length; sent += (size_t)got) {
		got = cm2_socket_send(fd, bytes + sent, length - sent);
		if (got < 0 && errno == EINTR)
			got = 0;
		else if (got <= 0)
			fail_input("the socket buffer does not hold the input",
			    strerror(errno));
	}
	if (shut && shutdown(fd, SHUT_WR) != 0)
		fail_input("cannot shut a writing side", strerror(errno));
}

/* Read everything fd holds into bytes; the length read. */
static size_t
read_all(int fd, uint8_t *bytes, size_t size)
{
	size_t length;
	ssize_t got;

	length = 0;
	while (length < size) {
		got = read(fd, bytes + length, size - length);
		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0)
			break;
		length += (size_t)got;
	}
	return (length);
}

static void
check_answers(int fd, uint16_t minor)
{
	static uint8_t bytes[SOCKET_BUFFER_BYTES];
	felink_header_t header;
	felink_frame_t frame;
	cm2_error_t error;
	size_t length, offset;
	uint64_t last_seq;

	length = read_all(fd, bytes, sizeof(bytes));
	last_seq = 0;
	for (offset = 0; offset < length; offset += header.length) {
		/* A frame cut short sets no message: the cleared one stands. */
		cm2_error_clear(&error);
		if (length - offset < FELINK_HEADER_BYTES ||
		    felink_decode_header(bytes + offset, &header, &error) !=
		    CM2_OK || length - offset < header.length ||
		    felink_decode(&header, bytes + offset, minor, &frame,
		    &error) != CM2_OK)
			fail_input("the machine sent something that is not a "
			    "frame", error.message);
		if (frame.type == FELINK_HELLO_REPLY ? offset != 0 :
		    frame.type != FELINK_REPLY)
			fail_input("the machine sent a frame out of place",
			    felink_type_name((uint8_t)frame.type));
		if (frame.seq <= last_seq)
			fail_input("the machine's replies go back in sequence",
			    "");
		last_seq = frame.seq;
	}
}

/*
 * The reports on the control channel: whole printable lines within the
 * limit, "time" reports with increasing times, and one "ended", last,
 * naming the run's end; a program that closed its end may have stopped
 * the reports anywhere.
 */
static void
check_control(int fd, const script_t *script, const felink_outcome_t *outcome,
    const fe_end_info_t *end)
{
	static uint8_t bytes[SOCKET_BUFFER_BYTES];
	char expected[64];
	unsigned long long ns, last_ns;
	size_t length, start, line_end;
	bool ended;

	length = read_all(fd, bytes, sizeof(bytes) - 1);
	bytes[length] = '\0';
	ended = false;
	last_ns = 0;
	for (start = 0; start < length; start = line_end + 1) {
		const char *line = (const char *)bytes + start;

		for (line_end = start; line_end < length &&
		    bytes[line_end] != '\n'; line_end++) {
			if (bytes[line_end] < 0x20 || bytes[line_end] > 0x7e)
				fail_input("a report is not printable", line);
		}
		if (line_end == length)
			fail_input("a report has no line feed", line);
		if (line_end - start + 1 > FELINK_CONTROL_LINE_MAX)
			fail_input("a report is longer than a line", "");
		if (ended)
			fail_input("a report follows \"ended\"", line);
		if (strncmp(line, "time ", 5) == 0) {
			ns = strtoull(line + 5, NULL, 10);
			if (ns <= last_ns && last_ns != 0)
				fail_input("time reports go back", line);
			last_ns = ns;
			continue;
		}
		if (strncmp(line, "ended ", 6) != 0)
			fail_input("the session wrote another report", line);
		ended = true;
		(void)snprintf(expected, sizeof(expected), "ended %s ",
		    outcome->accepted ? fe_end_name(end->why) : "not-begun");
		if (strncmp(line, expected, strlen(expected)) != 0)
			fail_input("\"ended\" names another end", line);
	}
	if (!ended && !script->close_program)
		fail_input("the session wrote no \"ended\"", "");
}

/*
 * A recorded session whose recording is not whole ended before its header
 * was admitted to the trace allowance: the funnel wrote nothing, not even
 * END.
 */
static void
check_recording_empty(int record_fd)
{
	uint8_t byte;
	ssize_t got;

	do {
		got = read(record_fd, &byte, 1);
	} while (got < 0 && errno == EINTR);
	if (got != 0)
		fail_input("a recording that is not whole has bytes", "");
}

static void
check_replay(const script_t *script, int record_fd, uint64_t selections)
{
	fe_replay_options_t options;
	fe_divergence_t divergence;
	fe_record_ident_t ident;
	fe_funnel_t *funnel;
	fe_stub_params_t params;
	fe_stub_t stub;

	params = script->params;
	params.on_operation = NULL;
	params.hook_context = NULL;
	make_funnel(&stub, &params, &funnel);
	bzero(&options, sizeof(options));
	machine_drive_config_ident(&ident);
	bcopy(ident.config_sha256, options.config_sha256,
	    sizeof(options.config_sha256));
	options.cost_model_version = COST_MODEL_VERSION;
	options.run = ident.run;
	memset(options.febi_eeprom_sha256, EEPROM_DIGEST_BYTE,
	    sizeof(options.febi_eeprom_sha256));
	bzero(&divergence, sizeof(divergence));
	if (fe_replay(funnel, record_fd, &options, &divergence) != CM2_OK)
		fail_input("the recording does not replay",
		    divergence.error.message);
	if (stub.image_selections != selections)
		fail_input("replay selected the disconnected image another "
		    "number of times", "");
	fe_funnel_free(funnel);
}

/* Say why the input fails, for the one who reproduces it, and abort. */
static void
fail_input(const char *what, const char *message)
{
	(void)fprintf(stderr, "fuzz_felink: %s: %s\n", what, message);
	abort();
}

/* Empty, or one printable line. */
static bool
text_is_clean(const char *text, size_t limit)
{
	size_t length = strnlen(text, limit);

	if (length == limit)
		return (false);
	for (size_t i = 0; i < length; i++) {
		unsigned char byte = (unsigned char)text[i];

		if (byte < 0x20 || byte > 0x7e)
			return (false);
	}
	return (true);
}

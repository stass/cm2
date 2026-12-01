/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The control channel (felink/control.h).
 *
 * Reading keeps the bytes received but not yet taken as lines in one
 * buffer of FELINK_CONTROL_LINE_MAX bytes. A line is taken only once its
 * line feed has arrived, and validated whole before it is acted on, so a
 * request split across reads is never seen in part. A buffer that fills
 * without a line feed holds a line longer than the limit, which is
 * malformed whatever follows.
 *
 * Writing formats each report into one buffer and sends it whole. The
 * descriptor is the program's socket, whose blocking flag the program may
 * have set either way, so a send that finds no room waits in poll() for
 * it rather than failing.
 */

#include <sys/types.h>

#include <errno.h>
#include <inttypes.h>
#include <poll.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include <cm2/sha256.h>

#include "core/internal.h"
#include "felink/control.h"

/* The requests, by the word that names each. */
static const struct {
	const char		*word;
	felink_request_t	 request;
} request_words[] = {
	{ "pause", FELINK_REQUEST_PAUSE },
	{ "check", FELINK_REQUEST_CHECK },
	{ "end", FELINK_REQUEST_END },
};

static void	format_store(const felink_store_digests_t *store,
		    char word[FELINK_STORE_WORD_MAX]);
static bool	parse_request(const char *line, size_t length,
		    felink_request_t *request);
static void	refuse_line(felink_control_t *control, const char *line,
		    size_t length);
static bool	send_line(felink_control_t *control, const char *format, ...)
		    CM2_PRINTFLIKE(2, 3);
static bool	send_whole(felink_control_t *control, const char *bytes,
		    size_t length);
static void	take_bytes(felink_control_t *control, size_t count);

void
felink_control_open(felink_control_t *control, int fd)
{
	bzero(control, sizeof(*control));
	control->io = &felink_system_io;
	control->fd = fd;
	control->reading = FELINK_READING_OPEN;
	control->write_failed = false;
}

bool
felink_control_reading(const felink_control_t *control)
{
	return (control->reading == FELINK_READING_OPEN);
}

bool
felink_control_write_failed(const felink_control_t *control)
{
	return (control->write_failed);
}

void
felink_control_receive(felink_control_t *control)
{
	ssize_t got;

	if (control->reading != FELINK_READING_OPEN ||
	    control->length == sizeof(control->buffer))
		return;
	got = control->io->recv(control->io->context, control->fd,
	    control->buffer + control->length,
	    sizeof(control->buffer) - control->length);
	if (got < 0 && (errno == EINTR || felink_io_would_block(errno)))
		return;
	if (got <= 0) {
		/* End of file, or a read error: the requests have ended. */
		control->reading = FELINK_READING_CLOSED;
		return;
	}
	control->length += (size_t)got;
}

felink_control_line_t
felink_control_next(felink_control_t *control, felink_request_t *request)
{
	const char *newline;
	size_t length;

	switch (control->reading) {
	case FELINK_READING_OPEN:
		break;
	case FELINK_READING_REFUSED:
		return (FELINK_LINE_MALFORMED);
	case FELINK_READING_CLOSED:
		return (FELINK_LINE_CLOSED);
	}

	newline = memchr(control->buffer, '\n', control->length);
	if (newline == NULL) {
		if (control->length < sizeof(control->buffer))
			return (FELINK_LINE_NONE);
		/* A full buffer without a line feed: a line over the limit. */
		refuse_line(control, control->buffer, control->length);
		return (FELINK_LINE_MALFORMED);
	}

	length = (size_t)(newline - control->buffer);
	if (!parse_request(control->buffer, length, request)) {
		refuse_line(control, control->buffer, length);
		return (FELINK_LINE_MALFORMED);
	}
	take_bytes(control, length + 1);
	return (FELINK_LINE_REQUEST);
}

void
felink_control_refuse(felink_control_t *control, felink_request_t request)
{
	for (size_t i = 0; i < CM2_NITEMS(request_words); i++) {
		const char *word = request_words[i].word;

		if (request_words[i].request == request) {
			refuse_line(control, word, strlen(word));
			return;
		}
	}
	cm2_fatal("control channel: request %d has no word", (int)request);
}

void
felink_control_shown(const felink_control_t *control,
    char word[FELINK_CONTROL_WORD_MAX])
{
	felink_control_escape(control->shown, control->shown_length, word);
}

void
felink_control_escape(const char *text, size_t length,
    char word[FELINK_CONTROL_WORD_MAX])
{
	static const char hex[] = "0123456789abcdef";
	size_t used;

	if (length == 0) {
		(void)strcpy(word, "none");
		return;
	}
	if (length > FELINK_CONTROL_TEXT_MAX)
		length = FELINK_CONTROL_TEXT_MAX;

	used = 0;
	for (size_t i = 0; i < length; i++) {
		unsigned char byte = (unsigned char)text[i];

		if (byte >= 0x21 && byte <= 0x7e && byte != '\\') {
			word[used++] = (char)byte;
			continue;
		}
		word[used++] = '\\';
		word[used++] = 'x';
		word[used++] = hex[byte >> 4];
		word[used++] = hex[byte & 0x0f];
	}
	word[used] = '\0';

	/* The word "none" means no value, so a text that reads so cannot. */
	if (strcmp(word, "none") == 0)
		(void)strcpy(word, "\\x6eone");
}

bool
felink_control_report_version(felink_control_t *control)
{
	return (send_line(control, "cm2-control %d", FELINK_CONTROL_VERSION));
}

bool
felink_control_report_ready(felink_control_t *control,
    const cm2_sha256_digest_t *config_hash)
{
	char hex[CM2_SHA256_HEX_SIZE];

	cm2_sha256_format_hex(config_hash, hex);
	return (send_line(control, "ready %s none", hex));
}

bool
felink_control_report_time(felink_control_t *control, uint64_t ns)
{
	return (send_line(control, "time %" PRIu64, ns));
}

bool
felink_control_report_ended(felink_control_t *control, const char *reason,
    const uint32_t *code, const felink_store_digests_t *store,
    const char *text)
{
	char store_word[FELINK_STORE_WORD_MAX], code_word[16];
	char text_word[FELINK_CONTROL_WORD_MAX];

	if (code != NULL)
		(void)snprintf(code_word, sizeof(code_word), "%" PRIu32, *code);
	else
		(void)strcpy(code_word, "none");
	if (store != NULL)
		format_store(store, store_word);
	else
		(void)strcpy(store_word, "none");
	if (text != NULL)
		felink_control_escape(text, strlen(text), text_word);
	else
		(void)strcpy(text_word, "none");
	return (send_line(control, "ended %s %s %s %s", reason, code_word,
	    store_word, text_word));
}

bool
felink_control_report_warning(felink_control_t *control, const char *text)
{
	char text_word[FELINK_CONTROL_WORD_MAX];

	felink_control_escape(text, strlen(text), text_word);
	return (send_line(control, "warning %s", text_word));
}

bool
felink_control_report_end(felink_control_t *control, bool have_final,
    uint64_t final_ns, bool clean)
{
	char final_word[24];

	if (have_final)
		(void)snprintf(final_word, sizeof(final_word), "%" PRIu64,
		    final_ns);
	else
		(void)strcpy(final_word, "none");
	return (send_line(control, "end %s %s", final_word,
	    clean ? "clean" : "unclean"));
}

/*
 * STORE's word: each digest in lowercase hexadecimal, in sequencer order,
 * joined by commas. The count is the caller's to keep in range.
 */
static void
format_store(const felink_store_digests_t *store,
    char word[FELINK_STORE_WORD_MAX])
{
	char *next = word;

	if (store->count < 1 || store->count > FELINK_STORE_DIGESTS_MAX)
		cm2_fatal("control channel: %" PRIu32 " store digests, not 1 "
		    "to %d", store->count, FELINK_STORE_DIGESTS_MAX);
	for (uint32_t i = 0; i < store->count; i++) {
		if (i > 0)
			*next++ = ',';
		/* 64 digits and a NUL, which the next comma overwrites. */
		cm2_sha256_format_hex(&store->digest[i], next);
		next += CM2_SHA256_HEX_SIZE - 1;
	}
}

/*
 * A request is exactly one of the request words: no other byte, so a
 * second word, a doubled or trailing space, a tab or any byte outside
 * printable ASCII makes the line malformed.
 */
static bool
parse_request(const char *line, size_t length, felink_request_t *request)
{
	for (size_t i = 0; i < CM2_NITEMS(request_words); i++) {
		const char *word = request_words[i].word;

		if (strlen(word) == length && memcmp(word, line, length) == 0) {
			*request = request_words[i].request;
			return (true);
		}
	}
	return (false);
}

/* Keep the malformed line's first bytes for the diagnostic; stop reading. */
static void
refuse_line(felink_control_t *control, const char *line, size_t length)
{
	control->shown_length = length < sizeof(control->shown) ? length :
	    sizeof(control->shown);
	bcopy(line, control->shown, control->shown_length);
	control->reading = FELINK_READING_REFUSED;
}

/* Drop the first count bytes of the buffer, a line and its line feed. */
static void
take_bytes(felink_control_t *control, size_t count)
{
	control->length -= count;
	bcopy(control->buffer + count, control->buffer, control->length);
}

/*
 * Format one report and send it with its line feed. Every report's words
 * are bounded (an escaped text is at most FELINK_CONTROL_WORD_MAX - 1
 * bytes), so a line that would not fit is the machine's own bug.
 */
static bool
send_line(felink_control_t *control, const char *format, ...)
{
	char line[FELINK_CONTROL_LINE_MAX + 1];
	va_list arguments;
	int length;

	if (control->write_failed)
		return (false);

	va_start(arguments, format);
	length = vsnprintf(line, sizeof(line) - 1, format, arguments);
	va_end(arguments);
	if (length < 0 || (size_t)length + 1 > FELINK_CONTROL_LINE_MAX)
		cm2_fatal("control channel: a report of %d bytes passes the "
		    "line limit", length);
	line[length] = '\n';

	if (!send_whole(control, line, (size_t)length + 1)) {
		/* The program cannot hear the machine: the channel ended. */
		control->write_failed = true;
		if (control->reading == FELINK_READING_OPEN)
			control->reading = FELINK_READING_CLOSED;
		return (false);
	}
	return (true);
}

/*
 * Send every byte, waiting for room when the socket has none. A send
 * that fails otherwise, the program having gone (EPIPE, ECONNRESET) or
 * any other error, or a wait that fails, ends the channel. The wait is
 * for the program alone: a report is for the program, so nothing else
 * can be done for it while the program does not read.
 */
static bool
send_whole(felink_control_t *control, const char *bytes, size_t length)
{
	const felink_io_t *io = control->io;
	struct pollfd poll_fd = { .fd = control->fd, .events = POLLOUT };
	ssize_t sent;

	while (length > 0) {
		sent = io->send(io->context, control->fd, bytes, length);
		if (sent > 0) {
			bytes += sent;
			length -= (size_t)sent;
			continue;
		}
		if (sent < 0 && errno == EINTR)
			continue;
		if (sent < 0 && felink_io_would_block(errno)) {
			if (io->poll(io->context, &poll_fd, 1, -1) < 0 &&
			    errno != EINTR)
				return (false);
			continue;
		}
		return (false);
	}
	return (true);
}

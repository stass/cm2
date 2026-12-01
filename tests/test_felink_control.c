/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Tests of the control channel's reader and writer (felink/control.h),
 * through a real socket pair: the test writes what a program would send
 * into one end and reads what the machine reports from it, and the
 * channel under test holds the other end.
 */

#include <sys/types.h>
#include <sys/socket.h>

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/error.h>
#include <cm2/sha256.h>

#include "core/machine_sizes.h"
#include "felink/control.h"
#include "harness.h"
#include "platform/socket.h"

/* A channel under test and the program's end of its socket pair. */
typedef struct channel {
	felink_control_t	control;
	int			program_fd;
} channel_t;

static bool
channel_open(test_context_t *context, channel_t *channel)
{
	cm2_error_t error;
	int fds[2];

	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, cm2_socketpair_stream(fds, &error),
	    CM2_OK, &error))
		return (false);
	felink_control_open(&channel->control, fds[0]);
	channel->program_fd = fds[1];
	return (true);
}

static void
channel_close(channel_t *channel)
{
	if (channel->control.fd >= 0)
		(void)close(channel->control.fd);
	if (channel->program_fd >= 0)
		(void)close(channel->program_fd);
	channel->control.fd = -1;
	channel->program_fd = -1;
}

/* What the program sends: length bytes, written whole. */
static void
program_send(channel_t *channel, const char *bytes, size_t length)
{
	(void)cm2_socket_send(channel->program_fd, bytes, length);
}

/*
 * Receive what the program has sent and take one line: the outcome, and
 * the request when there is one.
 */
static felink_control_line_t
take_line(channel_t *channel, felink_request_t *request)
{
	felink_control_receive(&channel->control);
	return (felink_control_next(&channel->control, request));
}

/* Everything the machine reported, up to size - 1 bytes, NUL-terminated. */
static size_t
program_read(channel_t *channel, char *text, size_t size)
{
	size_t length = 0;
	ssize_t got;

	(void)shutdown(channel->control.fd, SHUT_WR);
	while (length + 1 < size) {
		got = read(channel->program_fd, text + length,
		    size - 1 - length);
		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0)
			break;
		length += (size_t)got;
	}
	text[length] = '\0';
	return (length);
}

/* Each request word, and two in one read, come out in order. */
static void
test_requests_are_read(test_context_t *context)
{
	static const struct {
		const char		*line;
		felink_request_t	 request;
	} requests[] = {
		{ "pause\n", FELINK_REQUEST_PAUSE },
		{ "check\n", FELINK_REQUEST_CHECK },
		{ "end\n", FELINK_REQUEST_END },
	};
	felink_request_t request;
	channel_t channel;

	for (size_t i = 0; i < CM2_NITEMS(requests); i++) {
		if (!channel_open(context, &channel))
			return;
		program_send(&channel, requests[i].line,
		    strlen(requests[i].line));
		TEST_CHECK(context, take_line(&channel, &request) ==
		    FELINK_LINE_REQUEST && request == requests[i].request,
		    "%s was not read as its request", requests[i].line);
		channel_close(&channel);
	}

	if (!channel_open(context, &channel))
		return;
	program_send(&channel, "check\nend\n", 10);
	TEST_CHECK(context, take_line(&channel, &request) ==
	    FELINK_LINE_REQUEST && request == FELINK_REQUEST_CHECK,
	    "the first of two lines");
	TEST_CHECK(context, felink_control_next(&channel.control, &request) ==
	    FELINK_LINE_REQUEST && request == FELINK_REQUEST_END,
	    "the second of two lines");
	TEST_CHECK(context, felink_control_next(&channel.control, &request) ==
	    FELINK_LINE_NONE, "a third line from nothing");
	channel_close(&channel);
}

/* A line split across reads is taken only once its line feed arrives. */
static void
test_a_split_line_waits_for_its_end(test_context_t *context)
{
	felink_request_t request;
	channel_t channel;

	if (!channel_open(context, &channel))
		return;
	program_send(&channel, "en", 2);
	TEST_CHECK(context, take_line(&channel, &request) == FELINK_LINE_NONE,
	    "half a line was taken");
	program_send(&channel, "d\n", 2);
	TEST_CHECK(context, take_line(&channel, &request) ==
	    FELINK_LINE_REQUEST && request == FELINK_REQUEST_END,
	    "the completed line was not taken");
	channel_close(&channel);
}

/*
 * Each malformed line stops reading and keeps its first bytes for the
 * diagnostic: an unknown word, an empty line, a tab, two spaces, a
 * missing or an extra word, a byte 0x7f, and a line of 2,049 bytes with
 * its line feed.
 */
static void
test_malformed_lines(test_context_t *context)
{
	static const struct {
		const char	*name;
		const char	*line;
		const char	*shown;
	} cases[] = {
		{ "an unknown word", "stop\n", "stop" },
		{ "begin, which is no request", "begin\n", "begin" },
		{ "an empty line", "\n", "none" },
		{ "a tab", "end\t\n", "end\\x09" },
		{ "two spaces", "end  x\n", "end\\x20\\x20x" },
		{ "an extra word", "end now\n", "end\\x20now" },
		{ "a leading space", " end\n", "\\x20end" },
		{ "a byte 0x7f", "en\x7f\n", "en\\x7f" },
		{ "a carriage return", "end\r\n", "end\\x0d" },
		{ "a backslash", "e\\d\n", "e\\x5cd" },
	};
	char shown[FELINK_CONTROL_WORD_MAX];
	felink_request_t request;
	channel_t channel;

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		if (!channel_open(context, &channel))
			return;
		program_send(&channel, cases[i].line, strlen(cases[i].line));
		program_send(&channel, "end\n", 4);
		TEST_CHECK(context, take_line(&channel, &request) ==
		    FELINK_LINE_MALFORMED, "%s was accepted", cases[i].name);
		felink_control_shown(&channel.control, shown);
		TEST_CHECK(context, strcmp(shown, cases[i].shown) == 0,
		    "%s shown as \"%s\", expected \"%s\"", cases[i].name,
		    shown, cases[i].shown);
		TEST_CHECK(context, felink_control_next(&channel.control,
		    &request) == FELINK_LINE_MALFORMED &&
		    !felink_control_reading(&channel.control),
		    "%s: reading went on after it", cases[i].name);
		TEST_CHECK(context,
		    !felink_control_write_failed(&channel.control),
		    "%s ended the channel, which still reports", cases[i].name);
		channel_close(&channel);
	}
}

/*
 * The limit is 2,048 bytes with the line feed. 2,047 bytes without one
 * are a line still arriving: nothing to take yet, and reading goes on.
 * Their line feed completes the longest line, which is read whole and is
 * malformed only for its words. 2,048 bytes without a line feed are a
 * line over the limit, refused before any line feed arrives. Each
 * malformed line shows its first 64 bytes.
 */
static void
test_line_length_limit(test_context_t *context)
{
	char line[FELINK_CONTROL_LINE_MAX], shown[FELINK_CONTROL_WORD_MAX];
	felink_request_t request;
	channel_t channel;

	memset(line, 'x', sizeof(line));
	if (!channel_open(context, &channel))
		return;
	program_send(&channel, line, FELINK_CONTROL_LINE_MAX - 1);
	TEST_CHECK(context, take_line(&channel, &request) == FELINK_LINE_NONE &&
	    felink_control_reading(&channel.control),
	    "2,047 bytes without a line feed were not left to arrive");
	program_send(&channel, "\n", 1);
	TEST_CHECK(context, take_line(&channel, &request) ==
	    FELINK_LINE_MALFORMED, "the line of 2,048 bytes with its line "
	    "feed was not read whole");
	felink_control_shown(&channel.control, shown);
	TEST_CHECK(context, strlen(shown) == FELINK_CONTROL_SHOWN_MAX,
	    "the longest line shows %zu bytes", strlen(shown));
	channel_close(&channel);

	if (!channel_open(context, &channel))
		return;
	program_send(&channel, line, FELINK_CONTROL_LINE_MAX);
	TEST_CHECK(context, take_line(&channel, &request) ==
	    FELINK_LINE_MALFORMED && !felink_control_reading(&channel.control),
	    "2,048 bytes without a line feed were not refused");
	felink_control_shown(&channel.control, shown);
	TEST_CHECK(context, strlen(shown) == FELINK_CONTROL_SHOWN_MAX,
	    "the line over the limit shows %zu bytes", strlen(shown));
	channel_close(&channel);
}

/*
 * End of file ends the requests, not the reports: a program that has
 * shut down its sending side still reads what the machine writes.
 */
static void
test_end_of_file_stops_reading(test_context_t *context)
{
	felink_request_t request;
	channel_t channel;
	char text[64];

	if (!channel_open(context, &channel))
		return;
	program_send(&channel, "end\n", 4);
	(void)shutdown(channel.program_fd, SHUT_WR);
	TEST_CHECK(context, take_line(&channel, &request) ==
	    FELINK_LINE_REQUEST, "the line before end of file");
	TEST_CHECK(context, take_line(&channel, &request) ==
	    FELINK_LINE_CLOSED && felink_control_next(&channel.control,
	    &request) == FELINK_LINE_CLOSED,
	    "end of file did not stop reading");
	TEST_CHECK(context, felink_control_report_time(&channel.control, 1),
	    "a report failed after end of file");
	(void)program_read(&channel, text, sizeof(text));
	TEST_CHECK(context, strcmp(text, "time 1\n") == 0,
	    "the program read \"%s\"", text);
	channel_close(&channel);
}

/*
 * A program that has gone makes a report's send fail with EPIPE: the
 * process takes no SIGPIPE, the channel ends, and no report follows.
 */
static void
test_a_failed_write_ends_the_channel(test_context_t *context)
{
	channel_t channel;

	if (!channel_open(context, &channel))
		return;
	(void)close(channel.program_fd);
	channel.program_fd = -1;
	TEST_CHECK(context, !felink_control_report_version(&channel.control),
	    "a report to a closed channel succeeded");
	TEST_CHECK(context, felink_control_write_failed(&channel.control) &&
	    !felink_control_reading(&channel.control),
	    "the failed write did not end it");
	TEST_CHECK(context, !felink_control_report_time(&channel.control, 1),
	    "a report followed the failed one");
	channel_close(&channel);
}

/* A refused request is shown by its word and stops reading. */
static void
test_a_refused_request(test_context_t *context)
{
	char shown[FELINK_CONTROL_WORD_MAX];
	felink_request_t request;
	channel_t channel;

	if (!channel_open(context, &channel))
		return;
	program_send(&channel, "pause\nend\n", 10);
	TEST_CHECK(context, take_line(&channel, &request) ==
	    FELINK_LINE_REQUEST && request == FELINK_REQUEST_PAUSE, "pause");
	felink_control_refuse(&channel.control, request);
	felink_control_shown(&channel.control, shown);
	TEST_CHECK(context, strcmp(shown, "pause") == 0, "shown \"%s\"",
	    shown);
	TEST_CHECK(context, felink_control_next(&channel.control, &request) ==
	    FELINK_LINE_MALFORMED, "reading went on after the refusal");
	channel_close(&channel);
}

/*
 * Free text: printable bytes but the backslash stay, everything else is
 * \xNN in lowercase; "none" cannot be a text; a text is cut at 200 bytes
 * before escaping; and an empty text has no value.
 */
static void
test_free_text_escaping(test_context_t *context)
{
	static const struct {
		const char	*text;
		const char	*word;
	} cases[] = {
		{ "a-b_c", "a-b_c" },
		{ "two words", "two\\x20words" },
		{ "back\\slash", "back\\x5cslash" },
		{ "tab\tnl\n", "tab\\x09nl\\x0a" },
		{ "\x7f\xff", "\\x7f\\xff" },
		{ "none", "\\x6eone" },
		{ "nonE", "nonE" },
		{ "", "none" },
	};
	char word[FELINK_CONTROL_WORD_MAX], text[300];

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		felink_control_escape(cases[i].text, strlen(cases[i].text),
		    word);
		TEST_CHECK(context, strcmp(word, cases[i].word) == 0,
		    "\"%s\" escaped to \"%s\", expected \"%s\"",
		    cases[i].text, word, cases[i].word);
	}

	memset(text, 'a', sizeof(text));
	felink_control_escape(text, sizeof(text), word);
	TEST_CHECK(context, strlen(word) == FELINK_CONTROL_TEXT_MAX,
	    "a text of 300 bytes escaped to %zu", strlen(word));
	memset(text, '\n', sizeof(text));
	felink_control_escape(text, sizeof(text), word);
	TEST_CHECK(context, strlen(word) == 4 * FELINK_CONTROL_TEXT_MAX,
	    "200 line feeds escaped to %zu bytes", strlen(word));
}

/*
 * A list of count digests, one per sequencer, whose bytes are first for
 * the first digest, first + 1 for the second, and so on.
 */
static void
store_list(felink_store_digests_t *store, uint32_t count, uint8_t first)
{
	store->count = count;
	for (uint32_t i = 0; i < FELINK_STORE_DIGESTS_MAX; i++)
		memset(store->digest[i].bytes, (uint8_t)(first + i),
		    sizeof(store->digest[i].bytes));
}

/* The 64 hexadecimal digits of a digest whose every byte is byte. */
static void
repeated_hex(uint8_t byte, char hex[CM2_SHA256_HEX_SIZE])
{
	for (size_t i = 0; i < CM2_SHA256_DIGEST_SIZE; i++)
		(void)snprintf(hex + 2 * i, 3, "%02x", byte);
}

/*
 * The reports' lines, as the program reads them; and the longest ended
 * line, a stop with four store digests whose explanation is 200 line
 * feeds, fits one line.
 */
static void
test_reports(test_context_t *context)
{
	char text[4096], explanation[FELINK_CONTROL_TEXT_MAX + 1];
	felink_store_digests_t one, four;
	const uint32_t code = 0xfe000001u;
	channel_t channel;
	char *ended_line, *ended_end;

	if (!channel_open(context, &channel))
		return;
	store_list(&one, 1, 0xab);
	store_list(&four, FELINK_STORE_DIGESTS_MAX, 0xab);
	memset(explanation, '\n', FELINK_CONTROL_TEXT_MAX);
	explanation[FELINK_CONTROL_TEXT_MAX] = '\0';
	(void)felink_control_report_version(&channel.control);
	(void)felink_control_report_ready(&channel.control, &one.digest[0]);
	(void)felink_control_report_time(&channel.control, 1000000000);
	(void)felink_control_report_ended(&channel.control, "exit", NULL,
	    &one, NULL);
	(void)felink_control_report_warning(&channel.control, "a warning");
	(void)felink_control_report_end(&channel.control, true, 42, true);
	(void)felink_control_report_end(&channel.control, false, 0, false);
	(void)felink_control_report_ended(&channel.control, "stop", &code,
	    &four, explanation);
	(void)program_read(&channel, text, sizeof(text));

	TEST_CHECK(context, strncmp(text,
	    "cm2-control 1\n"
	    "ready abababababababababababababababababababababababababababab"
	    "abababab none\n"
	    "time 1000000000\n"
	    "ended exit none abababababababababababababababababababababababab"
	    "abababababababab none\n"
	    "warning a\\x20warning\n"
	    "end 42 clean\n"
	    "end none unclean\n"
	    "ended stop 4261412865 ", strlen(
	    "cm2-control 1\n"
	    "ready abababababababababababababababababababababababababababab"
	    "abababab none\n"
	    "time 1000000000\n"
	    "ended exit none abababababababababababababababababababababababab"
	    "abababababababab none\n"
	    "warning a\\x20warning\n"
	    "end 42 clean\n"
	    "end none unclean\n"
	    "ended stop 4261412865 ")) == 0, "the reports read \"%s\"",
	    text);

	ended_line = strstr(text, "ended stop");
	ended_end = ended_line != NULL ? strchr(ended_line, '\n') : NULL;
	TEST_CHECK(context, ended_end != NULL &&
	    (size_t)(ended_end - ended_line) + 1 <= FELINK_CONTROL_LINE_MAX,
	    "the longest ended line does not fit one line");
	channel_close(&channel);
}

/* The ended line that store gives, which may be NULL, into line. */
static bool
ended_line_of(test_context_t *context, const felink_store_digests_t *store,
    char *line, size_t size)
{
	channel_t channel;

	if (!channel_open(context, &channel))
		return (false);
	(void)felink_control_report_ended(&channel.control, "exit", NULL,
	    store, NULL);
	(void)program_read(&channel, line, size);
	channel_close(&channel);
	return (true);
}

/* A report of the ended run with a list of digests. */
typedef struct store_report {
	channel_t		*channel;
	felink_store_digests_t	*store;
} store_report_t;

static void
report_store(void *argument)
{
	store_report_t *report = argument;

	(void)felink_control_report_ended(&report->channel->control, "exit",
	    NULL, report->store, NULL);
}

/*
 * Whether reporting a list of count digests stops the machine through
 * cm2_fatal(), in a child process, which writes nothing if it does.
 */
static bool
store_count_stops(test_context_t *context, uint32_t count)
{
	felink_store_digests_t store;
	channel_t channel;
	store_report_t report = { &channel, &store };
	bool stops;

	if (!channel_open(context, &channel))
		return (false);
	store_list(&store, FELINK_STORE_DIGESTS_MAX, 0xab);
	store.count = count;
	stops = test_child_aborts(report_store, &report);
	channel_close(&channel);
	return (stops);
}

/*
 * STORE is each sequencer's digest in sequencer order, joined by commas:
 * one digest for one sequencer, which is the word a single SHA-256 was,
 * four for four in 259 bytes, and none without a list. A list of no
 * digests, or of more than a machine has sequencers, is the caller's bug
 * and stops the machine rather than send a STORE no machine can have.
 */
static void
test_store_digests(test_context_t *context)
{
	char line[FELINK_CONTROL_LINE_MAX + 1], expected[512];
	char hex[FELINK_STORE_DIGESTS_MAX][CM2_SHA256_HEX_SIZE];
	char store_word[FELINK_STORE_WORD_MAX];
	felink_store_digests_t store;

	for (uint32_t i = 0; i < FELINK_STORE_DIGESTS_MAX; i++)
		repeated_hex((uint8_t)(0xab + i), hex[i]);

	store_list(&store, 1, 0xab);
	if (!ended_line_of(context, &store, line, sizeof(line)))
		return;
	(void)snprintf(expected, sizeof(expected), "ended exit none %s none\n",
	    hex[0]);
	TEST_CHECK(context, strcmp(line, expected) == 0,
	    "one digest read \"%s\"", line);

	store_list(&store, FELINK_STORE_DIGESTS_MAX, 0xab);
	if (!ended_line_of(context, &store, line, sizeof(line)))
		return;
	(void)snprintf(store_word, sizeof(store_word), "%s,%s,%s,%s", hex[0],
	    hex[1], hex[2], hex[3]);
	(void)snprintf(expected, sizeof(expected), "ended exit none %s none\n",
	    store_word);
	TEST_CHECK(context, strcmp(line, expected) == 0,
	    "four digests read \"%s\"", line);
	TEST_CHECK(context, strlen(store_word) == 259 &&
	    strlen(store_word) + 1 == FELINK_STORE_WORD_MAX,
	    "four digests take %zu bytes", strlen(store_word));

	if (!ended_line_of(context, NULL, line, sizeof(line)))
		return;
	TEST_CHECK(context, strcmp(line, "ended exit none none none\n") == 0,
	    "no list read \"%s\"", line);

	TEST_CHECK(context, store_count_stops(context, 0),
	    "a list of no digests did not stop the machine");
	TEST_CHECK(context, store_count_stops(context,
	    FELINK_STORE_DIGESTS_MAX + 1),
	    "a list of five digests did not stop the machine");
}

/*
 * Every partition a configuration accepts has room in STORE for each of
 * its sequencers, which serve's guard on the count relies on.
 */
static void
test_store_fits_every_partition(test_context_t *context)
{
	for (size_t i = 0; i < CM2_NITEMS(cm2_partitions); i++)
		TEST_CHECK(context, cm2_partitions[i].sequencers >= 1 &&
		    cm2_partitions[i].sequencers <= FELINK_STORE_DIGESTS_MAX,
		    "partition %zu has %u sequencers", i,
		    cm2_partitions[i].sequencers);
}

static const test_case_t cases[] = {
	TEST_CASE(test_requests_are_read),
	TEST_CASE(test_a_split_line_waits_for_its_end),
	TEST_CASE(test_malformed_lines),
	TEST_CASE(test_line_length_limit),
	TEST_CASE(test_end_of_file_stops_reading),
	TEST_CASE(test_a_failed_write_ends_the_channel),
	TEST_CASE(test_a_refused_request),
	TEST_CASE(test_free_text_escaping),
	TEST_CASE(test_reports),
	TEST_CASE(test_store_digests),
	TEST_CASE(test_store_fits_every_partition),
};

int
main(void)
{
	return (test_main("felink_control", cases, CM2_NITEMS(cases)));
}

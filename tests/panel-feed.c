/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * panel-feed: the producer of the front-panel viewer's wire-agreement
 * test (tools/panel/test-panel-wire.rb). It writes the viewer's channel
 * through the panel code cm2-emu itself uses, src/panel/panel.c and
 * src/panel/channel.c, so that the viewer's reading of the format is
 * checked against cm2's writing of it rather than against a second
 * encoder written from the same tables.
 *
 *	panel-feed [-pr] [-t title] fd model chip processors sequencers
 *	    memory-bits sha256
 *	panel-feed -c
 *
 * panel_open() takes the stream socket on descriptor fd and writes
 * HELLO, the CATALOGUE and the first STATE, running. HELLO names the
 * machine by the operands: the model's and the chip kind's names, the
 * processors, the sequencers, the bits of memory per processor and the
 * configuration hash, 64 lowercase hexadecimal digits; -p marks the run
 * paced, and -t gives the title, CM-2 if absent. The configuration text
 * is the operands' lines, "model M", "chip C", "processors P",
 * "sequencers S" and "memory-bits B" in that order, and no symbol file
 * is given. The clock is the one the configuration accepts and the
 * array starts at chip 0, as in every machine cm2-emu builds. The
 * CATALOGUE is the build's.
 *
 * With -c, panel-feed writes the build's catalogue to standard output
 * and exits: one line per entry, in catalogue order, of its name, unit,
 * kind, origin, group, scope (0 or 1) and full scale as numbers, and
 * then its title, which may hold spaces.
 *
 * With -r, the duty ramp of the page's manual checks, panel-feed reads no
 * input: it writes one frame over and over, RAMP_PERIOD_NS apart, which
 * gives light m the duty 255 x (m mod 32) / 31, rounded, so that down
 * every strip the lights run from unlit to full. The frames' cycle and
 * modeled time advance as a 7 MHz machine's would. It ends, with status
 * 0, when the viewer leaves the channel.
 *
 * Without -r, each line of standard input is one command, offered to the
 * channel's writer as the panel offers its own messages:
 *
 *	frame CYCLE CYCLES TIME_NS DROPPED RUNNING DUTIES
 *		A frame, through panel_channel_offer_frame(). DROPPED stands
 *		for frames dropped earlier in the run: it becomes the writer's
 *		count of dropped frames before the offer, so the frame carries
 *		it. RUNNING, 0 to 15, has bit x set while sequencer x runs.
 *		DUTIES is two lowercase hexadecimal digits per light, in chip
 *		order.
 *	stats HOST_NS TIME_NS CYCLE DROPPED VALUES...
 *		A statistics sample, through panel_channel_offer_stats():
 *		DROPPED becomes the writer's count of dropped samples, as for
 *		frame, and VALUES are as many as the CATALOGUE's values.
 *	microcode TIME_NS SEQUENCER STATE ADDRESS IMAGE ROUTINE
 *		A glimpse, through panel_channel_offer_microcode(), whose
 *		word is GLIMPSE_WORD. IMAGE is "none", a store not
 *		identified, its layout alternate, with no macroinstructions;
 *		or "known", identified as the known-file table's first
 *		control-store image, with the digest GLIMPSE_DIGEST, dispatch
 *		cycle 16 and the primary layout, and GLIMPSE_MACROS
 *		macroinstructions with a feed of two: the newest named
 *		ROUTINE, or coded GLIMPSE_CODE where ROUTINE is "-", and the
 *		one before it coded GLIMPSE_CODE. ROUTINE is the routine's
 *		name, or "-" for none.
 *	held CYCLE TIME_NS RUNNING LATCHES
 *		The final frame, a held frame, kept for the end command:
 *		RUNNING as for frame, and LATCHES one character per light, 1
 *		for a lit latch and 0 for a dark one, which
 *		panel_held_duties() turns into duties.
 *	final HOST_NS TIME_NS CYCLE VALUES...
 *		The final statistics sample, kept for the end command.
 *	end stopped|ended [REASON]
 *		The end of the run, through panel_channel_offer_end(): the held
 *		frame, if a held command came, the final sample, if a final
 *		command came, then the final STATE.
 *
 * At the end of input panel_close() flushes the channel and closes it; a
 * run that sent no end command gets the panel's own final STATE, ended
 * and "interrupted". After each command panel-feed waits until the
 * writer has nothing left to send, so the next frame or sample finds the
 * writer empty and is written, never dropped; the test sends the next
 * command only once the viewer has shown the previous message.
 *
 * Exit status 1 on a bad operand, a bad line or command (a NUL byte, an
 * unterminated or overlong line, a held or final command without an
 * end), a channel the viewer has left while a command is written, or a
 * message the socket did not take within DRAIN_MS; 0 otherwise. The end
 * of input is panel_close()'s, which reports nothing: a viewer that has
 * left by then, or a final flush that runs out of time, still exits 0,
 * and the test sees the viewer's side.
 */

#include <err.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <cm2/assets.h>
#include <cm2/error.h>
#include <cm2/inspect.h>

#include "core/machine_sizes.h"
#include "panel/channel.h"
#include "panel/panel.h"
#include "panel/panel_impl.h"

/*
 * How long one message may wait for room in the socket. The viewer reads
 * every message as it arrives, so only a stalled viewer reaches this; it
 * is generous because the test runs on hosts with load averages near 100.
 */
#define DRAIN_MS		60000

/*
 * The longest command line, a frame of 4,096 lights in hexadecimal with
 * its fields, longer than a stats command of the most values, each of 20
 * digits and a space, and the most words a command has, a stats
 * command's five and its values.
 */
#define LINE_BYTES		(2 * PANEL_LIGHTS_MAX + 256)
#define WORDS_MAX		(5 + CM2_STAT_VALUES_MAX)
_Static_assert(LINE_BYTES > WORDS_MAX * 21, "a stats line fits");

/* A RUNNING operand: a bit for each of the most sequencers a CM-2 has. */
#define RUNNING_MAX		((UINT32_C(1) << CM2_MACHINE_SEQUENCERS_MAX) - 1)

/* A glimpse's word, with a space, and a known store's digest byte. */
#define GLIMPSE_WORD		"SEQ=0(CONT) NA_SF=0x1234"
#define GLIMPSE_DIGEST		0xa5
#define GLIMPSE_MACROS		42	/* a known glimpse's count */
#define GLIMPSE_CODE		77	/* its feed's coded entries */

/* The largest cycle a FRAME carries: the format keeps it below 2^63. */
#define CYCLE_MAX		((UINT64_C(1) << 63) - 1)

/*
 * The duty ramp's frames: one every 1/60 s, as the panel takes them, each
 * covering the cycles a 7 MHz machine runs in that time, 116,666.
 */
#define RAMP_PERIOD_NS		UINT64_C(16666667)
#define RAMP_FRAME_CYCLES	((uint64_t)CM2_CLOCK_HZ * RAMP_PERIOD_NS / \
				    UINT64_C(1000000000))

/* The feed's state between commands. */
typedef struct feed {
	panel_t			*panel;
	cm2_light_reading_t	*held_latches;	/* lights entries */
	uint8_t			*duty;		/* lights entries */
	uint8_t			*held_duty;	/* lights entries */
	uint64_t		 held_cycle;
	uint64_t		 held_time_ns;
	uint32_t		 held_running;
	uint32_t		 lights;
	uint64_t		 values[CM2_STAT_VALUES_MAX];
	uint64_t		 final_values[CM2_STAT_VALUES_MAX];
	panel_stats_t		 final_stats;	/* values: final_values */
	uint32_t		 stats_count;	/* the CATALOGUE's values */
	bool			 have_held;	/* a held command came */
	bool			 have_final;	/* a final command came */
	bool			 ended;		/* an end command came */
} feed_t;

static void	usage(void) CM2_NORETURN;
static uint64_t	parse_number(const char *text, uint64_t low, uint64_t high,
		    const char *what);
static bool	parse_hex_bytes(const char *text, uint8_t *bytes,
		    size_t count);
static int	hex_value(char c);
static void	open_feed(feed_t *feed, const panel_params_t *params);
static bool	read_line(char *line, size_t size, unsigned long line_number);
static int	split_words(char *line, char *words[], int max_words);
static void	run_command(feed_t *feed, char *words[], int count,
		    unsigned long line_number);
static void	print_catalogue(void);
static void	offer_frame(feed_t *feed, char *words[], int count);
static void	parse_stats(feed_t *feed, char *words[], int count,
		    int first_value, uint64_t *values, panel_stats_t *stats);
static void	offer_stats(feed_t *feed, char *words[], int count);
static void	offer_microcode(feed_t *feed, char *words[], int count);
static const cm2_known_file_t *first_known_image(void);
static void	keep_held(feed_t *feed, char *words[], int count);
static void	keep_final(feed_t *feed, char *words[], int count);
static void	offer_end(feed_t *feed, char *words[], int count);
static void	run_ramp(feed_t *feed);
static bool	drain(feed_t *feed);
static void	drain_or_fail(feed_t *feed);

int
main(int argc, char *argv[])
{
	static char line[LINE_BYTES];
	static char config_text[PANEL_CONFIG_TEXT_BYTES];
	char *words[WORDS_MAX + 1];
	panel_params_t params;
	unsigned long line_number = 0;
	static feed_t feed;
	bool ramp = false;
	int ch, count, written;

	bzero(&params, sizeof(params));
	params.identity.title = "CM-2";
	while ((ch = getopt(argc, argv, "cprt:")) != -1) {
		switch (ch) {
		case 'c':
			if (argc != 2)
				usage();
			print_catalogue();
			return (0);
		case 'p':
			params.paced = true;
			break;
		case 'r':
			ramp = true;
			break;
		case 't':
			params.identity.title = optarg;
			break;
		default:
			usage();
		}
	}
	argc -= optind;
	argv += optind;
	if (argc != 7)
		usage();

	params.fd = (int)parse_number(argv[0], 3, INT_MAX, "fd");
	params.identity.model = argv[1];
	params.identity.chip = argv[2];
	params.identity.processors = (uint32_t)parse_number(argv[3], 1,
	    UINT32_MAX, "processors");
	params.identity.sequencers = (uint32_t)parse_number(argv[4], 1,
	    UINT32_MAX, "sequencers");
	params.identity.memory_bits = (uint32_t)parse_number(argv[5], 1,
	    UINT32_MAX, "memory-bits");
	if (!parse_hex_bytes(argv[6], params.identity.config_sha256,
	    sizeof(params.identity.config_sha256)))
		errx(1, "sha256: not 64 lowercase hexadecimal digits");
	written = snprintf(config_text, sizeof(config_text), "model %s\n"
	    "chip %s\nprocessors %s\nsequencers %s\nmemory-bits %s\n",
	    argv[1], argv[2], argv[3], argv[4], argv[5]);
	if (written < 0 || (size_t)written >= sizeof(config_text))
		errx(1, "the configuration text is longer than %zu bytes",
		    sizeof(config_text) - 1);
	params.identity.config_text = config_text;
	params.identity.clock_hz = CM2_CLOCK_HZ;
	params.identity.first_chip = 0;
	params.flush_ms = PANEL_FLUSH_MS;
	open_feed(&feed, &params);

	if (ramp) {
		run_ramp(&feed);
	} else {
		for (;;) {
			line_number++;
			if (!read_line(line, sizeof(line), line_number))
				break;
			count = split_words(line, words, WORDS_MAX + 1);
			run_command(&feed, words, count, line_number);
		}
		if ((feed.have_held || feed.have_final) && !feed.ended)
			errx(1, "end of input: a final frame or sample without "
			    "an end command");
	}

	panel_close(feed.panel);
	free(feed.held_latches);
	free(feed.duty);
	free(feed.held_duty);
	return (0);
}

static void
usage(void)
{
	(void)fprintf(stderr, "usage: panel-feed [-pr] [-t title] fd model "
	    "chip processors sequencers memory-bits sha256\n"
	    "       panel-feed -c\n");
	exit(1);
}

/* -c: the build's catalogue, one entry per line, the title last. */
static void
print_catalogue(void)
{
	cm2_stat_info_t rows[CM2_STAT_ENTRIES_MAX];
	uint32_t entries;

	cm2_inspect_catalogue(rows, &entries);
	for (uint32_t i = 0; i < entries; i++)
		(void)printf("%s %d %d %d %d %d %" PRIu64 " %s\n", rows[i].name,
		    (int)rows[i].unit, (int)rows[i].kind, (int)rows[i].origin,
		    (int)rows[i].group, rows[i].per_sequencer ? 1 : 0,
		    rows[i].full_scale, rows[i].title);
	if (fflush(stdout) != 0)
		err(1, "cannot write standard output");
}

/* Digits only: strtoull() would skip blanks and accept a sign. */
static uint64_t
parse_number(const char *text, uint64_t low, uint64_t high, const char *what)
{
	unsigned long long value = 0;
	char *end = NULL;

	errno = 0;
	if (text[0] >= '0' && text[0] <= '9')
		value = strtoull(text, &end, 10);
	if (end == NULL || errno != 0 || *end != '\0' || value < low ||
	    value > high)
		errx(1, "%s: not a number from %" PRIu64 " to %" PRIu64, what,
		    low, high);
	return ((uint64_t)value);
}

/*
 * Fill bytes[0..count-1] from text, which must be exactly two lowercase
 * hexadecimal digits per byte; false, with bytes partly filled, when it
 * is not.
 */
static bool
parse_hex_bytes(const char *text, uint8_t *bytes, size_t count)
{
	if (strlen(text) != 2 * count)
		return (false);
	for (size_t i = 0; i < count; i++) {
		int high = hex_value(text[2 * i]);
		int low = hex_value(text[2 * i + 1]);

		if (high < 0 || low < 0)
			return (false);
		bytes[i] = (uint8_t)(high << 4 | low);
	}
	return (true);
}

static int
hex_value(char c)
{
	if (c >= '0' && c <= '9')
		return (c - '0');
	if (c >= 'a' && c <= 'f')
		return (c - 'a' + 10);
	return (-1);
}

/*
 * Open the panel as cm2-emu does, which writes HELLO and the first STATE,
 * and allocate the feed's buffers for the machine's lights.
 */
static void
open_feed(feed_t *feed, const panel_params_t *params)
{
	cm2_error_t error;

	bzero(feed, sizeof(*feed));
	cm2_error_clear(&error);
	if (panel_open(params, &feed->panel, &error) != CM2_OK)
		errx(1, "panel_open: %s", error.message);
	if (feed->panel->channel.closed)
		errx(1, "the viewer's channel closed before HELLO");

	feed->lights = feed->panel->channel.lights;
	feed->stats_count = feed->panel->stats_count;
	feed->held_latches = calloc(feed->lights,
	    sizeof(*feed->held_latches));
	feed->duty = calloc(feed->lights, 1);
	feed->held_duty = calloc(feed->lights, 1);
	if (feed->held_latches == NULL || feed->duty == NULL ||
	    feed->held_duty == NULL)
		errx(1, "no memory for %" PRIu32 " lights", feed->lights);
}

/*
 * Read one line of standard input into line, without its line feed, a
 * byte at a time so that a NUL byte is seen as one; false at end of
 * input before the line's first byte. A NUL byte, a line of size bytes
 * or more, a line that end of input cuts off and a failed read each end
 * the program.
 */
static bool
read_line(char *line, size_t size, unsigned long line_number)
{
	size_t length = 0;
	int c;

	for (;;) {
		c = getchar();
		if (c == '\n')
			break;
		if (c == EOF) {
			if (ferror(stdin))
				err(1, "cannot read standard input");
			if (length == 0)
				return (false);
			errx(1, "line %lu: no line feed at end of input",
			    line_number);
		}
		if (c == '\0')
			errx(1, "line %lu: a NUL byte", line_number);
		if (length == size - 1)
			errx(1, "line %lu: longer than %zu bytes", line_number,
			    size - 1);
		line[length++] = (char)c;
	}
	line[length] = '\0';
	return (true);
}

/*
 * Split line at spaces into at most max_words words; returns how many
 * there were, max_words meaning max_words or more.
 */
static int
split_words(char *line, char *words[], int max_words)
{
	char *word;
	int count = 0;

	while (count < max_words && (word = strsep(&line, " ")) != NULL) {
		if (*word == '\0')
			continue;
		words[count++] = word;
	}
	return (count);
}

static void
run_command(feed_t *feed, char *words[], int count, unsigned long line_number)
{
	if (count == 0)
		errx(1, "line %lu: no command", line_number);
	if (count > WORDS_MAX)
		errx(1, "line %lu: more than %d words", line_number, WORDS_MAX);
	if (feed->ended)
		errx(1, "line %lu: a command after the end", line_number);

	if (strcmp(words[0], "frame") == 0)
		offer_frame(feed, words, count);
	else if (strcmp(words[0], "stats") == 0)
		offer_stats(feed, words, count);
	else if (strcmp(words[0], "microcode") == 0)
		offer_microcode(feed, words, count);
	else if (strcmp(words[0], "held") == 0)
		keep_held(feed, words, count);
	else if (strcmp(words[0], "final") == 0)
		keep_final(feed, words, count);
	else if (strcmp(words[0], "end") == 0)
		offer_end(feed, words, count);
	else
		errx(1, "line %lu: unknown command", line_number);
}

/* frame CYCLE CYCLES TIME_NS DROPPED RUNNING DUTIES */
static void
offer_frame(feed_t *feed, char *words[], int count)
{
	panel_channel_t *channel = &feed->panel->channel;
	panel_frame_t frame;
	uint32_t dropped;

	if (count != 7)
		errx(1, "frame: needs CYCLE CYCLES TIME_NS DROPPED RUNNING "
		    "DUTIES");
	bzero(&frame, sizeof(frame));
	frame.cycle = parse_number(words[1], 0, CYCLE_MAX, "frame cycle");
	frame.cycles = parse_number(words[2], 1, PANEL_FRAME_CYCLES_LIMIT - 1,
	    "frame cycles");
	frame.time_ns = parse_number(words[3], 0, UINT64_MAX, "frame time");
	dropped = (uint32_t)parse_number(words[4], 0, UINT32_MAX,
	    "frame dropped");
	frame.running = (uint32_t)parse_number(words[5], 0, RUNNING_MAX,
	    "frame running");
	if (!parse_hex_bytes(words[6], feed->duty, feed->lights))
		errx(1, "frame: not two lowercase hexadecimal digits for each "
		    "of %" PRIu32 " lights", feed->lights);
	frame.duty = feed->duty;
	frame.lights = feed->lights;
	frame.held = false;

	/*
	 * Every command ends with drain_or_fail(), so the writer holds
	 * nothing and writes the frame rather than dropping it. The count is
	 * set directly, past the saturating increment the writer applies to
	 * its own drops, so that the frame carries any value the test names.
	 */
	if (panel_channel_busy(channel))
		errx(1, "frame: the writer still holds a message");
	channel->dropped = dropped;
	panel_channel_offer_frame(channel, &frame);
	drain_or_fail(feed);
}

/*
 * The fields a stats and a final command share: HOST_NS TIME_NS CYCLE in
 * words[1..3], and the values from words[first_value] on, which must be
 * the CATALOGUE's count of them, into values.
 */
static void
parse_stats(feed_t *feed, char *words[], int count, int first_value,
    uint64_t *values, panel_stats_t *stats)
{
	if (count - first_value != (int)feed->stats_count)
		errx(1, "%s: needs %" PRIu32 " values", words[0],
		    feed->stats_count);
	bzero(stats, sizeof(*stats));
	stats->host_ns = parse_number(words[1], 0, UINT64_MAX, "host_ns");
	stats->time_ns = parse_number(words[2], 0, UINT64_MAX, "time_ns");
	stats->cycle = parse_number(words[3], 0, CYCLE_MAX, "cycle");
	for (uint32_t i = 0; i < feed->stats_count; i++)
		values[i] = parse_number(words[first_value + (int)i], 0,
		    UINT64_MAX, "value");
	stats->values = values;
	stats->count = feed->stats_count;
}

/* stats HOST_NS TIME_NS CYCLE DROPPED VALUES... */
static void
offer_stats(feed_t *feed, char *words[], int count)
{
	panel_channel_t *channel = &feed->panel->channel;
	panel_stats_t stats;
	uint32_t dropped;

	if (count < 5)
		errx(1, "stats: needs HOST_NS TIME_NS CYCLE DROPPED VALUES");
	parse_stats(feed, words, count, 5, feed->values, &stats);
	dropped = (uint32_t)parse_number(words[4], 0, UINT32_MAX,
	    "stats dropped");

	/* As for a frame: the writer is empty, and the count set directly. */
	if (panel_channel_busy(channel))
		errx(1, "stats: the writer still holds a message");
	channel->stats_dropped = dropped;
	(void)panel_channel_offer_stats(channel, &stats);
	drain_or_fail(feed);
}

/* microcode TIME_NS SEQUENCER STATE ADDRESS IMAGE ROUTINE */
static void
offer_microcode(feed_t *feed, char *words[], int count)
{
	panel_channel_t *channel = &feed->panel->channel;
	cm2_microcode_glimpse_t glimpse;
	uint32_t sequencer;

	if (count != 7)
		errx(1, "microcode: needs TIME_NS SEQUENCER STATE ADDRESS "
		    "IMAGE ROUTINE");
	bzero(&glimpse, sizeof(glimpse));
	sequencer = (uint32_t)parse_number(words[2], 0,
	    feed->panel->sequencers - 1, "microcode sequencer");
	glimpse.time_ns = parse_number(words[1], 0, UINT64_MAX,
	    "microcode time");
	glimpse.run_state = (cm2_seq_run_state_t)parse_number(words[3], 0,
	    CM2_SEQ_RUN_HELD, "microcode state");
	glimpse.address = (uint16_t)parse_number(words[4], 0, UINT16_MAX,
	    "microcode address");
	(void)snprintf(glimpse.word, sizeof(glimpse.word), "%s", GLIMPSE_WORD);
	glimpse.layout = "alternate";
	if (strcmp(words[5], "known") == 0) {
		glimpse.image = first_known_image();
		glimpse.flags = CM2_GLIMPSE_IDENTIFIED | CM2_GLIMPSE_KNOWN;
		memset(glimpse.identity.digest.bytes, GLIMPSE_DIGEST,
		    sizeof(glimpse.identity.digest.bytes));
		glimpse.identity.image = glimpse.image->sha256_hex;
		glimpse.identity.layout = CM2_LAYOUT_PRIMARY;
		glimpse.identity.dispatch = 16;
		glimpse.model = "cm-2";
		glimpse.layout = "primary";
		glimpse.macros = GLIMPSE_MACROS;
		glimpse.feed = 2;
		glimpse.entry[0].code = GLIMPSE_CODE;
		glimpse.entry[1].code = GLIMPSE_CODE;
	} else if (strcmp(words[5], "none") != 0) {
		errx(1, "microcode: IMAGE is none or known");
	}
	if (strcmp(words[6], "-") != 0) {
		glimpse.flags |= CM2_GLIMPSE_NAMED;
		glimpse.routine = words[6];
		if (glimpse.feed > 0) {
			glimpse.entry[0].name = words[6];
			glimpse.entry[0].code = 0;
		}
	}

	/* As for a frame: the writer is empty, so the glimpse is written. */
	if (panel_channel_busy(channel))
		errx(1, "microcode: the writer still holds a message");
	(void)panel_channel_offer_microcode(channel, sequencer, &glimpse);
	drain_or_fail(feed);
}

/* The known-file table's first control-store image. */
static const cm2_known_file_t *
first_known_image(void)
{
	for (size_t i = 0; i < cm2_known_file_count(); i++) {
		const cm2_known_file_t *known = cm2_known_file_at(i);

		if (known->kind == CM2_ASSET_CONTROL_STORE_IMAGE)
			return (known);
	}
	errx(1, "the known-file table holds no control-store image");
}

/* final HOST_NS TIME_NS CYCLE VALUES... */
static void
keep_final(feed_t *feed, char *words[], int count)
{
	if (count < 4)
		errx(1, "final: needs HOST_NS TIME_NS CYCLE VALUES");
	parse_stats(feed, words, count, 4, feed->final_values,
	    &feed->final_stats);
	feed->have_final = true;
}

/* held CYCLE TIME_NS RUNNING LATCHES */
static void
keep_held(feed_t *feed, char *words[], int count)
{
	cm2_lights_sample_t sample;
	const char *latches;

	if (count != 5)
		errx(1, "held: needs CYCLE TIME_NS RUNNING LATCHES");
	feed->held_cycle = parse_number(words[1], 0, CYCLE_MAX, "held cycle");
	feed->held_time_ns = parse_number(words[2], 0, UINT64_MAX,
	    "held time");
	feed->held_running = (uint32_t)parse_number(words[3], 0, RUNNING_MAX,
	    "held running");
	latches = words[4];
	if (strlen(latches) != feed->lights)
		errx(1, "held: not one latch for each of %" PRIu32 " lights",
		    feed->lights);
	for (uint32_t c = 0; c < feed->lights; c++) {
		if (latches[c] != '0' && latches[c] != '1')
			errx(1, "held: latch %" PRIu32 " is not 0 or 1", c);
		feed->held_latches[c].lit = latches[c] == '1';
		feed->held_latches[c].lit_cycles = 0;
	}

	sample = (cm2_lights_sample_t){ .cycle = feed->held_cycle,
	    .time_ns = feed->held_time_ns, .count = feed->lights,
	    .lights = feed->held_latches };
	panel_held_duties(&sample, feed->held_duty);
	feed->have_held = true;
}

/* end stopped|ended [REASON] */
static void
offer_end(feed_t *feed, char *words[], int count)
{
	panel_frame_t held;
	panel_state_t state;
	const char *reason;

	if (count != 2 && count != 3)
		errx(1, "end: needs stopped or ended, and a reason or none");
	bzero(&state, sizeof(state));
	if (strcmp(words[1], "stopped") == 0)
		state.state = PANEL_RUN_STOPPED;
	else if (strcmp(words[1], "ended") == 0)
		state.state = PANEL_RUN_ENDED;
	else
		errx(1, "end: the state is not stopped or ended");
	reason = count == 3 ? words[2] : "";
	if (!panel_name_valid(reason, 0, PANEL_REASON_BYTES - 1))
		errx(1, "end: the reason is not 0 to %d of [a-z0-9-]",
		    PANEL_REASON_BYTES - 1);
	bcopy(reason, state.reason, strlen(reason));

	held = (panel_frame_t){ .cycle = feed->held_cycle, .cycles = 0,
	    .time_ns = feed->held_time_ns, .duty = feed->held_duty,
	    .lights = feed->lights, .running = feed->held_running,
	    .held = true };
	panel_channel_offer_end(&feed->panel->channel,
	    feed->have_held ? &held : NULL,
	    feed->have_final ? &feed->final_stats : NULL, &state);
	feed->ended = true;
	drain_or_fail(feed);
}

/*
 * The duty ramp, -r: offer the ramp's frame every RAMP_PERIOD_NS until
 * the viewer leaves the channel. Each frame is drained before the next,
 * so none is dropped; its cycle and modeled time advance by one period.
 */
static void
run_ramp(feed_t *feed)
{
	const struct timespec period = { .tv_sec = 0,
	    .tv_nsec = (long)RAMP_PERIOD_NS };
	panel_frame_t frame;

	for (uint32_t m = 0; m < feed->lights; m++)
		feed->duty[m] = (uint8_t)((255 * (m % 32) + 15) / 31);
	frame = (panel_frame_t){ .cycle = 0, .cycles = RAMP_FRAME_CYCLES,
	    .time_ns = 0, .duty = feed->duty, .lights = feed->lights,
	    .held = false };

	for (;;) {
		if (frame.cycle > CYCLE_MAX - RAMP_FRAME_CYCLES)
			errx(1, "ramp: the frames' cycle reached 2^63");
		frame.cycle += RAMP_FRAME_CYCLES;
		frame.time_ns += RAMP_PERIOD_NS;
		panel_channel_offer_frame(&feed->panel->channel, &frame);
		if (!drain(feed))
			return;
		(void)nanosleep(&period, NULL);
	}
}

/*
 * The commands' drain: every message of a command has left before the
 * next command is read, and a viewer that has left fails the feed.
 */
static void
drain_or_fail(feed_t *feed)
{
	if (!drain(feed))
		errx(1, "the viewer's channel is gone");
}

/*
 * Pump the writer until nothing waits, polling for room in between.
 * Returns true once the writer holds nothing, false when the viewer has
 * left the channel.
 */
static bool
drain(feed_t *feed)
{
	panel_channel_t *channel = &feed->panel->channel;
	struct pollfd room;
	int ready;

	for (;;) {
		switch (panel_channel_pump(channel)) {
		case PANEL_FLUSH_EMPTY:
			return (true);
		case PANEL_FLUSH_CLOSED:
			return (false);
		case PANEL_FLUSH_PENDING:
			break;
		}
		room = (struct pollfd){ .fd = channel->fd, .events = POLLOUT };
		ready = poll(&room, 1, DRAIN_MS);
		if (ready < 0 && errno != EINTR)
			err(1, "poll");
		if (ready == 0)
			errx(1, "the socket took no byte in %d ms", DRAIN_MS);
	}
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The front panel's C side (src/panel/): the quantization of duties,
 * frames from samples, the channel's messages byte for byte, the outbox
 * that never waits, the end of a run and the final flush, taking the
 * channel, and pacing on a test clock.
 *
 * The viewer's side is played by the test: a socket pair whose far end a
 * reader reads (or never reads), and a message reader that checks each
 * header and payload size as the viewer's validator would. No test needs
 * a machine: frames are taken from samples built here, and an observer
 * call that inspects gets a handle on no machine, whose sample fails, so
 * the panel takes no frame and sends no final frame, as for an array that
 * cannot be read.
 */

#include <sys/types.h>
#include <sys/socket.h>
#include <sys/stat.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/assets.h>
#include <cm2/config.h>
#include <cm2/inspect.h>
#include <cm2/machine.h>
#include <cm2/sha256.h>

#include "core/inspect_impl.h"
#include "core/machine_sizes.h"
#include "harness.h"
#include "panel/channel.h"
#include "panel/panel.h"
#include "panel/panel_impl.h"
#include "platform/platform.h"
#include "platform/socket.h"
#include "support/machine_drive.h"
#include "support/panel_identity.h"
#include "support/seq_loops.h"

#define NS_PER_MS		UINT64_C(1000000)
#define LIGHTS_FULL		4096
#define FRAME_FULL_BYTES	(PANEL_HEADER_BYTES +			\
				    PANEL_FRAME_FIXED_BYTES + LIGHTS_FULL)

/*
 * The bound on a call that never waits. What keeps it from waiting is
 * structural, a nonblocking descriptor and a frame dropped and counted
 * where the socket is full, and the tests check that directly; the time
 * bound only catches a wait added in the code, so it leaves room for a
 * loaded host rather than measure speed.
 */
#define NO_WAIT_NS		(1000 * NS_PER_MS)

/* A seeded random sequence (splitmix64), so a failure replays. */
static uint64_t
next_random(uint64_t *state)
{
	uint64_t z;

	*state += UINT64_C(0x9e3779b97f4a7c15);
	z = *state;
	z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
	z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
	return (z ^ (z >> 31));
}

/* Quantization. */

/*
 * The reference: 255 * lit + floor(cycles / 2) formed exactly as a
 * 128-bit number in two 64-bit halves, from 32-bit pieces so that no
 * product overflows, then divided by cycles with bitwise long division.
 * It shares nothing with panel_duty()'s one-line formula.
 */
static uint64_t
reference_duty(uint64_t lit, uint64_t cycles)
{
	uint64_t lo_product = (lit & 0xffffffffU) * 255;
	uint64_t hi_product = (lit >> 32) * 255;
	uint64_t hi, lo, addend, remainder, quotient;

	/* lit * 255 = hi_product * 2^32 + lo_product. */
	lo = lo_product + (hi_product << 32);
	hi = (hi_product >> 32) + (lo < lo_product ? 1 : 0);
	addend = cycles / 2;
	lo += addend;
	if (lo < addend)
		hi++;

	remainder = 0;
	quotient = 0;
	for (int bit = 127; bit >= 0; bit--) {
		uint64_t next = bit >= 64 ? (hi >> (bit - 64)) & 1 :
		    (lo >> bit) & 1;
		bool overflow = (remainder >> 63) != 0;

		remainder = (remainder << 1) | next;
		quotient <<= 1;
		if (overflow || remainder >= cycles) {
			remainder -= cycles;
			quotient |= 1;
		}
	}
	return (quotient);
}

/*
 * panel_duty() against the reference: every lit <= cycles for cycles up
 * to 1,000, which holds every exact half-step there (a share of k/255 +
 * 1/510, which rounds up), and random pairs up to 2^56 - 1. A duty never
 * exceeds 255.
 */
static void
test_duty_quantization(test_context_t *context)
{
	uint64_t seed = 1;
	unsigned int half_steps = 0;

	for (uint64_t cycles = 1; cycles <= 1000; cycles++) {
		for (uint64_t lit = 0; lit <= cycles; lit++) {
			uint64_t expected = reference_duty(lit, cycles);
			uint8_t duty = panel_duty(lit, cycles);

			if (!TEST_REQUIRE(context, duty == expected &&
			    expected <= 255, "duty(%llu, %llu) = %u, the "
			    "reference %llu", (unsigned long long)lit,
			    (unsigned long long)cycles, duty,
			    (unsigned long long)expected))
				return;
			/* An exact half-step: 2 * 255 * lit = (2k + 1) cycles. */
			if ((2 * 255 * lit) % (2 * cycles) == cycles) {
				half_steps++;
				TEST_CHECK(context, duty ==
				    (255 * lit) / cycles + 1, "the half-step "
				    "duty(%llu, %llu) = %u did not round up",
				    (unsigned long long)lit,
				    (unsigned long long)cycles, duty);
			}
		}
	}
	TEST_CHECK(context, half_steps > 0, "no half-step was met");

	for (int i = 0; i < 100000; i++) {
		uint64_t cycles = next_random(&seed) %
		    (PANEL_FRAME_CYCLES_LIMIT - 1) + 1;
		uint64_t lit = next_random(&seed) % (cycles + 1);
		uint64_t expected = reference_duty(lit, cycles);
		uint8_t duty = panel_duty(lit, cycles);

		if (!TEST_REQUIRE(context, duty == expected, "duty(%llu, %llu) "
		    "= %u, the reference %llu", (unsigned long long)lit,
		    (unsigned long long)cycles, duty,
		    (unsigned long long)expected))
			return;
	}
	TEST_CHECK(context, panel_duty(PANEL_FRAME_CYCLES_LIMIT - 1,
	    PANEL_FRAME_CYCLES_LIMIT - 1) == 255, "a full frame is not 255");
}

/* Frames. */

/* Frames of two lights, as the worked example's A and B. */
typedef struct two_lights {
	panel_frames_t		frames;
	uint64_t		previous[2];
	cm2_light_reading_t	readings[2];
	cm2_lights_sample_t	sample;
	uint8_t			duty[2];
} two_lights_t;

static void
two_lights_init(two_lights_t *fixture)
{
	bzero(fixture, sizeof(*fixture));
	fixture->frames.previous_lit = fixture->previous;
	fixture->frames.lights = 2;
	fixture->sample.lights = fixture->readings;
	fixture->sample.count = 2;
}

/* Take a frame from a sample at cycle with lit totals a and b. */
static panel_coverage_t
two_lights_frame(two_lights_t *fixture, uint64_t cycle, uint64_t a,
    uint64_t b, uint64_t *cycles)
{
	fixture->sample.cycle = cycle;
	fixture->readings[0].lit_cycles = a;
	fixture->readings[1].lit_cycles = b;
	return (panel_take_frame(&fixture->frames, &fixture->sample,
	    fixture->duty, cycles));
}

/*
 * A worked example: lights A and B strobed at cycles 100 (A lit), 160
 * (B lit) and 400 (both lit). The first sample, at 300, gives no frame;
 * the second, at 600, covers 300 cycles, A's total rising from 60 to
 * 260 (duty 170) and B's from 140 to 440 (duty 255).
 * Then the cases that give no frame and re-baseline, a sample at the
 * same cycle standing still and the others uncovered, and a total that
 * fell, which counts as dark.
 */
static void
test_frames(test_context_t *context)
{
	two_lights_t fixture;
	uint64_t cycles = 0;

	two_lights_init(&fixture);
	TEST_CHECK(context, two_lights_frame(&fixture, 300, 60, 140, &cycles) ==
	    PANEL_UNCOVERED, "the first sample was covered");
	TEST_CHECK(context, two_lights_frame(&fixture, 600, 260, 440,
	    &cycles) == PANEL_COVERED && cycles == 300 &&
	    fixture.duty[0] == 170 &&
	    fixture.duty[1] == 255, "the worked example: cycles %llu, duties "
	    "%u and %u", (unsigned long long)cycles, fixture.duty[0],
	    fixture.duty[1]);

	/* A sample at an equal or earlier cycle: no frame, a new base. */
	TEST_CHECK(context, two_lights_frame(&fixture, 600, 260, 440,
	    &cycles) == PANEL_STOOD_STILL, "a sample at the same cycle did "
	    "not stand still");
	TEST_CHECK(context, two_lights_frame(&fixture, 100, 0, 0, &cycles) ==
	    PANEL_UNCOVERED, "a sample at an earlier cycle was not uncovered");
	TEST_CHECK(context, two_lights_frame(&fixture, 200, 100, 0, &cycles) ==
	    PANEL_COVERED && cycles == 100 && fixture.duty[0] == 255 &&
	    fixture.duty[1] == 0,
	    "the frame after a re-baseline: cycles %llu, duties %u and %u",
	    (unsigned long long)cycles, fixture.duty[0], fixture.duty[1]);

	/* A span no frame carries: no frame, a new base. */
	TEST_CHECK(context, two_lights_frame(&fixture,
	    200 + PANEL_FRAME_CYCLES_LIMIT, 100, 0, &cycles) ==
	    PANEL_UNCOVERED, "a span of 2^56 cycles was not uncovered");
	TEST_CHECK(context, two_lights_frame(&fixture,
	    PANEL_FRAME_CYCLES_LIMIT + 210, 105, 3, &cycles) == PANEL_COVERED &&
	    cycles == 10 && fixture.duty[0] == 128 && fixture.duty[1] == 77,
	    "the frame after a long span: cycles %llu, duties %u and %u",
	    (unsigned long long)cycles, fixture.duty[0], fixture.duty[1]);

	/* A total below the previous one, and one beyond the frame. */
	TEST_CHECK(context, two_lights_frame(&fixture,
	    PANEL_FRAME_CYCLES_LIMIT + 220, 104, 1000, &cycles) ==
	    PANEL_COVERED && fixture.duty[0] == 0 && fixture.duty[1] == 255,
	    "a fallen total and an excess: duties %u and %u",
	    fixture.duty[0], fixture.duty[1]);
}

/*
 * The held frame reads only the latches: 255 lit, 0 dark, whatever the
 * cycle, also one that went back.
 */
static void
test_held_duties(test_context_t *context)
{
	two_lights_t fixture;
	uint64_t cycles;

	two_lights_init(&fixture);
	(void)two_lights_frame(&fixture, 1000, 10, 10, &cycles);
	fixture.sample.cycle = 5;
	fixture.readings[0].lit = true;
	fixture.readings[1].lit = false;
	panel_held_duties(&fixture.sample, fixture.duty);
	TEST_CHECK(context, fixture.duty[0] == 255 && fixture.duty[1] == 0,
	    "held duties %u and %u", fixture.duty[0], fixture.duty[1]);
}

/* Encoding. */

/*
 * The configuration text the encoding tests send: any printable text of
 * lines passes, since the panel carries it as it is.
 */
#define SMALL_CONFIG_TEXT	"model cm-2\nprocessors 8192\nchip beta\n"

/* The identity the encoding tests use: an 8K CM-2. */
static void
small_identity(panel_identity_t *identity)
{
	bzero(identity, sizeof(*identity));
	identity->model = "cm-2";
	identity->chip = "beta";
	identity->title = "CM-2";
	identity->processors = 8192;
	identity->sequencers = 1;
	identity->first_chip = 0;
	identity->clock_hz = 7000000;
	identity->memory_bits = 65536;
	for (int i = 0; i < 32; i++)
		identity->config_sha256[i] = (uint8_t)i;
	identity->config_text = SMALL_CONFIG_TEXT;
}

/*
 * HELLO for small_identity(), paced, sequence 0, up to its title: the
 * header and HELLO's first 104 bytes.
 */
static const uint8_t expected_hello_start[PANEL_HEADER_BYTES + 104] = {
	'C', 'M', '2', 'P', 0x02, 0x00, 0x01, 0x00,	/* version, HELLO */
	0xa0, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,	/* 1,184, seq */
	'c', 'm', '-', '2', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	'b', 'e', 't', 'a', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	0x00, 0x20, 0x00, 0x00,				/* processors 8192 */
	0x01, 0x00, 0x00, 0x00,				/* sequencers */
	0x00, 0x00, 0x00, 0x00,				/* first_chip */
	0x00, 0x02, 0x00, 0x00,				/* lights 512 */
	0x00, 0x02, 0x00, 0x00,				/* per section */
	0xc0, 0xcf, 0x6a, 0x00,				/* 7,000,000 Hz */
	0x00, 0x00, 0x01, 0x00,				/* 65,536 bits */
	0x2b, 0x50, 0xfe, 0x00,				/* 16,666,667 ns */
	0x01, 0x00, 0x00, 0x00,				/* paced */
	0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
	0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
	0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
	0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
	0, 0, 0, 0,					/* reserved */
};

/*
 * The whole HELLO for small_identity(), paced, no symbol file: the start
 * above, the title "CM-2" at 104, no symbol file's hash at 120, the
 * configuration text at 152 padded with zeros to its field's end, and
 * the reserved bytes from 1,176 zero.
 */
static void
expected_hello(uint8_t out[PANEL_HEADER_BYTES + PANEL_HELLO_BYTES])
{
	uint8_t *payload = out + PANEL_HEADER_BYTES;

	bzero(out, PANEL_HEADER_BYTES + PANEL_HELLO_BYTES);
	bcopy(expected_hello_start, out, sizeof(expected_hello_start));
	bcopy("CM-2", payload + 104, 4);
	bcopy(SMALL_CONFIG_TEXT, payload + 152, strlen(SMALL_CONFIG_TEXT));
}

/* The first STATE, running, sequence 2 after HELLO and the CATALOGUE. */
static const uint8_t expected_running[PANEL_HEADER_BYTES +
    PANEL_STATE_BYTES] = {
	'C', 'M', '2', 'P', 0x02, 0x00, 0x03, 0x00,	/* version, STATE */
	0x48, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00,	/* length, seq */
	0x01, 0x00, 0x00, 0x00,				/* running */
	0x00, 0x00, 0x00, 0x00,				/* reserved */
	/* No reason: the 64 bytes left are 0. */
};

/*
 * The CATALOGUE of rows, entries of them, on a machine of sequencers
 * sequencers, at sequence number 1, written field by field from the
 * catalogue's own description as the test reads the format: entries,
 * values, then each entry's name, title, unit, kind, origin, group,
 * scope, three reserved bytes and full scale.
 */
static size_t
expected_catalogue(uint8_t *out, const cm2_stat_info_t *rows,
    uint32_t entries, uint32_t sequencers)
{
	uint32_t length = 8 + 72 * entries, values = 0;
	uint8_t *payload = out + PANEL_HEADER_BYTES;

	for (uint32_t i = 0; i < entries; i++)
		values += rows[i].per_sequencer ? sequencers : 1;
	bzero(out, PANEL_HEADER_BYTES + length);
	bcopy("CM2P\x02\x00\x04\x00", out, 8);
	out[8] = (uint8_t)length;
	out[9] = (uint8_t)(length >> 8);
	out[12] = 1;
	payload[0] = (uint8_t)entries;
	payload[4] = (uint8_t)values;
	for (uint32_t i = 0; i < entries; i++) {
		uint8_t *entry = payload + 8 + 72 * i;

		bcopy(rows[i].name, entry, strlen(rows[i].name));
		bcopy(rows[i].title, entry + 24, strlen(rows[i].title));
		entry[56] = (uint8_t)rows[i].unit;
		entry[57] = (uint8_t)rows[i].kind;
		entry[58] = (uint8_t)rows[i].origin;
		entry[59] = (uint8_t)rows[i].group;
		entry[60] = rows[i].per_sequencer ? 1 : 0;
		for (int b = 0; b < 8; b++)
			entry[64 + b] = (uint8_t)(rows[i].full_scale >> (8 * b));
	}
	return (PANEL_HEADER_BYTES + length);
}

/* Little-endian integers of an encoded message. */
static uint32_t
get_u32(const uint8_t *bytes)
{
	return ((uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
	    (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24);
}

static uint64_t
get_u64(const uint8_t *bytes)
{
	return ((uint64_t)get_u32(bytes) | (uint64_t)get_u32(bytes + 4) << 32);
}

/*
 * HELLO's flags and symbol-file hash: bit 2 and the hash with a symbol
 * file given, bit 3 as well when it is known; neither, and a zero hash,
 * without one. A known entry without a file is no file.
 */
static void
test_encoding_hello_symbols(test_context_t *context)
{
	/*
	 * The encoder only tests the two pointers for NULL. cm2_symbols_t
	 * is opaque, so a file stands in as an object aligned for any type.
	 */
	static const max_align_t file_stand_in;
	static const cm2_known_file_t entry_stand_in;
	static const uint8_t zero[32];
	uint8_t bytes[PANEL_MESSAGE_MAX], hash[32];
	const cm2_symbols_t *some_file =
	    (const cm2_symbols_t *)(const void *)&file_stand_in;
	const cm2_known_file_t *some_entry = &entry_stand_in;
	panel_params_t params;
	const uint8_t *payload = bytes + PANEL_HEADER_BYTES;

	bzero(&params, sizeof(params));
	small_identity(&params.identity);
	for (int i = 0; i < 32; i++)
		params.symbols_sha256[i] = (uint8_t)(0xa0 + i);
	bcopy(params.symbols_sha256, hash, sizeof(hash));

	(void)panel_encode_hello(bytes, 0, &params);
	TEST_CHECK(context, get_u32(payload + 64) == 0 &&
	    bcmp(payload + 120, zero, 32) == 0, "no file: flags 0x%x",
	    get_u32(payload + 64));

	params.symbols.known = some_entry;
	(void)panel_encode_hello(bytes, 0, &params);
	TEST_CHECK(context, get_u32(payload + 64) == 0 &&
	    bcmp(payload + 120, zero, 32) == 0, "an entry without a file: "
	    "flags 0x%x", get_u32(payload + 64));

	params.symbols.symbols = some_file;
	params.symbols.known = NULL;
	(void)panel_encode_hello(bytes, 0, &params);
	TEST_CHECK(context, get_u32(payload + 64) == PANEL_HELLO_SYMBOLS &&
	    bcmp(payload + 120, hash, 32) == 0, "an unknown file: flags "
	    "0x%x", get_u32(payload + 64));

	params.symbols.known = some_entry;
	params.paced = true;
	(void)panel_encode_hello(bytes, 0, &params);
	TEST_CHECK(context, get_u32(payload + 64) == (PANEL_HELLO_PACED |
	    PANEL_HELLO_SYMBOLS | PANEL_HELLO_SYMBOLS_KNOWN) &&
	    bcmp(payload + 120, hash, 32) == 0, "a known file, paced: flags "
	    "0x%x", get_u32(payload + 64));
}

/*
 * A CATALOGUE of two rows written out here, one scoped per sequencer and
 * one of the machine, on a machine of four sequencers: five values; and
 * a STATS of three values, the largest and the smallest among them.
 */
static void
test_encoding_statistics(test_context_t *context)
{
	static const cm2_stat_info_t rows[2] = {
		{ .name = "fill", .title = "a fill", .unit = CM2_STAT_UNIT_WORDS,
		    .kind = CM2_STAT_LEVEL, .origin = CM2_STAT_ORIGIN_MACHINE,
		    .group = CM2_STAT_GROUP_SEQUENCER, .per_sequencer = true,
		    .full_scale = 512 },
		{ .name = "w", .title = "W", .unit = CM2_STAT_UNIT_COUNT,
		    .kind = CM2_STAT_TOTAL, .origin = CM2_STAT_ORIGIN_EMULATOR,
		    .group = CM2_STAT_GROUP_EVIDENCE },
	};
	static const uint64_t values[3] = { 0, UINT64_MAX,
	    UINT64_C(0x0102030405060708) };
	uint8_t expected[PANEL_HEADER_BYTES + 8 + 2 * 72];
	uint8_t bytes[PANEL_MESSAGE_MAX];
	panel_stats_t stats;
	size_t length;

	bzero(expected, sizeof(expected));
	bcopy("CM2P\x02\x00\x04\x00\x98\x00\x00\x00\x09\x00\x00\x00", expected,
	    16);
	expected[16] = 2;				/* entries */
	expected[20] = 5;				/* values */
	bcopy("fill", expected + 24, 4);
	bcopy("a fill", expected + 24 + 24, 6);
	bcopy("\x03\x02\x01\x01\x01", expected + 24 + 56, 5);
	expected[24 + 64 + 1] = 0x02;			/* 512 */
	bcopy("w", expected + 96, 1);
	bcopy("W", expected + 96 + 24, 1);
	bcopy("\x01\x01\x03\x04\x00", expected + 96 + 56, 5);
	length = panel_encode_catalogue(bytes, 9, rows, 2, 5);
	TEST_CHECK(context, length == sizeof(expected) &&
	    bcmp(bytes, expected, length) == 0, "CATALOGUE differs (%zu "
	    "bytes)", length);

	stats = (panel_stats_t){ .host_ns = 250000000, .time_ns = 247000000,
	    .cycle = UINT64_C(0x7fffffffffffffff), .values = values,
	    .count = 3 };
	length = panel_encode_stats(bytes, 10, &stats, 6);
	TEST_CHECK(context, length == PANEL_HEADER_BYTES + 32 + 24 &&
	    bcmp(bytes, "CM2P\x02\x00\x05\x00\x38\x00\x00\x00\x0a\x00\x00\x00",
	    16) == 0 && get_u64(bytes + 16) == 250000000 &&
	    get_u64(bytes + 24) == 247000000 &&
	    get_u64(bytes + 32) == UINT64_C(0x7fffffffffffffff) &&
	    get_u32(bytes + 40) == 3 && get_u32(bytes + 44) == 6 &&
	    get_u64(bytes + 48) == 0 && get_u64(bytes + 56) == UINT64_MAX &&
	    bcmp(bytes + 64, "\x08\x07\x06\x05\x04\x03\x02\x01", 8) == 0,
	    "STATS differs (%zu bytes)", length);
	TEST_CHECK(context, PANEL_HEADER_BYTES + PANEL_STATS_FIXED_BYTES +
	    8 * CM2_STAT_VALUES_MAX == 1584, "the largest STATS is %d bytes",
	    PANEL_HEADER_BYTES + PANEL_STATS_FIXED_BYTES +
	    8 * CM2_STAT_VALUES_MAX);
}

/* Whether the n bytes at bytes are all zero. */
static bool
all_zero(const uint8_t *bytes, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (bytes[i] != 0)
			return (false);
	}
	return (true);
}

/* Whether field, of size bytes, holds text and then only NUL bytes. */
static bool
padded_text(const uint8_t *field, size_t size, const char *text)
{
	size_t length = strlen(text);

	return (length < size && bcmp(field, text, length) == 0 &&
	    all_zero(field + length, size - length));
}

/* The table's first control-store image. */
static const cm2_known_file_t *
first_known_image(void)
{
	for (size_t i = 0; i < cm2_known_file_count(); i++) {
		const cm2_known_file_t *known = cm2_known_file_at(i);

		if (known->kind == CM2_ASSET_CONTROL_STORE_IMAGE)
			return (known);
	}
	return (NULL);
}

/*
 * A MICROCODE, field by field at the offsets of its table: a glimpse of
 * a known image with every flag a known image can carry but the other
 * build, whose image hash is the table's hexadecimal as bytes; and a
 * glimpse with no flag, whose digest, image, version, dispatch cycle,
 * model, release and routine are all zero and whose layout is still
 * written. The first carries a feed of three: a named entry, whose code
 * is 0, an unnamed one with its code, and one of code 0 without a name,
 * the entries after them zero; the second carries no macroinstructions,
 * so its count, feed and entries are zero. The message is 3,496 bytes
 * with its header.
 */
static void
test_encoding_microcode(test_context_t *context)
{
	const cm2_known_file_t *image = first_known_image();
	cm2_microcode_glimpse_t glimpse;
	uint8_t bytes[PANEL_MESSAGE_MAX];
	const uint8_t *payload = bytes + PANEL_HEADER_BYTES;
	char hex[CM2_SHA256_HEX_SIZE];
	cm2_sha256_digest_t image_digest;
	size_t length;

	if (!TEST_REQUIRE(context, image != NULL, "the table has no image"))
		return;
	bzero(&glimpse, sizeof(glimpse));
	glimpse.time_ns = UINT64_C(0x0102030405060708);
	glimpse.run_state = CM2_SEQ_RUN_RUNNING;
	glimpse.address = 0xfff5;
	glimpse.flags = CM2_GLIMPSE_IDENTIFIED | CM2_GLIMPSE_KNOWN |
	    CM2_GLIMPSE_OTHER_LAYOUT | CM2_GLIMPSE_NAMED;
	memset(glimpse.identity.digest.bytes, 0x11, 32);
	glimpse.identity.image = image->sha256_hex;
	glimpse.identity.layout = CM2_LAYOUT_ALTERNATE;
	glimpse.identity.dispatch = 16;
	glimpse.image = image;
	glimpse.model = "cm-2";
	glimpse.layout = "alternate";
	glimpse.routine = "wait-loop";
	(void)snprintf(glimpse.word, sizeof(glimpse.word), "SEQ=1(X)");
	glimpse.macros = 41;
	glimpse.feed = 3;
	glimpse.entry[0].name = "add";
	glimpse.entry[1].code = 0x77;

	length = panel_encode_microcode(bytes, 11, 3, &glimpse);
	bcopy(payload + 56, image_digest.bytes, 32);
	cm2_sha256_format_hex(&image_digest, hex);
	TEST_CHECK(context, length == 3496 && length == PANEL_HEADER_BYTES +
	    PANEL_MICROCODE_BYTES && bcmp(bytes, "CM2P\x02\x00\x06\x00"
	    "\x98\x0d\x00\x00\x0b\x00\x00\x00", 16) == 0, "the header, or "
	    "%zu bytes", length);
	TEST_CHECK(context, get_u64(payload + 0) == glimpse.time_ns &&
	    get_u32(payload + 8) == 3 && get_u32(payload + 12) ==
	    CM2_SEQ_RUN_RUNNING && get_u32(payload + 16) == 0xfff5 &&
	    get_u32(payload + 20) == 0x0f, "time, sequencer, state, address "
	    "or flags");
	TEST_CHECK(context, payload[24] == 0x11 && payload[55] == 0x11 &&
	    strcmp(hex, image->sha256_hex) == 0, "the digest, or the image's "
	    "hash %s", hex);
	TEST_CHECK(context, get_u32(payload + 88) ==
	    image->microcode.version && get_u32(payload + 92) == 16 &&
	    padded_text(payload + 96, 16, "cm-2") &&
	    padded_text(payload + 112, 16, "alternate") &&
	    padded_text(payload + 128, 64, image->release) &&
	    padded_text(payload + 192, 136, "wait-loop") &&
	    padded_text(payload + 328, 2048, "SEQ=1(X)"), "the known "
	    "image's fields, the routine or the word");
	TEST_CHECK(context, get_u64(payload + 2376) == 41 &&
	    get_u32(payload + 2384) == 3 && get_u32(payload + 2388) == 0,
	    "the count, the feed or the reserved word");
	TEST_CHECK(context, get_u32(payload + 2392) == 0 &&
	    padded_text(payload + 2392 + 4, 132, "add") &&
	    get_u32(payload + 2392 + 136) == 0x77 &&
	    all_zero(payload + 2392 + 136 + 4, 132) &&
	    all_zero(payload + 2392 + 2 * 136, 136) &&
	    all_zero(payload + 2392 + 3 * 136, 3480 - (2392 + 3 * 136)),
	    "the feed's entries");

	bzero(&glimpse, sizeof(glimpse));
	glimpse.run_state = CM2_SEQ_RUN_RESET;
	glimpse.layout = "primary";
	(void)snprintf(glimpse.word, sizeof(glimpse.word), "W");
	(void)panel_encode_microcode(bytes, 12, 0, &glimpse);
	TEST_CHECK(context, get_u32(payload + 20) == 0 &&
	    all_zero(payload + 24, 112 - 24) &&
	    padded_text(payload + 112, 16, "primary") &&
	    all_zero(payload + 128, 328 - 128) &&
	    padded_text(payload + 328, 2048, "W") &&
	    all_zero(payload + 2376, 3480 - 2376), "a glimpse without flags "
	    "writes a field a flag governs");
}

/*
 * Each message against bytes written out here: HELLO, a FRAME of four
 * lights and its flags with sequencers running, and a STATE with a
 * reason; the largest frame is 4,144 bytes.
 */
static void
test_encoding(test_context_t *context)
{
	static const uint8_t expected_frame[PANEL_HEADER_BYTES +
	    PANEL_FRAME_FIXED_BYTES + 4] = {
		'C', 'M', '2', 'P', 0x02, 0x00, 0x02, 0x00,
		0x24, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00,
		0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, /* cycle */
		0x2c, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, /* 300 */
		0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11, /* time */
		0x00, 0x00, 0x00, 0x00,				/* flags */
		0x07, 0x00, 0x00, 0x00,				/* dropped */
		0x00, 0xaa, 0xff, 0x01,				/* duties */
	};
	static const uint8_t expected_stopped[PANEL_HEADER_BYTES +
	    PANEL_STATE_BYTES] = {
		'C', 'M', '2', 'P', 0x02, 0x00, 0x03, 0x00,
		0x48, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
		0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		's', 't', 'r', 'i', 'c', 't', '-', 'i', 'n', 'f', 'e',
		'r', 'e', 'n', 'c', 'e',	/* then NUL padding */
	};
	static const uint8_t four_duties[4] = { 0x00, 0xaa, 0xff, 0x01 };
	static uint8_t full_duties[LIGHTS_FULL];
	uint8_t bytes[PANEL_MESSAGE_MAX];
	uint8_t hello[PANEL_HEADER_BYTES + PANEL_HELLO_BYTES];
	panel_params_t params;
	panel_frame_t frame;
	panel_state_t state;
	size_t length;

	bzero(&params, sizeof(params));
	small_identity(&params.identity);
	params.paced = true;
	expected_hello(hello);
	length = panel_encode_hello(bytes, 0, &params);
	TEST_CHECK(context, length == sizeof(hello) &&
	    bcmp(bytes, hello, length) == 0, "HELLO differs (%zu bytes)",
	    length);

	frame = (panel_frame_t){ .cycle = UINT64_C(0x0102030405060708),
	    .cycles = 300, .time_ns = UINT64_C(0x1122334455667788),
	    .duty = four_duties, .lights = 4, .held = false };
	length = panel_encode_frame(bytes, 5, &frame, 7);
	TEST_CHECK(context, length == sizeof(expected_frame) &&
	    bcmp(bytes, expected_frame, length) == 0, "FRAME differs "
	    "(%zu bytes)", length);

	/* Bit 0 held, and bit 1 + x for each sequencer x that runs. */
	frame.held = true;
	frame.running = 0x5;
	(void)panel_encode_frame(bytes, 5, &frame, 7);
	TEST_CHECK(context, get_u32(bytes + PANEL_HEADER_BYTES + 24) == 0x0b,
	    "a held frame with sequencers 0 and 2 running has the flags "
	    "0x%08x", get_u32(bytes + PANEL_HEADER_BYTES + 24));
	frame.held = false;
	frame.running = 0xf;
	(void)panel_encode_frame(bytes, 5, &frame, 7);
	TEST_CHECK(context, get_u32(bytes + PANEL_HEADER_BYTES + 24) == 0x1e,
	    "a frame with every sequencer running has the flags 0x%08x",
	    get_u32(bytes + PANEL_HEADER_BYTES + 24));

	bzero(&state, sizeof(state));
	state.state = PANEL_RUN_STOPPED;
	(void)snprintf(state.reason, sizeof(state.reason), "strict-inference");
	length = panel_encode_state(bytes, UINT32_MAX, &state);
	TEST_CHECK(context, length == sizeof(expected_stopped) &&
	    bcmp(bytes, expected_stopped, length) == 0, "STATE differs "
	    "(%zu bytes)", length);

	frame = (panel_frame_t){ .duty = full_duties, .lights = LIGHTS_FULL,
	    .held = true };
	length = panel_encode_frame(bytes, 0, &frame, 0);
	TEST_CHECK(context, length == FRAME_FULL_BYTES && length == 4144 &&
	    PANEL_MESSAGE_MAX == 4144 && bytes[24 + 16] == 1,
	    "the largest frame is %zu bytes", length);
}

/* A stub send that takes everything into a buffer. */
static uint8_t	captured[4 * PANEL_MESSAGE_MAX];
static size_t	captured_length;

static ssize_t
capture_send(int fd CM2_UNUSED, const void *bytes, size_t length)
{
	if (length > sizeof(captured) - captured_length)
		length = sizeof(captured) - captured_length;
	bcopy(bytes, captured + captured_length, length);
	captured_length += length;
	return ((ssize_t)length);
}

/* Sequence numbers are consecutive and wrap from 2^32 - 1 to 0. */
static void
test_sequence_wrap(test_context_t *context)
{
	static const uint8_t duties[2] = { 1, 2 };
	panel_frame_t frame = { .cycle = 1, .cycles = 1, .duty = duties,
	    .lights = 2 };
	panel_channel_t channel;
	uint8_t held_duty[2];
	size_t frame_bytes = PANEL_HEADER_BYTES + PANEL_FRAME_FIXED_BYTES + 2;

	panel_channel_init(&channel, -1, 2, held_duty);
	channel.send = capture_send;
	channel.next_sequence = UINT32_MAX;
	captured_length = 0;
	panel_channel_offer_frame(&channel, &frame);
	panel_channel_offer_frame(&channel, &frame);
	panel_channel_offer_frame(&channel, &frame);
	TEST_CHECK(context, captured_length == 3 * frame_bytes &&
	    get_u32(captured + 12) == UINT32_MAX &&
	    get_u32(captured + frame_bytes + 12) == 0 &&
	    get_u32(captured + 2 * frame_bytes + 12) == 1,
	    "sequences %u, %u, %u", get_u32(captured + 12),
	    get_u32(captured + frame_bytes + 12),
	    get_u32(captured + 2 * frame_bytes + 12));
}

/* The send classification, through a scripted send. */

typedef struct scripted_reply {
	ssize_t	result;		/* bytes taken, or -1 */
	int	error;		/* errno with -1 */
} scripted_reply_t;

static const scripted_reply_t	*script;
static size_t			 script_length, script_next;

static ssize_t
scripted_send(int fd CM2_UNUSED, const void *bytes CM2_UNUSED,
    size_t length)
{
	scripted_reply_t reply = { (ssize_t)length, 0 };

	if (script_next < script_length)
		reply = script[script_next++];
	if (reply.result < 0) {
		errno = reply.error;
		return (-1);
	}
	return (reply.result < (ssize_t)length ? reply.result :
	    (ssize_t)length);
}

/* Flush an outbox of 100 bytes through a script; report what remains. */
static panel_flush_t
flush_scripted(const scripted_reply_t *replies, size_t count, size_t *sent)
{
	static panel_outbox_t outbox;
	panel_flush_t result;

	outbox.length = 100;
	outbox.sent = 0;
	script = replies;
	script_length = count;
	script_next = 0;
	result = panel_outbox_flush(&outbox, -1, scripted_send);
	*sent = outbox.sent;
	return (result);
}

/*
 * A MICROCODE stands alone: with a FRAME part sent and the socket then
 * full, the STATS offered next is dropped and counted, and the
 * MICROCODE offered after it, once the socket takes everything,
 * completes the FRAME and is sent itself.
 */
static void
test_microcode_after_dropped_stats(test_context_t *context)
{
	static const scripted_reply_t replies[] = {
		{ 10, 0 }, { -1, EAGAIN },	/* the FRAME: 10 bytes, full */
		{ -1, EAGAIN },			/* the STATS: still full */
	};
	static uint8_t duty[4], final_duty[4];
	uint64_t values[1] = { 0 };
	panel_channel_t channel;
	cm2_microcode_glimpse_t glimpse;
	panel_frame_t frame = { .cycle = 1, .cycles = 1, .duty = duty,
	    .lights = 4 };
	panel_stats_t stats = { .values = values, .count = 1 };
	bool frame_taken, stats_taken, glimpse_taken;

	panel_channel_init(&channel, -1, 4, final_duty);
	channel.send = scripted_send;
	script = replies;
	script_length = CM2_NITEMS(replies);
	script_next = 0;
	bzero(&glimpse, sizeof(glimpse));
	glimpse.layout = "primary";
	(void)snprintf(glimpse.word, sizeof(glimpse.word), "W");

	frame_taken = panel_channel_offer_frame(&channel, &frame);
	stats_taken = panel_channel_offer_stats(&channel, &stats);
	glimpse_taken = panel_channel_offer_microcode(&channel, 0, &glimpse);
	TEST_CHECK(context, frame_taken && !stats_taken && glimpse_taken &&
	    channel.stats_dropped == 1 && channel.dropped == 0 &&
	    !panel_channel_busy(&channel) && channel.next_sequence == 2,
	    "frame %d, STATS %d, MICROCODE %d; %u samples and %u frames "
	    "dropped; next sequence %u", frame_taken, stats_taken,
	    glimpse_taken, channel.stats_dropped, channel.dropped,
	    channel.next_sequence);
}

/*
 * EAGAIN, EWOULDBLOCK and ENOBUFS leave the remainder waiting; EINTR is
 * retried; EPIPE, ECONNRESET and any other error mean the viewer is
 * gone; partial sends go on until all has gone, and an empty outbox is
 * reset.
 */
static void
test_send_classification(test_context_t *context)
{
	static const struct {
		const char		*name;
		scripted_reply_t	 replies[3];
		size_t			 count;
		panel_flush_t		 expected;
		size_t			 sent;
	} cases[] = {
		{ "EAGAIN", { { 40, 0 }, { -1, EAGAIN } }, 2,
		    PANEL_FLUSH_PENDING, 40 },
		{ "EWOULDBLOCK", { { -1, EWOULDBLOCK } }, 1,
		    PANEL_FLUSH_PENDING, 0 },
		{ "ENOBUFS", { { 10, 0 }, { -1, ENOBUFS } }, 2,
		    PANEL_FLUSH_PENDING, 10 },
		{ "EINTR", { { -1, EINTR }, { 30, 0 }, { 70, 0 } }, 3,
		    PANEL_FLUSH_EMPTY, 0 },
		{ "EPIPE", { { 20, 0 }, { -1, EPIPE } }, 2,
		    PANEL_FLUSH_CLOSED, 20 },
		{ "ECONNRESET", { { -1, ECONNRESET } }, 1,
		    PANEL_FLUSH_CLOSED, 0 },
		{ "partial", { { 1, 0 }, { 98, 0 }, { 1, 0 } }, 3,
		    PANEL_FLUSH_EMPTY, 0 },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		size_t sent;
		panel_flush_t result = flush_scripted(cases[i].replies,
		    cases[i].count, &sent);

		TEST_CHECK(context, result == cases[i].expected &&
		    sent == cases[i].sent, "%s: result %d, %zu bytes sent",
		    cases[i].name, (int)result, sent);
	}
}

/* Channels on socket pairs. */

/* An identity of `processors` processors for panel_open(). */
static panel_params_t
open_params(int fd, uint32_t processors)
{
	panel_params_t params;

	bzero(&params, sizeof(params));
	small_identity(&params.identity);
	params.identity.processors = processors;
	/* 8,192 processors form one section, 65,536 four. */
	params.identity.sequencers = processors == 65536 ? 4 : 1;
	params.fd = fd;
	params.paced = true;
	params.flush_ms = 100;
	return (params);
}

/*
 * Read whole messages from the viewer's end as the viewer would: the
 * header, its magic and version, the exact length for its type, then the
 * payload. Returns the message's length, 0 at end of file between
 * messages, or -1 on a malformed message, an end inside one, or no byte
 * within timeout_ms.
 */
static ssize_t
read_exact(int fd, uint8_t *bytes, size_t length, int timeout_ms)
{
	size_t got = 0;

	while (got < length) {
		struct pollfd ready = { .fd = fd, .events = POLLIN };
		ssize_t n;

		if (poll(&ready, 1, timeout_ms) <= 0)
			return (-1);
		n = read(fd, bytes + got, length - got);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return (got == 0 && n == 0 ? 0 : -1);
		got += (size_t)n;
	}
	return ((ssize_t)got);
}

static ssize_t
read_message(int fd, uint8_t *bytes, int timeout_ms)
{
	ssize_t got;
	uint32_t length;
	uint16_t type;

	got = read_exact(fd, bytes, PANEL_HEADER_BYTES, timeout_ms);
	if (got <= 0)
		return (got);
	if (bcmp(bytes, "CM2P", 4) != 0 || bytes[4] != 2 || bytes[5] != 0)
		return (-1);
	type = (uint16_t)(bytes[6] | bytes[7] << 8);
	length = get_u32(bytes + 8);
	if ((type == PANEL_TYPE_HELLO && length != PANEL_HELLO_BYTES) ||
	    (type == PANEL_TYPE_STATE && length != PANEL_STATE_BYTES) ||
	    (type == PANEL_TYPE_FRAME && (length < PANEL_FRAME_FIXED_BYTES +
	    PANEL_LIGHTS_MIN || length > PANEL_FRAME_FIXED_BYTES +
	    PANEL_LIGHTS_MAX)) ||
	    (type == PANEL_TYPE_CATALOGUE && (length < 8 ||
	    (length - 8) % 72 != 0)) ||
	    (type == PANEL_TYPE_STATS && (length < 32 ||
	    (length - 32) % 8 != 0)) ||
	    (type == PANEL_TYPE_MICROCODE && length != PANEL_MICROCODE_BYTES) ||
	    length > PANEL_MESSAGE_MAX - PANEL_HEADER_BYTES ||
	    type < PANEL_TYPE_HELLO || type > PANEL_TYPE_MICROCODE)
		return (-1);
	got = read_exact(fd, bytes + PANEL_HEADER_BYTES, length, timeout_ms);
	if (got != (ssize_t)length)
		return (-1);
	return ((ssize_t)(PANEL_HEADER_BYTES + length));
}

static uint16_t
message_type(const uint8_t *bytes)
{
	return ((uint16_t)(bytes[6] | bytes[7] << 8));
}

static bool
nonblocking(int fd)
{
	int flags = fcntl(fd, F_GETFL);

	return (flags >= 0 && (flags & O_NONBLOCK) != 0);
}

/*
 * Write text from the viewer's end, as a viewer that writes would. The
 * panel's end is shut down for reading, so the send may fail with EPIPE;
 * the viewer's end is adopted first, as the library adopts its own, so
 * that the send raises SIGPIPE on no host. Whatever the send returns,
 * the panel must not see it.
 */
static void
viewer_write(test_context_t *context, int viewer, const char *text)
{
	cm2_error_t error;

	cm2_error_clear(&error);
	if (TEST_REQUIRE_STATUS(context, cm2_socket_adopt(viewer, &error),
	    CM2_OK, &error))
		(void)cm2_socket_send(viewer, text, strlen(text));
}

/* Open the panel on one end of a fresh socket pair; viewer is the other. */
static bool
open_on_pair(test_context_t *context, uint32_t processors, panel_t **panel,
    int *viewer)
{
	panel_params_t params;
	cm2_error_t error;
	int fds[2];

	if (!TEST_REQUIRE(context, socketpair(AF_UNIX, SOCK_STREAM, 0, fds) ==
	    0, "no socket pair"))
		return (false);
	params = open_params(fds[0], processors);
	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, panel_open(&params, panel, &error),
	    CM2_OK, &error)) {
		(void)close(fds[0]);
		(void)close(fds[1]);
		return (false);
	}
	*viewer = fds[1];
	return (true);
}

/* The messages panel_open() writes before any other. */
#define OPENING_MESSAGES	3

/* Skip HELLO, the CATALOGUE and the first STATE. */
static bool
skip_opening(test_context_t *context, int viewer)
{
	static const uint16_t opening[OPENING_MESSAGES] = { PANEL_TYPE_HELLO,
	    PANEL_TYPE_CATALOGUE, PANEL_TYPE_STATE };
	uint8_t bytes[PANEL_MESSAGE_MAX];

	for (int i = 0; i < OPENING_MESSAGES; i++) {
		if (!TEST_REQUIRE(context, read_message(viewer, bytes,
		    1000) > 0 && message_type(bytes) == opening[i],
		    "message %d of the opening did not arrive", i))
			return (false);
	}
	return (true);
}

/* A frame of the full machine whose duties follow from its cycle. */
static panel_frame_t
pattern_frame(uint64_t cycle, uint8_t *duty)
{
	for (uint32_t c = 0; c < LIGHTS_FULL; c++)
		duty[c] = (uint8_t)(cycle + c);
	return ((panel_frame_t){ .cycle = cycle, .cycles = 1,
	    .time_ns = cycle * 100, .duty = duty, .lights = LIGHTS_FULL });
}

/*
 * A viewer that never reads: on the nonblocking channel 10,000 offers
 * each return without waiting, the frames the socket cannot take are
 * counted as dropped, a frame offered while the final frame, the final
 * STATS or the final STATE waits is dropped too, a statistics sample
 * offered then is counted in the STATS's count and not the FRAME's, and
 * once the viewer drains, the final frame, the final STATS, which
 * carries that count, and then the final STATE arrive.
 */
static void
test_outbox_never_read(test_context_t *context)
{
	static uint8_t duty[LIGHTS_FULL], held_duty[LIGHTS_FULL];
	uint64_t values[2] = { 5, 6 };
	uint8_t bytes[PANEL_MESSAGE_MAX];
	panel_state_t state = { .state = PANEL_RUN_ENDED, .reason = "exit" };
	panel_stats_t stats, final_stats = { .host_ns = 999, .cycle = 777,
	    .values = values, .count = 2 };
	panel_frame_t frame, held;
	uint64_t slowest = 0;
	uint32_t dropped, frames_read = 0;
	panel_t *panel;
	ssize_t got;
	int viewer;

	if (!open_on_pair(context, 65536, &panel, &viewer))
		return;
	for (uint64_t i = 0; i < 10000; i++) {
		uint64_t start, took;

		frame = pattern_frame(i + 1, duty);
		start = cm2_host_monotonic_ns();
		panel_channel_offer_frame(&panel->channel, &frame);
		took = cm2_host_monotonic_ns() - start;
		if (took > slowest)
			slowest = took;
	}
	TEST_CHECK(context, nonblocking(panel->channel.fd),
	    "the channel blocks");
	TEST_CHECK(context, slowest < NO_WAIT_NS, "an offer took %llu ns",
	    (unsigned long long)slowest);
	TEST_CHECK(context, panel->channel.dropped > 9000 &&
	    !panel->channel.closed, "%u frames dropped of 10,000",
	    panel->channel.dropped);

	for (uint32_t c = 0; c < LIGHTS_FULL; c++)
		held_duty[c] = c % 3 == 0 ? 255 : 0;
	held = (panel_frame_t){ .cycle = 777, .time_ns = 888,
	    .duty = held_duty, .lights = LIGHTS_FULL, .held = true };
	panel_channel_offer_end(&panel->channel, &held, &final_stats, &state);
	/* The pending sample is a copy: the caller's values may change. */
	values[0] = 50;
	dropped = panel->channel.dropped;
	frame = pattern_frame(20000, duty);
	panel_channel_offer_frame(&panel->channel, &frame);
	TEST_CHECK(context, panel->channel.dropped == dropped + 1,
	    "a frame offered while the end waits was not dropped");
	stats = (panel_stats_t){ .host_ns = 1, .values = values, .count = 2 };
	panel_channel_offer_stats(&panel->channel, &stats);
	TEST_CHECK(context, panel->channel.stats_dropped == 1 &&
	    panel->channel.dropped == dropped + 1, "a sample offered while "
	    "the end waits: %u samples and %u frames dropped",
	    panel->channel.stats_dropped, panel->channel.dropped - dropped);

	if (!skip_opening(context, viewer))
		goto out;
	for (;;) {
		(void)panel_channel_pump(&panel->channel);
		got = read_message(viewer, bytes, 1000);
		if (!TEST_REQUIRE(context, got > 0, "the stream broke after "
		    "%u frames", frames_read))
			goto out;
		if (message_type(bytes) != PANEL_TYPE_FRAME ||
		    get_u32(bytes + 16 + 24) != 0)
			break;
		frames_read++;
	}
	TEST_CHECK(context, message_type(bytes) == PANEL_TYPE_FRAME &&
	    get_u32(bytes + 16 + 24) == 1 && get_u64(bytes + 16) == 777 &&
	    get_u64(bytes + 24) == 0 && get_u32(bytes + 16 + 28) ==
	    dropped + 1 && bcmp(bytes + 48, held_duty, LIGHTS_FULL) == 0,
	    "the final frame did not come next, whole");
	(void)panel_channel_pump(&panel->channel);
	got = read_message(viewer, bytes, 1000);
	TEST_CHECK(context, got == PANEL_HEADER_BYTES + 32 + 16 &&
	    message_type(bytes) == PANEL_TYPE_STATS &&
	    get_u64(bytes + 16) == 999 && get_u64(bytes + 32) == 777 &&
	    get_u32(bytes + 40) == 2 && get_u32(bytes + 44) == 1 &&
	    get_u64(bytes + 48) == 5 && get_u64(bytes + 56) == 6,
	    "the final STATS did not follow the final frame, with its values "
	    "and the drop");
	(void)panel_channel_pump(&panel->channel);
	got = read_message(viewer, bytes, 1000);
	TEST_CHECK(context, got == PANEL_HEADER_BYTES + PANEL_STATE_BYTES &&
	    message_type(bytes) == PANEL_TYPE_STATE && get_u32(bytes + 16) ==
	    PANEL_RUN_ENDED && strcmp((const char *)bytes + 24, "exit") == 0,
	    "the final STATE did not follow the final STATS");
	TEST_CHECK(context, frames_read + panel->channel.dropped == 10001,
	    "%u frames read and %u dropped of 10,001 offered", frames_read,
	    panel->channel.dropped);
out:
	panel_close(panel);
	(void)close(viewer);
}

/* A reader that reads in random slices of 1 to 200 bytes. */
typedef struct slice_reader {
	uint8_t		*stream;
	size_t		 capacity;
	size_t		 length;
	int		 fd;
	bool		 failed;
} slice_reader_t;

static void
read_slices(void *argument)
{
	slice_reader_t *reader = argument;
	uint64_t seed = 7;

	for (;;) {
		size_t want = (size_t)(next_random(&seed) % 200) + 1;
		ssize_t n;

		if (want > reader->capacity - reader->length) {
			reader->failed = true;
			return;
		}
		n = read(reader->fd, reader->stream + reader->length, want);
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0) {
			reader->failed = true;
			return;
		}
		if (n == 0)
			return;
		reader->length += (size_t)n;
	}
}

/*
 * With the send buffer cut to one message and a reader that takes random
 * slices, the stream the reader assembles holds only whole messages, in
 * order, with consecutive sequence numbers, each frame's duties intact,
 * and ends with the final frame and the final STATE.
 */
static void
test_outbox_random_slices(test_context_t *context)
{
	static uint8_t duty[LIGHTS_FULL];
	panel_state_t state = { .state = PANEL_RUN_STOPPED,
	    .reason = "budget" };
	slice_reader_t reader;
	cm2_thread_t thread;
	cm2_error_t error;
	panel_frame_t frame;
	panel_t *panel;
	size_t at;
	uint32_t sequence, frames = 0;
	int viewer, size = FRAME_FULL_BYTES;
	bool ended = false;

	if (!open_on_pair(context, 65536, &panel, &viewer))
		return;
	/* The reader drains slowly; give the final flush time. */
	panel->flush_ms = 5000;
	(void)setsockopt(panel->channel.fd, SOL_SOCKET, SO_SNDBUF, &size,
	    sizeof(size));
	bzero(&reader, sizeof(reader));
	reader.capacity = 3000 * FRAME_FULL_BYTES;
	reader.stream = malloc(reader.capacity);
	reader.fd = viewer;
	if (!TEST_REQUIRE(context, reader.stream != NULL, "no memory"))
		goto out;
	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, cm2_thread_start(&thread,
	    read_slices, &reader, &error), CM2_OK, &error))
		goto out;
	for (uint64_t i = 1; i <= 2000; i++) {
		frame = pattern_frame(i, duty);
		panel_channel_offer_frame(&panel->channel, &frame);
	}
	frame = pattern_frame(5000, duty);
	frame.held = true;
	frame.cycles = 0;
	panel_channel_offer_end(&panel->channel, &frame, NULL, &state);
	panel_close(panel);
	panel = NULL;
	cm2_thread_join(&thread);

	TEST_CHECK(context, !reader.failed, "the reader failed");
	at = 0;
	sequence = 0;
	while (at + PANEL_HEADER_BYTES <= reader.length) {
		const uint8_t *message = reader.stream + at;
		uint32_t length = get_u32(message + 8);
		const uint8_t *payload = message + PANEL_HEADER_BYTES;

		if (!TEST_REQUIRE(context, bcmp(message, "CM2P", 4) == 0 &&
		    get_u32(message + 12) == sequence && at +
		    PANEL_HEADER_BYTES + length <= reader.length,
		    "message %u at byte %zu is broken", sequence, at))
			break;
		if (message_type(message) == PANEL_TYPE_FRAME &&
		    get_u32(payload + 24) == 0) {
			uint64_t cycle = get_u64(payload);

			for (uint32_t c = 0; c < LIGHTS_FULL; c++) {
				if (payload[32 + c] != (uint8_t)(cycle + c)) {
					test_fail(context, __FILE__, __LINE__,
					    "frame %llu's duty %u is torn",
					    (unsigned long long)cycle, c);
					break;
				}
			}
			frames++;
		}
		if (message_type(message) == PANEL_TYPE_STATE &&
		    get_u32(payload) == PANEL_RUN_STOPPED)
			ended = at + PANEL_HEADER_BYTES + length ==
			    reader.length;
		at += PANEL_HEADER_BYTES + length;
		sequence++;
	}
	TEST_CHECK(context, ended && at == reader.length && frames > 0,
	    "the stream did not end with the final STATE (%u frames, %zu of "
	    "%zu bytes)", frames, at, reader.length);
out:
	panel_close(panel);
	(void)close(viewer);
	free(reader.stream);
}

/*
 * A viewer that has closed: the next offer closes the panel with one
 * warning, later offers return at once, and the run goes on.
 */
static void
test_viewer_closes(test_context_t *context)
{
	static uint8_t duty[LIGHTS_FULL];
	panel_frame_t frame = pattern_frame(1, duty);
	panel_t *panel;
	int viewer;

	if (!open_on_pair(context, 65536, &panel, &viewer))
		return;
	(void)close(viewer);
	panel_channel_offer_frame(&panel->channel, &frame);
	panel_channel_offer_frame(&panel->channel, &frame);
	TEST_CHECK(context, panel->channel.closed &&
	    panel->channel.warned, "closed %d, warned %d",
	    panel->channel.closed, panel->channel.warned);
	panel_close(panel);
}

/*
 * A viewer that writes into the channel changes nothing: the panel's end
 * is shut down for reading, and frames still arrive whole.
 */
static void
test_viewer_writes(test_context_t *context)
{
	static uint8_t duty[LIGHTS_FULL];
	uint8_t bytes[PANEL_MESSAGE_MAX];
	panel_frame_t frame = pattern_frame(3, duty);
	panel_t *panel;
	int viewer;

	if (!open_on_pair(context, 65536, &panel, &viewer))
		return;
	viewer_write(context, viewer, "GET / HTTP/1.1\r\n");
	panel_channel_offer_frame(&panel->channel, &frame);
	if (skip_opening(context, viewer))
		TEST_CHECK(context, read_message(viewer, bytes, 1000) ==
		    FRAME_FULL_BYTES && get_u64(bytes + 16) == 3 &&
		    !panel->channel.closed && panel->channel.dropped == 0,
		    "the frame after the viewer wrote did not arrive");
	panel_close(panel);
	(void)close(viewer);
}

/* The end of a run, through the observer. */

/* A reader that reads everything until end of file. */
typedef struct drain_reader {
	uint8_t		messages[8][PANEL_MESSAGE_MAX];
	uint32_t	count;
	int		fd;
	bool		eof;
} drain_reader_t;

static void
drain_messages(void *argument)
{
	drain_reader_t *reader = argument;
	uint8_t bytes[PANEL_MESSAGE_MAX];

	for (;;) {
		ssize_t got = read_message(reader->fd, bytes, 5000);

		if (got <= 0) {
			reader->eof = got == 0;
			return;
		}
		if (reader->count < 8)
			bcopy(bytes, reader->messages[reader->count],
			    (size_t)got);
		reader->count++;
	}
}

/*
 * With a viewer that never reads and a full socket, ended returns
 * without waiting, and panel_close() gives up within its flush bound
 * (100 ms here, with room for a loaded host) and closes the channel. The handle
 * inspects no machine, so there is no final frame.
 */
static void
test_end_never_read(test_context_t *context)
{
	static uint8_t duty[LIGHTS_FULL];
	cm2_inspection_t inspection;
	fe_observer_t observer;
	panel_frame_t frame;
	uint64_t start, took;
	panel_t *panel;
	uint8_t byte;
	int viewer;

	if (!open_on_pair(context, 65536, &panel, &viewer))
		return;
	for (uint64_t i = 1; i <= 100; i++) {
		frame = pattern_frame(i, duty);
		panel_channel_offer_frame(&panel->channel, &frame);
	}
	if (!TEST_REQUIRE(context, panel_channel_busy(&panel->channel),
	    "the socket never filled")) {
		panel_close(panel);
		(void)close(viewer);
		return;
	}
	panel_observer_init(&observer, panel, NULL);
	cm2_inspection_init(&inspection, NULL);
	start = cm2_host_monotonic_ns();
	observer.ended(observer.context, &inspection, FE_END_LOST, "lost");
	took = cm2_host_monotonic_ns() - start;
	TEST_CHECK(context, took < NO_WAIT_NS, "ended took %llu ns",
	    (unsigned long long)took);

	start = cm2_host_monotonic_ns();
	panel_close(panel);
	took = cm2_host_monotonic_ns() - start;
	TEST_CHECK(context, took >= 90 * NS_PER_MS && took < 1000 * NS_PER_MS,
	    "panel_close took %llu ns of its 100 ms",
	    (unsigned long long)took);

	/* The channel is closed: the viewer drains to end of file. */
	for (;;) {
		struct pollfd ready = { .fd = viewer, .events = POLLIN };
		ssize_t n;

		if (!TEST_REQUIRE(context, poll(&ready, 1, 1000) > 0,
		    "the channel stayed open"))
			break;
		n = read(viewer, &byte, 1);
		if (n <= 0)
			break;
	}
	(void)close(viewer);
}

/*
 * With a reader that reads: the final frame, the final STATS and then
 * the final STATE arrive, then end of file once panel_close() has run.
 * The final frame and STATS are offered through the channel, since the
 * test has no machine; the observer's ended, whose handle inspects none,
 * sends the STATE alone.
 */
static void
test_end_with_reader(test_context_t *context)
{
	static uint8_t held_duty[LIGHTS_FULL];
	static drain_reader_t reader;
	static const uint64_t values[1] = { 11 };
	panel_state_t state = { .state = PANEL_RUN_STOPPED,
	    .reason = "part-unmodeled" };
	panel_stats_t final_stats = { .host_ns = 7, .cycle = 42,
	    .values = values, .count = 1 };
	cm2_inspection_t inspection;
	fe_observer_t observer;
	cm2_thread_t thread;
	cm2_error_t error;
	panel_frame_t held;
	panel_t *panel;
	int viewer;

	/* The channel's end: final frame, STATS, STATE, end of file. */
	if (!open_on_pair(context, 65536, &panel, &viewer))
		return;
	bzero(&reader, sizeof(reader));
	reader.fd = viewer;
	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, cm2_thread_start(&thread,
	    drain_messages, &reader, &error), CM2_OK, &error)) {
		panel_close(panel);
		(void)close(viewer);
		return;
	}
	held_duty[0] = 255;
	held = (panel_frame_t){ .cycle = 42, .time_ns = 6, .duty = held_duty,
	    .lights = LIGHTS_FULL, .held = true };
	panel_channel_offer_end(&panel->channel, &held, &final_stats, &state);
	panel_close(panel);
	cm2_thread_join(&thread);
	TEST_CHECK(context, reader.eof &&
	    reader.count == OPENING_MESSAGES + 3 &&
	    message_type(reader.messages[3]) == PANEL_TYPE_FRAME &&
	    get_u32(reader.messages[3] + 40) == 1 &&
	    get_u64(reader.messages[3] + 16) == 42 &&
	    message_type(reader.messages[4]) == PANEL_TYPE_STATS &&
	    get_u64(reader.messages[4] + 32) == 42 &&
	    get_u64(reader.messages[4] + 48) == 11 &&
	    message_type(reader.messages[5]) == PANEL_TYPE_STATE &&
	    get_u32(reader.messages[5] + 16) == PANEL_RUN_STOPPED &&
	    strcmp((const char *)reader.messages[5] + 24,
	    "part-unmodeled") == 0, "eof %d after %u messages", reader.eof,
	    reader.count);
	(void)close(viewer);

	/* The observer's end without a sample: the STATE alone. */
	if (!open_on_pair(context, 8192, &panel, &viewer))
		return;
	bzero(&reader, sizeof(reader));
	reader.fd = viewer;
	if (!TEST_REQUIRE_STATUS(context, cm2_thread_start(&thread,
	    drain_messages, &reader, &error), CM2_OK, &error)) {
		panel_close(panel);
		(void)close(viewer);
		return;
	}
	panel_observer_init(&observer, panel, NULL);
	cm2_inspection_init(&inspection, NULL);
	observer.after_reply(observer.context, &inspection, 100);
	observer.ended(observer.context, &inspection, FE_END_EXIT, "exit");
	observer.ended(observer.context, &inspection, FE_END_EXIT, "exit");
	panel_close(panel);
	cm2_thread_join(&thread);
	TEST_CHECK(context, reader.eof &&
	    reader.count == OPENING_MESSAGES + 1 &&
	    message_type(reader.messages[3]) == PANEL_TYPE_STATE &&
	    get_u32(reader.messages[3] + 16) == PANEL_RUN_ENDED &&
	    strcmp((const char *)reader.messages[3] + 24, "exit") == 0,
	    "eof %d after %u messages", reader.eof, reader.count);
	(void)close(viewer);
}

/*
 * A reason outside the format reaches the viewer as an empty one, and a
 * null handle, as when no route started, gives the STATE alone.
 */
static void
test_end_reason_checked(test_context_t *context)
{
	static drain_reader_t reader;
	fe_observer_t observer;
	cm2_thread_t thread;
	cm2_error_t error;
	panel_t *panel;
	int viewer;

	if (!open_on_pair(context, 8192, &panel, &viewer))
		return;
	bzero(&reader, sizeof(reader));
	reader.fd = viewer;
	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, cm2_thread_start(&thread,
	    drain_messages, &reader, &error), CM2_OK, &error)) {
		panel_close(panel);
		(void)close(viewer);
		return;
	}
	panel_observer_init(&observer, panel, NULL);
	observer.ended(observer.context, NULL, FE_END_STOP, "Bad Reason");
	panel_close(panel);
	cm2_thread_join(&thread);
	TEST_CHECK(context, reader.count == OPENING_MESSAGES + 1 &&
	    get_u32(reader.messages[3] + 16) == PANEL_RUN_STOPPED &&
	    reader.messages[3][24] == '\0', "%u messages", reader.count);
	(void)close(viewer);
}

/*
 * A run whose end never reached the panel, a route that returned without
 * calling ended, still leaves the viewer a final STATE: panel_close()
 * offers it, ended with the reason "interrupted".
 */
static void
test_close_without_end(test_context_t *context)
{
	static drain_reader_t reader;
	cm2_thread_t thread;
	cm2_error_t error;
	panel_t *panel;
	int viewer;

	if (!open_on_pair(context, 8192, &panel, &viewer))
		return;
	bzero(&reader, sizeof(reader));
	reader.fd = viewer;
	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, cm2_thread_start(&thread,
	    drain_messages, &reader, &error), CM2_OK, &error)) {
		panel_close(panel);
		(void)close(viewer);
		return;
	}
	panel_close(panel);
	cm2_thread_join(&thread);
	TEST_CHECK(context, reader.eof &&
	    reader.count == OPENING_MESSAGES + 1 &&
	    message_type(reader.messages[3]) == PANEL_TYPE_STATE &&
	    get_u32(reader.messages[3] + 16) == PANEL_RUN_ENDED &&
	    strcmp((const char *)reader.messages[3] + 24, "interrupted") == 0,
	    "eof %d after %u messages", reader.eof, reader.count);
	(void)close(viewer);
}

/* The frames a sample gives. */

/*
 * Set the panel's sample, as a sample of the machine would: its cycle,
 * modeled time and running sequencers, every even light's latch lit and
 * each light lit for half the cycles.
 */
static void
set_sample(panel_t *panel, uint64_t cycle, uint32_t running)
{
	panel->sample.cycle = cycle;
	panel->sample.time_ns = cycle * 100;
	panel->sample.running = running;
	for (uint32_t c = 0; c < panel->sample.count; c++) {
		panel->sample.lights[c].lit_cycles = cycle / 2;
		panel->sample.lights[c].lit = c % 2 == 0;
	}
}

/* Whether the viewer's end has nothing to read: no frame was written. */
static bool
nothing_to_read(int viewer)
{
	struct pollfd ready = { .fd = viewer, .events = POLLIN };

	return (poll(&ready, 1, 0) == 0);
}

/*
 * Read one frame at the viewer's end, which the panel has written: its
 * flags and its dropped count; false when no whole frame arrives.
 */
static bool
read_frame_flags(int viewer, uint32_t *flags, uint32_t *dropped)
{
	uint8_t bytes[PANEL_MESSAGE_MAX];

	if (read_message(viewer, bytes, 1000) <= 0 ||
	    message_type(bytes) != PANEL_TYPE_FRAME)
		return (false);
	*flags = get_u32(bytes + PANEL_HEADER_BYTES + 24);
	*dropped = get_u32(bytes + PANEL_HEADER_BYTES + 28);
	return (true);
}

/*
 * The three frames a sample gives (panel_offer_sample()), on an
 * 8,192-processor machine: the first sample none, even with a sequencer
 * running; one that covers cycles a frame of duties naming the running
 * sequencers; one at the same cycle nothing while the running sequencers
 * stay, and a held frame of the latches when they change, once. A
 * restore that goes back while the running sequencers change gives no
 * held frame, so the page's "held" row does not flip, and the next frame
 * of duties carries the change; a span no frame carries gives none.
 */
static void
test_offer_sample(test_context_t *context)
{
	uint8_t bytes[PANEL_MESSAGE_MAX];
	panel_offered_t offered;
	uint32_t flags = 0, dropped = 0;
	panel_t *panel;
	int viewer;

	if (!open_on_pair(context, 8192, &panel, &viewer))
		return;
	if (!skip_opening(context, viewer))
		goto out;

	set_sample(panel, 100, 1);
	offered = panel_offer_sample(panel);
	TEST_CHECK(context, offered == PANEL_OFFERED_NOTHING &&
	    nothing_to_read(viewer), "the first sample offered %d",
	    (int)offered);

	set_sample(panel, 200, 1);
	offered = panel_offer_sample(panel);
	TEST_CHECK(context, offered == PANEL_OFFERED_DUTIES &&
	    read_frame_flags(viewer, &flags, &dropped) && flags == 0x2 &&
	    panel->shown_running == 1, "a covering sample offered %d, flags "
	    "0x%x", (int)offered, flags);

	set_sample(panel, 200, 1);
	offered = panel_offer_sample(panel);
	TEST_CHECK(context, offered == PANEL_OFFERED_NOTHING &&
	    nothing_to_read(viewer), "standing still unchanged offered %d",
	    (int)offered);

	set_sample(panel, 200, 0);
	offered = panel_offer_sample(panel);
	TEST_CHECK(context, offered == PANEL_OFFERED_HELD &&
	    read_message(viewer, bytes, 1000) > 0 &&
	    message_type(bytes) == PANEL_TYPE_FRAME &&
	    get_u32(bytes + PANEL_HEADER_BYTES + 24) == PANEL_FRAME_HELD &&
	    get_u64(bytes + PANEL_HEADER_BYTES + 8) == 0 &&
	    bytes[PANEL_HEADER_BYTES + PANEL_FRAME_FIXED_BYTES] == 255 &&
	    bytes[PANEL_HEADER_BYTES + PANEL_FRAME_FIXED_BYTES + 1] == 0 &&
	    panel->shown_running == 0, "a change while standing still "
	    "offered %d, not a held frame of the latches", (int)offered);

	set_sample(panel, 200, 0);
	offered = panel_offer_sample(panel);
	TEST_CHECK(context, offered == PANEL_OFFERED_NOTHING &&
	    nothing_to_read(viewer), "the held frame was offered again: %d",
	    (int)offered);

	set_sample(panel, 50, 1);
	offered = panel_offer_sample(panel);
	TEST_CHECK(context, offered == PANEL_OFFERED_NOTHING &&
	    nothing_to_read(viewer) && panel->shown_running == 0,
	    "a restore that went back offered %d", (int)offered);
	set_sample(panel, 150, 1);
	offered = panel_offer_sample(panel);
	TEST_CHECK(context, offered == PANEL_OFFERED_DUTIES &&
	    read_frame_flags(viewer, &flags, &dropped) && flags == 0x2,
	    "after the restore: offered %d, flags 0x%x", (int)offered, flags);

	set_sample(panel, 150 + PANEL_FRAME_CYCLES_LIMIT, 0);
	offered = panel_offer_sample(panel);
	TEST_CHECK(context, offered == PANEL_OFFERED_NOTHING &&
	    nothing_to_read(viewer), "a span of 2^56 cycles offered %d",
	    (int)offered);
out:
	panel_close(panel);
	(void)close(viewer);
}

/* A send that reports a full socket while closed, and sends otherwise. */
static bool	send_gate_closed;

static ssize_t
gated_send(int fd, const void *bytes, size_t length)
{
	if (send_gate_closed) {
		errno = EAGAIN;
		return (-1);
	}
	return (cm2_socket_send(fd, bytes, length));
}

/*
 * A change of the running sequencers whose held frame the channel drops
 * is offered again: with the socket full, a frame of duties waits in the
 * outbox, the held frame of a later change is dropped and counted, and
 * shown_running keeps the frame of duties' sequencers. Once the socket
 * takes bytes, the next sample at the same cycle offers the held frame
 * again, the channel takes it, and the viewer receives the frame of
 * duties and then the held frame with the change and the drop.
 */
static void
test_dropped_change_offered_again(test_context_t *context)
{
	uint32_t flags = 0, dropped = 0;
	panel_t *panel;
	int viewer;

	if (!open_on_pair(context, 8192, &panel, &viewer))
		return;
	if (!skip_opening(context, viewer))
		goto out;
	panel->channel.send = gated_send;
	send_gate_closed = true;

	set_sample(panel, 100, 0);
	(void)panel_offer_sample(panel);
	set_sample(panel, 200, 1);
	TEST_CHECK(context, panel_offer_sample(panel) == PANEL_OFFERED_DUTIES &&
	    panel->shown_running == 1, "the frame of duties did not enter the "
	    "outbox");
	set_sample(panel, 200, 0);
	TEST_CHECK(context, panel_offer_sample(panel) == PANEL_OFFERED_HELD &&
	    panel->channel.dropped == 1 && panel->shown_running == 1,
	    "the dropped held frame: %u dropped, shown_running %u",
	    panel->channel.dropped, panel->shown_running);

	send_gate_closed = false;
	set_sample(panel, 200, 0);
	TEST_CHECK(context, panel_offer_sample(panel) == PANEL_OFFERED_HELD &&
	    panel->shown_running == 0, "the change was not offered again: "
	    "shown_running %u", panel->shown_running);
	TEST_CHECK(context, read_frame_flags(viewer, &flags, &dropped) &&
	    flags == 0x2, "the frame of duties: flags 0x%x", flags);
	TEST_CHECK(context, read_frame_flags(viewer, &flags, &dropped) &&
	    flags == PANEL_FRAME_HELD && dropped == 1, "the held frame: flags "
	    "0x%x, dropped %u", flags, dropped);
out:
	send_gate_closed = false;
	panel_close(panel);
	(void)close(viewer);
}

/* Statistics samples, on a machine. */

/* The statistics test's host clock, which the test sets. */
static uint64_t	stats_clock_ns;

static uint64_t
stats_now(void)
{
	return (stats_clock_ns);
}

/*
 * Read the messages the panel has written by now, each whole: their
 * types in types[], at most max of them, the last STATS's host_ns,
 * modeled time, cycle, values and dropped count, and the last
 * MICROCODE's modeled time and sequencer. Returns how many were read.
 */
typedef struct stats_read {
	uint64_t	host_ns;
	uint64_t	time_ns;
	uint64_t	cycle;
	uint64_t	glimpse_time_ns;
	uint32_t	glimpse_sequencer;
	uint32_t	values;
	uint32_t	dropped;
	uint32_t	frame_dropped;
} stats_read_t;

static uint32_t
read_written(int viewer, uint16_t *types, uint32_t max, stats_read_t *last)
{
	uint8_t bytes[PANEL_MESSAGE_MAX];
	uint32_t count = 0;

	while (count < max && !nothing_to_read(viewer) &&
	    read_message(viewer, bytes, 1000) > 0) {
		types[count++] = message_type(bytes);
		if (message_type(bytes) == PANEL_TYPE_FRAME)
			last->frame_dropped = get_u32(bytes + 16 + 28);
		if (message_type(bytes) == PANEL_TYPE_MICROCODE) {
			last->glimpse_time_ns = get_u64(bytes + 16);
			last->glimpse_sequencer = get_u32(bytes + 16 + 8);
		}
		if (message_type(bytes) != PANEL_TYPE_STATS)
			continue;
		last->host_ns = get_u64(bytes + 16);
		last->time_ns = get_u64(bytes + 16 + 8);
		last->cycle = get_u64(bytes + 16 + 16);
		last->values = get_u32(bytes + 16 + 24);
		last->dropped = get_u32(bytes + 16 + 28);
	}
	return (count);
}

/* Run m on by 20 microseconds of modeled time. */
static bool
run_on(test_context_t *context, cm2_machine_t *m)
{
	cm2_machine_run_t run;
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, cm2_machine_run(m, 20000, &run,
	    &error), CM2_OK, &error) && TEST_REQUIRE(context,
	    run == CM2_MACHINE_REACHED, "the machine stopped"));
}

/*
 * The statistics samples of a running 8,192-processor machine, with a
 * test clock: the first frame due takes one, its host_ns counted from
 * panel_open(); none comes before 250 ms of host time since the last
 * was due, and one that is due follows the frame of the same delivery
 * point, a MICROCODE of the one sequencer after it with the sample's
 * modeled time; with the clock standing still each STATS's host_ns is
 * one more than the last; with the socket full, the STATS and the
 * MICROCODE are dropped and counted in the next STATS's dropped, never in
 * a FRAME's; a statistics read that fails sends nothing; and the end of
 * the run sends the final frame, a final STATS whatever time has passed,
 * and the final STATE, with no glimpse.
 */
static void
test_stats_samples(test_context_t *context)
{
	const uint64_t opened = 1000;
	char text[CM2_CONFIG_TEXT_MAX];
	seq_loops_program_t program;
	cm2_machine_params_t machine_params;
	cm2_inspection_t inspection, nothing;
	panel_params_t params;
	cm2_config_t config;
	fe_observer_t observer;
	stats_read_t last;
	cm2_machine_t *m;
	cm2_error_t error;
	panel_t *panel;
	uint16_t types[8];
	uint32_t count;
	int fds[2];

	machine_drive_config(&config);
	machine_drive_params(&machine_params, context->fastpaths,
	    UINT64_C(100000000));
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_create(&config,
	    &machine_params, &m, &error), CM2_OK, &error))
		return;
	bzero(&program, sizeof(program));
	SEQ_LOOPS_PUT(&program, 0, 0, SEQ_LOOPS_LOAD(1, 0x100));
	SEQ_LOOPS_PUT(&program, 0, 1, SEQ_LOOPS_JUMP(1));
	if (!TEST_REQUIRE_STATUS(context, machine_drive_bring_up(
	    machine_drive_native_write, m, &program, &error), CM2_OK,
	    &error)) {
		cm2_machine_destroy(m);
		return;
	}
	if (!TEST_REQUIRE(context, socketpair(AF_UNIX, SOCK_STREAM, 0, fds) ==
	    0, "no socket pair")) {
		cm2_machine_destroy(m);
		return;
	}
	bzero(&params, sizeof(params));
	if (!TEST_REQUIRE_STATUS(context, panel_identity_fill(&config,
	    &params.identity, text, &error), CM2_OK, &error)) {
		(void)close(fds[0]);
		(void)close(fds[1]);
		cm2_machine_destroy(m);
		return;
	}
	params.fd = fds[0];
	params.flush_ms = 100;
	if (!TEST_REQUIRE_STATUS(context, panel_open(&params, &panel, &error),
	    CM2_OK, &error)) {
		(void)close(fds[0]);
		(void)close(fds[1]);
		cm2_machine_destroy(m);
		return;
	}
	panel->host_now_ns = stats_now;
	panel->opened_ns = opened;
	panel_observer_init(&observer, panel, NULL);
	cm2_inspection_init(&inspection, m);
	cm2_inspection_init(&nothing, NULL);
	bzero(&last, sizeof(last));
	if (!skip_opening(context, fds[1]))
		goto out;

	/* The first frame due: no frame yet, and the first sample. */
	stats_clock_ns = opened + 5 * NS_PER_MS;
	observer.after_reply(observer.context, &inspection, 0);
	count = read_written(fds[1], types, 8, &last);
	TEST_CHECK(context, count == 2 && types[0] == PANEL_TYPE_STATS &&
	    types[1] == PANEL_TYPE_MICROCODE &&
	    last.host_ns == 5 * NS_PER_MS && last.values ==
	    panel->stats_count && last.cycle == panel->sample.cycle,
	    "the first frame due: %u messages, host_ns %llu, %u values",
	    count, (unsigned long long)last.host_ns, last.values);
	TEST_CHECK(context, last.glimpse_sequencer == 0 &&
	    last.glimpse_time_ns == last.time_ns, "the glimpse of sequencer "
	    "%u at %llu ns, the sample at %llu", last.glimpse_sequencer,
	    (unsigned long long)last.glimpse_time_ns,
	    (unsigned long long)last.time_ns);

	/* 95 ms later: a frame, and no sample before 250 ms. */
	if (!run_on(context, m))
		goto out;
	stats_clock_ns = opened + 100 * NS_PER_MS;
	observer.after_reply(observer.context, &inspection, 0);
	count = read_written(fds[1], types, 8, &last);
	TEST_CHECK(context, count == 1 && types[0] == PANEL_TYPE_FRAME,
	    "100 ms: %u messages, the first of type %u", count, types[0]);

	/* 255 ms after the first was due: the frame, the sample, a glimpse. */
	if (!run_on(context, m))
		goto out;
	stats_clock_ns = opened + 260 * NS_PER_MS;
	observer.after_reply(observer.context, &inspection, 0);
	count = read_written(fds[1], types, 8, &last);
	TEST_CHECK(context, count == 3 && types[0] == PANEL_TYPE_FRAME &&
	    types[1] == PANEL_TYPE_STATS && types[2] == PANEL_TYPE_MICROCODE &&
	    last.host_ns == 260 * NS_PER_MS &&
	    last.cycle == panel->sample.cycle, "260 ms: %u messages, host_ns "
	    "%llu", count, (unsigned long long)last.host_ns);

	/* The clock standing still: each sample one nanosecond later. */
	for (uint64_t i = 1; i <= 2; i++) {
		panel->next_frame_ns = 0;
		panel->next_stats_ns = 0;
		observer.after_reply(observer.context, &inspection, 0);
		count = read_written(fds[1], types, 8, &last);
		TEST_CHECK(context, count == 2 &&
		    types[0] == PANEL_TYPE_STATS &&
		    types[1] == PANEL_TYPE_MICROCODE &&
		    last.host_ns == 260 * NS_PER_MS + i, "standing still, "
		    "sample %llu: %u messages, host_ns %llu",
		    (unsigned long long)i, count,
		    (unsigned long long)last.host_ns);
	}

	/*
	 * A full socket: the frame enters the outbox and waits, and the
	 * sample and the glimpse behind it are dropped and counted in the
	 * samples' count. Once the socket takes bytes, the waiting frame
	 * goes, the next frame, sample and glimpse follow, and only the
	 * sample carries the drops.
	 */
	panel->channel.send = gated_send;
	send_gate_closed = true;
	if (!run_on(context, m))
		goto out;
	stats_clock_ns = opened + 600 * NS_PER_MS;
	observer.after_reply(observer.context, &inspection, 0);
	TEST_CHECK(context, panel->channel.stats_dropped == 2 &&
	    panel->channel.dropped == 0, "a full socket: %u samples and %u "
	    "frames dropped", panel->channel.stats_dropped,
	    panel->channel.dropped);
	send_gate_closed = false;
	if (!run_on(context, m))
		goto out;
	stats_clock_ns = opened + 900 * NS_PER_MS;
	observer.after_reply(observer.context, &inspection, 0);
	count = read_written(fds[1], types, 8, &last);
	TEST_CHECK(context, count == 4 && types[0] == PANEL_TYPE_FRAME &&
	    types[1] == PANEL_TYPE_FRAME && types[2] == PANEL_TYPE_STATS &&
	    types[3] == PANEL_TYPE_MICROCODE &&
	    last.dropped == 2 && last.frame_dropped == 0, "after the full "
	    "socket: %u messages, the sample's dropped %u, the frame's %u",
	    count, last.dropped, last.frame_dropped);

	/* A statistics read that fails sends nothing. */
	panel->next_frame_ns = 0;
	panel->next_stats_ns = 0;
	observer.after_reply(observer.context, &nothing, 0);
	TEST_CHECK(context, nothing_to_read(fds[1]), "a failed read sent "
	    "something");

	/*
	 * The end: the final frame, the final STATS at once, the STATE, and
	 * no glimpse.
	 */
	stats_clock_ns = opened + 901 * NS_PER_MS;
	observer.ended(observer.context, &inspection, FE_END_EXIT, "exit");
	count = read_written(fds[1], types, 8, &last);
	TEST_CHECK(context, count == 3 && types[0] == PANEL_TYPE_FRAME &&
	    types[1] == PANEL_TYPE_STATS && types[2] == PANEL_TYPE_STATE &&
	    last.host_ns == 901 * NS_PER_MS, "the end: %u messages, the "
	    "final STATS at %llu", count, (unsigned long long)last.host_ns);
out:
	send_gate_closed = false;
	panel_close(panel);
	(void)close(fds[1]);
	cm2_machine_destroy(m);
}

/* Taking the channel. */

/*
 * panel_open() on one end of a socket pair: HELLO, the CATALOGUE of the
 * build's catalogue and the first STATE arrive, byte for byte; the end
 * is nonblocking, shut down for reading, raises no SIGPIPE once its peer
 * has closed, and has a send buffer of at least 64 KiB.
 */
static void
test_open_channel(test_context_t *context)
{
	static uint8_t bytes[3 * PANEL_MESSAGE_MAX];
	static uint8_t expected[3 * PANEL_MESSAGE_MAX];
	cm2_stat_info_t rows[CM2_STAT_ENTRIES_MAX];
	panel_params_t params;
	cm2_error_t error;
	panel_t *panel;
	socklen_t length;
	size_t opening;
	ssize_t got;
	uint32_t entries;
	int fds[2], size;

	cm2_inspect_catalogue(rows, &entries);
	expected_hello(expected);
	opening = PANEL_HEADER_BYTES + PANEL_HELLO_BYTES;
	opening += expected_catalogue(expected + opening, rows, entries, 1);
	bcopy(expected_running, expected + opening, sizeof(expected_running));
	opening += sizeof(expected_running);

	if (!TEST_REQUIRE(context, socketpair(AF_UNIX, SOCK_STREAM, 0, fds) ==
	    0, "no socket pair"))
		return;
	params = open_params(fds[0], 8192);
	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, panel_open(&params, &panel, &error),
	    CM2_OK, &error))
		return;
	got = read_exact(fds[1], bytes, opening, 1000);
	TEST_CHECK(context, got == (ssize_t)opening &&
	    bcmp(bytes, expected, opening) == 0, "the opening differs (%zd "
	    "bytes of %zu)", got, opening);

	TEST_CHECK(context, nonblocking(fds[0]), "the channel blocks");
	size = 0;
	length = sizeof(size);
	TEST_CHECK(context, getsockopt(fds[0], SOL_SOCKET, SO_SNDBUF, &size,
	    &length) == 0 && size >= 65536, "the send buffer is %d bytes",
	    size);
	viewer_write(context, fds[1], "x");
	TEST_CHECK(context, read(fds[0], bytes, 1) == 0,
	    "the channel is not shut down for reading");

	(void)close(fds[1]);
	errno = 0;
	TEST_CHECK(context, cm2_socket_send(fds[0], "x", 1) < 0 &&
	    (errno == EPIPE || errno == ECONNRESET),
	    "a send to a gone viewer: errno %d", errno);
	panel_close(panel);
}

/* The descriptor's flags and type, to show a refusal left it alone. */
static bool
same_flags(int fd, int before)
{
	return (fcntl(fd, F_GETFL) == before);
}

/*
 * panel_open() refuses, with CM2_ERR_INVALID and the descriptor as it
 * was, a closed descriptor, a regular file, a pipe and a datagram
 * socket; and, before it touches the descriptor, an identity the viewer
 * refuses (tools/panel/lib/cm2panel/channel.rb decode_hello). It
 * accepts every partition the configuration accepts.
 */
static void
test_open_refusals(test_context_t *context)
{
	static char long_text[PANEL_CONFIG_TEXT_BYTES + 1];
	char path[PATH_MAX];
	panel_params_t params;
	cm2_error_t error;
	panel_t *panel = NULL;
	int fds[2], file, flags;

	cm2_error_clear(&error);
	if (!TEST_REQUIRE(context, pipe(fds) == 0, "no pipe"))
		return;
	(void)close(fds[1]);
	params = open_params(fds[1], 8192);
	TEST_CHECK(context, panel_open(&params, &panel, &error) ==
	    CM2_ERR_INVALID && panel == NULL, "a closed descriptor: %s",
	    error.message);
	flags = fcntl(fds[0], F_GETFL);
	params = open_params(fds[0], 8192);
	TEST_CHECK(context, panel_open(&params, &panel, &error) ==
	    CM2_ERR_INVALID && same_flags(fds[0], flags), "a pipe: %s",
	    error.message);
	(void)close(fds[0]);

	if (test_write_temp_file(context, "x", 1, path)) {
		file = open(path, O_WRONLY);
		flags = fcntl(file, F_GETFL);
		params = open_params(file, 8192);
		TEST_CHECK(context, file >= 0 && panel_open(&params, &panel,
		    &error) == CM2_ERR_INVALID && same_flags(file, flags),
		    "a regular file: %s", error.message);
		(void)close(file);
		(void)unlink(path);
	}

	if (!TEST_REQUIRE(context, socketpair(AF_UNIX, SOCK_DGRAM, 0, fds) ==
	    0, "no datagram socket pair"))
		return;
	flags = fcntl(fds[0], F_GETFL);
	params = open_params(fds[0], 8192);
	TEST_CHECK(context, panel_open(&params, &panel, &error) ==
	    CM2_ERR_INVALID && same_flags(fds[0], flags),
	    "a datagram socket: %s", error.message);
	(void)close(fds[0]);
	(void)close(fds[1]);

	if (!TEST_REQUIRE(context, socketpair(AF_UNIX, SOCK_STREAM, 0, fds) ==
	    0, "no socket pair"))
		return;
	flags = fcntl(fds[0], F_GETFL);
	params = open_params(fds[0], 8192);
	params.identity.model = "CM-2";
	TEST_CHECK(context, panel_open(&params, &panel, &error) ==
	    CM2_ERR_INVALID && same_flags(fds[0], flags),
	    "an upper-case model: %s", error.message);
	params = open_params(fds[0], 8192);
	params.identity.title = "CM-2-0123456789A";
	TEST_CHECK(context, panel_open(&params, &panel, &error) ==
	    CM2_ERR_INVALID && same_flags(fds[0], flags),
	    "a title of 16 bytes: %s", error.message);
	memset(long_text, 'k', sizeof(long_text) - 1);
	long_text[sizeof(long_text) - 1] = '\0';
	params = open_params(fds[0], 8192);
	params.identity.config_text = long_text;
	TEST_CHECK(context, panel_open(&params, &panel, &error) ==
	    CM2_ERR_INVALID && same_flags(fds[0], flags),
	    "a configuration text of 1,024 bytes: %s", error.message);
	long_text[1023] = '\0';
	TEST_CHECK(context, panel_open(&params, &panel, &error) == CM2_OK,
	    "a configuration text of 1,023 bytes: %s", error.message);
	panel_close(panel);
	(void)close(fds[1]);
	if (!TEST_REQUIRE(context, socketpair(AF_UNIX, SOCK_STREAM, 0, fds) ==
	    0, "no socket pair"))
		return;
	flags = fcntl(fds[0], F_GETFL);
	params = open_params(fds[0], 16);
	TEST_CHECK(context, panel_open(&params, &panel, &error) ==
	    CM2_ERR_INVALID, "one light: %s", error.message);
	params = open_params(fds[0], 131072);
	TEST_CHECK(context, panel_open(&params, &panel, &error) ==
	    CM2_ERR_INVALID, "8,192 lights: %s", error.message);
	params = open_params(fds[0], 8192);
	params.identity.sequencers = 3;
	TEST_CHECK(context, panel_open(&params, &panel, &error) ==
	    CM2_ERR_INVALID, "three sequencers: %s", error.message);

	/*
	 * What the viewer refuses though HELLO could carry it: a size that
	 * is no partition, a partition's processors with another's
	 * sequencers, another clock and an unbuilt memory size. Each
	 * refusal leaves the descriptor as it was.
	 */
	params = open_params(fds[0], 32);
	TEST_CHECK(context, panel_open(&params, &panel, &error) ==
	    CM2_ERR_INVALID && same_flags(fds[0], flags),
	    "32 processors, one sequencer: %s", error.message);
	params = open_params(fds[0], 65536);
	params.identity.sequencers = 2;
	TEST_CHECK(context, panel_open(&params, &panel, &error) ==
	    CM2_ERR_INVALID && same_flags(fds[0], flags),
	    "65,536 processors, two sequencers: %s", error.message);
	params = open_params(fds[0], 8192);
	params.identity.clock_hz = 8000000;
	TEST_CHECK(context, panel_open(&params, &panel, &error) ==
	    CM2_ERR_INVALID && same_flags(fds[0], flags),
	    "an 8 MHz clock: %s", error.message);
	params = open_params(fds[0], 8192);
	params.identity.memory_bits = 131072;
	TEST_CHECK(context, panel_open(&params, &panel, &error) ==
	    CM2_ERR_INVALID && same_flags(fds[0], flags),
	    "128 Kbit of memory: %s", error.message);
	for (size_t i = 0; i < CM2_NITEMS(cm2_partitions); i++) {
		int pair[2];

		if (!TEST_REQUIRE(context, socketpair(AF_UNIX, SOCK_STREAM, 0,
		    pair) == 0, "no socket pair"))
			break;
		params = open_params(pair[0], cm2_partitions[i].processors);
		params.identity.sequencers = cm2_partitions[i].sequencers;
		params.identity.memory_bits = 1048576;
		cm2_error_clear(&error);
		if (TEST_REQUIRE_STATUS(context, panel_open(&params, &panel,
		    &error), CM2_OK, &error))
			panel_close(panel);
		(void)close(pair[1]);
	}
	params = open_params(fds[0], 8192);
	params.identity.first_chip = 32;
	TEST_CHECK(context, panel_open(&params, &panel, &error) ==
	    CM2_ERR_INVALID && same_flags(fds[0], flags),
	    "a first chip of 32: %s", error.message);
	(void)close(fds[0]);
	(void)close(fds[1]);
}

/*
 * A viewer already gone fails nothing: the panel closes with one warning,
 * and later offers return at once.
 */
static void
test_open_viewer_gone(test_context_t *context)
{
	static uint8_t duty[LIGHTS_FULL];
	panel_frame_t frame = pattern_frame(1, duty);
	panel_params_t params;
	cm2_error_t error;
	panel_t *panel;
	uint64_t start, took;
	int fds[2];

	if (!TEST_REQUIRE(context, socketpair(AF_UNIX, SOCK_STREAM, 0, fds) ==
	    0, "no socket pair"))
		return;
	(void)close(fds[1]);
	params = open_params(fds[0], 65536);
	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, panel_open(&params, &panel, &error),
	    CM2_OK, &error)) {
		(void)close(fds[0]);
		return;
	}
	start = cm2_host_monotonic_ns();
	panel_channel_offer_frame(&panel->channel, &frame);
	took = cm2_host_monotonic_ns() - start;
	TEST_CHECK(context, panel->channel.closed &&
	    panel->channel.warned && took < NO_WAIT_NS,
	    "closed %d, warned %d, the offer took %llu ns",
	    panel->channel.closed, panel->channel.warned,
	    (unsigned long long)took);
	panel_close(panel);
}

/* Pacing, on a test clock. */

static uint64_t	clock_ns;
static uint64_t	slept_ns;
static uint32_t	sleeps;
static bool	sleep_early;	/* a sleep returns after half its time */

static uint64_t
test_now(void)
{
	return (clock_ns);
}

static void
test_sleep(uint64_t ns)
{
	uint64_t advance = sleep_early && ns > 1 ? ns / 2 : ns;

	sleeps++;
	slept_ns += advance;
	clock_ns += advance;
}

static void
pace_reset(panel_pace_t *pace)
{
	clock_ns = UINT64_C(1000000000);
	slept_ns = 0;
	sleeps = 0;
	sleep_early = false;
	panel_pace_init(pace, test_now, test_sleep);
}

/*
 * The first call anchors; a call 5 ms of modeled time ahead sleeps 5 ms;
 * a call behind sleeps nothing; 150 ms behind re-anchors; 400 ms ahead
 * returns with the clock at its target; an early-returning sleep still
 * brings the clock to the target; modeled time that goes back
 * re-anchors.
 */
static void
test_pacing(test_context_t *context)
{
	panel_pace_t pace;

	pace_reset(&pace);
	panel_pace_wait(&pace, 0);
	TEST_CHECK(context, pace.anchored && pace.anchor_time_ns == 0 &&
	    pace.anchor_host_ns == clock_ns && sleeps == 0,
	    "the first call did not anchor");

	panel_pace_wait(&pace, 5 * NS_PER_MS);
	TEST_CHECK(context, slept_ns == 5 * NS_PER_MS &&
	    clock_ns == UINT64_C(1000000000) + 5 * NS_PER_MS,
	    "5 ms ahead slept %llu ns", (unsigned long long)slept_ns);

	clock_ns += 20 * NS_PER_MS;
	slept_ns = 0;
	panel_pace_wait(&pace, 10 * NS_PER_MS);
	TEST_CHECK(context, slept_ns == 0 && pace.anchor_time_ns == 0,
	    "a call behind slept %llu ns", (unsigned long long)slept_ns);

	clock_ns += 150 * NS_PER_MS;
	panel_pace_wait(&pace, 11 * NS_PER_MS);
	TEST_CHECK(context, slept_ns == 0 && pace.anchor_time_ns ==
	    11 * NS_PER_MS && pace.anchor_host_ns == clock_ns,
	    "150 ms behind did not re-anchor");

	panel_pace_wait(&pace, 411 * NS_PER_MS);
	TEST_CHECK(context, clock_ns == pace.anchor_host_ns + 400 * NS_PER_MS,
	    "400 ms ahead ended %lld ns from its target",
	    (long long)(clock_ns - pace.anchor_host_ns - 400 * NS_PER_MS));

	sleep_early = true;
	sleeps = 0;
	panel_pace_wait(&pace, 511 * NS_PER_MS);
	TEST_CHECK(context, clock_ns == pace.anchor_host_ns + 500 * NS_PER_MS &&
	    sleeps > 1, "early sleeps ended %lld ns from the target after %u "
	    "sleeps", (long long)(clock_ns - pace.anchor_host_ns -
	    500 * NS_PER_MS), sleeps);
	sleep_early = false;

	panel_pace_wait(&pace, 3 * NS_PER_MS);
	TEST_CHECK(context, pace.anchor_time_ns == 3 * NS_PER_MS &&
	    pace.anchor_host_ns == clock_ns,
	    "modeled time that went back did not re-anchor");
}

/*
 * Calls whose modeled times advance by at most 1.2 ms each, as in the
 * full-system route, with host time passing at random between them,
 * never wait more than 1.2 ms in one call.
 */
static void
test_pacing_bound(test_context_t *context)
{
	const uint64_t step_max = 1200000;
	panel_pace_t pace;
	uint64_t seed = 3, time_ns = 0, longest = 0;

	pace_reset(&pace);
	for (int i = 0; i < 100000; i++) {
		uint64_t before;

		time_ns += next_random(&seed) % (step_max + 1);
		clock_ns += next_random(&seed) % (2 * step_max);
		before = clock_ns;
		panel_pace_wait(&pace, time_ns);
		if (clock_ns - before > longest)
			longest = clock_ns - before;
	}
	TEST_CHECK(context, longest <= step_max, "one call waited %llu ns",
	    (unsigned long long)longest);
}

/*
 * The observer without a panel paces in before_reply and drops its
 * anchor at the end; with a panel, its before_reply paces too.
 */
static void
test_pacing_observer(test_context_t *context)
{
	fe_observer_t observer;
	panel_pace_t pace;
	panel_t *panel;
	int viewer;

	pace_reset(&pace);
	panel_observer_init(&observer, NULL, &pace);
	TEST_CHECK(context, observer.before_reply != NULL &&
	    observer.after_reply == NULL && observer.ended != NULL,
	    "the pacing observer's members");
	observer.before_reply(observer.context, 0);
	observer.before_reply(observer.context, 2 * NS_PER_MS);
	TEST_CHECK(context, slept_ns == 2 * NS_PER_MS, "slept %llu ns",
	    (unsigned long long)slept_ns);
	observer.ended(observer.context, NULL, FE_END_EXIT, "exit");
	TEST_CHECK(context, !pace.anchored, "the end kept the anchor");

	panel_observer_init(&observer, NULL, NULL);
	TEST_CHECK(context, observer.before_reply == NULL &&
	    observer.after_reply == NULL && observer.ended == NULL,
	    "an observer of nothing has members");

	if (!open_on_pair(context, 8192, &panel, &viewer))
		return;
	pace_reset(&pace);
	panel_observer_init(&observer, panel, &pace);
	observer.before_reply(observer.context, 0);
	observer.before_reply(observer.context, 3 * NS_PER_MS);
	TEST_CHECK(context, slept_ns == 3 * NS_PER_MS,
	    "the panel's observer slept %llu ns", (unsigned long long)slept_ns);
	panel_close(panel);
	(void)close(viewer);
}

static const test_case_t cases[] = {
	TEST_CASE(test_duty_quantization),
	TEST_CASE(test_frames),
	TEST_CASE(test_held_duties),
	TEST_CASE(test_encoding),
	TEST_CASE(test_encoding_hello_symbols),
	TEST_CASE(test_encoding_statistics),
	TEST_CASE(test_encoding_microcode),
	TEST_CASE(test_microcode_after_dropped_stats),
	TEST_CASE(test_sequence_wrap),
	TEST_CASE(test_send_classification),
	TEST_CASE(test_outbox_never_read),
	TEST_CASE(test_outbox_random_slices),
	TEST_CASE(test_viewer_closes),
	TEST_CASE(test_viewer_writes),
	TEST_CASE(test_end_never_read),
	TEST_CASE(test_end_with_reader),
	TEST_CASE(test_end_reason_checked),
	TEST_CASE(test_close_without_end),
	TEST_CASE(test_offer_sample),
	TEST_CASE(test_dropped_change_offered_again),
	TEST_CASE(test_stats_samples),
	TEST_CASE(test_open_channel),
	TEST_CASE(test_open_refusals),
	TEST_CASE(test_open_viewer_gone),
	TEST_CASE(test_pacing),
	TEST_CASE(test_pacing_bound),
	TEST_CASE(test_pacing_observer),
};

int
main(void)
{
	return (test_main("panel", cases, CM2_NITEMS(cases)));
}

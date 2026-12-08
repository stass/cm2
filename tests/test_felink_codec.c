/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * felink codec tests: every frame type round-trips through encode and decode
 * with the magic, sizes and offsets of cm2-qemu docs/interop/vme-remote.rst,
 * and every framing and field rule rejects its case, at and just beyond each
 * boundary, naming the field. Cases start from a valid frame encoded by the
 * codec and change one byte or one field, so each case breaks one rule.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include <cm2/error.h>

#include "felink/felink.h"
#include "frontend/frontend.h"
#include "frontend/le.h"
#include "harness.h"

/* One byte to change in a valid frame, and what the decoder must say. */
typedef struct byte_case {
	const char	*name;
	size_t		 offset;
	uint8_t		 value;
	const char	*message;	/* NULL: the frame must be accepted */
} byte_case_t;

/* One little-endian field to set in a valid frame, and the verdict. */
typedef struct field_case {
	const char	*name;
	size_t		 offset;
	size_t		 bytes;		/* 1, 4 or 8 */
	uint64_t	 value;
	const char	*message;	/* NULL: the frame must be accepted */
} field_case_t;

/* The first time a stamp, HELLO's start and BYE's clock may not name. */
#define STAMP_LIMIT	(UINT64_C(1) << 62)
/* The longest quantum and bus timeout. */
#define PERIOD_MAX	(UINT64_C(1) << 60)

static void	check_other_major_refusal(test_context_t *context);

static void
init_version(uint8_t version[FE_VERSION_BYTES], const char *text)
{
	bzero(version, FE_VERSION_BYTES);
	memcpy(version, text, strlen(text));
}

static felink_frame_t
valid_hello(void)
{
	felink_frame_t frame;

	bzero(&frame, sizeof(frame));
	frame.seq = 1;
	frame.type = FELINK_HELLO;
	frame.u.hello.major = 1;
	frame.u.hello.minor = 1;
	frame.u.hello.instruction_ns = 16;
	frame.u.hello.am_mask = (UINT64_C(1) << 0x39) | (UINT64_C(1) << 0x3d);
	frame.u.hello.base = 0x800000;
	frame.u.hello.size = 0x20000;
	frame.u.hello.bus_timeout_ns = 204800;
	frame.u.hello.quantum_ns = 1000000;
	frame.u.hello.start_ns = 123456789;
	init_version(frame.u.hello.version, "QEMU 11.1.2 cm2-qemu abcdef");
	return (frame);
}

static felink_frame_t
valid_access(fe_kind_t kind)
{
	felink_frame_t frame;

	bzero(&frame, sizeof(frame));
	frame.seq = 7;
	frame.type = FELINK_ACCESS;
	frame.u.access.stamp_ns = 5000;
	frame.u.access.kind = kind;
	switch (kind) {
	case FE_READ:
	case FE_WRITE:
		frame.u.access.width = 4;
		frame.u.access.am = 0x3d;
		frame.u.access.address = 0x804000;
		frame.u.access.data = kind == FE_WRITE ? 0xdeadbeef : 0;
		break;
	case FE_IACK:
		frame.u.access.width = 1;
		frame.u.access.level = 3;
		break;
	case FE_RESET:
		break;
	}
	return (frame);
}

static felink_frame_t
valid_hello_reply(void)
{
	felink_frame_t frame;

	bzero(&frame, sizeof(frame));
	frame.seq = 1;
	frame.type = FELINK_HELLO_REPLY;
	frame.u.hello_reply.major = 1;
	frame.u.hello_reply.minor = 1;
	frame.u.hello_reply.status = FELINK_ACCEPTED;
	frame.u.hello_reply.irq_levels = 0x04;
	frame.u.hello_reply.window_count = 2;
	frame.u.hello_reply.windows[0] =
	    (felink_window_t){ .base = 0x804000, .size = 0x400 };
	frame.u.hello_reply.windows[1] =
	    (felink_window_t){ .base = 0x814000, .size = 0x400 };
	frame.u.hello_reply.credit = 16;
	frame.u.hello_reply.image.default_value = 0;
	frame.u.hello_reply.image.count = 2;
	frame.u.hello_reply.image.entries[0] = (fe_image_entry_t){
	    .mask = 0xfc00, .match = 0x0000, .value = 0xf0200000 };
	frame.u.hello_reply.image.entries[1] = (fe_image_entry_t){
	    .mask = 0xfc00, .match = 0x0c00, .value = 0x34 };
	return (frame);
}

/* A refusal of HELLO's instruction time: nothing after the field. */
static felink_frame_t
valid_refusal(void)
{
	felink_frame_t frame;

	bzero(&frame, sizeof(frame));
	frame.seq = 1;
	frame.type = FELINK_HELLO_REPLY;
	frame.u.hello_reply.major = 1;
	frame.u.hello_reply.minor = 1;
	frame.u.hello_reply.status = FELINK_REFUSED_FIELD;
	frame.u.hello_reply.field = FELINK_FIELD_INSTRUCTION;
	return (frame);
}

static felink_frame_t
valid_reply(void)
{
	felink_frame_t frame;

	bzero(&frame, sizeof(frame));
	frame.seq = 7;
	frame.type = FELINK_REPLY;
	frame.u.reply.completion_ns = 5100;
	frame.u.reply.status = FE_OK;
	frame.u.reply.data = 0x12345678;
	frame.u.reply.credit = 3;
	frame.u.reply.irq_levels = 0x04;
	return (frame);
}

static felink_frame_t
simple_frame(felink_type_t type, uint64_t time_ns)
{
	felink_frame_t frame;

	bzero(&frame, sizeof(frame));
	frame.seq = 9;
	frame.type = type;
	switch (type) {
	case FELINK_YIELD:
		frame.u.yield.stamp_ns = time_ns;
		frame.u.yield.pausable = true;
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

/* Decode a whole frame from bytes as the session does. */
static cm2_status_t
decode_bytes(const uint8_t *bytes, uint16_t minor, felink_frame_t *frame,
    cm2_error_t *error)
{
	felink_header_t header;
	cm2_status_t status;

	cm2_error_clear(error);
	status = felink_decode_header(bytes, &header, error);
	if (status != CM2_OK)
		return (status);
	return (felink_decode(&header, bytes, minor, frame, error));
}

static void
check_round_trip(test_context_t *context, const felink_frame_t *frame,
    uint16_t minor)
{
	uint8_t bytes[FELINK_MAX_FRAME_BYTES];
	felink_frame_t decoded;
	cm2_error_t error;
	size_t length;

	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, felink_check(frame, minor, &error),
	    CM2_OK, &error))
		return;
	length = felink_encode(frame, bytes);
	TEST_CHECK(context, length == felink_frame_bytes((uint8_t)frame->type),
	    "%s encoded in %zu bytes",
	    felink_type_name((uint8_t)frame->type), length);
	TEST_CHECK(context, le16_get(bytes + 6) == length,
	    "%s length field %u", felink_type_name((uint8_t)frame->type),
	    le16_get(bytes + 6));
	if (!TEST_REQUIRE_STATUS(context, decode_bytes(bytes, minor, &decoded,
	    &error), CM2_OK, &error))
		return;
	TEST_CHECK(context, memcmp(&decoded, frame, sizeof(decoded)) == 0,
	    "%s did not round-trip", felink_type_name((uint8_t)frame->type));
}

/* Change one byte of a valid frame per case and decode it. */
static void
check_byte_cases(test_context_t *context, const felink_frame_t *valid,
    uint16_t minor, const byte_case_t *cases, size_t count)
{
	uint8_t bytes[FELINK_MAX_FRAME_BYTES];
	felink_frame_t decoded;
	cm2_error_t error;
	cm2_status_t status;

	for (size_t i = 0; i < count; i++) {
		(void)felink_encode(valid, bytes);
		bytes[cases[i].offset] = cases[i].value;
		status = decode_bytes(bytes, minor, &decoded, &error);
		if (cases[i].message == NULL) {
			TEST_CHECK(context, status == CM2_OK,
			    "%s: rejected: %s", cases[i].name, error.message);
			continue;
		}
		TEST_CHECK(context, status == CM2_ERR_INVALID,
		    "%s: accepted", cases[i].name);
		TEST_CHECK(context, status == CM2_OK ||
		    strstr(error.message, cases[i].message) != NULL,
		    "%s: message \"%s\" lacks \"%s\"", cases[i].name,
		    error.message, cases[i].message);
	}
}

/* Set one field of a valid frame per case and decode it. */
static void
check_field_cases(test_context_t *context, const felink_frame_t *valid,
    uint16_t minor, const field_case_t *cases, size_t count)
{
	uint8_t bytes[FELINK_MAX_FRAME_BYTES];
	felink_frame_t decoded;
	cm2_error_t error;
	cm2_status_t status;

	for (size_t i = 0; i < count; i++) {
		(void)felink_encode(valid, bytes);
		switch (cases[i].bytes) {
		case 1:
			bytes[cases[i].offset] = (uint8_t)cases[i].value;
			break;
		case 4:
			le32_put(bytes + cases[i].offset,
			    (uint32_t)cases[i].value);
			break;
		default:
			le64_put(bytes + cases[i].offset, cases[i].value);
			break;
		}
		status = decode_bytes(bytes, minor, &decoded, &error);
		if (cases[i].message == NULL) {
			TEST_CHECK(context, status == CM2_OK,
			    "%s: rejected: %s", cases[i].name, error.message);
			continue;
		}
		TEST_CHECK(context, status == CM2_ERR_INVALID,
		    "%s: accepted", cases[i].name);
		TEST_CHECK(context, status == CM2_OK ||
		    strstr(error.message, cases[i].message) != NULL,
		    "%s: message \"%s\" lacks \"%s\"", cases[i].name,
		    error.message, cases[i].message);
	}
}

/*
 * The layout of cm2-qemu docs/interop/vme-remote.rst, read from the encoded
 * bytes, so that an offset the encoder and the decoder share wrongly still
 * fails: the magic, each type's size, HELLO's flags in the header, and
 * HELLO_REPLY's fields.
 */
static void
test_layout(test_context_t *context)
{
	const struct {
		felink_type_t	type;
		size_t		bytes;
	} sizes[] = {
		{ FELINK_HELLO, 112 }, { FELINK_ACCESS, 40 },
		{ FELINK_YIELD, 24 }, { FELINK_DETACH, 32 },
		{ FELINK_BYE, 24 }, { FELINK_HELLO_REPLY, 296 },
		{ FELINK_REPLY, 40 },
	};
	uint8_t bytes[FELINK_MAX_FRAME_BYTES];
	felink_frame_t frame;

	for (size_t i = 0; i < CM2_NITEMS(sizes); i++)
		TEST_CHECK(context, felink_frame_bytes((uint8_t)sizes[i].type) ==
		    sizes[i].bytes, "%s is %zu bytes, not %zu",
		    felink_type_name((uint8_t)sizes[i].type),
		    felink_frame_bytes((uint8_t)sizes[i].type), sizes[i].bytes);

	frame = valid_hello();
	frame.u.hello.flags = FELINK_FLAG_RESUME;
	(void)felink_encode(&frame, bytes);
	TEST_CHECK(context, memcmp(bytes, "VMER", 4) == 0,
	    "the magic is not VMER");
	TEST_CHECK(context, bytes[5] == 0x08, "HELLO's RESUME flag is 0x%02x",
	    bytes[5]);

	frame = valid_hello_reply();
	(void)felink_encode(&frame, bytes);
	TEST_CHECK(context, bytes[20] == 0 && bytes[21] == 0 &&
	    bytes[22] == 0x04 && bytes[23] == 2 && bytes[24] == 2 &&
	    le32_get(bytes + 28) == 16 && le32_get(bytes + 32) == 0 &&
	    le32_get(bytes + 40) == 0x804000 &&
	    le32_get(bytes + 44) == 0x400 &&
	    le32_get(bytes + 48) == 0x814000 &&
	    le32_get(bytes + 104) == 0xfc00 &&
	    le32_get(bytes + 112) == 0xf0200000 &&
	    le32_get(bytes + 116 + 4) == 0x0c00,
	    "an accepting HELLO_REPLY's fields are not at their offsets");
	frame = valid_refusal();
	(void)felink_encode(&frame, bytes);
	TEST_CHECK(context, bytes[20] == 2 && bytes[21] == 20,
	    "a refusal's status and field are not at 20 and 21");
}

static void
test_round_trips(test_context_t *context)
{
	const fe_kind_t kinds[] = { FE_READ, FE_WRITE, FE_IACK, FE_RESET };
	felink_frame_t frame;

	frame = valid_hello();
	check_round_trip(context, &frame, 0);
	frame.u.hello.flags = FELINK_FLAG_RESUME;
	check_round_trip(context, &frame, 0);
	frame = valid_hello_reply();
	check_round_trip(context, &frame, 1);
	frame = valid_refusal();
	check_round_trip(context, &frame, 1);
	for (size_t i = 0; i < CM2_NITEMS(kinds); i++) {
		frame = valid_access(kinds[i]);
		check_round_trip(context, &frame, 0);
	}
	frame = valid_access(FE_WRITE);
	frame.u.access.posted = true;
	check_round_trip(context, &frame, 1);
	frame = simple_frame(FELINK_YIELD, 1000000);
	check_round_trip(context, &frame, 1);
	frame = simple_frame(FELINK_DETACH, 2000);
	check_round_trip(context, &frame, 1);
	frame = simple_frame(FELINK_BYE, STAMP_LIMIT - 1);
	check_round_trip(context, &frame, 1);
	frame = valid_reply();
	check_round_trip(context, &frame, 1);
	frame.u.reply.pause = true;
	check_round_trip(context, &frame, 1);
}

static void
test_header_rules(test_context_t *context)
{
	const felink_frame_t yield = simple_frame(FELINK_YIELD, 1000);
	const felink_frame_t access = valid_access(FE_READ);
	const felink_frame_t bye = simple_frame(FELINK_BYE, 1000);
	const felink_frame_t reply = valid_reply();
	const byte_case_t yield_cases[] = {
		{ "magic", 0, 'X', "magic" },
		{ "magic last byte", 3, 'L', "magic" },
		{ "unknown type 0", 4, 0x00, "unknown type" },
		{ "unknown type 6", 4, 0x06, "unknown type" },
		{ "unknown type 0x83", 4, 0x83, "unknown type" },
		{ "length one short", 6, FELINK_YIELD_BYTES - 1, "length" },
		{ "length one long", 6, FELINK_YIELD_BYTES + 1, "length" },
		{ "length high byte", 7, 1, "length" },
		{ "type of another size", 4, FELINK_ACCESS, "length" },
		{ "POSTED on YIELD", 5, FELINK_FLAG_POSTED, "flags" },
		{ "PAUSE on YIELD", 5, FELINK_FLAG_PAUSE, "flags" },
		{ "RESUME on YIELD", 5, FELINK_FLAG_RESUME, "flags" },
		{ "undefined flag", 5, 0x10, "flags" },
		{ "PAUSABLE alone", 5, FELINK_FLAG_PAUSABLE, NULL },
	};
	/* HELLO's flags are a parameter the session accepts or refuses. */
	const felink_frame_t hello = valid_hello();
	const byte_case_t hello_cases[] = {
		{ "RESUME on HELLO", 5, FELINK_FLAG_RESUME, NULL },
		{ "every flag on HELLO", 5, 0xff, NULL },
	};
	const byte_case_t access_cases[] = {
		{ "PAUSABLE on ACCESS", 5, FELINK_FLAG_PAUSABLE, "flags" },
		{ "PAUSE on ACCESS", 5, FELINK_FLAG_PAUSE, "flags" },
	};
	const byte_case_t bye_cases[] = {
		{ "PAUSABLE on BYE", 5, FELINK_FLAG_PAUSABLE, "flags" },
		{ "POSTED on BYE", 5, FELINK_FLAG_POSTED, "flags" },
	};
	const byte_case_t reply_cases[] = {
		{ "PAUSABLE on REPLY", 5, FELINK_FLAG_PAUSABLE, "flags" },
		{ "POSTED on REPLY", 5, FELINK_FLAG_POSTED, "flags" },
	};

	check_byte_cases(context, &yield, 1, yield_cases,
	    CM2_NITEMS(yield_cases));
	check_byte_cases(context, &hello, 1, hello_cases,
	    CM2_NITEMS(hello_cases));
	check_byte_cases(context, &access, 1, access_cases,
	    CM2_NITEMS(access_cases));
	check_byte_cases(context, &bye, 1, bye_cases, CM2_NITEMS(bye_cases));
	check_byte_cases(context, &reply, 1, reply_cases,
	    CM2_NITEMS(reply_cases));
}

static void
test_access_rules(test_context_t *context)
{
	const felink_frame_t read = valid_access(FE_READ);
	const felink_frame_t write = valid_access(FE_WRITE);
	const felink_frame_t iack = valid_access(FE_IACK);
	const felink_frame_t reset = valid_access(FE_RESET);
	const byte_case_t read_cases[] = {
		{ "kind 0", 24, 0, "kind" },
		{ "kind 5", 24, 5, "kind" },
		{ "width 3", 25, 3, "width" },
		{ "width 8", 25, 8, "width" },
		{ "width 0", 25, 0, "width" },
		{ "width 2 aligned", 25, 2, NULL },
		{ "am 63", 26, 63, NULL },
		{ "am 64", 26, 64, "am" },
		{ "level 1 on READ", 27, 1, "level" },
		{ "address misaligned", 28, 0x02, "address" },
		{ "data on READ", 32, 1, "data" },
		{ "POSTED on READ", 5, FELINK_FLAG_POSTED, "POSTED" },
		{ "reserved byte 36", 36, 1, "reserved" },
		{ "reserved byte 39", 39, 1, "reserved" },
	};
	const field_case_t stamp_cases[] = {
		{ "stamp at 2^62", 16, 8, STAMP_LIMIT, "2^62" },
		{ "stamp at 2^63 - 1", 16, 8, (uint64_t)INT64_MAX, "2^62" },
		{ "stamp below 2^62", 16, 8, STAMP_LIMIT - 1, NULL },
	};
	const byte_case_t write_cases[] = {
		{ "POSTED under minor 0", 5, FELINK_FLAG_POSTED, "minor 0" },
		{ "width 1, wide data", 25, 1, "wider" },
	};
	const byte_case_t iack_cases[] = {
		{ "level 0", 27, 0, "level" },
		{ "level 7", 27, 7, NULL },
		{ "level 8", 27, 8, "level" },
		{ "width 2", 25, 2, "width" },
		{ "am on IACK", 26, 0x3d, "am" },
		{ "address on IACK", 28, 4, "address" },
		{ "data on IACK", 32, 1, "data" },
	};
	const byte_case_t reset_cases[] = {
		{ "width 1", 25, 1, "width" },
		{ "level 1", 27, 1, "level" },
		{ "address", 31, 1, "address" },
	};

	check_byte_cases(context, &read, 1, read_cases,
	    CM2_NITEMS(read_cases));
	check_field_cases(context, &read, 1, stamp_cases,
	    CM2_NITEMS(stamp_cases));
	check_byte_cases(context, &write, 0, write_cases,
	    CM2_NITEMS(write_cases));
	check_byte_cases(context, &iack, 1, iack_cases,
	    CM2_NITEMS(iack_cases));
	check_byte_cases(context, &reset, 1, reset_cases,
	    CM2_NITEMS(reset_cases));
}

static void
test_hello_rules(test_context_t *context)
{
	const felink_frame_t hello = valid_hello();
	felink_frame_t other_major, decoded;
	uint8_t bytes[FELINK_MAX_FRAME_BYTES];
	cm2_error_t error;
	const byte_case_t cases[] = {
		/* The session, not the codec, checks the instruction time. */
		{ "instruction_ns 0", 20, 0, NULL },
		{ "instruction_ns high byte", 23, 0xff, NULL },
		{ "version control byte", 64, 0x07, "version" },
		{ "version byte above 0x7e", 65, 0x80, "version" },
		{ "version text after NUL", 111, 'x', "version" },
		{ "future minor", 18, 9, NULL },
	};
	const field_case_t field_cases[] = {
		{ "am_mask 0", 24, 8, 0, "am_mask" },
		{ "am_mask of every modifier", 24, 8, UINT64_MAX, NULL },
		{ "base not a multiple of 4", 32, 4, 0x800002, "base" },
		{ "base a multiple of 4", 32, 4, 0x800004, NULL },
		{ "size 0", 36, 4, 0, "size" },
		/* base 0x800000 plus size: 2^32 is the end of the space. */
		{ "window to 2^32", 36, 4, 0xff800000, NULL },
		{ "window past 2^32", 36, 4, 0xff800001, "2^32" },
		{ "bus timeout 0", 40, 8, 0, "bus timeout" },
		{ "bus timeout 2^60", 40, 8, PERIOD_MAX, NULL },
		{ "bus timeout above 2^60", 40, 8, PERIOD_MAX + 1,
		    "bus timeout" },
		{ "quantum 0", 48, 8, 0, "quantum" },
		{ "quantum 2^60", 48, 8, PERIOD_MAX, NULL },
		{ "quantum above 2^60", 48, 8, PERIOD_MAX + 1, "quantum" },
		{ "start below 2^62", 56, 8, STAMP_LIMIT - 1, NULL },
		{ "start at 2^62", 56, 8, STAMP_LIMIT, "start" },
		{ "start at 2^63 - 1", 56, 8, (uint64_t)INT64_MAX, "start" },
	};
	felink_frame_t full_version;

	check_byte_cases(context, &hello, 0, cases, CM2_NITEMS(cases));
	check_field_cases(context, &hello, 0, field_cases,
	    CM2_NITEMS(field_cases));

	/* A version that fills all 48 bytes needs no NUL. */
	full_version = hello;
	memset(full_version.u.hello.version, 'v', FE_VERSION_BYTES);
	check_round_trip(context, &full_version, 0);

	/*
	 * A HELLO of another major keeps its size and version fields; the
	 * rest is not read, so even a nonsense body decodes and the session
	 * can refuse it.
	 */
	other_major = hello;
	other_major.u.hello.major = 2;
	(void)felink_encode(&other_major, bytes);
	memset(bytes + 20, 0xff, FELINK_HELLO_BYTES - 20);
	if (TEST_REQUIRE_STATUS(context, decode_bytes(bytes, 0, &decoded,
	    &error), CM2_OK, &error)) {
		TEST_CHECK(context, decoded.u.hello.major == 2 &&
		    decoded.u.hello.minor == 1,
		    "major %u minor %u", decoded.u.hello.major,
		    decoded.u.hello.minor);
	}
}

static void
test_yield_detach_and_bye_rules(test_context_t *context)
{
	const felink_frame_t detach = simple_frame(FELINK_DETACH, 1000);
	const felink_frame_t bye = simple_frame(FELINK_BYE, 1000);
	const byte_case_t detach_cases[] = {
		{ "reason 0", 24, 0, "reason" },
		{ "reason 1", 24, 1, NULL },
		{ "reason 4", 24, 4, NULL },
		{ "reason 5", 24, 5, "reason" },
		{ "reserved 25", 25, 1, "reserved" },
		{ "reserved 31", 31, 1, "reserved" },
	};
	/* Every frame's time sits at offset 16. */
	const field_case_t time_cases[] = {
		{ "time below 2^62", 16, 8, STAMP_LIMIT - 1, NULL },
		{ "time at 2^62", 16, 8, STAMP_LIMIT, "2^62" },
		{ "time at 2^64 - 1", 16, 8, UINT64_MAX, "2^62" },
	};
	const felink_frame_t yield = simple_frame(FELINK_YIELD, 1000);

	check_byte_cases(context, &detach, 1, detach_cases,
	    CM2_NITEMS(detach_cases));
	check_field_cases(context, &detach, 1, time_cases,
	    CM2_NITEMS(time_cases));
	check_field_cases(context, &bye, 1, time_cases,
	    CM2_NITEMS(time_cases));
	check_field_cases(context, &yield, 1, time_cases,
	    CM2_NITEMS(time_cases));
}

static void
test_reply_rules(test_context_t *context)
{
	const felink_frame_t reply = valid_reply();
	const byte_case_t cases[] = {
		{ "status 4", 24, 4, "DISCONNECT" },	/* levels still set */
		{ "status 5", 24, 5, "status" },
		{ "irq bit 7", 25, 0x84, "bit 7" },
		{ "reserved 26", 26, 1, "reserved" },
		{ "reserved 37", 37, 1, "reserved" },
		{ "credit 65536", 34, 1, "credit" },
	};
	felink_frame_t frame, decoded;
	uint8_t bytes[FELINK_MAX_FRAME_BYTES];
	cm2_error_t error;

	check_byte_cases(context, &reply, 1, cases, CM2_NITEMS(cases));

	/* Credit means nothing under minor 0. */
	(void)felink_encode(&reply, bytes);
	TEST_CHECK(context, decode_bytes(bytes, 0, &decoded, &error) ==
	    CM2_ERR_INVALID && strstr(error.message, "minor 0") != NULL,
	    "credit under minor 0 accepted: %s", error.message);

	/* The largest credit is allowed; DISCONNECT with nothing else is. */
	frame = reply;
	frame.u.reply.credit = FE_CREDIT_MAX;
	check_round_trip(context, &frame, 1);
	frame = reply;
	frame.u.reply.status = FE_DISCONNECT;
	frame.u.reply.irq_levels = 0;
	frame.u.reply.credit = 0;
	frame.u.reply.data = 0;
	check_round_trip(context, &frame, 0);
}

static void
test_hello_reply_rules(test_context_t *context)
{
	const felink_frame_t reply = valid_hello_reply();
	const felink_frame_t refusal = valid_refusal();
	const byte_case_t cases[] = {
		{ "major 2", 16, 2, "major" },
		{ "status 3", 20, 3, "status" },
		{ "status 4", 20, 4, "status" },
		{ "field with status 0", 21, 20, "field" },
		{ "irq bit 7", 22, 0x80, "bit 7" },
		{ "9 windows", 23, 9, "windows" },
		{ "17 image entries", 24, 17, "image" },
		{ "reserved 25", 25, 1, "reserved" },
		{ "reserved 27", 27, 1, "reserved" },
		{ "reserved 36", 36, 1, "reserved" },
		{ "reserved 39", 39, 1, "reserved" },
		{ "unused window", 40 + 2 * 8, 1, "unused window" },
		{ "last unused window", 103, 1, "unused window" },
		{ "unused image entry", 104 + 2 * 12, 1, "unused image" },
		{ "last unused image entry", 295, 1, "unused image" },
		{ "minor 0 with windows", 18, 0, "minor 0" },
	};
	/* A refusal names one HELLO field and carries nothing after it. */
	const byte_case_t refusal_cases[] = {
		{ "field 5", 21, 5, NULL },
		{ "field 56", 21, 56, NULL },
		{ "field 0", 21, 0, "field" },
		{ "field 16, the major", 21, 16, "field" },
		{ "field 18, the minor", 21, 18, "field" },
		{ "field 21", 21, 21, "field" },
		{ "field 64, the version", 21, 64, "field" },
		{ "status 1 with a field", 20, 1, "field" },
		{ "irq", 22, 0x04, "after the field" },
		{ "a window", 23, 1, "after the field" },
		{ "an image entry", 24, 1, "after the field" },
		{ "credit", 28, 1, "after the field" },
		{ "image_default", 32, 1, "after the field" },
	};

	/* A used posting window is nonempty. */
	const field_case_t window_cases[] = {
		{ "an empty used window", 40 + 8 + 4, 4, 0, "empty" },
		{ "a one-byte used window", 40 + 8 + 4, 4, 1, NULL },
	};

	check_byte_cases(context, &reply, 1, cases, CM2_NITEMS(cases));
	check_field_cases(context, &reply, 1, window_cases,
	    CM2_NITEMS(window_cases));
	check_byte_cases(context, &refusal, 1, refusal_cases,
	    CM2_NITEMS(refusal_cases));
	check_other_major_refusal(context);
}

/*
 * The bytes of a HELLO_REPLY of major 2, minor 3, with the given status
 * and field, and every byte after field 0xff: a layout cm2 does not know.
 */
static void
other_major_reply_bytes(uint8_t *bytes, felink_hello_status_t status,
    felink_hello_field_t field)
{
	felink_frame_t refusal = valid_refusal();

	refusal.u.hello_reply.status = FELINK_REFUSED_MAJOR;
	refusal.u.hello_reply.field = FELINK_FIELD_NONE;
	(void)felink_encode(&refusal, bytes);
	le16_put(bytes + 16, 2);
	le16_put(bytes + 18, 3);
	bytes[20] = (uint8_t)status;
	bytes[21] = (uint8_t)field;
	memset(bytes + 22, 0xff, FELINK_HELLO_REPLY_BYTES - 22);
}

/*
 * A status-1 refusal carries the server's own major and its highest minor
 * under it. Every major keeps HELLO_REPLY's size and its fields up to
 * field, so one of another major decodes up to field and its tail reads
 * as zero, whatever the bytes hold; its field is still 0. Any other
 * status of another major is malformed, and so is a refusal that carries
 * a tail.
 */
static void
check_other_major_refusal(test_context_t *context)
{
	felink_frame_t decoded, tailed;
	const felink_hello_reply_t *reply = &decoded.u.hello_reply;
	uint8_t bytes[FELINK_MAX_FRAME_BYTES];
	cm2_error_t error;

	other_major_reply_bytes(bytes, FELINK_REFUSED_MAJOR,
	    FELINK_FIELD_NONE);
	if (TEST_REQUIRE_STATUS(context, decode_bytes(bytes, 1, &decoded,
	    &error), CM2_OK, &error)) {
		TEST_CHECK(context, reply->major == 2 && reply->minor == 3 &&
		    reply->status == FELINK_REFUSED_MAJOR,
		    "major %u minor %u status %u", reply->major, reply->minor,
		    (unsigned int)reply->status);
		TEST_CHECK(context, reply->irq_levels == 0 &&
		    reply->window_count == 0 && reply->image.count == 0 &&
		    reply->image.default_value == 0 && reply->credit == 0,
		    "the tail of a major-2 refusal decodes as zero");
	}

	other_major_reply_bytes(bytes, FELINK_REFUSED_MAJOR,
	    FELINK_FIELD_INSTRUCTION);
	TEST_CHECK(context, decode_bytes(bytes, 1, &decoded, &error) ==
	    CM2_ERR_INVALID && strstr(error.message, "field") != NULL,
	    "a status-1 refusal of major 2 naming a field: %s",
	    error.message);

	other_major_reply_bytes(bytes, FELINK_REFUSED_FIELD,
	    FELINK_FIELD_INSTRUCTION);
	TEST_CHECK(context, decode_bytes(bytes, 1, &decoded, &error) ==
	    CM2_ERR_INVALID && strstr(error.message, "major") != NULL,
	    "a status-2 refusal of major 2: %s", error.message);

	/* The encoder's side: a refusal of another major carries no tail. */
	tailed = valid_refusal();
	tailed.u.hello_reply.major = 2;
	tailed.u.hello_reply.status = FELINK_REFUSED_MAJOR;
	tailed.u.hello_reply.field = FELINK_FIELD_NONE;
	tailed.u.hello_reply.window_count = FELINK_MAX_WINDOWS + 1;
	TEST_CHECK(context, felink_check(&tailed, 1, &error) ==
	    CM2_ERR_INVALID,
	    "felink_check passes a major-2 refusal with %u windows",
	    (unsigned int)tailed.u.hello_reply.window_count);
}

/* The REPLY rules that depend on the frame answered. */
static void
test_reply_against_request(test_context_t *context)
{
	const uint64_t timeout = 204800;
	felink_frame_t read = valid_access(FE_READ);
	felink_frame_t write = valid_access(FE_WRITE);
	felink_frame_t iack = valid_access(FE_IACK);
	felink_frame_t reset = valid_access(FE_RESET);
	felink_frame_t yield = simple_frame(FELINK_YIELD, 5000);
	felink_reply_t reply;
	cm2_error_t error;

	read.u.access.width = 2;
	bzero(&reply, sizeof(reply));
	reply.completion_ns = 5000 + timeout;
	reply.status = FE_OK;
	reply.data = 0xffff;
	TEST_CHECK_STATUS(context, felink_check_reply(&reply, &read, timeout,
	    &error), CM2_OK, &error);

	reply.completion_ns = 5000 + timeout + 1;
	TEST_CHECK(context, felink_check_reply(&reply, &read, timeout,
	    &error) == CM2_ERR_INVALID, "completion past the deadline");
	reply.completion_ns = 4999;
	TEST_CHECK(context, felink_check_reply(&reply, &read, timeout,
	    &error) == CM2_ERR_INVALID, "completion before the stamp");
	reply.completion_ns = 5000;
	reply.data = 0x10000;
	TEST_CHECK(context, felink_check_reply(&reply, &read, timeout,
	    &error) == CM2_ERR_INVALID, "data wider than a 2-byte read");
	reply.data = 0;
	reply.status = FE_PASS;
	TEST_CHECK(context, felink_check_reply(&reply, &read, timeout,
	    &error) == CM2_ERR_INVALID, "PASS answering a READ");
	reply.status = FE_OK;
	reply.pause = true;
	TEST_CHECK(context, felink_check_reply(&reply, &read, timeout,
	    &error) == CM2_ERR_INVALID, "PAUSE answering an ACCESS");
	reply.pause = false;

	reply.data = 1;
	TEST_CHECK(context, felink_check_reply(&reply, &write, timeout,
	    &error) == CM2_ERR_INVALID, "data answering a WRITE");
	reply.data = 0;
	reply.status = FE_BERR;
	reply.completion_ns = 5100;
	TEST_CHECK_STATUS(context, felink_check_reply(&reply, &write, timeout,
	    &error), CM2_OK, &error);

	/* A TIMEOUT comes exactly at the bus timer's deadline. */
	reply.status = FE_TIMEOUT;
	reply.completion_ns = 5000 + timeout;
	TEST_CHECK_STATUS(context, felink_check_reply(&reply, &read, timeout,
	    &error), CM2_OK, &error);
	reply.completion_ns = 5000;
	TEST_CHECK(context, felink_check_reply(&reply, &read, timeout,
	    &error) == CM2_ERR_INVALID, "a TIMEOUT at the stamp");
	reply.completion_ns = 5000 + timeout - 1;
	TEST_CHECK(context, felink_check_reply(&reply, &write, timeout,
	    &error) == CM2_ERR_INVALID, "a TIMEOUT before the deadline");

	reply.status = FE_OK;
	reply.completion_ns = 5000;
	reply.data = 0x100;
	TEST_CHECK(context, felink_check_reply(&reply, &iack, timeout,
	    &error) == CM2_ERR_INVALID, "a vector of 0x100");
	reply.data = 0;
	reply.status = FE_PASS;
	reply.completion_ns = 5001;
	TEST_CHECK(context, felink_check_reply(&reply, &iack, timeout,
	    &error) == CM2_ERR_INVALID, "a passing IACK that takes time");

	reply.status = FE_TIMEOUT;
	reply.completion_ns = 5000;
	TEST_CHECK(context, felink_check_reply(&reply, &reset, timeout,
	    &error) == CM2_ERR_INVALID, "TIMEOUT answering a RESET");

	reply.status = FE_OK;
	reply.completion_ns = 5001;
	TEST_CHECK(context, felink_check_reply(&reply, &yield, timeout,
	    &error) == CM2_ERR_INVALID, "a yield that takes time");
	reply.completion_ns = 5000;
	reply.pause = true;
	TEST_CHECK_STATUS(context, felink_check_reply(&reply, &yield, timeout,
	    &error), CM2_OK, &error);
	yield.u.yield.pausable = false;
	TEST_CHECK(context, felink_check_reply(&reply, &yield, timeout,
	    &error) == CM2_ERR_INVALID, "PAUSE on a yield not pausable");
}

static const test_case_t cases[] = {
	TEST_CASE(test_layout),
	TEST_CASE(test_round_trips),
	TEST_CASE(test_header_rules),
	TEST_CASE(test_access_rules),
	TEST_CASE(test_hello_rules),
	TEST_CASE(test_yield_detach_and_bye_rules),
	TEST_CASE(test_reply_rules),
	TEST_CASE(test_hello_reply_rules),
	TEST_CASE(test_reply_against_request),
};

int
main(void)
{
	return (test_main("felink_codec", cases, CM2_NITEMS(cases)));
}

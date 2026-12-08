/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The felink codec (felink/felink.h).
 *
 * Decoding has two steps for every type. The parse step reads the fixed
 * layout into a felink_frame_t and checks what the structure does not
 * keep: reserved bytes, unused table entries and the flags. The check step
 * (check_frame) applies every field's rule to the structure. Encoding
 * writes the same layout, and felink_check() runs the same check step on
 * a frame cm2 is about to send, so each rule is written once and holds in
 * both directions.
 *
 * Offsets below are from the start of the frame, header included, as the
 * tables of cm2-qemu docs/interop/vme-remote.rst give them.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <strings.h>

#include <cm2/error.h>

#include "felink/felink.h"
#include "frontend/frontend.h"
#include "frontend/le.h"

static const uint8_t felink_magic[4] = { 'V', 'M', 'E', 'R' };

/* HELLO_REPLY's tables: 8 windows of 8 bytes, 16 image entries of 12. */
#define WINDOWS_OFFSET		40
#define WINDOW_BYTES		8
#define IMAGE_OFFSET		104
#define IMAGE_ENTRY_BYTES	12

static bool	bytes_are_zero(const uint8_t *bytes, size_t length);
static cm2_status_t check_access(const felink_access_t *access,
		    uint16_t minor, cm2_error_t *error);
static cm2_status_t check_frame(const felink_frame_t *frame, uint16_t minor,
		    cm2_error_t *error);
static cm2_status_t check_hello(const felink_hello_t *hello,
		    cm2_error_t *error);
static cm2_status_t check_hello_reply(const felink_hello_reply_t *reply,
		    cm2_error_t *error);
static cm2_status_t check_period(const char *field, uint64_t period_ns,
		    cm2_error_t *error);
static cm2_status_t check_refusal_empty(const felink_hello_reply_t *reply,
		    cm2_error_t *error);
static cm2_status_t check_reply_fields(const felink_reply_t *reply,
		    uint16_t minor, cm2_error_t *error);
static cm2_status_t check_protocol_time(const char *type, const char *field,
		    uint64_t time_ns, cm2_error_t *error);
static cm2_status_t check_time(const char *type, const char *field,
		    uint64_t time_ns, cm2_error_t *error);
static bool	hello_field_refusable(felink_hello_field_t field);
static uint8_t	flags_allowed(felink_type_t type);
static uint8_t	frame_flags(const felink_frame_t *frame);
static cm2_status_t parse_payload(const felink_header_t *header,
		    const uint8_t *bytes, felink_frame_t *frame,
		    cm2_error_t *error);

size_t
felink_frame_bytes(uint8_t type)
{
	switch (type) {
	case FELINK_HELLO:
		return (FELINK_HELLO_BYTES);
	case FELINK_ACCESS:
		return (FELINK_ACCESS_BYTES);
	case FELINK_YIELD:
		return (FELINK_YIELD_BYTES);
	case FELINK_DETACH:
		return (FELINK_DETACH_BYTES);
	case FELINK_BYE:
		return (FELINK_BYE_BYTES);
	case FELINK_HELLO_REPLY:
		return (FELINK_HELLO_REPLY_BYTES);
	case FELINK_REPLY:
		return (FELINK_REPLY_BYTES);
	default:
		return (0);
	}
}

const char *
felink_type_name(uint8_t type)
{
	switch (type) {
	case FELINK_HELLO:
		return ("HELLO");
	case FELINK_ACCESS:
		return ("ACCESS");
	case FELINK_YIELD:
		return ("YIELD");
	case FELINK_DETACH:
		return ("DETACH");
	case FELINK_BYE:
		return ("BYE");
	case FELINK_HELLO_REPLY:
		return ("HELLO_REPLY");
	case FELINK_REPLY:
		return ("REPLY");
	default:
		return ("unknown");
	}
}

cm2_status_t
felink_decode_header(const uint8_t bytes[FELINK_HEADER_BYTES],
    felink_header_t *header, cm2_error_t *error)
{
	size_t expected;

	if (bcmp(bytes, felink_magic, sizeof(felink_magic)) != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "felink header: wrong magic"));
	expected = felink_frame_bytes(bytes[4]);
	if (expected == 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "felink header: unknown type 0x%02x", bytes[4]));

	bzero(header, sizeof(*header));
	header->type = (felink_type_t)bytes[4];
	header->flags = bytes[5];
	header->length = le16_get(bytes + 6);
	header->seq = le64_get(bytes + 8);

	if (header->length != expected)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "felink header: length %u is not %zu for %s",
		    header->length, expected, felink_type_name(bytes[4])));
	if ((header->flags & ~flags_allowed(header->type)) != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "felink header: flags 0x%02x not allowed on %s",
		    header->flags, felink_type_name(bytes[4])));
	return (CM2_OK);
}

cm2_status_t
felink_decode(const felink_header_t *header, const uint8_t *bytes,
    uint16_t minor, felink_frame_t *frame, cm2_error_t *error)
{
	cm2_status_t status;

	bzero(frame, sizeof(*frame));
	frame->seq = header->seq;
	frame->type = header->type;
	status = parse_payload(header, bytes, frame, error);
	if (status != CM2_OK)
		return (status);
	return (check_frame(frame, minor, error));
}

cm2_status_t
felink_check(const felink_frame_t *frame, uint16_t minor, cm2_error_t *error)
{
	return (check_frame(frame, minor, error));
}

size_t
felink_encode(const felink_frame_t *frame,
    uint8_t bytes[FELINK_MAX_FRAME_BYTES])
{
	const felink_hello_reply_t *hello_reply = &frame->u.hello_reply;
	const felink_hello_t *hello = &frame->u.hello;
	const felink_access_t *access = &frame->u.access;
	const felink_reply_t *reply = &frame->u.reply;
	size_t length;

	length = felink_frame_bytes((uint8_t)frame->type);
	bzero(bytes, length);
	bcopy(felink_magic, bytes, sizeof(felink_magic));
	bytes[4] = (uint8_t)frame->type;
	bytes[5] = frame_flags(frame);
	le16_put(bytes + 6, (uint16_t)length);
	le64_put(bytes + 8, frame->seq);

	switch (frame->type) {
	case FELINK_HELLO:
		le16_put(bytes + 16, hello->major);
		le16_put(bytes + 18, hello->minor);
		le32_put(bytes + 20, hello->instruction_ns);
		le64_put(bytes + 24, hello->am_mask);
		le32_put(bytes + 32, hello->base);
		le32_put(bytes + 36, hello->size);
		le64_put(bytes + 40, hello->bus_timeout_ns);
		le64_put(bytes + 48, hello->quantum_ns);
		le64_put(bytes + 56, hello->start_ns);
		bcopy(hello->version, bytes + 64, FE_VERSION_BYTES);
		break;
	case FELINK_HELLO_REPLY:
		le16_put(bytes + 16, hello_reply->major);
		le16_put(bytes + 18, hello_reply->minor);
		bytes[20] = (uint8_t)hello_reply->status;
		bytes[21] = (uint8_t)hello_reply->field;
		bytes[22] = hello_reply->irq_levels;
		bytes[23] = hello_reply->window_count;
		bytes[24] = hello_reply->image.count;
		le32_put(bytes + 28, hello_reply->credit);
		le32_put(bytes + 32, hello_reply->image.default_value);
		for (size_t i = 0; i < hello_reply->window_count; i++) {
			uint8_t *entry = bytes + WINDOWS_OFFSET +
			    i * WINDOW_BYTES;

			le32_put(entry, hello_reply->windows[i].base);
			le32_put(entry + 4, hello_reply->windows[i].size);
		}
		for (size_t i = 0; i < hello_reply->image.count; i++) {
			const fe_image_entry_t *image =
			    &hello_reply->image.entries[i];
			uint8_t *entry = bytes + IMAGE_OFFSET +
			    i * IMAGE_ENTRY_BYTES;

			le32_put(entry, image->mask);
			le32_put(entry + 4, image->match);
			le32_put(entry + 8, image->value);
		}
		break;
	case FELINK_ACCESS:
		le64_put(bytes + 16, access->stamp_ns);
		bytes[24] = (uint8_t)access->kind;
		bytes[25] = access->width;
		bytes[26] = access->am;
		bytes[27] = access->level;
		le32_put(bytes + 28, access->address);
		le32_put(bytes + 32, access->data);
		break;
	case FELINK_YIELD:
		le64_put(bytes + 16, frame->u.yield.stamp_ns);
		break;
	case FELINK_DETACH:
		le64_put(bytes + 16, frame->u.detach.stamp_ns);
		bytes[24] = (uint8_t)frame->u.detach.reason;
		break;
	case FELINK_BYE:
		le64_put(bytes + 16, frame->u.bye.final_ns);
		break;
	case FELINK_REPLY:
		le64_put(bytes + 16, reply->completion_ns);
		bytes[24] = (uint8_t)reply->status;
		bytes[25] = reply->irq_levels;
		le32_put(bytes + 28, reply->data);
		le32_put(bytes + 32, reply->credit);
		break;
	}
	return (length);
}

/*
 * A REPLY's rules that depend on what it answers. The completion range
 * keeps every reply inside the bus timer, and the fixed completions say
 * that a yield, a reset, a passing acknowledge and a DISCONNECT take no
 * time, and that a TIMEOUT comes exactly at the bus timer's deadline.
 */
cm2_status_t
felink_check_reply(const felink_reply_t *reply, const felink_frame_t *request,
    uint64_t bus_timeout_ns, cm2_error_t *error)
{
	uint64_t stamp_ns;
	bool allowed, completes_at_stamp, has_data, times_out;
	fe_kind_t kind;

	if (request->type == FELINK_YIELD) {
		stamp_ns = request->u.yield.stamp_ns;
		allowed = reply->status == FE_OK ||
		    reply->status == FE_DISCONNECT;
		completes_at_stamp = true;
		has_data = false;
		times_out = false;
		if (reply->pause && !request->u.yield.pausable)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "REPLY: PAUSE on a yield that is not pausable"));
	} else if (request->type == FELINK_ACCESS) {
		stamp_ns = request->u.access.stamp_ns;
		kind = request->u.access.kind;
		times_out = reply->status == FE_TIMEOUT;
		if (reply->pause)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "REPLY: PAUSE on a reply to an ACCESS"));
		switch (kind) {
		case FE_READ:
		case FE_WRITE:
			allowed = reply->status != FE_PASS;
			completes_at_stamp = reply->status == FE_DISCONNECT;
			has_data = kind == FE_READ && reply->status == FE_OK;
			break;
		case FE_IACK:
			allowed = reply->status == FE_OK ||
			    reply->status == FE_PASS ||
			    reply->status == FE_DISCONNECT;
			completes_at_stamp = reply->status != FE_OK;
			has_data = reply->status == FE_OK;
			break;
		case FE_RESET:
		default:
			allowed = reply->status == FE_OK ||
			    reply->status == FE_DISCONNECT;
			completes_at_stamp = true;
			has_data = false;
			break;
		}
		if (has_data && kind == FE_READ &&
		    request->u.access.width < 4 &&
		    (reply->data >> (8 * request->u.access.width)) != 0)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "REPLY: data 0x%x wider than the read",
			    reply->data));
		if (has_data && kind == FE_IACK && reply->data >= 0x100)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "REPLY: vector 0x%x is not below 0x100",
			    reply->data));
	} else {
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "REPLY: answers a %s frame",
		    felink_type_name((uint8_t)request->type)));
	}

	if (!allowed)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "REPLY: status %u not allowed here",
		    (unsigned int)reply->status));
	if (!has_data && reply->data != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "REPLY: data 0x%x where none is returned", reply->data));
	if (reply->completion_ns < stamp_ns ||
	    reply->completion_ns - stamp_ns > bus_timeout_ns ||
	    (completes_at_stamp && reply->completion_ns != stamp_ns) ||
	    (times_out && reply->completion_ns - stamp_ns != bus_timeout_ns))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "REPLY: completion %llu ns outside its range from the "
		    "stamp %llu ns", (unsigned long long)reply->completion_ns,
		    (unsigned long long)stamp_ns));
	return (CM2_OK);
}

/*
 * The flags each type may carry; the header decode rejects any other.
 * HELLO's flags are not a framing rule but a parameter, RESUME or a mode
 * the front end asks for, which the session accepts or refuses with
 * status 2 and field 5, so every bit passes here.
 */
static uint8_t
flags_allowed(felink_type_t type)
{
	switch (type) {
	case FELINK_HELLO:
		return (0xff);
	case FELINK_ACCESS:
		return (FELINK_FLAG_POSTED);
	case FELINK_YIELD:
		return (FELINK_FLAG_PAUSABLE);
	case FELINK_REPLY:
		return (FELINK_FLAG_PAUSE);
	case FELINK_DETACH:
	case FELINK_BYE:
	case FELINK_HELLO_REPLY:
		break;
	}
	return (0);
}

static uint8_t
frame_flags(const felink_frame_t *frame)
{
	switch (frame->type) {
	case FELINK_HELLO:
		return (frame->u.hello.flags);
	case FELINK_ACCESS:
		return (frame->u.access.posted ? FELINK_FLAG_POSTED : 0);
	case FELINK_YIELD:
		return (frame->u.yield.pausable ? FELINK_FLAG_PAUSABLE : 0);
	case FELINK_REPLY:
		return (frame->u.reply.pause ? FELINK_FLAG_PAUSE : 0);
	case FELINK_DETACH:
	case FELINK_BYE:
	case FELINK_HELLO_REPLY:
		break;
	}
	return (0);
}

/*
 * The parse step: the layout into the structure, with the checks of
 * reserved bytes and unused entries that the structure cannot express.
 */
static cm2_status_t
parse_payload(const felink_header_t *header, const uint8_t *bytes,
    felink_frame_t *frame, cm2_error_t *error)
{
	felink_hello_reply_t *hello_reply = &frame->u.hello_reply;
	felink_hello_t *hello = &frame->u.hello;
	felink_access_t *access = &frame->u.access;
	felink_reply_t *reply = &frame->u.reply;
	const uint8_t *entry;

	switch (header->type) {
	case FELINK_HELLO:
		hello->flags = header->flags;
		hello->major = le16_get(bytes + 16);
		hello->minor = le16_get(bytes + 18);
		/*
		 * Every major keeps the version fields; only major 1's layout
		 * is read further.
		 */
		if (hello->major != FELINK_MAJOR)
			return (CM2_OK);
		hello->instruction_ns = le32_get(bytes + 20);
		hello->am_mask = le64_get(bytes + 24);
		hello->base = le32_get(bytes + 32);
		hello->size = le32_get(bytes + 36);
		hello->bus_timeout_ns = le64_get(bytes + 40);
		hello->quantum_ns = le64_get(bytes + 48);
		hello->start_ns = le64_get(bytes + 56);
		bcopy(bytes + 64, hello->version, FE_VERSION_BYTES);
		return (CM2_OK);
	case FELINK_HELLO_REPLY:
		hello_reply->major = le16_get(bytes + 16);
		hello_reply->minor = le16_get(bytes + 18);
		hello_reply->status = (felink_hello_status_t)bytes[20];
		hello_reply->field = (felink_hello_field_t)bytes[21];
		/*
		 * Every major keeps the fields up to field; only major 1's
		 * layout is read further, so another major's tail stays zero.
		 * Of another major only a status-1 refusal is valid.
		 */
		if (hello_reply->major != FELINK_MAJOR)
			return (CM2_OK);
		hello_reply->irq_levels = bytes[22];
		hello_reply->window_count = bytes[23];
		hello_reply->image.count = bytes[24];
		hello_reply->credit = le32_get(bytes + 28);
		hello_reply->image.default_value = le32_get(bytes + 32);
		if (!bytes_are_zero(bytes + 25, 3) ||
		    !bytes_are_zero(bytes + 36, 4))
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "HELLO_REPLY: reserved bytes are not zero"));
		if (hello_reply->window_count > FELINK_MAX_WINDOWS ||
		    hello_reply->image.count > FE_IMAGE_MAX)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "HELLO_REPLY: %u windows or %u image entries, more "
			    "than %u or %u", hello_reply->window_count,
			    hello_reply->image.count, FELINK_MAX_WINDOWS,
			    FE_IMAGE_MAX));
		for (size_t i = 0; i < FELINK_MAX_WINDOWS; i++) {
			entry = bytes + WINDOWS_OFFSET + i * WINDOW_BYTES;
			if (i >= hello_reply->window_count) {
				if (!bytes_are_zero(entry, WINDOW_BYTES))
					return (cm2_error_set(error,
					    CM2_ERR_INVALID, "HELLO_REPLY: "
					    "unused window %zu is not zero",
					    i));
				continue;
			}
			hello_reply->windows[i].base = le32_get(entry);
			hello_reply->windows[i].size = le32_get(entry + 4);
		}
		for (size_t i = 0; i < FE_IMAGE_MAX; i++) {
			entry = bytes + IMAGE_OFFSET + i * IMAGE_ENTRY_BYTES;
			if (i >= hello_reply->image.count) {
				if (!bytes_are_zero(entry, IMAGE_ENTRY_BYTES))
					return (cm2_error_set(error,
					    CM2_ERR_INVALID, "HELLO_REPLY: "
					    "unused image entry %zu is not "
					    "zero", i));
				continue;
			}
			hello_reply->image.entries[i].mask = le32_get(entry);
			hello_reply->image.entries[i].match =
			    le32_get(entry + 4);
			hello_reply->image.entries[i].value =
			    le32_get(entry + 8);
		}
		return (CM2_OK);
	case FELINK_ACCESS:
		access->stamp_ns = le64_get(bytes + 16);
		access->kind = (fe_kind_t)bytes[24];
		access->width = bytes[25];
		access->am = bytes[26];
		access->level = bytes[27];
		access->address = le32_get(bytes + 28);
		access->data = le32_get(bytes + 32);
		access->posted = (header->flags & FELINK_FLAG_POSTED) != 0;
		if (!bytes_are_zero(bytes + 36, 4))
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "ACCESS: reserved bytes are not zero"));
		return (CM2_OK);
	case FELINK_YIELD:
		frame->u.yield.stamp_ns = le64_get(bytes + 16);
		frame->u.yield.pausable =
		    (header->flags & FELINK_FLAG_PAUSABLE) != 0;
		return (CM2_OK);
	case FELINK_DETACH:
		frame->u.detach.stamp_ns = le64_get(bytes + 16);
		frame->u.detach.reason = (felink_detach_reason_t)bytes[24];
		if (!bytes_are_zero(bytes + 25, 7))
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "DETACH: reserved bytes are not zero"));
		return (CM2_OK);
	case FELINK_BYE:
		frame->u.bye.final_ns = le64_get(bytes + 16);
		return (CM2_OK);
	case FELINK_REPLY:
		reply->completion_ns = le64_get(bytes + 16);
		reply->status = (fe_status_t)bytes[24];
		reply->irq_levels = bytes[25];
		reply->data = le32_get(bytes + 28);
		reply->credit = le32_get(bytes + 32);
		reply->pause = (header->flags & FELINK_FLAG_PAUSE) != 0;
		if (!bytes_are_zero(bytes + 26, 2) ||
		    !bytes_are_zero(bytes + 36, 4))
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "REPLY: reserved bytes are not zero"));
		return (CM2_OK);
	}
	return (cm2_error_set(error, CM2_ERR_INVALID,
	    "felink: unknown type 0x%02x", (unsigned int)header->type));
}

/* The check step: every field's own rule. */
static cm2_status_t
check_frame(const felink_frame_t *frame, uint16_t minor, cm2_error_t *error)
{
	const felink_detach_t *detach = &frame->u.detach;

	switch (frame->type) {
	case FELINK_HELLO:
		return (check_hello(&frame->u.hello, error));
	case FELINK_HELLO_REPLY:
		return (check_hello_reply(&frame->u.hello_reply, error));
	case FELINK_ACCESS:
		return (check_access(&frame->u.access, minor, error));
	case FELINK_YIELD:
		return (check_protocol_time("YIELD", "stamp",
		    frame->u.yield.stamp_ns, error));
	case FELINK_DETACH:
		if (detach->reason < FELINK_DETACH_FIELD ||
		    detach->reason > FELINK_DETACH_PAUSE)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "DETACH: reason %u is not 1 to 4",
			    (unsigned int)detach->reason));
		return (check_protocol_time("DETACH", "stamp", detach->stamp_ns,
		    error));
	case FELINK_BYE:
		return (check_protocol_time("BYE", "final clock",
		    frame->u.bye.final_ns, error));
	case FELINK_REPLY:
		return (check_reply_fields(&frame->u.reply, minor, error));
	}
	return (cm2_error_set(error, CM2_ERR_INVALID,
	    "felink: unknown type 0x%02x", (unsigned int)frame->type));
}

/*
 * HELLO of major 1: each field's own rule, which a HELLO breaks only by
 * being malformed. Whether the machine accepts the values, the flags
 * among them, is the session's question. The minor is the highest QEMU
 * implements, which may be one cm2 does not know: the session uses the
 * lower of the two. The instruction time and the minor have no rule of
 * their own, and the version string is printable ASCII padded with NUL
 * bytes, with no NUL when it fills all 48 bytes (fe_version_valid()).
 */
static cm2_status_t
check_hello(const felink_hello_t *hello, cm2_error_t *error)
{
	uint64_t window_end;
	cm2_status_t status;

	if (hello->major != FELINK_MAJOR)
		return (CM2_OK);
	if (hello->am_mask == 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "HELLO: am_mask is zero"));
	if (hello->base % 4 != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "HELLO: base 0x%08x is not a multiple of 4", hello->base));
	if (hello->size == 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "HELLO: window size is zero"));
	window_end = (uint64_t)hello->base + hello->size;
	if (window_end > UINT64_C(1) << 32)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "HELLO: window at 0x%08x of size 0x%08x ends past 2^32",
		    hello->base, hello->size));
	status = check_period("bus timeout", hello->bus_timeout_ns, error);
	if (status != CM2_OK)
		return (status);
	status = check_period("quantum", hello->quantum_ns, error);
	if (status != CM2_OK)
		return (status);
	status = check_protocol_time("HELLO", "start", hello->start_ns, error);
	if (status != CM2_OK)
		return (status);
	if (!fe_version_valid(hello->version))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "HELLO: version is not printable ASCII padded with NUL "
		    "bytes"));
	return (CM2_OK);
}

/*
 * HELLO_REPLY: a status of 0 to 2, the field a refusal of a value names
 * and nothing after it in any refusal, and an acceptance's levels, tables
 * and credit. A refusal of HELLO's major (status 1) carries the server's
 * own major, so it alone may be of another major. Another major's tail
 * is never read (parse_payload), so it decodes as zero and every rule
 * below holds for it; on encode the same rules keep its tail empty.
 */
static cm2_status_t
check_hello_reply(const felink_hello_reply_t *reply, cm2_error_t *error)
{
	cm2_status_t status;

	if (reply->major != FELINK_MAJOR &&
	    reply->status != FELINK_REFUSED_MAJOR)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "HELLO_REPLY: major %u with status %u; only a status-1 "
		    "refusal may be of a major other than %u", reply->major,
		    (unsigned int)reply->status, FELINK_MAJOR));
	if ((unsigned int)reply->status > FELINK_REFUSED_FIELD)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "HELLO_REPLY: status %u is not 0 to 2",
		    (unsigned int)reply->status));
	if (reply->status == FELINK_REFUSED_FIELD &&
	    !hello_field_refusable(reply->field))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "HELLO_REPLY: field %u is not a HELLO field a server may "
		    "refuse", (unsigned int)reply->field));
	if (reply->status != FELINK_REFUSED_FIELD &&
	    reply->field != FELINK_FIELD_NONE)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "HELLO_REPLY: field %u with status %u",
		    (unsigned int)reply->field, (unsigned int)reply->status));
	if (reply->status != FELINK_ACCEPTED) {
		status = check_refusal_empty(reply, error);
		if (status != CM2_OK)
			return (status);
	}
	if ((reply->irq_levels & ~FE_IRQ_LEVEL_MASK) != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "HELLO_REPLY: interrupt levels 0x%02x have bit 7 set",
		    reply->irq_levels));
	if (reply->window_count > FELINK_MAX_WINDOWS ||
	    reply->image.count > FE_IMAGE_MAX)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "HELLO_REPLY: too many windows or image entries"));
	/*
	 * Each used window is nonempty; whether it lies inside HELLO's
	 * window needs HELLO, which a frame alone does not carry.
	 */
	for (size_t i = 0; i < reply->window_count; i++) {
		if (reply->windows[i].size == 0)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "HELLO_REPLY: posting window %zu is empty", i));
	}
	if (reply->credit > FE_CREDIT_MAX)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "HELLO_REPLY: credit %u is above %u", reply->credit,
		    FE_CREDIT_MAX));
	if (reply->minor == 0 && (reply->window_count != 0 ||
	    reply->credit != 0))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "HELLO_REPLY: posting windows or credit under minor 0"));
	return (CM2_OK);
}

/*
 * ACCESS: each kind's width, modifier, level, address and data. The
 * window, the modifier mask and the time bounds are the session's and the
 * funnel's.
 */
static cm2_status_t
check_access(const felink_access_t *access, uint16_t minor,
    cm2_error_t *error)
{
	bool read_or_write = access->kind == FE_READ ||
	    access->kind == FE_WRITE;
	uint8_t width = access->width;

	if (access->kind < FE_READ || access->kind > FE_RESET)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "ACCESS: kind %u is not 1 to 4",
		    (unsigned int)access->kind));
	if (read_or_write && width != 1 && width != 2 && width != 4)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "ACCESS: width %u is not 1, 2 or 4", width));
	if (access->kind == FE_IACK && width != 1)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "ACCESS: width %u of an IACK is not 1", width));
	if (access->kind == FE_RESET && width != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "ACCESS: width %u of a RESET is not 0", width));
	if (read_or_write && access->am > 63)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "ACCESS: am 0x%02x is above 63", access->am));
	if (!read_or_write && access->am != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "ACCESS: am 0x%02x on %s", access->am,
		    fe_kind_name(access->kind)));
	if (access->kind == FE_IACK && (access->level < 1 || access->level > 7))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "ACCESS: IACK level %u is not 1 to 7", access->level));
	if (access->kind != FE_IACK && access->level != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "ACCESS: level %u on %s", access->level,
		    fe_kind_name(access->kind)));
	if (read_or_write && access->address % width != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "ACCESS: address 0x%08x is not %u-byte aligned",
		    access->address, width));
	if (!read_or_write && access->address != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "ACCESS: address 0x%08x on %s", access->address,
		    fe_kind_name(access->kind)));
	if (access->kind != FE_WRITE && access->data != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "ACCESS: data 0x%x on %s", access->data,
		    fe_kind_name(access->kind)));
	if (access->kind == FE_WRITE && width < 4 &&
	    (access->data >> (8 * width)) != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "ACCESS: data 0x%x is wider than %u bytes", access->data,
		    width));
	if (access->posted && access->kind != FE_WRITE)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "ACCESS: POSTED on %s", fe_kind_name(access->kind)));
	if (access->posted && minor < 1)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "ACCESS: POSTED under minor 0"));
	return (check_protocol_time("ACCESS", "stamp", access->stamp_ns,
	    error));
}

static cm2_status_t
check_reply_fields(const felink_reply_t *reply, uint16_t minor,
    cm2_error_t *error)
{
	if ((unsigned int)reply->status > FE_DISCONNECT)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "REPLY: status %u is not 0 to 4",
		    (unsigned int)reply->status));
	if ((reply->irq_levels & ~FE_IRQ_LEVEL_MASK) != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "REPLY: interrupt levels 0x%02x have bit 7 set",
		    reply->irq_levels));
	if (reply->credit > FE_CREDIT_MAX)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "REPLY: credit %u is above %u", reply->credit,
		    FE_CREDIT_MAX));
	if (minor == 0 && reply->credit != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "REPLY: credit %u under minor 0", reply->credit));
	if (reply->status == FE_DISCONNECT && (reply->irq_levels != 0 ||
	    reply->credit != 0))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "REPLY: interrupt levels or credit with DISCONNECT"));
	return (check_time("REPLY", "completion", reply->completion_ns,
	    error));
}

/*
 * A refusal carries nothing after its field: no levels, no posting window
 * or credit, and no disconnected image, its default value included.
 */
static cm2_status_t
check_refusal_empty(const felink_hello_reply_t *reply, cm2_error_t *error)
{
	if (reply->irq_levels != 0 || reply->window_count != 0 ||
	    reply->image.count != 0 || reply->credit != 0 ||
	    reply->image.default_value != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "HELLO_REPLY: a refusal with fields after the field"));
	return (CM2_OK);
}

/* The HELLO fields a refusal of status 2 may name. */
static bool
hello_field_refusable(felink_hello_field_t field)
{
	switch (field) {
	case FELINK_FIELD_FLAGS:
	case FELINK_FIELD_INSTRUCTION:
	case FELINK_FIELD_AM_MASK:
	case FELINK_FIELD_BASE:
	case FELINK_FIELD_SIZE:
	case FELINK_FIELD_BUS_TIMEOUT:
	case FELINK_FIELD_QUANTUM:
	case FELINK_FIELD_START:
		return (true);
	case FELINK_FIELD_NONE:
		break;
	}
	return (false);
}

/* HELLO's quantum and bus timeout: nonzero, and at most 2^60. */
static cm2_status_t
check_period(const char *field, uint64_t period_ns, cm2_error_t *error)
{
	if (period_ns == 0 || period_ns > FELINK_PERIOD_MAX)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "HELLO: %s %llu ns is not from 1 ns to 2^60 ns", field,
		    (unsigned long long)period_ns));
	return (CM2_OK);
}

/*
 * A time in the protocol's range (cm2-qemu docs/interop/vme-remote.rst,
 * Frames): a stamp, HELLO's start or BYE's clock, each below 2^62.
 */
static cm2_status_t
check_protocol_time(const char *type, const char *field, uint64_t time_ns,
    cm2_error_t *error)
{
	if (time_ns >= FELINK_STAMP_LIMIT)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "%s: %s %llu ns is not below 2^62 ns", type, field,
		    (unsigned long long)time_ns));
	return (CM2_OK);
}

/* A completion: within the funnel's time range. */
static cm2_status_t
check_time(const char *type, const char *field, uint64_t time_ns,
    cm2_error_t *error)
{
	if (time_ns > FELINK_TIME_MAX)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "%s: %s %llu ns is beyond the clock's range", type, field,
		    (unsigned long long)time_ns));
	return (CM2_OK);
}

static bool
bytes_are_zero(const uint8_t *bytes, size_t length)
{
	for (size_t i = 0; i < length; i++) {
		if (bytes[i] != 0)
			return (false);
	}
	return (true);
}

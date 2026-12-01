/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Encoding and decoding of the recording format (frontend/recording.h).
 * Decoding validates every byte: a reserved byte that is not zero, a flag
 * a record type does not define or a field outside its rule fails the
 * record, naming the field, so no value from a recording reaches the
 * funnel unchecked.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include <cm2/budget.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/sha256.h>

#include "core/internal.h"
#include "frontend/frontend.h"
#include "frontend/le.h"
#include "frontend/recording.h"

/* The header's layout: byte offsets of its fields. */
#define HDR_MAGIC		0
#define HDR_VERSION		8
#define HDR_SIZE		12
#define HDR_CONFIG		16
#define HDR_COST_MODEL		48
#define HDR_ROUTE		52
#define HDR_POSTING		53
#define HDR_FELINK_MAJOR	54
#define HDR_FELINK_MINOR	56
#define HDR_STRICT		58
#define HDR_RESERVED_1		59
#define HDR_INSTRUCTION		60
#define HDR_START		64
#define HDR_QUANTUM		72
#define HDR_BUS_TIMEOUT		80
#define HDR_FE_VERSION		88
#define HDR_EEPROM		136
#define HDR_START_SNAPSHOT	168
#define HDR_LIMIT_HOST_MEMORY	200
#define HDR_LIMIT_MICROCYCLES	208
#define HDR_LIMIT_TRACE_BYTES	216
#define HDR_CONFIG_TEXT		FE_RECORD_CONFIG_TEXT_OFFSET

_Static_assert(HDR_FELINK_MINOR + 2 == HDR_STRICT &&
    HDR_STRICT + 1 == HDR_RESERVED_1 &&
    HDR_RESERVED_1 + 1 == HDR_INSTRUCTION && HDR_INSTRUCTION + 4 == HDR_START,
    "the strict switch, one reserved byte and the instruction time follow "
    "the felink minor");
_Static_assert(HDR_FE_VERSION + FE_VERSION_BYTES == HDR_EEPROM,
    "the front-end version string ends where the EEPROM digest starts");
_Static_assert(HDR_EEPROM + 32 == HDR_START_SNAPSHOT,
    "the EEPROM digest ends where the starting snapshot digest starts");
_Static_assert(HDR_START_SNAPSHOT + 32 == HDR_LIMIT_HOST_MEMORY,
    "the starting snapshot digest ends where the budget limits start");
_Static_assert(HDR_LIMIT_HOST_MEMORY + 8 == HDR_LIMIT_MICROCYCLES &&
    HDR_LIMIT_MICROCYCLES + 8 == HDR_LIMIT_TRACE_BYTES &&
    HDR_LIMIT_TRACE_BYTES + 8 == HDR_CONFIG_TEXT,
    "one 8-byte limit per resource precedes the configuration text");
_Static_assert(CM2_RESOURCE_COUNT == 3, "the header has three limits");
_Static_assert(HDR_SIZE + 4 == FE_RECORD_PREFIX_BYTES,
    "the prefix is the magic, the version and the size");
_Static_assert(HDR_CONFIG_TEXT + CM2_CONFIG_TEXT_MAX == FE_RECORD_HEADER_BYTES,
    "the configuration text ends the header");

static const uint8_t record_magic[8] = { 'C', 'M', '2', 'F', 'R', 'E', 'C', 0 };

/* Where the header keeps each resource's budget limit. */
static const size_t limit_offsets[CM2_RESOURCE_COUNT] = {
	[CM2_RESOURCE_HOST_MEMORY] = HDR_LIMIT_HOST_MEMORY,
	[CM2_RESOURCE_MICROCYCLES] = HDR_LIMIT_MICROCYCLES,
	[CM2_RESOURCE_TRACE_BYTES] = HDR_LIMIT_TRACE_BYTES,
};

/*
 * The header's fields that hold the stream, each with the name a refusal
 * gives it. They all lie in the header's first STREAM_ENCODING_BYTES,
 * where encode_stream() writes them and nothing else.
 * fe_stream_difference() compares two encodings whole and reads the
 * table only to name the field that differs.
 */
#define STREAM_ENCODING_BYTES	(HDR_BUS_TIMEOUT + 8)

typedef struct stream_field {
	const char	*name;
	size_t		 offset;
	size_t		 width;
} stream_field_t;

static const stream_field_t stream_fields[] = {
	{ "start", HDR_START, 8 },
	{ "quantum", HDR_QUANTUM, 8 },
	{ "bus timeout", HDR_BUS_TIMEOUT, 8 },
	{ "instruction time", HDR_INSTRUCTION, 4 },
	{ "route", HDR_ROUTE, 1 },
	{ "posting switch", HDR_POSTING, 1 },
};

/* Flags of each record type. */
#define ACCESS_FLAG_POSTED	0x01
#define REPLY_FLAG_PAUSE	0x01
#define YIELD_FLAG_PAUSE	0x01
#define YIELD_FLAG_PAUSABLE	0x02

static bool	bytes_are_zero(const uint8_t *bytes, size_t length);
static cm2_status_t decode_access(const uint8_t *bytes, fe_access_t *access,
		    cm2_error_t *error);
static cm2_status_t decode_end(const uint8_t *bytes, fe_record_end_t *end,
		    cm2_error_t *error);
static cm2_status_t decode_reply(const uint8_t *bytes, fe_reply_t *reply,
		    cm2_error_t *error);
static cm2_status_t decode_yield(const uint8_t *bytes,
		    fe_record_yield_t *yield, cm2_error_t *error);
static cm2_status_t time_too_late(const char *type, uint64_t time_ns,
		    cm2_error_t *error);

bool
fe_version_valid(const uint8_t version[FE_VERSION_BYTES])
{
	size_t length;

	length = 0;
	while (length < FE_VERSION_BYTES && version[length] != '\0') {
		if (version[length] < 0x20 || version[length] > 0x7e)
			return (false);
		length++;
	}
	return (bytes_are_zero(version + length, FE_VERSION_BYTES - length));
}

cm2_status_t
fe_record_ident_check(const fe_record_ident_t *ident, cm2_error_t *error)
{
	cm2_config_t config;

	return (fe_record_ident_config(ident, &config, error));
}

/*
 * The fields of an identification, its configuration text last. The cost
 * model is a version, never 0, which a machine's parameters take to mean
 * the newest. A text
 * read from a file is untrusted, and cm2_config_from_carried() holds it
 * to the rules of every carried configuration: the canonical bytes, then
 * NUL bytes only, hashing to the identification's configuration hash.
 */
cm2_status_t
fe_record_ident_config(const fe_record_ident_t *ident, cm2_config_t *config,
    cm2_error_t *error)
{
	cm2_error_t why;

	if (ident->cost_model_version == 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "recording header: cost model 0 is no version"));
	if (ident->felink_major == 0 && ident->felink_minor != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "recording header: felink minor %u without a major",
		    ident->felink_minor));
	if (!fe_version_valid(ident->version))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "recording header: front-end version is not printable "
		    "ASCII padded with NUL bytes"));

	cm2_error_clear(&why);
	if (cm2_config_from_carried((const uint8_t *)ident->config_text,
	    ident->config_sha256, config, &why) != CM2_OK)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "recording header: %s", why.message));
	return (CM2_OK);
}

/*
 * Write the stream's fields where the header holds them, leaving every
 * other byte of the header's first STREAM_ENCODING_BYTES as it was.
 */
static void
encode_stream(const fe_stream_t *stream, uint8_t bytes[STREAM_ENCODING_BYTES])
{
	bytes[HDR_ROUTE] = (uint8_t)stream->route;
	bytes[HDR_POSTING] = stream->posting ? 1 : 0;
	le32_put(bytes + HDR_INSTRUCTION, stream->instruction_ns);
	le64_put(bytes + HDR_START, stream->start_ns);
	le64_put(bytes + HDR_QUANTUM, stream->quantum_ns);
	le64_put(bytes + HDR_BUS_TIMEOUT, stream->bus_timeout_ns);
}

const char *
fe_stream_difference(const fe_stream_t *a, const fe_stream_t *b)
{
	uint8_t encoded_a[STREAM_ENCODING_BYTES] = { 0 };
	uint8_t encoded_b[STREAM_ENCODING_BYTES] = { 0 };

	encode_stream(a, encoded_a);
	encode_stream(b, encoded_b);
	if (bcmp(encoded_a, encoded_b, sizeof(encoded_a)) == 0)
		return (NULL);
	for (size_t i = 0; i < CM2_NITEMS(stream_fields); i++) {
		const stream_field_t *field = &stream_fields[i];

		if (bcmp(encoded_a + field->offset, encoded_b + field->offset,
		    field->width) != 0)
			return (field->name);
	}
	cm2_fatal("fe_stream_difference: the encodings differ outside every "
	    "named field");
}

bool
fe_streams_equal(const fe_stream_t *a, const fe_stream_t *b)
{
	return (fe_stream_difference(a, b) == NULL);
}

void
fe_record_header_encode(const fe_record_header_t *header,
    uint8_t bytes[FE_RECORD_HEADER_BYTES])
{
	const fe_record_ident_t *ident = &header->ident;

	bzero(bytes, FE_RECORD_HEADER_BYTES);
	bcopy(record_magic, bytes + HDR_MAGIC, sizeof(record_magic));
	le32_put(bytes + HDR_VERSION, FE_RECORD_VERSION);
	le32_put(bytes + HDR_SIZE, FE_RECORD_HEADER_BYTES);
	bcopy(ident->config_sha256, bytes + HDR_CONFIG, 32);
	le32_put(bytes + HDR_COST_MODEL, ident->cost_model_version);
	encode_stream(&header->stream, bytes);
	le16_put(bytes + HDR_FELINK_MAJOR, ident->felink_major);
	le16_put(bytes + HDR_FELINK_MINOR, ident->felink_minor);
	bytes[HDR_STRICT] = ident->run.strict ? 1 : 0;
	bcopy(ident->version, bytes + HDR_FE_VERSION, FE_VERSION_BYTES);
	bcopy(ident->febi_eeprom_sha256, bytes + HDR_EEPROM, 32);
	bcopy(header->start_snapshot, bytes + HDR_START_SNAPSHOT, 32);
	for (int r = 0; r < CM2_RESOURCE_COUNT; r++)
		le64_put(bytes + limit_offsets[r], ident->run.limits.limit[r]);
	bcopy(ident->config_text, bytes + HDR_CONFIG_TEXT, CM2_CONFIG_TEXT_MAX);
}

cm2_status_t
fe_record_prefix_check(const uint8_t bytes[FE_RECORD_PREFIX_BYTES],
    cm2_error_t *error)
{
	uint32_t version, size;

	if (bcmp(bytes + HDR_MAGIC, record_magic, sizeof(record_magic)) != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "not a cm2 recording: wrong magic"));
	version = le32_get(bytes + HDR_VERSION);
	if (version != FE_RECORD_VERSION)
		return (cm2_error_set(error, CM2_ERR_UNSUPPORTED,
		    "recording format version %u is not the version %u this "
		    "cm2 reads; record the run again", version,
		    FE_RECORD_VERSION));
	size = le32_get(bytes + HDR_SIZE);
	if (size != FE_RECORD_HEADER_BYTES)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "recording header: size %u is not %u", size,
		    FE_RECORD_HEADER_BYTES));
	return (CM2_OK);
}

cm2_status_t
fe_record_header_decode(const uint8_t bytes[FE_RECORD_HEADER_BYTES],
    fe_record_header_t *header, cm2_config_t *config, cm2_error_t *error)
{
	fe_record_ident_t *ident = &header->ident;
	cm2_config_t parsed;
	cm2_status_t status;
	cm2_error_t why;

	status = fe_record_prefix_check(bytes, error);
	if (status != CM2_OK)
		return (status);
	if (bytes[HDR_POSTING] > 1)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "recording header: posting %u is not 0 or 1",
		    bytes[HDR_POSTING]));
	if (bytes[HDR_STRICT] > 1)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "recording header: strict %u is not 0 or 1",
		    bytes[HDR_STRICT]));
	if (bytes[HDR_RESERVED_1] != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "recording header: reserved byte %d is not zero",
		    HDR_RESERVED_1));

	bzero(header, sizeof(*header));
	bcopy(bytes + HDR_CONFIG, ident->config_sha256, 32);
	ident->cost_model_version = le32_get(bytes + HDR_COST_MODEL);
	ident->felink_major = le16_get(bytes + HDR_FELINK_MAJOR);
	ident->felink_minor = le16_get(bytes + HDR_FELINK_MINOR);
	ident->run.strict = bytes[HDR_STRICT] == 1;
	bcopy(bytes + HDR_FE_VERSION, ident->version, FE_VERSION_BYTES);
	bcopy(bytes + HDR_EEPROM, ident->febi_eeprom_sha256, 32);
	for (int r = 0; r < CM2_RESOURCE_COUNT; r++)
		ident->run.limits.limit[r] = le64_get(bytes +
		    limit_offsets[r]);
	bcopy(bytes + HDR_CONFIG_TEXT, ident->config_text, CM2_CONFIG_TEXT_MAX);
	bcopy(bytes + HDR_START_SNAPSHOT, header->start_snapshot, 32);
	header->stream.start_ns = le64_get(bytes + HDR_START);
	header->stream.quantum_ns = le64_get(bytes + HDR_QUANTUM);
	header->stream.bus_timeout_ns = le64_get(bytes + HDR_BUS_TIMEOUT);
	header->stream.instruction_ns = le32_get(bytes + HDR_INSTRUCTION);
	header->stream.route = (fe_route_t)bytes[HDR_ROUTE];
	header->stream.posting = bytes[HDR_POSTING] == 1;
	cm2_error_clear(&why);
	if (fe_stream_check(&header->stream, &why) != CM2_OK)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "recording header: %s", why.message));

	return (fe_record_ident_config(ident, config != NULL ? config :
	    &parsed, error));
}

void
fe_record_encode(const fe_record_t *record, uint8_t bytes[FE_RECORD_BYTES])
{
	const fe_access_t *access = &record->u.access;
	const fe_reply_t *reply = &record->u.reply;
	const fe_record_yield_t *yield = &record->u.yield;
	const fe_record_end_t *end = &record->u.end;

	bzero(bytes, FE_RECORD_BYTES);
	bytes[0] = (uint8_t)record->type;
	switch (record->type) {
	case FE_RECORD_ACCESS:
		bytes[1] = access->posted ? ACCESS_FLAG_POSTED : 0;
		bytes[2] = (uint8_t)access->kind;
		bytes[3] = access->width;
		bytes[4] = access->unit;
		bytes[5] = access->level;
		le32_put(bytes + 8, access->offset);
		le32_put(bytes + 12, access->data);
		le64_put(bytes + 16, access->stamp_ns);
		break;
	case FE_RECORD_REPLY:
		bytes[1] = reply->pause ? REPLY_FLAG_PAUSE : 0;
		bytes[2] = (uint8_t)reply->status;
		bytes[3] = reply->irq_levels;
		le32_put(bytes + 8, reply->data);
		le32_put(bytes + 12, reply->credit);
		le64_put(bytes + 16, reply->completion_ns);
		break;
	case FE_RECORD_YIELD:
		bytes[1] = (uint8_t)((yield->pause ? YIELD_FLAG_PAUSE : 0) |
		    (yield->pausable ? YIELD_FLAG_PAUSABLE : 0));
		le64_put(bytes + 8, yield->stamp_ns);
		break;
	case FE_RECORD_END:
		bytes[1] = (uint8_t)end->why;
		le32_put(bytes + 4, end->stop_code);
		le64_put(bytes + 8, end->records);
		le64_put(bytes + 16, end->time_ns);
		break;
	}
}

cm2_status_t
fe_record_decode(const uint8_t bytes[FE_RECORD_BYTES], fe_record_t *record,
    cm2_error_t *error)
{
	bzero(record, sizeof(*record));
	switch (bytes[0]) {
	case FE_RECORD_ACCESS:
		record->type = FE_RECORD_ACCESS;
		return (decode_access(bytes, &record->u.access, error));
	case FE_RECORD_REPLY:
		record->type = FE_RECORD_REPLY;
		return (decode_reply(bytes, &record->u.reply, error));
	case FE_RECORD_YIELD:
		record->type = FE_RECORD_YIELD;
		return (decode_yield(bytes, &record->u.yield, error));
	case FE_RECORD_END:
		record->type = FE_RECORD_END;
		return (decode_end(bytes, &record->u.end, error));
	default:
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "record type %u is not 1 to 4", bytes[0]));
	}
}

bool
fe_record_header_from_power_up(const fe_record_header_t *header)
{
	return (bytes_are_zero(header->start_snapshot,
	    sizeof(header->start_snapshot)));
}

cm2_status_t
fe_reply_check(const fe_reply_t *reply, cm2_error_t *error)
{
	if ((unsigned int)reply->status >= FE_DISCONNECT)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "REPLY: status %u is not 0 to 3 (a DISCONNECT is never "
		    "recorded)", (unsigned int)reply->status));
	if ((reply->irq_levels & ~FE_IRQ_LEVEL_MASK) != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "REPLY: interrupt levels 0x%02x have bit 7 set",
		    reply->irq_levels));
	if (reply->credit > FE_CREDIT_MAX)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "REPLY: credit %u is above %u", reply->credit,
		    FE_CREDIT_MAX));
	return (CM2_OK);
}

static cm2_status_t
decode_access(const uint8_t *bytes, fe_access_t *access, cm2_error_t *error)
{
	if ((bytes[1] & ~ACCESS_FLAG_POSTED) != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "ACCESS record: undefined flags 0x%02x", bytes[1]));
	if (!bytes_are_zero(bytes + 6, 2) || !bytes_are_zero(bytes + 24, 8))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "ACCESS record: reserved bytes are not zero"));

	access->posted = (bytes[1] & ACCESS_FLAG_POSTED) != 0;
	access->kind = (fe_kind_t)bytes[2];
	access->width = bytes[3];
	access->unit = bytes[4];
	access->level = bytes[5];
	access->offset = le32_get(bytes + 8);
	access->data = le32_get(bytes + 12);
	access->stamp_ns = le64_get(bytes + 16);
	if (access->stamp_ns > FE_TIME_MAX)
		return (time_too_late("ACCESS", access->stamp_ns, error));
	return (fe_access_check(access, FE_MAX_UNITS, error));
}

static cm2_status_t
decode_reply(const uint8_t *bytes, fe_reply_t *reply, cm2_error_t *error)
{
	if ((bytes[1] & ~REPLY_FLAG_PAUSE) != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "REPLY record: undefined flags 0x%02x", bytes[1]));
	if (!bytes_are_zero(bytes + 4, 4) || !bytes_are_zero(bytes + 24, 8))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "REPLY record: reserved bytes are not zero"));

	reply->pause = (bytes[1] & REPLY_FLAG_PAUSE) != 0;
	reply->status = (fe_status_t)bytes[2];
	reply->irq_levels = bytes[3];
	reply->data = le32_get(bytes + 8);
	reply->credit = le32_get(bytes + 12);
	reply->completion_ns = le64_get(bytes + 16);
	if (reply->completion_ns > FE_TIME_MAX)
		return (time_too_late("REPLY", reply->completion_ns, error));
	return (fe_reply_check(reply, error));
}

static cm2_status_t
decode_yield(const uint8_t *bytes, fe_record_yield_t *yield,
    cm2_error_t *error)
{
	if ((bytes[1] & ~(YIELD_FLAG_PAUSE | YIELD_FLAG_PAUSABLE)) != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "YIELD record: undefined flags 0x%02x", bytes[1]));
	if (!bytes_are_zero(bytes + 2, 6) || !bytes_are_zero(bytes + 16, 16))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "YIELD record: reserved bytes are not zero"));

	yield->pause = (bytes[1] & YIELD_FLAG_PAUSE) != 0;
	yield->pausable = (bytes[1] & YIELD_FLAG_PAUSABLE) != 0;
	yield->stamp_ns = le64_get(bytes + 8);
	if (yield->stamp_ns > FE_TIME_MAX)
		return (time_too_late("YIELD", yield->stamp_ns, error));
	return (CM2_OK);
}

static cm2_status_t
decode_end(const uint8_t *bytes, fe_record_end_t *end, cm2_error_t *error)
{
	if (bytes[1] < FE_END_EXIT || bytes[1] > FE_END_LOST)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "END record: reason %u is not 1 to 6", bytes[1]));
	if (!bytes_are_zero(bytes + 2, 2) || !bytes_are_zero(bytes + 24, 8))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "END record: reserved bytes are not zero"));

	end->why = (fe_end_t)bytes[1];
	end->stop_code = le32_get(bytes + 4);
	end->records = le64_get(bytes + 8);
	end->time_ns = le64_get(bytes + 16);
	if (end->time_ns > FE_TIME_MAX)
		return (time_too_late("END", end->time_ns, error));
	if (end->why != FE_END_STOP && end->stop_code != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "END record: stop code %u with reason %s", end->stop_code,
		    fe_end_name(end->why)));
	return (CM2_OK);
}

static cm2_status_t
time_too_late(const char *type, uint64_t time_ns, cm2_error_t *error)
{
	return (cm2_error_set(error, CM2_ERR_INVALID,
	    "%s record: time %llu ns is above 2^63 - 1", type,
	    (unsigned long long)time_ns));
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

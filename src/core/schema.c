/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The state schema's library: the encoders, decoders, refusals and
 * differences the generated code calls (see schema.h).
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/error.h>
#include <cm2/inference.h>

#include "core/internal.h"
#include "core/schema.h"

/*
 * The most bytes of a byte-string parameter a mismatch shows: a SHA-256
 * digest whole, so two digests are told apart wherever they differ. Both
 * values in hexadecimal leave a quarter of the message for the path and
 * the text.
 */
#define MISMATCH_SHOWN_BYTES	32
_Static_assert(2 * (2 * MISMATCH_SHOWN_BYTES) <= CM2_ERROR_MESSAGE_MAX * 3 / 4,
    "a mismatch's two values leave room for its path and text");

static void	format_path(char *out, size_t size, const char *field,
		    uint32_t index);
static void	put_hex(char *out, size_t size, const uint8_t *bytes,
		    size_t length);

void
cm2_schema_put_u(const cm2_schema_writer_t *writer, unsigned int bytes,
    uint64_t value)
{
	uint8_t encoding[8];

	if (bytes < 1 || bytes > sizeof(encoding))
		cm2_fatal("cm2_schema_put_u: %u bytes", bytes);
	for (unsigned int i = 0; i < bytes; i++)
		encoding[i] = (uint8_t)(value >> (8 * i));
	writer->sink(writer->self, encoding, bytes);
}

void
cm2_schema_put_bool(const cm2_schema_writer_t *writer, bool flag)
{
	uint8_t encoding = flag ? 1 : 0;

	writer->sink(writer->self, &encoding, 1);
}

void
cm2_schema_put_bytes(const cm2_schema_writer_t *writer, const void *bytes,
    size_t length)
{
	writer->sink(writer->self, bytes, length);
}

void
cm2_schema_put_record(const cm2_schema_writer_t *writer,
    const cm2_inference_record_t *record)
{
	uint64_t count = 0;

	for (int id = CM2_INFERENCE_NONE + 1; id < CM2_INFERENCE_COUNT; id++) {
		if (record->first_cycle[id] != CM2_INFERENCE_NOT_EXERCISED)
			count++;
	}
	cm2_schema_put_u(writer, 2, count);
	for (int id = CM2_INFERENCE_NONE + 1; id < CM2_INFERENCE_COUNT; id++) {
		if (record->first_cycle[id] == CM2_INFERENCE_NOT_EXERCISED)
			continue;
		cm2_schema_put_u(writer, 2, (uint64_t)id);
		cm2_schema_put_u(writer, 8, record->first_cycle[id]);
	}
}

cm2_status_t
cm2_schema_get_record(cm2_schema_reader_t *reader,
    cm2_inference_record_t *record, cm2_error_t *error)
{
	uint64_t count, id, cycle, previous = CM2_INFERENCE_NONE;
	cm2_status_t status;
	size_t left;

	cm2_inference_record_init(record);
	status = cm2_schema_get_u(reader, 2, &count, error);
	if (status != CM2_OK)
		return (status);

	/*
	 * The count is bounded before the loop it drives: first by the
	 * registry, which no record outgrows, then by the bytes left, ten
	 * an entry.
	 */
	if (count > (uint64_t)CM2_INFERENCE_COUNT - 1)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "a record of %" PRIu64 " entries, more than the "
		    "registry's %d", count, CM2_INFERENCE_COUNT - 1));
	left = reader->length - reader->offset;
	if (count > left / 10)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "a record of %" PRIu64 " entries in %zu bytes", count,
		    left));

	for (uint64_t i = 0; i < count; i++) {
		status = cm2_schema_get_u(reader, 2, &id, error);
		if (status != CM2_OK)
			return (status);
		if (id == CM2_INFERENCE_NONE || id >= CM2_INFERENCE_COUNT)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "inference identifier %" PRIu64 ", which this "
			    "build's registry does not hold", id));
		if (id <= previous)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "inference identifier %" PRIu64 " after %" PRIu64
			    ", not increasing", id, previous));
		status = cm2_schema_get_u(reader, 8, &cycle, error);
		if (status != CM2_OK)
			return (status);
		if (cycle >= CM2_ARRAY_CYCLE_LIMIT)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "inference %" PRIu64 " first exercised at cycle "
			    "0x%" PRIx64 ", 2^63 or more", id, cycle));
		record->first_cycle[id] = cycle;
		previous = id;
	}
	return (CM2_OK);
}

cm2_status_t
cm2_schema_skip_record(cm2_schema_reader_t *reader, cm2_error_t *error)
{
	cm2_inference_record_t discarded;

	return (cm2_schema_get_record(reader, &discarded, error));
}

bool
cm2_schema_record_valid(const cm2_inference_record_t *record)
{
	if (record->first_cycle[CM2_INFERENCE_NONE] !=
	    CM2_INFERENCE_NOT_EXERCISED)
		return (false);
	for (int id = CM2_INFERENCE_NONE + 1; id < CM2_INFERENCE_COUNT; id++) {
		uint64_t cycle = record->first_cycle[id];

		if (cycle != CM2_INFERENCE_NOT_EXERCISED &&
		    cycle >= CM2_ARRAY_CYCLE_LIMIT)
			return (false);
	}
	return (true);
}

void
cm2_schema_put_text(const cm2_schema_writer_t *writer, const char *text)
{
	writer->sink(writer->self, (const uint8_t *)text, strlen(text));
}

void
cm2_schema_put_decimal(const cm2_schema_writer_t *writer, uint64_t number)
{
	char text[24];

	(void)snprintf(text, sizeof(text), "%" PRIu64, number);
	cm2_schema_put_text(writer, text);
}

cm2_status_t
cm2_schema_get_u(cm2_schema_reader_t *reader, unsigned int bytes,
    uint64_t *value, cm2_error_t *error)
{
	size_t left = reader->length - reader->offset;
	uint64_t decoded = 0;

	if (bytes < 1 || bytes > 8)
		cm2_fatal("cm2_schema_get_u: %u bytes", bytes);
	if (left < bytes)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the form ends inside it, %zu of its %u bytes left",
		    left, bytes));

	for (unsigned int i = 0; i < bytes; i++)
		decoded |= (uint64_t)reader->bytes[reader->offset + i] <<
		    (8 * i);
	reader->offset += bytes;
	*value = decoded;
	return (CM2_OK);
}

cm2_status_t
cm2_schema_get_bool(cm2_schema_reader_t *reader, uint64_t *value,
    cm2_error_t *error)
{
	uint8_t byte;

	if (reader->offset == reader->length)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the form ends before it"));
	byte = reader->bytes[reader->offset];
	if (byte > 1)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "a flag byte 0x%02x, not 0 or 1", byte));

	reader->offset++;
	*value = byte;
	return (CM2_OK);
}

cm2_status_t
cm2_schema_get_bytes(cm2_schema_reader_t *reader, void *bytes,
    size_t length, cm2_error_t *error)
{
	size_t left = reader->length - reader->offset;

	if (left < length)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the form ends inside it, %zu of its %zu bytes left",
		    left, length));

	bcopy(reader->bytes + reader->offset, bytes, length);
	reader->offset += length;
	return (CM2_OK);
}

cm2_status_t
cm2_schema_skip(cm2_schema_reader_t *reader, size_t length,
    cm2_error_t *error)
{
	size_t left = reader->length - reader->offset;

	if (left < length)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the form ends inside it, %zu of its %zu bytes left",
		    left, length));
	reader->offset += length;
	return (CM2_OK);
}

cm2_status_t
cm2_schema_refuse(cm2_error_t *error, const char *field, uint32_t index,
    uint64_t value, const char *why)
{
	char path[CM2_ERROR_MESSAGE_MAX];

	format_path(path, sizeof(path), field, index);
	return (cm2_error_set(error, CM2_ERR_INVALID, "%s = 0x%" PRIx64 ": %s",
	    path, value, why));
}

cm2_status_t
cm2_schema_refuse_above(cm2_error_t *error, const char *field,
    uint32_t index, uint64_t value, uint64_t maximum)
{
	char path[CM2_ERROR_MESSAGE_MAX];

	format_path(path, sizeof(path), field, index);
	return (cm2_error_set(error, CM2_ERR_INVALID, "%s = 0x%" PRIx64
	    ": above its maximum 0x%" PRIx64, path, value, maximum));
}

cm2_status_t
cm2_schema_refuse_mask(cm2_error_t *error, const char *field,
    uint32_t index, uint64_t value, uint64_t mask)
{
	char path[CM2_ERROR_MESSAGE_MAX];

	format_path(path, sizeof(path), field, index);
	return (cm2_error_set(error, CM2_ERR_INVALID, "%s = 0x%" PRIx64
	    ": outside its mask 0x%" PRIx64, path, value, mask));
}

cm2_status_t
cm2_schema_refuse_element(cm2_error_t *error, const char *field,
    uint32_t index, const char *why)
{
	char path[CM2_ERROR_MESSAGE_MAX];

	format_path(path, sizeof(path), field, index);
	return (cm2_error_set(error, CM2_ERR_INVALID, "%s: %s", path, why));
}

cm2_status_t
cm2_schema_unexpected(cm2_error_t *error, const char *field, uint32_t index,
    uint64_t value, const char *why)
{
	char path[CM2_ERROR_MESSAGE_MAX];

	format_path(path, sizeof(path), field, index);
	return (cm2_error_set(error, CM2_ERR_INTERNAL, "%s = 0x%" PRIx64
	    ": %s", path, value, why));
}

cm2_status_t
cm2_schema_unexpected_element(cm2_error_t *error, const char *field,
    uint32_t index, const char *why)
{
	char path[CM2_ERROR_MESSAGE_MAX];

	format_path(path, sizeof(path), field, index);
	return (cm2_error_set(error, CM2_ERR_INTERNAL, "%s: %s", path, why));
}

cm2_status_t
cm2_schema_mismatch(cm2_error_t *error, const char *field, uint32_t index,
    uint64_t value, uint64_t expected)
{
	char path[CM2_ERROR_MESSAGE_MAX];

	format_path(path, sizeof(path), field, index);
	return (cm2_error_set(error, CM2_ERR_MISMATCH,
	    "%s = 0x%" PRIx64 ": unlike the machine's 0x%" PRIx64, path,
	    value, expected));
}

cm2_status_t
cm2_schema_mismatch_bytes(cm2_error_t *error, const char *field,
    uint32_t index, const void *value, const void *expected, size_t length)
{
	char path[CM2_ERROR_MESSAGE_MAX];
	char shown_value[2 * MISMATCH_SHOWN_BYTES + 4];
	char shown_expected[2 * MISMATCH_SHOWN_BYTES + 4];

	format_path(path, sizeof(path), field, index);
	put_hex(shown_value, sizeof(shown_value), value, length);
	put_hex(shown_expected, sizeof(shown_expected), expected, length);
	return (cm2_error_set(error, CM2_ERR_MISMATCH,
	    "%s = %s: unlike the machine's %s", path, shown_value,
	    shown_expected));
}

cm2_status_t
cm2_schema_prefix(cm2_error_t *error, cm2_status_t status, const char *field,
    uint32_t index)
{
	char path[CM2_ERROR_MESSAGE_MAX];
	char message[CM2_ERROR_MESSAGE_MAX];

	if (error == NULL)
		return (status);
	format_path(path, sizeof(path), field, index);
	bcopy(error->message, message, sizeof(message));
	return (cm2_error_set(error, status, "%s: %s", path, message));
}

cm2_status_t
cm2_schema_nest(cm2_error_t *error, cm2_status_t status, const char *field,
    uint32_t index)
{
	char path[CM2_ERROR_MESSAGE_MAX];
	char message[CM2_ERROR_MESSAGE_MAX];

	if (error == NULL)
		return (status);
	format_path(path, sizeof(path), field, index);
	bcopy(error->message, message, sizeof(message));
	return (cm2_error_set(error, status, "%s.%s", path, message));
}

bool
cm2_schema_differ(cm2_schema_difference_t *difference, const char *field,
    uint32_t index, uint64_t a, uint64_t b)
{
	if (difference == NULL)
		return (true);
	format_path(difference->path, sizeof(difference->path), field, index);
	difference->a = a;
	difference->b = b;
	return (true);
}

bool
cm2_schema_differ_nest(cm2_schema_difference_t *difference,
    const char *field, uint32_t index)
{
	char path[CM2_ERROR_MESSAGE_MAX];
	char inner[sizeof(difference->path)];

	if (difference == NULL)
		return (true);
	format_path(path, sizeof(path), field, index);
	bcopy(difference->path, inner, sizeof(inner));
	(void)snprintf(difference->path, sizeof(difference->path), "%s.%s",
	    path, inner);
	return (true);
}

void
cm2_schema_require_set(uint32_t set, const char *function)
{
	if (set != CM2_SCHEMA_SAVED && set != CM2_SCHEMA_COMPARED &&
	    set != CM2_SCHEMA_RESET)
		cm2_fatal("%s: set 0x%x is none of the three", function, set);
}

bool
cm2_schema_zero(const void *bytes, size_t length)
{
	const uint8_t *byte = bytes;

	for (size_t i = 0; i < length; i++) {
		if (byte[i] != 0)
			return (false);
	}
	return (true);
}

/* "field" for a scalar, "field[index]" for an element of an array. */
static void
format_path(char *out, size_t size, const char *field, uint32_t index)
{
	if (index == CM2_SCHEMA_SCALAR)
		(void)snprintf(out, size, "%s", field);
	else
		(void)snprintf(out, size, "%s[%" PRIu32 "]", field, index);
}

/*
 * The first bytes of a byte string in hexadecimal, followed by "..."
 * when there are more than MISMATCH_SHOWN_BYTES.
 */
static void
put_hex(char *out, size_t size, const uint8_t *bytes, size_t length)
{
	size_t shown = length < MISMATCH_SHOWN_BYTES ? length :
	    MISMATCH_SHOWN_BYTES;
	size_t used = 0;

	out[0] = '\0';
	for (size_t i = 0; i < shown && used + 3 <= size; i++) {
		(void)snprintf(out + used, size - used, "%02x", bytes[i]);
		used += 2;
	}
	if (shown < length && used + 4 <= size)
		(void)snprintf(out + used, size - used, "...");
}

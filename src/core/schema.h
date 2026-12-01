/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * What the state schema's generated code calls: the encoders and decoders
 * of saved forms, the paths of refusals and differences, and the entry of
 * an owner's field table. Nothing here knows an owner; tools/gen/state-gen
 * writes each owner's functions from its schema file.
 *
 * A saved form is a sequence of elements, each in its kind's encoding:
 * an unsigned integer in its byte count, least significant byte first; a
 * flag as one byte, 0 or 1; a byte string as itself; an inference record
 * as a count and its entries (cm2_schema_put_record()). The decoders read
 * untrusted bytes: each checks that the bytes left hold what it reads
 * before reading, refuses with CM2_ERR_INVALID otherwise, and only then
 * advances the reader, so a reader's offset never passes its length.
 *
 * Refusals name the element they concern by its path in the owner,
 * "owner.field[index].field", built from the inside out: the function
 * that finds the fault writes the element's own part, and each generated
 * function the error returns through puts its part in front.
 */

#ifndef CM2_CORE_SCHEMA_H
#define CM2_CORE_SCHEMA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/error.h>
#include <cm2/inference.h>

/*
 * The sets of fields a consumer covers. A field's role decides its sets:
 * saved holds the canonical and parameter fields, compared all three
 * roles, and reset the canonical and transient fields.
 */
#define CM2_SCHEMA_SAVED	0x1u
#define CM2_SCHEMA_COMPARED	0x2u
#define CM2_SCHEMA_RESET	0x4u

/* The index in a path of a field that is no array. */
#define CM2_SCHEMA_SCALAR	UINT32_MAX

/* A field index in cm2_schema_field_t that names no field. */
#define CM2_SCHEMA_NO_FIELD	UINT32_MAX

/* How a field's elements are represented and encoded. */
typedef enum cm2_schema_kind {
	CM2_SCHEMA_UINT,	/* an unsigned integer of width bits */
	CM2_SCHEMA_BOOL,	/* a bool, encoded as one byte */
	CM2_SCHEMA_ENUM,	/* a value below an enumeration's count */
	CM2_SCHEMA_BYTES,	/* a fixed number of bytes */
	CM2_SCHEMA_PROV,	/* a febi_prov_t set of inferences */
	CM2_SCHEMA_RECORD,	/* a cm2_inference_record_t */
	CM2_SCHEMA_OWNER	/* an element of another owner */
} cm2_schema_kind_t;

/* Receives an encoding's bytes, in order. */
typedef void	cm2_schema_sink_t(void *self, const uint8_t *bytes,
		    size_t length);

typedef struct cm2_schema_writer {
	cm2_schema_sink_t	*sink;
	void			*self;
} cm2_schema_writer_t;

/*
 * A saved form being read. Generated code reads it only through the
 * decoders, which check the bytes left first and only advance offset,
 * so offset never passes length. The restore entry point that owns the
 * input sets it up over the whole input.
 */
typedef struct cm2_schema_reader {
	const uint8_t	*bytes;
	size_t		 length;
	size_t		 offset;
} cm2_schema_reader_t;

/*
 * The first difference T_differs() found: the element's path and, for an
 * integer, flag or enumeration element, its two values (0 for the other
 * kinds).
 */
typedef struct cm2_schema_difference {
	char		path[CM2_ERROR_MESSAGE_MAX];
	uint64_t	a;
	uint64_t	b;
} cm2_schema_difference_t;

/*
 * One entry of a public owner's T_fields[], in schema order, so code
 * that inspects any owner, such as a test that draws random states,
 * walks the table instead of naming fields.
 */
typedef struct cm2_schema_field {
	const char			*name;
	/* For kind OWNER: the nested owner's table and its length. */
	const struct cm2_schema_field	*nested;
	uint32_t			 nested_count;
	cm2_schema_kind_t		 kind;
	uint32_t			 sets;		/* CM2_SCHEMA_ bits */
	/* Bits of an integer's encoding; 1 for a flag; 0 otherwise. */
	uint32_t			 width;
	uint32_t			 count;		/* 1 for a scalar */
	/* For integers: the largest value, and the bits allowed. */
	uint64_t			 maximum;
	uint64_t			 mask;
	/* Where the field begins in the owner's struct; one element's size. */
	size_t				 offset;
	size_t				 size;
	/* The field holding the elements in use, or CM2_SCHEMA_NO_FIELD. */
	uint32_t			 length_field;
	/* The flag that must be set for a nonzero value, or NO_FIELD. */
	uint32_t			 unless_field;
	/* Given count=: its paths index it, even for a count of 1. */
	bool				 array;
	/* Its elements in use come from the owner's live hook. */
	bool				 live;
} cm2_schema_field_t;

/*
 * The encoding line of a snapshot's layout text: the rule by which each
 * kind's elements are encoded, which the encoders below and the prov
 * encoder of febi/febi_prov.h apply. An integer, an enumeration's value
 * among them, is its whole bytes least significant first; a flag one
 * byte; a provenance set a 2-byte count and 2-byte identifiers; a record
 * a 2-byte count and entries of a 2-byte identifier and an 8-byte cycle.
 * A change to an encoder changes this line with it, and the snapshot
 * layout digest with the line.
 */
#define CM2_SCHEMA_ENCODING						\
	"encoding integer=little-endian,whole-bytes bool=byte enum=integer " \
	"prov=count2,id2 record=count2,id2,cycle8"

/*
 * The encoders. Every state is canonical, so encoding cannot fail; bytes
 * is from 1 to 8 and value fits in that many bytes.
 */
void		cm2_schema_put_u(const cm2_schema_writer_t *writer,
		    unsigned int bytes, uint64_t value);
void		cm2_schema_put_bool(const cm2_schema_writer_t *writer,
		    bool flag);
void		cm2_schema_put_bytes(const cm2_schema_writer_t *writer,
		    const void *bytes, size_t length);

/*
 * An inference record's saved encoding: a 2-byte count n, then n entries
 * in increasing identifier order, each a 2-byte identifier from 1 to
 * CM2_INFERENCE_COUNT - 1 and the 8-byte first cycle that exercised it,
 * below CM2_ARRAY_CYCLE_LIMIT. Identifiers are the registry's, which only
 * grows, so an encoding stays readable as entries are added; the longest
 * names every entry but NONE.
 */
#define CM2_SCHEMA_RECORD_MAX_BYTES					\
	(2 + 10 * ((size_t)CM2_INFERENCE_COUNT - 1))

_Static_assert(CM2_INFERENCE_COUNT - 1 <= UINT16_MAX,
    "a record's count of entries fits its two bytes");

/*
 * Write a record's encoding. The record must be valid
 * (cm2_schema_record_valid()), as every state's is.
 */
void		cm2_schema_put_record(const cm2_schema_writer_t *writer,
		    const cm2_inference_record_t *record);

/*
 * Read a record's encoding through the decoders, refusing with
 * CM2_ERR_INVALID a count larger than the registry or the bytes left, an
 * identifier that names no registry entry (0 or not below
 * CM2_INFERENCE_COUNT), identifiers not increasing and a cycle at or
 * above CM2_ARRAY_CYCLE_LIMIT, so every record has exactly one encoding.
 * The message names no element; the caller puts its path in front.
 */
cm2_status_t	cm2_schema_get_record(cm2_schema_reader_t *reader,
		    cm2_inference_record_t *record, cm2_error_t *error);

/*
 * Step over a record's encoding, accepting exactly what
 * cm2_schema_get_record() accepts and refusing the rest as it does, for
 * a parameter preflight.
 */
cm2_status_t	cm2_schema_skip_record(cm2_schema_reader_t *reader,
		    cm2_error_t *error);

/*
 * Whether a record in memory is one an encoding can hold: NONE not
 * exercised, and every exercised entry's cycle below
 * CM2_ARRAY_CYCLE_LIMIT.
 */
bool		cm2_schema_record_valid(const cm2_inference_record_t *record);

/*
 * The layout text's writers: a text as it is, and a number in decimal
 * without leading zeros, as a count the generated T_layout() names by
 * its C constant reaches the text.
 */
void		cm2_schema_put_text(const cm2_schema_writer_t *writer,
		    const char *text);
void		cm2_schema_put_decimal(const cm2_schema_writer_t *writer,
		    uint64_t number);

/*
 * The decoders. cm2_schema_get_u() reads an integer of bytes bytes, from
 * 1 to 8; cm2_schema_get_bool() reads a flag byte, refusing any other
 * than 0 or 1, and gives it as 0 or 1, so no bool is formed from an
 * unchecked byte. A refusal is CM2_ERR_INVALID with a message that names
 * no element: the caller puts the element's path in front with
 * cm2_schema_prefix().
 */
cm2_status_t	cm2_schema_get_u(cm2_schema_reader_t *reader,
		    unsigned int bytes, uint64_t *value, cm2_error_t *error);
cm2_status_t	cm2_schema_get_bool(cm2_schema_reader_t *reader,
		    uint64_t *value, cm2_error_t *error);
cm2_status_t	cm2_schema_get_bytes(cm2_schema_reader_t *reader,
		    void *bytes, size_t length, cm2_error_t *error);

/*
 * Step over length bytes without reading them, refusing as the decoders
 * do when fewer are left. A parameter preflight (T_parameters()) uses it
 * to find what follows an element it does not check.
 */
cm2_status_t	cm2_schema_skip(cm2_schema_reader_t *reader, size_t length,
		    cm2_error_t *error);

/*
 * Refuse an element: "field[index] = 0xVALUE: why" with CM2_ERR_INVALID,
 * or "field[index]: why" for an element that is no integer; an integer
 * above its maximum or outside its mask with the bound's value as the
 * reason ("above its maximum 0xMAX", "outside its mask 0xMASK"); for a
 * parameter unlike the machine's, "field[index] = 0xVALUE: unlike the
 * machine's 0xEXPECTED" with CM2_ERR_MISMATCH, a byte string's showing
 * both whole up to 32 bytes, a SHA-256 digest, and the first 32 of a
 * longer one. index is CM2_SCHEMA_SCALAR for a field that
 * is no array.
 */
cm2_status_t	cm2_schema_refuse(cm2_error_t *error, const char *field,
		    uint32_t index, uint64_t value, const char *why);
cm2_status_t	cm2_schema_refuse_above(cm2_error_t *error,
		    const char *field, uint32_t index, uint64_t value,
		    uint64_t maximum);
cm2_status_t	cm2_schema_refuse_mask(cm2_error_t *error,
		    const char *field, uint32_t index, uint64_t value,
		    uint64_t mask);
cm2_status_t	cm2_schema_refuse_element(cm2_error_t *error,
		    const char *field, uint32_t index, const char *why);
cm2_status_t	cm2_schema_mismatch(cm2_error_t *error, const char *field,
		    uint32_t index, uint64_t value, uint64_t expected);
cm2_status_t	cm2_schema_mismatch_bytes(cm2_error_t *error,
		    const char *field, uint32_t index, const void *value,
		    const void *expected, size_t length);

/*
 * An owning file's writers left an element other than a restore needs:
 * "field[index] = 0xVALUE: why" with CM2_ERR_INTERNAL, a bug in cm2, or
 * "field[index]: why" for an element that is no integer.
 */
cm2_status_t	cm2_schema_unexpected(cm2_error_t *error, const char *field,
		    uint32_t index, uint64_t value, const char *why);
cm2_status_t	cm2_schema_unexpected_element(cm2_error_t *error,
		    const char *field, uint32_t index, const char *why);

/*
 * Put an element's path in front of an error and return its status:
 * cm2_schema_prefix() for a message about the element itself, from a
 * decoder or a hook ("field[index]: message"), cm2_schema_nest() for a
 * message about an element of a nested owner, which begins with that
 * element's path ("field[index].path ..."). status is the failed call's,
 * which they return; with a NULL error they only return it.
 */
cm2_status_t	cm2_schema_prefix(cm2_error_t *error, cm2_status_t status,
		    const char *field, uint32_t index);
cm2_status_t	cm2_schema_nest(cm2_error_t *error, cm2_status_t status,
		    const char *field, uint32_t index);

/*
 * Record the first difference: cm2_schema_differ() for an element that
 * differs, cm2_schema_differ_nest() to put a nested owner's element's
 * path in front of the difference found inside it. Both return true, the
 * comparison's result, and do nothing when difference is NULL.
 */
bool		cm2_schema_differ(cm2_schema_difference_t *difference,
		    const char *field, uint32_t index, uint64_t a, uint64_t b);
bool		cm2_schema_differ_nest(cm2_schema_difference_t *difference,
		    const char *field, uint32_t index);

/*
 * Stop through cm2_fatal(), naming function, unless set is one of the
 * three sets.
 */
void		cm2_schema_require_set(uint32_t set, const char *function);

/* Whether length bytes are all zero. */
bool		cm2_schema_zero(const void *bytes, size_t length);

#endif /* CM2_CORE_SCHEMA_H */

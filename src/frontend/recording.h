/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The recording format: what crossed the front-end funnel, as a file.
 *
 * A recording is a 1,248-byte header followed by 32-byte records in
 * funnel order, all integers little-endian. The header names the format
 * version, the machine the stream ran on (its configuration hash,
 * initial FEBI EEPROM digest, cost model and budget limits), the felink
 * version and the front end's version string, the whole fe_stream_t and
 * the snapshot the stream starts from, zero for one that starts at
 * power-up; it ends with the configuration's canonical text, from which,
 * with the limits, a replay builds the machine. The records are:
 *
 *  - ACCESS, one access the funnel took (posted or not);
 *  - REPLY, the reply to the synchronous access or the yield before it;
 *  - YIELD, one yield with its pause request and whether the front end
 *    could stop there;
 *  - END, last, with the reason the run ended, the stop code, the number
 *    of records before it and the time the run ended.
 *
 * A synchronous ACCESS and every YIELD are followed by their REPLY, or
 * directly by END when they ended the run in a modeled stop; a posted
 * ACCESS has no REPLY. A request that broke the contract is never
 * recorded, and no REPLY is a DISCONNECT. END counts the records before
 * it. Every field is validated when read, as a felink frame is:
 * recordings are untrusted input.
 */

#ifndef CM2_FRONTEND_RECORDING_H
#define CM2_FRONTEND_RECORDING_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/config.h>
#include <cm2/error.h>

#include "frontend/frontend.h"

#define FE_RECORD_HEADER_BYTES		1248
/* The header's first bytes: the magic, the format version, the size. */
#define FE_RECORD_PREFIX_BYTES		16
#define FE_RECORD_CONFIG_TEXT_OFFSET	224
#define FE_RECORD_BYTES			32
#define FE_RECORD_VERSION		3

/*
 * The text field ends the header and holds exactly one canonical text,
 * so the field and the longest text cannot drift apart.
 */
_Static_assert(FE_RECORD_HEADER_BYTES - FE_RECORD_CONFIG_TEXT_OFFSET ==
    CM2_CONFIG_TEXT_MAX, "the header's text field is one canonical text");

typedef enum fe_record_type {
	FE_RECORD_ACCESS = 1,
	FE_RECORD_REPLY = 2,
	FE_RECORD_YIELD = 3,
	FE_RECORD_END = 4
} fe_record_type_t;

typedef struct fe_record_yield {
	uint64_t	stamp_ns;
	bool		pause;		/* a pause was requested */
	bool		pausable;	/* the front end could stop here */
} fe_record_yield_t;

typedef struct fe_record_end {
	uint64_t	records;	/* records before END */
	uint64_t	time_ns;	/* when the run ended */
	uint32_t	stop_code;
	fe_end_t	why;
} fe_record_end_t;

typedef struct fe_record {
	fe_record_type_t	type;
	union {
		fe_access_t		access;
		fe_reply_t		reply;
		fe_record_yield_t	yield;
		fe_record_end_t		end;
	} u;
} fe_record_t;

/*
 * Check an identification against the header's rules, which a writer's
 * and a reader's alike must meet: no felink minor without a major; a
 * printable, NUL-padded version string; and a configuration text of 1 to
 * CM2_CONFIG_TEXT_MAX - 1 bytes followed only by NUL bytes, which the
 * configuration parser accepts, which renders back to the same bytes and
 * whose SHA-256 is config_sha256. Fails with CM2_ERR_INVALID naming the
 * rule.
 */
cm2_status_t	fe_record_ident_check(const fe_record_ident_t *ident,
		    cm2_error_t *error);

/*
 * fe_record_ident_check(), giving the configuration the text describes
 * in *config, from which a replay builds its machine.
 */
cm2_status_t	fe_record_ident_config(const fe_record_ident_t *ident,
		    cm2_config_t *config, cm2_error_t *error);

/*
 * Encode a header; its ident must pass fe_record_ident_check() and its
 * stream fe_stream_check().
 */
void		fe_record_header_encode(const fe_record_header_t *header,
		    uint8_t bytes[FE_RECORD_HEADER_BYTES]);

/*
 * Check a header's first FE_RECORD_PREFIX_BYTES bytes: the magic, then
 * the format version, then the header size. A reader checks them before
 * it reads the rest, so a recording of another format version, shorter
 * than this version's header, is refused by its version and never called
 * truncated. Fails as fe_record_header_decode() does for these fields.
 */
cm2_status_t	fe_record_prefix_check(
		    const uint8_t bytes[FE_RECORD_PREFIX_BYTES],
		    cm2_error_t *error);

/*
 * Decode and validate a header: magic, format version, header size,
 * reserved bytes and every field's rule, the stream's being those of
 * fe_stream_check() and the identification's those of
 * fe_record_ident_check(), the configuration text's included; when
 * config is not NULL, the configuration the text describes goes to
 * *config, so a replay parses the text once. Fails with
 * CM2_ERR_UNSUPPORTED for another format version, version 1 among them,
 * with a message that says to record the run again; CM2_ERR_INVALID
 * otherwise. The EEPROM and snapshot digests and the budget limits may
 * hold any value: what they must equal is replay's to check, and every
 * value is a limit.
 */
cm2_status_t	fe_record_header_decode(
		    const uint8_t bytes[FE_RECORD_HEADER_BYTES],
		    fe_record_header_t *header, cm2_config_t *config,
		    cm2_error_t *error);

/*
 * Whether a header's stream starts at power-up: its starting snapshot
 * digest is all zero.
 */
bool		fe_record_header_from_power_up(
		    const fe_record_header_t *header);

/* Encode a record, which must hold valid fields. */
void		fe_record_encode(const fe_record_t *record,
		    uint8_t bytes[FE_RECORD_BYTES]);

/*
 * Decode and validate a record: its type, flags, reserved bytes and
 * every field's rule (an ACCESS as fe_access_check() with FE_MAX_UNITS).
 * Fails with CM2_ERR_INVALID.
 */
cm2_status_t	fe_record_decode(const uint8_t bytes[FE_RECORD_BYTES],
		    fe_record_t *record, cm2_error_t *error);

/*
 * Check the fields a recorded reply has on its own: a status other than
 * FE_DISCONNECT (the funnel records no reply after the run has ended),
 * levels with bit 7 clear and a credit of at most FE_CREDIT_MAX. Rules
 * that depend on the access answered are replay's, which compares every
 * field anyway.
 */
cm2_status_t	fe_reply_check(const fe_reply_t *reply, cm2_error_t *error);

#endif /* CM2_FRONTEND_RECORDING_H */

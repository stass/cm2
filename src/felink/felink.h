/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The felink codec: the frames of the vme-remote protocol, version 1.1, that
 * cross felink, the socket pair between QEMU's vme-remote device and cm2.
 * cm2-qemu docs/interop/vme-remote.rst is the protocol's normative
 * specification; in its terms QEMU is the client and cm2 the server.
 *
 * Every frame is a 16-byte header followed by a payload whose size the
 * frame type fixes, all integers little-endian:
 *
 *	offset 0  magic "VMER"
 *	       4  type
 *	       5  flags: POSTED (ACCESS writes, minor 1), PAUSE (a REPLY to
 *	          a pausable YIELD), PAUSABLE (YIELD), RESUME (HELLO); other
 *	          bits zero, but HELLO's, which are a parameter the session
 *	          accepts or refuses
 *	       6  length, the whole frame's, which must be the type's size
 *	       8  sequence number
 *
 * QEMU speaks first and cm2 only answers: HELLO once, then ACCESS and
 * YIELD frames, DETACH when QEMU rejects a reply, BYE when it exits. cm2
 * answers HELLO with HELLO_REPLY and each ACCESS (but a posted write) and
 * each YIELD with REPLY.
 *
 * The codec owns the framing and each field's own rule: magic, type,
 * exact length, the flags each type may carry, reserved bytes, and every
 * field's range. Rules that need more than the frame (the sequence number,
 * HELLO's values against the machine, the window and the address
 * modifiers, the time bounds) belong to the session and the funnel.
 * Decoding never trusts a byte it has not checked: any violation fails the
 * frame with a diagnostic naming the field.
 */

#ifndef CM2_FELINK_FELINK_H
#define CM2_FELINK_FELINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/error.h>

#include "frontend/frontend.h"

#define FELINK_MAJOR		1	/* the major version cm2 speaks */
#define FELINK_MINOR		1	/* the highest minor cm2 implements */

#define FELINK_HEADER_BYTES	16
#define FELINK_HELLO_BYTES	112
#define FELINK_ACCESS_BYTES	40
#define FELINK_YIELD_BYTES	24
#define FELINK_DETACH_BYTES	32
#define FELINK_BYE_BYTES	24
#define FELINK_HELLO_REPLY_BYTES 296
#define FELINK_REPLY_BYTES	40
#define FELINK_MAX_FRAME_BYTES	FELINK_HELLO_REPLY_BYTES

#define FELINK_FLAG_POSTED	0x01
#define FELINK_FLAG_PAUSE	0x02
#define FELINK_FLAG_PAUSABLE	0x04
#define FELINK_FLAG_RESUME	0x08

#define FELINK_MAX_WINDOWS	8	/* posting windows in HELLO_REPLY */

/*
 * The protocol's time range: a stamp, HELLO's start and BYE's clock are
 * below FELINK_STAMP_LIMIT, and HELLO's quantum and bus timeout at most
 * FELINK_PERIOD_MAX, so a stamp plus a quantum plus a bus timeout stays
 * below 2^63. A completion lies within its stamp's bus timeout, so it is
 * within FELINK_TIME_MAX, the funnel's time range.
 */
#define FELINK_STAMP_LIMIT	(UINT64_C(1) << 62)
#define FELINK_PERIOD_MAX	(UINT64_C(1) << 60)
#define FELINK_TIME_MAX		FE_TIME_MAX

typedef enum felink_type {
	FELINK_HELLO = 0x01,
	FELINK_ACCESS = 0x02,
	FELINK_YIELD = 0x03,
	FELINK_DETACH = 0x04,
	FELINK_BYE = 0x05,
	FELINK_HELLO_REPLY = 0x81,
	FELINK_REPLY = 0x82
} felink_type_t;

/* HELLO_REPLY's status: acceptance, or why the session is refused. */
typedef enum felink_hello_status {
	FELINK_ACCEPTED = 0,
	FELINK_REFUSED_MAJOR = 1,	/* unsupported major version */
	FELINK_REFUSED_FIELD = 2	/* a value of HELLO's field not accepted */
} felink_hello_status_t;

/*
 * HELLO_REPLY's field: with status 2, the offset in HELLO of the first
 * field, in offset order, whose value the server does not accept; 0
 * otherwise. These are the only fields a server may refuse.
 */
typedef enum felink_hello_field {
	FELINK_FIELD_NONE = 0,
	FELINK_FIELD_FLAGS = 5,
	FELINK_FIELD_INSTRUCTION = 20,
	FELINK_FIELD_AM_MASK = 24,
	FELINK_FIELD_BASE = 32,
	FELINK_FIELD_SIZE = 36,
	FELINK_FIELD_BUS_TIMEOUT = 40,
	FELINK_FIELD_QUANTUM = 48,
	FELINK_FIELD_START = 56
} felink_hello_field_t;

/* DETACH's reason: the rule QEMU found a reply breaking. */
typedef enum felink_detach_reason {
	FELINK_DETACH_FIELD = 1,
	FELINK_DETACH_SEQUENCE = 2,
	FELINK_DETACH_COMPLETION = 3,
	FELINK_DETACH_PAUSE = 4
} felink_detach_reason_t;

typedef struct felink_header {
	uint64_t	seq;
	felink_type_t	type;
	uint16_t	length;
	uint8_t		flags;
} felink_header_t;

typedef struct felink_hello {
	uint64_t	am_mask;	/* bit n: the window answers modifier n */
	uint64_t	bus_timeout_ns;
	uint64_t	quantum_ns;
	uint64_t	start_ns;	/* QEMU's clock when it sent HELLO */
	uint32_t	base;		/* first VME address of the window */
	uint32_t	size;		/* window size in bytes */
	/*
	 * The time one guest instruction advances the front end's clock, or
	 * 0 from a front end that counts no instructions.
	 */
	uint32_t	instruction_ns;
	uint16_t	major;
	uint16_t	minor;
	/*
	 * The header's flags, whole: RESUME or a mode, a parameter the
	 * session accepts or refuses rather than a framing rule.
	 */
	uint8_t		flags;
	uint8_t		version[FE_VERSION_BYTES];
} felink_hello_t;

typedef struct felink_window {
	uint32_t	base;
	uint32_t	size;
} felink_window_t;

/*
 * HELLO_REPLY. A refusal (status other than FELINK_ACCEPTED) carries
 * nothing after field: no levels, windows, image or credit.
 */
typedef struct felink_hello_reply {
	felink_window_t		windows[FELINK_MAX_WINDOWS];
	fe_image_t		image;		/* the disconnected image */
	uint32_t		credit;
	uint16_t		major;
	uint16_t		minor;
	felink_hello_status_t	status;
	felink_hello_field_t	field;		/* with FELINK_REFUSED_FIELD */
	uint8_t			irq_levels;
	uint8_t			window_count;
} felink_hello_reply_t;

typedef struct felink_access {
	uint64_t	stamp_ns;
	uint32_t	address;
	uint32_t	data;
	fe_kind_t	kind;
	uint8_t		width;
	uint8_t		am;
	uint8_t		level;
	bool		posted;
} felink_access_t;

typedef struct felink_yield {
	uint64_t	stamp_ns;
	bool		pausable;
} felink_yield_t;

typedef struct felink_detach {
	uint64_t		stamp_ns;
	felink_detach_reason_t	reason;
} felink_detach_t;

typedef struct felink_bye {
	uint64_t	final_ns;
} felink_bye_t;

typedef struct felink_reply {
	uint64_t	completion_ns;
	fe_status_t	status;
	uint32_t	data;
	uint32_t	credit;
	uint8_t		irq_levels;
	bool		pause;
} felink_reply_t;

/* A decoded frame: its header's sequence number and type, and payload. */
typedef struct felink_frame {
	uint64_t	seq;
	felink_type_t	type;
	union {
		felink_hello_t		hello;
		felink_hello_reply_t	hello_reply;
		felink_access_t		access;
		felink_yield_t		yield;
		felink_detach_t		detach;
		felink_bye_t		bye;
		felink_reply_t		reply;
	} u;
} felink_frame_t;

/* The size of a frame of type, header included; 0 for an unknown type. */
size_t		felink_frame_bytes(uint8_t type);

/*
 * Decode and validate a header: magic, a known type, a length equal to
 * the type's size, and only flags the type may carry, any on HELLO.
 * CM2_ERR_INVALID otherwise.
 */
cm2_status_t	felink_decode_header(const uint8_t bytes[FELINK_HEADER_BYTES],
		    felink_header_t *header, cm2_error_t *error);

/*
 * Decode and validate a whole frame, header->length bytes at bytes (the
 * header felink_decode_header() accepted, then the payload). minor is the
 * session's negotiated minor, which decides whether posting fields may be
 * used; a HELLO_REPLY is checked against its own minor field. A HELLO of
 * a major other than FELINK_MAJOR is decoded only up to its version
 * fields, which every major keeps, so the session can refuse it.
 * CM2_ERR_INVALID for any field that breaks its rule.
 */
cm2_status_t	felink_decode(const felink_header_t *header,
		    const uint8_t *bytes, uint16_t minor, felink_frame_t *frame,
		    cm2_error_t *error);

/*
 * Check a frame cm2 is about to send against the same rules decoding
 * applies. REPLY's per-request rules (which statuses an access of each
 * kind allows, completion equal to the stamp where required) are
 * checked by felink_check_reply().
 */
cm2_status_t	felink_check(const felink_frame_t *frame, uint16_t minor,
		    cm2_error_t *error);

/*
 * Check a REPLY against the frame it answers: the statuses its kind
 * allows, a completion within the stamp and the stamp plus the bus
 * timeout (equal to the stamp for a yield, a reset, a passing IACK and
 * a DISCONNECT), data only where the kind returns it, and PAUSE only on a
 * reply to a pausable yield.
 */
cm2_status_t	felink_check_reply(const felink_reply_t *reply,
		    const felink_frame_t *request, uint64_t bus_timeout_ns,
		    cm2_error_t *error);

/*
 * Encode a frame with sequence number frame->seq into bytes and return
 * its length. The frame must pass felink_check(); flags come from the
 * payload's booleans, and HELLO's from its flags byte.
 */
size_t		felink_encode(const felink_frame_t *frame,
		    uint8_t bytes[FELINK_MAX_FRAME_BYTES]);

/* A frame type's name, such as "ACCESS"; "unknown" for others. */
const char	*felink_type_name(uint8_t type);

#endif /* CM2_FELINK_FELINK_H */

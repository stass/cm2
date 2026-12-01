/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The control channel: the machine's end of the stream socket between
 * "cm2-emu serve" and the program that runs it. The program sends
 * requests; the machine sends reports, one line each.
 *
 * A line is printable ASCII (0x20 to 0x7e), words separated by one
 * space, ended by one line feed, and at most FELINK_CONTROL_LINE_MAX
 * bytes long with it. The first word names the line. A request is one
 * word: pause, check or end. Anything else read from the program
 * (a longer line, a byte outside the range, an unknown or empty word, a
 * second word) is a malformed request, which the session treats as the
 * program's bug.
 *
 * A word of free text keeps each byte from 0x21 to 0x7e but the
 * backslash and writes every other byte, the space and the backslash
 * included, as "\x" and two lowercase hexadecimal digits; a text that
 * would read "none", the word for no value, is written "\x6eone". A text
 * is cut at FELINK_CONTROL_TEXT_MAX bytes before escaping, so the longest
 * report fits one line.
 *
 * Reading and writing stop separately. End of file or a failed read ends
 * the requests: the program that could end the run has gone or can no
 * longer be heard, but it may still read, so the reports go on. A failed
 * write ends both: the program can no longer hear the machine. A
 * malformed request stops reading too, and the reports go on. Reports go
 * out whole, with sends that wait for room however the descriptor's
 * blocking flag is set and that never raise SIGPIPE (platform/socket.h).
 */

#ifndef CM2_FELINK_CONTROL_H
#define CM2_FELINK_CONTROL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/sha256.h>

#include "felink/io.h"

#define FELINK_CONTROL_VERSION		1	/* in the first line */
#define FELINK_CONTROL_LINE_MAX		2048	/* bytes, the line feed included */
#define FELINK_CONTROL_TEXT_MAX		200	/* bytes of a text before escaping */
/* Bytes of a malformed request that a diagnostic shows. */
#define FELINK_CONTROL_SHOWN_MAX	64

/*
 * Room for one escaped free text and its NUL: every byte of the longest
 * text may take four.
 */
#define FELINK_CONTROL_WORD_MAX		(4 * FELINK_CONTROL_TEXT_MAX + 1)

/*
 * The most digests "ended" carries in STORE: one per sequencer, and a
 * machine has at most four (the partitions of core/machine_sizes.h).
 */
#define FELINK_STORE_DIGESTS_MAX	4

/*
 * Room for STORE's word and its NUL: each digest's 64 hexadecimal digits
 * and the comma or NUL after it.
 */
#define FELINK_STORE_WORD_MAX		(FELINK_STORE_DIGESTS_MAX * \
					    CM2_SHA256_HEX_SIZE)

typedef enum felink_request {
	FELINK_REQUEST_PAUSE,
	FELINK_REQUEST_CHECK,
	FELINK_REQUEST_END
} felink_request_t;

/* What taking the next line from the channel found. */
typedef enum felink_control_line {
	FELINK_LINE_NONE,	/* no whole line yet: wait and receive again */
	FELINK_LINE_REQUEST,	/* a well-formed request */
	FELINK_LINE_MALFORMED,	/* a malformed request; reading has stopped */
	FELINK_LINE_CLOSED	/* the channel ended; reading has stopped */
} felink_control_line_t;

/* Whether requests are still read, and if not, why not. */
typedef enum felink_control_reading {
	FELINK_READING_OPEN,
	FELINK_READING_REFUSED,	/* a malformed request was read */
	FELINK_READING_CLOSED	/* end of file, or a failed read or write */
} felink_control_reading_t;

typedef struct felink_control {
	/* The socket calls: felink_system_io, which only a test replaces. */
	const felink_io_t	*io;
	int			 fd;
	felink_control_reading_t reading;
	bool			 write_failed;	/* nothing more is written */
	/* A malformed request: its first bytes, for the diagnostic. */
	size_t	shown_length;
	char	shown[FELINK_CONTROL_SHOWN_MAX];
	/* Received bytes not yet taken as lines. */
	size_t	length;
	char	buffer[FELINK_CONTROL_LINE_MAX];
} felink_control_t;

/* The SHA-256 of each sequencer's control store, in sequencer order. */
typedef struct felink_store_digests {
	uint32_t		count;	/* 1 to FELINK_STORE_DIGESTS_MAX */
	cm2_sha256_digest_t	digest[FELINK_STORE_DIGESTS_MAX];
} felink_store_digests_t;

/*
 * Take fd, a connected stream socket that does not raise SIGPIPE, as the
 * machine's end of the channel, used through the system's calls; the
 * caller keeps owning fd. Nothing is read or written.
 */
void		felink_control_open(felink_control_t *control, int fd);

/* Whether requests are still read: no end of file, failure or refusal. */
bool		felink_control_reading(const felink_control_t *control);

/* Whether a report's write has failed, so that no more are written. */
bool		felink_control_write_failed(const felink_control_t *control);

/*
 * Read what the socket holds, once, after a wait has found it readable;
 * end of file or a read error stops reading, not writing. Does nothing
 * once reading has stopped.
 */
void		felink_control_receive(felink_control_t *control);

/*
 * The next line received: a request into *request, a malformed request
 * (whose first bytes felink_control_shown() then escapes), the channel's
 * end, or nothing yet. Lines are taken in the order they were sent, and
 * after a malformed request or the channel's end every call returns that
 * outcome again.
 */
felink_control_line_t	felink_control_next(felink_control_t *control,
			    felink_request_t *request);

/*
 * Refuse a well-formed request that is not allowed where it arrived: it
 * becomes the malformed request that felink_control_shown() shows, and
 * reading stops, as for any malformed line.
 */
void		felink_control_refuse(felink_control_t *control,
		    felink_request_t request);

/*
 * The first FELINK_CONTROL_SHOWN_MAX bytes of the malformed request,
 * escaped as a free text, into word.
 */
void		felink_control_shown(const felink_control_t *control,
		    char word[FELINK_CONTROL_WORD_MAX]);

/*
 * Escape length bytes of text as one word of free text into word, NUL-
 * terminated, cutting it at FELINK_CONTROL_TEXT_MAX bytes first. A text
 * of no bytes has no value and is written "none".
 */
void		felink_control_escape(const char *text, size_t length,
		    char word[FELINK_CONTROL_WORD_MAX]);

/*
 * The reports, each written whole as one line, in the order the session
 * and its caller call them. Each returns false, writing nothing, once a
 * write has failed; a write that fails stops reading as well.
 *
 *  - version: "cm2-control 1", first;
 *  - ready: "ready CONFIG none", the configuration hash once the machine
 *    is built and its recording created;
 *  - time: "time NS", the front end's clock reached at least ns;
 *  - ended: "ended REASON CODE STORE TEXT", how the run ended; reason is
 *    a word of the protocol, code and store are written only when given
 *    (non-NULL), store as its digests joined by commas, text is free
 *    text, NULL for none. A store whose count is outside 1 to
 *    FELINK_STORE_DIGESTS_MAX is the caller's bug and stops through
 *    cm2_fatal();
 *  - warning: "warning TEXT", one entry of the machine's warning log;
 *  - end: "end FINAL CLOCK", last: BYE's clock when have_final, and
 *    whether it is clean.
 */
bool		felink_control_report_version(felink_control_t *control);
bool		felink_control_report_ready(felink_control_t *control,
		    const cm2_sha256_digest_t *config_hash);
bool		felink_control_report_time(felink_control_t *control,
		    uint64_t ns);
bool		felink_control_report_ended(felink_control_t *control,
		    const char *reason, const uint32_t *code,
		    const felink_store_digests_t *store, const char *text);
bool		felink_control_report_warning(felink_control_t *control,
		    const char *text);
bool		felink_control_report_end(felink_control_t *control,
		    bool have_final, uint64_t final_ns, bool clean);

#endif /* CM2_FELINK_CONTROL_H */

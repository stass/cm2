/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The front panel's channel to the viewer: the messages and the writer
 * that puts them on the socket without ever waiting.
 *
 * Messages. Every message is a 16-byte header and a payload whose size
 * its type fixes: HELLO (1,184 bytes, first and once), CATALOGUE (8 bytes
 * and 72 per statistic, once, after HELLO), FRAME (32 bytes and one duty
 * byte per light), STATE (72 bytes), STATS (32 bytes and 8 per value)
 * and MICROCODE (3,480 bytes, one sequencer's glimpse). Every integer is
 * little-endian and unsigned. One function per type writes the message
 * field by field into a byte buffer, so the layout depends neither on
 * structure padding nor on the host's byte order. The viewer validates
 * every field; a message it refuses is a bug here.
 *
 * The writer. The outbox holds the one message being written and how much
 * of it has gone. A stream socket can take part of a message, and the
 * outbox writes the rest before any other byte, so the viewer only ever
 * reads whole messages in order. The messages that must arrive wait in a
 * pending queue of at most three until the outbox can take them: the
 * CATALOGUE and the first STATE at the start, and at the end of a run the
 * final frame, the final STATS and the final STATE. They are kept as the
 * values they need and encoded only when they enter the outbox, so each
 * takes the next sequence number and the current count of dropped
 * messages. Every other FRAME, a held frame offered during the run
 * included, every other STATS and every MICROCODE, is never pending: it
 * goes into an empty outbox at once, or is dropped and counted, frames
 * in FRAME's count and statistics samples and glimpses in STATS's. Each
 * send is one nonblocking call that returns at once.
 *
 * A held frame gives the lights' latches over no cycles: flag bit 0,
 * `cycles` 0, and each duty 255 for a lit latch and 0 for a dark one.
 * The final frame is the held frame of a run's end.
 */

#ifndef CM2_PANEL_CHANNEL_H
#define CM2_PANEL_CHANNEL_H

#include <sys/types.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/config.h>
#include <cm2/inspect.h>

#include "panel/panel.h"

/* The channel's format version and its message types. */
#define PANEL_FORMAT_VERSION	2
#define PANEL_TYPE_HELLO	1
#define PANEL_TYPE_FRAME	2
#define PANEL_TYPE_STATE	3
#define PANEL_TYPE_CATALOGUE	4
#define PANEL_TYPE_STATS	5
#define PANEL_TYPE_MICROCODE	6

/* The sizes the format fixes. */
#define PANEL_HEADER_BYTES	16
#define PANEL_HELLO_BYTES	1184
#define PANEL_FRAME_FIXED_BYTES	32	/* before the duties */
#define PANEL_STATE_BYTES	72
#define PANEL_CATALOGUE_FIXED_BYTES 8	/* before the entries */
#define PANEL_CATALOGUE_ENTRY_BYTES 72
#define PANEL_STATS_FIXED_BYTES	32	/* before the values */
#define PANEL_MICROCODE_BYTES	3480
#define PANEL_MICROCODE_FEED_OFFSET 2392	/* the first feed entry */
#define PANEL_MICROCODE_ENTRY_BYTES 136		/* code and name */
_Static_assert(PANEL_MICROCODE_FEED_OFFSET + CM2_SEQ_MACROS_RECENT *
    PANEL_MICROCODE_ENTRY_BYTES == PANEL_MICROCODE_BYTES,
    "MICROCODE ends with its feed's entries");
#define PANEL_LIGHTS_MIN	2
#define PANEL_LIGHTS_MAX	4096
/* The largest message, a FRAME of the most lights. */
#define PANEL_MESSAGE_MAX						\
	(PANEL_HEADER_BYTES + PANEL_FRAME_FIXED_BYTES + PANEL_LIGHTS_MAX)

_Static_assert(PANEL_HEADER_BYTES + PANEL_HELLO_BYTES <= PANEL_MESSAGE_MAX &&
    PANEL_HEADER_BYTES + PANEL_CATALOGUE_FIXED_BYTES +
    PANEL_CATALOGUE_ENTRY_BYTES * CM2_STAT_ENTRIES_MAX <= PANEL_MESSAGE_MAX &&
    PANEL_HEADER_BYTES + PANEL_STATS_FIXED_BYTES +
    8 * CM2_STAT_VALUES_MAX <= PANEL_MESSAGE_MAX &&
    PANEL_HEADER_BYTES + PANEL_MICROCODE_BYTES <= PANEL_MESSAGE_MAX,
    "every message fits the outbox");

/* A name in HELLO: [a-z0-9-]{1,15}, NUL-padded to 16 bytes. */
#define PANEL_NAME_BYTES	16
/* HELLO's title: [A-Za-z0-9-]{1,15}, NUL-padded to 16 bytes. */
#define PANEL_TITLE_BYTES	16
/*
 * HELLO's configuration text: 1 to 1,023 bytes of printable ASCII and
 * line feeds, then zero bytes, the field recordings and snapshots carry.
 */
#define PANEL_CONFIG_TEXT_BYTES	CM2_CONFIG_TEXT_MAX
/* A reason in STATE: [a-z0-9-]{0,63}, NUL-padded to 64 bytes. */
#define PANEL_REASON_BYTES	64

/*
 * HELLO's flags: the run is paced; a symbol file was given; and that file
 * is in the known-file table.
 */
#define PANEL_HELLO_PACED		UINT32_C(0x1)
#define PANEL_HELLO_SYMBOLS		UINT32_C(0x4)
#define PANEL_HELLO_SYMBOLS_KNOWN	UINT32_C(0x8)

/* The frame period HELLO announces: 60 frames a second of host time. */
#define PANEL_FRAME_PERIOD_NS	UINT64_C(16666667)

/* A FRAME's cycles lie below this; a held frame's are 0. */
#define PANEL_FRAME_CYCLES_LIMIT	(UINT64_C(1) << 56)

/*
 * A FRAME's flags: bit 0 marks a held frame, and bit 1 + x is set while
 * sequencer x runs (cm2_lights_sample_t's running).
 */
#define PANEL_FRAME_HELD		UINT32_C(1)
#define PANEL_FRAME_RUNNING_SHIFT	1

/* The run's states, as STATE carries them. */
typedef enum panel_run_state {
	PANEL_RUN_RUNNING = 1,
	PANEL_RUN_STOPPED = 2,		/* a modeled stop */
	PANEL_RUN_ENDED = 3		/* any other end */
} panel_run_state_t;

/* A FRAME's content apart from its sequence number and dropped count. */
typedef struct panel_frame {
	uint64_t	 cycle;		/* the sample's cycle */
	uint64_t	 cycles;	/* covered; 0 in a held frame */
	uint64_t	 time_ns;	/* modeled time at the sample */
	const uint8_t	*duty;		/* lights entries */
	uint32_t	 lights;
	uint32_t	 running;	/* bit x: sequencer x runs */
	bool		 held;
} panel_frame_t;

/* A STATE's content. reason is "" or matches [a-z0-9-]{1,63}. */
typedef struct panel_state {
	panel_run_state_t	state;
	char			reason[PANEL_REASON_BYTES];
} panel_state_t;

/*
 * A STATS's content apart from its sequence number and dropped count: a
 * statistics sample, its values in catalogue order.
 */
typedef struct panel_stats {
	uint64_t	 host_ns;	/* the panel's clock since panel_open() */
	uint64_t	 time_ns;	/* modeled time */
	uint64_t	 cycle;		/* below 2^63 */
	const uint64_t	*values;	/* count entries */
	uint32_t	 count;
} panel_stats_t;

/*
 * Whether text is a name the format allows: lowercase letters, digits
 * and hyphens, at least min_length and at most max_length of them.
 */
bool	panel_name_valid(const char *text, size_t min_length,
	    size_t max_length);

/*
 * Write one message, header and payload, into out, which has room for
 * PANEL_MESSAGE_MAX bytes, and return its length. The caller has checked
 * the values the format bounds: panel_open() the identity, the frame
 * logic the frame (its running bits only for sequencers the machine
 * has, as the machine's sample gives them), panel_name_valid() the
 * reason. The catalogue's rows and a sample's values are cm2's own
 * table and readings, written as they are; the CATALOGUE's values and
 * a STATS's count are both cm2_inspect_stat_values() of the machine's
 * sequencers, which cm2_inspect_stats() fills exactly. HELLO's flags and
 * symbol-file hash come from the parameters' paced and symbols.
 */
size_t	panel_encode_hello(uint8_t *out, uint32_t sequence,
	    const panel_params_t *params);
size_t	panel_encode_catalogue(uint8_t *out, uint32_t sequence,
	    const cm2_stat_info_t *rows, uint32_t entries, uint32_t values);
size_t	panel_encode_frame(uint8_t *out, uint32_t sequence,
	    const panel_frame_t *frame, uint32_t dropped);
size_t	panel_encode_state(uint8_t *out, uint32_t sequence,
	    const panel_state_t *state);
size_t	panel_encode_stats(uint8_t *out, uint32_t sequence,
	    const panel_stats_t *stats, uint32_t dropped);

/*
 * A MICROCODE of sequencer's glimpse, which cm2_inspect_microcode()
 * filled: its names are the user's symbol file's, of at most 128 bytes,
 * and its other text comes from cm2's own tables. Each of the feed's
 * entries carries its name, or its code where it has none; the entries
 * past the feed stay zero.
 */
size_t	panel_encode_microcode(uint8_t *out, uint32_t sequence,
	    uint32_t sequencer, const cm2_microcode_glimpse_t *glimpse);

/* The send call the writer makes; tests stub it. */
typedef ssize_t	panel_send_t(int fd, const void *bytes, size_t length);

/* What one flush of the outbox, or one pump, found. */
typedef enum panel_flush {
	PANEL_FLUSH_EMPTY,	/* everything has gone */
	PANEL_FLUSH_PENDING,	/* the socket is full: the rest waits */
	PANEL_FLUSH_CLOSED	/* the viewer is gone */
} panel_flush_t;

/* The one message being written to the channel, and how much has gone. */
typedef struct panel_outbox {
	uint8_t		bytes[PANEL_MESSAGE_MAX];
	size_t		length;		/* 0: empty */
	size_t		sent;
} panel_outbox_t;

/*
 * Write what remains of the outbox with as many sends as the socket
 * takes at once, never waiting, and empty it when all has gone. EAGAIN,
 * EWOULDBLOCK and ENOBUFS mean the socket is full for now; EINTR is
 * retried; every other error means the viewer is gone.
 */
panel_flush_t	panel_outbox_flush(panel_outbox_t *outbox, int fd,
		    panel_send_t *send);

/* A message that must arrive, kept until the outbox can take it. */
typedef enum panel_pending_kind {
	PANEL_PENDING_CATALOGUE, /* catalogue below */
	PANEL_PENDING_FINAL_FRAME, /* final_frame below */
	PANEL_PENDING_FINAL_STATS, /* final_stats below */
	PANEL_PENDING_STATE	/* the first or final STATE: state below */
} panel_pending_kind_t;

#define PANEL_PENDING_MAX	3

/*
 * The writer. catalogue holds the statistics' descriptions, for the one
 * CATALOGUE, and sequencers the machine's, which scope its entries.
 * final_frame is the final frame while it is pending, its duties in
 * final_duty, of lights bytes, which is the caller's; final_stats the
 * final statistics sample, its values in final_values. dropped counts
 * the frames dropped since the run began and stats_dropped the
 * statistics samples and glimpses, each saturating at UINT32_MAX.
 * closed: the viewer is gone, and nothing more is written; warned: its
 * one warning has been printed. end_offered: panel_channel_offer_end()
 * has been called.
 */
typedef struct panel_channel {
	panel_outbox_t		 outbox;
	panel_send_t		*send;
	cm2_stat_info_t		 catalogue[CM2_STAT_ENTRIES_MAX];
	uint64_t		 final_values[CM2_STAT_VALUES_MAX];
	uint8_t			*final_duty;
	panel_frame_t		 final_frame;
	panel_stats_t		 final_stats;
	panel_state_t		 state;
	panel_pending_kind_t	 pending[PANEL_PENDING_MAX];
	uint32_t		 pending_count;
	uint32_t		 catalogue_entries;
	uint32_t		 catalogue_values;
	uint32_t		 lights;
	uint32_t		 next_sequence;
	uint32_t		 dropped;
	uint32_t		 stats_dropped;
	int			 fd;
	bool			 closed;
	bool			 warned;
	bool			 end_offered;
} panel_channel_t;

/*
 * A writer on fd for frames of lights lights, with an empty outbox and
 * queue, the next sequence number 0 and the real send.
 */
void	panel_channel_init(panel_channel_t *channel, int fd, uint32_t lights,
	    uint8_t *final_duty);

/*
 * Begin the stream on a fresh writer: HELLO from params, with sequence
 * number 0, into the outbox, then the CATALOGUE of rows, entries of
 * them, whose samples carry values values, and the first STATE,
 * running, into the queue. The caller pumps;
 * panel_open() requires all three to go at once.
 */
void	panel_channel_start(panel_channel_t *channel,
	    const panel_params_t *params, const cm2_stat_info_t *rows,
	    uint32_t entries, uint32_t values);

/*
 * Flush the outbox, and while it empties, move the pending messages into
 * it one by one. EMPTY only when the outbox and the queue are both empty.
 * A closed channel answers CLOSED and writes nothing.
 */
panel_flush_t	panel_channel_pump(panel_channel_t *channel);

/*
 * Offer a frame: written when the outbox and the queue are empty, and
 * dropped and counted otherwise. Returns true when the frame entered the
 * outbox; the viewer receives it unless the channel is lost before it
 * has all gone, which may happen in this very call. Never waits.
 */
bool	panel_channel_offer_frame(panel_channel_t *channel,
	    const panel_frame_t *frame);

/*
 * Offer a statistics sample as a frame is offered, a drop counted in
 * the STATS's own count, which the next STATS carries. stats->count is
 * at most CM2_STAT_VALUES_MAX.
 */
bool	panel_channel_offer_stats(panel_channel_t *channel,
	    const panel_stats_t *stats);

/*
 * Offer sequencer's glimpse as a statistics sample is offered, a drop
 * counted in the same count, which the next STATS carries.
 */
bool	panel_channel_offer_microcode(panel_channel_t *channel,
	    uint32_t sequencer, const cm2_microcode_glimpse_t *glimpse);

/*
 * Offer the end of the run: final_frame, a held frame, if it is not
 * NULL, final_stats, if it is not NULL, then the final STATE, appended to
 * the pending queue and pumped. Never waits; what does not fit waits for
 * later pumps. Called once; a second call is a caller's bug and fatal.
 */
void	panel_channel_offer_end(panel_channel_t *channel,
	    const panel_frame_t *final_frame, const panel_stats_t *final_stats,
	    const panel_state_t *state);

/*
 * The viewer is gone, as host_errno says: write nothing more for the
 * rest of the run, and warn once.
 */
void	panel_channel_lose(panel_channel_t *channel, int host_errno);

/* Whether anything waits: a remainder in the outbox or a pending message. */
bool	panel_channel_busy(const panel_channel_t *channel);

#endif /* CM2_PANEL_CHANNEL_H */

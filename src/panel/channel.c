/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The channel's messages and its writer (panel/channel.h).
 */

#include <sys/types.h>

#include <err.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include <cm2/microcode.h>

#include "core/internal.h"
#include "panel/channel.h"
#include "platform/socket.h"

static void	put_u16(uint8_t *out, uint16_t value);
static void	put_u32(uint8_t *out, uint32_t value);
static void	put_u64(uint8_t *out, uint64_t value);
static void	put_name(uint8_t *out, const char *name, size_t size);
static size_t	put_header(uint8_t *out, uint16_t type, uint32_t length,
		    uint32_t sequence);
static uint32_t	hello_flags(const panel_params_t *params);
static void	put_digest_from_hex(uint8_t *out, const char *hex);
static void	enter_outbox_pending(panel_channel_t *channel);
static bool	outbox_takes_offer(panel_channel_t *channel,
		    uint32_t *dropped);

/* The message's magic, the bytes C, M, 2, P. */
static const uint8_t panel_magic[4] = { 'C', 'M', '2', 'P' };

bool
panel_name_valid(const char *text, size_t min_length, size_t max_length)
{
	size_t length = strnlen(text, max_length + 1);

	if (length < min_length || length > max_length)
		return (false);
	for (size_t i = 0; i < length; i++) {
		char c = text[i];

		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
		    c == '-'))
			return (false);
	}
	return (true);
}

/* Little-endian stores, a byte at a time, whatever the host's order. */
static void
put_u16(uint8_t *out, uint16_t value)
{
	out[0] = (uint8_t)value;
	out[1] = (uint8_t)(value >> 8);
}

static void
put_u32(uint8_t *out, uint32_t value)
{
	for (int i = 0; i < 4; i++)
		out[i] = (uint8_t)(value >> (8 * i));
}

static void
put_u64(uint8_t *out, uint64_t value)
{
	for (int i = 0; i < 8; i++)
		out[i] = (uint8_t)(value >> (8 * i));
}

/*
 * A validated name or text, NUL-padded to size bytes; size exceeds its
 * length.
 */
static void
put_name(uint8_t *out, const char *name, size_t size)
{
	bzero(out, size);
	bcopy(name, out, strnlen(name, size - 1));
}

/* The header before every payload; returns the header's size. */
static size_t
put_header(uint8_t *out, uint16_t type, uint32_t length, uint32_t sequence)
{
	bcopy(panel_magic, out, sizeof(panel_magic));
	put_u16(out + 4, PANEL_FORMAT_VERSION);
	put_u16(out + 6, type);
	put_u32(out + 8, length);
	put_u32(out + 12, sequence);
	return (PANEL_HEADER_BYTES);
}

/*
 * HELLO's flags: paced, and whether a symbol file was given and is
 * known; a known file is one given.
 */
static uint32_t
hello_flags(const panel_params_t *params)
{
	uint32_t flags = 0;

	if (params->paced)
		flags |= PANEL_HELLO_PACED;
	if (params->symbols.symbols != NULL) {
		flags |= PANEL_HELLO_SYMBOLS;
		if (params->symbols.known != NULL)
			flags |= PANEL_HELLO_SYMBOLS_KNOWN;
	}
	return (flags);
}

size_t
panel_encode_hello(uint8_t *out, uint32_t sequence,
    const panel_params_t *params)
{
	const panel_identity_t *identity = &params->identity;
	uint8_t *payload = out + put_header(out, PANEL_TYPE_HELLO,
	    PANEL_HELLO_BYTES, sequence);
	uint32_t lights = identity->processors / 16;
	uint32_t flags = hello_flags(params);

	/* Every byte no field below writes, the reserved ones among them, is 0. */
	bzero(payload, PANEL_HELLO_BYTES);
	put_name(payload + 0, identity->model, PANEL_NAME_BYTES);
	put_name(payload + 16, identity->chip, PANEL_NAME_BYTES);
	put_u32(payload + 32, identity->processors);
	put_u32(payload + 36, identity->sequencers);
	put_u32(payload + 40, identity->first_chip);
	put_u32(payload + 44, lights);
	put_u32(payload + 48, lights / identity->sequencers);
	put_u32(payload + 52, identity->clock_hz);
	put_u32(payload + 56, identity->memory_bits);
	put_u32(payload + 60, (uint32_t)PANEL_FRAME_PERIOD_NS);
	put_u32(payload + 64, flags);
	bcopy(identity->config_sha256, payload + 68,
	    sizeof(identity->config_sha256));
	put_name(payload + 104, identity->title, PANEL_TITLE_BYTES);
	if ((flags & PANEL_HELLO_SYMBOLS) != 0)
		bcopy(params->symbols_sha256, payload + 120,
		    sizeof(params->symbols_sha256));
	put_name(payload + 152, identity->config_text,
	    PANEL_CONFIG_TEXT_BYTES);
	return (PANEL_HEADER_BYTES + PANEL_HELLO_BYTES);
}

size_t
panel_encode_catalogue(uint8_t *out, uint32_t sequence,
    const cm2_stat_info_t *rows, uint32_t entries, uint32_t values)
{
	uint32_t length = PANEL_CATALOGUE_FIXED_BYTES +
	    PANEL_CATALOGUE_ENTRY_BYTES * entries;
	uint8_t *payload = out + put_header(out, PANEL_TYPE_CATALOGUE, length,
	    sequence);

	put_u32(payload + 0, entries);
	put_u32(payload + 4, values);
	for (uint32_t i = 0; i < entries; i++) {
		const cm2_stat_info_t *row = &rows[i];
		uint8_t *entry = payload + PANEL_CATALOGUE_FIXED_BYTES +
		    PANEL_CATALOGUE_ENTRY_BYTES * i;

		put_name(entry + 0, row->name, sizeof(row->name));
		put_name(entry + 24, row->title, sizeof(row->title));
		entry[56] = (uint8_t)row->unit;
		entry[57] = (uint8_t)row->kind;
		entry[58] = (uint8_t)row->origin;
		entry[59] = (uint8_t)row->group;
		entry[60] = row->per_sequencer ? 1 : 0;
		entry[61] = 0;
		entry[62] = 0;
		entry[63] = 0;
		put_u64(entry + 64, row->full_scale);
	}
	return (PANEL_HEADER_BYTES + length);
}

size_t
panel_encode_frame(uint8_t *out, uint32_t sequence,
    const panel_frame_t *frame, uint32_t dropped)
{
	uint32_t length = PANEL_FRAME_FIXED_BYTES + frame->lights;
	uint8_t *payload = out + put_header(out, PANEL_TYPE_FRAME, length,
	    sequence);

	put_u64(payload + 0, frame->cycle);
	put_u64(payload + 8, frame->cycles);
	put_u64(payload + 16, frame->time_ns);
	put_u32(payload + 24, (frame->held ? PANEL_FRAME_HELD : 0) |
	    frame->running << PANEL_FRAME_RUNNING_SHIFT);
	put_u32(payload + 28, dropped);
	bcopy(frame->duty, payload + PANEL_FRAME_FIXED_BYTES, frame->lights);
	return (PANEL_HEADER_BYTES + length);
}

size_t
panel_encode_state(uint8_t *out, uint32_t sequence,
    const panel_state_t *state)
{
	uint8_t *payload = out + put_header(out, PANEL_TYPE_STATE,
	    PANEL_STATE_BYTES, sequence);

	put_u32(payload + 0, (uint32_t)state->state);
	put_u32(payload + 4, 0);
	put_name(payload + 8, state->reason, PANEL_REASON_BYTES);
	return (PANEL_HEADER_BYTES + PANEL_STATE_BYTES);
}

size_t
panel_encode_stats(uint8_t *out, uint32_t sequence,
    const panel_stats_t *stats, uint32_t dropped)
{
	uint32_t length = PANEL_STATS_FIXED_BYTES + 8 * stats->count;
	uint8_t *payload = out + put_header(out, PANEL_TYPE_STATS, length,
	    sequence);

	put_u64(payload + 0, stats->host_ns);
	put_u64(payload + 8, stats->time_ns);
	put_u64(payload + 16, stats->cycle);
	put_u32(payload + 24, stats->count);
	put_u32(payload + 28, dropped);
	for (uint32_t i = 0; i < stats->count; i++)
		put_u64(payload + PANEL_STATS_FIXED_BYTES + 8 * i,
		    stats->values[i]);
	return (PANEL_HEADER_BYTES + length);
}

/*
 * The 32 bytes of a SHA-256 written as 64 lowercase hexadecimal digits in
 * one of cm2's tables; any other text is a bug in the table.
 */
static void
put_digest_from_hex(uint8_t *out, const char *hex)
{
	for (size_t i = 0; i < 64; i++) {
		char c = hex[i];
		uint8_t nibble;

		if (c >= '0' && c <= '9')
			nibble = (uint8_t)(c - '0');
		else if (c >= 'a' && c <= 'f')
			nibble = (uint8_t)(c - 'a' + 10);
		else
			cm2_fatal("a known image's SHA-256 is not hexadecimal");
		if (i % 2 == 0)
			out[i / 2] = (uint8_t)(nibble << 4);
		else
			out[i / 2] |= nibble;
	}
	if (hex[64] != '\0')
		cm2_fatal("a known image's SHA-256 is not 64 digits");
}

/*
 * The fields a flag of the glimpse governs are written only with it, and
 * stay zero, as the payload starts, without: the digest with IDENTIFIED;
 * the image's hash, version, dispatch cycle, model and release with
 * KNOWN; the routine with NAMED. The layout is always written: the known
 * image's, or the configured FPUs', the one the routine was looked up in.
 * The count and the feed are always written; each entry the feed holds
 * gets its name, or else its code, never both, and the rest stay zero.
 * A feed longer than the glimpse's entries is a bug in the inspection.
 */
size_t
panel_encode_microcode(uint8_t *out, uint32_t sequence, uint32_t sequencer,
    const cm2_microcode_glimpse_t *glimpse)
{
	uint8_t *payload;

	if (glimpse->feed > CM2_SEQ_MACROS_RECENT)
		cm2_fatal("a glimpse's feed of %u entries", glimpse->feed);
	payload = out + put_header(out, PANEL_TYPE_MICROCODE,
	    PANEL_MICROCODE_BYTES, sequence);
	bzero(payload, PANEL_MICROCODE_BYTES);
	put_u64(payload + 0, glimpse->time_ns);
	put_u32(payload + 8, sequencer);
	put_u32(payload + 12, (uint32_t)glimpse->run_state);
	put_u32(payload + 16, glimpse->address);
	put_u32(payload + 20, glimpse->flags);
	if ((glimpse->flags & CM2_GLIMPSE_IDENTIFIED) != 0)
		bcopy(glimpse->identity.digest.bytes, payload + 24, 32);
	if ((glimpse->flags & CM2_GLIMPSE_KNOWN) != 0) {
		put_digest_from_hex(payload + 56, glimpse->image->sha256_hex);
		put_u32(payload + 88, glimpse->image->microcode.version);
		put_u32(payload + 92, glimpse->identity.dispatch);
		put_name(payload + 96, glimpse->model, PANEL_NAME_BYTES);
	}
	put_name(payload + 112, glimpse->layout, 16);
	if ((glimpse->flags & CM2_GLIMPSE_KNOWN) != 0)
		put_name(payload + 128, glimpse->image->release, 64);
	if ((glimpse->flags & CM2_GLIMPSE_NAMED) != 0)
		put_name(payload + 192, glimpse->routine, 136);
	put_name(payload + 328, glimpse->word, CM2_MICROWORD_TEXT_MAX);
	put_u64(payload + 2376, glimpse->macros);
	put_u32(payload + 2384, glimpse->feed);
	for (uint32_t i = 0; i < glimpse->feed; i++) {
		uint8_t *entry = payload + PANEL_MICROCODE_FEED_OFFSET +
		    i * PANEL_MICROCODE_ENTRY_BYTES;

		if (glimpse->entry[i].name != NULL)
			put_name(entry + 4, glimpse->entry[i].name, 132);
		else
			put_u32(entry, glimpse->entry[i].code);
	}
	return (PANEL_HEADER_BYTES + PANEL_MICROCODE_BYTES);
}

panel_flush_t
panel_outbox_flush(panel_outbox_t *outbox, int fd, panel_send_t *send)
{
	ssize_t n;

	while (outbox->sent < outbox->length) {
		n = send(fd, outbox->bytes + outbox->sent,
		    outbox->length - outbox->sent);
		if (n > 0) {
			outbox->sent += (size_t)n;
			continue;
		}
		/* A send that takes nothing without an error: full for now. */
		if (n == 0)
			return (PANEL_FLUSH_PENDING);
		if (errno == EINTR)
			continue;
		if (errno == EAGAIN || errno == EWOULDBLOCK ||
		    errno == ENOBUFS)
			return (PANEL_FLUSH_PENDING);
		return (PANEL_FLUSH_CLOSED);
	}
	outbox->length = 0;
	outbox->sent = 0;
	return (PANEL_FLUSH_EMPTY);
}

void
panel_channel_init(panel_channel_t *channel, int fd, uint32_t lights,
    uint8_t *final_duty)
{
	bzero(channel, sizeof(*channel));
	channel->send = cm2_socket_send;
	channel->final_duty = final_duty;
	channel->lights = lights;
	channel->fd = fd;
}

void
panel_channel_start(panel_channel_t *channel, const panel_params_t *params,
    const cm2_stat_info_t *rows, uint32_t entries, uint32_t values)
{
	if (entries > CM2_STAT_ENTRIES_MAX)
		cm2_fatal("a catalogue of %u entries", entries);
	bcopy(rows, channel->catalogue, entries * sizeof(*rows));
	channel->catalogue_entries = entries;
	channel->catalogue_values = values;

	channel->outbox.length = panel_encode_hello(channel->outbox.bytes,
	    channel->next_sequence++, params);
	channel->outbox.sent = 0;
	channel->state.state = PANEL_RUN_RUNNING;
	channel->state.reason[0] = '\0';
	channel->pending[0] = PANEL_PENDING_CATALOGUE;
	channel->pending[1] = PANEL_PENDING_STATE;
	channel->pending_count = 2;
}

/*
 * Encode the first pending message into the empty outbox, with the next
 * sequence number and the current dropped count, and take it off the
 * queue.
 */
static void
enter_outbox_pending(panel_channel_t *channel)
{
	uint32_t sequence = channel->next_sequence++;

	switch (channel->pending[0]) {
	case PANEL_PENDING_CATALOGUE:
		channel->outbox.length = panel_encode_catalogue(
		    channel->outbox.bytes, sequence, channel->catalogue,
		    channel->catalogue_entries, channel->catalogue_values);
		break;
	case PANEL_PENDING_FINAL_FRAME:
		channel->outbox.length = panel_encode_frame(
		    channel->outbox.bytes, sequence, &channel->final_frame,
		    channel->dropped);
		break;
	case PANEL_PENDING_FINAL_STATS:
		channel->outbox.length = panel_encode_stats(
		    channel->outbox.bytes, sequence, &channel->final_stats,
		    channel->stats_dropped);
		break;
	case PANEL_PENDING_STATE:
		channel->outbox.length = panel_encode_state(
		    channel->outbox.bytes, sequence, &channel->state);
		break;
	}
	channel->outbox.sent = 0;
	for (uint32_t i = 1; i < channel->pending_count; i++)
		channel->pending[i - 1] = channel->pending[i];
	channel->pending_count--;
}

panel_flush_t
panel_channel_pump(panel_channel_t *channel)
{
	panel_flush_t result;

	if (channel->closed)
		return (PANEL_FLUSH_CLOSED);
	for (;;) {
		result = panel_outbox_flush(&channel->outbox, channel->fd,
		    channel->send);
		if (result == PANEL_FLUSH_CLOSED) {
			panel_channel_lose(channel, errno);
			return (result);
		}
		if (result != PANEL_FLUSH_EMPTY)
			return (result);
		if (channel->pending_count == 0)
			return (PANEL_FLUSH_EMPTY);
		enter_outbox_pending(channel);
	}
}

/*
 * The viewer has gone: write nothing more for the rest of the run, and
 * say so once. The run goes on; the launcher reports why the viewer went.
 */
void
panel_channel_lose(panel_channel_t *channel, int host_errno)
{
	channel->closed = true;
	if (channel->warned)
		return;
	channel->warned = true;
	warnx("panel: the viewer's channel is gone (%s); no more frames are "
	    "written", strerror(host_errno));
}

/*
 * The one decision for every message offered during the run: whether the
 * outbox takes it now. It does when the outbox and the queue are empty
 * once pumped; otherwise the message is dropped and counted in *dropped,
 * its type's count, saturating. A closed channel takes nothing and
 * counts nothing.
 */
static bool
outbox_takes_offer(panel_channel_t *channel, uint32_t *dropped)
{
	if (channel->closed)
		return (false);
	switch (panel_channel_pump(channel)) {
	case PANEL_FLUSH_CLOSED:
		return (false);
	case PANEL_FLUSH_PENDING:
		if (*dropped < UINT32_MAX)
			(*dropped)++;
		return (false);
	case PANEL_FLUSH_EMPTY:
		break;
	}
	return (true);
}

bool
panel_channel_offer_frame(panel_channel_t *channel,
    const panel_frame_t *frame)
{
	if (!outbox_takes_offer(channel, &channel->dropped))
		return (false);
	channel->outbox.length = panel_encode_frame(channel->outbox.bytes,
	    channel->next_sequence++, frame, channel->dropped);
	channel->outbox.sent = 0;
	/* A remainder the socket does not take waits for the next pump. */
	(void)panel_channel_pump(channel);
	return (true);
}

bool
panel_channel_offer_stats(panel_channel_t *channel,
    const panel_stats_t *stats)
{
	/* The outbox holds a STATS of at most CM2_STAT_VALUES_MAX values. */
	if (stats->count > CM2_STAT_VALUES_MAX)
		cm2_fatal("a statistics sample of %u values", stats->count);
	if (!outbox_takes_offer(channel, &channel->stats_dropped))
		return (false);
	channel->outbox.length = panel_encode_stats(channel->outbox.bytes,
	    channel->next_sequence++, stats, channel->stats_dropped);
	channel->outbox.sent = 0;
	(void)panel_channel_pump(channel);
	return (true);
}

bool
panel_channel_offer_microcode(panel_channel_t *channel, uint32_t sequencer,
    const cm2_microcode_glimpse_t *glimpse)
{
	if (!outbox_takes_offer(channel, &channel->stats_dropped))
		return (false);
	channel->outbox.length = panel_encode_microcode(channel->outbox.bytes,
	    channel->next_sequence++, sequencer, glimpse);
	channel->outbox.sent = 0;
	(void)panel_channel_pump(channel);
	return (true);
}

void
panel_channel_offer_end(panel_channel_t *channel,
    const panel_frame_t *final_frame, const panel_stats_t *final_stats,
    const panel_state_t *state)
{
	if (channel->end_offered)
		cm2_fatal("panel_channel_offer_end called twice");
	channel->end_offered = true;
	if (channel->closed)
		return;
	/*
	 * The CATALOGUE and the first STATE left the queue when panel_open()
	 * flushed them, and frames and samples offered during the run never
	 * enter it, so the one end of the run finds the queue empty and room
	 * for its three messages.
	 */
	if (channel->pending_count != 0)
		cm2_fatal("the panel's pending queue has no room for the end");
	if (final_frame != NULL) {
		/* The caller's duties may change; the pending copy may not. */
		bcopy(final_frame->duty, channel->final_duty, channel->lights);
		channel->final_frame = *final_frame;
		channel->final_frame.duty = channel->final_duty;
		channel->pending[channel->pending_count++] =
		    PANEL_PENDING_FINAL_FRAME;
	}
	if (final_stats != NULL) {
		if (final_stats->count > CM2_STAT_VALUES_MAX)
			cm2_fatal("a statistics sample of %u values",
			    final_stats->count);
		bcopy(final_stats->values, channel->final_values,
		    final_stats->count * sizeof(*final_stats->values));
		channel->final_stats = *final_stats;
		channel->final_stats.values = channel->final_values;
		channel->pending[channel->pending_count++] =
		    PANEL_PENDING_FINAL_STATS;
	}
	channel->state = *state;
	channel->pending[channel->pending_count++] = PANEL_PENDING_STATE;
	(void)panel_channel_pump(channel);
}

bool
panel_channel_busy(const panel_channel_t *channel)
{
	return (channel->outbox.length != 0 || channel->pending_count != 0);
}

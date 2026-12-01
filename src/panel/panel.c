/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The front panel in cm2-emu (panel/panel.h): taking the channel, frames
 * and statistics samples at delivery points, the end of a run and the
 * final flush.
 *
 * The panel sits outside the machine. The route calls its observer
 * between machine advances; the panel then holds only an inspection
 * handle, whose one operation that executes anything drains bundles the
 * run issued anyway, so no result depends on the panel. It never waits
 * for the viewer while a route runs: every send is nonblocking, a frame
 * that finds the channel busy is dropped and counted, and the one wait,
 * panel_close()'s flush, comes after the route has finished and is
 * bounded by flush_ms.
 */

#include <sys/types.h>
#include <sys/socket.h>

#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/error.h>
#include <cm2/inspect.h>

#include "core/machine_sizes.h"
#include "panel/channel.h"
#include "panel/panel.h"
#include "panel/panel_impl.h"
#include "platform/platform.h"
#include "platform/socket.h"

/* The send buffer the channel's end takes: 15 whole frames of 4,144. */
#define PANEL_SEND_BUFFER	65536

#define NS_PER_MS		UINT64_C(1000000)

/*
 * The final STATE's reason when the route never called ended: the name
 * fe_end_name() gives FE_END_INTERRUPTED, spelled here because the
 * front end's objects are outside the panel's reach.
 */
#define PANEL_REASON_UNENDED	"interrupted"

static cm2_status_t	check_identity(const panel_identity_t *identity,
			    cm2_error_t *error);
static cm2_status_t	configure_channel(int fd, cm2_error_t *error);
static bool		peer_gone(int fd);
static cm2_status_t	allocate_panel(uint32_t lights, panel_t **panelp,
			    cm2_error_t *error);
static void		free_panel(panel_t *panel);
static void		observe_before_reply(void *context, uint64_t time_ns);
static void		observe_after_reply(void *context,
			    cm2_inspection_t *inspection,
			    uint64_t time_ns CM2_UNUSED);
static void		observe_ended(void *context,
			    cm2_inspection_t *inspection, fe_end_t why,
			    const char *reason);
static void		pace_only_before_reply(void *context,
			    uint64_t time_ns);
static void		pace_only_ended(void *context,
			    cm2_inspection_t *inspection CM2_UNUSED,
			    fe_end_t why CM2_UNUSED,
			    const char *reason CM2_UNUSED);
static bool		take_sample(panel_t *panel,
			    cm2_inspection_t *inspection);
static panel_frame_t	sample_frame(const panel_t *panel, uint64_t cycles);
static void		offer_stats_sample(panel_t *panel,
			    cm2_inspection_t *inspection, uint64_t now);
static bool		take_stats(panel_t *panel,
			    cm2_inspection_t *inspection, uint64_t now,
			    panel_stats_t *stats);
static bool		text_fits(const char *text, size_t field_bytes);

cm2_status_t
panel_open(const panel_params_t *params, panel_t **panelp,
    cm2_error_t *error)
{
	cm2_stat_info_t catalogue[CM2_STAT_ENTRIES_MAX];
	panel_t *panel;
	cm2_status_t status;
	uint32_t lights, entries;
	bool viewer_gone;

	*panelp = NULL;
	status = check_identity(&params->identity, error);
	if (status != CM2_OK)
		return (status);

	/*
	 * A stream socket whose viewer has already gone cannot be configured
	 * on every host (peer_gone()); an option that fails on it fails with
	 * CM2_ERR_IO. That is no failure of cm2-emu: the panel opens with its
	 * channel closed, warns once, and the run goes on. A descriptor that
	 * is not a stream socket fails with CM2_ERR_INVALID whatever its
	 * peer.
	 */
	status = cm2_socket_adopt(params->fd, error);
	if (status == CM2_OK)
		status = configure_channel(params->fd, error);
	viewer_gone = status == CM2_ERR_IO && peer_gone(params->fd);
	if (status != CM2_OK && !viewer_gone)
		return (status);
	if (viewer_gone)
		cm2_error_clear(error);

	lights = params->identity.processors / 16;
	status = allocate_panel(lights, &panel, error);
	if (status != CM2_OK)
		return (status);
	panel_channel_init(&panel->channel, params->fd, lights,
	    panel->final_duty);
	panel->flush_ms = params->flush_ms;
	panel->symbols = params->symbols;
	panel->sequencers = params->identity.sequencers;
	cm2_inspect_catalogue(catalogue, &entries);
	panel->stats_count =
	    cm2_inspect_stat_values(params->identity.sequencers);
	panel->opened_ns = panel->host_now_ns();
	if (viewer_gone) {
		panel_channel_lose(&panel->channel, ENOTCONN);
		*panelp = panel;
		return (CM2_OK);
	}

	/*
	 * HELLO, the CATALOGUE and the first STATE take at most 4,768
	 * bytes, which an empty socket takes whole: anything left waiting
	 * means the socket was not empty, and the stream could not keep its
	 * order of messages. A viewer already gone is not a failure here:
	 * the channel closes with its warning, and the launcher, which
	 * watches the viewer, reports why it went.
	 */
	panel_channel_start(&panel->channel, params, catalogue, entries,
	    panel->stats_count);
	if (panel_channel_pump(&panel->channel) == PANEL_FLUSH_PENDING) {
		free_panel(panel);
		return (cm2_error_set(error, CM2_ERR_IO, "descriptor %d did "
		    "not take HELLO, the CATALOGUE and the first STATE at once",
		    params->fd));
	}
	*panelp = panel;
	return (CM2_OK);
}

/*
 * What the viewer would refuse is refused before the channel is touched:
 * names outside the format, a title or configuration text that does not
 * fit its field, and a machine the configuration does not
 * accept (core/machine_sizes.h), whose rules the viewer applies to
 * HELLO too. Each partition is whole chips and 512 to 4,096 lights that
 * divide among its sequencers; the panel's buffers rest on the bound a
 * frame carries, so it is checked here rather than left to the table.
 */
static cm2_status_t
check_identity(const panel_identity_t *identity, cm2_error_t *error)
{
	if (identity->model == NULL ||
	    !panel_name_valid(identity->model, 1, PANEL_NAME_BYTES - 1))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "panel: the model is not 1 to 15 of [a-z0-9-]"));
	if (identity->chip == NULL ||
	    !panel_name_valid(identity->chip, 1, PANEL_NAME_BYTES - 1))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "panel: the chip kind is not 1 to 15 of [a-z0-9-]"));
	if (!text_fits(identity->title, PANEL_TITLE_BYTES))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "panel: the title is not 1 to %u bytes",
		    PANEL_TITLE_BYTES - 1));
	if (!text_fits(identity->config_text, PANEL_CONFIG_TEXT_BYTES))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "panel: the configuration text is not 1 to %u bytes",
		    PANEL_CONFIG_TEXT_BYTES - 1));
	if (!cm2_partition_valid(identity->processors, identity->sequencers))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "panel: %u processors with %u sequencers is not a "
		    "partition the configuration accepts",
		    identity->processors, identity->sequencers));
	if (identity->processors / 16 > PANEL_LIGHTS_MAX)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "panel: %u lights, more than a frame's %u",
		    identity->processors / 16, PANEL_LIGHTS_MAX));
	if (identity->clock_hz != CM2_CLOCK_HZ)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "panel: a clock of %u Hz, not %u", identity->clock_hz,
		    CM2_CLOCK_HZ));
	if (!cm2_memory_bits_valid(identity->memory_bits))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "panel: %u bits of memory per processor is not a size "
		    "the configuration accepts", identity->memory_bits));
	if (identity->first_chip != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "panel: the array starts at chip %u, not 0",
		    identity->first_chip));
	return (CM2_OK);
}

/*
 * Whether text fills 1 to field_bytes - 1 bytes, so that its field in
 * HELLO ends in at least one zero byte. What the text holds is cm2's
 * own: the title comes from the model table and the configuration text
 * is canonical, and the viewer checks both.
 */
static bool
text_fits(const char *text, size_t field_bytes)
{
	size_t length;

	if (text == NULL)
		return (false);
	length = strnlen(text, field_bytes);
	return (length >= 1 && length <= field_bytes - 1);
}

/*
 * Whether a stream socket's peer has closed. macOS refuses to configure
 * such a socket at all (SO_NOSIGPIPE fails with EINVAL), so the panel
 * must not send on it: a send could raise SIGPIPE. getpeername() then
 * fails with EINVAL on macOS and ENOTCONN elsewhere.
 */
static bool
peer_gone(int fd)
{
	struct sockaddr_storage peer;
	socklen_t length = sizeof(peer);

	if (getpeername(fd, (struct sockaddr *)&peer, &length) == 0)
		return (false);
	return (errno == EINVAL || errno == ENOTCONN);
}

/*
 * The panel writes and never reads: its end is shut down for reading, so
 * nothing the viewer writes reaches cm2-emu. Sends return at once, and
 * the send buffer holds about fifteen frames, so a viewer that falls
 * further behind loses frames, never the emulator's time. A peer already
 * gone may make the shutdown fail with ENOTCONN; the first send then
 * finds it gone.
 */
static cm2_status_t
configure_channel(int fd, cm2_error_t *error)
{
	socklen_t length;
	int size;

	if (shutdown(fd, SHUT_RD) != 0 && errno != ENOTCONN)
		return (cm2_error_set_errno(error, errno,
		    "panel: cannot shut descriptor %d down for reading", fd));
	if (cm2_socket_nonblocking(fd, error) != CM2_OK)
		return (CM2_ERR_IO);
	size = 0;
	length = sizeof(size);
	if (getsockopt(fd, SOL_SOCKET, SO_SNDBUF, &size, &length) != 0)
		return (cm2_error_set_errno(error, errno,
		    "panel: cannot read descriptor %d's send buffer", fd));
	if (size >= PANEL_SEND_BUFFER)
		return (CM2_OK);
	size = PANEL_SEND_BUFFER;
	if (setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size)) != 0)
		return (cm2_error_set_errno(error, errno,
		    "panel: cannot raise descriptor %d's send buffer", fd));
	return (CM2_OK);
}

/* Every buffer the panel uses, allocated once and never grown. */
static cm2_status_t
allocate_panel(uint32_t lights, panel_t **panelp, cm2_error_t *error)
{
	panel_t *panel;

	panel = calloc(1, sizeof(*panel));
	if (panel == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "panel: no memory for the panel"));
	panel->sample.lights = calloc(lights, sizeof(*panel->sample.lights));
	panel->frames.previous_lit = calloc(lights,
	    sizeof(*panel->frames.previous_lit));
	panel->duty = calloc(lights, 1);
	panel->final_duty = calloc(lights, 1);
	if (panel->sample.lights == NULL || panel->frames.previous_lit ==
	    NULL || panel->duty == NULL || panel->final_duty == NULL) {
		free_panel(panel);
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "panel: no memory for %u lights", lights));
	}
	panel->sample.count = lights;
	panel->frames.lights = lights;
	panel->host_now_ns = cm2_host_monotonic_ns;
	*panelp = panel;
	return (CM2_OK);
}

static void
free_panel(panel_t *panel)
{
	free(panel->sample.lights);
	free(panel->frames.previous_lit);
	free(panel->duty);
	free(panel->final_duty);
	free(panel);
}

void
panel_observer_init(fe_observer_t *observer, panel_t *panel,
    panel_pace_t *pace)
{
	bzero(observer, sizeof(*observer));
	if (panel != NULL) {
		panel->pace = pace;
		observer->before_reply = observe_before_reply;
		observer->after_reply = observe_after_reply;
		observer->ended = observe_ended;
		observer->context = panel;
		return;
	}
	if (pace != NULL) {
		observer->before_reply = pace_only_before_reply;
		observer->ended = pace_only_ended;
		observer->context = pace;
	}
}

/* The pacer serves before_reply, since its sleep must delay the reply. */
static void
observe_before_reply(void *context, uint64_t time_ns)
{
	panel_t *panel = context;

	if (panel->pace != NULL)
		panel_pace_wait(panel->pace, time_ns);
}

/*
 * The panel serves after_reply, so that taking a frame never adds to the
 * front end's wait. A frame is due when a frame period of host time has
 * passed since the last one; the next is scheduled one period from now,
 * not from the previous schedule, so a slow stretch never causes a burst
 * of frames. Frames are taken only here, at delivery points: a front end
 * that falls silent sends none.
 *
 * Every call first pumps the outbox, whether or not a frame is due or
 * the sample offers one: a frame the channel took counts as shown, so
 * what of it the socket could not take must go as soon as it can, not
 * wait for the next frame offered.
 *
 * After the frame's offer comes the statistics sample, when one is due:
 * at the same delivery point, so the sample's cycle is the frame's and
 * its drain finds the queue empty.
 */
static void
observe_after_reply(void *context, cm2_inspection_t *inspection,
    uint64_t time_ns CM2_UNUSED)
{
	panel_t *panel = context;
	uint64_t now;

	if (panel->ended || panel->channel.closed)
		return;
	if (panel_channel_pump(&panel->channel) == PANEL_FLUSH_CLOSED)
		return;
	now = panel->host_now_ns();
	if (now < panel->next_frame_ns)
		return;
	panel->next_frame_ns = now + PANEL_FRAME_PERIOD_NS;

	if (take_sample(panel, inspection))
		(void)panel_offer_sample(panel);
	offer_stats_sample(panel, inspection, now);
}

/*
 * A statistics sample is due when PANEL_STATS_PERIOD_NS of host time has
 * passed since the last was due; the next is scheduled from now, as
 * frames are, so a slow stretch never causes a burst. It is offered as a
 * frame is: sent at once or dropped and counted in the STATS's own count.
 * A glimpse of each sequencer follows it, each offered on its own and
 * carrying its own modeled time, so a glimpse whose STATS was dropped
 * still means what it says.
 */
static void
offer_stats_sample(panel_t *panel, cm2_inspection_t *inspection,
    uint64_t now)
{
	cm2_microcode_glimpse_t glimpse;
	panel_stats_t stats;
	cm2_error_t error;

	if (now < panel->next_stats_ns)
		return;
	panel->next_stats_ns = now + PANEL_STATS_PERIOD_NS;
	if (!take_stats(panel, inspection, now, &stats))
		return;
	(void)panel_channel_offer_stats(&panel->channel, &stats);
	for (uint32_t x = 0; x < panel->sequencers; x++) {
		cm2_error_clear(&error);
		if (cm2_inspect_microcode(inspection, x, &panel->symbols,
		    &glimpse, &error) != CM2_OK)
			return;
		(void)panel_channel_offer_microcode(&panel->channel, x,
		    &glimpse);
	}
}

/*
 * A statistics sample through the handle at host time now, into *stats,
 * whose values are panel->stats_values. host_ns counts from panel_open(),
 * and rises by at least one from one sample to the next, whatever the
 * clock's resolution; a reading below panel_open()'s counts as no time
 * passed. A read that fails leaves the array
 * failed, which the run's own next step reports; the panel only goes
 * without the sample, and its clock keeps the last sample's.
 */
static bool
take_stats(panel_t *panel, cm2_inspection_t *inspection, uint64_t now,
    panel_stats_t *stats)
{
	cm2_stats_at_t at;
	cm2_error_t error;
	uint64_t host_ns = 0;

	if (now > panel->opened_ns)
		host_ns = now - panel->opened_ns;
	if (panel->stats_taken && host_ns <= panel->last_host_ns)
		host_ns = panel->last_host_ns + 1;

	cm2_error_clear(&error);
	if (cm2_inspect_stats(inspection, panel->stats_values,
	    panel->stats_count, &at, &error) != CM2_OK)
		return (false);
	panel->last_host_ns = host_ns;
	panel->stats_taken = true;
	*stats = (panel_stats_t){ .host_ns = host_ns, .time_ns = at.time_ns,
	    .cycle = at.cycle, .values = panel->stats_values,
	    .count = panel->stats_count };
	return (true);
}

/*
 * A sample that covers cycles gives a frame of duties. One at the cycle
 * of the previous sample covers none: the lights hold their latches, and
 * only a change of the running sequencers is news, which a held frame
 * carries; that is how the viewer learns that the last running sequencer
 * has halted, after which no cycle passes. Any other sample, the first, a
 * restore that went back or a span no frame carries, gives no frame: the
 * next frame of duties carries the running sequencers. A frame the
 * channel drops leaves shown_running as it was, so the change is offered
 * again at the next sample.
 */
panel_offered_t
panel_offer_sample(panel_t *panel)
{
	panel_frame_t frame;
	panel_offered_t offered = PANEL_OFFERED_NOTHING;
	uint64_t cycles = 0;

	switch (panel_take_frame(&panel->frames, &panel->sample, panel->duty,
	    &cycles)) {
	case PANEL_COVERED:
		offered = PANEL_OFFERED_DUTIES;
		break;
	case PANEL_STOOD_STILL:
		if (panel->sample.running != panel->shown_running) {
			panel_held_duties(&panel->sample, panel->duty);
			offered = PANEL_OFFERED_HELD;
		}
		break;
	case PANEL_UNCOVERED:
		break;
	}
	if (offered == PANEL_OFFERED_NOTHING)
		return (offered);
	frame = sample_frame(panel, cycles);
	if (panel_channel_offer_frame(&panel->channel, &frame))
		panel->shown_running = frame.running;
	return (offered);
}

/*
 * The frame of panel->sample with panel->duty: of duties over cycles, or
 * a held frame when cycles is 0.
 */
static panel_frame_t
sample_frame(const panel_t *panel, uint64_t cycles)
{
	return ((panel_frame_t){ .cycle = panel->sample.cycle,
	    .cycles = cycles, .time_ns = panel->sample.time_ns,
	    .duty = panel->duty, .lights = panel->frames.lights,
	    .running = panel->sample.running, .held = cycles == 0 });
}

/*
 * The run has ended: the pacer drops its anchor, and the panel offers the
 * final frame, a held frame of a last sample, the final STATS, a last
 * statistics sample taken whatever time has passed since the one before,
 * and the final STATE. No sample, for a null handle or an array that
 * cannot be read, means no final frame and no final STATS, and the page
 * keeps the last ones it got.
 */
static void
observe_ended(void *context, cm2_inspection_t *inspection, fe_end_t why,
    const char *reason)
{
	panel_t *panel = context;
	panel_frame_t final_frame;
	panel_stats_t final_stats;
	panel_state_t state;
	bool have_sample, have_stats;

	if (panel->pace != NULL)
		pace_only_ended(panel->pace, inspection, why, reason);
	if (panel->ended)
		return;
	panel->ended = true;

	/* The sample drains the bundles the run queued before it ended. */
	bzero(&final_frame, sizeof(final_frame));
	bzero(&final_stats, sizeof(final_stats));
	have_sample = false;
	have_stats = false;
	if (inspection != NULL) {
		have_sample = take_sample(panel, inspection);
		have_stats = take_stats(panel, inspection,
		    panel->host_now_ns(), &final_stats);
	}
	if (have_sample) {
		panel_held_duties(&panel->sample, panel->duty);
		final_frame = sample_frame(panel, 0);
	}
	bzero(&state, sizeof(state));
	state.state = why == FE_END_STOP ? PANEL_RUN_STOPPED : PANEL_RUN_ENDED;
	/* Only a name the format allows reaches the viewer. */
	if (reason != NULL && panel_name_valid(reason, 0,
	    PANEL_REASON_BYTES - 1))
		bcopy(reason, state.reason, strlen(reason));
	panel_channel_offer_end(&panel->channel,
	    have_sample ? &final_frame : NULL,
	    have_stats ? &final_stats : NULL, &state);
}

static void
pace_only_before_reply(void *context, uint64_t time_ns)
{
	panel_pace_wait(context, time_ns);
}

static void
pace_only_ended(void *context, cm2_inspection_t *inspection CM2_UNUSED,
    fe_end_t why CM2_UNUSED, const char *reason CM2_UNUSED)
{
	panel_pace_t *pace = context;

	pace->anchored = false;
}

/*
 * A sample of every light through the handle. A failure leaves the array
 * failed, which the run's own next step reports; the panel only goes
 * without the sample.
 */
static bool
take_sample(panel_t *panel, cm2_inspection_t *inspection)
{
	cm2_error_t error;

	cm2_error_clear(&error);
	return (cm2_inspect_lights(inspection, &panel->sample, &error) ==
	    CM2_OK);
}

/*
 * Pump the pending messages until the queue is empty, the viewer is gone
 * or flush_ms has passed, waiting in poll() for room in between; then
 * close the channel. The route has finished, so this wait holds nothing
 * of the front end's. A run whose end never reached the channel still
 * leaves the viewer a final STATE, ended and "interrupted", so that
 * every stream the viewer reads ends with one.
 */
void
panel_close(panel_t *panel)
{
	uint64_t start, deadline, now, remaining_ms;
	struct pollfd room;

	if (panel == NULL)
		return;
	if (!panel->channel.end_offered)
		observe_ended(panel, NULL, FE_END_INTERRUPTED,
		    PANEL_REASON_UNENDED);
	start = panel->host_now_ns();
	deadline = start + (uint64_t)panel->flush_ms * NS_PER_MS;
	for (;;) {
		if (panel_channel_pump(&panel->channel) != PANEL_FLUSH_PENDING)
			break;
		now = panel->host_now_ns();
		if (now >= deadline)
			break;
		/* Round up, so a wait never ends before the deadline. */
		remaining_ms = (deadline - now + NS_PER_MS - 1) / NS_PER_MS;
		if (remaining_ms > INT_MAX)
			remaining_ms = INT_MAX;
		room = (struct pollfd){ .fd = panel->channel.fd,
		    .events = POLLOUT };
		if (poll(&room, 1, (int)remaining_ms) < 0 && errno != EINTR)
			break;
	}
	(void)close(panel->channel.fd);
	free_panel(panel);
}

uint8_t
panel_duty(uint64_t lit, uint64_t cycles)
{
	/*
	 * 255 * lit + cycles / 2 is below 255 * 2^56 + 2^55 < 2^64, so the
	 * rounding to nearest, ties up, is exact integer arithmetic.
	 */
	return ((uint8_t)((255 * lit + cycles / 2) / cycles));
}

panel_coverage_t
panel_take_frame(panel_frames_t *frames, const cm2_lights_sample_t *sample,
    uint8_t *duty, uint64_t *cycles)
{
	panel_coverage_t coverage = PANEL_UNCOVERED;
	uint64_t t = sample->cycle;

	if (frames->have_previous && t == frames->previous_cycle)
		coverage = PANEL_STOOD_STILL;
	else if (frames->have_previous && t > frames->previous_cycle &&
	    t - frames->previous_cycle < PANEL_FRAME_CYCLES_LIMIT)
		coverage = PANEL_COVERED;
	if (coverage == PANEL_COVERED) {
		*cycles = t - frames->previous_cycle;
		for (uint32_t c = 0; c < frames->lights; c++) {
			uint64_t a = sample->lights[c].lit_cycles;
			uint64_t a0 = frames->previous_lit[c];
			uint64_t delta = 0;

			/* A total that fell, by a restore, counts dark. */
			if (a >= a0)
				delta = a - a0 < *cycles ? a - a0 : *cycles;
			duty[c] = panel_duty(delta, *cycles);
		}
	}

	/* The sample is the base of the next frame, covered or not. */
	for (uint32_t c = 0; c < frames->lights; c++)
		frames->previous_lit[c] = sample->lights[c].lit_cycles;
	frames->previous_cycle = t;
	frames->have_previous = true;
	return (coverage);
}

void
panel_held_duties(const cm2_lights_sample_t *sample, uint8_t *duty)
{
	for (uint32_t c = 0; c < sample->count; c++)
		duty[c] = sample->lights[c].lit ? 255 : 0;
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The observer pair's observer (see observer_pair.h).
 */

#include <stdbool.h>
#include <stdint.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/machine.h>

#include "core/machine_impl.h"
#include "frontend/observer.h"
#include "panel/channel.h"
#include "panel/panel.h"
#include "panel/panel_impl.h"
#include "platform/socket.h"
#include "support/observer_pair.h"
#include "support/panel_identity.h"

#define NS_PER_MS	UINT64_C(1000000)

/* The test's host clock, the pacer's, and its random sequence. */
static uint64_t	pace_clock_ns;
static uint64_t	clock_random;
/* The frames' and statistics samples' clock. */
static uint64_t	frame_clock_ns;

static void	counted_after(void *context, cm2_inspection_t *inspection,
		    uint64_t time_ns);
static void	counted_before(void *context, uint64_t time_ns);
static void	counted_ended(void *context, cm2_inspection_t *inspection,
		    fe_end_t why, const char *reason);
static uint64_t	next_random(void);
static uint64_t	pace_now(void);
static void	pace_sleep(uint64_t ns);
static uint64_t	frame_now(void);

cm2_status_t
observer_rig_open(observer_rig_t *rig, const cm2_machine_t *machine,
    uint64_t seed, cm2_error_t *error)
{
	char text[CM2_CONFIG_TEXT_MAX];
	panel_params_t params;
	cm2_status_t status;
	int fds[2];

	bzero(rig, sizeof(*rig));
	rig->viewer = -1;
	bzero(&params, sizeof(params));
	status = panel_identity_fill(machine_config(machine),
	    &params.identity, text, error);
	if (status != CM2_OK)
		return (status);
	status = cm2_socketpair_stream(fds, error);
	if (status != CM2_OK)
		return (status);
	params.fd = fds[0];
	params.paced = true;
	params.flush_ms = 0;
	status = panel_open(&params, &rig->panel, error);
	if (status != CM2_OK) {
		(void)close(fds[0]);
		(void)close(fds[1]);
		return (status);
	}
	rig->viewer = fds[1];

	clock_random = seed;
	pace_clock_ns = 0;
	frame_clock_ns = 0;
	rig->panel->host_now_ns = frame_now;
	panel_pace_init(&rig->pace, pace_now, pace_sleep);
	panel_observer_init(&rig->panel_observer, rig->panel, &rig->pace);
	rig->observer = (fe_observer_t){ .before_reply = counted_before,
	    .after_reply = counted_after, .ended = counted_ended,
	    .context = rig };
	return (CM2_OK);
}

static void
counted_before(void *context, uint64_t time_ns)
{
	observer_rig_t *rig = context;

	rig->panel_observer.before_reply(rig->panel_observer.context,
	    time_ns);
}

static void
counted_after(void *context, cm2_inspection_t *inspection, uint64_t time_ns)
{
	observer_rig_t *rig = context;

	rig->replies++;
	rig->panel_observer.after_reply(rig->panel_observer.context,
	    inspection, time_ns);
}

static void
counted_ended(void *context, cm2_inspection_t *inspection, fe_end_t why,
    const char *reason)
{
	observer_rig_t *rig = context;

	rig->ends++;
	rig->panel_observer.ended(rig->panel_observer.context, inspection,
	    why, reason);
}

void
observer_rig_close(observer_rig_t *rig)
{
	panel_close(rig->panel);
	rig->panel = NULL;
	if (rig->viewer >= 0)
		(void)close(rig->viewer);
	rig->viewer = -1;
}

/* splitmix64 */
static uint64_t
next_random(void)
{
	uint64_t z = (clock_random += UINT64_C(0x9e3779b97f4a7c15));

	z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
	z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
	return (z ^ (z >> 31));
}

/*
 * Each reading moves on by 0 to 3 ms, and one in sixteen by 200 ms more,
 * past the pacer's lag limit, so that it re-anchors as well as sleeps.
 */
static uint64_t
pace_now(void)
{
	uint64_t r = next_random();

	pace_clock_ns += r % (3 * NS_PER_MS);
	if ((r >> 32) % 16 == 0)
		pace_clock_ns += 200 * NS_PER_MS;
	return (pace_clock_ns);
}

/* A sleep moves the clock by what it asked, or by half, as a signal would. */
static void
pace_sleep(uint64_t ns)
{
	if (next_random() % 4 == 0)
		pace_clock_ns += ns / 2;
	else
		pace_clock_ns += ns;
}

/*
 * Each reading is a statistics period later, so that every delivery
 * point is due a frame and a statistics sample, the most often a run
 * takes them.
 */
static uint64_t
frame_now(void)
{
	frame_clock_ns += PANEL_STATS_PERIOD_NS;
	return (frame_clock_ns);
}

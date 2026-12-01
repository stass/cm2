/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Pacing: modeled time held no faster than host time, one modeled second
 * per host second (panel/panel.h).
 *
 * The pacer anchors a modeled time to a host time and, at each delivery
 * point, sleeps until host time has caught up with the modeled time the
 * machine ran ahead to. When the emulator is slower than real time it
 * never sleeps, and after a lag of PACE_LAG_MAX_NS it re-anchors at the
 * present, so a slow stretch is not followed by a burst. Pacing delays
 * when a reply is sent, never its content, so no result depends on host
 * time; this file and the platform layer are the only code that sleeps.
 */

#include <stdbool.h>
#include <stdint.h>

#include "panel/panel.h"
#include "platform/platform.h"

static void	anchor(panel_pace_t *pace, uint64_t now, uint64_t time_ns);

/* How far modeled time may fall behind host time before pacing gives up. */
#define PACE_LAG_MAX_NS		UINT64_C(100000000)

void
panel_pace_init_host(panel_pace_t *pace)
{
	panel_pace_init(pace, cm2_host_monotonic_ns, cm2_host_sleep_ns);
}

void
panel_pace_init(panel_pace_t *pace, uint64_t (*host_now_ns)(void),
    void (*host_sleep_ns)(uint64_t))
{
	pace->host_now_ns = host_now_ns;
	pace->host_sleep_ns = host_sleep_ns;
	pace->anchor_host_ns = 0;
	pace->anchor_time_ns = 0;
	pace->anchored = false;
}

static void
anchor(panel_pace_t *pace, uint64_t now, uint64_t time_ns)
{
	pace->anchor_host_ns = now;
	pace->anchor_time_ns = time_ns;
	pace->anchored = true;
}

/*
 * The wait re-reads the clock after every sleep, so a sleep that returns
 * early, as after a signal, still ends the wait at its target. Each pass
 * re-reads a monotonic clock that the sleep advances, so the loop ends.
 * Modeled time that went back, as after a restore, re-anchors.
 */
void
panel_pace_wait(panel_pace_t *pace, uint64_t time_ns)
{
	const uint64_t limit = UINT64_MAX - PACE_LAG_MAX_NS;
	uint64_t now, span, target;

	now = pace->host_now_ns();
	if (!pace->anchored || time_ns < pace->anchor_time_ns) {
		anchor(pace, now, time_ns);
		return;
	}
	/*
	 * A target beyond the host clock's range, which no real clock
	 * reaches, re-anchors rather than wrap.
	 */
	span = time_ns - pace->anchor_time_ns;
	if (pace->anchor_host_ns > limit ||
	    span > limit - pace->anchor_host_ns) {
		anchor(pace, now, time_ns);
		return;
	}
	target = pace->anchor_host_ns + span;
	if (now > target + PACE_LAG_MAX_NS) {
		anchor(pace, now, time_ns);
		return;
	}
	while (now < target) {
		pace->host_sleep_ns(target - now);
		now = pace->host_now_ns();
	}
}

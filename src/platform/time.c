/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Host time, for performance measurement and for the front panel's
 * pacing and frame timing: nanoseconds from an arbitrary start, never
 * running backwards. Nothing in the modeled machine may read it, or sleep
 * on it: tests/imports.txt names the code that may.
 *
 * On macOS, CLOCK_MONOTONIC resolves only microseconds and follows the
 * system's time adjustments, from which only the _RAW clocks are free
 * (clock_gettime(3)). CLOCK_MONOTONIC_RAW is free of them, resolves well
 * below a microsecond (clock_getres(3)), and like CLOCK_MONOTONIC keeps
 * counting while the host sleeps. On Linux, CLOCK_MONOTONIC never steps
 * back (clock_gettime(2)).
 */

#include <stdint.h>
#include <time.h>

#include "core/internal.h"
#include "platform/platform.h"

#if defined(__APPLE__)
#define HOST_MONOTONIC_CLOCK	CLOCK_MONOTONIC_RAW
#else
#define HOST_MONOTONIC_CLOCK	CLOCK_MONOTONIC
#endif

uint64_t
cm2_host_monotonic_ns(void)
{
	struct timespec now;

	if (clock_gettime(HOST_MONOTONIC_CLOCK, &now) != 0)
		cm2_fatal("clock_gettime of the host's monotonic clock failed");
	return ((uint64_t)now.tv_sec * UINT64_C(1000000000) +
	    (uint64_t)now.tv_nsec);
}

void
cm2_host_sleep_ns(uint64_t ns)
{
	struct timespec request = {
		.tv_sec = (time_t)(ns / UINT64_C(1000000000)),
		.tv_nsec = (long)(ns % UINT64_C(1000000000)),
	};

	/* An early return, by a signal, is the caller's to notice. */
	(void)nanosleep(&request, NULL);
}

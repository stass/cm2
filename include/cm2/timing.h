/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Modeled time: its unit, its conversions to the front end's nanoseconds,
 * and the cost-model version that names every timing rule.
 *
 * The machine counts ticks of the high-speed clock the Nexus sends every
 * sequencer, four to one period of the CM clock, from the machine's
 * creation. A tick count is a uint64_t named with a _tick or _ticks
 * suffix, as front-end time is a uint64_t named with _ns. At a CM clock of
 * F Hz a tick lasts 250,000,000 / F ns, 35.714... ns at 7 MHz.
 *
 * Exactly three conversions exist, and each rounds up, so nothing the
 * machine does is visible to the front end before it happens:
 *
 *   cm2_time_ns_ceil(t)    the first nanosecond not earlier than tick t,
 *                          for completions returned to the front end;
 *   cm2_time_tick_ceil(n)  the first tick not earlier than nanosecond n,
 *                          the cut at which a stamp falls among slots;
 *   cm2_time_ns_after(t)   the first nanosecond strictly later than tick
 *                          t, from which a slot that starts at t is
 *                          visible.
 *
 * Every result that depends on modeled time records the cost-model
 * version it was made under; a result made under another version fails to
 * compare rather than drifting.
 */

#ifndef CM2_TIMING_H
#define CM2_TIMING_H

#include <stdint.h>

#include <cm2/cdefs.h>
#include <cm2/error.h>

CM2_BEGIN_DECLS

/* The cost-model version this build creates machines with by default. */
#define CM2_COST_MODEL_VERSION		1u
#define CM2_COST_MODEL_NAME		"cm2-cost-1"

/*
 * The latest time the front end names, in ns: 2^63 - 1, about 292 years
 * [design-frontend.md 5.2]. A later stamp is refused. Its first tick at
 * the configured clock is the machine's max tick, and no tick a run
 * holds passes the max tick by more than the longest slot, so every such
 * tick converts back to nanoseconds.
 */
#define CM2_TIME_MAX_NS			((UINT64_C(1) << 63) - 1)

/* High-speed ticks per CM clock period; LS edges fall on multiples of it. */
#define CM2_TICKS_PER_LS_PERIOD		4u

/*
 * The smallest nanosecond count not earlier than tick, at a CM clock of
 * clock_hz. Fails with CM2_ERR_INTERNAL when the result exceeds 2^64 - 1
 * ns, and with CM2_ERR_INVALID for a clock_hz of 0. Pure.
 */
cm2_status_t	cm2_time_ns_ceil(uint64_t tick, uint32_t clock_hz,
		    uint64_t *ns, cm2_error_t *error);

/*
 * The first tick not earlier than ns, at clock_hz. Fails with
 * CM2_ERR_INVALID, since ns comes from outside, for an ns past
 * CM2_TIME_MAX_NS, a result past 2^64 - 1 ticks (at a clock of 500 MHz
 * or more) and a clock_hz of 0. Pure.
 */
cm2_status_t	cm2_time_tick_ceil(uint64_t ns, uint32_t clock_hz,
		    uint64_t *tick, cm2_error_t *error);

/*
 * The smallest nanosecond count strictly later than tick, at clock_hz:
 * cm2_time_ns_ceil(tick), plus one when tick falls on a whole nanosecond.
 * Fails as cm2_time_ns_ceil() does. Pure.
 */
cm2_status_t	cm2_time_ns_after(uint64_t tick, uint32_t clock_hz,
		    uint64_t *ns, cm2_error_t *error);

/*
 * The front end's parameters of a cost-model version. reach_ns is the
 * longest time the FEBI adds to a stamp, the larger of its longest HBUS
 * waiting limit and its EEPROM write time; the funnel admits only stamps
 * that leave room for it below CM2_TIME_MAX_NS.
 */
typedef struct cm2_frontend_timing {
	uint64_t	quantum_ns;	/* the yield interval */
	uint64_t	reach_ns;	/* the longest time the FEBI adds */
} cm2_frontend_timing_t;

/*
 * The front-end parameters of a version; CM2_ERR_UNSUPPORTED for a
 * version this build does not contain.
 */
cm2_status_t	cm2_cost_model_frontend(uint32_t version,
		    cm2_frontend_timing_t *out, cm2_error_t *error);

CM2_END_DECLS

#endif /* CM2_TIMING_H */

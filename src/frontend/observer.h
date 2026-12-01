/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Code outside the machine that watches a run: the pacer and the front
 * panel.
 *
 * The route's loop, the felink session or replay, calls an observer on
 * the emulation thread and between machine advances, never inside the
 * funnel or an advance, so an observer cannot change what the funnel
 * computed:
 *  - before_reply, after the funnel has computed a reply and before the
 *    route sends it, with the funnel's last completion, which the
 *    stream's time rules keep within a quantum and a bus timeout of the
 *    previous one (a breach's DISCONNECT does not advance it); a posted
 *    write, which has no reply and is no delivery point, gets no call;
 *  - after_reply, once the route has sent that reply, with the same time
 *    and a handle on the machine;
 *  - ended, once, after the run has ended and the reply that carries the
 *    end, if any, has been sent; with why, the END reason, and reason,
 *    the stop reason's name for a modeled stop and the END reason's name
 *    otherwise. ended gets a null inspection, and the reason
 *    FE_OBSERVER_NOT_BEGUN, when nothing ran.
 * Any member may be null. before_reply may sleep; after_reply and ended
 * never block. Between before_reply and after_reply the machine does not
 * run, so both see the point the reply was computed at.
 */

#ifndef CM2_FRONTEND_OBSERVER_H
#define CM2_FRONTEND_OBSERVER_H

#include <stdint.h>

#include <cm2/inspect.h>

#include "frontend/frontend.h"

typedef struct fe_observer {
	void	(*before_reply)(void *context, uint64_t time_ns);
	void	(*after_reply)(void *context, cm2_inspection_t *inspection,
		    uint64_t time_ns);
	void	(*ended)(void *context, cm2_inspection_t *inspection,
		    fe_end_t why, const char *reason);
	void	 *context;
} fe_observer_t;

/*
 * The reason an ended call gives, with a null handle, for a run in which
 * nothing ran: a session that began no stream, a replay whose recording
 * was refused before it began, a command whose route never started. It is
 * also what the session's "ended" report says of a session that began no
 * stream.
 */
#define FE_OBSERVER_NOT_BEGUN	"not-begun"

/*
 * The reason an ended call gives for a run's end: the stop's name for a
 * modeled stop that cm2's tables name, and the END reason's name
 * otherwise (fe_end_name()).
 */
const char	*fe_observer_end_reason(const fe_end_info_t *end);

#endif /* CM2_FRONTEND_OBSERVER_H */

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The funnel's entry for replay's synchronous transform, private to
 * src/frontend/ (funnel.c defines it, replay.c calls it).
 *
 * Replaying a recording synchronously sends each recorded posted write as
 * a synchronous write that stands in for it. The stand-in is what the
 * posted write was to the stream in everything but how it reaches the
 * machine: it is checked against the posting rules and takes a credit, it
 * draws the one record the posted write drew and is recorded as that
 * posted write, and it is no delivery point, so it moves the last
 * completion but neither the last reply (a yield still counts from the
 * reply before it, as the front end's yield timer did) nor the credit.
 * The transform therefore reports only differences the machine made.
 */

#ifndef CM2_FRONTEND_STANDIN_H
#define CM2_FRONTEND_STANDIN_H

#include <cm2/error.h>

#include "frontend/frontend.h"

/*
 * Perform the recorded posted write posted (a WRITE with posted set) as a
 * synchronous write standing in for it, and fill *reply with how it
 * completed. Returns what fe_access() returns.
 */
cm2_status_t	fe_access_standing_in(fe_funnel_t *funnel,
		    const fe_access_t *posted, fe_reply_t *reply);

#endif /* CM2_FRONTEND_STANDIN_H */

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * What the routes tell an observer of a run's end (frontend/observer.h).
 */

#include <stddef.h>

#include <cm2/inspect.h>

#include "frontend/frontend.h"
#include "frontend/observer.h"

/*
 * A modeled stop is named by its stop reason, which says more than
 * "stop"; a stop code no table names, which only a failure carries,
 * falls back to the END reason like every other end.
 */
const char *
fe_observer_end_reason(const fe_end_info_t *end)
{
	const char *name;

	if (end->why == FE_END_STOP) {
		name = cm2_inspect_stop_name(end->stop_code);
		if (name != NULL)
			return (name);
	}
	return (fe_end_name(end->why));
}

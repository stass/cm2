/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The observer of the observer pair: the front panel's own observer,
 * pacing on a test clock that jumps by erratic amounts and sleeps by
 * moving itself, and taking a frame and a statistics sample at every
 * delivery point into a stand-in viewer that never reads, so that the
 * channel soon fills and messages are dropped as a slow viewer's are.
 * A route run with it must give the same replies, the same END and the
 * same machine as one without: the observer only paces between replies
 * and inspects through its handle.
 *
 * The clocks are the test's own and shared by every rig; tests run one
 * at a time.
 */

#ifndef CM2_TESTS_OBSERVER_PAIR_H
#define CM2_TESTS_OBSERVER_PAIR_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/error.h>
#include <cm2/machine.h>

#include "frontend/observer.h"
#include "panel/panel.h"

/*
 * observer is the one to hand the route: the panel's own (panel), with
 * the calls counted, so that a pair can require that the route called
 * it.
 */
typedef struct observer_rig {
	panel_t		*panel;
	panel_pace_t	 pace;
	fe_observer_t	 panel_observer;
	fe_observer_t	 observer;
	uint64_t	 replies;	/* after_reply calls */
	uint64_t	 ends;		/* ended calls */
	int		 viewer;	/* the stand-in viewer's end */
} observer_rig_t;

/*
 * Open the panel for machine's configuration on one end of a socket
 * pair, with its pacing and frame clocks replaced, the erratic clock
 * seeded with seed. Fails as panel_open() does; *rig is then empty.
 */
cm2_status_t	observer_rig_open(observer_rig_t *rig,
		    const cm2_machine_t *machine, uint64_t seed,
		    cm2_error_t *error);

/* Close the panel, with a flush of no length, and the viewer's end. */
void		observer_rig_close(observer_rig_t *rig);

#endif /* CM2_TESTS_OBSERVER_PAIR_H */

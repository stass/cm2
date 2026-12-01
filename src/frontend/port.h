/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The machine as the front-end funnel reaches it.
 *
 * This header is private to the funnel (src/frontend/funnel.c), to the
 * machine code that builds a port, and to the scriptable stand-in of
 * tests/support/fe_stub.h that tests use. No route includes it: routes, the
 * session, replay and the native API see only frontend/frontend.h, so
 * every FEBI access goes through fe_access() and fe_yield().
 * tests/check-frontend-includes.rb, run by make check, enforces that.
 *
 * The port is narrow on purpose, and its operations come from three
 * owners (design-febi.md section 7.1):
 *  - the FEBI model (src/febi/): one register cycle with a deadline, an
 *    interrupt acknowledge, a bus reset, a posted write, the interrupt
 *    levels and the posting credit at the machine's current time, the
 *    fixed facts handed to routes (units, the posting range, the
 *    disconnected image), and the record that the image was selected;
 *  - the timing services (design-timing.md): advancing the machine to a
 *    time;
 *  - the machine's budget (design.md section 2.4): the trace allowance
 *    that records draw from.
 * The machine core assembles them into one fe_port_t.
 *
 * Every operation that can end in a modeled stop, or fail, returns false
 * and fills *stop with the machine's stop code and a diagnostic whose
 * status is not CM2_OK; the funnel then ends the run. Times are
 * nanoseconds on the front end's clock; an operation converts them to
 * machine time with the cost model's conversion and gives completions
 * rounded up to whole nanoseconds, so a front end's next stamp can never
 * fall before the machine's completion.
 *
 * The funnel checks what the port returns (a completion outside the
 * stamp-to-deadline range or above FE_TIME_MAX, a status a cycle cannot
 * have, data wider than the access, an interrupt mask with bit 7 set, a
 * credit above FE_CREDIT_MAX, a stop reported without a diagnostic or with
 * status CM2_OK) and ends the run in the stop FE_STOP_MACHINE_CONTRACT if
 * the machine breaks its side, so a machine bug can never put an invalid
 * reply on a route's wire.
 */

#ifndef CM2_FRONTEND_PORT_H
#define CM2_FRONTEND_PORT_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/error.h>

#include "frontend/frontend.h"

/* A modeled stop, as the machine reports it. */
typedef struct fe_stop {
	cm2_error_t	error;		/* the stop's status and diagnostic */
	uint32_t	code;		/* the machine's stop code */
} fe_stop_t;

/* One FEBI register cycle: a read or a write of one unit's register. */
typedef struct fe_cycle {
	uint64_t	stamp_ns;	/* when it starts */
	uint64_t	deadline_ns;	/* the bus timer's end, if has_deadline */
	uint32_t	offset;		/* byte offset in the unit's block */
	uint32_t	data;		/* write data, zero-extended */
	uint8_t		unit;		/* below the port's units */
	uint8_t		width;		/* 1, 2 or 4, offset aligned to it */
	bool		write;
	bool		has_deadline;
} fe_cycle_t;

/*
 * A cycle's outcome. status is FE_OK or FE_BERR with completion from the
 * stamp to the deadline, or FE_TIMEOUT exactly at the deadline when the
 * FEBI has not ended the cycle by then (what that leaves in the FEBI is
 * the FEBI's business). data is a read's value, zero-extended to the
 * width; it is ignored for writes and failed cycles.
 */
typedef struct fe_cycle_result {
	uint64_t	completion_ns;
	fe_status_t	status;
	uint32_t	data;
} fe_cycle_result_t;

/* An acknowledge cycle's outcome; it completes at its stamp. */
typedef struct fe_iack_result {
	bool		claimed;	/* some unit requests the level */
	uint8_t		vector;		/* the first such unit's vector */
} fe_iack_result_t;

typedef struct fe_port_ops {
	/*
	 * Run the machine up to time_ns. Times at or before the machine's
	 * current time change nothing.
	 */
	bool	(*advance)(void *machine, uint64_t time_ns, fe_stop_t *stop);

	/* Perform one register cycle at its stamp; see fe_cycle_result_t. */
	bool	(*cycle)(void *machine, const fe_cycle_t *cycle,
		    fe_cycle_result_t *result, fe_stop_t *stop);

	/*
	 * Offer an acknowledge at level (1 to 7) to the units that request
	 * it, in daisy-chain order.
	 */
	bool	(*acknowledge)(void *machine, uint8_t level, uint64_t stamp_ns,
		    fe_iack_result_t *result, fe_stop_t *stop);

	/* Reset every unit at stamp_ns. */
	bool	(*bus_reset)(void *machine, uint64_t stamp_ns,
		    fe_stop_t *stop);

	/*
	 * Apply a posted write at its stamp if the machine would accept it
	 * there synchronously with nothing but its ordinary effects,
	 * completing at the stamp; set *accepted to say whether it did. A
	 * write that would wait or fault is not performed at all.
	 */
	bool	(*post)(void *machine, const fe_cycle_t *cycle,
		    bool *accepted, fe_stop_t *stop);

	/*
	 * The levels the units request at the machine's current time, for
	 * the reply of the cycle at stamp_ns: an access's or a yield's
	 * stamp, or the stream's start for the initial reply. False, with
	 * *stop filled, when strict mode refuses an inference a request
	 * rests on (design-febi.md 9.1); the stop has no stamp, and the
	 * funnel ends the run at stamp_ns.
	 */
	bool	(*irq_levels)(void *machine, uint64_t stamp_ns,
		    uint8_t *levels, fe_stop_t *stop);

	/*
	 * How many writes to the posting range the machine is sure to accept
	 * from now until the front end's next synchronous access, into
	 * *credit; zero when it is not in its accepting state
	 * (design-febi.md 6.5). The credit models no stop, but computing it
	 * can fail on the machine's internal error: false, with *stop
	 * filled, and the funnel ends the run with it at the stamp of the
	 * reply that collects the credit, as for the interrupt levels, so a
	 * failure never reads as zero credit.
	 */
	bool	(*credit)(void *machine, uint32_t *credit, fe_stop_t *stop);

	/*
	 * Draw bytes from the trace allowance of the machine's budget;
	 * false, drawing nothing, when they do not fit.
	 */
	bool	(*charge_trace)(void *machine, uint64_t bytes);

	/*
	 * Note in the machine's record that the run's front end answers
	 * from the disconnected image from now on (the inference
	 * febi-disconnected-image, design-febi.md 16.1), where the machine
	 * stands, also after its stop. The funnel calls it once, when a
	 * full-system stream ends for any reason but the front end's exit,
	 * after it has fixed the end and before it writes END. It never
	 * stops, never advances time and never changes the end, in strict
	 * mode too; a machine that cannot take the entry has failed, which
	 * its own stop record keeps.
	 */
	void	(*record_image_selection)(void *machine);
} fe_port_ops_t;

/*
 * A machine as the funnel sees it. The facts are fixed for the machine's
 * life: they follow from its configuration.
 */
typedef struct fe_port {
	const fe_port_ops_t	*ops;
	void			*machine;	/* passed to every operation */
	fe_image_t		 disconnected;
	fe_posting_range_t	 posting;	/* in every unit's block */
	uint64_t		 reach_ns;	/* the most the machine adds
						   to a stamp, at most
						   FE_TIME_MAX */
	uint8_t			 units;		/* 1 to FE_MAX_UNITS */
} fe_port_t;

/*
 * Create a funnel over the machine behind port, which is copied; the
 * machine must outlive the funnel. Fails with CM2_ERR_INVALID for a port
 * whose facts break their rules (units, an image of more than
 * FE_IMAGE_MAX entries, a posting range outside a unit's block, a reach
 * above FE_TIME_MAX) and with
 * CM2_ERR_NOMEM.
 */
cm2_status_t	fe_funnel_create(const fe_port_t *port, fe_funnel_t **funnel,
		    cm2_error_t *error);

/*
 * Free a funnel and close its recording, if any; NULL is allowed. A run
 * that has not ended leaves its recording truncated.
 */
void		fe_funnel_free(fe_funnel_t *funnel);

#endif /* CM2_FRONTEND_PORT_H */

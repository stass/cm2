/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * A stand-in machine behind the front-end port, for tests and fuzz
 * targets. It answers the funnel the way a FEBI would in form, with
 * behavior a test can script: a register window that stalls, one that
 * signals a bus error, a time at which the machine stops, interrupt levels
 * raised at a time, a reply stamp from which collecting them stops, a
 * posting credit and a time from which computing it fails, whether posted
 * writes are accepted, and a trace allowance. It counts the selections of
 * the disconnected image the funnel records. It models no FEBI
 * register's meaning: each unit has one 32-bit word per 1 KB register
 * window, which reads give back in big-endian byte lanes and writes
 * change.
 *
 * The fixed facts it hands the funnel are those of the FEBI: every unit's
 * input FIFO window (offsets 0x4000 to 0x43ff) is the posting range, and
 * the disconnected image reads every register as zero but the CSR
 * (0xf0200000: access, timeout and parity errors and CM exception latched,
 * enables clear) and HSTAT (0x34: error pending, disabled error, CM
 * exception, no FIFO ready), whatever the unit.
 */

#ifndef CM2_TESTS_FE_STUB_H
#define CM2_TESTS_FE_STUB_H

#include <stdbool.h>
#include <stdint.h>

#include "frontend/frontend.h"
#include "frontend/port.h"

/* An offset that matches no register window, to switch a knob off. */
#define FE_STUB_NONE		UINT32_MAX

/* The stop code of the stub's scripted stop. */
#define FE_STUB_STOP_CODE	1

/* The code of the stub's scripted failure to compute the credit. */
#define FE_STUB_CREDIT_FAILURE_CODE	2

/* Register windows per unit: one word per 1 KB of the 64 KB block. */
#define FE_STUB_WINDOWS		64

typedef struct fe_stub_params {
	/*
	 * Called with the number of operations performed so far before each
	 * register cycle, acknowledge, reset and posted write; may be NULL.
	 * Tests use it to make something happen in the middle of a frame.
	 */
	void		(*on_operation)(void *context, uint64_t operations);
	/*
	 * Called when the funnel records the selection of the disconnected
	 * image, after the stub has counted it; may be NULL. Tests use it
	 * to see what the funnel has done by then.
	 */
	void		(*on_image_selection)(void *context);
	void		*hook_context;	/* passed to both hooks */
	uint64_t	stall_ns;	/* how late stall_window's cycles end */
	uint64_t	stop_at_ns;	/* advancing to it or past it stops */
	uint64_t	irq_at_ns;	/* irq_levels are requested from then */
	uint64_t	irq_stop_at_ns;	/* collecting the levels for a reply
					   stamped then or later stops */
	uint64_t	credit_fails_at_ns; /* computing the credit with the
					   machine then or later fails */
	uint64_t	trace_allowance; /* bytes of records allowed */
	uint64_t	reach_ns;	/* the port's reach */
	uint32_t	stall_window;	/* offset of a 1 KB window, or NONE */
	uint32_t	berr_window;	/* offset of a 1 KB window, or NONE */
	uint32_t	credit;		/* posting credit granted */
	uint8_t		units;
	uint8_t		irq_levels;
	uint8_t		vector;		/* every unit's interrupt vector */
	bool		accept_posts;	/* posted writes are accepted */
} fe_stub_params_t;

typedef struct fe_stub {
	fe_stub_params_t params;
	uint64_t	time_ns;	/* how far the machine has run */
	uint64_t	operations;	/* cycles, acknowledges, resets, posts */
	uint64_t	trace_used;	/* bytes drawn from the allowance */
	uint64_t	fifo_writes;	/* writes to the posting range */
	uint64_t	resets;
	uint64_t	levels_stamp_ns; /* the stamp the levels were last
					   collected for */
	uint64_t	image_selections; /* the funnel's records of the
					   disconnected image's selection */
	uint32_t	words[FE_MAX_UNITS][FE_STUB_WINDOWS];
} fe_stub_t;

/*
 * Parameters for units units (1 to FE_MAX_UNITS) with every knob off: no
 * stall, no bus error, no stop, no interrupt and no stop collecting it,
 * no credit and no failure computing it, posts refused, an unlimited
 * trace allowance.
 */
void	fe_stub_default_params(fe_stub_params_t *params, uint8_t units);

/* Start a stub machine at time 0 with every register zero. */
void	fe_stub_init(fe_stub_t *stub, const fe_stub_params_t *params);

/* The port through which a funnel reaches stub, which must outlive it. */
void	fe_stub_port(fe_stub_t *stub, fe_port_t *port);

#endif /* CM2_TESTS_FE_STUB_H */

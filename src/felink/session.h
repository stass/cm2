/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The felink session: the machine's side of felink, served on one thread
 * in a loop that the frames and the control channel drive, to whatever
 * front end speaks felink at the other end.
 *
 * The session knows frames, VME addresses and the control channel; the
 * funnel knows the contract and nothing about VME. The session checks
 * HELLO against the machine, the sequence numbers, the window and the
 * address modifiers, translates each VME address to a FEBI unit and
 * offset, and hands every access and yield to the funnel, whose reply it
 * sends back unless the write was posted. Between frames the machine does
 * not run.
 *
 * States:
 *  - waiting: before HELLO, the only valid frame. A HELLO of another
 *    major is refused with status 1, one that differs from the machine
 *    otherwise with status 2 and the offset of the first field that
 *    differs; an accepted one begins the stream and gets the disconnected
 *    image, the posting windows and the initial credit;
 *  - serving: frames go to the funnel. Once the run has ended the funnel
 *    answers DISCONNECT; sending one, or receiving DETACH, moves to
 *    closing;
 *  - closing: the front end serves the disconnected image and sends
 *    nothing but BYE, which ends the session;
 *  - ended.
 *
 * Every wait of the session, between frames, for the rest of a frame
 * that has begun to arrive and while a reply waits for room, is one
 * poll() on felink and the control channel, so while the run goes on a
 * request is seen in every wait; between frames, when both are ready
 * they take turns. The one wait of another kind is the control channel's
 * writer waiting for room for a report, which waits only for the program
 * the report is for. Once the run has ended no request is read: none
 * could change anything. A frame the machine sends goes out whole or
 * felink is lost. The requests and reports are those of
 * felink/control.h. The session writes a "time" report each time the
 * funnel's last completion reaches the next multiple of the report
 * interval, before the reply of the frame that made it due, and the
 * "ended" report once the run ends, before it answers any later frame;
 * its caller writes the others.
 *
 * A malformed frame (the codec's rules, the sequence, the window, a
 * frame in the wrong state) ends the run with PROTOCOL_ERROR and shuts
 * felink down at once without a reply, since nothing in that frame can
 * be trusted; the front end then reads end of file and detaches. End of
 * file, or an error of a read, a send or a wait, ends it as LOST.
 * Neither side tries to resynchronize. "end", a malformed or misplaced
 * request and the control channel's end end the run as INTERRUPTED,
 * after the frame in hand has been answered; before HELLO they shut
 * felink down.
 *
 * Nothing here reads host time: a slow or hostile peer can delay a run but
 * not change its result. An observer (the pacer, the front panel) may
 * read it, outside the funnel and between frames, where nothing it does
 * reaches a reply.
 */

#ifndef CM2_FELINK_SESSION_H
#define CM2_FELINK_SESSION_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/machine.h>
#include <cm2/sha256.h>

#include "felink/control.h"
#include "felink/felink.h"
#include "frontend/frontend.h"
#include "frontend/observer.h"

/*
 * What a front end's HELLO must repeat of a machine: the felink window of
 * its configured FEBI units, base to base + size, under the address
 * modifiers of am_mask, and its cost model's quantum. "cm2-emu config"
 * prints these facts and the session checks HELLO against them, so the
 * two cannot disagree. The front end's instruction time is none of them:
 * it is the front-end machine's, and HELLO's value goes into the stream
 * as it is.
 */
typedef struct felink_machine {
	uint64_t	am_mask;	/* bit n: the units answer modifier n */
	uint64_t	quantum_ns;
	uint32_t	base;		/* febi-vme-base */
	uint32_t	size;		/* 65,536 x febi-units */
} felink_machine_t;

/*
 * The facts of the machine that config describes under the cost model of
 * cost_model_version. Fails with CM2_ERR_UNSUPPORTED for a cost model
 * this build does not contain.
 */
cm2_status_t	felink_machine_facts(const cm2_config_t *config,
		    uint32_t cost_model_version, felink_machine_t *machine,
		    cm2_error_t *error);

/*
 * What HELLO must repeat of the machine and of how serve was started, and
 * how the session runs. The machine's window must be the funnel's units:
 * a base that is a multiple of 64 KB, a size of 64 KB per unit, ending
 * within the 32-bit VME address space.
 */
typedef struct felink_launch {
	/*
	 * The recording's identification, when record_fd is not -1. The
	 * session fills in the felink version and the front end's version
	 * string from HELLO; the rest is the caller's.
	 */
	const fe_record_ident_t		*record_ident;
	/*
	 * The control channel, whose version and ready reports are sent.
	 * Its socket calls (felink_control_t.io) are felink's too: one table
	 * for both channels, which only a test replaces.
	 */
	felink_control_t		*control;
	/*
	 * Where the diagnostics no report carries go: a malformed request's
	 * first bytes, and a frame after the exchange has ended. May be
	 * NULL.
	 */
	FILE				*diagnostics;
	/*
	 * The SHA-256 of each sequencer's control store now, in sequencer
	 * order, which "ended" reports as STORE: fills *digests, one per
	 * sequencer, so its count is 1 to FELINK_STORE_DIGESTS_MAX; false
	 * when they cannot be had, and then "ended" says none. May be NULL.
	 */
	bool				(*store_digests)(void *context,
					    felink_store_digests_t *digests);
	/*
	 * Called once, when HELLO has been accepted and the stream has
	 * begun, its recording's header written, before HELLO_REPLY goes
	 * out. May be NULL.
	 */
	void				(*began)(void *context);
	void				*context;	/* of both */
	/*
	 * Who watches the run (frontend/observer.h), or NULL, and the
	 * machine its inspection handles reach, or NULL for a stand-in
	 * machine. The session calls before_reply and after_reply around
	 * each REPLY it sends while the run goes on, the one that carries
	 * the end included, and ended once, after the run or the session
	 * has ended and that reply has gone out.
	 */
	const fe_observer_t		*observer;
	cm2_machine_t			*observed;
	felink_machine_t		 machine;
	uint64_t			 bus_timeout_ns; /* serve's -E */
	uint64_t			 report_interval_ns; /* 0: no reports */
	int				 record_fd;	/* -1: none; owned */
	bool				 posting;	/* the registry's switch */
} felink_launch_t;

/*
 * The first end a session saw, which "ended" says word for word: the END
 * reason, or "not-begun" for a session that began no stream; a modeled
 * stop's code; and the end's text, which "ended" gives unless the end has
 * none of its own (the program's "end", the front end's exit), and which
 * is there for people either way.
 */
typedef struct felink_end {
	const char	*reason;	/* static; NULL until the first end */
	uint32_t	 stop_code;	/* if has_stop_code */
	bool		 has_stop_code;
	bool		 text_in_ended;	/* false: "ended" says none */
	char		 text[CM2_ERROR_MESSAGE_MAX];
} felink_end_t;

/*
 * How a session went. end is what the session reports, filled whenever
 * felink_serve() has served a session. Only when accepted do end.reason
 * and fe_ended() (the END reason, stop code and message the funnel
 * recorded) describe a run's end: a session that began no stream reports
 * not-begun, and the funnel holds a stand-in reason for it, such as
 * PROTOCOL_ERROR for a refused HELLO, which nothing reports.
 */
typedef struct felink_outcome {
	felink_end_t		end;
	uint64_t		final_ns;	/* BYE's clock, if have_final */
	felink_hello_status_t	refusal;	/* why HELLO was refused */
	felink_hello_field_t	refused_field;	/* with FELINK_REFUSED_FIELD */
	uint16_t		minor;		/* negotiated, once accepted */
	bool			accepted;	/* the stream began */
	bool			refused;	/* HELLO was refused */
	bool			have_final;	/* a BYE arrived */
	/*
	 * A BYE within its bounds arrived and nothing else made the clock
	 * unclean (a malformed frame, a DETACH or BYE outside its bounds, a
	 * frame other than BYE after the exchange ended), so final_ns bounds
	 * every time the front end reached.
	 */
	bool			clock_clean;
	uint8_t			version[FE_VERSION_BYTES]; /* HELLO's */
} felink_outcome_t;

/*
 * Serve one session on fd, the machine's end of a connected stream
 * socket that raises no SIGPIPE and is non-blocking, through funnel,
 * which must be fresh, with launch's control channel. Runs until the
 * session ends, which every path reaches, and fills *outcome. On a
 * malformed frame or a failed send the session shuts fd down; the caller
 * closes it and the control channel. The recording descriptor in launch
 * is owned by the session from the call, and closed by it or by the
 * funnel. Fails, reading nothing and closing the recording descriptor,
 * only with CM2_ERR_INVALID for a blocking fd, a launch that breaks the
 * rules above or a recording identification that breaks the header's.
 */
cm2_status_t	felink_serve(int fd, fe_funnel_t *funnel,
		    const felink_launch_t *launch, felink_outcome_t *outcome,
		    cm2_error_t *error);

#endif /* CM2_FELINK_SESSION_H */

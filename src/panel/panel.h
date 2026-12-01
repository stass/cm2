/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The front panel's side in cm2-emu: frames of the machine's lights and
 * samples of its statistics written to the viewer's channel, and pacing
 * of modeled time to host time.
 *
 * cm2-emu serve and cm2-emu replay open the panel on the descriptor -P
 * names once they have the configuration and before they build the
 * machine, hand the route an observer that paces and frames, and close
 * the panel once the route has finished. The panel reaches the machine
 * only through the inspection handle its observer calls receive; what
 * HELLO says of the machine comes as plain values in panel_params_t. It
 * spawns nothing, binds nothing, never reads the channel and waits for
 * no process: its one wait is panel_close()'s bounded flush.
 */

#ifndef CM2_PANEL_H
#define CM2_PANEL_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/error.h>
#include <cm2/inspect.h>

#include "frontend/observer.h"

typedef struct panel panel_t;

/* What HELLO carries, as plain values cm2-emu fills in. */
typedef struct panel_identity {
	const char	*model;		/* the configuration's value names */
	const char	*chip;
	const char	*title;		/* cm2_model_display_name() */
	uint32_t	 processors;
	uint32_t	 sequencers;
	uint32_t	 first_chip;
	uint32_t	 clock_hz;
	uint32_t	 memory_bits;
	uint8_t		 config_sha256[32];
	const char	*config_text;	/* cm2_config_format()'s, NUL-ended */
} panel_identity_t;

typedef struct panel_params {
	panel_identity_t	 identity;
	int			 fd;		/* the channel, from -P */
	bool			 paced;		/* reported in HELLO */
	/* The symbol file and its entry, NULL when none was given. */
	cm2_inspect_symbols_t	 symbols;
	uint8_t			 symbols_sha256[32];
	uint32_t		 flush_ms;	/* 1,000; tests shorten it */
} panel_params_t;

/* The flush's bound that cm2-emu passes. */
#define PANEL_FLUSH_MS		1000

/*
 * Pacing of modeled time to host time, at one modeled second per host
 * second; a test supplies its own clock and sleep.
 */
typedef struct panel_pace {
	uint64_t	(*host_now_ns)(void);
	void		(*host_sleep_ns)(uint64_t);
	uint64_t	  anchor_host_ns;
	uint64_t	  anchor_time_ns;		/* modeled */
	bool		  anchored;
} panel_pace_t;

/*
 * Take the channel on params->fd: check that it is an open stream socket,
 * shut it down for reading, make it nonblocking, suppress SIGPIPE on it,
 * raise its send buffer to 64 KiB, and write HELLO, the CATALOGUE and
 * the first STATE. The symbol file, if any, is the caller's and must
 * outlive the panel. Spawns, binds and waits for nothing. Fails with
 * CM2_ERR_INVALID (a descriptor that is not an open stream socket, or an
 * identity the viewer refuses: a name or title outside the format, a
 * configuration text that is empty, of 1,024 bytes or more or not
 * printable ASCII and line feeds, or a machine the configuration does
 * not accept, by core/machine_sizes.h), CM2_ERR_IO (a
 * socket option that cannot be set, or a first flush that leaves a
 * message waiting) or CM2_ERR_NOMEM; on failure the descriptor stays
 * open, and the caller exits. A viewer already gone
 * is no failure: the panel closes with one warning, as for a loss during
 * the run. The caller owns *panelp and ends it with panel_close().
 */
cm2_status_t	panel_open(const panel_params_t *params, panel_t **panelp,
		    cm2_error_t *error);

/*
 * The observer that paces (if pace is not null) and frames (if panel is
 * not null); either may be null, and both outlive the observer.
 */
void		panel_observer_init(fe_observer_t *observer, panel_t *panel,
		    panel_pace_t *pace);

/*
 * End the panel after the route has finished: offer the final STATE,
 * ended with the reason "interrupted", if no ended call came; flush the
 * pending messages for at most flush_ms, close the channel and free the
 * panel. Waits for no process. NULL is accepted.
 */
void		panel_close(panel_t *panel);

/* Bind pacing to the host clock and sleep, or to a test's. */
void		panel_pace_init_host(panel_pace_t *pace);
void		panel_pace_init(panel_pace_t *pace,
		    uint64_t (*host_now_ns)(void),
		    void (*host_sleep_ns)(uint64_t));
void		panel_pace_wait(panel_pace_t *pace, uint64_t time_ns);

#endif /* CM2_PANEL_H */

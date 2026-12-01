/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Declarations shared inside libcm2 that are not part of the public API.
 */

#ifndef CM2_CORE_INTERNAL_H
#define CM2_CORE_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/bundle.h>
#include <cm2/cdefs.h>

/*
 * Report a broken internal invariant and abort. Only for conditions no
 * input or guest action can cause, such as a host call that cannot fail
 * failing, or a caller inside cm2 passing an out-of-range enumerator.
 * Anything input can provoke is reported through cm2_error_t instead.
 */
CM2_NORETURN void	cm2_fatal(const char *format, ...) CM2_PRINTFLIKE(1, 2);

/* The Nexus's host ports (manual 3.3). */
#define CM2_NEXUS_HOSTS		4

/*
 * What each host reaches, derived from committed R0 by the Nexus model
 * (nexus_r0() in src/febi/nexus.h). Bit x of a mask is sequencer x; no
 * mask names a sequencer the machine lacks, and group[x] always holds
 * bit x. The Nexus model, the sequencer's port and the scheduler all
 * name the route, and none of them includes another's implementation
 * header for it, so it lives here. It is derived state: snapshots omit
 * it and restore derives it.
 */
typedef struct cm2_nexus_route {
	uint8_t	group[CM2_ARRAY_MAX_SECTIONS];	/* G(x) */
	uint8_t	write_group[CM2_NEXUS_HOSTS];	/* W(h); 0: none */
	int8_t	read_source[CM2_NEXUS_HOSTS];	/* r(h); -1: none */
	bool	direct[CM2_NEXUS_HOSTS];	/* r(h) by the direct bit */
} cm2_nexus_route_t;

#endif /* CM2_CORE_INTERNAL_H */

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The router and the cube wires, as parts of the array
 * (docs/design-router.md): their ops tables, creation and destruction,
 * and the router's view, which its tests compare with an eager model.
 *
 * Each part's object is its self and its configuration at once
 * (cm2_array_params_t.part_self and part_config). Whoever creates the
 * parts installs them in the parameters before cm2_array_create(), keeps
 * them while the array lives and destroys them after it. Each create
 * charges the budget for everything it allocates and fails with
 * CM2_ERR_BUDGET or CM2_ERR_NOMEM, leaving nothing allocated.
 */

#ifndef CM2_NET_NET_H
#define CM2_NET_NET_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/array.h>
#include <cm2/error.h>

#include "net/router_context.h"
#include "net/router_state_types_gen.h"

typedef struct cube cube_t;
typedef struct router router_t;

extern const cm2_array_part_ops_t	cube_part_ops;
extern const cm2_array_part_ops_t	router_part_ops;

/*
 * The cube-wire part of the machine params describe: its far-chip table
 * from the machine's size and first chip (design-router.md 5.1).
 */
cm2_status_t	cube_create(const cm2_array_params_t *params, cube_t **cube,
		    cm2_error_t *error);
void		cube_destroy(cube_t *cube);

/*
 * The router of the machine params describe: both router states, every
 * router at its power-up state, with the machine's chip count and chip
 * kind as the state's context (design-router.md 5.3, 7.2).
 */
cm2_status_t	router_create(const cm2_array_params_t *params,
		    router_t **router, cm2_error_t *error);
void		router_destroy(router_t *router);

/*
 * The router's committed state, for tests and inspection. A write through
 * it outside a step changes the routers as a restore would; the state's
 * check hooks define what a canonical state holds.
 */
router_state_t	*router_current(router_t *router);

/*
 * One chip's router as its section's pending field makes it: the live
 * fields as stored, the deferred latches with the pending LOADA and
 * STORE effects applied (design-router.md 6.5). Every router action,
 * value and register read works from a chip's view and from nothing else.
 */
typedef struct router_view {
	const router_live_t	*live;
	router_deferred_t	 deferred;
} router_view_t;

router_view_t	router_view(const router_chip_t *chip, uint8_t pending);

/*
 * Make both parts modeled parts of the array params describe, creating
 * them: the cube wires first, then the router. On failure nothing stays
 * allocated and params are unchanged.
 */
typedef struct net_parts {
	cube_t		*cube;
	router_t	*router;
} net_parts_t;

cm2_status_t	net_install(cm2_array_params_t *params, net_parts_t *parts,
		    cm2_error_t *error);

/* Whether params hold the router and the cube wires net_install() makes. */
bool		net_installed(const cm2_array_params_t *params);

/*
 * Whether the router net_install() made for params holds its power-up
 * state on every chip (the cube wires keep no state of their own).
 * params must satisfy net_installed(): it reads the router through
 * params' part_self.
 */
bool		net_at_power_up(const cm2_array_params_t *params);

/* Free what net_install() allocated; takes parts never or half installed. */
void		net_release(net_parts_t *parts);

#endif /* CM2_NET_NET_H */

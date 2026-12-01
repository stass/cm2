/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The context of the router's state schema (src/net/router.schema): what
 * the generated functions and the check hooks know of the machine, its
 * chip count and its chip kind, from which every count of rows follows
 * (design-router.md 5.5).
 */

#ifndef CM2_NET_ROUTER_CONTEXT_H
#define CM2_NET_ROUTER_CONTEXT_H

#include <stdint.h>

#include <cm2/config.h>

typedef struct router_context {
	uint32_t	chips;		/* the machine's chip count */
	cm2_chip_kind_t	kind;		/* every chip's kind */
} router_context_t;

#endif /* CM2_NET_ROUTER_CONTEXT_H */

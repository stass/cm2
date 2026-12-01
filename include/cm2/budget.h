/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The resource budget.
 *
 * Every resource a guest can make cm2 consume is drawn from one budget per
 * machine, with a configured limit per resource. Code that grows such a
 * resource charges the budget before acquiring it and releases the charge
 * after giving it back, so a hostile guest or input exhausts its budget, a
 * modeled condition with a diagnostic, instead of the host.
 *
 * The budget is owned by its machine and is not shared between threads.
 * Invariant: used[r] <= limit[r] for every resource r. A charge that would
 * break it fails and changes nothing. The one window in which it may not
 * hold is inside a restore, between cm2_budget_restore_total() and
 * cm2_budget_check(), and nothing charges the budget there.
 */

#ifndef CM2_BUDGET_H
#define CM2_BUDGET_H

#include <stdint.h>

#include <cm2/cdefs.h>
#include <cm2/error.h>

CM2_BEGIN_DECLS

/*
 * The resources, the totals first. A total is charged and never
 * released, so its use is part of the machine's state, which a snapshot
 * saves by position (docs/design-snapshot.md 5.4); a level is charged
 * and released, and follows from what the machine holds. Moving a
 * resource between the two kinds, or reordering the totals, changes the
 * snapshot layout digest through cm2_resource_key().
 */
typedef enum cm2_resource {
	/*
	 * Microcycles the machine executes, skipped ones included: one per
	 * slot, charged before the slot runs and never released, so the
	 * limit bounds how far a guest loop can run the machine. Interactive
	 * use may leave it unset, CM2_BUDGET_UNLIMITED, since the user ends
	 * the session; batch runs and tests set one [design.md 2.4]. A limit
	 * of 0 is a limit, under which no microcycle runs. A total.
	 */
	CM2_RESOURCE_MICROCYCLES,
	/*
	 * Bytes of the front end's recording (the trace allowance): every
	 * record the funnel writes draws its bytes before it is written and
	 * is never released, so the limit bounds how much a session records
	 * [design.md 2.4; design-frontend.md 6.5]. Running out is a modeled
	 * stop. A total.
	 */
	CM2_RESOURCE_TRACE_BYTES,
	CM2_RESOURCE_TOTALS,		/* the number of totals */
	/* Bytes of host memory. A level. */
	CM2_RESOURCE_HOST_MEMORY = CM2_RESOURCE_TOTALS,
	CM2_RESOURCE_COUNT
} cm2_resource_t;

/*
 * The limit of a resource left unset: the largest limit. It is an
 * ordinary limit: charges succeed until UINT64_MAX units are in use, and
 * one that would go beyond fails like any other. A zeroed limit is not
 * unset; it allows nothing.
 */
#define CM2_BUDGET_UNLIMITED	UINT64_MAX

typedef struct cm2_budget_limits {
	uint64_t	limit[CM2_RESOURCE_COUNT];
} cm2_budget_limits_t;

typedef struct cm2_budget {
	uint64_t	limit[CM2_RESOURCE_COUNT];
	uint64_t	used[CM2_RESOURCE_COUNT];
} cm2_budget_t;

/* Start with nothing used and the given limits. */
void		cm2_budget_init(cm2_budget_t *budget,
		    const cm2_budget_limits_t *limits);

/*
 * Charge amount units of a resource. Fails with CM2_ERR_BUDGET, leaving the
 * budget unchanged, if the charge would exceed the limit.
 */
cm2_status_t	cm2_budget_charge(cm2_budget_t *budget,
		    cm2_resource_t resource, uint64_t amount,
		    cm2_error_t *error);

/*
 * Return amount units of a level charged earlier. Releasing a total, or
 * more than is charged, is an internal error.
 */
void		cm2_budget_release(cm2_budget_t *budget,
		    cm2_resource_t resource, uint64_t amount);

uint64_t	cm2_budget_used(const cm2_budget_t *budget,
		    cm2_resource_t resource);
uint64_t	cm2_budget_available(const cm2_budget_t *budget,
		    cm2_resource_t resource);

/*
 * Set a total's use during a restore, whatever its limit; a level is an
 * internal error. cm2_budget_check() follows before the budget is used.
 */
void		cm2_budget_restore_total(cm2_budget_t *budget,
		    cm2_resource_t total, uint64_t used);

/* CM2_ERR_BUDGET naming the first resource used beyond its limit. */
cm2_status_t	cm2_budget_check(const cm2_budget_t *budget,
		    cm2_error_t *error);

/*
 * At the machine's destruction: an internal error unless every level is
 * back to 0, which catches a resource never released that is listed as
 * a level.
 */
void		cm2_budget_fini(const cm2_budget_t *budget);

/* A short name such as "host memory", for diagnostics. */
const char	*cm2_resource_name(cm2_resource_t resource);

/*
 * The resource's key, such as "trace-bytes": lowercase letters, digits
 * and hyphens. A snapshot's layout text names each saved total by it,
 * and cm2-emu -M names a limit by it.
 */
const char	*cm2_resource_key(cm2_resource_t resource);

CM2_END_DECLS

#endif /* CM2_BUDGET_H */

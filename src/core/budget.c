/* SPDX-License-Identifier: BSD-2-Clause */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>

#include <cm2/budget.h>

#include "core/internal.h"

static void	check_resource(cm2_resource_t resource);
static bool	is_total(cm2_resource_t resource);

void
cm2_budget_init(cm2_budget_t *budget, const cm2_budget_limits_t *limits)
{
	for (int resource = 0; resource < CM2_RESOURCE_COUNT; resource++) {
		budget->limit[resource] = limits->limit[resource];
		budget->used[resource] = 0;
	}
}

cm2_status_t
cm2_budget_charge(cm2_budget_t *budget, cm2_resource_t resource,
    uint64_t amount, cm2_error_t *error)
{
	uint64_t available;

	check_resource(resource);

	/* used <= limit always holds, so the subtraction cannot wrap. */
	available = budget->limit[resource] - budget->used[resource];
	if (amount > available)
		return (cm2_error_set(error, CM2_ERR_BUDGET,
		    "%s budget exhausted: %" PRIu64 " requested, %" PRIu64
		    " of %" PRIu64 " in use", cm2_resource_name(resource),
		    amount, budget->used[resource], budget->limit[resource]));

	budget->used[resource] += amount;
	return (CM2_OK);
}

void
cm2_budget_release(cm2_budget_t *budget, cm2_resource_t resource,
    uint64_t amount)
{
	check_resource(resource);
	if (is_total(resource))
		cm2_fatal("releasing %" PRIu64 " units of %s, a total, which "
		    "is never released", amount, cm2_resource_name(resource));
	if (amount > budget->used[resource])
		cm2_fatal("releasing %" PRIu64 " units of %s with only %" PRIu64
		    " charged", amount, cm2_resource_name(resource),
		    budget->used[resource]);
	budget->used[resource] -= amount;
}

uint64_t
cm2_budget_used(const cm2_budget_t *budget, cm2_resource_t resource)
{
	check_resource(resource);
	return (budget->used[resource]);
}

uint64_t
cm2_budget_available(const cm2_budget_t *budget, cm2_resource_t resource)
{
	check_resource(resource);
	return (budget->limit[resource] - budget->used[resource]);
}

void
cm2_budget_restore_total(cm2_budget_t *budget, cm2_resource_t total,
    uint64_t used)
{
	check_resource(total);
	if (!is_total(total))
		cm2_fatal("restoring the use of %s, a level, which "
		    "construction sets", cm2_resource_name(total));
	budget->used[total] = used;
}

cm2_status_t
cm2_budget_check(const cm2_budget_t *budget, cm2_error_t *error)
{
	for (int resource = 0; resource < CM2_RESOURCE_COUNT; resource++) {
		if (budget->used[resource] > budget->limit[resource])
			return (cm2_error_set(error, CM2_ERR_BUDGET,
			    "%s budget exceeded: %" PRIu64 " in use, above the "
			    "limit of %" PRIu64,
			    cm2_resource_name((cm2_resource_t)resource),
			    budget->used[resource], budget->limit[resource]));
	}
	return (CM2_OK);
}

void
cm2_budget_fini(const cm2_budget_t *budget)
{
	for (int resource = CM2_RESOURCE_TOTALS; resource < CM2_RESOURCE_COUNT;
	    resource++) {
		if (budget->used[resource] != 0)
			cm2_fatal("%s still charged with %" PRIu64 " units at "
			    "the budget's end", cm2_resource_name(
			    (cm2_resource_t)resource), budget->used[resource]);
	}
}

const char *
cm2_resource_name(cm2_resource_t resource)
{
	check_resource(resource);
	switch (resource) {
	case CM2_RESOURCE_HOST_MEMORY:
		return ("host memory");
	case CM2_RESOURCE_MICROCYCLES:
		return ("microcycle");
	case CM2_RESOURCE_TRACE_BYTES:
		return ("trace byte");
	case CM2_RESOURCE_COUNT:
		break;
	}
	cm2_fatal("resource %d has no name", (int)resource);
}

const char *
cm2_resource_key(cm2_resource_t resource)
{
	check_resource(resource);
	switch (resource) {
	case CM2_RESOURCE_MICROCYCLES:
		return ("microcycles");
	case CM2_RESOURCE_TRACE_BYTES:
		return ("trace-bytes");
	case CM2_RESOURCE_HOST_MEMORY:
		return ("host-memory");
	case CM2_RESOURCE_COUNT:
		break;
	}
	cm2_fatal("resource %d has no key", (int)resource);
}

/* The totals come first in the enumeration. */
static bool
is_total(cm2_resource_t resource)
{
	return (resource < CM2_RESOURCE_TOTALS);
}

/* Resource identifiers come from cm2 code, never from input. */
static void
check_resource(cm2_resource_t resource)
{
	if ((int)resource < 0 || resource >= CM2_RESOURCE_COUNT)
		cm2_fatal("resource %d out of range", (int)resource);
}

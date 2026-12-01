/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Resource-budget tests: charges up to the limit succeed, a charge past it
 * fails and changes nothing, releases restore availability, amounts near
 * 2^64 cannot wrap the accounting, and the totals a snapshot saves come
 * first, are never released, and are restored and checked as a restore
 * needs.
 */

#include <sys/types.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <cm2/budget.h>
#include <cm2/error.h>

#include "harness.h"

static void
init_memory_budget(cm2_budget_t *budget, uint64_t limit)
{
	cm2_budget_limits_t limits;

	memset(&limits, 0, sizeof(limits));
	limits.limit[CM2_RESOURCE_HOST_MEMORY] = limit;
	cm2_budget_init(budget, &limits);
}

static void
test_charge_up_to_limit(test_context_t *context)
{
	cm2_budget_t budget;
	cm2_error_t error;

	init_memory_budget(&budget, 1000);
	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, cm2_budget_charge(&budget,
	    CM2_RESOURCE_HOST_MEMORY, 600, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_budget_charge(&budget,
	    CM2_RESOURCE_HOST_MEMORY, 400, &error), CM2_OK, &error);
	TEST_CHECK(context, cm2_budget_used(&budget,
	    CM2_RESOURCE_HOST_MEMORY) == 1000, "used %llu",
	    (unsigned long long)cm2_budget_used(&budget,
	    CM2_RESOURCE_HOST_MEMORY));
	TEST_CHECK(context, cm2_budget_available(&budget,
	    CM2_RESOURCE_HOST_MEMORY) == 0, "budget not exhausted");

	/* A zero charge always fits. */
	TEST_CHECK_STATUS(context, cm2_budget_charge(&budget,
	    CM2_RESOURCE_HOST_MEMORY, 0, &error), CM2_OK, &error);
}

static void
test_charge_past_limit_changes_nothing(test_context_t *context)
{
	cm2_budget_t budget;
	cm2_error_t error;

	init_memory_budget(&budget, 1000);
	(void)cm2_budget_charge(&budget, CM2_RESOURCE_HOST_MEMORY, 999, NULL);

	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, cm2_budget_charge(&budget,
	    CM2_RESOURCE_HOST_MEMORY, 2, &error), CM2_ERR_BUDGET, &error);
	TEST_CHECK(context, cm2_budget_used(&budget,
	    CM2_RESOURCE_HOST_MEMORY) == 999, "failed charge changed usage");
	TEST_CHECK(context, strstr(error.message, "host memory budget "
	    "exhausted: 2 requested, 999 of 1000 in use") != NULL,
	    "message \"%s\"", error.message);
}

static void
test_release_restores_availability(test_context_t *context)
{
	cm2_budget_t budget;
	cm2_error_t error;

	init_memory_budget(&budget, 100);
	(void)cm2_budget_charge(&budget, CM2_RESOURCE_HOST_MEMORY, 100, NULL);
	cm2_budget_release(&budget, CM2_RESOURCE_HOST_MEMORY, 40);
	TEST_CHECK(context, cm2_budget_available(&budget,
	    CM2_RESOURCE_HOST_MEMORY) == 40, "release did not free 40");

	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, cm2_budget_charge(&budget,
	    CM2_RESOURCE_HOST_MEMORY, 40, &error), CM2_OK, &error);
}

/* used + amount is never computed, so huge amounts cannot wrap. */
static void
test_huge_amounts_do_not_wrap(test_context_t *context)
{
	cm2_budget_t budget;
	cm2_error_t error;

	init_memory_budget(&budget, 1000);
	(void)cm2_budget_charge(&budget, CM2_RESOURCE_HOST_MEMORY, 10, NULL);
	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, cm2_budget_charge(&budget,
	    CM2_RESOURCE_HOST_MEMORY, UINT64_MAX - 5, &error), CM2_ERR_BUDGET,
	    &error);

	init_memory_budget(&budget, CM2_BUDGET_UNLIMITED);
	TEST_CHECK_STATUS(context, cm2_budget_charge(&budget,
	    CM2_RESOURCE_HOST_MEMORY, UINT64_MAX - 1, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_budget_charge(&budget,
	    CM2_RESOURCE_HOST_MEMORY, 2, &error), CM2_ERR_BUDGET, &error);
	TEST_CHECK_STATUS(context, cm2_budget_charge(&budget,
	    CM2_RESOURCE_HOST_MEMORY, 1, &error), CM2_OK, &error);
}

/*
 * The microcycle limit: every slot draws one microcycle, a skip of k
 * slots draws k, and the charge that would pass the limit fails, leaving
 * the count where it was. Microcycles are never released. The resource is
 * independent of host memory. A zeroed limit allows no microcycle, and an
 * unset one, CM2_BUDGET_UNLIMITED, allows any count a run can reach.
 */
static void
test_microcycle_limit(test_context_t *context)
{
	cm2_budget_limits_t limits;
	cm2_budget_t budget;
	cm2_error_t error;

	memset(&limits, 0, sizeof(limits));
	limits.limit[CM2_RESOURCE_HOST_MEMORY] = 0;
	limits.limit[CM2_RESOURCE_MICROCYCLES] = 10;
	cm2_budget_init(&budget, &limits);
	cm2_error_clear(&error);
	for (int slot = 0; slot < 4; slot++)
		TEST_CHECK_STATUS(context, cm2_budget_charge(&budget,
		    CM2_RESOURCE_MICROCYCLES, 1, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_budget_charge(&budget,
	    CM2_RESOURCE_MICROCYCLES, 6, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_budget_charge(&budget,
	    CM2_RESOURCE_MICROCYCLES, 1, &error), CM2_ERR_BUDGET, &error);
	TEST_CHECK(context, strstr(error.message, "microcycle budget "
	    "exhausted: 1 requested, 10 of 10 in use") != NULL,
	    "message \"%s\"", error.message);
	TEST_CHECK(context, cm2_budget_used(&budget,
	    CM2_RESOURCE_MICROCYCLES) == 10 && cm2_budget_used(&budget,
	    CM2_RESOURCE_HOST_MEMORY) == 0, "the refused charge changed usage");

	limits.limit[CM2_RESOURCE_MICROCYCLES] = 0;
	cm2_budget_init(&budget, &limits);
	TEST_CHECK_STATUS(context, cm2_budget_charge(&budget,
	    CM2_RESOURCE_MICROCYCLES, 1, &error), CM2_ERR_BUDGET, &error);

	limits.limit[CM2_RESOURCE_MICROCYCLES] = CM2_BUDGET_UNLIMITED;
	cm2_budget_init(&budget, &limits);
	TEST_CHECK_STATUS(context, cm2_budget_charge(&budget,
	    CM2_RESOURCE_MICROCYCLES, UINT64_C(1) << 62, &error), CM2_OK,
	    &error);
}

static void
test_resource_names(test_context_t *context)
{
	for (int resource = 0; resource < CM2_RESOURCE_COUNT; resource++) {
		const char *name = cm2_resource_name((cm2_resource_t)resource);

		TEST_CHECK(context, name != NULL && name[0] != '\0',
		    "resource %d has no name", resource);
	}
}

/* The ways a death test ends a budget. */
typedef enum budget_end {
	END_RELEASE_TOTAL,
	END_RESTORE_LEVEL,
	END_FINI
} budget_end_t;

/* A way of ending a budget. */
typedef struct budget_ending {
	cm2_budget_t	*budget;
	budget_end_t	 end;
} budget_ending_t;

static void
end_budget(void *argument)
{
	budget_ending_t *ending = argument;

	switch (ending->end) {
	case END_RELEASE_TOTAL:
		cm2_budget_release(ending->budget, CM2_RESOURCE_MICROCYCLES, 1);
		break;
	case END_RESTORE_LEVEL:
		cm2_budget_restore_total(ending->budget,
		    CM2_RESOURCE_HOST_MEMORY, 1);
		break;
	case END_FINI:
		cm2_budget_fini(ending->budget);
		break;
	}
}

/* Whether ending the budget that way, in a child, stops the child. */
static bool
budget_end_stops(cm2_budget_t *budget, budget_end_t end)
{
	budget_ending_t ending = { budget, end };

	return (test_child_aborts(end_budget, &ending));
}

/*
 * The totals come first in the enumeration (design-snapshot.md 7.2), so
 * a snapshot saves them by position: microcycles, then trace bytes. A
 * total is never released, and restoring a level's use is a bug; both
 * stop the process. cm2_budget_fini() stops on a level left charged,
 * and passes a budget whose levels are back to 0 whatever its totals.
 */
static void
test_totals_and_levels(test_context_t *context)
{
	cm2_budget_limits_t limits;
	cm2_budget_t budget;

	TEST_CHECK(context, CM2_RESOURCE_TOTALS == 2 &&
	    CM2_RESOURCE_MICROCYCLES == 0 && CM2_RESOURCE_TRACE_BYTES == 1 &&
	    CM2_RESOURCE_HOST_MEMORY == CM2_RESOURCE_TOTALS,
	    "the totals are not first");

	memset(&limits, 0xff, sizeof(limits));
	cm2_budget_init(&budget, &limits);
	(void)cm2_budget_charge(&budget, CM2_RESOURCE_MICROCYCLES, 5, NULL);
	(void)cm2_budget_charge(&budget, CM2_RESOURCE_TRACE_BYTES, 7, NULL);
	TEST_CHECK(context, budget_end_stops(&budget, END_RELEASE_TOTAL),
	    "releasing a total did not stop");
	TEST_CHECK(context, budget_end_stops(&budget, END_RESTORE_LEVEL),
	    "restoring a level did not stop");
	TEST_CHECK(context, !budget_end_stops(&budget, END_FINI),
	    "the end of a budget holding only totals stopped");
	(void)cm2_budget_charge(&budget, CM2_RESOURCE_HOST_MEMORY, 1, NULL);
	TEST_CHECK(context, budget_end_stops(&budget, END_FINI),
	    "the end of a budget with host memory charged did not stop");
	cm2_budget_release(&budget, CM2_RESOURCE_HOST_MEMORY, 1);
	TEST_CHECK(context, !budget_end_stops(&budget, END_FINI),
	    "the end of a budget with host memory released stopped");
}

/*
 * A restore sets a total's use whatever its limit; cm2_budget_check()
 * then refuses the first resource above its limit, naming it, the use
 * and the limit, and passes one at its limit.
 */
static void
test_restore_total_and_check(test_context_t *context)
{
	cm2_budget_limits_t limits;
	cm2_budget_t budget;
	cm2_error_t error;

	memset(&limits, 0xff, sizeof(limits));
	limits.limit[CM2_RESOURCE_TRACE_BYTES] = 100;
	cm2_budget_init(&budget, &limits);
	cm2_budget_restore_total(&budget, CM2_RESOURCE_MICROCYCLES,
	    UINT64_C(1) << 40);
	cm2_budget_restore_total(&budget, CM2_RESOURCE_TRACE_BYTES, 100);
	TEST_CHECK(context, cm2_budget_used(&budget,
	    CM2_RESOURCE_MICROCYCLES) == UINT64_C(1) << 40 &&
	    cm2_budget_used(&budget, CM2_RESOURCE_TRACE_BYTES) == 100,
	    "the restored totals did not hold");
	TEST_CHECK_STATUS(context, cm2_budget_check(&budget, &error), CM2_OK,
	    &error);

	cm2_budget_restore_total(&budget, CM2_RESOURCE_TRACE_BYTES, 101);
	if (TEST_REQUIRE_STATUS(context, cm2_budget_check(&budget, &error),
	    CM2_ERR_BUDGET, &error))
		TEST_CHECK(context, strcmp(error.message, "trace byte budget "
		    "exceeded: 101 in use, above the limit of 100") == 0,
		    "message \"%s\"", error.message);
	TEST_CHECK(context, cm2_budget_available(&budget,
	    CM2_RESOURCE_MICROCYCLES) == UINT64_MAX - (UINT64_C(1) << 40),
	    "microcycles available");
}

/*
 * Each resource has a key of lowercase letters, digits and hyphens, the
 * keys differ, and they are the ones cm2-emu -M and the snapshot layout
 * text name (design-snapshot.md 5.5).
 */
static void
test_resource_keys(test_context_t *context)
{
	for (int resource = 0; resource < CM2_RESOURCE_COUNT; resource++) {
		const char *key = cm2_resource_key((cm2_resource_t)resource);
		bool lexical = key[0] != '\0';

		for (const char *c = key; *c != '\0'; c++)
			lexical &= (*c >= 'a' && *c <= 'z') ||
			    (*c >= '0' && *c <= '9') || *c == '-';
		TEST_CHECK(context, lexical, "resource %d has the key \"%s\"",
		    resource, key);
		for (int other = 0; other < resource; other++)
			TEST_CHECK(context, strcmp(key, cm2_resource_key(
			    (cm2_resource_t)other)) != 0, "resources %d and %d "
			    "share the key %s", other, resource, key);
	}
	TEST_CHECK(context, strcmp(cm2_resource_key(CM2_RESOURCE_MICROCYCLES),
	    "microcycles") == 0 && strcmp(cm2_resource_key(
	    CM2_RESOURCE_TRACE_BYTES), "trace-bytes") == 0 &&
	    strcmp(cm2_resource_key(CM2_RESOURCE_HOST_MEMORY),
	    "host-memory") == 0, "the keys are not the ones -M names");
}

static const test_case_t cases[] = {
	TEST_CASE(test_charge_up_to_limit),
	TEST_CASE(test_charge_past_limit_changes_nothing),
	TEST_CASE(test_release_restores_availability),
	TEST_CASE(test_huge_amounts_do_not_wrap),
	TEST_CASE(test_microcycle_limit),
	TEST_CASE(test_resource_names),
	TEST_CASE(test_totals_and_levels),
	TEST_CASE(test_restore_total_and_check),
	TEST_CASE(test_resource_keys),
};

int
main(void)
{
	return (test_main("budget", cases, CM2_NITEMS(cases)));
}

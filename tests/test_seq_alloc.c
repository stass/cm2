/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The sequencer's creation when memory runs out. This program defines
 * seq_fifo_create(), seq_ofifo_create() and their destroy functions
 * itself, so the linker takes them from here and leaves
 * seq_fifo_alloc.o, which holds only those four, out of the program: the
 * stand-ins count the rings made, of both kinds, and fail the one a case
 * names. Every failure must return CM2_ERR_NOMEM with nothing charged
 * and, under make check-asan, nothing leaked.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <strings.h>

#include <cm2/budget.h>

#include "core/warning.h"
#include "harness.h"
#include "seq/seq.h"
#include "seq/seq_units.h"

#define CORES		4
#define RINGS_PER_CORE	2	/* the input and the output FIFO */
#define NO_FAILURE	UINT32_MAX

static uint32_t	rings_made;	/* since the case reset it */
static uint32_t	failing_ring = NO_FAILURE;	/* the one that fails */
static uint32_t	rings_live;

seq_fifo_t *
seq_fifo_create(void)
{
	seq_fifo_t *fifo;

	if (rings_made++ == failing_ring)
		return (NULL);
	fifo = calloc(1, seq_fifo_bytes());
	if (fifo == NULL)
		return (NULL);
	seq_fifo_clear(fifo);
	rings_live++;
	return (fifo);
}

void
seq_fifo_destroy(seq_fifo_t *fifo)
{
	if (fifo != NULL)
		rings_live--;
	free(fifo);
}

seq_ofifo_t *
seq_ofifo_create(void)
{
	seq_ofifo_t *ofifo;

	if (rings_made++ == failing_ring)
		return (NULL);
	ofifo = calloc(1, seq_ofifo_bytes());
	if (ofifo == NULL)
		return (NULL);
	seq_ofifo_clear(ofifo);
	rings_live++;
	return (ofifo);
}

void
seq_ofifo_destroy(seq_ofifo_t *ofifo)
{
	if (ofifo != NULL)
		rings_live--;
	free(ofifo);
}

/*
 * Fail each ring creation of a four-core sequencer in turn: the
 * creation returns CM2_ERR_NOMEM naming no machine, releases every ring
 * it made and its charge.
 */
static void
test_create_nomem(test_context_t *context)
{
	cm2_budget_limits_t limits;
	cm2_warning_log_t warnings;
	seq_params_t params;
	cm2_budget_t budget;

	bzero(&params, sizeof(params));
	params.fastpaths = context->fastpaths;
	params.warnings = &warnings;
	params.cores = CORES;
	params.scratch_words = 16384;
	params.clock_hz = 7000000;
	params.layout = CM2_LAYOUT_PRIMARY;
	params.section_chips = 512;
	cm2_warning_log_init(&warnings);
	for (int r = 0; r < CM2_RESOURCE_COUNT; r++)
		limits.limit[r] = CM2_BUDGET_UNLIMITED;

	for (uint32_t ring = 0; ring < CORES * RINGS_PER_CORE; ring++) {
		cm2_error_t error = { 0 };
		seq_t *seq = NULL;

		cm2_budget_init(&budget, &limits);
		rings_made = 0;
		rings_live = 0;
		failing_ring = ring;
		TEST_CHECK_STATUS(context, seq_create(&params, &budget, &seq,
		    &error), CM2_ERR_NOMEM, &error);
		TEST_CHECK(context, seq == NULL && rings_live == 0 &&
		    budget.used[CM2_RESOURCE_HOST_MEMORY] == 0, "ring %u fails: "
		    "%u rings left, %llu bytes charged", (unsigned int)ring,
		    (unsigned int)rings_live, (unsigned long long)
		    budget.used[CM2_RESOURCE_HOST_MEMORY]);
	}

	/* With no failure the stand-ins make every ring. */
	{
		cm2_error_t error = { 0 };
		seq_t *seq = NULL;

		cm2_budget_init(&budget, &limits);
		rings_made = 0;
		rings_live = 0;
		failing_ring = NO_FAILURE;
		if (TEST_REQUIRE_STATUS(context, seq_create(&params, &budget,
		    &seq, &error), CM2_OK, &error)) {
			TEST_CHECK(context, rings_live == CORES * RINGS_PER_CORE,
			    "%u rings", (unsigned int)rings_live);
			seq_destroy(seq, &budget);
		}
		TEST_CHECK(context, rings_live == 0 &&
		    budget.used[CM2_RESOURCE_HOST_MEMORY] == 0,
		    "destruction releases every ring and the charge");
	}
}

static const test_case_t cases[] = {
	TEST_CASE(test_create_nomem),
};

int
main(void)
{
	return (test_main("seq_alloc", cases, CM2_NITEMS(cases)));
}

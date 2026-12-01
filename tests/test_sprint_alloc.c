/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * SPRINT's creation when the host refuses memory. This program defines
 * sprint_alloc() and sprint_free() itself, so the linker takes them from
 * here and leaves sprint_alloc.o, which holds only those two, out of the
 * program: the stand-ins count the part's heap blocks and refuse the one
 * a case names. Every refusal must fail the creation with CM2_ERR_NOMEM,
 * create nothing and leave the budget as it was, here a budget charged
 * before the creation, and leave no block of the part's live; under make
 * check-asan the sanitizer checks that nothing else leaks.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/budget.h>
#include <cm2/testprog.h>

#include "sprint/sprint.h"
#include "sprint/sprint_impl.h"
#include "support/sprint_rig.h"

#include "harness.h"

#define NO_FAILURE	UINT32_MAX
#define PRECHARGE	UINT64_C(12345)	/* the budget's use before creation */
#define MEMORY_BITS	64

static uint32_t	blocks_made;	/* since the case reset it */
static uint32_t	failing_block = NO_FAILURE;	/* the one refused */
static uint32_t	blocks_live;

void *
sprint_alloc(size_t bytes)
{
	void *block;

	if (blocks_made++ == failing_block)
		return (NULL);
	block = calloc(1, bytes);
	if (block != NULL)
		blocks_live++;
	return (block);
}

void
sprint_free(void *block)
{
	if (block != NULL)
		blocks_live--;
	free(block);
}

/* Count blocks from 0, refusing the one numbered failing. */
static void
refuse_block(uint32_t failing)
{
	blocks_made = 0;
	failing_block = failing;
}

/* A budget with no limit that already holds PRECHARGE bytes. */
static bool
precharged_budget(test_context_t *context, cm2_budget_t *budget)
{
	cm2_budget_limits_t limits;
	cm2_error_t error;

	for (int r = 0; r < CM2_RESOURCE_COUNT; r++)
		limits.limit[r] = CM2_BUDGET_UNLIMITED;
	cm2_budget_init(budget, &limits);
	return (TEST_REQUIRE_STATUS(context, cm2_budget_charge(budget,
	    CM2_RESOURCE_HOST_MEMORY, PRECHARGE, &error), CM2_OK, &error));
}

/*
 * The configuration of a 64-processor version-2 machine with FPUs of a
 * type, from a rig's array; false after a failure. The rig's own part is
 * created with no block refused and destroyed before this returns.
 */
static bool
machine_config(test_context_t *context, cm2_fpu_t fpu,
    sprint_config_t *config)
{
	sprint_rig_t rig;
	cm2_error_t error;
	cm2_status_t status;

	refuse_block(NO_FAILURE);
	if (!TEST_REQUIRE_STATUS(context, sprint_rig_open_fpu(&rig, 64,
	    MEMORY_BITS, 1, CM2_SPRINT_VERSION_2, fpu, context->fastpaths,
	    &error), CM2_OK, &error))
		return (false);
	status = sprint_config_of(cm2_array_parameters(rig.machine.array),
	    CM2_SPRINT_VERSION_2, fpu, config, &error);
	sprint_rig_close(&rig);
	return (TEST_REQUIRE_STATUS(context, status, CM2_OK, &error));
}

/*
 * One creation with block `failing` refused: init NULL for
 * sprint_create(), else sprint_create_initialized(). Returns the status
 * and the blocks the creation asked for in *made, and checks that a
 * failure created nothing, and that a failure or the destruction of the
 * part made left the budget and the live blocks as they were.
 */
static cm2_status_t
create_refusing(test_context_t *context, const sprint_config_t *config,
    const sprint_init_t *init, uint32_t failing, uint32_t *made)
{
	cm2_budget_t budget;
	sprint_t *sprint = NULL;
	cm2_error_t error;
	cm2_status_t status;
	uint32_t live_before = blocks_live;

	*made = 0;
	if (!precharged_budget(context, &budget))
		return (CM2_ERR_INTERNAL);
	refuse_block(failing);
	if (init == NULL)
		status = sprint_create(config, &budget, &sprint, &error);
	else
		status = sprint_create_initialized(config, &budget, init,
		    &sprint, &error);
	*made = blocks_made;
	refuse_block(NO_FAILURE);
	TEST_CHECK(context, (status == CM2_OK) == (sprint != NULL),
	    "block %u refused: %s with %s part", (unsigned int)failing,
	    cm2_status_name(status), sprint != NULL ? "a" : "no");
	sprint_destroy(sprint);
	TEST_CHECK(context, cm2_budget_used(&budget,
	    CM2_RESOURCE_HOST_MEMORY) == PRECHARGE, "block %u refused: %"
	    PRIu64 " bytes in use, not the %" PRIu64 " before",
	    (unsigned int)failing, cm2_budget_used(&budget,
	    CM2_RESOURCE_HOST_MEMORY), PRECHARGE);
	TEST_CHECK(context, blocks_live == live_before, "block %u refused: "
	    "%u blocks live, not %u", (unsigned int)failing,
	    (unsigned int)blocks_live, (unsigned int)live_before);
	return (status);
}

/*
 * Refuse each block a creation makes in turn: every refusal is
 * CM2_ERR_NOMEM and leaves nothing, and with the refusal past the last
 * block the creation succeeds. Returns the blocks a creation makes, 0
 * after a failure.
 */
static uint32_t
refuse_each_block(test_context_t *context, const sprint_config_t *config,
    const sprint_init_t *init)
{
	uint32_t blocks, made;

	/* How many blocks a creation makes. */
	if (create_refusing(context, config, init, NO_FAILURE, &blocks) !=
	    CM2_OK) {
		test_fail(context, __FILE__, __LINE__, "the creation fails "
		    "with no block refused");
		return (0);
	}
	for (uint32_t b = 0; b < blocks; b++) {
		cm2_status_t status;

		status = create_refusing(context, config, init, b, &made);
		TEST_CHECK(context, status == CM2_ERR_NOMEM, "block %u of %u "
		    "refused: %s", (unsigned int)b, (unsigned int)blocks,
		    cm2_status_name(status));
	}
	TEST_CHECK(context, create_refusing(context, config, init, blocks,
	    &made) == CM2_OK, "with block %u refused, past the last, the "
	    "creation fails", (unsigned int)blocks);
	return (blocks);
}

/*
 * sprint_create() and sprint_create_initialized() with each of their
 * blocks refused, on a machine without FPUs and on each FPU's: the part,
 * each state array and, for the second, the saved form's buffer, which
 * is the one block the initialized creation makes beyond the plain one.
 * A machine with FPUs makes one block more than one without, the FPU
 * model's node arrays.
 */
static void
test_create_nomem(test_context_t *context)
{
	static const cm2_fpu_t fpus[] = {
		CM2_FPU_NONE, CM2_FPU_WTL3132, CM2_FPU_WTL3164
	};
	sprint_assignment_t assignment;
	sprint_config_t config;
	sprint_init_t init;
	uint32_t plain, initialized, without_fpus = 0;

	bzero(&assignment, sizeof(assignment));
	(void)snprintf(assignment.path, SPRINT_PATH_MAX, "node.status-ptr");
	assignment.indices[0] = 1;
	assignment.value = 7;
	init.assignments = &assignment;
	init.count = 1;

	for (size_t i = 0; i < CM2_NITEMS(fpus); i++) {
		if (!machine_config(context, fpus[i], &config))
			return;
		plain = refuse_each_block(context, &config, NULL);
		initialized = refuse_each_block(context, &config, &init);
		TEST_CHECK(context, plain >= 2 && initialized == plain + 1,
		    "FPU type %d: %u blocks for the part, %u for the "
		    "initialized part", (int)fpus[i], (unsigned int)plain,
		    (unsigned int)initialized);
		if (fpus[i] == CM2_FPU_NONE)
			without_fpus = plain;
		else
			TEST_CHECK(context, plain == without_fpus + 1,
			    "FPU type %d: %u blocks, not one more than the "
			    "%u without FPUs", (int)fpus[i],
			    (unsigned int)plain, (unsigned int)without_fpus);
	}
}

/*
 * The runner with a refused init sprint line and each of SPRINT's blocks
 * refused in turn, on both machines of a differential run: the refused
 * creation's blocks, its form's included, and those of the plain
 * creation that follows the refusal. Every refusal fails the run with
 * CM2_ERR_NOMEM and leaves no block live; with no block refused the run
 * passes with the one refusal reported.
 */
static void
test_fallback_nomem(test_context_t *context)
{
	static const char text[] = "cm2-array-test 1\n"
	    "machine processors 32 memory-bits 64 chip beta "
	    "sprint version-2\n"
	    "init sprint node.config node=0 value=0x1000\n"
	    "expect sprint node.config node=0 value=0\n";
	cm2_testprog_options_t options;
	cm2_testprog_result_t result;
	cm2_testprog_t *program = NULL;
	cm2_error_t error;
	cm2_status_t status;
	uint32_t error_line, blocks;

	if (!TEST_REQUIRE_STATUS(context, cm2_testprog_parse(text,
	    strlen(text), &program, &error_line, &error), CM2_OK, &error))
		return;
	memset(&options, 0, sizeof(options));
	options.fastpaths = context->fastpaths;
	options.fastpath_label = context->fastpath_label;
	options.differential = true;

	refuse_block(NO_FAILURE);
	status = cm2_testprog_run(program, &options, &result, &error);
	blocks = blocks_made;
	if (TEST_REQUIRE_STATUS(context, status, CM2_OK, &error))
		TEST_CHECK(context, result.failures == 1, "%u failures with "
		    "the init line refused", result.failures);
	/*
	 * Each machine makes the refused creation's blocks (the part, its
	 * arrays and the form) and the plain creation's (one fewer).
	 */
	TEST_CHECK(context, blocks >= 6 && blocks % 2 == 0, "%u blocks for "
	    "two machines", (unsigned int)blocks);

	for (uint32_t b = 0; b < blocks; b++) {
		refuse_block(b);
		status = cm2_testprog_run(program, &options, &result, &error);
		refuse_block(NO_FAILURE);
		TEST_CHECK(context, status == CM2_ERR_NOMEM, "block %u of %u "
		    "refused: %s", (unsigned int)b, (unsigned int)blocks,
		    cm2_status_name(status));
		TEST_CHECK(context, blocks_live == 0, "block %u refused: %u "
		    "blocks live", (unsigned int)b, (unsigned int)blocks_live);
	}
	cm2_testprog_free(program);
}

static const test_case_t cases[] = {
	TEST_CASE(test_create_nomem),
	TEST_CASE(test_fallback_nomem),
};

int
main(void)
{
	return (test_main("sprint_alloc", cases, CM2_NITEMS(cases)));
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Words for the FPU tests, issued through a SPRINT rig and checked
 * through the harness (fpu_steps.h).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include <cm2/error.h>

#include "support/fpu_steps.h"

bool
run_steps(test_context_t *context, sprint_rig_t *rig, const fpu_step_t *steps,
    size_t count)
{
	for (size_t i = 0; i < count; i++) {
		const fpu_step_t *step = &steps[i];

		if (!TEST_REQUIRE(context, step->words > 0,
		    "step %zu issues no word", i))
			return (false);
		for (uint32_t w = 0; w < step->words; w++) {
			cm2_error_t error;
			cm2_status_t status;

			cm2_error_clear(&error);
			status = sprint_rig_fpu_word(rig, step->op, step->instr,
			    step->ld_stat, step->dynamic, step->fp, &error);
			if (!TEST_REQUIRE(context, status == CM2_OK,
			    "step %zu, word %u of %u (SPRINT-OP %u, INSTR "
			    "0x%04x, fp 0x%06x): %s: %s; stopped by %s", i,
			    w + 1, step->words, step->op, step->instr, step->fp,
			    cm2_status_name(status), error.message,
			    sprint_rig_stop(rig)))
				return (false);
		}
	}
	return (true);
}

bool
fword(test_context_t *context, sprint_rig_t *rig, uint32_t op,
    uint32_t instr, bool ld_stat, bool dynamic, uint32_t fp)
{
	const fpu_step_t steps[] = {
		{ op, instr, ld_stat, dynamic, fp, 1 },
	};

	return (RUN_STEPS(context, rig, steps));
}

bool
fstatic(test_context_t *context, sprint_rig_t *rig, uint32_t fp)
{
	const fpu_step_t steps[] = { STEP_STATIC(fp) };

	return (RUN_STEPS(context, rig, steps));
}

bool
fdynamic(test_context_t *context, sprint_rig_t *rig, uint32_t fp)
{
	const fpu_step_t steps[] = { STEP_DYNAMIC(fp) };

	return (RUN_STEPS(context, rig, steps));
}

bool
fdynamic_read(test_context_t *context, sprint_rig_t *rig, uint32_t fp)
{
	const fpu_step_t steps[] = { STEP_DYNAMIC_READ(fp) };

	return (RUN_STEPS(context, rig, steps));
}

bool
sop(test_context_t *context, sprint_rig_t *rig, uint32_t instr)
{
	const fpu_step_t steps[] = { STEP_SOP(instr) };

	return (RUN_STEPS(context, rig, steps));
}

bool
idle(test_context_t *context, sprint_rig_t *rig, uint32_t words)
{
	const fpu_step_t steps[] = { STEP_IDLE(words) };

	/* No idle word is no step, which run_steps() would refuse. */
	if (words == 0)
		return (true);
	return (RUN_STEPS(context, rig, steps));
}

bool
load_bypass(test_context_t *context, sprint_rig_t *rig, uint32_t value)
{
	const fpu_step_t steps[] = { STEP_LOAD_BYPASS(value) };

	return (RUN_STEPS(context, rig, steps));
}

sprint_node_t
node_of(test_context_t *context, sprint_rig_t *rig, uint32_t n)
{
	sprint_node_t node;

	bzero(&node, sizeof(node));
	if (!TEST_REQUIRE(context, sprint_rig_node(rig, n, &node),
	    "node %u is unreadable", n))
		bzero(&node, sizeof(node));
	return (node);
}

void
check_no_stop(test_context_t *context, sprint_rig_t *rig)
{
	TEST_CHECK(context, strcmp(sprint_rig_stop(rig), "none") == 0,
	    "the run stopped: %s at %s", sprint_rig_stop(rig),
	    sprint_rig_stop_action(rig));
}

bool
w32_load_register(test_context_t *context, sprint_rig_t *rig, uint32_t r,
    uint32_t value)
{
	const fpu_step_t steps[] = { STEP_W32_LOAD_REGISTER(r, value) };

	return (RUN_STEPS(context, rig, steps));
}

bool
w32_fmode(test_context_t *context, sprint_rig_t *rig, uint32_t mode)
{
	const fpu_step_t steps[] = { STEP_W32_FMODE(mode) };

	return (RUN_STEPS(context, rig, steps));
}

bool
w64_status_load(test_context_t *context, sprint_rig_t *rig, uint32_t n,
    uint8_t byte)
{
	const fpu_step_t steps[] = { STEP_W64_STATUS_LOAD(n, byte) };

	return (RUN_STEPS(context, rig, steps));
}

bool
w64_cold_boot(test_context_t *context, sprint_rig_t *rig)
{
	const fpu_step_t steps[] = { STEP_W64_COLD_BOOT };

	return (RUN_STEPS(context, rig, steps));
}

bool
w64_load_high(test_context_t *context, sprint_rig_t *rig, uint32_t r,
    uint32_t value)
{
	const fpu_step_t steps[] = { STEP_W64_LOAD_HIGH(r, value) };

	return (RUN_STEPS(context, rig, steps));
}

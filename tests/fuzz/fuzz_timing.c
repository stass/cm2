/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Fuzz target for the cost model: restored timing states and stamps,
 * which come from outside, and every operation on the state.
 *
 * The input format and its decoder are in fuzz_timing_input.h. Each
 * command runs on a 7 MHz machine of version 1:
 * - restore hands the saved bytes to cm2_timing_restore() unchanged, so
 *   flag bytes other than 0 and 1 reach it; a refused restore must leave
 *   the state as it was, and an accepted one must save back to the same
 *   bytes;
 * - period steps the period once, so the pending records are its last,
 *   then runs the period advance against stepping slot by slot, which
 *   stops before the max tick as the advance does, and the two must
 *   agree;
 * - slot, idle and reset run once; conversions run all three
 *   conversions on any value and clock.
 * After every command a waiting request must have had one to arrive,
 * and the sections the machine lacks must hold the reset word. A
 * divergence or a broken property aborts. An input runs at most 64
 * period commands.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/error.h>
#include <cm2/timing.h>

#include "core/schema.h"
#include "core/timing_impl.h"
#include "core/timing_state_gen.h"
#include "fuzz.h"
#include "fuzz/fuzz_timing_input.h"

#define FUZZ_PERIOD_COMMANDS	64
#define FUZZ_CLOCK_HZ		7000000u

static void
fail(const char *what)
{
	fprintf(stderr, "fuzz_timing: %s\n", what);
	abort();
}

/*
 * The relations every operation keeps, which restore also checks: a
 * request waits only once one has arrived, at tick I, and the records of
 * sections the machine lacks stay the reset word's. Restore's bound on
 * the next start is not one of them: a machine's runs stop before a
 * stamp's first tick, but the commands run slots past the bound.
 */
static void
check_invariant(const cm2_timing_profile_t *profile,
    const cm2_timing_state_t *state)
{
	cm2_timing_record_t reset_word;

	if (state->refresh_pending &&
	    state->next_start_tick < profile->refresh_interval_ticks)
		fail("a request waits before the first arrives");
	cm2_timing_record_reset(&reset_word, NULL,
	    CM2_TIMING_RECORD_RESET_POWER_UP);
	for (uint32_t s = state->sections; s < CM2_ARRAY_MAX_SECTIONS; s++) {
		if (cm2_timing_record_differs(&state->pending[s], &reset_word,
		    NULL, CM2_SCHEMA_COMPARED, NULL))
			fail("a section the machine lacks holds a record "
			    "other than the reset word's");
	}
}

static bool
same_state(const cm2_timing_state_t *a, const cm2_timing_state_t *b)
{
	return (!cm2_timing_state_differs(a, b, NULL, CM2_SCHEMA_COMPARED,
	    NULL));
}

static void
add_events(cm2_timing_events_t *total, const cm2_timing_events_t *more)
{
	total->slots += more->slots;
	total->ls_edges += more->ls_edges;
	total->refreshes += more->refreshes;
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
		total->page_faults[s] += more->page_faults[s];
}

static void
restore_command(const timing_command_t *command,
    const cm2_timing_profile_t *profile, cm2_timing_state_t *state)
{
	uint8_t resaved[CM2_TIMING_STATE_BYTES];
	cm2_timing_state_t before = *state;

	if (cm2_timing_restore(profile, FUZZ_CLOCK_HZ, state, command->saved,
	    sizeof(command->saved), NULL) != CM2_OK) {
		if (!same_state(state, &before))
			fail("a refused restore changed the state");
		return;
	}
	cm2_timing_save(state, resaved);
	if (bcmp(resaved, command->saved, sizeof(resaved)) != 0)
		fail("an accepted state does not save back to its bytes");
}

/* The period advance against stepping each slot. */
static void
period_command(const timing_command_t *command,
    const cm2_timing_profile_t *profile, cm2_timing_state_t *state)
{
	cm2_timing_events_t advanced_events, stepped_events;
	cm2_timing_state_t stepped;
	cm2_timing_slot_t slot;
	uint64_t limit_tick, stepped_limit_tick, advanced, applied = 0;

	for (uint32_t j = 0; j < command->p; j++)
		cm2_timing_slot(profile, state, command->mask,
		    command->records[j], &slot);
	limit_tick = command->offset == 0 ? UINT64_MAX :
	    state->next_start_tick + command->offset;

	stepped = *state;
	advanced = cm2_timing_advance_periods(profile, FUZZ_CLOCK_HZ, state,
	    command->mask, command->records, command->p, command->count,
	    limit_tick, &advanced_events);

	stepped_limit_tick = cm2_timing_max_tick(FUZZ_CLOCK_HZ);
	if (limit_tick < stepped_limit_tick)
		stepped_limit_tick = limit_tick;

	bzero(&stepped_events, sizeof(stepped_events));
	while (applied < command->count) {
		cm2_timing_events_t period_events;
		cm2_timing_state_t copy = stepped;

		bzero(&period_events, sizeof(period_events));
		for (uint32_t j = 0; j < command->p; j++) {
			cm2_timing_slot(profile, &copy, command->mask,
			    command->records[j], &slot);
			add_events(&period_events, &slot.events);
		}
		if (slot.start_tick >= stepped_limit_tick)
			break;
		stepped = copy;
		add_events(&stepped_events, &period_events);
		applied++;
	}

	if (advanced != applied || !same_state(state, &stepped) ||
	    bcmp(&advanced_events, &stepped_events,
	    sizeof(advanced_events)) != 0)
		fail("the period advance differs from stepping");
}

static void
conversion_command(const timing_command_t *command)
{
	uint64_t ns_ceil, ns_after, tick;
	cm2_status_t ceil_status, after_status;

	ceil_status = cm2_time_ns_ceil(command->value, command->clock_hz,
	    &ns_ceil, NULL);
	after_status = cm2_time_ns_after(command->value, command->clock_hz,
	    &ns_after, NULL);
	(void)cm2_time_tick_ceil(command->value, command->clock_hz, &tick,
	    NULL);
	if (ceil_status == CM2_OK && after_status == CM2_OK &&
	    ns_after != ns_ceil && ns_after != ns_ceil + 1)
		fail("ns_after is not ns_ceil or one more");
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const cm2_timing_profile_t *profile;
	timing_input_t input = { data, size };
	timing_command_t command;
	cm2_timing_state_t state;
	cm2_timing_slot_t slot;
	uint32_t sections, period_commands = 0;

	sections = timing_input_sections(&input);
	if (cm2_timing_init(&state, CM2_COST_MODEL_VERSION, FUZZ_CLOCK_HZ,
	    sections, &profile, NULL) != CM2_OK)
		fail("init refused version 1 at 7 MHz");

	while (timing_input_command(&input, sections, &command)) {
		switch (command.kind) {
		case TIMING_COMMAND_RESTORE:
			restore_command(&command, profile, &state);
			break;
		case TIMING_COMMAND_SLOT:
			cm2_timing_slot(profile, &state, command.mask,
			    command.records[0], &slot);
			break;
		case TIMING_COMMAND_PERIOD:
			if (++period_commands > FUZZ_PERIOD_COMMANDS)
				return (0);
			period_command(&command, profile, &state);
			break;
		case TIMING_COMMAND_IDLE:
			cm2_timing_idle_until(profile, &state,
			    state.next_start_tick + command.offset);
			break;
		case TIMING_COMMAND_RESET:
			cm2_timing_reset_pending(&state, command.mask);
			break;
		case TIMING_COMMAND_CONVERSION:
			conversion_command(&command);
			break;
		}
		check_invariant(profile, &state);
	}
	return (0);
}

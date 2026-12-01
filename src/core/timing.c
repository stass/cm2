/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The cost model: the profile of each cost-model version, the slot
 * function, the period advance, halted time, the three time conversions,
 * and the FEBI's and front end's timing parameters. The state's save,
 * digest, restore, resets and comparisons are the functions state-gen
 * writes from src/core/timing.schema; this file defines their hooks, the
 * checks of the next start and of each pending record and the relation of
 * a waiting refresh request, and calls them.
 *
 * Source tags are the manual's: SEQSCH is the 1987 sequencer schematics,
 * cited by sheet; IMP is the IMP reference manual, version 5.2; uwdefs is
 * the microword definitions of the 1991 assembler (ARC611
 * cm-optional/uc-assembler/beta/f6101/rev-4-uwdefs-ram). Where no source
 * settles a rule, the comment says it is a labelled reading of the
 * version: the version names it, and changing it makes a new version.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/error.h>
#include <cm2/timing.h>

#include "core/digest.h"
#include "core/internal.h"
#include "core/schema.h"
#include "core/timing_impl.h"
#include "core/timing_state_gen.h"

/*
 * A tick lasts 10^9 / (4 F) ns at a CM clock of F Hz, which is this
 * numerator over F: four ticks per CM clock period [manual 9.1; SEQSCH
 * sheet 20, which has no divider between the two clocks].
 */
#define NS_PER_TICK_TIMES_HZ	UINT64_C(250000000)

/*
 * The lowest clock whose max tick leaves no room for a slot past it below
 * 2^64: at 500 MHz, ceil((2^63 - 1) * F / 250,000,000) is 2^64 - 2.
 */
#define MAX_TICK_CLOCK_LIMIT_HZ	UINT32_C(500000000)

/* The Nexus's clock-select field is two bits wide [manual 3.3, 9.1]. */
#define CLOCK_SELECT_CODES	4

/* The FEBI's HBUS limit code is CSR bits 3:0 [manual 10.2]. */
#define HBUS_LIMIT_CODES	16

/*
 * One cost-model version: its profile and the CM clocks it supports. A
 * configuration naming another clock is refused when the machine is
 * created, since the tick rate is part of the machine's identity.
 */
typedef struct timing_version {
	const cm2_timing_profile_t	*profile;
	const uint32_t			*clocks_hz;
	size_t				 clock_count;
} timing_version_t;

/*
 * What the pending records of the sections a slot clocks ask of it. The
 * slot lasts as long as the longest of their cycles, each raised to the
 * page-fault length when its word opened a DRAM row; it ends on an LS
 * edge when any of them synchronizes; a refresh may follow it only when
 * every one of them allows it.
 */
typedef struct slot_demand {
	uint32_t	length_ticks;
	uint8_t		faulting;	/* bit s: section s opened a row */
	bool		synchronize;
	bool		refresh_allowed;
} slot_demand_t;

/*
 * A period's lengths while no refresh is served. Each slot then ends at
 * its start plus its length, raised to the next LS edge when its demand
 * synchronizes, so a period's lengths depend only on the phase of its
 * start, the start modulo 4: a whole period that starts at phase f lasts
 * length_ticks[f], and its last slot starts last_start_ticks[f] after the
 * period's start.
 *
 * Every period after the first has the steady lengths. A period with no
 * synchronized slot has the same lengths from every phase, and one with
 * a synchronized slot ends at the same phase whatever phase it started
 * at, since that slot ends on an LS edge whatever its start, so every
 * later period starts at that phase. build_period_table() checks this.
 *
 * allows_refresh says whether any slot of the period lets a refresh
 * follow it.
 */
typedef struct period_table {
	uint64_t	length_ticks[CM2_TICKS_PER_LS_PERIOD];
	uint64_t	last_start_ticks[CM2_TICKS_PER_LS_PERIOD];
	uint64_t	steady_length_ticks;
	uint64_t	steady_last_start_ticks;
	uint64_t	page_faults[CM2_ARRAY_MAX_SECTIONS];	/* per period */
	uint32_t	slots;
	bool		allows_refresh;
} period_table_t;

/*
 * The caller's buffer of CM2_TIMING_STATE_BYTES that cm2_timing_save()
 * fills, through saved_form_sink(), and how many bytes the encoder has
 * written into it so far.
 */
typedef struct saved_form {
	uint8_t	*bytes;
	size_t	 length;
} saved_form_t;

static void	apply_jump(cm2_timing_state_t *state,
		    const period_table_t *table, uint64_t jumped,
		    uint64_t end_tick, cm2_timing_events_t *events);
static void	build_period_table(const cm2_timing_profile_t *profile,
		    uint8_t clocked,
		    const cm2_timing_record_t (*period)[CM2_ARRAY_MAX_SECTIONS],
		    uint32_t p, period_table_t *table);
static void	check_clocked(const cm2_timing_state_t *state, uint8_t clocked,
		    const char *operation);
static void	check_period_pending(const cm2_timing_state_t *state,
		    uint8_t clocked,
		    const cm2_timing_record_t (*period)[CM2_ARRAY_MAX_SECTIONS],
		    uint32_t p);
static slot_demand_t	clocked_demand(const cm2_timing_profile_t *profile,
			    const cm2_timing_record_t
			    records[CM2_ARRAY_MAX_SECTIONS], uint8_t clocked);
static uint64_t	count_add(uint64_t a, uint64_t b);
static uint64_t	count_mul(uint64_t a, uint64_t b);
static void	digest_sink(void *self, const uint8_t *bytes, size_t length);
static void	events_add(cm2_timing_events_t *total,
		    const cm2_timing_events_t *more);
static const timing_version_t	*find_version(uint32_t version);
static uint64_t	frontend_reach_ns(const cm2_timing_profile_t *profile);
static bool	jump_end_bound(const cm2_timing_profile_t *profile,
		    const cm2_timing_state_t *state,
		    const period_table_t *table, uint64_t *end_bound_tick);
static uint64_t	longest_slot_ticks(const cm2_timing_profile_t *profile);
static uint64_t	ls_edge_at_or_after(uint64_t tick);
static uint64_t	ls_edges_between(uint64_t start_tick, uint64_t end_tick);
static uint64_t	next_request_after(const cm2_timing_profile_t *profile,
		    uint64_t tick);
static uint64_t	periods_before(const period_table_t *table,
		    uint64_t start_tick, uint64_t end_bound_tick,
		    uint64_t limit_tick, uint64_t bound, uint64_t *end_tick);
static bool	records_differ(const cm2_timing_record_t *a,
		    const cm2_timing_record_t *b);
static uint32_t	record_cycle_ticks(const cm2_timing_profile_t *profile,
		    const cm2_timing_record_t *record);
static bool	request_arrived(const cm2_timing_profile_t *profile,
		    uint64_t after_tick, uint64_t by_tick);
static bool	is_reset_word(const cm2_timing_record_t *record);
static void	saved_form_sink(void *self, const uint8_t *bytes,
		    size_t length);
static uint64_t	slot_end(uint64_t start_tick, const slot_demand_t *demand);
static bool	step_period(const cm2_timing_profile_t *profile,
		    cm2_timing_state_t *state, uint8_t clocked,
		    const cm2_timing_record_t (*period)[CM2_ARRAY_MAX_SECTIONS],
		    uint32_t p, uint64_t limit_tick,
		    cm2_timing_events_t *events);
static uint64_t	terms_below(uint64_t first, uint64_t step, uint64_t bound);
static cm2_status_t	tick_to_ns(uint64_t tick, uint32_t clock_hz,
			    uint64_t *ns_ceil, bool *whole, cm2_error_t *error);
static uint64_t	tick_add(uint64_t tick, uint64_t ticks);

/*
 * Version 1, cm2-cost-1. Every number is a labelled reading or choice of
 * the version; none is a measurement of a machine.
 */
static const cm2_timing_profile_t profile_cost_1 = {
	.version = 1,
	.name = "cm2-cost-1",
	/*
	 * Ticks per CLK-CNTL code, the microword documentation's table;
	 * codes 1, 2, 3, 6, 9 and 11 are undefined [uwdefs CLK CNTL]. The
	 * sources conflict (IMP p. 19 gives 4 to 13 ticks) and the clock
	 * state machine's program that decides the counts is not drawn
	 * [SEQSCH sheet 20]: a labelled reading. The microword field table
	 * holds the same counts, and a test keeps the two equal.
	 */
	.clk_ticks = {
		[0] = 4, [4] = 6, [5] = 5, [7] = 7, [8] = 8,
		[10] = 12, [12] = 10, [13] = 9, [14] = 14, [15] = 11,
	},
	/*
	 * A read on another DRAM page takes 8 ticks [IMP p. 19]. Labelled
	 * reading: the stretch is a least length, not an increment, the
	 * reading under which the manual's 23 ticks per bit of a two-page
	 * add hold [manual 9.1].
	 */
	.page_fault_ticks = 8,
	/*
	 * A refresh costs 4 or 8 ticks and refresh takes 3.5% of time on a
	 * rev 3 Nexus [IMP p. 19]; no source gives the interval. TMC's 1991
	 * clock test admits only 8 to 12 ticks per refresh, an inference
	 * [research survey 33, finding 11]. Labelled choice: 8 ticks, the
	 * only one of IMP's two costs the test admits, every 224 ticks, so
	 * that W / I is 3.57%, within a tenth of a point of IMP's 3.5%.
	 */
	.refresh_ticks = 8,
	.refresh_interval_ticks = 224,
	/* Labelled choice: a yield every 1 ms of modeled time. */
	.fe_quantum_ns = 1000000,
	/*
	 * Labelled choice: CSR code c gives an HBUS limit of (c + 1) * 12.8
	 * us, so the largest code equals the 600MP's 204.8 us bus timer. No
	 * source gives the unit [manual 10.2].
	 */
	.hbus_limit_step_ns = 12800,
	/*
	 * Labelled choice: an EEPROM byte commits 1 ms after its stamp. The
	 * only program that writes the EEPROM waits for not-busy, so any
	 * finite time serves it.
	 */
	.eeprom_write_ns = 1000000,
};

/* Version 1 supports the CM-2's 7 MHz clock [manual 9.1; RN611 p. 12]. */
static const uint32_t clocks_cost_1[] = { 7000000 };

static const timing_version_t timing_versions[] = {
	{ &profile_cost_1, clocks_cost_1, CM2_NITEMS(clocks_cost_1) },
};

/*
 * The CM clock each clock-select code chooses on a CM-2, or 0 for one no
 * version supports. Code 0 is the 7 MHz crystal, to which the rev 3 Nexus
 * software maps both the 4 MHz and the 7 MHz setting [manual 9.1]. The
 * other codes choose the 8 and 8.5 MHz crystals, in an order the manual
 * does not give, and the external clock [manual 9.1].
 */
static const uint32_t clock_select_hz[CLOCK_SELECT_CODES] = {
	7000000, 0, 0, 0
};

cm2_status_t
cm2_timing_init(cm2_timing_state_t *state, uint32_t version,
    uint32_t clock_hz, uint32_t sections,
    const cm2_timing_profile_t **profilep, cm2_error_t *error)
{
	const timing_version_t *entry;
	cm2_timing_context_t context;
	uint64_t tick_ns_ceil;
	bool clock_supported = false;

	entry = find_version(version);
	if (entry == NULL)
		return (cm2_error_set(error, CM2_ERR_UNSUPPORTED,
		    "cost model version %" PRIu32 " is not in this build",
		    version));
	for (size_t c = 0; c < entry->clock_count; c++) {
		if (entry->clocks_hz[c] == clock_hz)
			clock_supported = true;
	}
	if (!clock_supported)
		return (cm2_error_set(error, CM2_ERR_UNSUPPORTED,
		    "clock-hz %" PRIu32 " is not supported by cost model %s",
		    clock_hz, entry->profile->name));
	/*
	 * The FEBI applies a posted write at its stamp without planning an
	 * HBUS expiry. That is exact only while every waiting limit is at
	 * least one tick long, so that H's first tick always follows the
	 * stamp's and no expiry can come first. A profile and clock that
	 * break it are this build's bug. A whole number of nanoseconds
	 * lasts at least a tick of 250,000,000 / F ns exactly when it
	 * reaches the tick's length rounded up.
	 */
	tick_ns_ceil = (NS_PER_TICK_TIMES_HZ + clock_hz - 1) / clock_hz;
	for (uint32_t code = 0; code < HBUS_LIMIT_CODES; code++) {
		for (int asynchronous = 0; asynchronous <= 1; asynchronous++) {
			uint64_t limit_ns = cm2_timing_hbus_limit_ns(
			    entry->profile, code, asynchronous != 0);

			if (limit_ns < tick_ns_ceil)
				cm2_fatal("cost model %s: HBUS waiting limit "
				    "%" PRIu64 " ns is shorter than a tick at "
				    "%" PRIu32 " Hz", entry->profile->name,
				    limit_ns, clock_hz);
		}
	}
	if (sections != 1 && sections != 2 && sections != 4)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "a machine has 1, 2 or 4 sections, not %" PRIu32,
		    sections));

	/*
	 * Construction: the parameter from the configuration, then the
	 * power-up reset of every other field.
	 */
	context.profile = entry->profile;
	context.clock_hz = clock_hz;
	state->sections = sections;
	cm2_timing_state_reset(state, &context,
	    CM2_TIMING_STATE_RESET_POWER_UP);
	*profilep = entry->profile;
	return (CM2_OK);
}

const cm2_timing_profile_t *
cm2_timing_profile_lookup(uint32_t version)
{
	const timing_version_t *entry = find_version(version);

	return (entry != NULL ? entry->profile : NULL);
}

const cm2_timing_profile_t *
cm2_timing_profile_at(size_t index)
{
	if (index >= CM2_NITEMS(timing_versions))
		return (NULL);
	return (timing_versions[index].profile);
}

cm2_status_t
cm2_cost_model_frontend(uint32_t version, cm2_frontend_timing_t *out,
    cm2_error_t *error)
{
	const timing_version_t *entry = find_version(version);

	if (entry == NULL)
		return (cm2_error_set(error, CM2_ERR_UNSUPPORTED,
		    "cost model version %" PRIu32 " is not in this build",
		    version));
	out->quantum_ns = entry->profile->fe_quantum_ns;
	out->reach_ns = frontend_reach_ns(entry->profile);
	return (CM2_OK);
}

/*
 * The reach: the longest time the FEBI adds to a stamp, the larger of
 * the longest HBUS waiting limit, over every code in both modes, and the
 * EEPROM write time. It is computed through the functions that give
 * those durations, so it cannot disagree with them.
 */
static uint64_t
frontend_reach_ns(const cm2_timing_profile_t *profile)
{
	uint64_t reach_ns = cm2_timing_eeprom_write_ns(profile);

	for (uint32_t code = 0; code < HBUS_LIMIT_CODES; code++) {
		for (int asynchronous = 0; asynchronous <= 1; asynchronous++) {
			uint64_t limit_ns = cm2_timing_hbus_limit_ns(profile,
			    code, asynchronous != 0);

			if (limit_ns > reach_ns)
				reach_ns = limit_ns;
		}
	}
	return (reach_ns);
}

static const timing_version_t *
find_version(uint32_t version)
{
	for (size_t v = 0; v < CM2_NITEMS(timing_versions); v++) {
		if (timing_versions[v].profile->version == version)
			return (&timing_versions[v]);
	}
	return (NULL);
}

/*
 * Time one slot:
 *
 * 1. its length, from the clocked sections' pending records (the records
 *    of the words those sections issued last);
 * 2. its end, raised to an LS edge when a record synchronizes;
 * 3. the refresh requests that arrived after its start and by that end,
 *    which merge into one waiting request;
 * 4. a refresh after it, when a request waits and every clocked record
 *    allows refresh; a request that arrives during the refresh waits for
 *    a later slot;
 * 5. its events, and the issued words' records as the clocked sections'
 *    pending records.
 */
void
cm2_timing_slot(const cm2_timing_profile_t *profile, cm2_timing_state_t *state,
    uint8_t clocked, const cm2_timing_record_t records[CM2_ARRAY_MAX_SECTIONS],
    cm2_timing_slot_t *slot)
{
	slot_demand_t demand;
	uint64_t start_tick, end_tick, refresh_start_tick;
	bool refreshed = false;

	check_clocked(state, clocked, "cm2_timing_slot");
	demand = clocked_demand(profile, state->pending, clocked);
	start_tick = state->next_start_tick;
	end_tick = slot_end(start_tick, &demand);

	if (request_arrived(profile, start_tick, end_tick))
		state->refresh_pending = true;
	if (demand.refresh_allowed && state->refresh_pending) {
		refresh_start_tick = end_tick;
		end_tick = tick_add(end_tick, profile->refresh_ticks);
		state->refresh_pending = request_arrived(profile,
		    refresh_start_tick, end_tick);
		refreshed = true;
	}

	slot->start_tick = start_tick;
	slot->end_tick = end_tick;
	slot->events.slots = 1;
	slot->events.ls_edges = ls_edges_between(start_tick, end_tick);
	slot->events.refreshes = refreshed ? 1 : 0;
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
		slot->events.page_faults[s] = (demand.faulting >> s) & 1u;

	state->next_start_tick = end_tick;
	for (uint32_t s = 0; (clocked >> s) != 0; s++) {
		if ((clocked & (1u << s)) != 0)
			state->pending[s] = records[s];
	}
}

static slot_demand_t
clocked_demand(const cm2_timing_profile_t *profile,
    const cm2_timing_record_t records[CM2_ARRAY_MAX_SECTIONS], uint8_t clocked)
{
	slot_demand_t demand = {
		.length_ticks = 0,
		.faulting = 0,
		.synchronize = false,
		.refresh_allowed = true,
	};

	/* The loop stops after the highest clocked section. */
	for (uint32_t s = 0; (clocked >> s) != 0; s++) {
		const cm2_timing_record_t *record = &records[s];
		uint32_t cycle_ticks;

		if ((clocked & (1u << s)) == 0)
			continue;
		cycle_ticks = record_cycle_ticks(profile, record);
		if (record->new_page) {
			demand.faulting |= (uint8_t)(1u << s);
			if (cycle_ticks < profile->page_fault_ticks)
				cycle_ticks = profile->page_fault_ticks;
		}
		if (cycle_ticks > demand.length_ticks)
			demand.length_ticks = cycle_ticks;
		if (record->sync_cntl)
			demand.synchronize = true;
		if (record->ref_cntl)
			demand.refresh_allowed = false;
	}
	return (demand);
}

/*
 * A record's cycle length. Formation keeps clk_cntl within its 4 bits and
 * a word with an undefined code never executes, so a code without a
 * length here is a bug in cm2; restore refuses one.
 */
static uint32_t
record_cycle_ticks(const cm2_timing_profile_t *profile,
    const cm2_timing_record_t *record)
{
	if (record->clk_cntl >= CM2_TIMING_CLK_CODES ||
	    profile->clk_ticks[record->clk_cntl] == 0)
		cm2_fatal("a slot is timed by CLK-CNTL code %u, which is "
		    "undefined", (unsigned int)record->clk_cntl);
	return (profile->clk_ticks[record->clk_cntl]);
}

/*
 * Labelled reading: a synchronized slot ends on the first LS edge at or
 * after its unsynchronized end, the edges being the tick multiples of 4
 * from the machine's origin. The board ORs the registered SYNC-CNTL bit
 * with the Nexus's low-speed clock [SEQSCH sheet 20], but how the clock
 * state machine's program uses it is not drawn.
 */
static uint64_t
slot_end(uint64_t start_tick, const slot_demand_t *demand)
{
	uint64_t end_tick = tick_add(start_tick, demand->length_ticks);

	if (demand->synchronize)
		end_tick = ls_edge_at_or_after(end_tick);
	return (end_tick);
}

/*
 * Whether a refresh request arrived in (after_tick, by_tick]: requests
 * arrive at the multiples of I, and one lies in that interval exactly
 * when the two ends fall in different intervals of I. Labelled reading:
 * one latch holds an arrived request until it is served, so however many
 * arrive, one request waits.
 */
static bool
request_arrived(const cm2_timing_profile_t *profile, uint64_t after_tick,
    uint64_t by_tick)
{
	uint64_t interval = profile->refresh_interval_ticks;

	return (after_tick / interval != by_tick / interval);
}

/* The first refresh request after tick. */
static uint64_t
next_request_after(const cm2_timing_profile_t *profile, uint64_t tick)
{
	uint64_t interval = profile->refresh_interval_ticks;

	return (tick_add(tick / interval * interval, interval));
}

static uint64_t
ls_edge_at_or_after(uint64_t tick)
{
	uint64_t past_edge = tick % CM2_TICKS_PER_LS_PERIOD;

	if (past_edge == 0)
		return (tick);
	return (tick_add(tick, CM2_TICKS_PER_LS_PERIOD - past_edge));
}

/* The LS edges e with start_tick < e <= end_tick. */
static uint64_t
ls_edges_between(uint64_t start_tick, uint64_t end_tick)
{
	return (end_tick / CM2_TICKS_PER_LS_PERIOD -
	    start_tick / CM2_TICKS_PER_LS_PERIOD);
}

/*
 * Apply whole periods by arithmetic where no refresh can be served and
 * step the rest with the slot function, so that the result equals
 * stepping every slot.
 *
 * A period's length depends only on its starting phase as long as no
 * refresh is served in it, so periods_before() jumps over every period
 * up to the bound jump_end_bound() sets. Every other period, one that
 * starts with a request waiting and could serve it, or one that reaches
 * the jump's bound, is stepped slot by slot by step_period(), and kept
 * only when its last slot began before the run's limit.
 *
 * The run's limit is limit_tick or the max tick, whichever is earlier.
 * Each jump while no request waits covers at most one refresh interval,
 * so each refresh request served costs at least one stepped period, p
 * slot calls, and at most one jump and two stepped periods: callers
 * bound the interval covered with limit_tick, since the max tick alone
 * leaves about 1.2 * 10^15 requests at 7 MHz. A period that never allows
 * refresh costs at most two jumps and two stepped periods whatever the
 * limit: a jump to the next request, the stepped period that receives
 * it, a jump with the request waiting, and a stepped period that the
 * limit refuses when the limit ends the run.
 */
uint64_t
cm2_timing_advance_periods(const cm2_timing_profile_t *profile,
    uint32_t clock_hz, cm2_timing_state_t *state, uint8_t clocked,
    const cm2_timing_record_t (*period)[CM2_ARRAY_MAX_SECTIONS], uint32_t p,
    uint64_t max_periods, uint64_t limit_tick, cm2_timing_events_t *events)
{
	period_table_t table;
	uint64_t done = 0, max_tick, run_limit_tick;

	check_clocked(state, clocked, "cm2_timing_advance_periods");
	if (p < 1 || p > CM2_ARRAY_PERIOD_MAX)
		cm2_fatal("a period of %" PRIu32 " slots is outside 1 to %d", p,
		    CM2_ARRAY_PERIOD_MAX);
	check_period_pending(state, clocked, period, p);
	build_period_table(profile, clocked, period, p, &table);
	bzero(events, sizeof(*events));

	max_tick = cm2_timing_max_tick(clock_hz);
	run_limit_tick = limit_tick < max_tick ? limit_tick : max_tick;

	while (done < max_periods) {
		uint64_t jumped, end_bound_tick, end_tick;

		if (jump_end_bound(profile, state, &table, &end_bound_tick)) {
			jumped = periods_before(&table, state->next_start_tick,
			    end_bound_tick, run_limit_tick, max_periods - done,
			    &end_tick);
			if (jumped > 0) {
				apply_jump(state, &table, jumped, end_tick,
				    events);
				done += jumped;
				continue;
			}
		}
		if (!step_period(profile, state, clocked, period, p,
		    run_limit_tick, events))
			break;
		done++;
	}
	return (done);
}

/*
 * Whether the periods from the state's next start can be jumped, in which
 * no refresh can be served, and if so the tick each jumped period must
 * end strictly before, UINT64_MAX when no request bounds the jump.
 */
static bool
jump_end_bound(const cm2_timing_profile_t *profile,
    const cm2_timing_state_t *state, const period_table_t *table,
    uint64_t *end_bound_tick)
{
	/*
	 * No request waits: none can be served before the next request
	 * arrives. A period that ends exactly at the request is not jumped:
	 * its last slot sees the request, and only the slot function serves
	 * it at that boundary.
	 */
	if (!state->refresh_pending) {
		*end_bound_tick = next_request_after(profile,
		    state->next_start_tick);
		return (true);
	}

	/*
	 * A request waits and no slot of the period allows refresh: no
	 * period serves it, whatever arrives, and the requests that arrive
	 * merge into the waiting one, so no request bounds the jump; the
	 * run's limit still does.
	 */
	if (!table->allows_refresh) {
		*end_bound_tick = UINT64_MAX;
		return (true);
	}

	/* A request waits and a slot of the period may serve it. */
	return (false);
}

/*
 * Move the state over jumped periods that end at end_tick and add their
 * events: their slots, each clocked section's page faults, the LS edges
 * between the two starts, and no refresh. Nothing else changes, as in
 * stepping: the pending records already equal the period's last records,
 * and a request either does not arrive or arrives while one waits and
 * merges into it.
 */
static void
apply_jump(cm2_timing_state_t *state, const period_table_t *table,
    uint64_t jumped, uint64_t end_tick, cm2_timing_events_t *events)
{
	uint64_t start_tick = state->next_start_tick;

	state->next_start_tick = end_tick;
	events->slots = count_add(events->slots, count_mul(jumped,
	    table->slots));
	events->ls_edges = count_add(events->ls_edges,
	    ls_edges_between(start_tick, end_tick));
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
		events->page_faults[s] = count_add(events->page_faults[s],
		    count_mul(jumped, table->page_faults[s]));
}

/*
 * Step one period slot by slot on a copy of the state, and keep it and
 * add its events only when its last slot began before limit_tick, so that
 * only whole periods apply. Returns whether the period was kept.
 */
static bool
step_period(const cm2_timing_profile_t *profile, cm2_timing_state_t *state,
    uint8_t clocked,
    const cm2_timing_record_t (*period)[CM2_ARRAY_MAX_SECTIONS], uint32_t p,
    uint64_t limit_tick, cm2_timing_events_t *events)
{
	cm2_timing_events_t stepped_events;
	cm2_timing_state_t stepped = *state;
	cm2_timing_slot_t slot;
	uint64_t last_start_tick = stepped.next_start_tick;

	bzero(&stepped_events, sizeof(stepped_events));
	for (uint32_t j = 0; j < p; j++) {
		cm2_timing_slot(profile, &stepped, clocked, period[j], &slot);
		events_add(&stepped_events, &slot.events);
		last_start_tick = slot.start_tick;
	}
	if (last_start_tick >= limit_tick)
		return (false);
	*state = stepped;
	events_add(events, &stepped_events);
	return (true);
}

/*
 * The slot of the period's word j is timed by the record of word j - 1,
 * and the first slot by the last word's, which is why the pending records
 * must equal period[p - 1] on entry.
 */
static void
build_period_table(const cm2_timing_profile_t *profile, uint8_t clocked,
    const cm2_timing_record_t (*period)[CM2_ARRAY_MAX_SECTIONS], uint32_t p,
    period_table_t *table)
{
	slot_demand_t demands[CM2_ARRAY_PERIOD_MAX];
	uint32_t end_phase[CM2_TICKS_PER_LS_PERIOD], steady_phase;

	bzero(table, sizeof(*table));
	table->slots = p;
	for (uint32_t j = 0; j < p; j++) {
		demands[j] = clocked_demand(profile, period[(j + p - 1) % p],
		    clocked);
		if (demands[j].refresh_allowed)
			table->allows_refresh = true;
		for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++) {
			if ((demands[j].faulting & (1u << s)) != 0)
				table->page_faults[s]++;
		}
	}

	for (uint32_t phase = 0; phase < CM2_TICKS_PER_LS_PERIOD; phase++) {
		uint64_t at_tick = phase, last_start_tick = phase;

		for (uint32_t j = 0; j < p; j++) {
			last_start_tick = at_tick;
			at_tick = slot_end(at_tick, &demands[j]);
		}
		table->length_ticks[phase] = at_tick - phase;
		table->last_start_ticks[phase] = last_start_tick - phase;
		end_phase[phase] =
		    (uint32_t)(at_tick % CM2_TICKS_PER_LS_PERIOD);
	}

	/*
	 * The steady lengths are those of the period that follows one from
	 * phase 0; the period that follows one from any phase must have them.
	 */
	steady_phase = end_phase[0];
	table->steady_length_ticks = table->length_ticks[steady_phase];
	table->steady_last_start_ticks = table->last_start_ticks[steady_phase];
	for (uint32_t phase = 0; phase < CM2_TICKS_PER_LS_PERIOD; phase++) {
		uint32_t next = end_phase[phase];

		if (table->length_ticks[next] != table->steady_length_ticks ||
		    table->last_start_ticks[next] !=
		    table->steady_last_start_ticks)
			cm2_fatal("a period from phase %" PRIu32 " is followed "
			    "by one of other lengths", phase);
	}
}

/*
 * The largest k, at most bound, such that k whole periods from start_tick
 * end strictly before end_bound_tick and the last slot of the k-th begins
 * strictly before limit_tick; 0 when the first period fails either test.
 * *end_tick is where the k-th period ends.
 *
 * The first period, whose lengths depend on its phase, is tried alone.
 * Every later one has the steady lengths, so the ends of the later
 * periods and the starts of their last slots are arithmetic sequences of
 * step steady_length_ticks; each test holds for a prefix of them, and
 * terms_below() counts that prefix with one division.
 */
static uint64_t
periods_before(const period_table_t *table, uint64_t start_tick,
    uint64_t end_bound_tick, uint64_t limit_tick, uint64_t bound,
    uint64_t *end_tick)
{
	uint32_t first_phase = (uint32_t)(start_tick % CM2_TICKS_PER_LS_PERIOD);
	uint64_t span = table->steady_length_ticks;
	uint64_t first_end_tick, later, later_by_end, later_by_limit;

	*end_tick = start_tick;
	if (bound == 0)
		return (0);
	first_end_tick = tick_add(start_tick, table->length_ticks[first_phase]);
	if (first_end_tick >= end_bound_tick || tick_add(start_tick,
	    table->last_start_ticks[first_phase]) >= limit_tick)
		return (0);

	/*
	 * The m-th period after the first ends at first_end_tick + m * span,
	 * which must be before the end bound, and its last slot begins at
	 * first_end_tick + steady_last_start_ticks + (m - 1) * span, which
	 * must be before the limit.
	 */
	later_by_end = terms_below(tick_add(first_end_tick, span), span,
	    end_bound_tick);
	later_by_limit = terms_below(tick_add(first_end_tick,
	    table->steady_last_start_ticks), span, limit_tick);
	later = bound - 1;
	if (later_by_end < later)
		later = later_by_end;
	if (later_by_limit < later)
		later = later_by_limit;
	/* later <= later_by_end, so the product stays below the end bound. */
	*end_tick = first_end_tick + later * span;
	return (1 + later);
}

/*
 * The number of m >= 1 with first + (m - 1) * step < bound: how many
 * terms of the arithmetic sequence from first, step apart, lie below
 * bound. step is positive.
 */
static uint64_t
terms_below(uint64_t first, uint64_t step, uint64_t bound)
{
	if (first >= bound)
		return (0);
	return ((bound - 1 - first) / step + 1);
}

static void
check_period_pending(const cm2_timing_state_t *state, uint8_t clocked,
    const cm2_timing_record_t (*period)[CM2_ARRAY_MAX_SECTIONS], uint32_t p)
{
	for (uint32_t s = 0; s < state->sections; s++) {
		if ((clocked & (1u << s)) == 0)
			continue;
		if (records_differ(&state->pending[s], &period[p - 1][s]))
			cm2_fatal("section %" PRIu32 "'s pending record is not "
			    "the period's last", s);
	}
}

/*
 * The file's one comparison of records, the generated one. Comparing
 * records reads no context.
 */
static bool
records_differ(const cm2_timing_record_t *a, const cm2_timing_record_t *b)
{
	return (cm2_timing_record_differs(a, b, NULL, CM2_SCHEMA_COMPARED,
	    NULL));
}

static void
events_add(cm2_timing_events_t *total, const cm2_timing_events_t *more)
{
	total->slots = count_add(total->slots, more->slots);
	total->ls_edges = count_add(total->ls_edges, more->ls_edges);
	total->refreshes = count_add(total->refreshes, more->refreshes);
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
		total->page_faults[s] = count_add(total->page_faults[s],
		    more->page_faults[s]);
}

/*
 * Labelled reading: the DRAMs keep being refreshed while no sequencer
 * runs, so every request that arrives in halted time is served then, the
 * one that waited included.
 */
void
cm2_timing_idle_until(const cm2_timing_profile_t *profile CM2_UNUSED,
    cm2_timing_state_t *state, uint64_t tick)
{
	if (tick <= state->next_start_tick)
		return;
	state->next_start_tick = tick;
	state->refresh_pending = false;
}

/*
 * The reset word's timing record is the record's power-up reset in
 * src/core/timing.schema, the one definition that construction, the
 * function below and is_reset_word() use: CLK-CNTL 0, refresh allowed, no
 * synchronization and no new page, as the board's reset clears the
 * pipeline register the codes are latched from. The record's reset reads
 * no context.
 */
void
cm2_timing_reset_pending(cm2_timing_state_t *state, uint8_t mask)
{
	check_clocked(state, mask, "cm2_timing_reset_pending");
	for (uint32_t s = 0; s < state->sections; s++) {
		if ((mask & (1u << s)) != 0)
			cm2_timing_record_reset(&state->pending[s], NULL,
			    CM2_TIMING_RECORD_RESET_POWER_UP);
	}
}

bool
cm2_timing_reset_word_pending(const cm2_timing_state_t *state,
    uint32_t section)
{
	if (section >= state->sections)
		cm2_fatal("cm2_timing_reset_word_pending: section %" PRIu32
		    " on a machine of %" PRIu32 " sections", section,
		    state->sections);
	return (is_reset_word(&state->pending[section]));
}

/* Whether a record is the reset word's, the record's power-up reset. */
static bool
is_reset_word(const cm2_timing_record_t *record)
{
	cm2_timing_record_t reset_word_record;

	cm2_timing_record_reset(&reset_word_record, NULL,
	    CM2_TIMING_RECORD_RESET_POWER_UP);
	return (!records_differ(record, &reset_word_record));
}

/*
 * Labelled reading: synchronous and asynchronous modes have the same
 * limit; no source gives either.
 */
uint64_t
cm2_timing_hbus_limit_ns(const cm2_timing_profile_t *profile, uint32_t code,
    bool asynchronous CM2_UNUSED)
{
	if (code >= HBUS_LIMIT_CODES)
		cm2_fatal("HBUS limit code %" PRIu32 " is not 4 bits", code);
	return ((uint64_t)(code + 1) * profile->hbus_limit_step_ns);
}

uint64_t
cm2_timing_eeprom_write_ns(const cm2_timing_profile_t *profile)
{
	return (profile->eeprom_write_ns);
}

/*
 * A request that names the configured clock changes nothing, which is
 * cold boot's case; any other would change the tick rate, which is part
 * of the machine's identity.
 */
bool
cm2_timing_clock_request_ok(const cm2_timing_profile_t *profile CM2_UNUSED,
    uint32_t clock_hz, uint32_t requested_code)
{
	uint32_t requested_hz;

	if (requested_code >= CLOCK_SELECT_CODES)
		cm2_fatal("clock-select code %" PRIu32 " is not 2 bits",
		    requested_code);
	requested_hz = clock_select_hz[requested_code];
	return (requested_hz != 0 && requested_hz == clock_hz);
}

/*
 * The saved form is the encoding of the state's fields in schema order,
 * which the generated encoder writes and the generated restore alone
 * reads, so no typed state with bool members is ever formed from
 * untrusted bytes. Encoding and the digest read no context.
 */
void
cm2_timing_save(const cm2_timing_state_t *state,
    uint8_t bytes[CM2_TIMING_STATE_BYTES])
{
	saved_form_t form = { bytes, 0 };
	cm2_schema_writer_t writer = { saved_form_sink, &form };

	cm2_timing_state_encode(state, NULL, &writer);
	if (form.length != CM2_TIMING_STATE_BYTES)
		cm2_fatal("cm2_timing_save: a saved form of %zu bytes, not %zu",
		    form.length, CM2_TIMING_STATE_BYTES);
}

/* Append to a saved form, which holds CM2_TIMING_STATE_BYTES at most. */
static void
saved_form_sink(void *self, const uint8_t *bytes, size_t length)
{
	saved_form_t *form = self;

	if (length > CM2_TIMING_STATE_BYTES - form->length)
		cm2_fatal("cm2_timing_save: a saved form longer than %zu bytes",
		    CM2_TIMING_STATE_BYTES);
	bcopy(bytes, form->bytes + form->length, length);
	form->length += length;
}

/* The digest folds the saved form. */
uint64_t
cm2_timing_digest(const cm2_timing_state_t *state)
{
	uint64_t digest = CM2_DIGEST_BASIS;
	cm2_schema_writer_t writer = { digest_sink, &digest };

	cm2_timing_state_encode(state, NULL, &writer);
	return (digest);
}

static void
digest_sink(void *self, const uint8_t *bytes, size_t length)
{
	uint64_t *digest = self;

	*digest = cm2_digest_bytes(*digest, bytes, length);
}

/*
 * The check of a pending record's CLK-CNTL code, a hook of the generated
 * parse and check, which call it with a code of 0 to 15. A word with an
 * undefined code never executes, so it never becomes pending.
 */
bool
cm2_timing_record_check_clk_cntl(const cm2_timing_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	if (context->profile->clk_ticks[*element] == 0) {
		*why = "an undefined CLK-CNTL code";
		return (false);
	}
	return (true);
}

/*
 * The state's relations, a hook of the generated relations, which run
 * after the parse has read and checked every field:
 *
 * 1. A run leaves a next start no later than the end of a slot that began
 *    before the max tick, so a state may hold one up to the max tick plus
 *    the longest slot, which keeps every tick a restored run holds or
 *    computes within the tick bound.
 * 2. No slot clocks a section the machine lacks, so its record stays the
 *    reset word's. The parse has already held sections to the machine's,
 *    so a form from a machine of more sections fails as a mismatch
 *    before this rule reads it.
 * 3. Requests arrive at the multiples of I after tick 0, the first at
 *    tick I, so a request waits only from tick I on.
 *
 * Each refusal states the values it compared, formatted into a buffer on
 * the stack that cm2_schema_refuse() copies into the error.
 */
cm2_status_t
cm2_timing_state_relations_hook(const cm2_timing_state_t *state,
    const cm2_timing_context_t *context, cm2_error_t *error)
{
	uint64_t latest_start_tick = cm2_timing_max_tick(context->clock_hz) +
	    longest_slot_ticks(context->profile);
	uint32_t interval_ticks = context->profile->refresh_interval_ticks;
	char why[CM2_ERROR_MESSAGE_MAX];

	if (state->next_start_tick > latest_start_tick) {
		(void)snprintf(why, sizeof(why), "past 0x%" PRIx64 ", the max "
		    "tick at %" PRIu32 " Hz plus the longest slot",
		    latest_start_tick, context->clock_hz);
		return (cm2_schema_refuse(error, "next_start_tick",
		    CM2_SCHEMA_SCALAR, state->next_start_tick, why));
	}
	for (uint32_t s = state->sections; s < CM2_ARRAY_MAX_SECTIONS; s++) {
		if (!is_reset_word(&state->pending[s])) {
			(void)snprintf(why, sizeof(why), "a record other than "
			    "the reset word's, in a section a machine of %"
			    PRIu32 " sections lacks", state->sections);
			return (cm2_schema_refuse_element(error, "pending", s,
			    why));
		}
	}
	if (state->refresh_pending && state->next_start_tick < interval_ticks) {
		(void)snprintf(why, sizeof(why), "a request waits at next "
		    "start 0x%" PRIx64 ", before the first arrives, at the "
		    "refresh interval 0x%" PRIx32, state->next_start_tick,
		    interval_ticks);
		return (cm2_schema_refuse(error, "refresh_pending",
		    CM2_SCHEMA_SCALAR, 1, why));
	}
	return (CM2_OK);
}

/*
 * The generated restore checks every element as it reads it, with the
 * code's hook above, then the relations, in a local copy of the
 * machine's state that it assigns to the machine's only when all pass.
 * The copy keeps the machine's section count, which the saved one must
 * equal; the context gives the machine's profile and clock.
 */
cm2_status_t
cm2_timing_restore(const cm2_timing_profile_t *profile, uint32_t clock_hz,
    cm2_timing_state_t *state, const uint8_t *bytes, size_t length,
    cm2_error_t *error)
{
	cm2_timing_context_t context = {
		.profile = profile,
		.clock_hz = clock_hz,
	};

	return (cm2_timing_state_restore(state, &context, bytes, length,
	    error));
}

cm2_status_t
cm2_timing_check_at(const cm2_timing_state_t *state,
    const cm2_timing_profile_t *profile, uint32_t clock_hz, uint64_t t_ns,
    cm2_error_t *error)
{
	uint64_t t_tick, latest_start_tick;
	cm2_status_t status;

	status = cm2_time_tick_ceil(t_ns, clock_hz, &t_tick, error);
	if (status != CM2_OK)
		return (status);
	/* t_tick is at most the max tick, so the sum stays far below 2^64. */
	latest_start_tick = t_tick + longest_slot_ticks(profile);
	if (state->next_start_tick > latest_start_tick)
		return (cm2_error_set(error, CM2_ERR_INVALID, "timing: the next "
		    "slot starts at tick 0x%" PRIx64 ", past 0x%" PRIx64 ", the "
		    "first tick at the snapshot's time plus the longest slot",
		    state->next_start_tick, latest_start_tick));
	return (CM2_OK);
}

/*
 * Every clock a version supports is below 500 MHz, where the max tick
 * and a slot past it fit 64 bits, and the conversion then cannot fail.
 */
uint64_t
cm2_timing_max_tick(uint32_t clock_hz)
{
	uint64_t tick;

	if (clock_hz == 0 || clock_hz >= MAX_TICK_CLOCK_LIMIT_HZ)
		cm2_fatal("clock-hz %" PRIu32 " has no max tick within 64 "
		    "bits", clock_hz);
	if (cm2_time_tick_ceil(CM2_TIME_MAX_NS, clock_hz, &tick, NULL) !=
	    CM2_OK)
		cm2_fatal("the max tick at clock-hz %" PRIu32 " did not "
		    "convert", clock_hz);
	return (tick);
}

/*
 * The longest slot a profile allows: the longest cycle or page fault,
 * raised by up to three ticks to an LS edge, then a refresh.
 */
static uint64_t
longest_slot_ticks(const cm2_timing_profile_t *profile)
{
	uint64_t cycle_ticks = profile->page_fault_ticks;

	for (uint32_t code = 0; code < CM2_TIMING_CLK_CODES; code++) {
		if (profile->clk_ticks[code] > cycle_ticks)
			cycle_ticks = profile->clk_ticks[code];
	}
	return (cycle_ticks + CM2_TICKS_PER_LS_PERIOD - 1 +
	    profile->refresh_ticks);
}

cm2_status_t
cm2_time_ns_ceil(uint64_t tick, uint32_t clock_hz, uint64_t *ns,
    cm2_error_t *error)
{
	bool whole;

	return (tick_to_ns(tick, clock_hz, ns, &whole, error));
}

cm2_status_t
cm2_time_ns_after(uint64_t tick, uint32_t clock_hz, uint64_t *ns,
    cm2_error_t *error)
{
	uint64_t ns_ceil;
	cm2_status_t status;
	bool whole;

	status = tick_to_ns(tick, clock_hz, &ns_ceil, &whole, error);
	if (status != CM2_OK)
		return (status);
	if (!whole) {
		*ns = ns_ceil;
		return (CM2_OK);
	}
	if (ns_ceil == UINT64_MAX)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "the nanosecond after tick %" PRIu64 " at %" PRIu32
		    " Hz is past 2^64 - 1 ns", tick, clock_hz));
	*ns = ns_ceil + 1;
	return (CM2_OK);
}

/*
 * The first tick at or after ns: ceil(ns * F / 250,000,000), split as in
 * tick_to_ns() so that r * F, below 2^28 * 2^32, fits 64 bits. A stamp
 * past the latest front-end time is refused at every clock, so no first
 * tick passes the max tick.
 */
cm2_status_t
cm2_time_tick_ceil(uint64_t ns, uint32_t clock_hz, uint64_t *tick,
    cm2_error_t *error)
{
	uint64_t whole_part, fraction, fraction_ticks;

	if (clock_hz == 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "a clock of 0 Hz has no ticks"));
	if (ns > CM2_TIME_MAX_NS)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "stamp %" PRIu64 " ns is past the latest front-end time, "
		    "2^63 - 1 ns", ns));
	fraction = (ns % NS_PER_TICK_TIMES_HZ) * clock_hz;
	fraction_ticks = fraction / NS_PER_TICK_TIMES_HZ;
	if (fraction % NS_PER_TICK_TIMES_HZ != 0)
		fraction_ticks++;
	whole_part = ns / NS_PER_TICK_TIMES_HZ;
	if (whole_part > UINT64_MAX / clock_hz ||
	    whole_part * clock_hz > UINT64_MAX - fraction_ticks)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "stamp %" PRIu64 " ns at %" PRIu32 " Hz is past 2^64 - 1 "
		    "ticks", ns, clock_hz));
	*tick = whole_part * clock_hz + fraction_ticks;
	return (CM2_OK);
}

/*
 * Tick t lies at t * 250,000,000 / F ns. With q = t / F and r = t % F
 * that is q * 250,000,000 + r * 250,000,000 / F, and r * 250,000,000,
 * below 2^32 * 2^28, fits 64 bits, so no intermediate overflows. Tick t
 * falls on a whole nanosecond exactly when that fraction divides evenly.
 */
static cm2_status_t
tick_to_ns(uint64_t tick, uint32_t clock_hz, uint64_t *ns_ceil, bool *whole,
    cm2_error_t *error)
{
	uint64_t whole_part, fraction, fraction_ns;

	if (clock_hz == 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "a clock of 0 Hz has no ticks"));
	fraction = (tick % clock_hz) * NS_PER_TICK_TIMES_HZ;
	fraction_ns = fraction / clock_hz;
	*whole = (fraction % clock_hz == 0);
	if (!*whole)
		fraction_ns++;
	whole_part = tick / clock_hz;
	if (whole_part > UINT64_MAX / NS_PER_TICK_TIMES_HZ ||
	    whole_part * NS_PER_TICK_TIMES_HZ > UINT64_MAX - fraction_ns)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "tick %" PRIu64 " at %" PRIu32 " Hz is past 2^64 - 1 ns",
		    tick, clock_hz));
	*ns_ceil = whole_part * NS_PER_TICK_TIMES_HZ + fraction_ns;
	return (CM2_OK);
}

/*
 * The one adder of tick counts. No tick a run holds passes the max tick
 * by more than the longest slot, far below 2^64, so an overflow is a bug.
 */
static uint64_t
tick_add(uint64_t tick, uint64_t ticks)
{
	if (ticks > UINT64_MAX - tick)
		cm2_fatal("tick count overflow: %" PRIu64 " + %" PRIu64, tick,
		    ticks);
	return (tick + ticks);
}

/* Event counts are bounded by ticks, each slot lasting 4 or more. */
static uint64_t
count_add(uint64_t a, uint64_t b)
{
	if (b > UINT64_MAX - a)
		cm2_fatal("event count overflow: %" PRIu64 " + %" PRIu64, a, b);
	return (a + b);
}

static uint64_t
count_mul(uint64_t a, uint64_t b)
{
	if (a != 0 && b > UINT64_MAX / a)
		cm2_fatal("event count overflow: %" PRIu64 " * %" PRIu64, a, b);
	return (a * b);
}

/*
 * The scheduler forms a clocked mask from the cores that execute, at
 * least one, so a mask that is zero or names a section the machine lacks
 * is a bug in cm2, stopped before any index uses it.
 */
static void
check_clocked(const cm2_timing_state_t *state, uint8_t clocked,
    const char *operation)
{
	uint32_t present = (1u << state->sections) - 1;

	if (clocked == 0 || (clocked & ~present) != 0)
		cm2_fatal("%s: section mask 0x%x on a machine of %" PRIu32
		    " sections", operation, (unsigned int)clocked,
		    state->sections);
}

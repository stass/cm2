/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Cost-model tests: the three time conversions and the access-cut rules
 * built on them, the slot function (cycle lengths, page faults,
 * synchronization, refresh, shared slots), halted time and resets, the
 * FEBI's and the front end's parameters, restore, the period advance
 * against stepping, and the version's pinned digests.
 *
 * The period advance is defined as equal to calling the slot function
 * once per slot. The oracle for it, step_periods(), does exactly that:
 * it steps each period slot by slot on a copy and keeps the copy while
 * the period's last slot began before the limit. It shares nothing with
 * the advance's tables or jumps, so a jump that differs from stepping in
 * time, in a refresh boundary or in an event count fails the comparison.
 *
 * Source tags in comments are the manual's: uwdefs is the microword
 * definitions of the 1991 assembler, IMP the IMP reference manual 5.2.
 */

#include <sys/types.h>
#include <sys/wait.h>

#include <inttypes.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/error.h>
#include <cm2/sha256.h>
#include <cm2/timing.h>

#include "core/schema.h"
#include "core/timing_impl.h"
#include "core/timing_state_gen.h"
#include "harness.h"
#include "seq/microword_gen.h"

#define CLOCK_7MHZ		7000000u
#define REFRESH_INTERVAL	224u		/* version 1's I */
#define REFRESH_TICKS		8u		/* version 1's W */
#define NO_LIMIT		UINT64_MAX

/* Version 1's longest slot: 14 ticks, 3 to an LS edge, a refresh. */
#define LONGEST_SLOT_TICKS	(14u + 3u + REFRESH_TICKS)
/*
 * The tick bound: no tick a run holds or computes passes the max tick by
 * more than a period of the longest slots and one slot more, 825 ticks
 * in version 1.
 */
#define TICK_BOUND_TICKS						\
	(CM2_ARRAY_PERIOD_MAX * LONGEST_SLOT_TICKS + LONGEST_SLOT_TICKS)
_Static_assert(TICK_BOUND_TICKS == 825, "version 1's tick bound");

/* CLK-CNTL codes and their tick counts in version 1 [uwdefs CLK CNTL]. */
#define CODE_4_TICKS		0
#define CODE_5_TICKS		5
#define CODE_6_TICKS		4
#define CODE_7_TICKS		7
#define CODE_14_TICKS		14

static const uint8_t defined_codes[] = { 0, 4, 5, 7, 8, 10, 12, 13, 14, 15 };

/* A splitmix64 generator: deterministic, so failures reproduce. */
typedef struct rng {
	uint64_t	state;
} rng_t;

/* A growable byte buffer that the digest corpus is serialized into. */
typedef struct byte_sink {
	uint8_t		*bytes;
	size_t		 length;
	size_t		 capacity;
	bool		 failed;	/* an allocation failed */
} byte_sink_t;

/* One case of the period-advance comparison. */
typedef struct period_case {
	cm2_timing_record_t	period[CM2_ARRAY_PERIOD_MAX]
				      [CM2_ARRAY_MAX_SECTIONS];
	cm2_timing_state_t	state;
	uint64_t		max_periods;
	uint64_t		limit_tick;
	uint32_t		p;
	uint8_t			clocked;
} period_case_t;

/* Which expiry ends a waiting transfer. */
typedef enum expiry {
	EXPIRY_HBUS,	/* the FEBI's own limit, H */
	EXPIRY_MASTER	/* the master's deadline, D: TIMEOUT */
} expiry_t;

static uint64_t
rng_next(rng_t *rng)
{
	uint64_t z;

	rng->state += UINT64_C(0x9e3779b97f4a7c15);
	z = rng->state;
	z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
	z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
	return (z ^ (z >> 31));
}

/* A value below bound, which must be nonzero. */
static uint64_t
rng_below(rng_t *rng, uint64_t bound)
{
	return (rng_next(rng) % bound);
}

static bool
rng_bool(rng_t *rng)
{
	return ((rng_next(rng) & 1) != 0);
}

static cm2_timing_record_t
make_record(uint8_t code, bool ref_cntl, bool sync_cntl, bool new_page)
{
	cm2_timing_record_t record = {
		.clk_cntl = code,
		.ref_cntl = ref_cntl,
		.sync_cntl = sync_cntl,
		.new_page = new_page,
	};

	return (record);
}

static cm2_timing_record_t
random_record(rng_t *rng)
{
	uint8_t code;
	bool ref_cntl, sync_cntl, new_page;

	/* One draw per statement, so the order is C's, not the compiler's. */
	code = defined_codes[rng_below(rng, CM2_NITEMS(defined_codes))];
	ref_cntl = rng_bool(rng);
	sync_cntl = rng_bool(rng);
	new_page = rng_bool(rng);
	return (make_record(code, ref_cntl, sync_cntl, new_page));
}

/* Records and states compare through the generated comparisons. */
static bool
records_equal(const cm2_timing_record_t *a, const cm2_timing_record_t *b)
{
	return (!cm2_timing_record_differs(a, b, NULL, CM2_SCHEMA_COMPARED,
	    NULL));
}

static bool
states_equal(const cm2_timing_state_t *a, const cm2_timing_state_t *b)
{
	return (!cm2_timing_state_differs(a, b, NULL, CM2_SCHEMA_COMPARED,
	    NULL));
}

static bool
events_equal(const cm2_timing_events_t *a, const cm2_timing_events_t *b)
{
	if (a->slots != b->slots || a->ls_edges != b->ls_edges ||
	    a->refreshes != b->refreshes)
		return (false);
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++) {
		if (a->page_faults[s] != b->page_faults[s])
			return (false);
	}
	return (true);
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

/* A version 1 state for a machine of sections sections. */
static bool
init_state(test_context_t *context, uint32_t sections,
    cm2_timing_state_t *state, const cm2_timing_profile_t **profile)
{
	cm2_error_t error;

	cm2_error_clear(&error);
	return (TEST_REQUIRE_STATUS(context, cm2_timing_init(state,
	    CM2_COST_MODEL_VERSION, CLOCK_7MHZ, sections, profile, &error),
	    CM2_OK, &error));
}

/*
 * A zeroed state of a machine of sections sections: tick 0, no request
 * waiting, every record the reset word's.
 */
static void
blank_state(cm2_timing_state_t *state, uint32_t sections)
{
	bzero(state, sizeof(*state));
	state->sections = sections;
}

static void
blank_case(period_case_t *c, uint32_t sections)
{
	bzero(c, sizeof(*c));
	blank_state(&c->state, sections);
}

/* The period advance of a 7 MHz machine, the only clock of version 1. */
static uint64_t
advance_periods(const cm2_timing_profile_t *profile,
    cm2_timing_state_t *state, uint8_t clocked,
    const cm2_timing_record_t (*period)[CM2_ARRAY_MAX_SECTIONS], uint32_t p,
    uint64_t max_periods, uint64_t limit_tick, cm2_timing_events_t *events)
{
	return (cm2_timing_advance_periods(profile, CLOCK_7MHZ, state, clocked,
	    period, p, max_periods, limit_tick, events));
}

/* Version 1's profile with another refresh interval, for boundary tests. */
static cm2_timing_profile_t
profile_with_interval(uint32_t interval)
{
	cm2_timing_profile_t profile;

	profile = *cm2_timing_profile_lookup(1);
	profile.refresh_interval_ticks = interval;
	return (profile);
}

/*
 * Put the next slot's start at tick, with a request waiting or not. A
 * request waits only once one has arrived, so a test that asks for a
 * waiting request before tick I is broken and stops here.
 */
static void
place_start(const cm2_timing_profile_t *profile, cm2_timing_state_t *state,
    uint64_t tick, bool refresh_pending)
{
	if (refresh_pending && tick < profile->refresh_interval_ticks) {
		fprintf(stderr, "place_start: a request waits at tick %" PRIu64
		    ", before the first arrives\n", tick);
		abort();
	}
	state->next_start_tick = tick;
	state->refresh_pending = refresh_pending;
}

/* One slot of a one-section machine; the slot's length is returned. */
static uint64_t
step_one(const cm2_timing_profile_t *profile, cm2_timing_state_t *state,
    cm2_timing_record_t issued, cm2_timing_slot_t *slot)
{
	cm2_timing_record_t records[CM2_ARRAY_MAX_SECTIONS];

	bzero(records, sizeof(records));
	records[0] = issued;
	cm2_timing_slot(profile, state, 1, records, slot);
	return (slot->end_tick - slot->start_tick);
}

/*
 * The oracle of the period advance: the definition, stepped. Each period
 * runs slot by slot on a copy and is kept only when its last slot began
 * before limit_tick and before the max tick, which the advance treats
 * as a limit of every call.
 */
static uint64_t
step_periods(const cm2_timing_profile_t *profile, cm2_timing_state_t *state,
    uint8_t clocked,
    const cm2_timing_record_t (*period)[CM2_ARRAY_MAX_SECTIONS], uint32_t p,
    uint64_t max_periods, uint64_t limit_tick, cm2_timing_events_t *events)
{
	uint64_t applied = 0, max_tick = 0;

	(void)cm2_time_tick_ceil(CM2_TIME_MAX_NS, CLOCK_7MHZ, &max_tick,
	    NULL);
	if (limit_tick > max_tick)
		limit_tick = max_tick;
	bzero(events, sizeof(*events));
	while (applied < max_periods) {
		cm2_timing_events_t period_events;
		cm2_timing_state_t copy = *state;
		cm2_timing_slot_t slot;

		bzero(&period_events, sizeof(period_events));
		bzero(&slot, sizeof(slot));
		for (uint32_t j = 0; j < p; j++) {
			cm2_timing_slot(profile, &copy, clocked, period[j],
			    &slot);
			add_events(&period_events, &slot.events);
		}
		if (slot.start_tick >= limit_tick)
			break;
		*state = copy;
		add_events(events, &period_events);
		applied++;
	}
	return (applied);
}

/* Run the advance and the oracle on one case and compare everything. */
static bool
compare_advance(test_context_t *context, const cm2_timing_profile_t *profile,
    const period_case_t *c, const char *label, uint64_t index)
{
	cm2_timing_events_t advanced_events, stepped_events;
	cm2_timing_state_t advanced = c->state, stepped = c->state;
	uint64_t advanced_periods, stepped_periods;

	advanced_periods = advance_periods(profile, &advanced, c->clocked,
	    c->period, c->p, c->max_periods, c->limit_tick, &advanced_events);
	stepped_periods = step_periods(profile, &stepped, c->clocked,
	    c->period, c->p, c->max_periods, c->limit_tick, &stepped_events);
	return (TEST_REQUIRE(context, advanced_periods == stepped_periods &&
	    states_equal(&advanced, &stepped) &&
	    events_equal(&advanced_events, &stepped_events),
	    "%s case %" PRIu64 ": p %" PRIu32 " mask 0x%x start %" PRIu64
	    " pending %d max %" PRIu64 " limit %" PRIu64
	    ": advance %" PRIu64 " periods to %" PRIu64 " (%" PRIu64
	    " refreshes), stepping %" PRIu64 " to %" PRIu64 " (%" PRIu64
	    " refreshes)", label, index, c->p, (unsigned int)c->clocked,
	    c->state.next_start_tick, (int)c->state.refresh_pending,
	    c->max_periods, c->limit_tick, advanced_periods,
	    advanced.next_start_tick, advanced_events.refreshes,
	    stepped_periods, stepped.next_start_tick,
	    stepped_events.refreshes));
}

/* Make the clocked sections' pending records the period's last. */
static void
satisfy_precondition(period_case_t *c)
{
	for (uint32_t s = 0; s < c->state.sections; s++) {
		if ((c->clocked & (1u << s)) != 0)
			c->state.pending[s] = c->period[c->p - 1][s];
	}
}

static uint64_t
ns_ceil(uint64_t tick)
{
	uint64_t ns = 0;

	(void)cm2_time_ns_ceil(tick, CLOCK_7MHZ, &ns, NULL);
	return (ns);
}

static uint64_t
ns_after(uint64_t tick)
{
	uint64_t ns = 0;

	(void)cm2_time_ns_after(tick, CLOCK_7MHZ, &ns, NULL);
	return (ns);
}

static uint64_t
tick_ceil(uint64_t ns)
{
	uint64_t tick = 0;

	(void)cm2_time_tick_ceil(ns, CLOCK_7MHZ, &tick, NULL);
	return (tick);
}

/*
 * The order of slots, accesses and FEBI events, each rule in terms of the
 * conversions: slots are cut in ticks, events and accesses compared in
 * nanoseconds. The scheduler and the FEBI own the rules; these tests pin
 * the conversions they rest on.
 */
static bool
slot_runs_before_access(uint64_t slot_start_tick, uint64_t access_ns)
{
	return (slot_start_tick < tick_ceil(access_ns));
}

static bool
candidate_accepted(uint64_t candidate_ns, uint64_t hbus_expiry_ns,
    bool has_deadline, uint64_t deadline_ns)
{
	uint64_t boundary = tick_ceil(candidate_ns);

	if (boundary >= tick_ceil(hbus_expiry_ns))
		return (false);
	return (!has_deadline || boundary < tick_ceil(deadline_ns));
}

static expiry_t
expiry_winner(uint64_t hbus_expiry_ns, uint64_t deadline_ns)
{
	if (tick_ceil(deadline_ns) <= tick_ceil(hbus_expiry_ns))
		return (EXPIRY_MASTER);
	return (EXPIRY_HBUS);
}

static bool
event_runs_before_slot(uint64_t event_ns, uint64_t slot_start_tick)
{
	return (tick_ceil(event_ns) <= slot_start_tick);
}

static bool
event_runs_before_access(uint64_t event_ns, uint64_t access_ns)
{
	return (event_ns <= access_ns);
}

/* Values computed by hand at 7 MHz, where tick t lies at 250t/7 ns. */
static void
test_conversion_values(test_context_t *context)
{
	static const struct {
		uint64_t	tick;
		uint64_t	ns_ceil;
		uint64_t	ns_after;
	} ticks[] = {
		{ 0, 0, 1 },
		{ 1, 36, 36 },		/* 35.71 */
		{ 6, 215, 215 },	/* 214.29 */
		{ 7, 250, 251 },
		{ 8, 286, 286 },	/* 285.71 */
		{ 14, 500, 501 },
		{ UINT64_C(7000000000), UINT64_C(250000000000),
		    UINT64_C(250000000001) },
	};
	static const struct {
		uint64_t	ns;
		uint64_t	tick;
	} stamps[] = {
		{ 0, 0 },
		{ 35, 1 },	/* 0.98 */
		{ 36, 2 },	/* 1.008 */
		{ 250, 7 },
		{ 251, 8 },	/* 7.028 */
	};

	for (size_t i = 0; i < CM2_NITEMS(ticks); i++) {
		TEST_CHECK(context, ns_ceil(ticks[i].tick) == ticks[i].ns_ceil,
		    "ns_ceil(%" PRIu64 ") = %" PRIu64 ", expected %" PRIu64,
		    ticks[i].tick, ns_ceil(ticks[i].tick), ticks[i].ns_ceil);
		TEST_CHECK(context, ns_after(ticks[i].tick) ==
		    ticks[i].ns_after, "ns_after(%" PRIu64 ") = %" PRIu64
		    ", expected %" PRIu64, ticks[i].tick,
		    ns_after(ticks[i].tick), ticks[i].ns_after);
	}
	for (size_t i = 0; i < CM2_NITEMS(stamps); i++)
		TEST_CHECK(context, tick_ceil(stamps[i].ns) == stamps[i].tick,
		    "tick_ceil(%" PRIu64 ") = %" PRIu64 ", expected %" PRIu64,
		    stamps[i].ns, tick_ceil(stamps[i].ns), stamps[i].tick);
}

/*
 * Round trips. At 7 MHz tick t falls on a whole nanosecond exactly when 7
 * divides t, since 250 and 7 are coprime; then the first tick of its
 * completion is t itself, and otherwise t + 1. The first tick of the
 * first nanosecond after t is always t + 1, since a tick lasts more than
 * a nanosecond. Both hold for every tick before the max tick, where both
 * nanosecond counts are stamps.
 */
static void
test_conversion_round_trips(test_context_t *context)
{
	const uint64_t max_tick = cm2_timing_max_tick(CLOCK_7MHZ);
	rng_t rng = { 1 };

	for (uint64_t i = 0; i < 10000 + 10000; i++) {
		uint64_t t, expected;

		if (i < 10000)			/* every small tick */
			t = i;
		else if (i < 10010)		/* just below the max tick */
			t = max_tick - 1 - (i - 10000);
		else
			t = rng_below(&rng, max_tick);
		expected = t % 7 == 0 ? t : t + 1;

		if (!TEST_REQUIRE(context, tick_ceil(ns_ceil(t)) == expected,
		    "tick_ceil(ns_ceil(%" PRIu64 ")) = %" PRIu64, t,
		    tick_ceil(ns_ceil(t))))
			return;
		if (!TEST_REQUIRE(context, tick_ceil(ns_after(t)) == t + 1,
		    "tick_ceil(ns_after(%" PRIu64 ")) = %" PRIu64, t,
		    tick_ceil(ns_after(t))))
			return;
	}
}

/*
 * The edges of the conversions, the values computed with bc.
 *
 * Stamps run to 2^63 - 1 ns, whose first tick at 7 MHz is
 * ceil((2^63 - 1) * 7 / 250) = 258,254,417,031,933,723, the max tick; a
 * later stamp is refused, at 1 GHz too. Every tick up to the longest
 * slot, 25 ticks, past the max tick converts back to nanoseconds, and so
 * does every tick up to the tick bound, 825 ticks past it.
 *
 * The tick-to-nanosecond conversions still take any tick: at 7 MHz the
 * largest whose completion fits 64 bits is floor((2^64 - 1) * 7 / 250) =
 * 516,508,834,063,867,445. At 250 MHz a tick is a nanosecond, so tick
 * 2^64 - 1 completes at 2^64 - 1 ns, on a whole nanosecond, and the
 * nanosecond after it does not exist. At 1 GHz, a quarter nanosecond per
 * tick, tick_ceil() overflows inside the stamp range.
 */
static void
test_conversion_limits(test_context_t *context)
{
	const uint64_t last_tick = UINT64_C(516508834063867445);
	const uint64_t max_tick = UINT64_C(258254417031933723);
	cm2_error_t error;
	uint64_t value;

	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, cm2_time_tick_ceil(CM2_TIME_MAX_NS,
	    CLOCK_7MHZ, &value, &error), CM2_OK, &error);
	TEST_CHECK(context, value == max_tick && cm2_timing_max_tick(
	    CLOCK_7MHZ) == max_tick, "tick_ceil(2^63 - 1) = %" PRIu64
	    ", max tick %" PRIu64, value, cm2_timing_max_tick(CLOCK_7MHZ));
	TEST_CHECK_STATUS(context, cm2_time_tick_ceil(CM2_TIME_MAX_NS + 1,
	    CLOCK_7MHZ, &value, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_time_tick_ceil(CM2_TIME_MAX_NS + 1,
	    1000000000u, &value, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_time_tick_ceil(UINT64_MAX, CLOCK_7MHZ,
	    &value, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_time_ns_after(max_tick +
	    LONGEST_SLOT_TICKS, CLOCK_7MHZ, &value, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_time_ns_after(max_tick +
	    TICK_BOUND_TICKS, CLOCK_7MHZ, &value, &error), CM2_OK, &error);

	TEST_CHECK_STATUS(context, cm2_time_ns_ceil(last_tick, CLOCK_7MHZ,
	    &value, &error), CM2_OK, &error);
	TEST_CHECK(context, value > UINT64_MAX - 36,
	    "ns_ceil of the last tick %" PRIu64, value);
	TEST_CHECK_STATUS(context, cm2_time_ns_ceil(last_tick + 1, CLOCK_7MHZ,
	    &value, &error), CM2_ERR_INTERNAL, &error);
	TEST_CHECK_STATUS(context, cm2_time_ns_after(last_tick, CLOCK_7MHZ,
	    &value, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_time_ns_after(last_tick + 1,
	    CLOCK_7MHZ, &value, &error), CM2_ERR_INTERNAL, &error);

	TEST_CHECK_STATUS(context, cm2_time_tick_ceil(CM2_TIME_MAX_NS,
	    250000000u, &value, &error), CM2_OK, &error);
	TEST_CHECK(context, value == CM2_TIME_MAX_NS,
	    "tick_ceil(2^63 - 1) at 250 MHz = %" PRIu64, value);
	TEST_CHECK_STATUS(context, cm2_time_ns_ceil(UINT64_MAX, 250000000u,
	    &value, &error), CM2_OK, &error);
	TEST_CHECK(context, value == UINT64_MAX, "ns_ceil(2^64 - 1) at 250 MHz "
	    "= %" PRIu64, value);
	TEST_CHECK_STATUS(context, cm2_time_ns_after(UINT64_MAX, 250000000u,
	    &value, &error), CM2_ERR_INTERNAL, &error);

	TEST_CHECK_STATUS(context, cm2_time_tick_ceil(UINT64_MAX / 4,
	    1000000000u, &value, &error), CM2_OK, &error);
	TEST_CHECK(context, value == UINT64_MAX / 4 * 4,
	    "tick_ceil at 1 GHz = %" PRIu64, value);
	TEST_CHECK_STATUS(context, cm2_time_tick_ceil(UINT64_MAX / 4 + 1,
	    1000000000u, &value, &error), CM2_ERR_INVALID, &error);

	TEST_CHECK_STATUS(context, cm2_time_tick_ceil(1, 0, &value, &error),
	    CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_time_ns_ceil(1, 0, &value, &error),
	    CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_time_ns_after(1, 0, &value, &error),
	    CM2_ERR_INVALID, &error);
}

static void
call_max_tick(void *argument)
{
	const uint32_t *clock_hz = argument;

	(void)cm2_timing_max_tick(*clock_hz);
}

/* Whether cm2_timing_max_tick(clock_hz) stops the process. */
static bool
max_tick_stops(uint32_t clock_hz)
{
	return (test_child_aborts(call_max_tick, &clock_hz));
}

/*
 * The max tick exists for clocks from 1 Hz to just below 500 MHz, where
 * it and a slot past it fit 64 bits; at 499,999,999 Hz it is
 * ceil((2^63 - 1) * 499,999,999 / 250,000,000), computed with bc. A clock
 * of 0 or of 500 MHz is a bug in the caller and stops the process.
 */
static void
test_max_tick_clocks(test_context_t *context)
{
	TEST_CHECK(context, cm2_timing_max_tick(1) == 36893488148 &&
	    cm2_timing_max_tick(499999999) ==
	    UINT64_C(18446744036816063467), "max ticks %" PRIu64 " and %"
	    PRIu64, cm2_timing_max_tick(1), cm2_timing_max_tick(499999999));
	TEST_CHECK(context, max_tick_stops(0), "a clock of 0 Hz did not stop");
	TEST_CHECK(context, max_tick_stops(500000000),
	    "a clock of 500 MHz did not stop");
	TEST_CHECK(context, !max_tick_stops(CLOCK_7MHZ),
	    "the 7 MHz clock stopped");
}

/*
 * A slot that begins one tick before a stamp's first tick runs before the
 * access, one that begins at it after; two accesses fall on opposite
 * sides of a slot exactly when its start is before the later stamp's
 * first tick and at or after the earlier's.
 */
static void
test_access_cut(test_context_t *context)
{
	/* 36 ns has first tick 2: the slot at 1 runs before, at 2 after. */
	TEST_CHECK(context, slot_runs_before_access(1, 36),
	    "slot at tick 1 runs after an access at 36 ns");
	TEST_CHECK(context, !slot_runs_before_access(2, 36),
	    "slot at tick 2 runs before an access at 36 ns");
	/* 1,000 ns is exactly tick 28. */
	TEST_CHECK(context, slot_runs_before_access(27, 1000) &&
	    !slot_runs_before_access(28, 1000),
	    "the cut at 1,000 ns is not tick 28");

	for (uint64_t start = 0; start < 64; start++) {
		for (uint64_t earlier = 0; earlier < 2300; earlier += 7) {
			uint64_t later = earlier + 40;
			bool split = slot_runs_before_access(start, later) &&
			    !slot_runs_before_access(start, earlier);
			/*
			 * Tick t lies at 250 t / 7 ns at 7 MHz, so it is
			 * before n ns exactly when 250 t < 7 n.
			 */
			bool expected = 250 * start < 7 * later &&
			    250 * start >= 7 * earlier;

			if (!TEST_REQUIRE(context, split == expected,
			    "slot %" PRIu64 " between %" PRIu64 " and %"
			    PRIu64 " ns", start, earlier, later))
				return;
		}
	}
}

/*
 * A slot that begins at tick 7, 250 ns, is invisible at 250 ns and
 * visible at 251; one at tick 1 is visible at 36 ns. A waiting transfer
 * woken by the slot at s is accepted at C = ns_after(s), where it is
 * exactly a fresh access: the slot at s has run, since its start is
 * before C's first tick, and no later slot has, since that first tick is
 * s + 1 and every slot lasts 4 ticks or more.
 */
static void
test_visibility_and_waits(test_context_t *context)
{
	TEST_CHECK(context, ns_after(7) == 251 && !(250 >= ns_after(7)),
	    "slot at tick 7 visible at 250 ns");
	TEST_CHECK(context, ns_after(1) == 36, "slot at tick 1 visible "
	    "from %" PRIu64 " ns", ns_after(1));
	for (uint64_t s = 0; s < 5000; s++) {
		uint64_t candidate = ns_after(s);

		if (!TEST_REQUIRE(context, slot_runs_before_access(s,
		    candidate) && !slot_runs_before_access(s + 4, candidate),
		    "candidate after slot %" PRIu64 " is not a fresh access "
		    "seeing exactly it", s))
			return;
	}
}

/*
 * The worked 7 MHz timeline: a pop of an empty output FIFO at T = 1,000
 * ns with HBUS code 15, so H = 205,800 ns, and the master deadline D the
 * same stamp. H and D have first tick 5,763.
 */
static void
test_deadlines(test_context_t *context)
{
	const cm2_timing_profile_t *profile = cm2_timing_profile_lookup(1);
	const uint64_t access = 1000;
	uint64_t hbus_expiry, deadline;

	hbus_expiry = access + cm2_timing_hbus_limit_ns(profile, 15, false);
	deadline = hbus_expiry;
	TEST_CHECK(context, hbus_expiry == 205800, "H = %" PRIu64,
	    hbus_expiry);
	TEST_CHECK(context, tick_ceil(hbus_expiry) == 5763,
	    "H's first tick %" PRIu64, tick_ceil(hbus_expiry));

	/* A push in the slot at 5,761, exactly 205,750 ns, is accepted. */
	TEST_CHECK(context, ns_ceil(5761) == 205750 &&
	    ns_after(5761) == 205751 && tick_ceil(205751) == 5762,
	    "the slot at 5,761");
	TEST_CHECK(context, candidate_accepted(ns_after(5761), hbus_expiry,
	    true, deadline), "candidate 205,751 refused");

	/* In the slot at 5,762 the candidate falls in the expiries' tick. */
	TEST_CHECK(context, ns_after(5762) == 205786 &&
	    tick_ceil(205786) == 5763, "the slot at 5,762");
	TEST_CHECK(context, !candidate_accepted(ns_after(5762), hbus_expiry,
	    true, deadline), "candidate 205,786 accepted");
	TEST_CHECK(context, expiry_winner(hbus_expiry, deadline) ==
	    EXPIRY_MASTER, "H == D: the master's deadline must win");

	/* D 10 ns after H, in the same tick, still wins. */
	TEST_CHECK(context, tick_ceil(205810) == 5763 &&
	    expiry_winner(hbus_expiry, 205810) == EXPIRY_MASTER,
	    "D within H's tick must win");
	TEST_CHECK(context, slot_runs_before_access(5762, 205810),
	    "the slot at 5,762 must run before D");

	/* H in an earlier tick wins; D in an earlier tick wins. */
	TEST_CHECK(context, expiry_winner(205800, 205850) == EXPIRY_HBUS,
	    "H a tick before D must win");
	TEST_CHECK(context, expiry_winner(205850, 205800) == EXPIRY_MASTER,
	    "D a tick before H must win");

	/* Without a master deadline only H bounds the wait. */
	TEST_CHECK(context, candidate_accepted(205751, hbus_expiry, false, 0) &&
	    !candidate_accepted(205786, hbus_expiry, false, 0),
	    "the HBUS limit alone");
}

/*
 * Events run by their exact stamps: one at E later than T but in T's
 * first tick runs after the access, one at E = T before it, one due by a
 * slot's start before the slot. The EEPROM commits of the worked example:
 * 205,805 ns runs before a reply at D = 205,810; 205,815 does not, though
 * its first tick is D's.
 */
static void
test_events(test_context_t *context)
{
	TEST_CHECK(context, tick_ceil(40) == tick_ceil(36) &&
	    !event_runs_before_access(40, 36),
	    "an event later than the access in its tick ran before it");
	TEST_CHECK(context, event_runs_before_access(36, 36),
	    "an event at the access's stamp ran after it");
	TEST_CHECK(context, event_runs_before_slot(250, 7) &&
	    !event_runs_before_slot(251, 7),
	    "an event at a slot's start must run before the slot");
	TEST_CHECK(context, event_runs_before_access(205805, 205810) &&
	    !event_runs_before_access(205815, 205810) &&
	    tick_ceil(205815) == tick_ceil(205810),
	    "EEPROM commits around D");
}

static void
test_frontend_parameters(test_context_t *context)
{
	cm2_frontend_timing_t frontend;
	cm2_error_t error;

	cm2_error_clear(&error);
	if (TEST_REQUIRE_STATUS(context, cm2_cost_model_frontend(1, &frontend,
	    &error), CM2_OK, &error))
		TEST_CHECK(context, frontend.quantum_ns == 1000000 &&
		    frontend.reach_ns == 1000000,
		    "version 1: quantum %" PRIu64 ", reach %" PRIu64,
		    frontend.quantum_ns, frontend.reach_ns);
	TEST_CHECK_STATUS(context, cm2_cost_model_frontend(0, &frontend,
	    &error), CM2_ERR_UNSUPPORTED, &error);
	TEST_CHECK_STATUS(context, cm2_cost_model_frontend(
	    CM2_COST_MODEL_VERSION + 1, &frontend, &error),
	    CM2_ERR_UNSUPPORTED, &error);
}

static void
test_init(test_context_t *context)
{
	static const uint32_t accepted[] = { 1, 2, 4 };
	static const uint32_t refused[] = { 0, 3, 5 };
	const cm2_timing_profile_t *profile = NULL;
	cm2_timing_state_t state;
	cm2_error_t error;

	for (size_t i = 0; i < CM2_NITEMS(accepted); i++) {
		if (!init_state(context, accepted[i], &state, &profile))
			continue;
		TEST_CHECK(context, state.next_start_tick == 0 &&
		    !state.refresh_pending && state.sections == accepted[i],
		    "initial state of %" PRIu32 " sections", accepted[i]);
		for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
			TEST_CHECK(context, records_equal(&state.pending[s],
			    &(cm2_timing_record_t){ 0 }),
			    "section %" PRIu32 " not the reset word's", s);
	}
	cm2_error_clear(&error);
	for (size_t i = 0; i < CM2_NITEMS(refused); i++)
		TEST_CHECK_STATUS(context, cm2_timing_init(&state, 1,
		    CLOCK_7MHZ, refused[i], &profile, &error), CM2_ERR_INVALID,
		    &error);
	TEST_CHECK_STATUS(context, cm2_timing_init(&state, 1, 8000000, 1,
	    &profile, &error), CM2_ERR_UNSUPPORTED, &error);
	TEST_CHECK(context, strstr(error.message, "clock-hz 8000000 is not "
	    "supported by cost model cm2-cost-1") != NULL, "message \"%s\"",
	    error.message);
	TEST_CHECK_STATUS(context, cm2_timing_init(&state,
	    CM2_COST_MODEL_VERSION + 1, CLOCK_7MHZ, 1, &profile, &error),
	    CM2_ERR_UNSUPPORTED, &error);
}

/*
 * The profile's tick table is the microword field table's, which the
 * generator emits as microword_clk_cntl_ticks[], and the default
 * version's name is the public one.
 */
static void
test_profile_matches_field_table(test_context_t *context)
{
	const cm2_timing_profile_t *profile =
	    cm2_timing_profile_lookup(CM2_COST_MODEL_VERSION);

	if (!TEST_REQUIRE(context, profile != NULL, "no default profile"))
		return;
	TEST_CHECK(context, strcmp(profile->name, CM2_COST_MODEL_NAME) == 0,
	    "default profile named %s", profile->name);
	for (uint32_t code = 0; code < CM2_TIMING_CLK_CODES; code++)
		TEST_CHECK(context, profile->clk_ticks[code] ==
		    microword_clk_cntl_ticks[code], "code %" PRIu32 ": profile "
		    "%u, field table %u", code,
		    (unsigned int)profile->clk_ticks[code],
		    (unsigned int)microword_clk_cntl_ticks[code]);
}

/*
 * The version table itself, walked through cm2_timing_profile_at(): it
 * is not empty, every entry is an ordinary version, from 1 up to below
 * CM2_TIMING_RESEARCH_VERSION_MIN, since research versions belong to
 * research builds alone, no two entries share a number, and
 * cm2_timing_profile_lookup() finds each entry and nothing else: not
 * version 0, which stands for the newest, and no number of the research
 * range.
 */
static void
test_version_table(test_context_t *context)
{
	static const uint32_t absent_versions[] = {
		0, CM2_TIMING_RESEARCH_VERSION_MIN, UINT32_MAX
	};
	const cm2_timing_profile_t *profile;
	size_t entries = 0;

	for (size_t i = 0; (profile = cm2_timing_profile_at(i)) != NULL; i++) {
		entries++;
		TEST_CHECK(context, profile->version >= 1 &&
		    profile->version < CM2_TIMING_RESEARCH_VERSION_MIN,
		    "entry %zu: version %" PRIu32 " is not an ordinary version, "
		    "1 to %u", i, profile->version,
		    CM2_TIMING_RESEARCH_VERSION_MIN - 1);
		for (size_t j = 0; j < i; j++)
			TEST_CHECK(context, cm2_timing_profile_at(j)->version !=
			    profile->version, "entries %zu and %zu share version "
			    "%" PRIu32, j, i, profile->version);
		TEST_CHECK(context, cm2_timing_profile_lookup(
		    profile->version) == profile, "the lookup of version "
		    "%" PRIu32 " does not find entry %zu", profile->version, i);
	}
	TEST_CHECK(context, entries > 0, "the version table is empty");
	for (size_t i = 0; i < CM2_NITEMS(absent_versions); i++)
		TEST_CHECK(context, cm2_timing_profile_lookup(
		    absent_versions[i]) == NULL, "the lookup finds version "
		    "%" PRIu32, absent_versions[i]);
}

/*
 * Labelled choices: code c gives (c + 1) * 12.8 us in both modes, so the
 * largest equals the 600MP's 204.8 us timer; an EEPROM byte commits after
 * 1 ms.
 */
static void
test_hbus_and_eeprom(test_context_t *context)
{
	const cm2_timing_profile_t *profile = cm2_timing_profile_lookup(1);
	static const struct {
		uint32_t	code;
		uint64_t	limit_ns;
	} limits[] = { { 0, 12800 }, { 14, 192000 }, { 15, 204800 } };

	for (size_t i = 0; i < CM2_NITEMS(limits); i++) {
		for (int asynchronous = 0; asynchronous <= 1; asynchronous++)
			TEST_CHECK(context, cm2_timing_hbus_limit_ns(profile,
			    limits[i].code, asynchronous != 0) ==
			    limits[i].limit_ns, "code %" PRIu32 " mode %d",
			    limits[i].code, asynchronous);
	}
	TEST_CHECK(context, cm2_timing_eeprom_write_ns(profile) == 1000000,
	    "EEPROM write %" PRIu64 " ns",
	    cm2_timing_eeprom_write_ns(profile));
}

/* Code 0 selects 7 MHz on a CM-2 [manual 9.1]; the others stop. */
static void
test_clock_select(test_context_t *context)
{
	const cm2_timing_profile_t *profile = cm2_timing_profile_lookup(1);

	TEST_CHECK(context, cm2_timing_clock_request_ok(profile, CLOCK_7MHZ,
	    0), "code 0 refused at 7 MHz");
	for (uint32_t code = 1; code < 4; code++)
		TEST_CHECK(context, !cm2_timing_clock_request_ok(profile,
		    CLOCK_7MHZ, code), "code %" PRIu32 " accepted", code);
}

/* Each defined code alone gives the table's length [uwdefs CLK CNTL]. */
static void
test_slot_lengths(test_context_t *context)
{
	static const struct {
		uint8_t		code;
		uint64_t	ticks;
	} table[] = {
		{ 0, 4 }, { 4, 6 }, { 5, 5 }, { 7, 7 }, { 8, 8 },
		{ 10, 12 }, { 12, 10 }, { 13, 9 }, { 14, 14 }, { 15, 11 },
	};
	const cm2_timing_profile_t *profile;
	cm2_timing_state_t state;
	cm2_timing_slot_t slot;

	if (!init_state(context, 1, &state, &profile))
		return;
	for (size_t i = 0; i < CM2_NITEMS(table); i++) {
		place_start(profile, &state, 0, false);
		state.pending[0] = make_record(table[i].code, false, false,
		    false);
		TEST_CHECK(context, step_one(profile, &state,
		    make_record(0, false, false, false), &slot) ==
		    table[i].ticks, "code %u lasted %" PRIu64,
		    (unsigned int)table[i].code, slot.end_tick -
		    slot.start_tick);
		TEST_CHECK(context, slot.events.slots == 1 &&
		    slot.events.refreshes == 0 &&
		    slot.events.page_faults[0] == 0, "code %u events",
		    (unsigned int)table[i].code);
	}
}

/*
 * A new page raises 4 to 7 ticks to 8 and leaves 8 to 14 unchanged: "8
 * ticks" for a read on another DRAM page [IMP p. 19], read as a least
 * length.
 */
static void
test_slot_page_fault(test_context_t *context)
{
	const cm2_timing_profile_t *profile;
	cm2_timing_state_t state;
	cm2_timing_slot_t slot;

	if (!init_state(context, 1, &state, &profile))
		return;
	for (size_t i = 0; i < CM2_NITEMS(defined_codes); i++) {
		uint8_t code = defined_codes[i];
		uint64_t plain = profile->clk_ticks[code];
		uint64_t expected = plain < 8 ? 8 : plain;

		place_start(profile, &state, 0, false);
		state.pending[0] = make_record(code, false, false, true);
		TEST_CHECK(context, step_one(profile, &state,
		    make_record(0, false, false, false), &slot) == expected,
		    "code %u with a new page lasted %" PRIu64,
		    (unsigned int)code, slot.end_tick - slot.start_tick);
		TEST_CHECK(context, slot.events.page_faults[0] == 1,
		    "code %u: no page fault counted", (unsigned int)code);
	}
}

/* Synchronization rounds a 5-tick slot from tick 0 to 8; 4 stays 4. */
static void
test_slot_sync(test_context_t *context)
{
	const cm2_timing_profile_t *profile;
	cm2_timing_state_t state;
	cm2_timing_slot_t slot;

	if (!init_state(context, 1, &state, &profile))
		return;
	place_start(profile, &state, 0, false);
	state.pending[0] = make_record(CODE_5_TICKS, false, true, false);
	TEST_CHECK(context, step_one(profile, &state,
	    make_record(CODE_4_TICKS, false, true, false), &slot) == 8 &&
	    slot.events.ls_edges == 2, "5 ticks synchronized: %" PRIu64
	    " ticks, %" PRIu64 " edges", slot.end_tick - slot.start_tick,
	    slot.events.ls_edges);
	TEST_CHECK(context, step_one(profile, &state,
	    make_record(CODE_4_TICKS, false, false, false), &slot) == 4 &&
	    slot.events.ls_edges == 1, "4 ticks synchronized lasted %" PRIu64,
	    slot.end_tick - slot.start_tick);

	/* From phase 3 a synchronized 4-tick slot ends on the edge at 8. */
	place_start(profile, &state, 3, false);
	state.pending[0] = make_record(CODE_4_TICKS, false, true, false);
	TEST_CHECK(context, step_one(profile, &state,
	    make_record(CODE_4_TICKS, false, false, false), &slot) == 5,
	    "phase 3 synchronized slot lasted %" PRIu64,
	    slot.end_tick - slot.start_tick);
}

/*
 * A waiting request is served after a slot that allows refresh and not
 * after one that forbids it; two requests during a forbidding stretch
 * merge into one; a request that arrives during the refresh waits for the
 * next allowed slot.
 */
static void
test_slot_refresh(test_context_t *context)
{
	const cm2_timing_profile_t *profile;
	cm2_timing_record_t allow, forbid;
	cm2_timing_state_t state;
	cm2_timing_slot_t slot;
	uint64_t refreshes = 0;

	if (!init_state(context, 1, &state, &profile))
		return;
	allow = make_record(CODE_4_TICKS, false, false, false);
	forbid = make_record(CODE_14_TICKS, true, false, false);

	/* A waiting request, a forbidding slot, then an allowing one. */
	place_start(profile, &state, 224, true);
	state.pending[0] = forbid;
	(void)step_one(profile, &state, allow, &slot);
	TEST_CHECK(context, slot.end_tick == 238 &&
	    slot.events.refreshes == 0 && state.refresh_pending,
	    "a forbidding slot served the request");
	(void)step_one(profile, &state, allow, &slot);
	TEST_CHECK(context, slot.end_tick == 238 + 4 + 8 &&
	    slot.events.refreshes == 1 &&
	    !state.refresh_pending, "an allowing slot did not serve it");

	/* Forbidding slots over two requests, at 224 and 448: one refresh. */
	place_start(profile, &state, 0, false);
	state.pending[0] = forbid;
	for (int i = 0; i < 33; i++) {
		(void)step_one(profile, &state, forbid, &slot);
		refreshes += slot.events.refreshes;
	}
	TEST_CHECK(context, state.next_start_tick == 462 &&
	    state.refresh_pending && refreshes == 0,
	    "forbidding stretch: start %" PRIu64, state.next_start_tick);
	(void)step_one(profile, &state, allow, &slot);
	(void)step_one(profile, &state, allow, &slot);
	TEST_CHECK(context, slot.events.refreshes == 1 &&
	    !state.refresh_pending && slot.end_tick == 462 + 14 + 4 + 8,
	    "the merged requests: end %" PRIu64 ", %" PRIu64 " refreshes",
	    slot.end_tick, slot.events.refreshes);

	/* A request at 448 arrives during the refresh from 444 to 452. */
	place_start(profile, &state, 440, true);
	state.pending[0] = allow;
	(void)step_one(profile, &state, allow, &slot);
	TEST_CHECK(context, slot.end_tick == 452 &&
	    slot.events.refreshes == 1 && state.refresh_pending,
	    "request during the refresh: end %" PRIu64 " pending %d",
	    slot.end_tick, (int)state.refresh_pending);
	(void)step_one(profile, &state, allow, &slot);
	TEST_CHECK(context, slot.start_tick == 452 && slot.end_tick == 464 &&
	    slot.events.refreshes == 1 && !state.refresh_pending,
	    "the next allowed slot did not serve it");
}

/*
 * The worked example of the refresh model: a loop of 4-tick slots that
 * allow refresh, from tick 0. The slot that ends at 224, the 56th, serves
 * the first request; after that every 54 slots and one refresh take 224
 * ticks.
 */
static void
test_refresh_example(test_context_t *context)
{
	const cm2_timing_profile_t *profile;
	cm2_timing_record_t allow;
	cm2_timing_state_t state;
	cm2_timing_slot_t slot;
	uint64_t slots = 0, refreshes = 0;

	if (!init_state(context, 1, &state, &profile))
		return;
	allow = make_record(CODE_4_TICKS, false, false, false);
	for (uint64_t interval = 0; interval < 50; interval++) {
		uint64_t in_interval = interval == 0 ? 56 : 54;

		for (uint64_t i = 0; i < in_interval; i++) {
			(void)step_one(profile, &state, allow, &slot);
			slots++;
			refreshes += slot.events.refreshes;
			if (i + 1 < in_interval && !TEST_REQUIRE(context,
			    slot.events.refreshes == 0, "refresh after slot %"
			    PRIu64, slots))
				return;
		}
		if (!TEST_REQUIRE(context, slot.events.refreshes == 1 &&
		    state.next_start_tick == REFRESH_INTERVAL * (interval + 1) +
		    REFRESH_TICKS, "interval %" PRIu64 " ends at %" PRIu64,
		    interval, state.next_start_tick))
			return;
	}
	TEST_CHECK(context, slots == 56 + 49 * 54 && refreshes == 50,
	    "%" PRIu64 " slots, %" PRIu64 " refreshes", slots, refreshes);
}

/*
 * A shared slot lasts as long as its longest clocked cycle, ends on an LS
 * edge when any clocked record synchronizes, takes a refresh only when
 * every clocked record allows it, and counts page faults per section. An
 * unclocked section's pending record changes nothing and survives.
 */
static void
test_sections(test_context_t *context)
{
	cm2_timing_record_t records[CM2_ARRAY_MAX_SECTIONS];
	const cm2_timing_profile_t *profile;
	cm2_timing_record_t sync_forbid;
	cm2_timing_state_t state;
	cm2_timing_slot_t slot;

	if (!init_state(context, 4, &state, &profile))
		return;
	bzero(records, sizeof(records));

	/* 4 and 14 ticks: 14. */
	place_start(profile, &state, 0, false);
	state.pending[0] = make_record(CODE_4_TICKS, false, false, false);
	state.pending[1] = make_record(CODE_14_TICKS, false, false, false);
	cm2_timing_slot(profile, &state, 0x3, records, &slot);
	TEST_CHECK(context, slot.end_tick == 14, "4 and 14 lasted %" PRIu64,
	    slot.end_tick);

	/* 4 with a new page and 6: 8, one fault in section 0. */
	place_start(profile, &state, 0, false);
	state.pending[0] = make_record(CODE_4_TICKS, false, false, true);
	state.pending[1] = make_record(CODE_6_TICKS, false, false, false);
	cm2_timing_slot(profile, &state, 0x3, records, &slot);
	TEST_CHECK(context, slot.end_tick == 8 &&
	    slot.events.page_faults[0] == 1 && slot.events.page_faults[1] == 0,
	    "fault and 6 lasted %" PRIu64, slot.end_tick);

	/* Synchronization by one clocked section rounds the slot. */
	place_start(profile, &state, 0, false);
	state.pending[0] = make_record(CODE_5_TICKS, false, false, false);
	state.pending[1] = make_record(CODE_4_TICKS, false, true, false);
	cm2_timing_slot(profile, &state, 0x3, records, &slot);
	TEST_CHECK(context, slot.end_tick == 8, "one synchronizing section: %"
	    PRIu64, slot.end_tick);

	/* A refresh waits while one clocked section forbids it. */
	place_start(profile, &state, 224, true);
	state.pending[0] = make_record(CODE_4_TICKS, false, false, false);
	state.pending[1] = make_record(CODE_4_TICKS, true, false, false);
	cm2_timing_slot(profile, &state, 0x3, records, &slot);
	TEST_CHECK(context, slot.events.refreshes == 0 && state.refresh_pending,
	    "a refresh followed a forbidding section");

	/*
	 * An unclocked section that forbids refresh and synchronizes, with a
	 * new page, changes nothing and keeps its record.
	 */
	sync_forbid = make_record(CODE_14_TICKS, true, true, true);
	place_start(profile, &state, 225, true);
	state.pending[0] = make_record(CODE_5_TICKS, false, false, false);
	state.pending[2] = sync_forbid;
	records[0] = make_record(CODE_7_TICKS, false, false, false);
	records[2] = make_record(CODE_4_TICKS, false, false, false);
	cm2_timing_slot(profile, &state, 0x1, records, &slot);
	TEST_CHECK(context, slot.end_tick == 225 + 5 + 8 &&
	    slot.events.refreshes == 1 && slot.events.page_faults[2] == 0,
	    "the unclocked section changed the slot: end %" PRIu64,
	    slot.end_tick);
	TEST_CHECK(context, records_equal(&state.pending[2], &sync_forbid) &&
	    records_equal(&state.pending[0], &records[0]),
	    "pending records after a slot clocking section 0 only");

	/* A reset of sections 0 and 2 resets those records only. */
	state.pending[1] = sync_forbid;
	cm2_timing_reset_pending(&state, 0x5);
	TEST_CHECK(context, records_equal(&state.pending[0],
	    &(cm2_timing_record_t){ 0 }) && records_equal(&state.pending[2],
	    &(cm2_timing_record_t){ 0 }) &&
	    records_equal(&state.pending[1], &sync_forbid),
	    "reset of sections 0 and 2");
}

/*
 * Halted time moves the next start and leaves no request waiting; the
 * pending records survive a halt; a reset keeps a waiting request.
 */
static void
test_halted_time(test_context_t *context)
{
	const cm2_timing_profile_t *profile;
	cm2_timing_record_t record;
	cm2_timing_state_t state, before;
	cm2_timing_slot_t slot;

	if (!init_state(context, 2, &state, &profile))
		return;
	record = make_record(CODE_7_TICKS, true, true, true);
	state.pending[0] = record;
	place_start(profile, &state, 300, true);

	before = state;
	cm2_timing_idle_until(profile, &state, 300);
	TEST_CHECK(context, states_equal(&state, &before),
	    "idling to the next start changed the state");
	cm2_timing_idle_until(profile, &state, 50);
	TEST_CHECK(context, states_equal(&state, &before),
	    "idling to an earlier tick changed the state");

	cm2_timing_idle_until(profile, &state, 1000);
	TEST_CHECK(context, state.next_start_tick == 1000 &&
	    !state.refresh_pending &&
	    records_equal(&state.pending[0], &record),
	    "halted until 1,000: start %" PRIu64, state.next_start_tick);

	/*
	 * Halted time serves the request at 1,008 it ends on: the next slot,
	 * from 1,008 to 1,016, sees no request.
	 */
	cm2_timing_idle_until(profile, &state, 1008);
	cm2_timing_slot(profile, &state, 0x1, (cm2_timing_record_t[
	    CM2_ARRAY_MAX_SECTIONS]){ { 0 } }, &slot);
	TEST_CHECK(context, slot.end_tick == 1016 && !state.refresh_pending &&
	    slot.events.refreshes == 0, "after halting to a request's tick: "
	    "end %" PRIu64 " pending %d", slot.end_tick,
	    (int)state.refresh_pending);
	state.pending[0] = record;

	state.refresh_pending = true;
	cm2_timing_reset_pending(&state, 0x1);
	TEST_CHECK(context, state.refresh_pending &&
	    records_equal(&state.pending[0], &(cm2_timing_record_t){ 0 }),
	    "a reset dropped the waiting request");
}

/* A query of a section's reset word. */
typedef struct reset_word_query {
	const cm2_timing_state_t	*state;
	uint32_t			 section;
} reset_word_query_t;

static void
query_reset_word(void *argument)
{
	const reset_word_query_t *query = argument;

	(void)cm2_timing_reset_word_pending(query->state, query->section);
}

/* Whether cm2_timing_reset_word_pending() of section stops the process. */
static bool
reset_word_query_stops(const cm2_timing_state_t *state, uint32_t section)
{
	reset_word_query_t query = { state, section };

	return (test_child_aborts(query_reset_word, &query));
}

/*
 * The reset word's record is pending in every section after init and
 * after cm2_timing_reset_pending(), and not once a slot leaves another
 * record: CLK-CNTL 8, or any one of the three flags alone. A section
 * beyond the machine's is a bug in the caller and stops the process.
 */
static void
test_reset_word_pending(test_context_t *context)
{
	const cm2_timing_record_t others[] = {
		make_record(8, false, false, false),
		make_record(CODE_4_TICKS, true, false, false),
		make_record(CODE_4_TICKS, false, true, false),
		make_record(CODE_4_TICKS, false, false, true),
	};
	const cm2_timing_profile_t *profile;
	cm2_timing_state_t state;

	if (!init_state(context, 2, &state, &profile))
		return;
	TEST_CHECK(context, cm2_timing_reset_word_pending(&state, 0) &&
	    cm2_timing_reset_word_pending(&state, 1), "after init");
	for (size_t i = 0; i < CM2_NITEMS(others); i++) {
		state.pending[1] = others[i];
		TEST_CHECK(context, !cm2_timing_reset_word_pending(&state, 1) &&
		    cm2_timing_reset_word_pending(&state, 0), "record %zu "
		    "pending in section 1 alone", i);
		cm2_timing_reset_pending(&state, 0x2);
		TEST_CHECK(context, cm2_timing_reset_word_pending(&state, 1),
		    "record %zu replaced by the reset", i);
	}
	TEST_CHECK(context, reset_word_query_stops(&state, 2),
	    "section 2 of a machine of 2 did not stop the process");
}

/* Save a state and restore its bytes, as a snapshot does. */
static cm2_status_t
restore_saved(const cm2_timing_profile_t *profile, cm2_timing_state_t *state,
    const cm2_timing_state_t *saved, cm2_error_t *error)
{
	uint8_t bytes[CM2_TIMING_STATE_BYTES];

	cm2_timing_save(saved, bytes);
	return (cm2_timing_restore(profile, CLOCK_7MHZ, state, bytes,
	    sizeof(bytes), error));
}

/*
 * Restore accepts a state that meets every check and refuses, changing
 * nothing, each member that breaks one: the length, the section count, a
 * next start beyond the max tick plus the longest slot, a flag byte other
 * than 0 or 1, a request waiting before any can have arrived, and the
 * pending records. From a state restored at the bound, an advance over
 * 16 synchronized slots of the 14-tick code applies nothing, and from
 * the tick before the max tick an advance over one 4-tick slot applies
 * one period, whose slot begins before the max tick.
 */
static void
test_restore(test_context_t *context)
{
	const cm2_timing_record_t forbid = make_record(CODE_4_TICKS, true,
	    false, false);
	const cm2_timing_record_t synchronized = make_record(CODE_14_TICKS,
	    false, true, false);
	const uint32_t synchronized_slots = 16;
	const cm2_timing_profile_t *profile;
	cm2_timing_record_t period[16][CM2_ARRAY_MAX_SECTIONS];
	uint8_t bytes[CM2_TIMING_STATE_BYTES], resaved[CM2_TIMING_STATE_BYTES];
	uint8_t longer[CM2_TIMING_STATE_BYTES + 1];
	cm2_timing_state_t state, saved, before;
	cm2_timing_events_t events;
	cm2_error_t error;
	uint64_t max_tick, latest_start_tick, applied, ns;

	if (!init_state(context, 2, &state, &profile))
		return;
	cm2_error_clear(&error);
	max_tick = tick_ceil(CM2_TIME_MAX_NS);
	latest_start_tick = max_tick + LONGEST_SLOT_TICKS;

	saved = state;
	saved.next_start_tick = 1000;
	saved.refresh_pending = true;
	saved.pending[1] = make_record(CODE_14_TICKS, true, true, true);
	if (TEST_REQUIRE_STATUS(context, restore_saved(profile,
	    &state, &saved, &error), CM2_OK, &error))
		TEST_CHECK(context, states_equal(&state, &saved),
		    "restore did not copy the state");
	before = state;

	saved = before;
	saved.sections = 4;
	TEST_CHECK_STATUS(context, restore_saved(profile, &state,
	    &saved, &error), CM2_ERR_MISMATCH, &error);

	saved = before;
	saved.next_start_tick = latest_start_tick + 1;
	TEST_CHECK_STATUS(context, restore_saved(profile, &state,
	    &saved, &error), CM2_ERR_INVALID, &error);
	saved.next_start_tick = UINT64_MAX;
	TEST_CHECK_STATUS(context, restore_saved(profile, &state,
	    &saved, &error), CM2_ERR_INVALID, &error);

	saved = before;
	saved.next_start_tick = REFRESH_INTERVAL - 1;	/* before a request */
	TEST_CHECK_STATUS(context, restore_saved(profile, &state,
	    &saved, &error), CM2_ERR_INVALID, &error);

	saved = before;
	saved.pending[0].clk_cntl = 1;		/* undefined */
	TEST_CHECK_STATUS(context, restore_saved(profile, &state,
	    &saved, &error), CM2_ERR_INVALID, &error);
	saved.pending[0].clk_cntl = 16;		/* out of range */
	TEST_CHECK_STATUS(context, restore_saved(profile, &state,
	    &saved, &error), CM2_ERR_INVALID, &error);

	saved = before;
	saved.pending[3] = make_record(0, true, false, false);
	TEST_CHECK_STATUS(context, restore_saved(profile, &state,
	    &saved, &error), CM2_ERR_INVALID, &error);

	/*
	 * Flag bytes other than 0 and 1, which no bool may hold: bytes 1 to
	 * 3 of each four-byte record from byte 8, its ref_cntl, sync_cntl
	 * and new_page, and byte 25, refresh_pending.
	 */
	cm2_timing_save(&before, bytes);
	bytes[25] = 2;
	TEST_CHECK_STATUS(context, cm2_timing_restore(profile, CLOCK_7MHZ,
	    &state, bytes, sizeof(bytes), &error), CM2_ERR_INVALID, &error);
	for (size_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++) {
		for (size_t flag = 1; flag <= 3; flag++) {
			cm2_timing_save(&before, bytes);
			bytes[8 + 4 * s + flag] = 2;
			TEST_CHECK_STATUS(context, cm2_timing_restore(profile,
			    CLOCK_7MHZ, &state, bytes, sizeof(bytes), &error),
			    CM2_ERR_INVALID, &error);
		}
	}
	cm2_timing_save(&before, bytes);
	bytes[11] = 2;
	TEST_CHECK_STATUS(context, cm2_timing_restore(profile, CLOCK_7MHZ,
	    &state, bytes, sizeof(bytes), &error), CM2_ERR_INVALID, &error);
	TEST_CHECK(context, strcmp(error.message, "cm2_timing_state.pending[0]."
	    "new_page: a flag byte 0x02, not 0 or 1") == 0, "message \"%s\"",
	    error.message);
	cm2_timing_save(&before, bytes);
	bytes[13] = 0xff;
	TEST_CHECK_STATUS(context, cm2_timing_restore(profile, CLOCK_7MHZ,
	    &state, bytes, sizeof(bytes), &error), CM2_ERR_INVALID, &error);

	/* Lengths other than the saved form's: one byte short, one long, 0. */
	bzero(longer, sizeof(longer));
	cm2_timing_save(&before, longer);
	TEST_CHECK_STATUS(context, cm2_timing_restore(profile, CLOCK_7MHZ,
	    &state, longer, CM2_TIMING_STATE_BYTES - 1, &error),
	    CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_timing_restore(profile, CLOCK_7MHZ,
	    &state, longer, sizeof(longer), &error), CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_timing_restore(profile, CLOCK_7MHZ,
	    &state, longer, 0, &error), CM2_ERR_INVALID, &error);

	TEST_CHECK(context, states_equal(&state, &before),
	    "a refused restore changed the state");

	/* The saved form round-trips byte for byte. */
	cm2_timing_save(&before, bytes);
	cm2_timing_save(&state, resaved);
	TEST_CHECK(context, memcmp(bytes, resaved, sizeof(bytes)) == 0,
	    "the saved form did not round-trip");

	/* The first request's tick and the bound itself are accepted. */
	saved = before;
	saved.next_start_tick = REFRESH_INTERVAL;
	TEST_CHECK_STATUS(context, restore_saved(profile, &state,
	    &saved, &error), CM2_OK, &error);
	saved.next_start_tick = latest_start_tick;
	saved.pending[0] = synchronized;
	if (!TEST_REQUIRE_STATUS(context, restore_saved(profile,
	    &state, &saved, &error), CM2_OK, &error))
		return;
	TEST_CHECK_STATUS(context, cm2_time_ns_after(latest_start_tick,
	    CLOCK_7MHZ, &ns, &error), CM2_OK, &error);

	/* From the bound, 16 synchronized 14-tick slots apply nothing. */
	bzero(period, sizeof(period));
	for (uint32_t k = 0; k < synchronized_slots; k++)
		period[k][0] = synchronized;
	applied = advance_periods(profile, &state, 0x1, period,
	    synchronized_slots, UINT64_MAX, NO_LIMIT, &events);
	TEST_CHECK(context, applied == 0 && states_equal(&state, &saved),
	    "from the bound, %" PRIu64 " periods applied", applied);

	/* From the tick before the max tick, one 4-tick slot applies. */
	bzero(period, sizeof(period));
	period[0][0] = forbid;
	saved.pending[0] = forbid;
	saved.next_start_tick = max_tick - 1;
	if (!TEST_REQUIRE_STATUS(context, restore_saved(profile,
	    &state, &saved, &error), CM2_OK, &error))
		return;
	applied = advance_periods(profile, &state, 0x1, period, 1,
	    UINT64_MAX, NO_LIMIT, &events);
	TEST_CHECK(context, applied == 1 &&
	    state.next_start_tick == max_tick + 3 &&
	    state.refresh_pending && events.refreshes == 0,
	    "from the tick before the max tick: %" PRIu64 " periods to %"
	    PRIu64, applied, state.next_start_tick);
}

/*
 * cm2_timing_save() writes the layout of design section 5.2 byte for
 * byte: the next start least significant byte first, four records of
 * clk_cntl and three flags, the last two the reset word's, the section
 * count and the waiting request.
 */
static void
test_saved_form_layout(test_context_t *context)
{
	static const uint8_t expected[CM2_TIMING_STATE_BYTES] = {
		0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01,
		CODE_14_TICKS, 1, 0, 1,
		CODE_6_TICKS, 0, 1, 0,
		0, 0, 0, 0,
		0, 0, 0, 0,
		2,
		1,
	};
	cm2_timing_state_t state;
	uint8_t bytes[CM2_TIMING_STATE_BYTES];

	bzero(&state, sizeof(state));
	state.next_start_tick = UINT64_C(0x0123456789abcdef);
	state.sections = 2;
	state.refresh_pending = true;
	state.pending[0] = make_record(CODE_14_TICKS, true, false, true);
	state.pending[1] = make_record(CODE_6_TICKS, false, true, false);
	cm2_timing_save(&state, bytes);
	for (size_t i = 0; i < sizeof(bytes); i++)
		TEST_CHECK(context, bytes[i] == expected[i],
		    "saved byte %zu is %u, expected %u", i, bytes[i],
		    expected[i]);
}

/*
 * Over random records every slot lasts 4 to 25 ticks, time only grows,
 * and a request waits only once one has arrived.
 */
static void
test_slot_bounds(test_context_t *context)
{
	cm2_timing_record_t records[CM2_ARRAY_MAX_SECTIONS];
	const cm2_timing_profile_t *profile;
	cm2_timing_state_t state;
	cm2_timing_slot_t slot;
	rng_t rng = { 2 };

	if (!init_state(context, 4, &state, &profile))
		return;
	for (int i = 0; i < 200000; i++) {
		uint64_t before = state.next_start_tick, length;
		uint8_t clocked = (uint8_t)(1 + rng_below(&rng, 15));

		for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
			records[s] = random_record(&rng);
		cm2_timing_slot(profile, &state, clocked, records, &slot);
		length = slot.end_tick - slot.start_tick;
		if (!TEST_REQUIRE(context, slot.start_tick == before &&
		    slot.end_tick == state.next_start_tick && length >= 4 &&
		    length <= LONGEST_SLOT_TICKS && slot.events.slots == 1,
		    "slot %d: %" PRIu64 " to %" PRIu64, i, slot.start_tick,
		    slot.end_tick))
			return;
		if (!TEST_REQUIRE(context, !state.refresh_pending ||
		    state.next_start_tick >= REFRESH_INTERVAL,
		    "slot %d: a request waits at %" PRIu64, i,
		    state.next_start_tick))
			return;
	}
}

/*
 * The worked examples of the jump's bound: a period of one 4-tick slot
 * that allows refresh, from tick 0. 55 periods end at 220, before the
 * request at 224; the 56th ends at it, sees it and is served, so the next
 * slot starts at 232. With a limit of 50, 13 periods apply: the 13th
 * begins at 48 and ends at 52.
 */
static void
test_period_examples(test_context_t *context)
{
	cm2_timing_record_t period[1][CM2_ARRAY_MAX_SECTIONS];
	const cm2_timing_profile_t *profile;
	cm2_timing_state_t state, start;
	cm2_timing_events_t events;
	uint64_t applied;

	if (!init_state(context, 1, &start, &profile))
		return;
	bzero(period, sizeof(period));
	period[0][0] = make_record(CODE_4_TICKS, false, false, false);

	state = start;
	applied = advance_periods(profile, &state, 1, period, 1, 55,
	    NO_LIMIT, &events);
	TEST_CHECK(context, applied == 55 && state.next_start_tick == 220 &&
	    !state.refresh_pending && events.refreshes == 0,
	    "55 periods: %" PRIu64 " to %" PRIu64, applied,
	    state.next_start_tick);

	state = start;
	applied = advance_periods(profile, &state, 1, period, 1, 56,
	    NO_LIMIT, &events);
	TEST_CHECK(context, applied == 56 && state.next_start_tick == 232 &&
	    events.refreshes == 1 && events.slots == 56 &&
	    events.ls_edges == 58, "56 periods: to %" PRIu64 ", %" PRIu64
	    " refreshes, %" PRIu64 " edges", state.next_start_tick,
	    events.refreshes, events.ls_edges);

	state = start;
	applied = advance_periods(profile, &state, 1, period, 1,
	    1000, 50, &events);
	TEST_CHECK(context, applied == 13 && state.next_start_tick == 52,
	    "limit 50: %" PRIu64 " periods to %" PRIu64, applied,
	    state.next_start_tick);

	state = start;
	applied = advance_periods(profile, &state, 1, period, 1, 0,
	    NO_LIMIT, &events);
	TEST_CHECK(context, applied == 0 && states_equal(&state, &start) &&
	    events.slots == 0, "zero periods changed something");
}

/*
 * One period of the exhaustive test, from every start within one refresh
 * interval, with and without a request waiting, under three limits: none,
 * one inside the first period, and one a few intervals on. A request
 * waits only once one has arrived, so starts with one waiting lie in the
 * second interval.
 */
static bool
compare_from_every_start(test_context_t *context,
    const cm2_timing_profile_t *profile, period_case_t *c, uint64_t *index)
{
	uint64_t interval = profile->refresh_interval_ticks;

	for (int pending = 0; pending <= 1; pending++) {
		uint64_t first = pending != 0 ? interval : 0;

		for (uint64_t start = first; start < first + interval;
		    start++) {
			const uint64_t limits[] = {
				NO_LIMIT, start + 1, start + 3 * interval + 5,
			};

			place_start(profile, &c->state, start, pending != 0);
			for (size_t l = 0; l < CM2_NITEMS(limits); l++) {
				c->limit_tick = limits[l];
				if (!compare_advance(context, profile, c,
				    "exhaustive", (*index)++))
					return (false);
			}
		}
	}
	return (true);
}

/*
 * Exhaustive over small ranges: refresh intervals short enough that
 * periods often end exactly at a request; every period of one or two
 * records drawn from five lengths with all eight flag combinations; and
 * each period from every start in an interval, both refresh states and
 * three limits.
 */
static void
test_period_advance_exhaustive(test_context_t *context)
{
	static const uint8_t codes[] = {
		CODE_4_TICKS, CODE_5_TICKS, CODE_6_TICKS, CODE_7_TICKS,
		CODE_14_TICKS,
	};
	static const uint32_t intervals[] = { 12, 20 };
	cm2_timing_record_t records[CM2_NITEMS(codes) * 8];
	uint32_t record_count = 0;
	uint64_t index = 0;

	for (size_t c = 0; c < CM2_NITEMS(codes); c++) {
		for (uint32_t flags = 0; flags < 8; flags++) {
			records[record_count] = make_record(codes[c],
			    (flags & 1) != 0, (flags & 2) != 0,
			    (flags & 4) != 0);
			record_count++;
		}
	}

	for (size_t v = 0; v < CM2_NITEMS(intervals); v++) {
		cm2_timing_profile_t profile =
		    profile_with_interval(intervals[v]);
		period_case_t c;

		blank_case(&c, 1);
		c.clocked = 1;
		c.max_periods = 25;

		/* Every period of one record. */
		c.p = 1;
		for (uint32_t first = 0; first < record_count; first++) {
			c.period[0][0] = records[first];
			satisfy_precondition(&c);
			if (!compare_from_every_start(context, &profile, &c,
			    &index))
				return;
		}

		/* Every period of two records. */
		c.p = 2;
		for (uint32_t first = 0; first < record_count; first++) {
			for (uint32_t second = 0; second < record_count;
			    second++) {
				c.period[0][0] = records[first];
				c.period[1][0] = records[second];
				satisfy_precondition(&c);
				if (!compare_from_every_start(context, &profile,
				    &c, &index))
					return;
			}
		}
	}
}

/* A random canonical case of the property test. */
static void
random_period_case(rng_t *rng, const cm2_timing_profile_t *profile,
    period_case_t *c)
{
	static const uint32_t section_counts[] = { 1, 2, 4 };
	uint64_t start, per_period_estimate;
	bool pending;

	blank_case(c, section_counts[rng_below(rng, 3)]);
	c->clocked = (uint8_t)(1 + rng_below(rng,
	    (UINT64_C(1) << c->state.sections) - 1));
	c->p = (uint32_t)(1 + rng_below(rng, CM2_ARRAY_PERIOD_MAX));
	for (uint32_t j = 0; j < c->p; j++) {
		for (uint32_t s = 0; s < c->state.sections; s++)
			c->period[j][s] = random_record(rng);
	}
	for (uint32_t s = 0; s < c->state.sections; s++)
		c->state.pending[s] = random_record(rng);
	satisfy_precondition(c);

	switch (rng_below(rng, 3)) {
	case 0:
		start = rng_below(rng, 1000);
		break;
	case 1:
		start = rng_below(rng, UINT64_C(1) << 40);
		break;
	default:
		/* Around the max tick, up to the latest restorable start. */
		start = tick_ceil(CM2_TIME_MAX_NS) + LONGEST_SLOT_TICKS -
		    rng_below(rng, (UINT64_C(1) << 20) + 1);
		break;
	}
	pending = rng_bool(rng);
	place_start(profile, &c->state, start,
	    pending && start >= profile->refresh_interval_ticks);

	switch (rng_below(rng, 20)) {
	case 0:
		c->max_periods = rng_below(rng, 100001);
		break;
	case 1:
	case 2:
		c->max_periods = rng_below(rng, 3);
		break;
	default:
		c->max_periods = rng_below(rng, 2000);
		break;
	}
	per_period_estimate = 10 * c->p;
	if (rng_bool(rng))
		c->limit_tick = NO_LIMIT;
	else
		c->limit_tick = start + rng_below(rng, per_period_estimate *
		    (c->max_periods + 2));
}

/*
 * Random machines of 1, 2 and 4 sections, random nonzero masks, random
 * periods of 1 to 32 records per clocked section, random pending records
 * in the unclocked sections, random starts, refresh states, counts up to
 * 10^5 and limits.
 */
static void
test_period_advance_random(test_context_t *context)
{
	const cm2_timing_profile_t *profile = cm2_timing_profile_lookup(1);
	rng_t rng = { 3 };

	for (uint64_t i = 0; i < 400; i++) {
		period_case_t c;

		random_period_case(&rng, profile, &c);
		if (!compare_advance(context, profile, &c, "random", i))
			return;
	}
}

/*
 * Periods that forbid refresh in every clocked slot, mostly with a
 * request waiting, which the advance jumps without a bound from the
 * requests: random machines and masks, periods of 1 to 4 records with
 * counts up to 2 * 10^5 and of up to 16 with counts up to 10^4, random
 * starts and limits. Unclocked sections may allow refresh; they must not
 * count.
 */
static void
test_period_advance_forbidding(test_context_t *context)
{
	const cm2_timing_profile_t *profile = cm2_timing_profile_lookup(1);
	rng_t rng = { 4 };

	for (uint64_t i = 0; i < 60; i++) {
		period_case_t c;
		bool long_run = i % 2 == 0;

		random_period_case(&rng, profile, &c);
		if (long_run)
			c.p = (uint32_t)(1 + rng_below(&rng, 4));
		for (uint32_t j = 0; j < c.p; j++) {
			for (uint32_t s = 0; s < c.state.sections; s++) {
				if ((c.clocked & (1u << s)) != 0)
					c.period[j][s].ref_cntl = true;
			}
		}
		satisfy_precondition(&c);
		c.state.refresh_pending = rng_below(&rng, 3) != 0 &&
		    c.state.next_start_tick >= profile->refresh_interval_ticks;
		c.max_periods = rng_below(&rng, long_run ? 200001 : 10001);
		if (rng_below(&rng, 3) == 0)
			c.limit_tick = c.state.next_start_tick +
			    rng_below(&rng, 10 * c.p * (c.max_periods + 2));
		else
			c.limit_tick = NO_LIMIT;
		if (!compare_advance(context, profile, &c, "forbidding", i))
			return;
	}
}

/* What a period advance returned, as the child process reports it. */
typedef struct advance_result {
	cm2_timing_state_t	state;
	cm2_timing_events_t	events;
	uint64_t		periods;
} advance_result_t;

/* Host seconds an unbounded advance may take before it counts as stuck. */
#define UNBOUNDED_ADVANCE_SECONDS	20

/*
 * Run one advance in a child process that the alarm kills after
 * UNBOUNDED_ADVANCE_SECONDS, so an advance that steps where it should
 * jump fails the test instead of hanging the suite. The child sends its
 * result through a pipe.
 */
static bool
advance_within_time(test_context_t *context,
    const cm2_timing_profile_t *profile, const period_case_t *c,
    advance_result_t *result, const char *label)
{
	advance_result_t received;
	ssize_t length;
	pid_t child;
	int status, ends[2];

	if (!TEST_REQUIRE(context, pipe(ends) == 0, "%s: no pipe", label))
		return (false);
	child = fork();
	if (!TEST_REQUIRE(context, child >= 0, "%s: no fork", label)) {
		close(ends[0]);
		close(ends[1]);
		return (false);
	}
	if (child == 0) {
		advance_result_t computed;

		close(ends[0]);
		alarm(UNBOUNDED_ADVANCE_SECONDS);
		computed.state = c->state;
		computed.periods = advance_periods(profile,
		    &computed.state, c->clocked, c->period, c->p,
		    c->max_periods, c->limit_tick, &computed.events);
		length = write(ends[1], &computed, sizeof(computed));
		_exit(length == (ssize_t)sizeof(computed) ? 0 : 1);
	}

	close(ends[1]);
	length = read(ends[0], &received, sizeof(received));
	close(ends[0]);
	if (waitpid(child, &status, 0) != child)
		status = -1;
	if (!TEST_REQUIRE(context, WIFEXITED(status) &&
	    WEXITSTATUS(status) == 0 && length == (ssize_t)sizeof(received),
	    "%s: the advance did not finish within %d s", label,
	    UNBOUNDED_ADVANCE_SECONDS))
		return (false);
	*result = received;
	return (true);
}

/*
 * Unbounded counts finish by jumps, in both jump cases. A period of one
 * 4-tick slot from tick s ends its k-th period at s + 4k, so the results
 * have a closed form:
 *
 * - forbidding refresh, 10^12 periods, from tick 0 with no request
 *   waiting (one jump to the first request, one stepped period, one
 *   jump) and from tick 224, the first request, with one waiting (one
 *   jump): the run ends 4 * 10^12 ticks on with a request waiting and no
 *   refresh;
 * - forbidding refresh, from the same two states, with a count of
 *   2^64 - 1 and no limit: the max tick, the first tick of 2^63 - 1 ns,
 *   is the implicit limit, so the run ends before the first period whose
 *   slot would begin at or after it;
 * - allowing refresh, with requests 2^31 ticks apart, 10^12 periods: the
 *   slot that ends at 2^31 serves the first request and the next starts
 *   at 2^31 + 8; every later block of (2^31 - 8) / 4 slots ends at the
 *   next request and serves it.
 */
static void
test_period_advance_unbounded(test_context_t *context)
{
	const cm2_timing_profile_t *profile = cm2_timing_profile_lookup(1);
	const uint64_t periods = UINT64_C(1000000000000);
	const uint64_t interval = UINT64_C(1) << 31;
	cm2_timing_profile_t sparse_profile = profile_with_interval(
	    (uint32_t)interval);
	uint64_t max_tick, block, full_blocks, rest;
	advance_result_t result;
	period_case_t c;

	blank_case(&c, 1);
	c.clocked = 1;
	c.p = 1;
	c.period[0][0] = make_record(CODE_4_TICKS, true, false, false);
	satisfy_precondition(&c);
	c.limit_tick = NO_LIMIT;
	c.max_periods = periods;
	for (int pending = 0; pending <= 1; pending++) {
		uint64_t start = pending != 0 ? REFRESH_INTERVAL : 0;

		place_start(profile, &c.state, start, pending != 0);
		if (!advance_within_time(context, profile, &c, &result,
		    "forbidding"))
			return;
		TEST_CHECK(context, result.periods == periods &&
		    result.state.next_start_tick == start + 4 * periods &&
		    result.state.refresh_pending &&
		    result.events.refreshes == 0 &&
		    result.events.slots == periods, "forbidding, pending %d: %"
		    PRIu64 " periods to %" PRIu64, pending, result.periods,
		    result.state.next_start_tick);
	}

	max_tick = tick_ceil(CM2_TIME_MAX_NS);
	c.max_periods = UINT64_MAX;
	for (int pending = 0; pending <= 1; pending++) {
		uint64_t start = pending != 0 ? REFRESH_INTERVAL : 0;

		place_start(profile, &c.state, start, pending != 0);
		if (!advance_within_time(context, profile, &c, &result,
		    "forbidding to the max tick"))
			return;
		/* Slots begin at start + 4k for every k with that below it. */
		TEST_CHECK(context, result.periods ==
		    (max_tick - start + 3) / 4 &&
		    result.state.next_start_tick == start +
		    4 * result.periods && result.state.refresh_pending,
		    "to the max tick %" PRIu64 ", pending %d: %" PRIu64
		    " periods to %" PRIu64, max_tick, pending, result.periods,
		    result.state.next_start_tick);
	}

	c.period[0][0] = make_record(CODE_4_TICKS, false, false, false);
	satisfy_precondition(&c);
	place_start(&sparse_profile, &c.state, 0, false);
	c.max_periods = periods;
	if (!advance_within_time(context, &sparse_profile, &c, &result,
	    "allowing"))
		return;
	block = (interval - REFRESH_TICKS) / 4;
	full_blocks = (periods - interval / 4) / block;
	rest = (periods - interval / 4) % block;
	TEST_CHECK(context, result.periods == periods &&
	    result.state.next_start_tick == interval + REFRESH_TICKS +
	    full_blocks * interval + 4 * rest &&
	    result.events.refreshes == 1 + full_blocks,
	    "allowing: %" PRIu64 " periods to %" PRIu64 ", %" PRIu64
	    " refreshes", result.periods, result.state.next_start_tick,
	    result.events.refreshes);
}

/*
 * The cases always included: every slot forbidding refresh, so requests
 * merge for the whole run; a limit inside the first period; a period that
 * ends exactly at a request; and a period with a synchronized slot from
 * each nonzero phase, whose first period is longer or shorter than the
 * steady ones that follow.
 */
static void
test_period_advance_included(test_context_t *context)
{
	const cm2_timing_profile_t *profile = cm2_timing_profile_lookup(1);
	period_case_t c;

	/*
	 * Forbidding for the whole run, 2 * 10^5 periods, starting at tick 3
	 * with no request waiting and at tick 227 with one waiting.
	 */
	blank_case(&c, 1);
	c.clocked = 1;
	c.p = 2;
	c.period[0][0] = make_record(CODE_5_TICKS, true, false, false);
	c.period[1][0] = make_record(CODE_7_TICKS, true, false, true);
	satisfy_precondition(&c);
	c.max_periods = 200000;
	c.limit_tick = NO_LIMIT;
	for (int pending = 0; pending <= 1; pending++) {
		place_start(profile, &c.state, pending != 0 ? 227 : 3,
		    pending != 0);
		(void)compare_advance(context, profile, &c, "forbidding",
		    (uint64_t)pending);
	}

	/*
	 * A limit inside the first period: from tick 3 its slots begin at 3
	 * and 8, so with a limit of 5 its last slot begins after the limit
	 * and nothing applies.
	 */
	place_start(profile, &c.state, 3, false);
	c.limit_tick = 5;
	c.max_periods = 10;
	if (compare_advance(context, profile, &c, "first-period limit", 0)) {
		cm2_timing_events_t events;
		cm2_timing_state_t state = c.state;

		TEST_CHECK(context, advance_periods(profile, &state, c.clocked,
		    c.period, c.p, c.max_periods, c.limit_tick, &events) == 0 &&
		    states_equal(&state, &c.state) && events.slots == 0,
		    "a limit inside the first period applied a period");
	}

	/*
	 * Periods of 4 + 7 + 5 = 16 ticks from tick 0 end at 16k; the 14th
	 * ends exactly at the request at 224.
	 */
	blank_case(&c, 1);
	c.clocked = 1;
	c.p = 3;
	c.period[0][0] = make_record(CODE_7_TICKS, false, false, false);
	c.period[1][0] = make_record(CODE_5_TICKS, false, false, false);
	c.period[2][0] = make_record(CODE_4_TICKS, false, false, false);
	satisfy_precondition(&c);
	place_start(profile, &c.state, 0, false);
	c.limit_tick = NO_LIMIT;
	for (uint64_t n = 13; n <= 15; n++) {
		c.max_periods = n;
		(void)compare_advance(context, profile, &c, "exact request", n);
	}

	/*
	 * A 5-tick slot, then a synchronized 5-tick slot: from any phase the
	 * period ends on an LS edge, so every period after the first starts
	 * at phase 0, and from a nonzero phase the first differs from them.
	 */
	blank_case(&c, 2);
	c.clocked = 0x3;
	c.p = 2;
	c.period[0][0] = make_record(CODE_5_TICKS, false, true, false);
	c.period[0][1] = make_record(CODE_4_TICKS, false, false, true);
	c.period[1][0] = make_record(CODE_5_TICKS, false, false, false);
	c.period[1][1] = make_record(CODE_6_TICKS, false, false, false);
	satisfy_precondition(&c);
	c.limit_tick = NO_LIMIT;
	c.max_periods = 3000;
	for (uint64_t phase = 1; phase < 4; phase++) {
		place_start(profile, &c.state, 4000 + phase, false);
		(void)compare_advance(context, profile, &c,
		    "synchronized first period", phase);
	}
}

/*
 * The refresh model's overhead: one 8-tick refresh per 224 ticks, 3.57%,
 * against the 3.5% the IMP manual gives for a rev 3 Nexus [IMP p. 19].
 * Over whole intervals of a 4-tick loop the measured share is exactly
 * 8/224, within a tenth of a percentage point of IMP's figure. The first
 * interval holds 56 slots; every later one 54 slots and a refresh.
 */
static void
test_pinned_refresh_overhead(test_context_t *context)
{
	const cm2_timing_profile_t *profile;
	cm2_timing_record_t period[1][CM2_ARRAY_MAX_SECTIONS];
	cm2_timing_events_t events;
	cm2_timing_state_t state;
	uint64_t start, span;

	if (!init_state(context, 1, &state, &profile))
		return;
	bzero(period, sizeof(period));
	period[0][0] = make_record(CODE_4_TICKS, false, false, false);
	(void)advance_periods(profile, &state, 1, period, 1, 56,
	    NO_LIMIT, &events);
	start = state.next_start_tick;
	(void)advance_periods(profile, &state, 1, period, 1,
	    54 * 1000, NO_LIMIT, &events);
	span = state.next_start_tick - start;
	TEST_CHECK(context, span == 224 * 1000 && events.refreshes == 1000 &&
	    events.refreshes * profile->refresh_ticks * 224 == span * 8,
	    "1,000 intervals: %" PRIu64 " ticks, %" PRIu64 " refreshes", span,
	    events.refreshes);
	TEST_CHECK(context, profile->refresh_ticks * 10000 /
	    profile->refresh_interval_ticks >= 350 &&
	    profile->refresh_ticks * 10000 / profile->refresh_interval_ticks <
	    360, "overhead %u/%u is not within 0.1 of 3.5%%",
	    (unsigned int)profile->refresh_ticks,
	    (unsigned int)profile->refresh_interval_ticks);
}

/*
 * TMC's 1991 performance-monitor clock test, as the model sees it
 * [research survey 33, findings 10 and 11]. For each of nine
 * CLK-CNTL codes, every defined one but the 12-tick code, which TMC's
 * test leaves out, the test runs 4 * 1,000 words of N ticks that allow
 * refresh and reads the monitor in real-time mode, which counts once per
 * LS edge, every 4 ticks. It accepts the count T only within
 *
 *	N * 1000 + 2R - 16 <= T <= N * 1000 + 3R + 16,
 *
 * where R is the refresh count of an equal run in refresh mode, so each
 * refresh must add 2 to 3 counts, 8 to 12 ticks. The test's expectations
 * are TMC's, not a measurement, and the record reads both the rate and
 * the band as inferences; so is this pin. The model's run is
 * deterministic, so the refresh count of the same run serves as R.
 */
static void
test_pinned_clock_test(test_context_t *context)
{
	/* The tick count each tested code has [uwdefs CLK CNTL]. */
	static const struct {
		uint32_t	ticks;
		uint8_t		code;
	} tested[] = {
		{ 4, 0 }, { 5, 5 }, { 6, 4 }, { 7, 7 }, { 8, 8 },
		{ 9, 13 }, { 10, 12 }, { 11, 15 }, { 14, 14 },
	};
	const uint64_t count = 1000;	/* the test's COUNT */
	const uint64_t slack = 16;	/* the counts the test tolerates */

	for (size_t t = 0; t < CM2_NITEMS(tested); t++) {
		const cm2_timing_profile_t *profile;
		cm2_timing_record_t word;
		cm2_timing_state_t state;
		cm2_timing_slot_t slot;
		uint64_t real_time = 0, refreshes = 0, cycles;

		if (!init_state(context, 1, &state, &profile))
			return;
		if (!TEST_REQUIRE(context,
		    profile->clk_ticks[tested[t].code] == tested[t].ticks,
		    "code %u lasts %u ticks, not %" PRIu32,
		    (unsigned int)tested[t].code,
		    (unsigned int)profile->clk_ticks[tested[t].code],
		    tested[t].ticks))
			return;

		/* Every slot of the run, the first too, is one of the words. */
		word = make_record(tested[t].code, false, false, false);
		state.pending[0] = word;
		for (uint64_t i = 0; i < 4 * count; i++) {
			(void)step_one(profile, &state, word, &slot);
			real_time += slot.events.ls_edges;
			refreshes += slot.events.refreshes;
		}

		/*
		 * With R at or below the slack, IMP's 4-tick refresh, one
		 * count each, would pass too; the band rejects it only above.
		 */
		TEST_CHECK(context, refreshes > slack, "%" PRIu32 "-tick "
		    "words: %" PRIu64 " refreshes do not constrain the cost",
		    tested[t].ticks, refreshes);
		cycles = tested[t].ticks * count;
		TEST_CHECK(context,
		    real_time + slack >= cycles + 2 * refreshes &&
		    real_time <= cycles + 3 * refreshes + slack,
		    "%" PRIu32 "-tick words: real time %" PRIu64 " with R = %"
		    PRIu64 " is outside the clock test's band",
		    tested[t].ticks, real_time, refreshes);
	}
}

/*
 * Four ticks per CM clock period [manual 9.1]: a loop of 4-tick slots
 * crosses one LS edge per slot.
 */
static void
test_pinned_ticks_per_ls_period(test_context_t *context)
{
	const cm2_timing_profile_t *profile;
	cm2_timing_state_t state;
	cm2_timing_slot_t slot;

	TEST_CHECK(context, CM2_TICKS_PER_LS_PERIOD == 4, "ticks per LS "
	    "period %u", CM2_TICKS_PER_LS_PERIOD);
	if (!init_state(context, 1, &state, &profile))
		return;
	for (int i = 0; i < 20; i++) {
		(void)step_one(profile, &state,
		    make_record(CODE_4_TICKS, true, false, false), &slot);
		TEST_CHECK(context, slot.events.ls_edges == 1,
		    "slot %d crossed %" PRIu64 " edges", i,
		    slot.events.ls_edges);
	}
}

/*
 * The synthetic bit-serial add loop of the companion (section 3.13):
 * LOADB 4 ticks, LOADA 4, STORE 7 by the assembler's rule, 15 per bit on
 * one page. On two pages the LOADB and the LOADA each open a row, page
 * faults of 8 ticks, and a bit takes 23 [manual 9.1's estimate]. Refresh
 * is forbidden so that the cycles alone are counted; stepping and the
 * period advance agree.
 */
static void
test_pinned_add_loop(test_context_t *context)
{
	cm2_timing_record_t one_page[3][CM2_ARRAY_MAX_SECTIONS];
	cm2_timing_record_t two_pages[3][CM2_ARRAY_MAX_SECTIONS];
	const cm2_timing_profile_t *profile;
	cm2_timing_state_t state, start;
	cm2_timing_events_t events;

	if (!init_state(context, 1, &start, &profile))
		return;
	bzero(one_page, sizeof(one_page));
	one_page[0][0] = make_record(CODE_4_TICKS, true, false, false);
	one_page[1][0] = make_record(CODE_4_TICKS, true, false, false);
	one_page[2][0] = make_record(CODE_7_TICKS, true, false, false);
	bzero(two_pages, sizeof(two_pages));
	two_pages[0][0] = make_record(CODE_4_TICKS, true, false, true);
	two_pages[1][0] = make_record(CODE_4_TICKS, true, false, true);
	two_pages[2][0] = make_record(CODE_7_TICKS, true, false, false);

	state = start;
	state.pending[0] = one_page[2][0];
	(void)advance_periods(profile, &state, 1, one_page, 3, 32,
	    NO_LIMIT, &events);
	TEST_CHECK(context, state.next_start_tick == 15 * 32 &&
	    events.refreshes == 0, "one page: 32 bits in %" PRIu64 " ticks",
	    state.next_start_tick);

	state = start;
	state.pending[0] = two_pages[2][0];
	(void)advance_periods(profile, &state, 1, two_pages, 3, 32,
	    NO_LIMIT, &events);
	TEST_CHECK(context, state.next_start_tick == 23 * 32 &&
	    events.page_faults[0] == 64, "two pages: 32 bits in %" PRIu64
	    " ticks, %" PRIu64 " faults", state.next_start_tick,
	    events.page_faults[0]);
}

static void
sink_put(byte_sink_t *sink, const void *bytes, size_t length)
{
	uint8_t *grown;
	size_t capacity;

	if (sink->failed)
		return;
	if (length > sink->capacity - sink->length) {
		capacity = sink->capacity == 0 ? 4096 : sink->capacity;
		while (length > capacity - sink->length)
			capacity *= 2;
		grown = realloc(sink->bytes, capacity);
		if (grown == NULL) {
			sink->failed = true;
			return;
		}
		sink->bytes = grown;
		sink->capacity = capacity;
	}
	memcpy(sink->bytes + sink->length, bytes, length);
	sink->length += length;
}

/* A value as eight bytes, least significant first. */
static void
sink_u64(byte_sink_t *sink, uint64_t value)
{
	uint8_t bytes[8];

	for (int i = 0; i < 8; i++)
		bytes[i] = (uint8_t)(value >> (8 * i));
	sink_put(sink, bytes, sizeof(bytes));
}

/* The schema writer's sink into a byte sink. */
static void
sink_bytes(void *self, const uint8_t *bytes, size_t length)
{
	sink_put(self, bytes, length);
}

/* A state as its saved form, which holds every field. */
static void
sink_state(byte_sink_t *sink, const cm2_timing_state_t *state)
{
	cm2_schema_writer_t writer = { sink_bytes, sink };

	cm2_timing_state_encode(state, NULL, &writer);
}

static void
sink_events(byte_sink_t *sink, const cm2_timing_events_t *events)
{
	sink_u64(sink, events->slots);
	sink_u64(sink, events->ls_edges);
	sink_u64(sink, events->refreshes);
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
		sink_u64(sink, events->page_faults[s]);
}

/*
 * The serialized profile: the members of CM2_TIMING_PROFILE_MEMBERS in
 * order, scalars as eight bytes least significant first, the name as its
 * length and bytes, tables as their bytes. The serialization expands the
 * list the structure is made from, so every member is in the digest.
 */
static void
serialize_profile(byte_sink_t *sink, const cm2_timing_profile_t *profile)
{
#define SCALAR(type, member)						\
	sink_u64(sink, profile->member);
#define STRING(member)							\
	sink_u64(sink, strlen(profile->member));			\
	sink_put(sink, profile->member, strlen(profile->member));
#define TABLE(type, member, count)					\
	_Static_assert(sizeof(type) == 1,				\
	    "a table of wider entries needs a byte order");		\
	sink_put(sink, profile->member, sizeof(profile->member));
	CM2_TIMING_PROFILE_MEMBERS(SCALAR, STRING, TABLE)
#undef TABLE
#undef STRING
#undef SCALAR
}

/* One slot of the corpus: its inputs' result and the state after it. */
static void
corpus_slot(byte_sink_t *sink, const cm2_timing_profile_t *profile,
    cm2_timing_state_t *state, uint8_t clocked,
    const cm2_timing_record_t records[CM2_ARRAY_MAX_SECTIONS])
{
	cm2_timing_slot_t slot;

	cm2_timing_slot(profile, state, clocked, records, &slot);
	sink_u64(sink, slot.start_tick);
	sink_u64(sink, slot.end_tick);
	sink_events(sink, &slot.events);
	sink_state(sink, state);
}

static void
corpus_conversion(byte_sink_t *sink, uint64_t value)
{
	cm2_status_t status;
	uint64_t result;

	result = 0;
	status = cm2_time_ns_ceil(value, CLOCK_7MHZ, &result, NULL);
	sink_u64(sink, (uint64_t)status);
	sink_u64(sink, result);
	result = 0;
	status = cm2_time_ns_after(value, CLOCK_7MHZ, &result, NULL);
	sink_u64(sink, (uint64_t)status);
	sink_u64(sink, result);
	result = 0;
	status = cm2_time_tick_ceil(value, CLOCK_7MHZ, &result, NULL);
	sink_u64(sink, (uint64_t)status);
	sink_u64(sink, result);
}

/*
 * A period advance of the behavioural corpus: random machines, masks,
 * periods and records, starts near tick 0, anywhere below 2^40 and around
 * the max tick, counts below 5,000, and limits. The corpus has its own
 * generator, so that tuning the property tests' cases cannot re-pin its
 * digest; changing this one does. Its periods hold 1 to
 * CORPUS_PERIOD_MAX records, a constant of the corpus rather than the
 * array's longest period, so that raising that limit leaves the corpus
 * and its digest as they are.
 */
#define CORPUS_PERIOD_MAX	16
_Static_assert(CORPUS_PERIOD_MAX <= CM2_ARRAY_PERIOD_MAX,
    "the corpus's periods fit the period advance's limit");

static void
corpus_period_case(rng_t *rng, const cm2_timing_profile_t *profile,
    period_case_t *c)
{
	static const uint32_t section_counts[] = { 1, 2, 4 };
	uint64_t start;
	bool pending;

	blank_case(c, section_counts[rng_below(rng, 3)]);
	c->clocked = (uint8_t)(1 + rng_below(rng,
	    (UINT64_C(1) << c->state.sections) - 1));
	c->p = (uint32_t)(1 + rng_below(rng, CORPUS_PERIOD_MAX));
	for (uint32_t j = 0; j < c->p; j++) {
		for (uint32_t s = 0; s < c->state.sections; s++)
			c->period[j][s] = random_record(rng);
	}
	for (uint32_t s = 0; s < c->state.sections; s++)
		c->state.pending[s] = random_record(rng);
	satisfy_precondition(c);

	switch (rng_below(rng, 3)) {
	case 0:
		start = rng_below(rng, 1000);
		break;
	case 1:
		start = rng_below(rng, UINT64_C(1) << 40);
		break;
	default:
		start = tick_ceil(CM2_TIME_MAX_NS) - (UINT64_C(1) << 16) +
		    rng_below(rng, (UINT64_C(1) << 16) + 21);
		break;
	}
	pending = rng_bool(rng);
	place_start(profile, &c->state, start,
	    pending && start >= profile->refresh_interval_ticks);
	c->max_periods = rng_below(rng, 5000);
	if (rng_bool(rng))
		c->limit_tick = NO_LIMIT;
	else
		c->limit_tick = start + rng_below(rng, 10 * c->p *
		    (c->max_periods + 2));
}

/*
 * The behavioural corpus: every defined code with every flag combination
 * from every phase, both refresh states and starts at and around a
 * request; random shared slots; random period advances, periods that end
 * exactly at a request among them; conversions at integral and
 * nonintegral boundaries; and the FEBI's and Nexus's parameters. Its
 * generator is part of the pinned digest: changing it re-pins the digest.
 */
static void
build_behavior_corpus(byte_sink_t *sink, const cm2_timing_profile_t *profile)
{
	cm2_timing_record_t records[CM2_ARRAY_MAX_SECTIONS];
	uint64_t interval = profile->refresh_interval_ticks;
	cm2_timing_state_t state;
	rng_t rng = { UINT64_C(0x636d322d636f7374) };	/* "cm2-cost" */

	/* Every code and flags, from starts 1 to 24 ticks before a request. */
	for (size_t c = 0; c < CM2_NITEMS(defined_codes); c++) {
		for (uint32_t flags = 0; flags < 8; flags++) {
			for (uint64_t before = 1; before <= 24; before++) {
				for (int pending = 0; pending <= 1; pending++) {
					blank_state(&state, 1);
					place_start(profile, &state,
					    10 * interval - before,
					    pending != 0);
					state.pending[0] = make_record(
					    defined_codes[c], (flags & 1) != 0,
					    (flags & 2) != 0, (flags & 4) != 0);
					bzero(records, sizeof(records));
					records[0] = random_record(&rng);
					corpus_slot(sink, profile, &state, 1,
					    records);
				}
			}
		}
	}

	/* Random shared slots, run in sequences. */
	for (int sequence = 0; sequence < 40; sequence++) {
		static const uint32_t section_counts[] = { 1, 2, 4 };
		uint64_t start;
		bool pending;

		blank_state(&state, section_counts[rng_below(&rng, 3)]);
		for (uint32_t s = 0; s < state.sections; s++)
			state.pending[s] = random_record(&rng);
		start = rng_below(&rng, 1u << 30);
		pending = rng_bool(&rng);
		place_start(profile, &state, start,
		    pending && start >= interval);
		for (int i = 0; i < 200; i++) {
			uint8_t clocked = (uint8_t)(1 + rng_below(&rng,
			    (UINT64_C(1) << state.sections) - 1));

			bzero(records, sizeof(records));
			for (uint32_t s = 0; s < state.sections; s++)
				records[s] = random_record(&rng);
			corpus_slot(sink, profile, &state, clocked, records);
		}
	}

	/* Random period advances. */
	for (int i = 0; i < 300; i++) {
		cm2_timing_events_t events;
		period_case_t c;
		uint64_t applied;

		corpus_period_case(&rng, profile, &c);
		applied = advance_periods(profile, &c.state,
		    c.clocked, c.period, c.p, c.max_periods, c.limit_tick,
		    &events);
		sink_u64(sink, applied);
		sink_state(sink, &c.state);
		sink_events(sink, &events);
	}

	/* Periods of 16 ticks from tick 0, the 7th ending at the request. */
	for (uint64_t n = 0; n < 16; n++) {
		cm2_timing_record_t period[3][CM2_ARRAY_MAX_SECTIONS];
		cm2_timing_events_t events;

		bzero(period, sizeof(period));
		period[0][0] = make_record(CODE_7_TICKS, false, false, false);
		period[1][0] = make_record(CODE_5_TICKS, false, false, false);
		period[2][0] = make_record(CODE_4_TICKS, false, false, false);
		blank_state(&state, 1);
		state.pending[0] = period[2][0];
		place_start(profile, &state, 0, false);
		sink_u64(sink, advance_periods(profile, &state, 1,
		    period, 3, n, NO_LIMIT, &events));
		sink_state(sink, &state);
		sink_events(sink, &events);
	}

	/* Conversions: every small value and random ones. */
	for (uint64_t value = 0; value < 2000; value++)
		corpus_conversion(sink, value);
	for (int i = 0; i < 1000; i++) {
		uint64_t value = rng_next(&rng);
		uint64_t shift = rng_below(&rng, 64);

		corpus_conversion(sink, value >> shift);
	}
	corpus_conversion(sink, UINT64_MAX);

	/* The FEBI's and the Nexus's parameters. */
	for (uint32_t code = 0; code < 16; code++) {
		sink_u64(sink, cm2_timing_hbus_limit_ns(profile, code, false));
		sink_u64(sink, cm2_timing_hbus_limit_ns(profile, code, true));
	}
	sink_u64(sink, cm2_timing_eeprom_write_ns(profile));
	for (uint32_t code = 0; code < 4; code++)
		sink_u64(sink, cm2_timing_clock_request_ok(profile, CLOCK_7MHZ,
		    code) ? 1 : 0);
}

/*
 * The two digests pinned beside each version of the version table. A
 * changed parameter changes the profile digest; a changed rule changes
 * the behavioural digest even when no parameter moved.
 *
 * An ordinary version, numbered below CM2_TIMING_RESEARCH_VERSION_MIN,
 * freezes once a kept recording names it: one that a release writes, or
 * one that a dated research record cites, since such a record is never
 * edited and the version it cites must keep its meaning. Before that, a
 * calibration change re-pins both digests in place under the same
 * number. After it, any change that could change one of the version's
 * results takes a new number, and only two changes re-pin a frozen
 * version under its own: a fix of an implementation that departed from
 * what the version specifies, which re-pins the behavioural digest, and
 * the removal of a profile member from which nothing is computed, which
 * re-pins the profile digest alone and leaves every result as it was.
 *
 * Numbers from CM2_TIMING_RESEARCH_VERSION_MIN up belong to research
 * builds alone. Each such version is reproduced by the research build
 * that made it, from the commit and the change its record names, never
 * by cm2's tree: the version table holds none (test_version_table), and
 * no pair is pinned for one.
 */
typedef struct pinned_version {
	uint32_t	 version;
	const char	*profile_sha256;
	const char	*behavior_sha256;
} pinned_version_t;

static const pinned_version_t pinned_versions[] = {
	{
		1,
		"6b389125e2f1a32d0708570c6308fcb8"
		    "a1871a359b1e511d302d3c74d8f7cb5b",
		"5f609d7f5d5ed6de59ac9a91100d59fb"
		    "968300ac8e56925aefac8ae76a812a31",
	},
};

/* The pair pinned for version, or NULL when none is. */
static const pinned_version_t *
find_pinned_version(uint32_t version)
{
	for (size_t i = 0; i < CM2_NITEMS(pinned_versions); i++) {
		if (pinned_versions[i].version == version)
			return (&pinned_versions[i]);
	}
	return (NULL);
}

/*
 * Every pinned pair names a version the version table holds: a pair for
 * a version the build lacks pins nothing, and a digest test that walked
 * the pairs instead of the table would pass it.
 */
static void
check_pins_name_table_versions(test_context_t *context)
{
	for (size_t i = 0; i < CM2_NITEMS(pinned_versions); i++)
		TEST_CHECK(context, cm2_timing_profile_lookup(
		    pinned_versions[i].version) != NULL, "version %" PRIu32
		    " has pinned digests but is not in the version table",
		    pinned_versions[i].version);
}

static bool
digest_matches(test_context_t *context, const byte_sink_t *sink,
    const char *expected, const char *what, uint32_t version)
{
	char hex[CM2_SHA256_HEX_SIZE];
	cm2_sha256_digest_t digest;

	if (!TEST_REQUIRE(context, !sink->failed, "out of memory for the %s "
	    "corpus", what))
		return (false);
	cm2_sha256(sink->bytes, sink->length, context->fastpaths, &digest);
	cm2_sha256_format_hex(&digest, hex);
	return (TEST_REQUIRE(context, strcmp(hex, expected) == 0,
	    "version %" PRIu32 " %s digest %s, pinned %s", version, what, hex,
	    expected));
}

/*
 * Each entry of the version table has its profile digest pinned, so an
 * unpinned profile, an experimental one among them, cannot pass.
 */
static void
test_timing_profile_digest(test_context_t *context)
{
	const cm2_timing_profile_t *profile;

	for (size_t i = 0; (profile = cm2_timing_profile_at(i)) != NULL; i++) {
		const pinned_version_t *pinned =
		    find_pinned_version(profile->version);
		byte_sink_t sink = { NULL, 0, 0, false };

		if (!TEST_REQUIRE(context, pinned != NULL, "version %" PRIu32
		    " of the version table has no pinned digests",
		    profile->version))
			continue;
		serialize_profile(&sink, profile);
		(void)digest_matches(context, &sink, pinned->profile_sha256,
		    "profile", profile->version);
		free(sink.bytes);
	}
	check_pins_name_table_versions(context);
}

/*
 * Each entry of the version table gives its pinned behavioural digest on
 * the corpus, so a rule change cannot pass under an old number.
 */
static void
test_timing_behavior_digest(test_context_t *context)
{
	const cm2_timing_profile_t *profile;

	for (size_t i = 0; (profile = cm2_timing_profile_at(i)) != NULL; i++) {
		const pinned_version_t *pinned =
		    find_pinned_version(profile->version);
		byte_sink_t sink = { NULL, 0, 0, false };

		if (!TEST_REQUIRE(context, pinned != NULL, "version %" PRIu32
		    " of the version table has no pinned digests",
		    profile->version))
			continue;
		build_behavior_corpus(&sink, profile);
		(void)digest_matches(context, &sink, pinned->behavior_sha256,
		    "behavioural", profile->version);
		free(sink.bytes);
	}
	check_pins_name_table_versions(context);
}

static const test_case_t cases[] = {
	TEST_CASE(test_conversion_values),
	TEST_CASE(test_conversion_round_trips),
	TEST_CASE(test_conversion_limits),
	TEST_CASE(test_max_tick_clocks),
	TEST_CASE(test_access_cut),
	TEST_CASE(test_visibility_and_waits),
	TEST_CASE(test_deadlines),
	TEST_CASE(test_events),
	TEST_CASE(test_frontend_parameters),
	TEST_CASE(test_init),
	TEST_CASE(test_profile_matches_field_table),
	TEST_CASE(test_version_table),
	TEST_CASE(test_hbus_and_eeprom),
	TEST_CASE(test_clock_select),
	TEST_CASE(test_slot_lengths),
	TEST_CASE(test_slot_page_fault),
	TEST_CASE(test_slot_sync),
	TEST_CASE(test_slot_refresh),
	TEST_CASE(test_refresh_example),
	TEST_CASE(test_sections),
	TEST_CASE(test_halted_time),
	TEST_CASE(test_reset_word_pending),
	TEST_CASE(test_restore),
	TEST_CASE(test_saved_form_layout),
	TEST_CASE(test_slot_bounds),
	TEST_CASE(test_period_examples),
	TEST_CASE(test_period_advance_exhaustive),
	TEST_CASE(test_period_advance_random),
	TEST_CASE(test_period_advance_forbidding),
	TEST_CASE(test_period_advance_unbounded),
	TEST_CASE(test_period_advance_included),
	TEST_CASE(test_pinned_refresh_overhead),
	TEST_CASE(test_pinned_clock_test),
	TEST_CASE(test_pinned_ticks_per_ls_period),
	TEST_CASE(test_pinned_add_loop),
	TEST_CASE(test_timing_profile_digest),
	TEST_CASE(test_timing_behavior_digest),
};

int
main(void)
{
	return (test_main("timing", cases, CM2_NITEMS(cases)));
}

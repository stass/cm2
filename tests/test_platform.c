/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Platform-layer tests: address-space reservation and page commitment,
 * threads with mutexes and condition variables (run under ThreadSanitizer
 * by make check-tsan), the host clock and host random bytes.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "harness.h"
#include "platform/platform.h"

#define WORKER_COUNT		8
#define INCREMENTS_PER_WORKER	20000
#define PING_PONG_ROUNDS	2000

static void
test_page_size(test_context_t *context)
{
	size_t page_size = cm2_vm_page_size();

	TEST_CHECK(context, page_size >= 4096 &&
	    (page_size & (page_size - 1)) == 0,
	    "page size %zu is not a power of two of at least 4096", page_size);
}

/*
 * Reserve far more address space than will be touched, use one page in
 * the middle, give it back, and see that it reads as zero when committed
 * again.
 */
static void
test_reserve_commit_decommit(test_context_t *context)
{
	size_t page_size, reserved, middle;
	cm2_vm_region_t region;
	cm2_error_t error;

	page_size = cm2_vm_page_size();
	reserved = (size_t)1 << 32;
	middle = reserved / 2;

	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, cm2_vm_reserve(reserved, &region,
	    &error), CM2_OK, &error))
		return;
	TEST_CHECK(context, region.size == reserved, "region size %zu",
	    region.size);

	if (!TEST_REQUIRE_STATUS(context, cm2_vm_commit(&region, middle,
	    page_size, &error), CM2_OK, &error))
		goto release;
	TEST_CHECK(context, region.base[middle] == 0 &&
	    region.base[middle + page_size - 1] == 0,
	    "committed page is not zero");
	memset(region.base + middle, 0xa5, page_size);

	if (!TEST_REQUIRE_STATUS(context, cm2_vm_decommit(&region, middle,
	    page_size, &error), CM2_OK, &error))
		goto release;
	if (!TEST_REQUIRE_STATUS(context, cm2_vm_commit(&region, middle,
	    page_size, &error), CM2_OK, &error))
		goto release;
	TEST_CHECK(context, region.base[middle] == 0 &&
	    region.base[middle + page_size - 1] == 0,
	    "recommitted page kept its old contents");

release:
	cm2_vm_release(&region);
	TEST_CHECK(context, region.base == NULL && region.size == 0,
	    "released region still describes memory");
}

static void
test_bad_ranges(test_context_t *context)
{
	size_t page_size = cm2_vm_page_size();
	cm2_vm_region_t region;
	cm2_error_t error;

	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, cm2_vm_reserve(0, &region, &error),
	    CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_vm_reserve(page_size + 1, &region,
	    &error), CM2_ERR_INVALID, &error);

	/* More address space than any host has fails cleanly. */
	TEST_CHECK_STATUS(context, cm2_vm_reserve(SIZE_MAX / page_size *
	    page_size, &region, &error), CM2_ERR_NOMEM, &error);

	if (!TEST_REQUIRE_STATUS(context, cm2_vm_reserve(4 * page_size,
	    &region, &error), CM2_OK, &error))
		return;
	TEST_CHECK_STATUS(context, cm2_vm_commit(&region, 1, page_size,
	    &error), CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_vm_commit(&region, 0, 0, &error),
	    CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_vm_commit(&region, 3 * page_size,
	    2 * page_size, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_vm_commit(&region, 8 * page_size,
	    page_size, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_vm_decommit(&region, page_size + 1,
	    page_size, &error), CM2_ERR_INVALID, &error);
	/* offset + length would wrap around: still rejected. */
	TEST_CHECK_STATUS(context, cm2_vm_decommit(&region, page_size,
	    SIZE_MAX / page_size * page_size, &error), CM2_ERR_INVALID,
	    &error);
	cm2_vm_release(&region);
}

typedef struct shared_counter {
	cm2_mutex_t	mutex;
	uint64_t	value;
} shared_counter_t;

static void
increment_many(void *argument)
{
	shared_counter_t *counter = argument;

	for (int i = 0; i < INCREMENTS_PER_WORKER; i++) {
		cm2_mutex_lock(&counter->mutex);
		counter->value++;
		cm2_mutex_unlock(&counter->mutex);
	}
}

static void
test_threads_share_a_mutex(test_context_t *context)
{
	cm2_thread_t workers[WORKER_COUNT];
	shared_counter_t counter;
	cm2_error_t error;
	int started;

	cm2_error_clear(&error);
	counter.value = 0;
	if (!TEST_REQUIRE_STATUS(context, cm2_mutex_init(&counter.mutex,
	    &error), CM2_OK, &error))
		return;

	for (started = 0; started < WORKER_COUNT; started++) {
		if (cm2_thread_start(&workers[started], increment_many,
		    &counter, &error) != CM2_OK)
			break;
	}
	TEST_CHECK(context, started == WORKER_COUNT,
	    "started %d of %d threads: %s", started, WORKER_COUNT,
	    error.message);
	for (int i = 0; i < started; i++)
		cm2_thread_join(&workers[i]);

	TEST_CHECK(context, counter.value ==
	    (uint64_t)started * INCREMENTS_PER_WORKER,
	    "counter %llu after %d threads", (unsigned long long)counter.value,
	    started);
	cm2_mutex_destroy(&counter.mutex);
}

/*
 * Two threads take turns: each waits on the condition variable until the
 * turn is its own, then passes it on. Lost wake-ups would hang the test.
 */
typedef struct ping_pong {
	cm2_mutex_t	mutex;
	cm2_cond_t	turn_changed;
	int		turn;		/* 0 or 1: whose move it is */
	int		moves;		/* moves made so far */
} ping_pong_t;

static void
play_moves(ping_pong_t *game, int player)
{
	cm2_mutex_lock(&game->mutex);
	for (int round = 0; round < PING_PONG_ROUNDS; round++) {
		while (game->turn != player)
			cm2_cond_wait(&game->turn_changed, &game->mutex);
		game->moves++;
		game->turn = 1 - player;
		/* One other thread waits, so waking one is enough. */
		cm2_cond_signal(&game->turn_changed);
	}
	cm2_mutex_unlock(&game->mutex);
}

static void
play_second(void *argument)
{
	play_moves(argument, 1);
}

static void
test_condition_variable_handoff(test_context_t *context)
{
	cm2_thread_t second;
	cm2_error_t error;
	ping_pong_t game;

	cm2_error_clear(&error);
	game.turn = 0;
	game.moves = 0;
	if (!TEST_REQUIRE_STATUS(context, cm2_mutex_init(&game.mutex, &error),
	    CM2_OK, &error))
		return;
	if (!TEST_REQUIRE_STATUS(context, cm2_cond_init(&game.turn_changed,
	    &error), CM2_OK, &error)) {
		cm2_mutex_destroy(&game.mutex);
		return;
	}

	if (TEST_REQUIRE_STATUS(context, cm2_thread_start(&second, play_second,
	    &game, &error), CM2_OK, &error)) {
		play_moves(&game, 0);
		cm2_thread_join(&second);
		TEST_CHECK(context, game.moves == 2 * PING_PONG_ROUNDS,
		    "%d moves, expected %d", game.moves,
		    2 * PING_PONG_ROUNDS);
	}

	cm2_cond_destroy(&game.turn_changed);
	cm2_mutex_destroy(&game.mutex);
}

/* Several threads wait at a closed gate; one broadcast lets all through. */
typedef struct start_gate {
	cm2_mutex_t	mutex;
	cm2_cond_t	opened;
	bool		open;
	int		passed;
} start_gate_t;

static void
pass_gate(void *argument)
{
	start_gate_t *gate = argument;

	cm2_mutex_lock(&gate->mutex);
	while (!gate->open)
		cm2_cond_wait(&gate->opened, &gate->mutex);
	gate->passed++;
	cm2_mutex_unlock(&gate->mutex);
}

static void
test_broadcast_wakes_every_waiter(test_context_t *context)
{
	cm2_thread_t waiters[WORKER_COUNT];
	start_gate_t gate;
	cm2_error_t error;
	int started;

	cm2_error_clear(&error);
	gate.open = false;
	gate.passed = 0;
	if (!TEST_REQUIRE_STATUS(context, cm2_mutex_init(&gate.mutex, &error),
	    CM2_OK, &error))
		return;
	if (!TEST_REQUIRE_STATUS(context, cm2_cond_init(&gate.opened, &error),
	    CM2_OK, &error)) {
		cm2_mutex_destroy(&gate.mutex);
		return;
	}

	for (started = 0; started < WORKER_COUNT; started++) {
		if (cm2_thread_start(&waiters[started], pass_gate, &gate,
		    &error) != CM2_OK)
			break;
	}
	cm2_mutex_lock(&gate.mutex);
	gate.open = true;
	cm2_cond_broadcast(&gate.opened);
	cm2_mutex_unlock(&gate.mutex);
	for (int i = 0; i < started; i++)
		cm2_thread_join(&waiters[i]);

	TEST_CHECK(context, started == WORKER_COUNT && gate.passed == started,
	    "%d of %d started threads passed the gate", gate.passed, started);
	cm2_cond_destroy(&gate.opened);
	cm2_mutex_destroy(&gate.mutex);
}

static void
test_cpu_count(test_context_t *context)
{
	TEST_CHECK(context, cm2_cpu_count() >= 1, "cpu count %u",
	    cm2_cpu_count());
}

static void
test_monotonic_clock(test_context_t *context)
{
	uint64_t earlier, later;

	earlier = cm2_host_monotonic_ns();
	for (int i = 0; i < 1000; i++) {
		later = cm2_host_monotonic_ns();
		TEST_CHECK(context, later >= earlier,
		    "clock went back from %llu to %llu",
		    (unsigned long long)earlier, (unsigned long long)later);
		earlier = later;
	}
}

/*
 * On macOS the clock resolves below a microsecond: the smallest step seen
 * between two reads that differ is under 1,000 ns. Benchmarks time short
 * runs with it, and macOS's CLOCK_MONOTONIC, which resolves 1,000 ns, also
 * follows time adjustments (clock_gettime(3)). Elsewhere the check is left
 * out, because a virtual machine's clock source can be coarser than its
 * clock is wrong.
 */
#define RESOLUTION_STEPS	1000
#define RESOLUTION_READ_LIMIT	100000000L

static void
test_monotonic_resolution(test_context_t *context)
{
#if defined(__APPLE__)
	uint64_t earlier, later, smallest;
	int steps;

	smallest = UINT64_MAX;
	steps = 0;
	earlier = cm2_host_monotonic_ns();
	/* The read limit ends the loop on a clock that does not advance. */
	for (long reads = 0; steps < RESOLUTION_STEPS &&
	    reads < RESOLUTION_READ_LIMIT; reads++) {
		later = cm2_host_monotonic_ns();
		if (later == earlier)
			continue;
		if (later - earlier < smallest)
			smallest = later - earlier;
		earlier = later;
		steps++;
	}
	TEST_CHECK(context, steps == RESOLUTION_STEPS,
	    "the clock stepped %d times", steps);
	TEST_CHECK(context, smallest < 1000,
	    "smallest step between differing reads %llu ns",
	    (unsigned long long)smallest);
#else
	(void)context;
#endif
}

/*
 * Host random bytes: sizes 0, 1 and 300 (more than one getentropy() call
 * on Linux) succeed, writing nothing for size 0, and two 300-byte draws
 * differ.
 */
static void
test_host_random(test_context_t *context)
{
	uint8_t first[300], second[300], guard[2] = { 0xa5, 0xa5 };
	cm2_error_t error;

	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, cm2_host_random(guard, 0, &error), CM2_OK,
	    &error);
	TEST_CHECK(context, guard[0] == 0xa5 && guard[1] == 0xa5,
	    "a draw of 0 bytes wrote %#x %#x", guard[0], guard[1]);
	TEST_CHECK_STATUS(context, cm2_host_random(guard, 1, &error), CM2_OK,
	    &error);
	TEST_CHECK(context, guard[1] == 0xa5,
	    "a draw of 1 byte wrote past it: %#x", guard[1]);
	if (!TEST_REQUIRE_STATUS(context, cm2_host_random(first,
	    sizeof(first), &error), CM2_OK, &error))
		return;
	if (!TEST_REQUIRE_STATUS(context, cm2_host_random(second,
	    sizeof(second), &error), CM2_OK, &error))
		return;
	TEST_CHECK(context, memcmp(first, second, sizeof(first)) != 0,
	    "two draws of %zu bytes are equal", sizeof(first));
}

static const test_case_t cases[] = {
	TEST_CASE(test_page_size),
	TEST_CASE(test_reserve_commit_decommit),
	TEST_CASE(test_bad_ranges),
	TEST_CASE(test_threads_share_a_mutex),
	TEST_CASE(test_condition_variable_handoff),
	TEST_CASE(test_broadcast_wakes_every_waiter),
	TEST_CASE(test_cpu_count),
	TEST_CASE(test_monotonic_clock),
	TEST_CASE(test_monotonic_resolution),
	TEST_CASE(test_host_random),
};

int
main(void)
{
	return (test_main("platform", cases, CM2_NITEMS(cases)));
}

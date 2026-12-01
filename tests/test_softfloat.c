/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * SoftFloat as cm2 code reaches it, through src/fpu/softfloat_cm2.h: the
 * library links, computes, and keeps its rounding mode and exception flags
 * per thread. A file that saw those variables as ordinary globals would
 * fail here (on macOS the access faults; on Linux the link fails).
 * TestFloat's check of the arithmetic itself runs separately in make
 * check.
 */

#include <stdint.h>

#include "fpu/softfloat_cm2.h"
#include "harness.h"
#include "platform/platform.h"

/* IEEE 754 single precision: 1.0, 3.0, and 1/3 rounded two ways. */
#define F32_ONE			0x3f800000u
#define F32_THREE		0x40400000u
#define F32_THIRD_NEAREST	0x3eaaaaabu	/* round to nearest even */
#define F32_THIRD_DOWN		0x3eaaaaaau	/* round toward -infinity */

/* What the second thread saw of its own SoftFloat state. */
typedef struct thread_view {
	uint_fast8_t	initial_rounding_mode;
	uint_fast8_t	initial_flags;
	uint_fast8_t	flags_after_divide;
	uint32_t	third;
} thread_view_t;

static float32_t
f32_from_bits(uint32_t bits)
{
	float32_t value = { .v = bits };

	return (value);
}

static uint32_t
divide_one_by_three(void)
{
	return (f32_div(f32_from_bits(F32_ONE), f32_from_bits(F32_THREE)).v);
}

static void
divide_in_fresh_thread(void *argument)
{
	thread_view_t *view = argument;

	view->initial_rounding_mode = softfloat_roundingMode;
	view->initial_flags = softfloat_exceptionFlags;
	view->third = divide_one_by_three();
	view->flags_after_divide = softfloat_exceptionFlags;
	softfloat_roundingMode = softfloat_round_max;
}

static void
test_division_rounds_and_flags(test_context_t *context)
{
	uint32_t third;

	softfloat_roundingMode = softfloat_round_near_even;
	softfloat_exceptionFlags = 0;
	third = divide_one_by_three();
	TEST_CHECK(context, third == F32_THIRD_NEAREST,
	    "1/3 to nearest is %#x", third);
	TEST_CHECK(context, softfloat_exceptionFlags == softfloat_flag_inexact,
	    "flags %#x after an inexact division",
	    (unsigned int)softfloat_exceptionFlags);

	softfloat_roundingMode = softfloat_round_min;
	third = divide_one_by_three();
	TEST_CHECK(context, third == F32_THIRD_DOWN,
	    "1/3 rounded down is %#x", third);
	softfloat_roundingMode = softfloat_round_near_even;
	softfloat_exceptionFlags = 0;
}

static void
test_state_is_per_thread(test_context_t *context)
{
	thread_view_t view;
	cm2_thread_t thread;
	cm2_error_t error;

	cm2_error_clear(&error);
	softfloat_roundingMode = softfloat_round_min;
	softfloat_exceptionFlags = softfloat_flag_overflow;

	if (!TEST_REQUIRE_STATUS(context, cm2_thread_start(&thread,
	    divide_in_fresh_thread, &view, &error), CM2_OK, &error))
		goto restore;
	cm2_thread_join(&thread);

	TEST_CHECK(context, view.initial_rounding_mode ==
	    softfloat_round_near_even,
	    "a new thread starts in rounding mode %u",
	    (unsigned int)view.initial_rounding_mode);
	TEST_CHECK(context, view.initial_flags == 0,
	    "a new thread starts with flags %#x",
	    (unsigned int)view.initial_flags);
	TEST_CHECK(context, view.third == F32_THIRD_NEAREST &&
	    view.flags_after_divide == softfloat_flag_inexact,
	    "the thread divided in its own mode: %#x, flags %#x", view.third,
	    (unsigned int)view.flags_after_divide);
	TEST_CHECK(context, softfloat_roundingMode == softfloat_round_min,
	    "the thread changed this thread's rounding mode to %u",
	    (unsigned int)softfloat_roundingMode);
	TEST_CHECK(context, softfloat_exceptionFlags == softfloat_flag_overflow,
	    "the thread changed this thread's flags to %#x",
	    (unsigned int)softfloat_exceptionFlags);

restore:
	softfloat_roundingMode = softfloat_round_near_even;
	softfloat_exceptionFlags = 0;
}

static const test_case_t cases[] = {
	TEST_CASE(test_division_rounds_and_flags),
	TEST_CASE(test_state_is_per_thread),
};

int
main(void)
{
	return (test_main("softfloat", cases, CM2_NITEMS(cases)));
}

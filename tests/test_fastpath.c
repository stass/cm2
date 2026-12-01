/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Fast-path registry tests: every registered fast path is described, the
 * default set holds exactly the available ones, and the constructors only
 * ever remove fast paths, so no set can select one the host cannot run.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <cm2/fastpath.h>

#include "harness.h"

static void
test_every_fast_path_is_described(test_context_t *context)
{
	for (int id = 0; id < CM2_FASTPATH_COUNT; id++) {
		const cm2_fastpath_info_t *info =
		    cm2_fastpath_info((cm2_fastpath_t)id);

		TEST_CHECK(context, info->name != NULL && info->name[0] != '\0',
		    "fast path %d has no name", id);
		TEST_CHECK(context, info->reference != NULL &&
		    info->reference[0] != '\0',
		    "fast path %d names no reference path", id);
		for (int other = 0; other < id; other++)
			TEST_CHECK(context, strcmp(info->name,
			    cm2_fastpath_info((cm2_fastpath_t)other)->name) != 0,
			    "fast paths %d and %d share a name", other, id);
	}
}

static void
test_default_set_is_the_available_set(test_context_t *context)
{
	cm2_fastpath_set_t all = cm2_fastpath_set_default();

	for (int id = 0; id < CM2_FASTPATH_COUNT; id++) {
		cm2_fastpath_t fastpath = (cm2_fastpath_t)id;

		TEST_CHECK(context, cm2_fastpath_enabled(all, fastpath) ==
		    cm2_fastpath_available(fastpath),
		    "fast path %d: in default set %d, available %d", id,
		    cm2_fastpath_enabled(all, fastpath),
		    cm2_fastpath_available(fastpath));
	}
	TEST_CHECK(context, cm2_fastpath_set_equal(all,
	    cm2_fastpath_set_default()),
	    "the default set changed between two calls");
}

static void
test_constructors_only_remove(test_context_t *context)
{
	cm2_fastpath_set_t all = cm2_fastpath_set_default();
	cm2_fastpath_set_t none = cm2_fastpath_set_none();

	for (int id = 0; id < CM2_FASTPATH_COUNT; id++) {
		cm2_fastpath_t fastpath = (cm2_fastpath_t)id;
		cm2_fastpath_set_t without =
		    cm2_fastpath_set_without(all, fastpath);

		TEST_CHECK(context, !cm2_fastpath_enabled(none, fastpath),
		    "fast path %d enabled in the empty set", id);
		TEST_CHECK(context, !cm2_fastpath_enabled(without, fastpath),
		    "fast path %d still enabled after removal", id);
		for (int other = 0; other < CM2_FASTPATH_COUNT; other++) {
			if (other == id)
				continue;
			TEST_CHECK(context, cm2_fastpath_enabled(without,
			    (cm2_fastpath_t)other) == cm2_fastpath_enabled(all,
			    (cm2_fastpath_t)other),
			    "removing fast path %d changed fast path %d", id,
			    other);
		}
		TEST_CHECK(context, cm2_fastpath_set_equal(
		    cm2_fastpath_set_without(none, fastpath), none),
		    "removing fast path %d from the empty set changed it", id);
	}
}

/*
 * A set made without the constructors, here one selecting everything,
 * still enables only what the host can run.
 */
static void
test_hand_built_set_is_masked(test_context_t *context)
{
	cm2_fastpath_set_t forged = { .private_bits = UINT32_MAX };

	for (int id = 0; id < CM2_FASTPATH_COUNT; id++) {
		cm2_fastpath_t fastpath = (cm2_fastpath_t)id;

		TEST_CHECK(context, cm2_fastpath_enabled(forged, fastpath) ==
		    cm2_fastpath_available(fastpath),
		    "fast path %d: enabled %d in a forged set, available %d",
		    id, cm2_fastpath_enabled(forged, fastpath),
		    cm2_fastpath_available(fastpath));
	}
}

static void
test_set_equality(test_context_t *context)
{
	cm2_fastpath_set_t all = cm2_fastpath_set_default();
	cm2_fastpath_set_t none = cm2_fastpath_set_none();
	bool any_available = false;

	for (int id = 0; id < CM2_FASTPATH_COUNT; id++)
		any_available |= cm2_fastpath_available((cm2_fastpath_t)id);
	TEST_CHECK(context, cm2_fastpath_set_equal(none, none) &&
	    cm2_fastpath_set_equal(all, all), "a set differs from itself");
	TEST_CHECK(context, cm2_fastpath_set_equal(all, none) == !any_available,
	    "default and empty sets: equal %d, any fast path available %d",
	    cm2_fastpath_set_equal(all, none), any_available);
}

/*
 * Every Apple Silicon CPU has the SHA-256 instructions, so on the primary
 * host the toggled runs really exercise both SHA-256 builds.
 */
static void
test_primary_host_has_sha256_fast_path(test_context_t *context CM2_UNUSED)
{
#if defined(__APPLE__) && defined(__aarch64__)
	TEST_CHECK(context, cm2_fastpath_available(CM2_FASTPATH_SHA256_HW),
	    "SHA-256 fast path unavailable on Apple Silicon");
#endif
}

/* The harness hands each case one of its planned sets. */
static void
test_harness_set_is_a_subset_of_default(test_context_t *context)
{
	for (int id = 0; id < CM2_FASTPATH_COUNT; id++) {
		cm2_fastpath_t fastpath = (cm2_fastpath_t)id;

		TEST_CHECK(context, !cm2_fastpath_enabled(context->fastpaths,
		    fastpath) || cm2_fastpath_available(fastpath),
		    "harness set selects unavailable fast path %d", id);
	}
}

static const test_case_t cases[] = {
	TEST_CASE(test_every_fast_path_is_described),
	TEST_CASE(test_default_set_is_the_available_set),
	TEST_CASE(test_constructors_only_remove),
	TEST_CASE(test_hand_built_set_is_masked),
	TEST_CASE(test_set_equality),
	TEST_CASE(test_primary_host_has_sha256_fast_path),
	TEST_CASE(test_harness_set_is_a_subset_of_default),
};

int
main(void)
{
	return (test_main("fastpath", cases, CM2_NITEMS(cases)));
}

/* SPDX-License-Identifier: BSD-2-Clause */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include <cm2/fastpath.h>

#include "core/internal.h"
#include "core/sha256_build.h"
#include "platform/fpenv.h"

/*
 * Bit (1 << id) of a set is fast path id. The top bit is not a fast path:
 * host_available_bits() uses it to mark its cache as filled.
 */
#define AVAILABILITY_KNOWN	((uint32_t)1 << 31)

_Static_assert(CM2_FASTPATH_COUNT <= 31,
    "every fast path has a bit below AVAILABILITY_KNOWN");

/* Indexed by cm2_fastpath_t; test_fastpath.c checks every entry is set. */
static const cm2_fastpath_info_t fastpath_infos[CM2_FASTPATH_COUNT] = {
	[CM2_FASTPATH_SHA256_HW] = {
		.name = "sha256-hw",
		.reference = "FreeBSD sha256c.c with its portable C transform",
	},
	[CM2_FASTPATH_ARRAY_IDLE_SKIP] = {
		.name = "array-idle-skip",
		.reference = "stepping every copy a repeat issues",
	},
	[CM2_FASTPATH_ARRAY_PACKED] = {
		.name = "array-packed",
		.reference = "the scalar reference array engine",
	},
	[CM2_FASTPATH_ARRAY_FLIP_SKIP] = {
		.name = "array-flip-skip",
		.reference = "the packed flipper's four exchange stages on "
		    "every word",
	},
	[CM2_FASTPATH_ARRAY_CHIPS_ALONE] = {
		.name = "array-chips-alone",
		.reference = "the packed engine's step bus by bus",
	},
	[CM2_FASTPATH_ARRAY_QUIET_REPEAT] = {
		.name = "array-quiet-repeat",
		.reference = "issuing every copy of a quiet window, each under "
		    "an audit",
	},
	[CM2_FASTPATH_FE_POSTING] = {
		.name = "fe-posting",
		.reference = "every front-end write sent synchronously (credit 0)",
	},
	[CM2_FASTPATH_MICROWORD_PREDECODE] = {
		.name = "microword-predecode",
		.reference = "decoding the raw word at each fetch",
	},
	[CM2_FASTPATH_SEQ_RUN_AHEAD] = {
		.name = "seq-run-ahead",
		.reference = "lockstep: the array drained through every slot's "
		    "bundle at the slot's end",
	},
	[CM2_FASTPATH_SEQ_IDLE_SKIP] = {
		.name = "seq-idle-skip",
		.reference = "stepping every slot of an idle loop",
	},
	[CM2_FASTPATH_SEQ_ACTIVE_SKIP] = {
		.name = "seq-active-skip",
		.reference = "stepping every slot of a loop with active bundles",
	},
	[CM2_FASTPATH_SPRINT_LAZY] = {
		.name = "sprint-lazy",
		.reference = "SPRINT acting in every bundle and settling each "
		    "cycle",
	},
	[CM2_FASTPATH_SPRINT_NARROW_MARKS] = {
		.name = "sprint-narrow-marks",
		.reference = "every SPRINT action keeping every error it "
		    "declares",
	},
	[CM2_FASTPATH_FPU_HOST] = {
		.name = "fpu-host",
		.reference = "the FPU models' reference arithmetic over "
		    "SoftFloat for every lane",
	},
};

static void	check_fastpath(cm2_fastpath_t fastpath);
static uint32_t	fastpath_bit(cm2_fastpath_t fastpath);
static uint32_t	host_available_bits(void);
static bool	host_can_run(cm2_fastpath_t fastpath);

const cm2_fastpath_info_t *
cm2_fastpath_info(cm2_fastpath_t fastpath)
{
	check_fastpath(fastpath);
	return (&fastpath_infos[fastpath]);
}

bool
cm2_fastpath_available(cm2_fastpath_t fastpath)
{
	return ((host_available_bits() & fastpath_bit(fastpath)) != 0);
}

cm2_fastpath_set_t
cm2_fastpath_set_default(void)
{
	cm2_fastpath_set_t set = { .private_bits = host_available_bits() };

	return (set);
}

cm2_fastpath_set_t
cm2_fastpath_set_none(void)
{
	cm2_fastpath_set_t set = { .private_bits = 0 };

	return (set);
}

cm2_fastpath_set_t
cm2_fastpath_set_without(cm2_fastpath_set_t set, cm2_fastpath_t fastpath)
{
	set.private_bits &= ~fastpath_bit(fastpath);
	return (set);
}

bool
cm2_fastpath_set_equal(cm2_fastpath_set_t a, cm2_fastpath_set_t b)
{
	return (a.private_bits == b.private_bits);
}

/*
 * The constructors only ever build subsets of the available fast paths,
 * but a set can also be made by hand or zeroed memory reinterpreted.
 * Masking with the cached availability (one relaxed load) keeps even such
 * a set from running an instruction the CPU lacks.
 */
bool
cm2_fastpath_enabled(cm2_fastpath_set_t set, cm2_fastpath_t fastpath)
{
	return ((set.private_bits & host_available_bits() &
	    fastpath_bit(fastpath)) != 0);
}

/*
 * The fast paths this host and build can run, asked of the host once. Two
 * threads that both find the cache empty compute the same answer, so the
 * race between them is harmless; the atomic makes it well defined.
 */
static uint32_t
host_available_bits(void)
{
	static _Atomic uint32_t cache;
	uint32_t bits;

	bits = atomic_load_explicit(&cache, memory_order_relaxed);
	if ((bits & AVAILABILITY_KNOWN) == 0) {
		bits = AVAILABILITY_KNOWN;
		for (int id = 0; id < CM2_FASTPATH_COUNT; id++) {
			if (host_can_run((cm2_fastpath_t)id))
				bits |= fastpath_bit((cm2_fastpath_t)id);
		}
		atomic_store_explicit(&cache, bits, memory_order_relaxed);
	}
	return (bits & ~AVAILABILITY_KNOWN);
}

/* The availability rule of each fast path. */
static bool
host_can_run(cm2_fastpath_t fastpath)
{
	switch (fastpath) {
	case CM2_FASTPATH_SHA256_HW:
		return (cm2_sha256_instructions_available());
	case CM2_FASTPATH_ARRAY_IDLE_SKIP:
	case CM2_FASTPATH_ARRAY_PACKED:
	case CM2_FASTPATH_ARRAY_FLIP_SKIP:
	case CM2_FASTPATH_ARRAY_CHIPS_ALONE:
	case CM2_FASTPATH_ARRAY_QUIET_REPEAT:
	case CM2_FASTPATH_FE_POSTING:
	case CM2_FASTPATH_MICROWORD_PREDECODE:
	case CM2_FASTPATH_SEQ_RUN_AHEAD:
	case CM2_FASTPATH_SEQ_IDLE_SKIP:
	case CM2_FASTPATH_SEQ_ACTIVE_SKIP:
	case CM2_FASTPATH_SPRINT_LAZY:
	case CM2_FASTPATH_SPRINT_NARROW_MARKS:
		return (true);
	case CM2_FASTPATH_FPU_HOST:
		return (cm2_fpenv_available());
	case CM2_FASTPATH_COUNT:
		break;
	}
	cm2_fatal("fast path %d has no availability rule", (int)fastpath);
}

/* Fast-path identifiers come from cm2 code, never from input. */
static void
check_fastpath(cm2_fastpath_t fastpath)
{
	if ((int)fastpath < 0 || fastpath >= CM2_FASTPATH_COUNT)
		cm2_fatal("fast path %d out of range", (int)fastpath);
}

static uint32_t
fastpath_bit(cm2_fastpath_t fastpath)
{
	check_fastpath(fastpath);
	return ((uint32_t)1 << fastpath);
}

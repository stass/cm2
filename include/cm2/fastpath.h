/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The fast-path registry.
 *
 * A fast path is an optimized implementation that is defined to produce
 * exactly what a reference implementation produces. Every fast path is an
 * entry of cm2_fastpath_t, and whether it runs is decided by a
 * cm2_fastpath_set_t that the owner of the work (a machine, a tool, a test)
 * passes in. There is no process-wide switch.
 *
 * A set is built only by the constructors below, and every constructor
 * starts from what this host and build can run (cm2_fastpath_set_default)
 * or from nothing (cm2_fastpath_set_none) and can only remove fast paths.
 * A set therefore never selects a fast path the host cannot run.
 * cm2_fastpath_enabled also masks the set with the host's availability, so
 * a set made any other way cannot either. Host availability is worked out
 * once per process, so both are bit operations.
 *
 * The test harness iterates this enumeration and runs the suite with every
 * fast path on, with all of them off, and with each one off in turn, so a
 * fast path added here is covered by the toggled runs without any test
 * having to list it. A fast path that is not here has no off switch and
 * therefore cannot exist.
 */

#ifndef CM2_FASTPATH_H
#define CM2_FASTPATH_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/cdefs.h>

CM2_BEGIN_DECLS

typedef enum cm2_fastpath {
	CM2_FASTPATH_SHA256_HW,		/* SHA-256 with crypto instructions */
	CM2_FASTPATH_ARRAY_IDLE_SKIP,	/* repeat skips idle copies */
	CM2_FASTPATH_ARRAY_PACKED,	/* the packed array engine */
	CM2_FASTPATH_ARRAY_FLIP_SKIP,	/* skip identity flipper words */
	CM2_FASTPATH_ARRAY_CHIPS_ALONE,	/* one pass for a chips-only step */
	CM2_FASTPATH_ARRAY_QUIET_REPEAT, /* a quiet window's copies advance
					    the counters */
	CM2_FASTPATH_FE_POSTING,	/* front end posts input-FIFO writes */
	CM2_FASTPATH_MICROWORD_PREDECODE, /* fetch the predecoded word */
	CM2_FASTPATH_SEQ_RUN_AHEAD,	/* drain the array only on demand */
	CM2_FASTPATH_SEQ_IDLE_SKIP,	/* skip the periods of idle loops */
	CM2_FASTPATH_SEQ_ACTIVE_SKIP,	/* skip the quiet periods of loops
					   with active bundles */
	CM2_FASTPATH_SPRINT_LAZY,	/* SPRINT settles only when it acts */
	CM2_FASTPATH_SPRINT_NARROW_MARKS, /* SPRINT narrows its error marks */
	CM2_FASTPATH_FPU_HOST,		/* FPU lanes on host arithmetic */
	CM2_FASTPATH_COUNT
} cm2_fastpath_t;

/*
 * A set of fast paths. The member is private to fastpath.c: bit (1 << id)
 * is set when fast path id runs. Use the functions below to build, change
 * and compare sets.
 */
typedef struct cm2_fastpath_set {
	uint32_t	private_bits;
} cm2_fastpath_set_t;

typedef struct cm2_fastpath_info {
	const char	*name;		/* short command-line name */
	const char	*reference;	/* the path it must equal */
} cm2_fastpath_info_t;

/* Name and reference path of a fast path. */
const cm2_fastpath_info_t	*cm2_fastpath_info(cm2_fastpath_t fastpath);

/* Whether this host and build can run the fast path at all. */
bool	cm2_fastpath_available(cm2_fastpath_t fastpath);

/* Every fast path this host can run. */
cm2_fastpath_set_t	cm2_fastpath_set_default(void);

/* No fast path: every operation takes its reference path. */
cm2_fastpath_set_t	cm2_fastpath_set_none(void);

/* set with one fast path removed. */
cm2_fastpath_set_t	cm2_fastpath_set_without(cm2_fastpath_set_t set,
			    cm2_fastpath_t fastpath);

/* Whether two sets select the same fast paths. */
bool	cm2_fastpath_set_equal(cm2_fastpath_set_t a, cm2_fastpath_set_t b);

/* Whether fast path id runs under set. */
bool	cm2_fastpath_enabled(cm2_fastpath_set_t set, cm2_fastpath_t fastpath);

CM2_END_DECLS

#endif /* CM2_FASTPATH_H */

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The host's floating-point environment, for the FPU models' fast path
 * (docs/design-fpu.md 6.4, 13): the one place cm2 reads or writes the
 * host's floating-point control and status registers.
 *
 * cm2_fpenv_enter() saves the calling thread's controls and flags and
 * sets a fully defined control word: round to nearest even, every trap
 * disabled, and no flush-to-zero, alternate handling, input flushing or
 * default-NaN mode. cm2_fpenv_leave() restores both the controls and the
 * flags saved, so an embedding program finds its environment as it left
 * it on every path through the fast path.
 *
 * The fast path's domain excludes every case in which the controls the
 * hosts lack in common could matter (denormals, tininess, underflow),
 * so its results are the same on every host that has the environment.
 * On a host without it, cm2_fpenv_available() is false, the fast path is
 * unavailable, and the other two functions do nothing.
 */

#ifndef CM2_PLATFORM_FPENV_H
#define CM2_PLATFORM_FPENV_H

#include <stdbool.h>
#include <stdint.h>

/* A thread's floating-point controls and flags as saved. */
typedef struct cm2_fpenv {
	uint64_t	control;	/* AArch64 FPCR, x86-64 MXCSR */
	uint64_t	status;		/* AArch64 FPSR; unused on x86-64 */
} cm2_fpenv_t;

/* Whether this host and build can set and restore the environment. */
bool	cm2_fpenv_available(void);

/* Save the thread's environment and set the defined control word. */
void	cm2_fpenv_enter(cm2_fpenv_t *saved);

/* Restore the controls and flags cm2_fpenv_enter() saved. */
void	cm2_fpenv_leave(const cm2_fpenv_t *saved);

#endif /* CM2_PLATFORM_FPENV_H */

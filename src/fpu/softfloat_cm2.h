/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Berkeley SoftFloat 3e as cm2 code sees it, and the only way cm2 code
 * can include SoftFloat's softfloat.h: SoftFloat's include directory is
 * not on cm2's include path (see CM2_CFLAGS in the Makefile), so the
 * header is reached below by a path relative to this file.
 *
 * softfloat.h declares the rounding mode, tininess mode and exception
 * flags with THREAD_LOCAL in front, and quietly makes them ordinary
 * globals when THREAD_LOCAL is undefined. SoftFloat itself is built with
 * THREAD_LOCAL as _Thread_local (SOFTFLOAT_DEFINES in the Makefile), so an
 * includer without the definition would read and write the wrong storage.
 * The definitions below match that build (SOFTFLOAT_DEFINES and
 * SOFTFLOAT_CFLAGS).
 */

#ifndef CM2_FPU_SOFTFLOAT_CM2_H
#define CM2_FPU_SOFTFLOAT_CM2_H

#define THREAD_LOCAL		_Thread_local

/* The by-value 80- and 128-bit functions exist in this build. */
#define SOFTFLOAT_FAST_INT64	1

#include "../../third_party/softfloat/source/include/softfloat.h"

/*
 * SoftFloat's three thread-local variables as a caller left them. The FPU
 * models' arithmetic wrappers are the only cm2 code that calls SoftFloat
 * at run time (docs/design-fpu.md 6.3); each saves this state on entry
 * and restores it on every return path, so an embedding program that
 * also uses SoftFloat on the thread finds its rounding mode, tininess
 * mode and flags as it left them, and the wrappers depend on none of
 * them: every call sets each control it reads.
 */
typedef struct cm2_softfloat_state {
	uint_fast8_t	rounding_mode;
	uint_fast8_t	detect_tininess;
	uint_fast8_t	exception_flags;
} cm2_softfloat_state_t;

static inline cm2_softfloat_state_t
cm2_softfloat_enter(void)
{
	cm2_softfloat_state_t saved;

	saved.rounding_mode = softfloat_roundingMode;
	saved.detect_tininess = softfloat_detectTininess;
	saved.exception_flags = softfloat_exceptionFlags;
	return (saved);
}

static inline void
cm2_softfloat_leave(cm2_softfloat_state_t saved)
{
	softfloat_roundingMode = saved.rounding_mode;
	softfloat_detectTininess = saved.detect_tininess;
	softfloat_exceptionFlags = saved.exception_flags;
}

#endif /* CM2_FPU_SOFTFLOAT_CM2_H */

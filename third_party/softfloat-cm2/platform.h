/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Build configuration for Berkeley SoftFloat 3e, in the form its
 * build/template-FAST_INT64/platform.h describes. Every host cm2 supports
 * is little-endian. THREAD_LOCAL is not defined here: the Makefile passes
 * -DTHREAD_LOCAL=_Thread_local to SoftFloat and TestFloat, and cm2 code
 * can reach softfloat.h only through src/fpu/softfloat_cm2.h, which
 * defines it the same way, so the rounding mode and exception flags are
 * per thread and every user agrees on how they are declared.
 */

#define LITTLEENDIAN	1

#ifdef __GNUC_STDC_INLINE__
#define INLINE		inline
#else
#define INLINE		extern inline
#endif

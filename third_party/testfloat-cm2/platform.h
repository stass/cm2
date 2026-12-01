/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Build configuration for Berkeley TestFloat 3e, in the form its
 * build/Linux-x86_64-GCC/platform.h uses. THREAD_LOCAL comes from the
 * Makefile, as for SoftFloat (see third_party/softfloat-cm2/platform.h).
 */

#define LITTLEENDIAN	1

#ifdef __GNUC_STDC_INLINE__
#define INLINE		inline
#else
#define INLINE		extern inline
#endif

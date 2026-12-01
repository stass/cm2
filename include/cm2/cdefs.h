/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Compiler and language glue shared by every cm2 header. Public headers are
 * strict C11 and must also compile as C++, so attributes are spelled in the
 * GNU form both languages accept and declarations are wrapped in
 * CM2_BEGIN_DECLS / CM2_END_DECLS.
 */

#ifndef CM2_CDEFS_H
#define CM2_CDEFS_H

#if defined(__GNUC__) || defined(__clang__)
#define CM2_ALWAYS_INLINE	__attribute__((__always_inline__))
#define CM2_UNUSED		__attribute__((__unused__))
#define CM2_NORETURN		__attribute__((__noreturn__))
#define CM2_PRINTFLIKE(format_index, first_argument_index)		\
	__attribute__((__format__(__printf__, format_index,		\
	    first_argument_index)))
#else
#define CM2_ALWAYS_INLINE
#define CM2_UNUSED
#define CM2_NORETURN
#define CM2_PRINTFLIKE(format_index, first_argument_index)
#endif

#ifdef __cplusplus
#define CM2_BEGIN_DECLS		extern "C" {
#define CM2_END_DECLS		}
#else
#define CM2_BEGIN_DECLS
#define CM2_END_DECLS
#endif

/* Number of elements of an array object (not of a pointer). */
#define CM2_NITEMS(array)	(sizeof(array) / sizeof((array)[0]))

#endif /* CM2_CDEFS_H */

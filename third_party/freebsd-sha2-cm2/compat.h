/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * What FreeBSD's sha2 sources expect from FreeBSD headers and macOS or
 * glibc lack, supplied without editing the vendored files. Each copy of
 * sha256c.c gets this through sha256_portable.h or sha256_arm64.h, which
 * the Makefile force-includes; cm2's wrapper includes it through
 * sha256_variants.h.
 */

#ifndef CM2_FREEBSD_SHA2_COMPAT_H
#define CM2_FREEBSD_SHA2_COMPAT_H

#include <stddef.h>
#include <string.h>

/* Parameter-array size hint: "unsigned char digest[__min_size(32)]". */
#ifndef __min_size
#define __min_size(x)	static (x)
#endif

/* Symbol visibility for sha256c_arm64.c. */
#ifndef __hidden
#define __hidden	__attribute__((__visibility__("hidden")))
#endif

/*
 * explicit_bzero(3) clears a context the compiler may not drop as a dead
 * store. macOS lacks it; glibc declares it in <string.h> under some feature
 * macros only. The volatile stores give the same guarantee everywhere.
 * <string.h> is included first so its declaration, if any, keeps its name.
 */
static inline void
cm2_explicit_bzero(void *buffer, size_t length)
{
	volatile unsigned char *bytes = buffer;

	while (length > 0) {
		*bytes++ = 0;
		length--;
	}
}
#define explicit_bzero	cm2_explicit_bzero

/*
 * The ARMv8 transform in sha256c_arm64.c, which the hardware copy of
 * sha256c.c calls, under a name in cm2's namespace. Both files see this
 * header, so definition and call agree.
 */
#define SHA256_Transform_arm64_impl	cm2_freebsd_sha256_transform_arm64

#endif /* CM2_FREEBSD_SHA2_COMPAT_H */

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * What libcm2 knows about its SHA-256 builds beyond <cm2/sha256.h>.
 *
 * FreeBSD's sha256c.c is linked twice: once with the portable C transform,
 * the reference path, and on arm64 targets once more with the ARMv8 SHA-2
 * instructions, the fast path CM2_FASTPATH_SHA256_HW. sha256.c is the only
 * file that sees FreeBSD's names; this header uses cm2's.
 */

#ifndef CM2_CORE_SHA256_BUILD_H
#define CM2_CORE_SHA256_BUILD_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/fastpath.h>

/* Whether this build has the instruction-based copy and the CPU runs it. */
bool		cm2_sha256_instructions_available(void);

/*
 * The address of the hashing code cm2_sha256() runs under fastpaths, so a
 * test can see that the two builds are distinct code and that the set
 * chooses between them.
 */
uintptr_t	cm2_sha256_code_address(cm2_fastpath_set_t fastpaths);

#endif /* CM2_CORE_SHA256_BUILD_H */

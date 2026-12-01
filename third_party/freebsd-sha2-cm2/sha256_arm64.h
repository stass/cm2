/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Force-included into the ARMv8 SHA-2 build of sha256c.c, which the
 * Makefile compiles with ARM64_SHA2 defined; see sha256_variants.h and
 * machine/ifunc.h. Every call of SHA256_Transform goes through the
 * resolver sha256c.c defines, which in this build always returns the
 * instruction-based transform.
 */

#define SHA256_Init	cm2_freebsd_sha256_arm64_init
#define SHA256_Update	cm2_freebsd_sha256_arm64_update
#define SHA256_Final	cm2_freebsd_sha256_arm64_final
#define SHA224_Init	cm2_freebsd_sha224_arm64_init
#define SHA224_Update	cm2_freebsd_sha224_arm64_update
#define SHA224_Final	cm2_freebsd_sha224_arm64_final

#define SHA256_Transform(state, block)					\
	SHA256_Transform_cm2_resolve()((state), (block))

#include "sha256_variants.h"

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Force-included into the portable build of sha256c.c; see
 * sha256_variants.h.
 */

#define SHA256_Init	cm2_freebsd_sha256_portable_init
#define SHA256_Update	cm2_freebsd_sha256_portable_update
#define SHA256_Final	cm2_freebsd_sha256_portable_final
#define SHA224_Init	cm2_freebsd_sha224_portable_init
#define SHA224_Update	cm2_freebsd_sha224_portable_update
#define SHA224_Final	cm2_freebsd_sha224_portable_final

#include "sha256_variants.h"

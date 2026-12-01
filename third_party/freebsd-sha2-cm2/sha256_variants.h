/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The builds of FreeBSD's sha256c.c that cm2 links, and how the hardware
 * build's ifunc is turned into an ordinary function.
 *
 * Names. sha256c.c defines SHA256_Init, SHA256_Update and SHA256_Final
 * (and the SHA-224 functions) under whatever names those macros have when
 * it is compiled; sha256.h and sha224.h supply defaults only for names not
 * already defined. The Makefile compiles the file twice, force-including
 * (-include) a header that sets the names first:
 *
 * - sha256_portable.h: the portable C transform, the reference path;
 * - sha256_arm64.h (arm64 targets, with -DARM64_SHA2): the ARMv8 SHA-2
 *   instruction transform, the fast path CM2_FASTPATH_SHA256_HW.
 *
 * Both force-included headers include this one, so the compiler checks
 * each definition against the prototype src/core/sha256.c calls. The
 * SHA-224 functions are built but unused. compat.h, included below, also
 * renames sha256c_arm64.c's SHA256_Transform_arm64_impl, the instruction
 * transform, into cm2's namespace; the Makefile force-includes compat.h
 * into that file.
 *
 * The ifunc chain. With ARM64_SHA2 defined, sha256c.c chooses its block
 * transform at load time through a FreeBSD ifunc. cm2 chooses per hash
 * instead, through its fast-path set, so each step below exists to make
 * the hardware copy always use the instruction transform and nothing
 * else:
 *
 * 1. sha256c.c includes <sys/auxv.h> and <machine/ifunc.h>. The Makefile
 *    puts freebsd-sha2-cm2/system first on this copy's include path, so
 *    it gets cm2's stand-ins for both.
 * 2. system/sys/auxv.h defines at_hwcap as HWCAP_SHA2, so the resolver's
 *    test "(at_hwcap & HWCAP_SHA2) != 0" is always true and it returns
 *    SHA256_Transform_arm64 (sha256c.c's wrapper around the instruction
 *    transform), never SHA256_Transform_c.
 * 3. system/machine/ifunc.h defines DEFINE_UIFUNC(qual, ret_type, name,
 *    args) to open an ordinary static function, name##_cm2_resolve, that
 *    returns a pointer to the implementation; the resolver body sha256c.c
 *    writes after the macro becomes its body. Here that function is
 *    SHA256_Transform_cm2_resolve.
 * 4. sha256_arm64.h defines SHA256_Transform(state, block) as
 *    SHA256_Transform_cm2_resolve()((state), (block)), so every call of
 *    SHA256_Transform in SHA256_Update and SHA256_Final calls the resolver
 *    and then the transform it returns. The resolver is a constant
 *    function the compiler can fold.
 * 5. src/core/sha256.c calls this copy only when the fast-path set enables
 *    CM2_FASTPATH_SHA256_HW, which a set can do only when
 *    cm2_platform_cpu_has_sha256() said the CPU has the instructions.
 *
 * The portable copy is compiled without ARM64_SHA2, so none of this
 * applies to it: sha256c.c defines SHA256_Transform as a plain static
 * function with the C transform.
 */

#ifndef CM2_FREEBSD_SHA2_VARIANTS_H
#define CM2_FREEBSD_SHA2_VARIANTS_H

#include <sys/types.h>

#include <stddef.h>
#include <stdint.h>

#include "compat.h"
#include "sha256.h"

void	cm2_freebsd_sha256_portable_init(SHA256_CTX *context);
void	cm2_freebsd_sha256_portable_update(SHA256_CTX *context,
	    const void *data, size_t length);
void	cm2_freebsd_sha256_portable_final(
	    unsigned char digest[__min_size(SHA256_DIGEST_LENGTH)],
	    SHA256_CTX *context);

void	cm2_freebsd_sha256_arm64_init(SHA256_CTX *context);
void	cm2_freebsd_sha256_arm64_update(SHA256_CTX *context,
	    const void *data, size_t length);
void	cm2_freebsd_sha256_arm64_final(
	    unsigned char digest[__min_size(SHA256_DIGEST_LENGTH)],
	    SHA256_CTX *context);

#endif /* CM2_FREEBSD_SHA2_VARIANTS_H */

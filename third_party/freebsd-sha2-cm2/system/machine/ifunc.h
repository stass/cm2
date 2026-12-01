/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Stands in for FreeBSD's <machine/ifunc.h> in the hardware copy of
 * sha256c.c. There, DEFINE_UIFUNC(qual, ret_type, name, args) begins the
 * definition of a resolver that the run-time linker calls once to bind
 * name. macOS has no ifuncs, so here it begins an ordinary function,
 * name_cm2_resolve, that returns the implementation; the body that follows
 * the macro in sha256c.c becomes its body. sha256_arm64.h defines
 * SHA256_Transform(state, block) to call the implementation it returns, so
 * every use of SHA256_Transform after the resolver goes through it.
 */

#ifndef CM2_FREEBSD_SHA2_MACHINE_IFUNC_H
#define CM2_FREEBSD_SHA2_MACHINE_IFUNC_H

#define DEFINE_UIFUNC(qual, ret_type, name, args)			\
	static ret_type (*name##_cm2_resolve(void)) args

#endif /* CM2_FREEBSD_SHA2_MACHINE_IFUNC_H */

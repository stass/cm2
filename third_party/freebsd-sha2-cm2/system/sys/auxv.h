/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Stands in for FreeBSD's <sys/auxv.h> in the hardware copy of sha256c.c
 * only. FreeBSD reads the CPU's SHA-2 support from the auxiliary vector at
 * load time; cm2 decides instead, per hash, through its fast-path registry
 * (CM2_FASTPATH_SHA256_HW) and calls this copy only when the CPU has the
 * instructions. Inside this copy the answer is therefore always yes, and
 * its resolver always picks the instruction-based transform.
 */

#ifndef CM2_FREEBSD_SHA2_SYS_AUXV_H
#define CM2_FREEBSD_SHA2_SYS_AUXV_H

#define HWCAP_SHA2	1u
#define at_hwcap	HWCAP_SHA2

#endif /* CM2_FREEBSD_SHA2_SYS_AUXV_H */

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The host's floating-point environment (platform/fpenv.h). On AArch64
 * the controls are FPCR and the flags FPSR; on x86-64 both live in MXCSR,
 * the SSE register the compiler uses for float arithmetic. Each register
 * is written whole, so no bit an embedding program set survives into the
 * fast path, and every bit is put back on the way out.
 */

#include <stdbool.h>
#include <stdint.h>

#if defined(__x86_64__)
#include <xmmintrin.h>
#endif

#include <cm2/cdefs.h>

#include "platform/fpenv.h"

#if defined(__aarch64__)

/*
 * FPCR all zero: round to nearest even (RMode 0), every trap enable
 * clear, and FZ, FZ16, AH, FIZ, DN and NEP clear.
 */
#define FPCR_DEFINED	UINT64_C(0)

static uint64_t
read_fpcr(void)
{
	uint64_t value;

	__asm__ volatile("mrs %0, fpcr" : "=r"(value) : : "memory");
	return (value);
}

static void
write_fpcr(uint64_t value)
{
	__asm__ volatile("msr fpcr, %0" : : "r"(value) : "memory");
}

static uint64_t
read_fpsr(void)
{
	uint64_t value;

	__asm__ volatile("mrs %0, fpsr" : "=r"(value) : : "memory");
	return (value);
}

static void
write_fpsr(uint64_t value)
{
	__asm__ volatile("msr fpsr, %0" : : "r"(value) : "memory");
}

bool
cm2_fpenv_available(void)
{
	return (true);
}

void
cm2_fpenv_enter(cm2_fpenv_t *saved)
{
	saved->control = read_fpcr();
	saved->status = read_fpsr();
	write_fpcr(FPCR_DEFINED);
}

void
cm2_fpenv_leave(const cm2_fpenv_t *saved)
{
	write_fpcr(saved->control);
	write_fpsr(saved->status);
}

#elif defined(__x86_64__)

/*
 * MXCSR with every exception masked (bits 12:7), round to nearest even
 * (bits 14:13 zero), FTZ (bit 15) and DAZ (bit 6) clear, no flag set.
 */
#define MXCSR_DEFINED	0x1f80u

bool
cm2_fpenv_available(void)
{
	return (true);
}

void
cm2_fpenv_enter(cm2_fpenv_t *saved)
{
	saved->control = _mm_getcsr();
	saved->status = 0;
	_mm_setcsr(MXCSR_DEFINED);
}

void
cm2_fpenv_leave(const cm2_fpenv_t *saved)
{
	_mm_setcsr((unsigned int)saved->control);
}

#else

bool
cm2_fpenv_available(void)
{
	return (false);
}

void
cm2_fpenv_enter(cm2_fpenv_t *saved)
{
	saved->control = 0;
	saved->status = 0;
}

void
cm2_fpenv_leave(const cm2_fpenv_t *saved CM2_UNUSED)
{
}

#endif

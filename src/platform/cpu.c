/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * CPU feature detection. macOS reports ARM architecture features through
 * hw.optional.arm.FEAT_* sysctls; Linux on AArch64 reports them in the
 * auxiliary vector. On any other host the answer is no. Also the CPU's
 * model and the OS version, for benchmark reports.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#if defined(__APPLE__)
#include <sys/types.h>
#include <sys/sysctl.h>
#elif defined(__linux__) && defined(__aarch64__)
#include <sys/auxv.h>

#include <asm/hwcap.h>
#endif

#include "platform/platform.h"

static void	host_string(const char *name, char *buffer, size_t size);

bool
cm2_platform_cpu_has_sha256(void)
{
#if defined(__APPLE__)
	size_t size;
	int present;

	/* Absent on Intel Macs, so a failed lookup means no. */
	present = 0;
	size = sizeof(present);
	if (sysctlbyname("hw.optional.arm.FEAT_SHA256", &present, &size,
	    NULL, 0) != 0)
		return (false);
	return (present != 0);
#elif defined(__linux__) && defined(__aarch64__)
	return ((getauxval(AT_HWCAP) & HWCAP_SHA2) != 0);
#else
	return (false);
#endif
}

/*
 * A host string from a sysctl, for reports: the CPU's model name or the
 * OS version. Fills "unknown" where the host has no such sysctl.
 */
static void
host_string(const char *name, char *buffer, size_t size)
{
	if (size == 0)
		return;
#if defined(__APPLE__)
	{
		size_t length = size;

		if (sysctlbyname(name, buffer, &length, NULL, 0) == 0 &&
		    length > 0) {
			buffer[size - 1] = '\0';
			return;
		}
	}
#else
	(void)name;
#endif
	(void)snprintf(buffer, size, "unknown");
}

void
cm2_platform_cpu_name(char *buffer, size_t size)
{
	host_string("machdep.cpu.brand_string", buffer, size);
}

void
cm2_platform_os_version(char *buffer, size_t size)
{
	host_string("kern.osproductversion", buffer, size);
}

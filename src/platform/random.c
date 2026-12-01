/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Host random bytes, for names that must not be guessable, never for the
 * modeled machine. macOS and the BSDs provide arc4random_buf(), which
 * cannot fail. Linux (glibc 2.25 and later, musl) provides getentropy(),
 * which fills at most 256 bytes a call and can fail, for example under a
 * seccomp filter; a failure is reported, never ignored.
 */

#include <errno.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__NetBSD__) || \
    defined(__OpenBSD__)
#include <stdlib.h>
#define HAVE_ARC4RANDOM_BUF	1
#else
#include <unistd.h>
#define HAVE_ARC4RANDOM_BUF	0
#endif

#include "platform/platform.h"

/* The most getentropy() fills in one call. */
#define ENTROPY_CALL_MAX	256

cm2_status_t
cm2_host_random(void *buffer, size_t size, cm2_error_t *error)
{
#if HAVE_ARC4RANDOM_BUF
	(void)error;
	arc4random_buf(buffer, size);
#else
	uint8_t *bytes = buffer;

	for (size_t done = 0; done < size;) {
		size_t piece = size - done < ENTROPY_CALL_MAX ? size - done :
		    ENTROPY_CALL_MAX;

		if (getentropy(bytes + done, piece) != 0)
			return (cm2_error_set_errno(error, errno,
			    "cannot draw %zu random bytes from the host",
			    size));
		done += piece;
	}
#endif
	return (CM2_OK);
}

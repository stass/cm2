/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * cm2's SHA-256 interface over FreeBSD's implementation. This file only
 * chooses between the builds of sha256c.c, carries the hash state of an
 * incremental hash, and formats digests; the hashing itself is the
 * vendored code. It is the one cm2 file compiled with the FreeBSD headers
 * on its include path (see the Makefile), and sha256_variants.h explains
 * how the builds come to exist.
 *
 * An incremental hash keeps its state in cm2's own context type, because
 * FreeBSD's SHA256_CTX cannot appear in a public header. The two hold the
 * same members, and each call copies the state into a SHA256_CTX on the
 * stack, runs the vendored function on it and copies the result back.
 * Copying member by member, rather than handing FreeBSD a pointer to
 * cm2's struct, keeps every object accessed through its own type.
 * Begin zeroes its stack copy before FreeBSD's init, which sets the
 * chaining value and the bit count but leaves the partial block as it
 * found it, so every byte begin hands out is defined.
 *
 * CM2_HAVE_SHA256_ARM64 is defined by the Makefile when it builds the
 * instruction-based copy, which it does for arm64 targets only.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <strings.h>

#include <cm2/fastpath.h>
#include <cm2/sha256.h>

#include "core/sha256_build.h"
#include "platform/platform.h"
#include "sha256_variants.h"

_Static_assert(SHA256_DIGEST_LENGTH == CM2_SHA256_DIGEST_SIZE,
    "cm2 and FreeBSD agree on the digest size");
_Static_assert(SHA256_BLOCK_LENGTH == CM2_SHA256_BLOCK_SIZE,
    "cm2 and FreeBSD agree on the block size");
_Static_assert(sizeof(((SHA256_CTX *)NULL)->state) ==
    sizeof(((cm2_sha256_context_t *)NULL)->private_state),
    "cm2's context holds FreeBSD's chaining value");
_Static_assert(sizeof(((SHA256_CTX *)NULL)->count) ==
    sizeof(((cm2_sha256_context_t *)NULL)->private_bit_count),
    "cm2's context holds FreeBSD's bit count");
_Static_assert(sizeof(((SHA256_CTX *)NULL)->buf) ==
    sizeof(((cm2_sha256_context_t *)NULL)->private_buffer),
    "cm2's context holds FreeBSD's partial block");

/* One build of sha256c.c: its three entry points under their cm2 names. */
typedef struct sha256_build {
	void	(*init)(SHA256_CTX *context);
	void	(*update)(SHA256_CTX *context, const void *data,
		    size_t length);
	void	(*final)(unsigned char digest[SHA256_DIGEST_LENGTH],
		    SHA256_CTX *context);
} sha256_build_t;

static const sha256_build_t portable_build = {
	.init = cm2_freebsd_sha256_portable_init,
	.update = cm2_freebsd_sha256_portable_update,
	.final = cm2_freebsd_sha256_portable_final,
};

#ifdef CM2_HAVE_SHA256_ARM64
static const sha256_build_t arm64_build = {
	.init = cm2_freebsd_sha256_arm64_init,
	.update = cm2_freebsd_sha256_arm64_update,
	.final = cm2_freebsd_sha256_arm64_final,
};
#endif

static const sha256_build_t	*build_for(cm2_fastpath_set_t fastpaths
				    CM2_UNUSED);
static void	load_state(const cm2_sha256_context_t *context,
		    SHA256_CTX *freebsd_context);
static void	store_state(const SHA256_CTX *freebsd_context,
		    cm2_sha256_context_t *context);

void
cm2_sha256(const void *data, size_t length, cm2_fastpath_set_t fastpaths,
    cm2_sha256_digest_t *digest)
{
	const sha256_build_t *build = build_for(fastpaths);
	SHA256_CTX context;

	build->init(&context);
	build->update(&context, data, length);
	build->final(digest->bytes, &context);
}

void
cm2_sha256_begin(cm2_sha256_context_t *context,
    cm2_fastpath_set_t fastpaths)
{
	SHA256_CTX freebsd_context;

	/* Init leaves buf alone; store_state copies all of it. */
	bzero(&freebsd_context, sizeof(freebsd_context));
	build_for(fastpaths)->init(&freebsd_context);
	context->private_fastpaths = fastpaths;
	store_state(&freebsd_context, context);
}

void
cm2_sha256_update(cm2_sha256_context_t *context, const void *data,
    size_t length)
{
	SHA256_CTX freebsd_context;

	/* Nothing to add; FreeBSD would copy zero bytes from data. */
	if (length == 0)
		return;

	load_state(context, &freebsd_context);
	build_for(context->private_fastpaths)->update(&freebsd_context, data,
	    length);
	store_state(&freebsd_context, context);
}

void
cm2_sha256_end(cm2_sha256_context_t *context, cm2_sha256_digest_t *digest)
{
	SHA256_CTX freebsd_context;

	load_state(context, &freebsd_context);
	build_for(context->private_fastpaths)->final(digest->bytes,
	    &freebsd_context);
}

void
cm2_sha256_format_hex(const cm2_sha256_digest_t *digest,
    char hex[CM2_SHA256_HEX_SIZE])
{
	static const char hex_digits[] = "0123456789abcdef";

	for (int i = 0; i < CM2_SHA256_DIGEST_SIZE; i++) {
		hex[2 * i] = hex_digits[digest->bytes[i] >> 4];
		hex[2 * i + 1] = hex_digits[digest->bytes[i] & 0x0f];
	}
	hex[2 * CM2_SHA256_DIGEST_SIZE] = '\0';
}

bool
cm2_sha256_instructions_available(void)
{
#ifdef CM2_HAVE_SHA256_ARM64
	return (cm2_platform_cpu_has_sha256());
#else
	return (false);
#endif
}

uintptr_t
cm2_sha256_code_address(cm2_fastpath_set_t fastpaths)
{
	return ((uintptr_t)build_for(fastpaths)->update);
}

/*
 * The instruction-based build when the set enables it. A set never enables
 * a fast path the host cannot run, so this needs no CPU check of its own.
 */
static const sha256_build_t *
build_for(cm2_fastpath_set_t fastpaths CM2_UNUSED)
{
#ifdef CM2_HAVE_SHA256_ARM64
	if (cm2_fastpath_enabled(fastpaths, CM2_FASTPATH_SHA256_HW))
		return (&arm64_build);
#endif
	return (&portable_build);
}

/* Copy a hash in progress from cm2's context into FreeBSD's. */
static void
load_state(const cm2_sha256_context_t *context, SHA256_CTX *freebsd_context)
{
	bcopy(context->private_state, freebsd_context->state,
	    sizeof(freebsd_context->state));
	freebsd_context->count = context->private_bit_count;
	bcopy(context->private_buffer, freebsd_context->buf,
	    sizeof(freebsd_context->buf));
}

/* Copy a hash in progress from FreeBSD's context into cm2's. */
static void
store_state(const SHA256_CTX *freebsd_context, cm2_sha256_context_t *context)
{
	bcopy(freebsd_context->state, context->private_state,
	    sizeof(freebsd_context->state));
	context->private_bit_count = freebsd_context->count;
	bcopy(freebsd_context->buf, context->private_buffer,
	    sizeof(freebsd_context->buf));
}

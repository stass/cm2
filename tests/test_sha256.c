/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * SHA-256 tests: cm2's interface over the vendored FreeBSD implementation,
 * in both of its builds.
 *
 * The oracle is published digests: the FIPS 180-4 examples (NIST's
 * "SHA256.pdf" example values for "abc" and the 448-bit message, and the
 * million-'a' and 896-bit messages of the NIST test set), and digests of
 * runs of 'a' around the padding boundaries computed with shasum(1).
 * The instruction-based fast path is checked against the portable
 * reference on the same inputs, and the two are checked to be distinct
 * code. The incremental interface is checked against the one-shot
 * reference over every way of splitting a message, and its context is
 * checked to hold only defined bytes after begin.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/fastpath.h>
#include <cm2/sha256.h>

#include "core/sha256_build.h"
#include "harness.h"

typedef struct digest_vector {
	const char	*message;
	const char	*expected_hex;
} digest_vector_t;

typedef struct repeated_vector {
	size_t		 length;	/* bytes of 'a' */
	const char	*expected_hex;
} repeated_vector_t;

static const digest_vector_t published_vectors[] = {
	{ "",
	    "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855" },
	{ "abc",
	    "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" },
	{ "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
	    "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1" },
	{ "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmno"
	    "ijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu",
	    "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1" },
};

/*
 * 55 bytes leave exactly room for the padding byte and length field in one
 * block; 56 to 63 force an extra block; 64 and 65 cross a block boundary.
 */
static const repeated_vector_t boundary_vectors[] = {
	{ 55, "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318" },
	{ 56, "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a" },
	{ 63, "7d3e74a05d7db15bce4ad9ec0658ea98e3f06eeecf16b4c6fff2da457ddc2f34" },
	{ 64, "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb" },
	{ 65, "635361c48bb9eab14198e76ea8ab7f1a41685d6ad62aa9146d301d4f17eb0ae0" },
	{ 119, "31eba51c313a5c08226adf18d4a359cfdfd8d2e816b13f4af952f7ea6584dcfb" },
	{ 120, "2f3d335432c70b580af0e8e1b3674a7c020d683aa5f73aaaedfdc55af904c21c" },
	{ 1000000,
	    "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0" },
};

/* A fixed xorshift sequence, so every run hashes the same "random" bytes. */
static uint32_t
next_random(uint32_t *state)
{
	uint32_t x = *state;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	*state = x;
	return (x);
}

static void
fill_random(uint8_t *buffer, size_t length, uint32_t seed)
{
	uint32_t state = seed;

	for (size_t i = 0; i < length; i++)
		buffer[i] = (uint8_t)next_random(&state);
}

static void
hex_of(const void *data, size_t length, cm2_fastpath_set_t fastpaths,
    char hex[CM2_SHA256_HEX_SIZE])
{
	cm2_sha256_digest_t digest;

	cm2_sha256(data, length, fastpaths, &digest);
	cm2_sha256_format_hex(&digest, hex);
}

static void
test_published_vectors(test_context_t *context)
{
	char hex[CM2_SHA256_HEX_SIZE];

	for (size_t i = 0; i < CM2_NITEMS(published_vectors); i++) {
		const digest_vector_t *vector = &published_vectors[i];

		hex_of(vector->message, strlen(vector->message),
		    context->fastpaths, hex);
		TEST_CHECK(context, strcmp(hex, vector->expected_hex) == 0,
		    "message \"%.20s...\" hashed to %s, expected %s",
		    vector->message, hex, vector->expected_hex);
	}
}

static void
test_padding_boundaries(test_context_t *context)
{
	char hex[CM2_SHA256_HEX_SIZE];
	uint8_t *message;

	message = malloc(1000000);
	if (!TEST_REQUIRE(context, message != NULL,
	    "cannot allocate the message"))
		return;
	memset(message, 'a', 1000000);

	for (size_t i = 0; i < CM2_NITEMS(boundary_vectors); i++) {
		const repeated_vector_t *vector = &boundary_vectors[i];

		hex_of(message, vector->length, context->fastpaths, hex);
		TEST_CHECK(context, strcmp(hex, vector->expected_hex) == 0,
		    "%zu bytes of 'a' hashed to %s, expected %s",
		    vector->length, hex, vector->expected_hex);
	}
	free(message);
}

/*
 * The fast path equals the reference: random messages of every length up
 * to four blocks and some longer ones hash the same with the host's
 * SHA-256 instructions and with the portable code. On a host without the
 * instructions both runs take the reference path.
 */
static void
test_fast_path_matches_reference(test_context_t *context)
{
	cm2_sha256_digest_t reference, fast;
	uint8_t message[4096];

	fill_random(message, sizeof(message), 0x1234567);
	for (size_t length = 0; length <= sizeof(message);
	    length += length < 256 ? 1 : 61) {
		cm2_sha256(message, length, cm2_fastpath_set_none(),
		    &reference);
		cm2_sha256(message, length, context->fastpaths, &fast);
		TEST_CHECK(context, bcmp(reference.bytes, fast.bytes,
		    sizeof(reference.bytes)) == 0,
		    "length %zu: fast path differs from reference", length);
	}
}

/*
 * An incremental hash equals the one-shot hash of the same bytes however
 * the message is split. The message spans more than three blocks, so the
 * splits cover every offset within a block, a piece that fills the
 * partial block exactly, pieces of whole blocks, and empty pieces at
 * either end. The oracle is the one-shot reference, with every fast path
 * off; the incremental hash runs under the harness's set, so the hardware
 * build's incremental path is compared with the portable one-shot path.
 */
#define SPLIT_MESSAGE_BYTES	(3 * CM2_SHA256_BLOCK_SIZE + 17)

static void
hash_in_two_pieces(const uint8_t *message, size_t length, size_t split,
    cm2_fastpath_set_t fastpaths, cm2_sha256_digest_t *digest)
{
	cm2_sha256_context_t sha;

	cm2_sha256_begin(&sha, fastpaths);
	cm2_sha256_update(&sha, message, split);
	cm2_sha256_update(&sha, message + split, length - split);
	cm2_sha256_end(&sha, digest);
}

static void
test_incremental_split_anywhere(test_context_t *context)
{
	uint8_t message[SPLIT_MESSAGE_BYTES];
	cm2_sha256_digest_t reference, incremental;

	fill_random(message, sizeof(message), 0x2468ace);
	for (size_t length = 0; length <= sizeof(message); length++) {
		cm2_sha256(message, length, cm2_fastpath_set_none(),
		    &reference);
		for (size_t split = 0; split <= length; split++) {
			hash_in_two_pieces(message, length, split,
			    context->fastpaths, &incremental);
			TEST_CHECK(context, bcmp(reference.bytes,
			    incremental.bytes, sizeof(reference.bytes)) == 0,
			    "length %zu split at %zu: incremental differs "
			    "from one-shot", length, split);
		}
	}
}

/*
 * Three pieces, the first two ending at every pair of offsets, and a
 * message fed one byte at a time: as many updates as bytes.
 */
static void
test_incremental_many_pieces(test_context_t *context)
{
	uint8_t message[SPLIT_MESSAGE_BYTES];
	cm2_sha256_digest_t reference, incremental;
	cm2_sha256_context_t sha;
	size_t length = sizeof(message);

	fill_random(message, length, 0x13579bd);
	cm2_sha256(message, length, cm2_fastpath_set_none(), &reference);

	for (size_t first = 0; first <= length; first += 3) {
		for (size_t second = first; second <= length; second++) {
			cm2_sha256_begin(&sha, context->fastpaths);
			cm2_sha256_update(&sha, message, first);
			cm2_sha256_update(&sha, message + first,
			    second - first);
			cm2_sha256_update(&sha, message + second,
			    length - second);
			cm2_sha256_end(&sha, &incremental);
			TEST_CHECK(context, bcmp(reference.bytes,
			    incremental.bytes, sizeof(reference.bytes)) == 0,
			    "pieces ending at %zu and %zu: incremental "
			    "differs from one-shot", first, second);
		}
	}

	cm2_sha256_begin(&sha, context->fastpaths);
	for (size_t i = 0; i < length; i++)
		cm2_sha256_update(&sha, &message[i], 1);
	cm2_sha256_end(&sha, &incremental);
	TEST_CHECK(context, bcmp(reference.bytes, incremental.bytes,
	    sizeof(reference.bytes)) == 0,
	    "byte-at-a-time hash differs from one-shot");
}

/*
 * The incremental path over the published million 'a's, in pieces of a
 * prime size so they straddle every block offset, and an empty update
 * with no data, which adds nothing.
 */
static void
test_incremental_published(test_context_t *context)
{
	static const char million_a_hex[] =
	    "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0";
	static const char empty_hex[] =
	    "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
	cm2_sha256_context_t sha;
	cm2_sha256_digest_t digest;
	char hex[CM2_SHA256_HEX_SIZE];
	uint8_t piece[997];
	size_t left = 1000000;

	memset(piece, 'a', sizeof(piece));
	cm2_sha256_begin(&sha, context->fastpaths);
	while (left > 0) {
		size_t length = left < sizeof(piece) ? left : sizeof(piece);

		cm2_sha256_update(&sha, piece, length);
		left -= length;
	}
	cm2_sha256_end(&sha, &digest);
	cm2_sha256_format_hex(&digest, hex);
	TEST_CHECK(context, strcmp(hex, million_a_hex) == 0,
	    "a million 'a's in pieces hashed to %s, expected %s", hex,
	    million_a_hex);

	cm2_sha256_begin(&sha, context->fastpaths);
	cm2_sha256_update(&sha, NULL, 0);
	cm2_sha256_end(&sha, &digest);
	cm2_sha256_format_hex(&digest, hex);
	TEST_CHECK(context, strcmp(hex, empty_hex) == 0,
	    "the empty message hashed to %s, expected %s", hex, empty_hex);
}

/* Leave a recognizable pattern in the stack below the caller's frame. */
static void
dirty_stack(void)
{
	volatile uint8_t junk[4096];

	for (size_t i = 0; i < sizeof(junk); i++)
		junk[i] = 0xa5;
}

/*
 * Begin defines every byte of the state it hands out: FreeBSD's init sets
 * the chaining value and the bit count but not the partial block, so a
 * begin that copied its stack context unprepared would hand out whatever
 * the stack held. The stack is dirtied first, at the depth begin's frame
 * will occupy (the call goes through a volatile pointer so it is not
 * inlined), and the partial block must come back zero.
 */
static void
test_begin_defines_context(test_context_t *context)
{
	static void (*volatile dirty)(void) = dirty_stack;
	static const uint8_t zero[CM2_SHA256_BLOCK_SIZE];
	cm2_sha256_context_t sha;

	dirty();
	cm2_sha256_begin(&sha, context->fastpaths);
	TEST_CHECK(context, bcmp(sha.private_buffer, zero, sizeof(zero)) == 0,
	    "begin handed out undefined bytes in the partial block");
	TEST_CHECK(context, sha.private_bit_count == 0,
	    "begin left a bit count of %llu",
	    (unsigned long long)sha.private_bit_count);
}

/*
 * The two builds are distinct code, and the fast-path set chooses between
 * them: the instruction-based build runs exactly when the set enables it,
 * so the toggled runs above really compare two implementations.
 */
static void
test_set_chooses_between_builds(test_context_t *context)
{
	uintptr_t reference, chosen;
	bool enabled;

	reference = cm2_sha256_code_address(cm2_fastpath_set_none());
	chosen = cm2_sha256_code_address(context->fastpaths);
	enabled = cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_SHA256_HW);
	TEST_CHECK(context, (chosen != reference) == enabled,
	    "fast path enabled: %d, but the code %s the reference build",
	    enabled, chosen == reference ? "is" : "is not");

	if (cm2_fastpath_available(CM2_FASTPATH_SHA256_HW))
		TEST_CHECK(context, cm2_sha256_code_address(
		    cm2_fastpath_set_default()) != reference,
		    "the instruction-based build is the portable code");
}

static void
test_hex_format(test_context_t *context)
{
	cm2_sha256_digest_t digest;
	char hex[CM2_SHA256_HEX_SIZE];

	for (int i = 0; i < CM2_SHA256_DIGEST_SIZE; i++)
		digest.bytes[i] = (uint8_t)(i * 8 + 7);
	cm2_sha256_format_hex(&digest, hex);
	TEST_CHECK(context, strcmp(hex, "070f171f272f373f474f575f676f777f"
	    "878f979fa7afb7bfc7cfd7dfe7eff7ff") == 0,
	    "hex form is %s", hex);
}

static const test_case_t cases[] = {
	TEST_CASE(test_published_vectors),
	TEST_CASE(test_padding_boundaries),
	TEST_CASE(test_fast_path_matches_reference),
	TEST_CASE(test_incremental_split_anywhere),
	TEST_CASE(test_incremental_many_pieces),
	TEST_CASE(test_incremental_published),
	TEST_CASE(test_begin_defines_context),
	TEST_CASE(test_set_chooses_between_builds),
	TEST_CASE(test_hex_format),
};

int
main(void)
{
	return (test_main("sha256", cases, CM2_NITEMS(cases)));
}

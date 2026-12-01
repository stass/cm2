/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Known-file table and input identification tests.
 *
 * The proprietary files themselves are not available here; the tool test
 * tests/tools/cm2-assets.sh identifies them when CM2_RUNTIME_DIR is set,
 * and QEMU's bundled firmware when CM2_OPENBIOS_SPARC32 names it.
 * These cases check the table's own consistency and every identification
 * path that a file of our own can reach.
 */

#include <sys/stat.h>

#include <ctype.h>
#include <inttypes.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/assets.h>
#include <cm2/config.h>
#include <cm2/sha256.h>

#include "harness.h"

static const char sample_contents[] = "not a microcode image\n";

static bool
parse_hex_digest(const char *hex, cm2_sha256_digest_t *digest)
{
	for (int i = 0; i < CM2_SHA256_DIGEST_SIZE; i++) {
		unsigned int byte;

		if (sscanf(hex + 2 * i, "%2x", &byte) != 1)
			return (false);
		digest->bytes[i] = (uint8_t)byte;
	}
	return (true);
}

static bool
is_lowercase_hex(const char *text, size_t length)
{
	if (strlen(text) != length)
		return (false);
	for (size_t i = 0; i < length; i++) {
		if (!isdigit((unsigned char)text[i]) &&
		    (text[i] < 'a' || text[i] > 'f'))
			return (false);
	}
	return (true);
}

static void
test_table_is_consistent(test_context_t *context)
{
	size_t count = cm2_known_file_count();

	TEST_CHECK(context, count == 7, "table has %zu entries", count);
	for (size_t i = 0; i < count; i++) {
		const cm2_known_file_t *known = cm2_known_file_at(i);

		TEST_CHECK(context, is_lowercase_hex(known->sha256_hex, 64),
		    "entry %zu: digest \"%s\" is not 64 lowercase hex digits",
		    i, known->sha256_hex);
		TEST_CHECK(context, known->size > 0, "entry %zu has size 0", i);
		if (cm2_asset_kind_is_microcode(known->kind))
			TEST_CHECK(context, known->microcode.version == 6104,
			    "entry %zu: microcode %u", i,
			    known->microcode.version);
		TEST_CHECK(context, known->name != NULL &&
		    known->release != NULL && known->origin != NULL,
		    "entry %zu lacks a description", i);
		for (size_t j = 0; j < i; j++)
			TEST_CHECK(context, strcmp(known->sha256_hex,
			    cm2_known_file_at(j)->sha256_hex) != 0,
			    "entries %zu and %zu share a digest", j, i);
	}
}

/* Each entry is found by its digest and size, and only with both. */
static void
test_lookup_by_digest(test_context_t *context)
{
	for (size_t i = 0; i < cm2_known_file_count(); i++) {
		const cm2_known_file_t *known = cm2_known_file_at(i);
		cm2_sha256_digest_t digest;

		if (!TEST_REQUIRE(context, parse_hex_digest(known->sha256_hex,
		    &digest), "entry %zu: bad hex", i))
			continue;
		TEST_CHECK(context, cm2_known_file_find(&digest, known->size) ==
		    known, "entry %zu not found by its digest", i);
		TEST_CHECK(context, cm2_known_file_find(&digest,
		    known->size + 1) == NULL,
		    "entry %zu found with the wrong size", i);
		digest.bytes[31] ^= 1;
		TEST_CHECK(context, cm2_known_file_find(&digest, known->size) ==
		    NULL, "entry %zu found with a wrong digest", i);
	}
}

/* Larger than any file these cases write. */
#define TEST_MAX_BYTES		4096
static cm2_input_request_t
request_for(test_context_t *context, cm2_input_role_t role)
{
	cm2_input_request_t request;

	request.role = role;
	request.max_bytes = TEST_MAX_BYTES;
	request.fastpaths = context->fastpaths;
	return (request);
}

/*
 * A file the table does not hold loads under every looked-up role, marked
 * unknown, with its digest; its warning names the digest and not the
 * path. A recorded file is neither known nor unknown and has no warning.
 */
static void
test_unknown_file(test_context_t *context)
{
	static const cm2_input_role_t roles[] = {
		CM2_INPUT_ANY_KNOWN, CM2_INPUT_CONTROL_STORE_IMAGE,
		CM2_INPUT_SYMBOL_FILE, CM2_INPUT_FIRMWARE,
	};
	char path[PATH_MAX], expected_hex[CM2_SHA256_HEX_SIZE];
	cm2_input_request_t request;
	cm2_sha256_digest_t expected;
	cm2_input_t input;
	cm2_error_t error, warning;

	if (!test_write_temp_file(context, sample_contents,
	    sizeof(sample_contents) - 1, path))
		return;
	cm2_sha256(sample_contents, sizeof(sample_contents) - 1,
	    cm2_fastpath_set_none(), &expected);
	cm2_sha256_format_hex(&expected, expected_hex);

	for (size_t i = 0; i < CM2_NITEMS(roles); i++) {
		request = request_for(context, roles[i]);
		cm2_error_clear(&error);
		if (!TEST_REQUIRE_STATUS(context, cm2_input_load(path,
		    &request, &input, &error), CM2_OK, &error))
			continue;
		TEST_CHECK(context, input.identity.known == NULL &&
		    input.identity.unknown, "role %zu: not marked unknown", i);
		TEST_CHECK(context, bcmp(input.identity.digest.bytes,
		    expected.bytes, sizeof(expected.bytes)) == 0,
		    "role %zu: wrong digest for an unknown file", i);
		cm2_error_clear(&warning);
		TEST_CHECK(context, cm2_input_unknown_warning(&input.identity,
		    &warning) && strstr(warning.message, expected_hex) !=
		    NULL && strstr(warning.message, "not a known input file") !=
		    NULL && strstr(warning.message, path) == NULL,
		    "role %zu: warning \"%s\"", i, warning.message);
		cm2_input_free(&input);
	}

	request = request_for(context, CM2_INPUT_RECORDED);
	if (TEST_REQUIRE_STATUS(context, cm2_input_load(path, &request,
	    &input, &error), CM2_OK, &error)) {
		cm2_error_clear(&warning);
		TEST_CHECK(context, !input.identity.unknown &&
		    !cm2_input_unknown_warning(&input.identity, &warning) &&
		    warning.message[0] == '\0',
		    "a recorded file is unknown or warned about");
		cm2_input_free(&input);
	}

	(void)unlink(path);
}

/* The bytes handed back are the bytes that were identified. */
static void
test_recorded_file(test_context_t *context)
{
	char path[PATH_MAX];
	cm2_input_request_t request;
	cm2_sha256_digest_t of_bytes;
	cm2_input_t input;
	cm2_error_t error;
	size_t length;

	length = sizeof(sample_contents) - 1;
	if (!test_write_temp_file(context, sample_contents, length, path))
		return;

	request = request_for(context, CM2_INPUT_RECORDED);
	cm2_error_clear(&error);
	if (TEST_REQUIRE_STATUS(context, cm2_input_load(path, &request,
	    &input, &error), CM2_OK, &error)) {
		TEST_CHECK(context, input.identity.known == NULL,
		    "recorded file is known");
		if (TEST_REQUIRE(context, input.identity.size == length,
		    "size %zu, expected %zu", input.identity.size, length)) {
			TEST_CHECK(context, bcmp(input.bytes, sample_contents,
			    length) == 0, "the bytes are not the file's");
			cm2_sha256(input.bytes, length,
			    cm2_fastpath_set_none(), &of_bytes);
			TEST_CHECK(context, bcmp(input.identity.digest.bytes,
			    of_bytes.bytes, sizeof(of_bytes.bytes)) == 0,
			    "the digest is not that of the bytes");
		}
		cm2_input_free(&input);
		TEST_CHECK(context, input.bytes == NULL,
		    "cm2_input_free left the bytes pointer set");
		cm2_input_free(&input);
	}

	(void)unlink(path);
}

/* A file may be exactly max_bytes long, and no longer. */
static void
test_size_limit(test_context_t *context)
{
	char path[PATH_MAX];
	cm2_input_request_t request;
	cm2_input_t input;
	cm2_error_t error;
	size_t length;

	length = sizeof(sample_contents) - 1;
	if (!test_write_temp_file(context, sample_contents, length, path))
		return;

	request = request_for(context, CM2_INPUT_RECORDED);
	request.max_bytes = length;
	cm2_error_clear(&error);
	if (TEST_REQUIRE_STATUS(context, cm2_input_load(path, &request,
	    &input, &error), CM2_OK, &error))
		cm2_input_free(&input);

	request.max_bytes = length - 1;
	TEST_CHECK_STATUS(context, cm2_input_load(path, &request, &input,
	    &error), CM2_ERR_INVALID, &error);
	TEST_CHECK(context, input.bytes == NULL,
	    "an oversized input kept bytes");

	/* A limit with no room for the end-of-file probe is refused. */
	request.max_bytes = SIZE_MAX;
	TEST_CHECK_STATUS(context, cm2_input_load(path, &request, &input,
	    &error), CM2_ERR_INVALID, &error);
	TEST_CHECK(context, input.bytes == NULL,
	    "a refused limit kept bytes");

	(void)unlink(path);
}

static void
test_paths_that_are_not_files(test_context_t *context)
{
	char dir[PATH_MAX], fifo[PATH_MAX + 8];
	cm2_input_request_t request;
	cm2_input_t input;
	cm2_error_t error;

	request = request_for(context, CM2_INPUT_RECORDED);
	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, cm2_input_load("/nonexistent/file",
	    &request, &input, &error), CM2_ERR_IO, &error);

	if (!test_make_temp_dir(context, dir))
		return;
	TEST_CHECK_STATUS(context, cm2_input_load(dir, &request, &input,
	    &error), CM2_ERR_INVALID, &error);

	(void)snprintf(fifo, sizeof(fifo), "%s/fifo", dir);
	if (TEST_REQUIRE(context, mkfifo(fifo, 0600) == 0, "mkfifo failed")) {
		TEST_CHECK_STATUS(context, cm2_input_load(fifo, &request,
		    &input, &error), CM2_ERR_INVALID, &error);
		(void)unlink(fifo);
	}
	(void)rmdir(dir);
}

/* A known microcode file must be built for the configured model. */
static void
test_variant_must_match_config(test_context_t *context)
{
	cm2_input_identity_t identity;
	cm2_config_t config;
	cm2_error_t error;

	bzero(&config, sizeof(config));
	config.model = CM2_MODEL_CM2;

	for (size_t i = 0; i < cm2_known_file_count(); i++) {
		const cm2_known_file_t *known = cm2_known_file_at(i);
		cm2_status_t expected;

		bzero(&identity, sizeof(identity));
		identity.known = known;
		/* Firmware runs in the front end and names no model. */
		if (!cm2_asset_kind_is_microcode(known->kind))
			expected = CM2_OK;
		else if (known->microcode.model == CM2_MODEL_CM2)
			expected = CM2_OK;
		else
			expected = CM2_ERR_MISMATCH;
		cm2_error_clear(&error);
		TEST_CHECK_STATUS(context, cm2_input_check_config(&identity,
		    &config, &error), expected, &error);
	}

	/* Unidentified inputs carry no variant to compare. */
	bzero(&identity, sizeof(identity));
	TEST_CHECK(context, cm2_input_check_config(&identity, &config, NULL) ==
	    CM2_OK, "unidentified input failed the variant check");
}

/*
 * The table's three images and three symbol files pair up by build: each
 * image shares its build with exactly one symbol file, of its own model and
 * microcode, and with no other image.
 */
static void
test_images_pair_with_symbol_files(test_context_t *context)
{
	size_t images = 0;

	for (size_t i = 0; i < cm2_known_file_count(); i++) {
		const cm2_known_file_t *image = cm2_known_file_at(i);
		size_t symbol_files = 0, other_images = 0;

		if (image->kind != CM2_ASSET_CONTROL_STORE_IMAGE)
			continue;
		images++;
		TEST_CHECK(context, cm2_known_file_same_build(image, image),
		    "entry %zu is not of its own build", i);
		for (size_t j = 0; j < cm2_known_file_count(); j++) {
			const cm2_known_file_t *other = cm2_known_file_at(j);

			if (j == i || !cm2_known_file_same_build(image, other))
				continue;
			if (other->kind == CM2_ASSET_CONTROL_STORE_IMAGE) {
				other_images++;
				continue;
			}
			symbol_files++;
			TEST_CHECK(context, cm2_asset_kind_is_microcode(
			    other->kind) && other->microcode.model ==
			    image->microcode.model &&
			    other->microcode.version ==
			    image->microcode.version,
			    "entries %zu and %zu share a build but not a "
			    "machine", i, j);
			TEST_CHECK(context, cm2_known_file_same_build(other,
			    image), "the build test is not symmetric for "
			    "entries %zu and %zu", i, j);
		}
		TEST_CHECK(context, symbol_files == 1 && other_images == 0,
		    "entry %zu shares its build with %zu symbol files and "
		    "%zu images", i, symbol_files, other_images);
	}
	TEST_CHECK(context, images == 3, "table has %zu images", images);
}

/*
 * The table holds one firmware image: QEMU 11.1.2's bundled OpenBIOS, of
 * the size and hash research survey section 12 measured, which lacks the
 * 600MP's vme node, so the launcher must pass the NVRAM script with it.
 * It is found by digest and size like any entry and is no microcode.
 */
static void
test_bundled_openbios_entry(test_context_t *context)
{
	static const char openbios_hex[] =
	    "bf6e231eeea72b17f97055a20de1195005cf79cbd6c118b7ca89287b4a77fd1f";
	const cm2_known_file_t *found, *firmware = NULL;
	cm2_sha256_digest_t digest;
	size_t firmware_count = 0;

	for (size_t i = 0; i < cm2_known_file_count(); i++) {
		const cm2_known_file_t *known = cm2_known_file_at(i);

		TEST_CHECK(context, cm2_asset_kind_is_microcode(known->kind) ==
		    (known->kind != CM2_ASSET_FIRMWARE),
		    "entry %zu: kind %s misclassified", i,
		    cm2_asset_kind_name(known->kind));
		if (known->kind != CM2_ASSET_FIRMWARE)
			continue;
		firmware_count++;
		firmware = known;
	}
	if (!TEST_REQUIRE(context, firmware_count == 1 && firmware != NULL,
	    "table has %zu firmware images, expected 1", firmware_count))
		return;

	TEST_CHECK(context, strcmp(firmware->sha256_hex, openbios_hex) == 0 &&
	    firmware->size == 382048 &&
	    strcmp(firmware->name, "openbios-sparc32") == 0,
	    "firmware entry is %s, %" PRIu64 " bytes, named %s",
	    firmware->sha256_hex, firmware->size, firmware->name);
	TEST_CHECK(context, firmware->firmware.lacks_vme_node,
	    "the bundled OpenBIOS is said to have the vme node");
	TEST_CHECK(context, strcmp(cm2_asset_kind_name(firmware->kind),
	    "firmware image") == 0, "firmware kind is named \"%s\"",
	    cm2_asset_kind_name(firmware->kind));

	if (!TEST_REQUIRE(context, parse_hex_digest(openbios_hex, &digest),
	    "cannot parse the OpenBIOS digest"))
		return;
	found = cm2_known_file_find(&digest, 382048);
	TEST_CHECK(context, found == firmware,
	    "the OpenBIOS digest does not find the firmware entry");
}

static const test_case_t cases[] = {
	TEST_CASE(test_table_is_consistent),
	TEST_CASE(test_bundled_openbios_entry),
	TEST_CASE(test_lookup_by_digest),
	TEST_CASE(test_unknown_file),
	TEST_CASE(test_recorded_file),
	TEST_CASE(test_size_limit),
	TEST_CASE(test_paths_that_are_not_files),
	TEST_CASE(test_variant_must_match_config),
	TEST_CASE(test_images_pair_with_symbol_files),
};

int
main(void)
{
	return (test_main("assets", cases, CM2_NITEMS(cases)));
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Control-store image tests: images built here, valid, of the largest
 * size, and with each defect the parser refuses, each refused by its own
 * check; word assembly from little-endian halfwords; layout selection;
 * and the layout digest against SHA-256 of bytes the test serializes
 * itself.
 *
 * The recovered images are checked too when CM2_RUNTIME_DIR names the
 * cm-runtime-6104 directory of the cmss611 archive and
 * CM2_CMSS61_F6104_DIR the macrocode/cm2/paris/f6104 directory of CMSS 6.1
 * tape 2: their used-address counts (research survey sections 6 and 18.4)
 * and that every mapped word decodes without a fault. The checks print
 * counts and verdicts only, never a word. Without the variables they are
 * skipped with a message.
 */

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/assets.h>
#include <cm2/config.h>
#include <cm2/microcode.h>
#include <cm2/sha256.h>

#include "harness.h"
#include "seq/microword.h"

#define MAP_ENTRIES		CM2_CONTROL_STORE_WORDS
#define MAP_BYTES		((size_t)MAP_ENTRIES * 4)
#define PRIMARY_COUNT		0
#define ALTERNATE_COUNT		(4 + MAP_BYTES)
#define POOL_COUNT		(8 + 2 * MAP_BYTES)
#define POOL			(12 + 2 * MAP_BYTES)
#define HALFWORDS_PER_WORD	8

/* An image built in memory. */
typedef struct test_image {
	uint8_t	*bytes;
	size_t	 size;
	uint32_t nwords;
} test_image_t;

static void
put_le32(uint8_t *bytes, uint32_t value)
{
	bytes[0] = (uint8_t)value;
	bytes[1] = (uint8_t)(value >> 8);
	bytes[2] = (uint8_t)(value >> 16);
	bytes[3] = (uint8_t)(value >> 24);
}

/* Halfword h of pool word k: every halfword of a small pool is distinct. */
static uint16_t
pool_halfword(uint32_t k, int h)
{
	return ((uint16_t)(((uint32_t)h + 1) * 0x1111u ^ (k << 1)));
}

/* Pool word k as cm2_cs_image_word() must assemble it. */
static cm2_microword_t
pool_word(uint32_t k)
{
	cm2_microword_t word;

	for (int j = 0; j < 4; j++)
		word.word[j] = (uint32_t)pool_halfword(k, 2 * j) |
		    ((uint32_t)pool_halfword(k, 2 * j + 1) << 16);
	return (word);
}

/*
 * An image of nwords pool words with every address of both maps unused;
 * extra bytes of room at the end, for the cases that append some.
 */
static bool
image_new(test_context_t *context, test_image_t *image, uint32_t nwords,
    size_t extra)
{
	image->nwords = nwords;
	image->size = POOL + (size_t)nwords * CM2_MICROWORD_BYTES;
	image->bytes = malloc(image->size + extra);
	if (!TEST_REQUIRE(context, image->bytes != NULL,
	    "no memory for a test image"))
		return (false);
	memset(image->bytes, 0xff, image->size + extra);
	put_le32(image->bytes + PRIMARY_COUNT, MAP_ENTRIES);
	put_le32(image->bytes + ALTERNATE_COUNT, MAP_ENTRIES);
	put_le32(image->bytes + POOL_COUNT, nwords * HALFWORDS_PER_WORD);
	for (uint32_t k = 0; k < nwords; k++) {
		for (int h = 0; h < HALFWORDS_PER_WORD; h++) {
			uint16_t halfword = pool_halfword(k, h);
			uint8_t *at = image->bytes + POOL +
			    (size_t)k * CM2_MICROWORD_BYTES + 2 * (size_t)h;

			at[0] = (uint8_t)halfword;
			at[1] = (uint8_t)(halfword >> 8);
		}
	}
	return (true);
}

static void
image_map(test_image_t *image, cm2_layout_t layout, uint32_t address,
    uint32_t index)
{
	size_t map = layout == CM2_LAYOUT_PRIMARY ? PRIMARY_COUNT + 4 :
	    ALTERNATE_COUNT + 4;

	put_le32(image->bytes + map + (size_t)address * 4, index);
}

/* A small valid image: some addresses of each layout mapped. */
static bool
valid_image(test_context_t *context, test_image_t *image, size_t extra)
{
	if (!image_new(context, image, 10, extra))
		return (false);
	for (uint32_t a = 0; a < 100; a++)
		image_map(image, CM2_LAYOUT_PRIMARY, a, a % 10);
	for (uint32_t a = 65000; a < MAP_ENTRIES; a++)
		image_map(image, CM2_LAYOUT_ALTERNATE, a, (a * 7) % 10);
	return (true);
}

static bool
image_is_zero(const cm2_cs_image_t *image)
{
	static const cm2_cs_image_t zero;

	return (memcmp(image, &zero, sizeof(zero)) == 0);
}

static void
test_valid_image(test_context_t *context)
{
	test_image_t built;
	cm2_cs_image_t image;
	cm2_error_t error;

	if (!valid_image(context, &built, 0))
		return;
	cm2_error_clear(&error);
	if (TEST_REQUIRE_STATUS(context, cm2_cs_image_parse(built.bytes,
	    built.size, &image, &error), CM2_OK, &error)) {
		TEST_CHECK(context, image.nwords == 10, "%u pool words",
		    (unsigned int)image.nwords);
		TEST_CHECK(context, image.used[CM2_LAYOUT_PRIMARY] == 100 &&
		    image.used[CM2_LAYOUT_ALTERNATE] == 536,
		    "used %u and %u addresses",
		    (unsigned int)image.used[CM2_LAYOUT_PRIMARY],
		    (unsigned int)image.used[CM2_LAYOUT_ALTERNATE]);
	}
	free(built.bytes);
}

/*
 * A mapped address gives its pool word, assembled from eight distinct
 * halfwords in the right order; an unused one gives false, the zero word
 * and CM2_CS_UNUSED.
 */
static void
test_word_assembly(test_context_t *context)
{
	test_image_t built;
	cm2_cs_image_t image;
	cm2_microword_t word, expected, zero = { { 0 } };
	uint32_t index;

	if (!valid_image(context, &built, 0))
		return;
	if (!TEST_REQUIRE(context, cm2_cs_image_parse(built.bytes, built.size,
	    &image, NULL) == CM2_OK, "the valid image is refused"))
		goto out;

	expected = pool_word(7);
	TEST_CHECK(context, expected.word[0] == (0x1111u ^ 14u) +
	    ((0x2222u ^ 14u) << 16), "the test's halfword order is wrong");
	TEST_CHECK(context, cm2_cs_image_word(&image, CM2_LAYOUT_PRIMARY, 17,
	    &word, &index) && index == 7 &&
	    memcmp(&word, &expected, sizeof(word)) == 0,
	    "address 17 gives pool word %u: %08x %08x %08x %08x",
	    (unsigned int)index, (unsigned int)word.word[3],
	    (unsigned int)word.word[2], (unsigned int)word.word[1],
	    (unsigned int)word.word[0]);

	expected = pool_word((65535u * 7) % 10);
	TEST_CHECK(context, cm2_cs_image_word(&image, CM2_LAYOUT_ALTERNATE,
	    65535, &word, NULL) && memcmp(&word, &expected,
	    sizeof(word)) == 0, "alternate address 65535 is wrong");

	memset(&word, 0xaa, sizeof(word));
	TEST_CHECK(context, !cm2_cs_image_word(&image, CM2_LAYOUT_PRIMARY,
	    100, &word, &index) && index == CM2_CS_UNUSED &&
	    memcmp(&word, &zero, sizeof(word)) == 0,
	    "an unused address gives a word");
out:
	free(built.bytes);
}

/* One refused image: how it is made from the valid one, and its size. */
typedef enum defect {
	DEFECT_TOO_SHORT,
	DEFECT_TOO_LONG,
	DEFECT_PRIMARY_COUNT,
	DEFECT_ALTERNATE_COUNT,
	DEFECT_TRUNCATED_PRIMARY,
	DEFECT_TRUNCATED_ALTERNATE_COUNT,
	DEFECT_TRUNCATED_ALTERNATE,
	DEFECT_TRUNCATED_POOL_COUNT,
	DEFECT_TRUNCATED_POOL,
	DEFECT_POOL_NOT_WHOLE_WORDS,
	DEFECT_POOL_TOO_LARGE,
	DEFECT_BYTES_AFTER_POOL,
	DEFECT_INDEX_AT_POOL_END,
	DEFECT_ALTERNATE_INDEX_AT_POOL_END,
	DEFECT_COUNT
} defect_t;

/*
 * Each defect, and text of the diagnostic that refuses it. Some checks
 * back others up: no image above the size limit or with a pool too large
 * for the maps can end where its pool does, so the end-of-pool check would
 * refuse those too. The diagnostic shows which check refused the image.
 */
static const struct {
	const char	*name;
	const char	*message;
} defects[DEFECT_COUNT] = {
	[DEFECT_TOO_SHORT] = { "11 bytes", "too short for its three counts" },
	[DEFECT_TOO_LONG] = { "one byte above the limit",
	    "2621453 bytes, more than 2621452" },
	[DEFECT_PRIMARY_COUNT] = { "a primary map of 65,535 entries",
	    "the primary map has 65535 entries" },
	[DEFECT_ALTERNATE_COUNT] = { "an alternate map of 65,537 entries",
	    "the alternate map has 65537 entries" },
	[DEFECT_TRUNCATED_PRIMARY] = { "truncated in the primary map",
	    "the primary map runs past the end" },
	[DEFECT_TRUNCATED_ALTERNATE_COUNT] = {
	    "truncated in the alternate map's count",
	    "truncated before the alternate map count" },
	[DEFECT_TRUNCATED_ALTERNATE] = { "truncated in the alternate map",
	    "the alternate map runs past the end" },
	[DEFECT_TRUNCATED_POOL_COUNT] = { "truncated in the pool count",
	    "truncated before the pool count" },
	[DEFECT_TRUNCATED_POOL] = { "truncated in the pool",
	    "needs 160 bytes, the file has 159" },
	[DEFECT_POOL_NOT_WHOLE_WORDS] = { "a pool of 79 halfwords",
	    "holds 79 halfwords" },
	[DEFECT_POOL_TOO_LARGE] = { "a pool of 1,048,584 halfwords",
	    "131073 microwords, more than the maps can name" },
	[DEFECT_BYTES_AFTER_POOL] = { "a byte after the pool",
	    "needs 160 bytes, the file has 161" },
	[DEFECT_INDEX_AT_POOL_END] = { "a primary index at the pool's end",
	    "primary map address 5 names pool word 10 of 10" },
	[DEFECT_ALTERNATE_INDEX_AT_POOL_END] = {
	    "an alternate index at the pool's end",
	    "alternate map address 65535 names pool word 10 of 10" },
};

static void
test_refusals(test_context_t *context)
{
	for (int d = 0; d < DEFECT_COUNT; d++) {
		test_image_t built;
		cm2_cs_image_t image;
		cm2_error_t error;
		size_t size;

		if (d == DEFECT_TOO_LONG) {
			if (!image_new(context, &built, 0,
			    CM2_CS_IMAGE_MAX_BYTES))
				return;
		} else if (!valid_image(context, &built, 1)) {
			return;
		}
		size = built.size;

		switch ((defect_t)d) {
		case DEFECT_TOO_SHORT:
			size = 11;
			break;
		case DEFECT_TOO_LONG:
			size = CM2_CS_IMAGE_MAX_BYTES + 1;
			break;
		case DEFECT_PRIMARY_COUNT:
			put_le32(built.bytes + PRIMARY_COUNT, MAP_ENTRIES - 1);
			break;
		case DEFECT_ALTERNATE_COUNT:
			put_le32(built.bytes + ALTERNATE_COUNT,
			    MAP_ENTRIES + 1);
			break;
		case DEFECT_TRUNCATED_PRIMARY:
			size = PRIMARY_COUNT + 4 + MAP_BYTES - 1;
			break;
		case DEFECT_TRUNCATED_ALTERNATE_COUNT:
			size = ALTERNATE_COUNT + 2;
			break;
		case DEFECT_TRUNCATED_ALTERNATE:
			size = ALTERNATE_COUNT + 4 + 100;
			break;
		case DEFECT_TRUNCATED_POOL_COUNT:
			size = POOL_COUNT + 3;
			break;
		case DEFECT_TRUNCATED_POOL:
			size = built.size - 1;
			break;
		case DEFECT_POOL_NOT_WHOLE_WORDS:
			put_le32(built.bytes + POOL_COUNT, 79);
			break;
		case DEFECT_POOL_TOO_LARGE:
			put_le32(built.bytes + POOL_COUNT,
			    (2 * MAP_ENTRIES + 1) * HALFWORDS_PER_WORD);
			break;
		case DEFECT_BYTES_AFTER_POOL:
			size = built.size + 1;
			break;
		case DEFECT_INDEX_AT_POOL_END:
			image_map(&built, CM2_LAYOUT_PRIMARY, 5, built.nwords);
			break;
		case DEFECT_ALTERNATE_INDEX_AT_POOL_END:
			image_map(&built, CM2_LAYOUT_ALTERNATE, 65535,
			    built.nwords);
			break;
		case DEFECT_COUNT:
			break;
		}

		memset(&image, 0xaa, sizeof(image));
		cm2_error_clear(&error);
		TEST_CHECK(context, cm2_cs_image_parse(built.bytes, size,
		    &image, &error) == CM2_ERR_INVALID &&
		    image_is_zero(&image) &&
		    strstr(error.message, defects[d].message) != NULL,
		    "%s: not refused for it: %s", defects[d].name,
		    error.message);
		free(built.bytes);
	}
}

/*
 * The size limit is exact: an image whose pool holds every word the two
 * maps can name, 131,072, has CM2_CS_IMAGE_MAX_BYTES bytes and is
 * accepted.
 */
static void
test_largest_image(test_context_t *context)
{
	uint32_t largest_pool = 2 * MAP_ENTRIES;
	test_image_t built;
	cm2_cs_image_t image;
	cm2_error_t error;

	if (!image_new(context, &built, largest_pool, 0))
		return;
	for (uint32_t a = 0; a < MAP_ENTRIES; a++) {
		image_map(&built, CM2_LAYOUT_PRIMARY, a, a);
		image_map(&built, CM2_LAYOUT_ALTERNATE, a, MAP_ENTRIES + a);
	}
	TEST_CHECK(context, built.size == CM2_CS_IMAGE_MAX_BYTES,
	    "the largest image has %zu bytes, the limit is %d", built.size,
	    CM2_CS_IMAGE_MAX_BYTES);
	cm2_error_clear(&error);
	if (TEST_REQUIRE_STATUS(context, cm2_cs_image_parse(built.bytes,
	    built.size, &image, &error), CM2_OK, &error))
		TEST_CHECK(context, image.nwords == largest_pool &&
		    image.used[CM2_LAYOUT_PRIMARY] == MAP_ENTRIES &&
		    image.used[CM2_LAYOUT_ALTERNATE] == MAP_ENTRIES,
		    "%u pool words, %u and %u addresses used",
		    (unsigned int)image.nwords,
		    (unsigned int)image.used[CM2_LAYOUT_PRIMARY],
		    (unsigned int)image.used[CM2_LAYOUT_ALTERNATE]);
	free(built.bytes);
}

/* The loader takes the alternate layout for WTL3164 FPUs alone. */
static void
test_layout_for_fpu(test_context_t *context)
{
	TEST_CHECK(context, cm2_layout_for_fpu(CM2_FPU_NONE) ==
	    CM2_LAYOUT_PRIMARY, "no FPU: alternate layout");
	TEST_CHECK(context, cm2_layout_for_fpu(CM2_FPU_WTL3132) ==
	    CM2_LAYOUT_PRIMARY, "WTL3132: alternate layout");
	TEST_CHECK(context, cm2_layout_for_fpu(CM2_FPU_WTL3164) ==
	    CM2_LAYOUT_ALTERNATE, "WTL3164: primary layout");
	TEST_CHECK(context, strcmp(cm2_layout_name(CM2_LAYOUT_PRIMARY),
	    "primary") == 0 && strcmp(cm2_layout_name(CM2_LAYOUT_ALTERNATE),
	    "alternate") == 0, "layout names");
}

/*
 * The digest of a layout is SHA-256 of its 65,536 words, words 0 to 3 of
 * each in little-endian order and the zero word at an unused address; it
 * changes when one word does.
 */
static void
test_layout_digest(test_context_t *context)
{
	test_image_t built;
	cm2_cs_image_t image;
	cm2_sha256_digest_t digest, expected, changed;
	cm2_error_t error;
	uint8_t *serialized;

	if (!valid_image(context, &built, 0))
		return;
	serialized = calloc(MAP_ENTRIES, CM2_MICROWORD_BYTES);
	if (!TEST_REQUIRE(context, serialized != NULL, "no memory"))
		goto out;
	for (uint32_t a = 0; a < 100; a++) {
		cm2_microword_t word = pool_word(a % 10);

		for (int j = 0; j < 4; j++)
			put_le32(serialized + (size_t)a * CM2_MICROWORD_BYTES +
			    4 * (size_t)j, word.word[j]);
	}
	cm2_sha256(serialized, (size_t)MAP_ENTRIES * CM2_MICROWORD_BYTES,
	    context->fastpaths, &expected);

	if (!TEST_REQUIRE(context, cm2_cs_image_parse(built.bytes, built.size,
	    &image, NULL) == CM2_OK, "the valid image is refused"))
		goto out;
	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, cm2_layout_digest(&image,
	    CM2_LAYOUT_PRIMARY, context->fastpaths, &digest, &error), CM2_OK,
	    &error);
	TEST_CHECK(context, memcmp(&digest, &expected, sizeof(digest)) == 0,
	    "the layout digest differs from the serialized words'");

	built.bytes[POOL + 3] ^= 0x01;		/* pool word 0 */
	TEST_CHECK_STATUS(context, cm2_layout_digest(&image,
	    CM2_LAYOUT_PRIMARY, context->fastpaths, &changed, &error), CM2_OK,
	    &error);
	TEST_CHECK(context, memcmp(&digest, &changed, sizeof(digest)) != 0,
	    "a changed word leaves the digest");

	TEST_CHECK_STATUS(context, cm2_microword_sha256(NULL, 0,
	    context->fastpaths, &digest, &error), CM2_OK, &error);
	cm2_sha256("", 0, context->fastpaths, &expected);
	TEST_CHECK(context, memcmp(&digest, &expected, sizeof(digest)) == 0,
	    "the digest of no words is not SHA-256 of nothing");
out:
	free(serialized);
	free(built.bytes);
}

/* --- The recovered images ------------------------------------------------ */

typedef struct recovered_image {
	const char	*variable;	/* the directory's variable */
	const char	*file;		/* below the directory */
	const char	*label;
	uint32_t	 used[CM2_LAYOUT_COUNT];
} recovered_image_t;

/* Research survey section 6 (ARC611) and section 18.4 (tape 2). */
static const recovered_image_t recovered_images[] = {
	{ "CM2_RUNTIME_DIR", "microcode-cm2/paris-ucode.cs",
	    "CMOST 6.1.1", { 60812, 63342 } },
	{ "CM2_CMSS61_F6104_DIR", "paris-ucode.cs",
	    "CMSS 6.1 tape 2", { 60809, 63339 } },
};

/* Print a skip message once per process, not once per fast-path set. */
static void
skip_once(const recovered_image_t *recovered, bool *reported)
{
	if (*reported)
		return;
	*reported = true;
	printf("cs_image: %s checks skipped: %s is not set\n",
	    recovered->label, recovered->variable);
}

/* Every mapped word of a layout decodes without a fault. */
static void
check_words_defined(test_context_t *context,
    const recovered_image_t *recovered, const cm2_cs_image_t *image,
    cm2_layout_t layout)
{
	uint32_t faulted = 0, first_faulted = 0;

	for (uint32_t a = 0; a < CM2_CONTROL_STORE_WORDS; a++) {
		cm2_microword_t raw;
		microword_t w;

		if (!cm2_cs_image_word(image, layout, a, &raw, NULL))
			continue;
		microword_decode(&raw, &w);
		if (microword_defined(&w) && !w.faults.even_parity)
			continue;
		if (faulted++ == 0)
			first_faulted = a;
	}
	TEST_CHECK(context, faulted == 0, "%s %s layout: %u words with a "
	    "fault, the first at %u", recovered->label,
	    cm2_layout_name(layout), (unsigned int)faulted,
	    (unsigned int)first_faulted);
}

static void
test_recovered_images(test_context_t *context)
{
	static bool reported[CM2_NITEMS(recovered_images)];

	for (size_t i = 0; i < CM2_NITEMS(recovered_images); i++) {
		const recovered_image_t *recovered = &recovered_images[i];
		const char *directory = getenv(recovered->variable);
		cm2_input_request_t request = {
			.role = CM2_INPUT_CONTROL_STORE_IMAGE,
			.max_bytes = CM2_CS_IMAGE_MAX_BYTES,
			.fastpaths = context->fastpaths,
		};
		char path[PATH_MAX];
		cm2_input_t input;
		cm2_cs_image_t image;
		cm2_error_t error;
		int length;

		if (directory == NULL || directory[0] == '\0') {
			skip_once(recovered, &reported[i]);
			continue;
		}
		length = snprintf(path, sizeof(path), "%s/%s", directory,
		    recovered->file);
		if (!TEST_REQUIRE(context, length > 0 &&
		    (size_t)length < sizeof(path), "%s: path too long",
		    recovered->variable))
			continue;
		cm2_error_clear(&error);
		if (!TEST_REQUIRE_STATUS(context, cm2_input_load(path,
		    &request, &input, &error), CM2_OK, &error))
			continue;
		/* An unknown file loads too; these must be the known ones. */
		TEST_CHECK(context, input.identity.known != NULL,
		    "%s: %s is not a known image", recovered->label,
		    recovered->variable);
		if (TEST_REQUIRE_STATUS(context, cm2_cs_image_parse(input.bytes,
		    input.identity.size, &image, &error), CM2_OK, &error)) {
			for (int l = 0; l < CM2_LAYOUT_COUNT; l++) {
				TEST_CHECK(context, image.used[l] ==
				    recovered->used[l], "%s %s layout: %u "
				    "addresses used, expected %u",
				    recovered->label,
				    cm2_layout_name((cm2_layout_t)l),
				    (unsigned int)image.used[l],
				    (unsigned int)recovered->used[l]);
				check_words_defined(context, recovered, &image,
				    (cm2_layout_t)l);
			}
		}
		cm2_input_free(&input);
	}
}

static const test_case_t cases[] = {
	TEST_CASE(test_valid_image),
	TEST_CASE(test_word_assembly),
	TEST_CASE(test_refusals),
	TEST_CASE(test_largest_image),
	TEST_CASE(test_layout_for_fpu),
	TEST_CASE(test_layout_digest),
	TEST_CASE(test_recovered_images),
};

int
main(void)
{
	return (test_main("cs_image", cases, CM2_NITEMS(cases)));
}

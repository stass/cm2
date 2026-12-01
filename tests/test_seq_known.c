/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Known control-store contents: the loader's rewrite of address 13, which
 * selects one of the five dispatch cycles at addresses 14 to 18, and the
 * five digests of a layout that the known-contents table holds for it.
 *
 * The rewrite replaces the literal of the word at address 13 with the
 * target and corrects the parity bit (companion section 6). The test
 * checks it against the generated field metadata: the literal reads the
 * target, the parity of the 128 bits is odd, and no bit outside the
 * literal and the parity bit changes. The digests are checked against
 * SHA-256 of bytes the test serializes itself, with address 13's word
 * rewritten by the test's own parity fold, for images built here: address
 * 13 a clean jump to 16, a word whose literal holds more than the target,
 * and an unused address 13, in both layouts. Identification is checked
 * against a table the test builds from digests of its own, and the
 * build's table against the asset table.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/assets.h>
#include <cm2/error.h>
#include <cm2/microcode.h>
#include <cm2/sha256.h>

#include "harness.h"
#include "seq/microword.h"
#include "seq/seq_known.h"

#define MAP_ENTRIES		CM2_CONTROL_STORE_WORDS
#define MAP_BYTES		((size_t)MAP_ENTRIES * 4)
#define PRIMARY_MAP		4
#define ALTERNATE_MAP		(8 + MAP_BYTES)
#define POOL_COUNT		(8 + 2 * MAP_BYTES)
#define POOL			(12 + 2 * MAP_BYTES)
#define HALFWORDS_PER_WORD	8

/* The image's pool: the words the tests map at address 13 and elsewhere. */
enum {
	POOL_JUMP_16,		/* LIT 16, odd parity: a clean jump word */
	POOL_JUMP_17,		/* LIT 17, odd parity: another clean jump */
	POOL_LIT_EXTRA,		/* LIT 0x00010010: more than the target */
	POOL_OTHER,		/* a word mapped at the other addresses */
	POOL_WORDS
};

/* An image built in memory, and its parse. */
typedef struct test_image {
	uint8_t		*bytes;
	size_t		 size;
	cm2_cs_image_t	 parsed;
} test_image_t;

static void
put_le32(uint8_t *bytes, uint32_t value)
{
	bytes[0] = (uint8_t)value;
	bytes[1] = (uint8_t)(value >> 8);
	bytes[2] = (uint8_t)(value >> 16);
	bytes[3] = (uint8_t)(value >> 24);
}

/*
 * The test's own parity correction: fold the 128 bits, and flip the
 * parity field's bit when they hold an even number of ones.
 */
static void
fold_parity(cm2_microword_t *word)
{
	const microword_field_info_t *parity =
	    &microword_fields[MICROWORD_FIELD_ODD_PARITY];
	unsigned int ones = 0;

	for (int j = 0; j < 4; j++) {
		for (int b = 0; b < 32; b++)
			ones += (word->word[j] >> b) & 1u;
	}
	if (ones % 2 == 0)
		word->word[parity->bit / 32] ^=
		    UINT32_C(1) << (parity->bit % 32);
}

static bool
odd_parity(const cm2_microword_t *word)
{
	unsigned int ones = 0;

	for (int j = 0; j < 4; j++) {
		for (int b = 0; b < 32; b++)
			ones += (word->word[j] >> b) & 1u;
	}
	return (ones % 2 == 1);
}

/* A word with arbitrary bits outside the literal, the literal lit. */
static cm2_microword_t
word_with_literal(uint32_t lit)
{
	cm2_microword_t word = { { 0x5a3c0e61u, 0, 0x00000c03u, 0x00b21402u } };

	(void)microword_field_set(&word, MICROWORD_FIELD_LIT, lit);
	fold_parity(&word);
	return (word);
}

static cm2_microword_t
pool_word(int index)
{
	switch (index) {
	case POOL_JUMP_16:
		return (word_with_literal(16));
	case POOL_JUMP_17:
		return (word_with_literal(17));
	case POOL_LIT_EXTRA:
		return (word_with_literal(0x00010010u));
	default:
		return (word_with_literal(0x00000777u));
	}
}

/*
 * One layout of a test image: the pool word it maps at address 13, or -1
 * to leave the address unused, and the cycle that word already selects,
 * its index among the five, or -1.
 */
typedef struct layout_case {
	int	at13;
	int	written;
} layout_case_t;

/*
 * An image whose primary and alternate layouts map address 13 as their
 * cases say, and addresses 0-12 and 20-99 to POOL_OTHER; every other
 * address is unused.
 */
static bool
image_build(test_context_t *context, test_image_t *image,
    const layout_case_t layouts[CM2_LAYOUT_COUNT])
{
	static const size_t maps[] = { PRIMARY_MAP, ALTERNATE_MAP };

	image->size = POOL + (size_t)POOL_WORDS * CM2_MICROWORD_BYTES;
	image->bytes = malloc(image->size);
	if (!TEST_REQUIRE(context, image->bytes != NULL,
	    "no memory for a test image"))
		return (false);
	memset(image->bytes, 0xff, image->size);
	put_le32(image->bytes + PRIMARY_MAP - 4, MAP_ENTRIES);
	put_le32(image->bytes + ALTERNATE_MAP - 4, MAP_ENTRIES);
	put_le32(image->bytes + POOL_COUNT, POOL_WORDS * HALFWORDS_PER_WORD);
	for (int k = 0; k < POOL_WORDS; k++) {
		cm2_microword_t word = pool_word(k);

		for (int j = 0; j < 4; j++)
			put_le32(image->bytes + POOL +
			    (size_t)k * CM2_MICROWORD_BYTES + 4 * (size_t)j,
			    word.word[j]);
	}
	for (size_t m = 0; m < CM2_NITEMS(maps); m++) {
		for (uint32_t a = 0; a < 100; a++) {
			if (a >= 14 && a < 20)
				continue;
			if (a == SEQ_DISPATCH_SELECT_ADDRESS) {
				if (layouts[m].at13 >= 0)
					put_le32(image->bytes + maps[m] + 4 * a,
					    (uint32_t)layouts[m].at13);
				continue;
			}
			put_le32(image->bytes + maps[m] + 4 * a, POOL_OTHER);
		}
	}
	return (TEST_REQUIRE(context, cm2_cs_image_parse(image->bytes,
	    image->size, &image->parsed, NULL) == CM2_OK,
	    "the test image is refused"));
}

/*
 * SHA-256 of the 65,536 words the test's image maps, serialized as words
 * 0-3 little-endian, with address 13 holding the written word (or the zero
 * word) with its literal replaced by target and its parity folded.
 */
static bool
expected_digest(test_context_t *context, int at13, uint32_t target,
    cm2_sha256_digest_t *digest)
{
	cm2_microword_t rewritten = { { 0 } };
	uint8_t *serialized;

	serialized = calloc(MAP_ENTRIES, CM2_MICROWORD_BYTES);
	if (!TEST_REQUIRE(context, serialized != NULL, "no memory"))
		return (false);
	for (uint32_t a = 0; a < 100; a++) {
		cm2_microword_t word;

		if (a == SEQ_DISPATCH_SELECT_ADDRESS || (a >= 14 && a < 20))
			continue;
		word = pool_word(POOL_OTHER);
		for (int j = 0; j < 4; j++)
			put_le32(serialized + (size_t)a * CM2_MICROWORD_BYTES +
			    4 * (size_t)j, word.word[j]);
	}
	if (at13 >= 0)
		rewritten = pool_word(at13);
	(void)microword_field_set(&rewritten, MICROWORD_FIELD_LIT, target);
	fold_parity(&rewritten);
	for (int j = 0; j < 4; j++)
		put_le32(serialized + (size_t)SEQ_DISPATCH_SELECT_ADDRESS *
		    CM2_MICROWORD_BYTES + 4 * (size_t)j, rewritten.word[j]);
	cm2_sha256(serialized, (size_t)MAP_ENTRIES * CM2_MICROWORD_BYTES,
	    context->fastpaths, digest);
	free(serialized);
	return (true);
}

/*
 * The loader replaces the second 32-bit word of the word at address 13,
 * word 1, with the target (companion section 6; ARC611
 * etc.sun4/coldboot-paris, static analysis), and seq_known_select_dispatch()
 * writes the target through MICROWORD_FIELD_LIT. The two agree only while
 * LIT is the whole of word 1, bits 32 to 63 [S-UWDEFS LIT], which this
 * pins apart from the field table; the raw word 1 holds the target after
 * the rewrite.
 */
static void
test_literal_is_word_1(test_context_t *context)
{
	const microword_field_info_t *lit =
	    &microword_fields[MICROWORD_FIELD_LIT];
	cm2_microword_t word = pool_word(POOL_JUMP_16);

	TEST_CHECK(context, lit->bit == 32 && lit->width == 32, "LIT is bits "
	    "%u-%u, not word 1", (unsigned int)lit->bit,
	    (unsigned int)(lit->bit + lit->width - 1u));
	seq_known_select_dispatch(&word, SEQ_DISPATCH_FIRST);
	TEST_CHECK(context, word.word[1] == SEQ_DISPATCH_FIRST, "word 1 is "
	    "0x%08x after the rewrite to %d", (unsigned int)word.word[1],
	    SEQ_DISPATCH_FIRST);
}

/*
 * For each target the literal reads the target, the 128 bits have odd
 * parity, and no bit outside the literal and the parity bit changes. The
 * targets from a jump to 16 need the parity bit flipped for some and
 * left for others, so both paths of the correction are taken.
 */
static void
test_select_dispatch(test_context_t *context)
{
	const microword_field_info_t *lit =
	    &microword_fields[MICROWORD_FIELD_LIT];
	const microword_field_info_t *parity =
	    &microword_fields[MICROWORD_FIELD_ODD_PARITY];
	cm2_microword_t written = pool_word(POOL_JUMP_16);
	bool toggled = false, kept = false;
	uint32_t untouched[4] = { UINT32_MAX, UINT32_MAX, UINT32_MAX,
	    UINT32_MAX };

	/* The bits the rewrite may change, from the generated metadata. */
	for (unsigned int b = lit->bit; b < (unsigned int)lit->bit + lit->width;
	    b++)
		untouched[b / 32] &= ~(UINT32_C(1) << (b % 32));
	untouched[parity->bit / 32] &= ~(UINT32_C(1) << (parity->bit % 32));

	for (uint32_t i = 0; i < SEQ_DISPATCH_COUNT; i++) {
		uint32_t target = SEQ_DISPATCH_FIRST + i;
		cm2_microword_t word = written;
		microword_t decoded;
		uint32_t parity_before, parity_after;

		seq_known_select_dispatch(&word, target);
		microword_decode(&word, &decoded);
		TEST_CHECK(context, microword_field_value(&decoded,
		    MICROWORD_FIELD_LIT) == target, "target %u: LIT is 0x%x",
		    (unsigned int)target, (unsigned int)
		    microword_field_value(&decoded, MICROWORD_FIELD_LIT));
		TEST_CHECK(context, odd_parity(&word),
		    "target %u: even parity", (unsigned int)target);
		for (int j = 0; j < 4; j++)
			TEST_CHECK(context, (word.word[j] & untouched[j]) ==
			    (written.word[j] & untouched[j]),
			    "target %u: word %d changed outside the literal "
			    "and the parity bit", (unsigned int)target, j);

		parity_before = (written.word[parity->bit / 32] >>
		    (parity->bit % 32)) & 1u;
		parity_after = (word.word[parity->bit / 32] >>
		    (parity->bit % 32)) & 1u;
		if (parity_before != parity_after)
			toggled = true;
		else
			kept = true;
	}
	TEST_CHECK(context, toggled && kept, "the targets do not take both "
	    "paths of the parity correction (toggled %d, kept %d)", toggled,
	    kept);

	/* Rewriting to the target the word already names changes nothing. */
	{
		cm2_microword_t word = written;

		seq_known_select_dispatch(&word, 16);
		TEST_CHECK(context, bcmp(&word, &written, sizeof(word)) == 0,
		    "a jump to 16 rewritten to 16 changed");
	}
}

/*
 * The five digests of each layout equal the test's own serialization of
 * that layout's words, and written names the cycle its case says.
 */
static void
check_layout_digests(test_context_t *context,
    const layout_case_t cases[CM2_LAYOUT_COUNT])
{
	static const cm2_layout_t layouts[] = { CM2_LAYOUT_PRIMARY,
	    CM2_LAYOUT_ALTERNATE };
	test_image_t image;
	cm2_error_t error = { 0 };

	_Static_assert(CM2_LAYOUT_PRIMARY == 0 && CM2_LAYOUT_ALTERNATE == 1,
	    "the cases are indexed by layout");
	if (!image_build(context, &image, cases)) {
		free(image.bytes);
		return;
	}
	for (size_t l = 0; l < CM2_NITEMS(layouts); l++) {
		seq_known_digests_t digests;
		int at13 = cases[l].at13;

		cm2_error_clear(&error);
		if (!TEST_REQUIRE_STATUS(context, seq_known_layout_digests(
		    &image.parsed, layouts[l], context->fastpaths, &digests,
		    &error), CM2_OK, &error))
			break;
		TEST_CHECK(context, digests.written == cases[l].written,
		    "%s layout, address 13 pool word %d: written %d, "
		    "expected %d", cm2_layout_name(layouts[l]), at13,
		    digests.written, cases[l].written);
		for (uint32_t i = 0; i < SEQ_DISPATCH_COUNT; i++) {
			cm2_sha256_digest_t expected;

			if (!expected_digest(context, at13,
			    SEQ_DISPATCH_FIRST + i, &expected))
				break;
			TEST_CHECK(context, bcmp(&digests.cycle[i],
			    &expected, sizeof(expected)) == 0,
			    "%s layout, address 13 pool word %d: the digest "
			    "for cycle %u differs from the serialized words'",
			    cm2_layout_name(layouts[l]), at13,
			    (unsigned int)(SEQ_DISPATCH_FIRST + i));
		}
	}
	free(image.bytes);
}

/* A clean jump to 16 is the third cycle as written. */
static void
test_digests_clean_jump(test_context_t *context)
{
	static const layout_case_t cases[] = { { POOL_JUMP_16, 2 },
	    { POOL_JUMP_16, 2 } };

	check_layout_digests(context, cases);
}

/*
 * Layouts that differ at address 13, a jump to 16 in the primary and to
 * 17 in the alternate: each layout's digests are its own words', and
 * each marks its own jump as written, so a layout read from the other's
 * map fails.
 */
static void
test_digests_layouts_differ(test_context_t *context)
{
	static const layout_case_t cases[] = { { POOL_JUMP_16, 2 },
	    { POOL_JUMP_17, 3 } };

	check_layout_digests(context, cases);
}

/* A literal with bits besides the target matches no rewrite. */
static void
test_digests_literal_with_extra_bits(test_context_t *context)
{
	static const layout_case_t cases[] = { { POOL_LIT_EXTRA, -1 },
	    { POOL_LIT_EXTRA, -1 } };

	check_layout_digests(context, cases);
}

/* An unused address 13 holds the zero word, which jumps nowhere. */
static void
test_digests_unused_address(test_context_t *context)
{
	static const layout_case_t cases[] = { { -1, -1 }, { -1, -1 } };

	check_layout_digests(context, cases);
}

/* The digests of the layout as written include the jump to 16's. */
static void
test_written_digest_is_layout_digest(test_context_t *context)
{
	static const layout_case_t cases[] = { { POOL_JUMP_16, 2 },
	    { POOL_JUMP_16, 2 } };
	test_image_t image;
	seq_known_digests_t digests;
	cm2_sha256_digest_t layout;
	cm2_error_t error = { 0 };

	if (!image_build(context, &image, cases)) {
		free(image.bytes);
		return;
	}
	cm2_error_clear(&error);
	if (TEST_REQUIRE_STATUS(context, seq_known_layout_digests(
	    &image.parsed, CM2_LAYOUT_PRIMARY, context->fastpaths, &digests,
	    &error), CM2_OK, &error) &&
	    TEST_REQUIRE_STATUS(context, cm2_layout_digest(&image.parsed,
	    CM2_LAYOUT_PRIMARY, context->fastpaths, &layout, &error), CM2_OK,
	    &error) &&
	    TEST_REQUIRE(context, digests.written == 2, "written %d",
	    digests.written))
		TEST_CHECK(context, bcmp(&digests.cycle[2], &layout,
		    sizeof(layout)) == 0, "the written cycle's digest is not "
		    "the layout digest");
	free(image.bytes);
}

/*
 * Identification against a table: a digest an entry holds names the
 * entry and the dispatch cycle of its place, matching when the entry's
 * layout is the configured one and contradicted otherwise; a digest no
 * entry holds is unknown, with no entry.
 */
static void
test_identify(test_context_t *context)
{
	char hex[2][SEQ_DISPATCH_COUNT][CM2_SHA256_HEX_SIZE];
	cm2_sha256_digest_t digest[2][SEQ_DISPATCH_COUNT], other;
	seq_known_entry_t table[2];
	seq_known_identity_t identity;
	seq_known_verdict_t verdict;
	uint8_t seed;

	bzero(table, sizeof(table));
	for (int e = 0; e < 2; e++) {
		table[e].image_sha256_hex = "image";
		table[e].layout = e == 0 ? CM2_LAYOUT_PRIMARY :
		    CM2_LAYOUT_ALTERNATE;
		for (int i = 0; i < SEQ_DISPATCH_COUNT; i++) {
			seed = (uint8_t)(e * SEQ_DISPATCH_COUNT + i);
			cm2_sha256(&seed, 1, context->fastpaths,
			    &digest[e][i]);
			cm2_sha256_format_hex(&digest[e][i], hex[e][i]);
			table[e].cycle_hex[i] = hex[e][i];
		}
	}

	verdict = seq_known_identify(table, 2, &digest[1][3],
	    CM2_LAYOUT_ALTERNATE, &identity);
	TEST_CHECK(context, verdict == SEQ_KNOWN_MATCH && identity.entry ==
	    &table[1] && identity.dispatch_cycle == SEQ_DISPATCH_FIRST + 3,
	    "entry 1's fourth digest: verdict %d, cycle %u", (int)verdict,
	    (unsigned int)identity.dispatch_cycle);
	verdict = seq_known_identify(table, 2, &digest[0][0],
	    CM2_LAYOUT_ALTERNATE, &identity);
	TEST_CHECK(context, verdict == SEQ_KNOWN_OTHER_LAYOUT &&
	    identity.entry == &table[0] && identity.dispatch_cycle ==
	    SEQ_DISPATCH_FIRST, "a primary layout on alternate FPUs: verdict "
	    "%d", (int)verdict);

	seed = 0xff;
	cm2_sha256(&seed, 1, context->fastpaths, &other);
	verdict = seq_known_identify(table, 2, &other, CM2_LAYOUT_PRIMARY,
	    &identity);
	TEST_CHECK(context, verdict == SEQ_KNOWN_UNKNOWN && identity.entry ==
	    NULL && identity.dispatch_cycle == 0, "an unknown digest");
	verdict = seq_known_identify(table, 1, &digest[1][0],
	    CM2_LAYOUT_ALTERNATE, &identity);
	TEST_CHECK(context, verdict == SEQ_KNOWN_UNKNOWN, "only count "
	    "entries are searched");
}

/* Whether text is a digest as the table writes it: 64 lowercase hex. */
static bool
is_digest_hex(const char *text)
{
	size_t length = strlen(text);

	if (length != CM2_SHA256_HEX_SIZE - 1)
		return (false);
	for (size_t i = 0; i < length; i++) {
		if (strchr("0123456789abcdef", text[i]) == NULL)
			return (false);
	}
	return (true);
}

/* The asset table's control-store image with this SHA-256, or NULL. */
static const cm2_known_file_t *
known_image(const char *sha256_hex)
{
	for (size_t i = 0; i < cm2_known_file_count(); i++) {
		const cm2_known_file_t *known = cm2_known_file_at(i);

		if (known->kind == CM2_ASSET_CONTROL_STORE_IMAGE &&
		    strcmp(known->sha256_hex, sha256_hex) == 0)
			return (known);
	}
	return (NULL);
}

/*
 * The build's table, whose digests a maintainer committed from
 * cm2-assets -K: every control-store image of the asset table has one
 * entry per layout and no entry names anything else, every digest is
 * written as cm2-assets -K prints it, and no digest appears twice, so
 * identification cannot depend on the order of the entries. The digests
 * themselves are checked against the user's images by
 * tests/test_seq_recovered.c.
 */
static void
test_built_table(test_context_t *context)
{
	const seq_known_entry_t *table;
	size_t count, images = 0;

	table = seq_known_table(&count);
	for (size_t i = 0; i < cm2_known_file_count(); i++) {
		if (cm2_known_file_at(i)->kind == CM2_ASSET_CONTROL_STORE_IMAGE)
			images++;
	}
	TEST_CHECK(context, count == images * CM2_LAYOUT_COUNT,
	    "%zu entries for %zu images", count, images);

	for (size_t e = 0; e < count; e++) {
		size_t same_place = 0;

		TEST_CHECK(context, known_image(table[e].image_sha256_hex) !=
		    NULL, "entry %zu names no known control-store image", e);
		for (size_t f = 0; f < count; f++) {
			if (strcmp(table[f].image_sha256_hex,
			    table[e].image_sha256_hex) == 0 &&
			    table[f].layout == table[e].layout)
				same_place++;
		}
		TEST_CHECK(context, same_place == 1, "entry %zu: %zu entries "
		    "for its image and layout", e, same_place);
		for (int i = 0; i < SEQ_DISPATCH_COUNT; i++) {
			const char *digest = table[e].cycle_hex[i];
			size_t occurrences = 0;

			TEST_CHECK(context, is_digest_hex(digest), "entry %zu "
			    "cycle %d: not a lowercase digest", e,
			    SEQ_DISPATCH_FIRST + i);
			for (size_t f = 0; f < count; f++) {
				for (int k = 0; k < SEQ_DISPATCH_COUNT; k++) {
					if (strcmp(table[f].cycle_hex[k],
					    digest) == 0)
						occurrences++;
				}
			}
			TEST_CHECK(context, occurrences == 1, "entry %zu cycle "
			    "%d: the digest appears %zu times", e,
			    SEQ_DISPATCH_FIRST + i, occurrences);
		}
	}
}

static const test_case_t cases[] = {
	TEST_CASE(test_built_table),
	TEST_CASE(test_identify),
	TEST_CASE(test_literal_is_word_1),
	TEST_CASE(test_select_dispatch),
	TEST_CASE(test_digests_clean_jump),
	TEST_CASE(test_digests_layouts_differ),
	TEST_CASE(test_digests_literal_with_extra_bits),
	TEST_CASE(test_digests_unused_address),
	TEST_CASE(test_written_digest_is_layout_digest),
};

int
main(void)
{
	return (test_main("seq_known", cases, CM2_NITEMS(cases)));
}

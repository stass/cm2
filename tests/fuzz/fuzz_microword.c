/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Fuzz target for the microword decoder and formation.
 *
 * The first 16 bytes are a raw microword (words 0 to 3, little-endian),
 * the next 18 a datapath view, any view a sequencer could pass, canonical
 * or not; missing bytes are zero. The word is decoded, described,
 * explained, formed and its read set taken, and:
 * - both texts fit CM2_MICROWORD_TEXT_MAX and the generator's bounds, and
 *   are printable ASCII;
 * - every member of the records microword_form() fills is below 2^width;
 * - the read set names the registers DP-A and DP-B address and no other.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <cm2/bundle_gen.h>
#include <cm2/microcode.h>

#include "fuzz.h"
#include "seq/microword.h"
#include "seq/microword_form_gen.h"

#define WORD_BYTES	16
#define VIEW_BYTES	18

static uint32_t	read_le32(const uint8_t *bytes);
static bool	text_is_printable(const char *text, size_t length);
static uint32_t	member_value(int m, const cm2_section_record_t *record,
		    const cm2_timing_record_t *timing);

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	uint8_t input[WORD_BYTES + VIEW_BYTES] = { 0 };
	char text[CM2_MICROWORD_TEXT_MAX];
	cm2_section_record_t record;
	cm2_timing_record_t timing;
	microword_datapath_t dp;
	microword_reads_t reads;
	cm2_microword_t raw;
	microword_t w;
	size_t length;
	const uint8_t *view = input + WORD_BYTES;

	memcpy(input, data, size < sizeof(input) ? size : sizeof(input));
	for (int k = 0; k < 4; k++)
		raw.word[k] = read_le32(input + 4 * k);
	memset(&dp, 0, sizeof(dp));
	dp.ybus = read_le32(view);
	dp.maddr = read_le32(view + 4);
	dp.seq_marks = read_le32(view + 8);
	dp.chip_select = (uint16_t)(view[12] | (view[13] << 8));
	dp.loads = view[14];
	dp.odd = (view[15] & 1u) != 0;
	dp.new_page = (view[16] & 1u) != 0;
	dp.bound_error = (view[17] & 1u) != 0;

	microword_decode(&raw, &w);
	length = microword_describe(&w, text, sizeof(text));
	if (length > MICROWORD_DESCRIBE_LONGEST || length != strlen(text) ||
	    !text_is_printable(text, length))
		abort();
	length = microword_explain(&w, text, sizeof(text));
	if (length > MICROWORD_EXPLAIN_LONGEST || length != strlen(text) ||
	    !text_is_printable(text, length))
		abort();

	memset(&record, 0xaa, sizeof(record));
	memset(&timing, 0xaa, sizeof(timing));
	microword_form(&w, &dp, &record, &timing);
	for (int m = 0; m < CM2_BUNDLE_MEMBER_COUNT; m++) {
		uint8_t width = cm2_bundle_members[m].width;

		if (width < 32 && member_value(m, &record, &timing) >>
		    width != 0)
			abort();
	}

	microword_reads(&w, &reads);
	if (reads.registers != ((UINT64_C(1) << w.dp_a) |
	    (UINT64_C(1) << w.dp_b)))
		abort();
	return (0);
}

static uint32_t
read_le32(const uint8_t *bytes)
{
	return ((uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
	    ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24));
}

static bool
text_is_printable(const char *text, size_t length)
{
	for (size_t i = 0; i < length; i++) {
		if (text[i] < 0x20 || text[i] > 0x7e)
			return (false);
	}
	return (true);
}

/* A member's value, read through the generated offset and size. */
static uint32_t
member_value(int m, const cm2_section_record_t *record,
    const cm2_timing_record_t *timing)
{
	const microword_form_member_t *member = &microword_form_members[m];
	const unsigned char *base = member->in_timing ?
	    (const unsigned char *)timing : (const unsigned char *)record;
	uint8_t u8;
	uint16_t u16;
	uint32_t u32;

	switch (member->size) {
	case 1:
		memcpy(&u8, base + member->offset, 1);
		return (u8);
	case 2:
		memcpy(&u16, base + member->offset, 2);
		return (u16);
	default:
		memcpy(&u32, base + member->offset, 4);
		return (u32);
	}
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Microword decoder tests.
 *
 * The fields, codes and rules come from the generated metadata, never from
 * a list in the test, so the cases cover whatever the field table holds:
 * every field under every value of its selector, every value of every enum
 * field that no code defines, every bit of every zero rule under every
 * selector value, every pair of values of every requires rule, and every
 * single-bit change of an odd-parity word. The read sets are checked
 * against the codes of the table's read-set attributes, written out in the
 * test. Words are built with
 * microword_field_set(). Three example words without a fault and one with
 * a fault of each kind are pinned against the texts the research reader
 * (research/ucdecode.rb show) prints for them, which
 * research/test-ucdecode.rb pins on its side.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include <cm2/microcode.h>

#include "harness.h"
#include "seq/microword.h"

#define WORD_BITS		128
#define RANDOM_WORDS		4096

/* A deterministic sequence for the property tests (splitmix64). */
static uint64_t
next_random(uint64_t *state)
{
	uint64_t z;

	*state += UINT64_C(0x9e3779b97f4a7c15);
	z = *state;
	z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
	z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
	return (z ^ (z >> 31));
}

static void
random_word(uint64_t *state, cm2_microword_t *raw)
{
	for (int k = 0; k < 4; k += 2) {
		uint64_t bits = next_random(state);

		raw->word[k] = (uint32_t)bits;
		raw->word[k + 1] = (uint32_t)(bits >> 32);
	}
}

static uint32_t
width_mask(unsigned int width)
{
	return (width >= 32 ? UINT32_MAX : (UINT32_C(1) << width) - 1);
}

/* The number of values a selector can hold: at most 2^5. */
static uint32_t
selector_values(microword_field_id_t selector)
{
	return (UINT32_C(1) << microword_fields[selector].width);
}

static bool
condition_holds(uint32_t condition, uint32_t value)
{
	return (value < 32 && ((condition >> value) & 1u) != 0);
}

static bool
code_defined(const microword_field_info_t *info, uint32_t value)
{
	for (uint32_t c = 0; c < info->ncodes; c++) {
		if (info->codes[c].value == value)
			return (true);
	}
	return (false);
}

static bool
listed(const uint32_t *values, uint32_t count, uint32_t value)
{
	for (uint32_t i = 0; i < count; i++) {
		if (values[i] == value)
			return (true);
	}
	return (false);
}

static void
set_field(test_context_t *context, cm2_microword_t *raw,
    microword_field_id_t id, uint32_t value)
{
	TEST_CHECK(context, microword_field_set(raw, id, value),
	    "%s does not take %u", microword_fields[id].name,
	    (unsigned int)value);
}

static void
set_bit(cm2_microword_t *raw, unsigned int bit)
{
	raw->word[bit / 32] |= UINT32_C(1) << (bit % 32);
}

/* The values a field's selector can take, or 1 for a field without one. */
static uint32_t
selector_count(const microword_field_info_t *info)
{
	if (info->selector == MICROWORD_FIELD_COUNT)
		return (1);
	return (selector_values(info->selector));
}

/* Whether a field is present when its selector holds s. */
static bool
present_under(const microword_field_info_t *info, uint32_t s)
{
	return (info->selector == MICROWORD_FIELD_COUNT ||
	    condition_holds(info->selector_values, s));
}

/*
 * A word holding value in field id and s in its selector, if it has one:
 * the field decodes as value where it is present and 0 where it is not.
 */
static void
check_field_under_selector(test_context_t *context, microword_field_id_t id,
    uint32_t value, uint32_t s)
{
	const microword_field_info_t *info = &microword_fields[id];
	bool present = present_under(info, s);
	uint32_t expected = present ? value : 0;
	cm2_microword_t raw = { { 0 } };
	microword_t w;

	set_field(context, &raw, id, value);
	if (info->selector != MICROWORD_FIELD_COUNT)
		set_field(context, &raw, info->selector, s);
	microword_decode(&raw, &w);
	TEST_CHECK(context, microword_field_value(&w, id) == expected,
	    "%s=%u under selector %u decodes as %u", info->name,
	    (unsigned int)value, (unsigned int)s,
	    (unsigned int)microword_field_value(&w, id));
	TEST_CHECK(context, microword_field_present(&w, id) == present,
	    "%s present is wrong under selector %u", info->name,
	    (unsigned int)s);
}

/*
 * Each field, at its lowest nonzero, a middle and its highest value, under
 * each value of its selector.
 */
static void
test_every_field_under_every_selector(test_context_t *context)
{
	for (int id = 0; id < MICROWORD_FIELD_COUNT; id++) {
		const microword_field_info_t *info = &microword_fields[id];
		uint32_t max = width_mask(info->width);
		uint32_t values[3] = { 1, max / 2 + 1, max };

		for (int v = 0; v < 3; v++) {
			for (uint32_t s = 0; s < selector_count(info); s++)
				check_field_under_selector(context,
				    (microword_field_id_t)id, values[v], s);
		}
	}
}

/* A value wider than its field is refused and changes nothing. */
static void
test_field_set_refuses_wide_values(test_context_t *context)
{
	for (int id = 0; id < MICROWORD_FIELD_COUNT; id++) {
		const microword_field_info_t *info = &microword_fields[id];
		cm2_microword_t raw = { { 0x11111111u, 0x22222222u,
		    0x33333333u, 0x44444444u } };
		cm2_microword_t before = raw;

		if (info->width == 32)
			continue;
		TEST_CHECK(context, !microword_field_set(&raw,
		    (microword_field_id_t)id, width_mask(info->width) + 1),
		    "%s took a value of 2^%u", info->name,
		    (unsigned int)info->width);
		TEST_CHECK(context, memcmp(&raw, &before, sizeof(raw)) == 0,
		    "%s: a refused value changed the word", info->name);
	}
}

/*
 * Invariant I12: writing the decoded value of every present field into a
 * zero word gives the raw word back, so the unconditional fields tile the
 * 128 bits and every nested field agrees with the field holding it.
 */
static void
test_reencoding(test_context_t *context)
{
	uint64_t state = 1;

	for (int i = 0; i < RANDOM_WORDS; i++) {
		cm2_microword_t raw, rebuilt = { { 0 } };
		microword_t w;

		random_word(&state, &raw);
		microword_decode(&raw, &w);
		for (int f = 0; f < MICROWORD_FIELD_COUNT; f++) {
			microword_field_id_t id = (microword_field_id_t)f;

			if (microword_field_present(&w, id))
				(void)microword_field_set(&rebuilt, id,
				    microword_field_value(&w, id));
		}
		if (!TEST_REQUIRE(context, memcmp(&raw, &rebuilt,
		    sizeof(raw)) == 0, "word %08x %08x %08x %08x re-encodes "
		    "as %08x %08x %08x %08x", (unsigned int)raw.word[3],
		    (unsigned int)raw.word[2], (unsigned int)raw.word[1],
		    (unsigned int)raw.word[0], (unsigned int)rebuilt.word[3],
		    (unsigned int)rebuilt.word[2],
		    (unsigned int)rebuilt.word[1],
		    (unsigned int)rebuilt.word[0]))
			return;
	}
}

/*
 * A word holding the undefined code v in field id and s in its selector,
 * if it has one: the field's undefined bit is set exactly where the field
 * is present, and the other undefined bits are those of the same word
 * with the field at 0.
 */
static void
check_undefined_code(test_context_t *context, microword_field_id_t id,
    uint32_t v, uint32_t s)
{
	const microword_field_info_t *info = &microword_fields[id];
	uint64_t field_bit = UINT64_C(1) << id;
	bool present = present_under(info, s);
	cm2_microword_t raw = { { 0 } }, base = { { 0 } };
	microword_t w, w_base;

	if (info->selector != MICROWORD_FIELD_COUNT) {
		set_field(context, &raw, info->selector, s);
		set_field(context, &base, info->selector, s);
	}
	set_field(context, &raw, id, v);
	microword_decode(&raw, &w);
	microword_decode(&base, &w_base);
	TEST_CHECK(context, ((w.faults.undefined & field_bit) != 0) ==
	    present, "%s=%u under selector %u: undefined bit %s", info->name,
	    (unsigned int)v, (unsigned int)s, present ? "clear" : "set");
	TEST_CHECK(context, (w.faults.undefined & ~field_bit) ==
	    (w_base.faults.undefined & ~field_bit),
	    "%s=%u sets another field's undefined bit", info->name,
	    (unsigned int)v);
	TEST_CHECK(context, microword_defined(&w) ==
	    (w.faults.undefined == 0 && w.faults.reserved == 0 &&
	    w.faults.broken == 0),
	    "microword_defined() disagrees with the faults");
}

/*
 * Every value of every enum field that no code defines, under every value
 * of the field's selector.
 */
static void
test_undefined_codes(test_context_t *context)
{
	for (int id = 0; id < MICROWORD_FIELD_COUNT; id++) {
		const microword_field_info_t *info = &microword_fields[id];

		if (info->kind != MICROWORD_KIND_ENUM)
			continue;
		for (uint32_t v = 0; v <= width_mask(info->width); v++) {
			if (code_defined(info, v))
				continue;
			for (uint32_t s = 0; s < selector_count(info); s++)
				check_undefined_code(context,
				    (microword_field_id_t)id, v, s);
		}
	}
}

/*
 * A word with bit b set and s in a selector: every zero rule whose bits
 * hold b and whose condition holds in the word finds it, with the bit in
 * its reserved_bits, and no other rule does.
 */
static void
check_zero_bit(test_context_t *context, unsigned int b,
    microword_field_id_t selector, uint32_t s)
{
	cm2_microword_t raw = { { 0 } };
	microword_t w;

	set_bit(&raw, b);
	set_field(context, &raw, selector, s);
	microword_decode(&raw, &w);
	for (int q = 0; q < MICROWORD_ZERO_RULE_COUNT; q++) {
		const microword_zero_rule_t *rule = &microword_zero_rules[q];
		bool finds = b >= rule->first && b <= rule->last &&
		    condition_holds(rule->selector_values,
		    microword_field_value(&w, rule->selector));
		uint32_t bits = finds ? UINT32_C(1) << (b - rule->first) : 0;

		TEST_CHECK(context, (((w.faults.reserved >> q) & 1u) != 0) ==
		    finds, "bit %u under %s %u: zero rule %d %s", b,
		    microword_fields[selector].name, (unsigned int)s, q,
		    finds ? "misses it" : "finds it");
		TEST_CHECK(context, w.faults.reserved_bits[q] == bits,
		    "bit %u under %s %u: zero rule %d holds 0x%x", b,
		    microword_fields[selector].name, (unsigned int)s, q,
		    (unsigned int)w.faults.reserved_bits[q]);
	}
}

/* Each bit of each zero rule, under each value of its selector. */
static void
test_zero_rules(test_context_t *context)
{
	for (int r = 0; r < MICROWORD_ZERO_RULE_COUNT; r++) {
		const microword_zero_rule_t *rule = &microword_zero_rules[r];
		uint32_t values = selector_values(rule->selector);

		for (unsigned int b = rule->first; b <= rule->last; b++) {
			for (uint32_t s = 0; s < values; s++)
				check_zero_bit(context, b, rule->selector, s);
		}
	}
}

/*
 * Requires rule c with p in its premise field and q in its consequence
 * field: broken exactly when the premise holds and q is not allowed.
 */
static void
check_requires_pair(test_context_t *context, int c, uint32_t p, uint32_t q)
{
	const microword_requires_rule_t *rule = &microword_requires_rules[c];
	bool broken = listed(rule->premise_values, rule->npremise_values, p) &&
	    !listed(rule->allowed_values, rule->nallowed_values, q);
	cm2_microword_t raw = { { 0 } };
	microword_t w;

	set_field(context, &raw, rule->premise, p);
	set_field(context, &raw, rule->consequence, q);
	microword_decode(&raw, &w);
	TEST_CHECK(context, (((w.faults.broken >> c) & 1u) != 0) == broken,
	    "%s %u with %s %u: requires rule %d %s",
	    microword_fields[rule->premise].name, (unsigned int)p,
	    microword_fields[rule->consequence].name, (unsigned int)q, c,
	    broken ? "holds" : "is broken");
}

/* Each requires rule, every premise value with every consequence value. */
static void
test_requires_rules(test_context_t *context)
{
	for (int c = 0; c < MICROWORD_REQUIRES_RULE_COUNT; c++) {
		const microword_requires_rule_t *rule =
		    &microword_requires_rules[c];
		uint32_t premise_max =
		    width_mask(microword_fields[rule->premise].width);
		uint32_t consequence_max =
		    width_mask(microword_fields[rule->consequence].width);

		for (uint32_t p = 0; p <= premise_max; p++) {
			for (uint32_t q = 0; q <= consequence_max; q++)
				check_requires_pair(context, c, p, q);
		}
	}
}

/* Every single-bit change of an odd-parity word makes its parity even. */
static void
test_parity(test_context_t *context)
{
	uint64_t state = 2;

	for (int i = 0; i < 16; i++) {
		cm2_microword_t raw;
		microword_t w;

		random_word(&state, &raw);
		microword_set_parity(&raw);
		microword_decode(&raw, &w);
		TEST_CHECK(context, !w.faults.even_parity,
		    "a word after microword_set_parity() has even parity");
		for (unsigned int b = 0; b < WORD_BITS; b++) {
			cm2_microword_t flipped = raw;

			flipped.word[b / 32] ^= UINT32_C(1) << (b % 32);
			microword_decode(&flipped, &w);
			TEST_CHECK(context, w.faults.even_parity,
			    "flipping bit %u kept odd parity", b);
		}
	}
}

/*
 * A word issuing both a CM and a SPRINT operation, which the assembler's
 * rules refuse, is still a defined word (F9): the decoder judges fields,
 * not the pairs the assembler allows.
 */
static void
test_operation_pair_is_defined(test_context_t *context)
{
	cm2_microword_t raw = { { 0 } };
	microword_t w;

	set_field(context, &raw, MICROWORD_FIELD_CM_OP_SF,
	    MICROWORD_CM_OP_SF_LOADB);
	set_field(context, &raw, MICROWORD_FIELD_SPRINT_OP_SF,
	    MICROWORD_SPRINT_OP_SF_SOP);
	microword_set_parity(&raw);
	microword_decode(&raw, &w);
	TEST_CHECK(context, microword_defined(&w) && !w.faults.even_parity,
	    "a LOADB with a SOP decodes with a fault");
}

/*
 * Three words and their descriptions as the research reader shows them
 * (research/test-ucdecode.rb, WORKED_SHOW): a LOADB in format LIT-20 that
 * sends on the cube, the same word in format LIT-32, and a ROUTE in a
 * nine-tick cycle without refresh. None has a fault.
 */
static const struct worked_example {
	uint32_t	words[4];	/* words 0 to 3 */
	const char	*description;
} worked_examples[] = {
	{ { 0x0b00025fu, 0x96200123u, 0x01080f19u, 0x0000000eu },
	    "DP-SOURCE=7(DZ) DP-ALU=3(OR) DP-DESTINATION=9(NOP) "
	    "DBUS-SRC-SEL=11(LIT) LIT=0x96200123 ALU-SF=0x96 INSTR-5=1 "
	    "CUBE-CNTL-SF=1(SENDREVEN) LIT-20-SF=0x123 NA-SF=0x123 "
	    "COUNT-SF=0x123 LIT-VERT=1(LIT-20) LD-MADDR=3(MADDR) FLAG=15 "
	    "INSTR-0=1 INSTR-2=1 OP=0x2 CM-OP-SF=2(LOADB) ODD-PARITY=1 "
	    "BR-CNTL=0(NOP) SEQ-I=14(CONT)" },
	{ { 0x0b00025fu, 0x96200123u, 0x00080f18u, 0x0000000eu },
	    "DP-SOURCE=7(DZ) DP-ALU=3(OR) DP-DESTINATION=9(NOP) "
	    "DBUS-SRC-SEL=11(LIT) LIT=0x96200123 ALU-SF=0x96 INSTR-5=1 "
	    "NA-SF=0x123 COUNT-SF=0x123 LIT-VERT=0(LIT-32) LD-MADDR=3(MADDR) "
	    "FLAG=15 INSTR-0=1 INSTR-2=1 OP=0x2 CM-OP-SF=2(LOADB) "
	    "BR-CNTL=0(NOP) SEQ-I=14(CONT)" },
	{ { 0x00000240u, 0x00000000u, 0x011a0303u, 0x001d000eu },
	    "DP-DESTINATION=9(NOP) LIT-VERT=3(NA) FLAG=3 INSTR-0=1 "
	    "WE-CNTL=2(LO-ON-ODD) OP=0x6 CM-OP-SF=6(ROUTE) ODD-PARITY=1 "
	    "BR-CNTL=0(NOP) SEQ-I=14(CONT) CLK-CNTL=13(9-TICK) "
	    "REF-CNTL=1(NO-REFRESH-ALLOWED)" },
};

static void
test_worked_examples(test_context_t *context)
{
	for (size_t i = 0; i < CM2_NITEMS(worked_examples); i++) {
		cm2_microword_t raw;
		char text[CM2_MICROWORD_TEXT_MAX];
		size_t length;

		for (int k = 0; k < 4; k++)
			raw.word[k] = worked_examples[i].words[k];
		length = cm2_microword_describe(&raw, text, sizeof(text));
		TEST_CHECK(context, length == strlen(text) &&
		    strcmp(text, worked_examples[i].description) == 0,
		    "example %zu describes as \"%s\"", i + 1, text);
		length = cm2_microword_explain(&raw, text, sizeof(text));
		TEST_CHECK(context, length == 0 && text[0] == '\0',
		    "example %zu has faults: \"%s\"", i + 1, text);
	}
}

/*
 * A word with one fault of each kind, explained in the clause order
 * microword_explain() promises: the undefined code, the set reserved bit,
 * the broken requires rule, then even parity. research/test-ucdecode.rb
 * (EXPLAINED) pins the same text.
 */
static void
test_explanation_example(test_context_t *context)
{
	static const char expected[] = "CLK-CNTL holds 3, which no code "
	    "defines; bit 52 is set, which LIT-VERT 4 reserves; DBUS-SRC-SEL "
	    "11 requires LIT-VERT 0, 1 or 2, not 4; even parity";
	cm2_microword_t raw = { { 0 } };
	char text[CM2_MICROWORD_TEXT_MAX];
	microword_t w;

	set_field(context, &raw, MICROWORD_FIELD_CLK_CNTL, 3);
	set_field(context, &raw, MICROWORD_FIELD_LIT_VERT,
	    MICROWORD_LIT_VERT_FP_STATIC);
	set_field(context, &raw, MICROWORD_FIELD_DBUS_SRC_SEL,
	    MICROWORD_DBUS_SRC_SEL_LIT);
	set_bit(&raw, 52);
	microword_set_parity(&raw);
	microword_decode(&raw, &w);
	set_field(context, &raw, MICROWORD_FIELD_ODD_PARITY,
	    w.odd_parity ^ 1u);
	microword_decode(&raw, &w);
	(void)microword_explain(&w, text, sizeof(text));
	TEST_CHECK(context, strcmp(text, expected) == 0,
	    "the example explains as \"%s\"", text);
	TEST_CHECK(context, !microword_defined(&w),
	    "the example word is defined");
}

/*
 * The texts are cut to the buffer, always NUL-terminated, and report the
 * length of the whole text. Under every value of LIT-VERT, a word with
 * all its other bits set stays within the generator's longest-text bounds.
 *
 * That word is not the longest text: a field renders longest at the value
 * with the longest mnemonic, not at all ones, and the word breaks no
 * requires rule (its DBUS-SRC-SEL is 15, and the rule is on 11); nested
 * fields share bits, so no one word sets every field to its longest or
 * holds every fault. The guarantee is the generator's: each bound sums
 * every field's longest rendering, or every fault's longest clause, which
 * no word can exceed, and microword_gen.c asserts at compile time that
 * both bounds fit CM2_MICROWORD_TEXT_MAX. fuzz_microword checks the bounds
 * on every word it tries.
 */
static void
test_text_bounds(test_context_t *context)
{
	microword_field_id_t selector = MICROWORD_FIELD_LIT_VERT;

	for (uint32_t s = 0; s < selector_values(selector); s++) {
		cm2_microword_t raw = { { UINT32_MAX, UINT32_MAX, UINT32_MAX,
		    UINT32_MAX } };
		char text[CM2_MICROWORD_TEXT_MAX], small[8];
		size_t described, explained, cut;

		set_field(context, &raw, selector, s);
		described = cm2_microword_describe(&raw, text, sizeof(text));
		TEST_CHECK(context, described == strlen(text) &&
		    described <= MICROWORD_DESCRIBE_LONGEST &&
		    described < CM2_MICROWORD_TEXT_MAX,
		    "description of %zu bytes under LIT-VERT %u", described,
		    (unsigned int)s);
		explained = cm2_microword_explain(&raw, text, sizeof(text));
		TEST_CHECK(context, explained == strlen(text) &&
		    explained <= MICROWORD_EXPLAIN_LONGEST &&
		    explained < CM2_MICROWORD_TEXT_MAX,
		    "explanation of %zu bytes under LIT-VERT %u", explained,
		    (unsigned int)s);

		cut = cm2_microword_describe(&raw, small, sizeof(small));
		TEST_CHECK(context, cut == described &&
		    strlen(small) == sizeof(small) - 1,
		    "a cut description reports %zu bytes", cut);
		TEST_CHECK(context, cm2_microword_describe(&raw, NULL, 0) ==
		    described, "a description into no buffer has another "
		    "length");
	}
}

/*
 * The codes whose read-set attributes the field table gives, by field and
 * value, written out here so that a change to the attributes must be made
 * here too [design-microword.md 5.2, read sets].
 */
static const struct read_code {
	microword_field_id_t	field;
	uint32_t		value;
} status_codes[] = {
	{ MICROWORD_FIELD_BR_CNTL, 8 },		/* ADDR-ZERO */
	{ MICROWORD_FIELD_BR_CNTL, 9 },		/* ADDR-CO */
	{ MICROWORD_FIELD_BR_CNTL, 10 },	/* ADDR-NEG */
	{ MICROWORD_FIELD_BR_CNTL, 12 },	/* RAM31 */
	{ MICROWORD_FIELD_BR_CNTL, 13 },	/* RAM0 */
}, perf_monitor_codes[] = {
	{ MICROWORD_FIELD_DBUS_SRC_SEL, 14 },
	{ MICROWORD_FIELD_DBUS_SRC_SEL, 15 },
	{ MICROWORD_FIELD_YBUS_DEST_SEL, 14 },
	{ MICROWORD_FIELD_YBUS_DEST_SEL, 15 },
	{ MICROWORD_FIELD_ENC_FLD_A, 15 },
	{ MICROWORD_FIELD_PERF_MON, 1 },
	{ MICROWORD_FIELD_PERF_MON, 2 },
	{ MICROWORD_FIELD_PERF_MON, 3 },
	{ MICROWORD_FIELD_PERF_MON, 4 },
	{ MICROWORD_FIELD_PERF_MON, 5 },
	{ MICROWORD_FIELD_PERF_MON, 6 },
	{ MICROWORD_FIELD_PERF_MON, 7 },
};

/* Whether a field of the word holds one of the codes. */
static bool
holds_code(const microword_t *w, const struct read_code *codes,
    size_t ncodes)
{
	for (size_t c = 0; c < ncodes; c++) {
		if (microword_field_present(w, codes[c].field) &&
		    microword_field_value(w, codes[c].field) == codes[c].value)
			return (true);
	}
	return (false);
}

/*
 * The read set of one word: the registers DP-A and DP-B address, and the
 * status and the performance monitor exactly when a field holds one of
 * the codes above. The view members are checked by the formation tests,
 * which know which member reads which.
 */
static void
check_read_set(test_context_t *context, const cm2_microword_t *raw)
{
	microword_reads_t reads;
	uint64_t registers;
	microword_t w;

	microword_decode(raw, &w);
	microword_reads(&w, &reads);
	registers = (UINT64_C(1) << w.dp_a) | (UINT64_C(1) << w.dp_b);
	TEST_CHECK(context, reads.registers == registers, "DP-A %u DP-B %u: "
	    "registers 0x%016llx", (unsigned int)w.dp_a, (unsigned int)w.dp_b,
	    (unsigned long long)reads.registers);
	TEST_CHECK(context, reads.status == holds_code(&w, status_codes,
	    CM2_NITEMS(status_codes)), "BR-CNTL %u: status %d",
	    (unsigned int)w.br_cntl, reads.status);
	TEST_CHECK(context, reads.perf_monitor == holds_code(&w,
	    perf_monitor_codes, CM2_NITEMS(perf_monitor_codes)),
	    "DBUS-SRC-SEL %u YBUS-DEST-SEL %u ENC-FLD-A %u PERF-MON %u: "
	    "performance monitor %d", (unsigned int)w.dbus_src_sel,
	    (unsigned int)w.ybus_dest_sel, (unsigned int)w.enc_fld_a,
	    (unsigned int)w.perf_mon, reads.perf_monitor);
}

/*
 * Random words, and every value of every field the attributes name, of
 * DP-A and DP-B and of the fields that hold the codes, set into the zero
 * word and into random words.
 */
static void
test_read_sets(test_context_t *context)
{
	static const microword_field_id_t fields[] = {
		MICROWORD_FIELD_DP_A, MICROWORD_FIELD_DP_B,
		MICROWORD_FIELD_BR_CNTL, MICROWORD_FIELD_DBUS_SRC_SEL,
		MICROWORD_FIELD_YBUS_DEST_SEL, MICROWORD_FIELD_ENC_FLD_A,
		MICROWORD_FIELD_PERF_MON,
	};
	uint64_t state = 11;

	for (int i = 0; i < RANDOM_WORDS; i++) {
		cm2_microword_t raw;

		random_word(&state, &raw);
		check_read_set(context, &raw);
	}
	for (size_t f = 0; f < CM2_NITEMS(fields); f++) {
		uint32_t values = UINT32_C(1) << microword_fields[fields[f]].width;

		for (uint32_t v = 0; v < values; v++) {
			cm2_microword_t zero = { { 0 } }, raw;

			random_word(&state, &raw);
			set_field(context, &zero, fields[f], v);
			set_field(context, &raw, fields[f], v);
			check_read_set(context, &zero);
			check_read_set(context, &raw);
		}
	}
}

static const test_case_t cases[] = {
	TEST_CASE(test_every_field_under_every_selector),
	TEST_CASE(test_field_set_refuses_wide_values),
	TEST_CASE(test_reencoding),
	TEST_CASE(test_undefined_codes),
	TEST_CASE(test_zero_rules),
	TEST_CASE(test_requires_rules),
	TEST_CASE(test_parity),
	TEST_CASE(test_operation_pair_is_defined),
	TEST_CASE(test_worked_examples),
	TEST_CASE(test_explanation_example),
	TEST_CASE(test_text_bounds),
	TEST_CASE(test_read_sets),
};

int
main(void)
{
	return (test_main("microword_decode", cases, CM2_NITEMS(cases)));
}

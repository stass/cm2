/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Formation tests: the hooks of the formed members, called directly with
 * crafted input structures and their unmasked results checked;
 * microword_form() as a whole, member
 * by member through the generated member metadata; the property tests of
 * invariants I3 (canonical values) and I7 (declared sources); the view
 * reads and the view part of the read set; the equality of cycle fields;
 * the member metadata; and the pairing of the inferred, seq_marks and
 * provenance bits with the inference registry.
 *
 * Elsewhere, words are built with microword_field_set() and decoded, so
 * formation sees exactly what the decoder gives a sequencer.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include <cm2/bundle_gen.h>
#include <cm2/inference.h>
#include <cm2/microcode.h>

#include "harness.h"
#include "seq/microword.h"
#include "seq/microword_form_gen.h"

#define RANDOM_CASES		512
#define WORD_BITS		128
/* The values of the selector and the opcodes, from the field metadata. */
#define FIELD_VALUES(id)	(UINT32_C(1) << microword_fields[(id)].width)
#define LIT_VERT_VALUES		FIELD_VALUES(MICROWORD_FIELD_LIT_VERT)
#define CM_OP_VALUES		FIELD_VALUES(MICROWORD_FIELD_CM_OP_SF)
#define SPRINT_OP_VALUES	FIELD_VALUES(MICROWORD_FIELD_SPRINT_OP_SF)
#define VIEW_LOAD_BITS		(CM2_PROVENANCE_MADDR | \
				    CM2_PROVENANCE_CHIP_SELECT | \
				    CM2_PROVENANCE_ODD | \
				    CM2_PROVENANCE_IO_SELECT)
/* The seq_marks bits the table names: every bit up to the last. */
#define SEQ_MARKS_BITS		((UINT32_C(1) << CM2_SEQ_MARKS_NBITS) - 1u)
#define FORMED_INFERRED_BITS	(CM2_INFERRED_INSTR_ROUTE_ODD | \
				    CM2_INFERRED_STATIC_FPARG_ABSENT | \
				    CM2_INFERRED_OPCODE_IGNORES_BOUND_ERROR)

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

/*
 * A view inside the sequencer's contract (microword_datapath_t): every
 * value below 2^width of what it copies, and only defined loads and
 * sequencer marks.
 */
static void
canonical_view(uint64_t *state, microword_datapath_t *dp)
{
	uint64_t a = next_random(state), b = next_random(state);

	bzero(dp, sizeof(*dp));
	dp->ybus = (uint32_t)a;
	dp->maddr = (uint32_t)(a >> 32) & 0xfffffu;
	dp->chip_select = (uint16_t)(b & 0x1fffu);
	dp->loads = (uint8_t)((b >> 16) & VIEW_LOAD_BITS);
	dp->odd = ((b >> 24) & 1u) != 0;
	dp->new_page = ((b >> 25) & 1u) != 0;
	dp->bound_error = ((b >> 26) & 1u) != 0;
	dp->seq_marks = (uint32_t)(b >> 32) & SEQ_MARKS_BITS;
	dp->io_select = (uint16_t)((a >> 52) & 0x3ffu);
}

/* Any view a broken sequencer could pass: every value at any width. */
static void
arbitrary_view(uint64_t *state, microword_datapath_t *dp)
{
	uint64_t a = next_random(state), b = next_random(state);

	bzero(dp, sizeof(*dp));
	dp->ybus = (uint32_t)a;
	dp->maddr = (uint32_t)(a >> 32);
	dp->chip_select = (uint16_t)b;
	dp->loads = (uint8_t)(b >> 16);
	dp->odd = ((b >> 24) & 1u) != 0;
	dp->new_page = ((b >> 25) & 1u) != 0;
	dp->bound_error = ((b >> 26) & 1u) != 0;
	dp->seq_marks = (uint32_t)(b >> 32);
	dp->io_select = (uint16_t)(a >> 48);
}

/* Fields to set in a word, ended by a field id of MICROWORD_FIELD_COUNT. */
typedef struct field_value {
	microword_field_id_t	id;
	uint32_t		value;
} field_value_t;

static void
decode_fields(test_context_t *context, const field_value_t *fields,
    microword_t *w)
{
	cm2_microword_t raw = { { 0 } };

	for (; fields->id != MICROWORD_FIELD_COUNT; fields++)
		TEST_CHECK(context, microword_field_set(&raw, fields->id,
		    fields->value), "%s does not take %u",
		    microword_fields[fields->id].name,
		    (unsigned int)fields->value);
	microword_decode(&raw, w);
}

/* A member's value in the records, read through its offset and size. */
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

/* Set a member's value in the records, through its offset and size. */
static void
set_member_value(int m, cm2_section_record_t *record,
    cm2_timing_record_t *timing, uint32_t value)
{
	const microword_form_member_t *member = &microword_form_members[m];
	unsigned char *base = member->in_timing ?
	    (unsigned char *)timing : (unsigned char *)record;
	uint8_t u8 = (uint8_t)value;
	uint16_t u16 = (uint16_t)value;

	switch (member->size) {
	case 1:
		memcpy(base + member->offset, &u8, 1);
		break;
	case 2:
		memcpy(base + member->offset, &u16, 2);
		break;
	default:
		memcpy(base + member->offset, &value, 4);
		break;
	}
}

/*
 * The view member a view-sourced bundle member copies, by name. A view
 * member the table adds without a case here fails the test that uses it.
 */
static bool
view_value(const char *name, const microword_datapath_t *dp,
    uint32_t *value)
{
	if (strcmp(name, "maddr") == 0)
		*value = dp->maddr;
	else if (strcmp(name, "chip_select") == 0)
		*value = dp->chip_select;
	else if (strcmp(name, "odd") == 0)
		*value = dp->odd ? 1 : 0;
	else if (strcmp(name, "seq_marks") == 0)
		*value = dp->seq_marks;
	else if (strcmp(name, "new_page") == 0)
		*value = dp->new_page ? 1 : 0;
	else if (strcmp(name, "io_select") == 0)
		*value = dp->io_select;
	else
		return (false);
	return (true);
}

static void
form(const microword_t *w, const microword_datapath_t *dp,
    cm2_section_record_t *record, cm2_timing_record_t *timing,
    int fill)
{
	memset(record, fill, sizeof(*record));
	memset(timing, fill, sizeof(*timing));
	microword_form(w, dp, record, timing);
}

/* --- The hooks ---------------------------------------------------------- */

/*
 * Each hook is called directly with crafted input structures. A structure
 * may hold a view member its form function would leave 0 under a closed
 * gate: the hook must ignore it there all the same.
 */

/*
 * INSTR<15:0> is PMODE, ALU-SF and FLAG, XORed with Y<15:0> under
 * ARG-INSTR, outside ROUTE. The hook has no LIT-VERT input, so the merge
 * is the same in every format, the ALU byte of LIT-32 and FP-NULL
 * included.
 */
static void
test_instr_merge(test_context_t *context)
{
	static const uint32_t ybus_values[] = { 0, 0xffffffffu, 0x12345678u };

	for (uint8_t arg = 0; arg <= 1; arg++) {
		for (size_t y = 0; y < CM2_NITEMS(ybus_values); y++) {
			microword_form_instr_in_t in = {
				.flag = 0xe,
				.alu_sf = 0x96,
				.pmode = 0x5,
				.arg_instr = arg,
				.cm_op_sf = MICROWORD_CM_OP_SF_LOADB,
				.ybus = ybus_values[y],
			};
			uint32_t expected = 0x596e, instr;

			if (arg != 0)
				expected ^= ybus_values[y] & 0xffffu;
			instr = microword_form_instr(&in);
			TEST_CHECK(context, instr == expected, "ARG-INSTR %u "
			    "Y 0x%x: INSTR 0x%x, expected 0x%x",
			    (unsigned int)arg, (unsigned int)ybus_values[y],
			    (unsigned int)instr, (unsigned int)expected);
		}
	}
}

/*
 * Each bit of FLAG, ALU-SF and PMODE alone reaches one INSTR bit: FLAG is
 * INSTR<3:0>, ALU-SF INSTR<11:4> and PMODE INSTR<15:12> [S-UWDEFS FLAG,
 * ALU-SF, PMODE; SEQSCH sheet 31]. The positions are written here, not
 * taken from the hook, so a swapped or shifted bit fails; the widths are
 * checked against the field metadata.
 */
static void
test_instr_walking_bits(test_context_t *context)
{
	static const struct {
		microword_field_id_t	field;
		size_t			offset;	/* its uint8_t in the input */
		uint32_t		lowest;	/* the INSTR bit of field bit 0 */
		uint32_t		width;
	} sources[] = {
		{ MICROWORD_FIELD_FLAG,
		    offsetof(microword_form_instr_in_t, flag), 0, 4 },
		{ MICROWORD_FIELD_ALU_SF,
		    offsetof(microword_form_instr_in_t, alu_sf), 4, 8 },
		{ MICROWORD_FIELD_PMODE,
		    offsetof(microword_form_instr_in_t, pmode), 12, 4 },
	};

	for (size_t s = 0; s < CM2_NITEMS(sources); s++) {
		TEST_CHECK(context, microword_fields[sources[s].field].width ==
		    sources[s].width, "%s is %u bits wide, expected %u",
		    microword_fields[sources[s].field].name,
		    (unsigned int)microword_fields[sources[s].field].width,
		    (unsigned int)sources[s].width);
		for (uint32_t bit = 0; bit < sources[s].width; bit++) {
			microword_form_instr_in_t in = {
				.cm_op_sf = MICROWORD_CM_OP_SF_LOADB,
			};
			uint8_t value = (uint8_t)(UINT32_C(1) << bit);
			uint32_t expected, instr;

			memcpy((unsigned char *)&in + sources[s].offset, &value,
			    sizeof(value));
			expected = UINT32_C(1) << (sources[s].lowest + bit);
			instr = microword_form_instr(&in);
			TEST_CHECK(context, instr == expected, "%s bit %u: "
			    "INSTR 0x%x, expected 0x%x",
			    microword_fields[sources[s].field].name,
			    (unsigned int)bit, (unsigned int)instr,
			    (unsigned int)expected);
		}
	}
}

/*
 * In ROUTE, INSTR<15> is the odd flip-flop, whatever PMODE<3>, ARG-INSTR
 * and Y<15> give; the other bits are the merge's. instr-route-odd is
 * marked exactly when the flip-flop differs from the merge's bit 15, and
 * never outside ROUTE.
 */
static void
check_route_case(test_context_t *context, uint8_t op, bool odd,
    uint8_t pmode, uint8_t arg, uint32_t y15)
{
	microword_form_instr_in_t instr_in = {
		.flag = 0x3,
		.pmode = pmode,
		.arg_instr = arg,
		.cm_op_sf = op,
		.ybus = y15 << 15,
		.odd = odd,
	};
	microword_form_inferred_in_t inferred_in = {
		.pmode = pmode,
		.arg_instr = arg,
		.cm_op_sf = op,
		.ybus = y15 << 15,
		.odd = odd,
	};
	bool route = op == MICROWORD_CM_OP_SF_ROUTE;
	uint32_t merged, merged_15, instr;
	bool marked;

	merged = ((uint32_t)pmode << 12) | 0x3u;
	if (arg != 0)
		merged ^= instr_in.ybus & 0xffffu;
	merged_15 = (merged >> 15) & 1u;

	instr = microword_form_instr(&instr_in);
	if (route)
		TEST_CHECK(context, instr == ((merged & 0x7fffu) |
		    (odd ? 0x8000u : 0u)), "ROUTE odd %d PMODE 0x%x ARG-INSTR "
		    "%u Y15 %u: INSTR 0x%x", odd, (unsigned int)pmode,
		    (unsigned int)arg, (unsigned int)y15, (unsigned int)instr);
	else
		TEST_CHECK(context, instr == merged, "opcode %u: INSTR 0x%x, "
		    "expected 0x%x", (unsigned int)op, (unsigned int)instr,
		    (unsigned int)merged);

	marked = (microword_form_inferred(&inferred_in) &
	    CM2_INFERRED_INSTR_ROUTE_ODD) != 0;
	TEST_CHECK(context, marked == (route && (odd ? 1u : 0u) != merged_15),
	    "opcode %u odd %d merged bit %u: instr-route-odd %s",
	    (unsigned int)op, odd, (unsigned int)merged_15,
	    marked ? "marked" : "not marked");
}

/* Every opcode with each value of odd, PMODE<3>, ARG-INSTR and Y<15>. */
static void
test_route_bit_15(test_context_t *context)
{
	for (uint32_t op = 0; op < CM_OP_VALUES; op++) {
		for (uint32_t c = 0; c < 16; c++)
			check_route_case(context, (uint8_t)op, (c & 1u) != 0,
			    (c & 2u) != 0 ? 0x9 : 0x1, (uint8_t)((c >> 2) & 1u),
			    (c >> 3) & 1u);
	}
}

/*
 * The FPU instruction for LIT bit `bit` alone in a format: LIT<23:0> in
 * formats 4 and 5, XORed with Y<23:0> under FPARG-INSTR, and 0 in the
 * other six. STATIC-FPARG-INSTR is not among the hook's inputs, so it has
 * no effect by construction.
 */
static void
check_fp_instr(test_context_t *context, uint8_t format, int bit,
    uint8_t fparg)
{
	microword_form_fp_instr_in_t in = {
		.lit_vert = format,
		.lit = UINT32_C(1) << bit,
		.fparg_instr = fparg,
		.ybus = UINT32_C(0x00a5a5a5),
	};
	bool fp_format = format == MICROWORD_LIT_VERT_FP_STATIC ||
	    format == MICROWORD_LIT_VERT_FP_DYNAMIC;
	uint32_t expected = 0, result;

	if (fp_format) {
		expected = (UINT32_C(1) << bit) & 0xffffffu;
		if (fparg != 0)
			expected ^= in.ybus;
	}
	result = microword_form_fp_instr(&in);
	TEST_CHECK(context, result == expected, "LIT-VERT %u LIT bit %d "
	    "FPARG %u: 0x%x, expected 0x%x", (unsigned int)format, bit,
	    (unsigned int)fparg, (unsigned int)result,
	    (unsigned int)expected);
}

/* Every format, every LIT bit, both values of FPARG-INSTR. */
static void
test_fp_instr(test_context_t *context)
{
	for (uint32_t format = 0; format < LIT_VERT_VALUES; format++) {
		for (int bit = 0; bit < 32; bit++) {
			check_fp_instr(context, (uint8_t)format, bit, 0);
			check_fp_instr(context, (uint8_t)format, bit, 1);
		}
	}
}

/* LD STAT in format 4 alone; fp_dynamic in format 5 alone. */
static void
test_fp_strobes(test_context_t *context)
{
	for (uint32_t format = 0; format < LIT_VERT_VALUES; format++) {
		microword_form_fp_ld_stat_in_t ld_stat = {
			.lit_vert = (uint8_t)format,
		};
		microword_form_fp_dynamic_in_t dynamic = {
			.lit_vert = (uint8_t)format,
		};

		TEST_CHECK(context, microword_form_fp_ld_stat(&ld_stat) ==
		    (format == MICROWORD_LIT_VERT_FP_STATIC ? 1u : 0u),
		    "LIT-VERT %u: LD STAT wrong", (unsigned int)format);
		TEST_CHECK(context, microword_form_fp_dynamic(&dynamic) ==
		    (format == MICROWORD_LIT_VERT_FP_DYNAMIC ? 1u : 0u),
		    "LIT-VERT %u: fp_dynamic wrong", (unsigned int)format);
	}
}

/*
 * The provenance: the view's load bits pass through, alone and in every
 * combination, and nothing else of the view does; the ALU-byte bit is set
 * in LIT-32 and FP-NULL for a nonzero ALU byte, and never otherwise.
 */
static void
test_provenance(test_context_t *context)
{
	static const uint8_t alu_bytes[] = { 0, 1, 0x80, 0xff };

	for (uint32_t loads = 0; loads < 256; loads++) {
		microword_form_provenance_in_t in = {
			.lit_vert = MICROWORD_LIT_VERT_NA,
			.loads = (uint8_t)loads,
		};
		uint32_t provenance = microword_form_provenance(&in);

		TEST_CHECK(context, provenance == (loads & VIEW_LOAD_BITS),
		    "loads 0x%x: provenance 0x%x", (unsigned int)loads,
		    (unsigned int)provenance);
	}

	for (uint32_t format = 0; format < LIT_VERT_VALUES; format++) {
		bool alu_format = format == MICROWORD_LIT_VERT_LIT_32 ||
		    format == MICROWORD_LIT_VERT_FP_NULL;

		for (size_t a = 0; a < CM2_NITEMS(alu_bytes); a++) {
			microword_form_provenance_in_t in = {
				.lit_vert = (uint8_t)format,
				.alu_sf = alu_bytes[a],
			};
			bool expected = alu_format && alu_bytes[a] != 0;
			uint32_t provenance = microword_form_provenance(&in);

			TEST_CHECK(context, provenance == (expected ?
			    CM2_PROVENANCE_ALU_BYTE : 0u), "LIT-VERT %u ALU "
			    "byte 0x%x: provenance 0x%x", (unsigned int)format,
			    (unsigned int)alu_bytes[a],
			    (unsigned int)provenance);
		}
	}
}

/*
 * opcode-ignores-bound-error: marked for every opcode but NOP, of either
 * unit, while a bounds comparison fails; never when both are NOP or none
 * fails.
 */
static void
check_bound_error_mark(test_context_t *context, uint8_t cm, uint8_t sprint,
    bool bound_error)
{
	microword_form_inferred_in_t in = {
		.cm_op_sf = cm,
		.sprint_op_sf = sprint,
		.bound_error = bound_error,
	};
	bool expected = bound_error && (cm != MICROWORD_CM_OP_SF_NOP ||
	    sprint != MICROWORD_SPRINT_OP_SF_NOP);
	bool marked = (microword_form_inferred(&in) &
	    CM2_INFERRED_OPCODE_IGNORES_BOUND_ERROR) != 0;

	TEST_CHECK(context, marked == expected, "CM %u SPRINT %u bound "
	    "error %d: %s", (unsigned int)cm, (unsigned int)sprint,
	    bound_error, marked ? "marked" : "not marked");
}

static void
test_bound_error_mark(test_context_t *context)
{
	for (uint32_t cm = 0; cm < CM_OP_VALUES; cm++) {
		for (uint32_t sprint = 0; sprint < SPRINT_OP_VALUES; sprint++) {
			check_bound_error_mark(context, (uint8_t)cm,
			    (uint8_t)sprint, false);
			check_bound_error_mark(context, (uint8_t)cm,
			    (uint8_t)sprint, true);
		}
	}
}

/* static-fparg-absent: format 4 with the bit set, and nowhere else. */
static void
test_static_fparg_mark(test_context_t *context)
{
	for (uint32_t format = 0; format < LIT_VERT_VALUES; format++) {
		for (uint8_t bit = 0; bit <= 1; bit++) {
			microword_form_inferred_in_t in = {
				.lit_vert = (uint8_t)format,
				.static_fparg_instr = bit,
			};
			bool expected = format ==
			    MICROWORD_LIT_VERT_FP_STATIC && bit != 0;

			TEST_CHECK(context, ((microword_form_inferred(&in) &
			    CM2_INFERRED_STATIC_FPARG_ABSENT) != 0) ==
			    expected, "LIT-VERT %u STATIC-FPARG-INSTR %u",
			    (unsigned int)format, (unsigned int)bit);
		}
	}
}

/*
 * The sequencer's marks reach the record's seq_marks as the view gives
 * them, each bit alone and all together, and formation adds none: a
 * branch through the literal outside format NA marks nothing when the
 * view says it took no literal address, as for a trapped or untaken
 * branch; and the inferred hook, which does not read seq_marks, gives the
 * same result whatever it holds. new_page reaches the timing record as
 * the view gives it, whatever seq_marks holds.
 */
static void
check_sequencer_marks(test_context_t *context, uint32_t marks, bool new_page)
{
	field_value_t fields[] = {
		{ MICROWORD_FIELD_LIT_VERT, MICROWORD_LIT_VERT_LIT_32 },
		{ MICROWORD_FIELD_INVT_BR, 1 },
		{ MICROWORD_FIELD_LIT, 0x1234 },
		{ MICROWORD_FIELD_COUNT, 0 },
	};
	microword_datapath_t dp = { 0 };
	cm2_section_record_t record;
	cm2_timing_record_t timing;
	microword_t w;

	decode_fields(context, fields, &w);
	dp.seq_marks = marks;
	dp.new_page = new_page;
	form(&w, &dp, &record, &timing, 0xaa);
	TEST_CHECK(context, record.seq_marks == marks, "view seq_marks 0x%x: "
	    "record 0x%x", (unsigned int)marks,
	    (unsigned int)record.seq_marks);
	TEST_CHECK(context, record.inferred == 0, "view seq_marks 0x%x: "
	    "inferred 0x%x", (unsigned int)marks,
	    (unsigned int)record.inferred);
	TEST_CHECK(context, timing.new_page == new_page, "view new_page %d: "
	    "timing %d", new_page, timing.new_page);
}

static void
test_sequencer_marks(test_context_t *context)
{
	for (int new_page = 0; new_page <= 1; new_page++) {
		check_sequencer_marks(context, 0, new_page != 0);
		for (unsigned int k = 0; k < 32; k++)
			check_sequencer_marks(context, UINT32_C(1) << k,
			    new_page != 0);
		check_sequencer_marks(context, SEQ_MARKS_BITS, new_page != 0);
	}
}

/* --- microword_form() --------------------------------------------------- */

/*
 * A formed member's hook result, with its input structure built here from
 * the word and the view as its member line says (design-microword.md
 * section 6.5): the formed= fields, then the view= members, each gated
 * one 0 unless a gate field is nonzero. Written apart from the generated
 * form functions, so that a copy one of them leaves out shows. A formed
 * member the table adds without a case here fails the test that uses it.
 */
static bool
hook_by_hand(const char *name, const microword_t *w,
    const microword_datapath_t *dp, uint32_t *value)
{
	if (strcmp(name, "fp_instr") == 0) {
		microword_form_fp_instr_in_t in = {
			.lit_vert = w->lit_vert,
			.lit = w->lit,
			.fparg_instr = w->fparg_instr,
			.ybus = w->fparg_instr != 0 ? dp->ybus : 0,
		};

		*value = microword_form_fp_instr(&in);
	} else if (strcmp(name, "instr") == 0) {
		microword_form_instr_in_t in = {
			.flag = w->flag,
			.alu_sf = w->alu_sf,
			.pmode = w->pmode,
			.arg_instr = w->arg_instr,
			.cm_op_sf = w->cm_op_sf,
			.ybus = w->arg_instr != 0 ? dp->ybus : 0,
			.odd = w->cm_op_sf != 0 && dp->odd,
		};

		*value = microword_form_instr(&in);
	} else if (strcmp(name, "fp_ld_stat") == 0) {
		microword_form_fp_ld_stat_in_t in = { .lit_vert = w->lit_vert };

		*value = microword_form_fp_ld_stat(&in);
	} else if (strcmp(name, "fp_dynamic") == 0) {
		microword_form_fp_dynamic_in_t in = { .lit_vert = w->lit_vert };

		*value = microword_form_fp_dynamic(&in);
	} else if (strcmp(name, "provenance") == 0) {
		microword_form_provenance_in_t in = {
			.lit_vert = w->lit_vert,
			.alu_sf = w->alu_sf,
			.loads = dp->loads,
		};

		*value = microword_form_provenance(&in);
	} else if (strcmp(name, "inferred") == 0) {
		microword_form_inferred_in_t in = {
			.lit_vert = w->lit_vert,
			.pmode = w->pmode,
			.arg_instr = w->arg_instr,
			.cm_op_sf = w->cm_op_sf,
			.sprint_op_sf = w->sprint_op_sf,
			.static_fparg_instr = w->static_fparg_instr,
			.ybus = w->arg_instr != 0 ? dp->ybus : 0,
			.odd = w->cm_op_sf != 0 && dp->odd,
			.bound_error = (w->cm_op_sf != 0 ||
			    w->sprint_op_sf != 0) && dp->bound_error,
		};

		*value = microword_form_inferred(&in);
	} else {
		return (false);
	}
	return (true);
}

/*
 * The value a member must hold: the field a field= member copies, the
 * view member a view member copies, or the formed member's hook result
 * from an input structure built by hand, each masked to the member's
 * width.
 */
static bool
expected_member(int m, const microword_t *w, const microword_datapath_t *dp,
    uint32_t *value)
{
	const microword_form_member_t *form_member = &microword_form_members[m];
	const cm2_bundle_member_t *member = &cm2_bundle_members[m];
	uint32_t raw;

	if (form_member->form != NULL) {
		if (!hook_by_hand(member->name, w, dp, &raw))
			return (false);
	} else if (member->field != NULL)
		raw = microword_field_value(w, form_member->reads[0]);
	else if (!view_value(member->name, dp, &raw))
		return (false);
	*value = raw & width_mask(member->width);
	return (true);
}

/*
 * Every member is assigned, whatever the records held (two fills give the
 * same records), with its expected value.
 */
static void
test_form_assigns_every_member(test_context_t *context)
{
	uint64_t state = 3;

	for (int i = 0; i < RANDOM_CASES; i++) {
		cm2_section_record_t record_a, record_b;
		cm2_timing_record_t timing_a, timing_b;
		microword_datapath_t dp;
		cm2_microword_t raw;
		microword_t w;

		random_word(&state, &raw);
		microword_decode(&raw, &w);
		canonical_view(&state, &dp);
		form(&w, &dp, &record_a, &timing_a, 0xaa);
		form(&w, &dp, &record_b, &timing_b, 0x55);
		for (int m = 0; m < CM2_BUNDLE_MEMBER_COUNT; m++) {
			uint32_t expected = 0;
			uint32_t got = member_value(m, &record_a, &timing_a);

			if (!TEST_REQUIRE(context, expected_member(m, &w, &dp,
			    &expected), "member %s has no case in the "
			    "test", cm2_bundle_members[m].name))
				return;
			TEST_CHECK(context, got == member_value(m, &record_b,
			    &timing_b), "member %s is not assigned",
			    cm2_bundle_members[m].name);
			TEST_CHECK(context, got == expected, "member %s is "
			    "0x%x, expected 0x%x", cm2_bundle_members[m].name,
			    (unsigned int)got, (unsigned int)expected);
		}
	}
}

/* The all-zero word with the all-zero view forms all-zero records. */
static void
test_zero_word_is_idle(test_context_t *context)
{
	cm2_microword_t raw = { { 0 } };
	microword_datapath_t dp = { 0 };
	cm2_section_record_t record;
	cm2_timing_record_t timing;
	microword_t w;

	microword_decode(&raw, &w);
	form(&w, &dp, &record, &timing, 0xaa);
	for (int m = 0; m < CM2_BUNDLE_MEMBER_COUNT; m++)
		TEST_CHECK(context, member_value(m, &record, &timing) == 0,
		    "member %s of the idle record is 0x%x",
		    cm2_bundle_members[m].name,
		    (unsigned int)member_value(m, &record, &timing));
}

/*
 * Invariant I10: four sections formed from one word and four views each
 * equal the single-section formation of their own view.
 */
static void
test_sections_are_independent(test_context_t *context)
{
	uint64_t state = 4;

	for (int i = 0; i < RANDOM_CASES / 4; i++) {
		cm2_section_record_t records[4], single;
		cm2_timing_record_t timings[4], single_timing;
		microword_datapath_t views[4];
		cm2_microword_t raw;
		microword_t w;

		random_word(&state, &raw);
		microword_decode(&raw, &w);
		for (int s = 0; s < 4; s++) {
			canonical_view(&state, &views[s]);
			form(&w, &views[s], &records[s], &timings[s], 0);
		}
		for (int s = 0; s < 4; s++) {
			form(&w, &views[s], &single, &single_timing, 0xff);
			for (int m = 0; m < CM2_BUNDLE_MEMBER_COUNT; m++)
				TEST_CHECK(context, member_value(m, &records[s],
				    &timings[s]) == member_value(m, &single,
				    &single_timing), "section %d member %s "
				    "differs from its single formation", s,
				    cm2_bundle_members[m].name);
		}
	}
}

/*
 * Invariant I3: with canonical views every unmasked hook result fits its
 * member; with arbitrary views every member formation stores fits.
 */
static void
test_canonical_values(test_context_t *context)
{
	uint64_t state = 5;

	for (int i = 0; i < RANDOM_CASES; i++) {
		cm2_section_record_t record;
		cm2_timing_record_t timing;
		microword_datapath_t dp;
		cm2_microword_t raw;
		microword_t w;

		random_word(&state, &raw);
		microword_decode(&raw, &w);
		canonical_view(&state, &dp);
		for (int m = 0; m < CM2_BUNDLE_MEMBER_COUNT; m++) {
			const microword_form_member_t *member =
			    &microword_form_members[m];
			uint32_t limit =
			    width_mask(cm2_bundle_members[m].width);

			if (member->form == NULL)
				continue;
			TEST_CHECK(context, member->form(&w, &dp) <= limit,
			    "hook of %s gives 0x%x for a canonical view",
			    cm2_bundle_members[m].name,
			    (unsigned int)member->form(&w, &dp));
		}

		arbitrary_view(&state, &dp);
		form(&w, &dp, &record, &timing, 0xaa);
		for (int m = 0; m < CM2_BUNDLE_MEMBER_COUNT; m++)
			TEST_CHECK(context, member_value(m, &record, &timing) <=
			    width_mask(cm2_bundle_members[m].width),
			    "member %s holds 0x%x from an arbitrary view",
			    cm2_bundle_members[m].name,
			    (unsigned int)member_value(m, &record, &timing));
	}
}

static void
add_bits(const microword_field_info_t *info, bool declared[WORD_BITS])
{
	for (unsigned int b = info->bit; b < (unsigned int)info->bit +
	    info->width; b++)
		declared[b] = true;
}

/* The bits of a field, and of its selector when it has one. */
static void
add_field_bits(microword_field_id_t id, bool declared[WORD_BITS])
{
	const microword_field_info_t *info = &microword_fields[id];

	add_bits(info, declared);
	if (info->selector != MICROWORD_FIELD_COUNT)
		add_bits(&microword_fields[info->selector], declared);
}

/*
 * Invariant I7, member by member: flipping any bit of the word outside the
 * member's own fields and their selectors leaves the member's value, and
 * a formed member's unmasked hook result, unchanged. A view member reads
 * no field, so no bit may change it.
 */
static void
test_declared_sources(test_context_t *context)
{
	uint64_t state = 6;

	for (int m = 0; m < CM2_BUNDLE_MEMBER_COUNT; m++) {
		const microword_form_member_t *member =
		    &microword_form_members[m];
		bool declared[WORD_BITS] = { false };

		for (uint32_t r = 0; r < member->nreads; r++)
			add_field_bits(member->reads[r], declared);

		for (int i = 0; i < RANDOM_CASES; i++) {
			cm2_section_record_t record;
			cm2_timing_record_t timing;
			microword_datapath_t dp;
			cm2_microword_t raw;
			microword_t w;
			uint32_t value, hook_value;

			random_word(&state, &raw);
			canonical_view(&state, &dp);
			microword_decode(&raw, &w);
			form(&w, &dp, &record, &timing, 0);
			value = member_value(m, &record, &timing);
			hook_value = member->form != NULL ?
			    member->form(&w, &dp) : 0;
			for (unsigned int b = 0; b < WORD_BITS; b++) {
				cm2_microword_t flipped = raw;

				if (declared[b])
					continue;
				flipped.word[b / 32] ^= UINT32_C(1) << (b % 32);
				microword_decode(&flipped, &w);
				form(&w, &dp, &record, &timing, 0);
				TEST_CHECK(context, member_value(m, &record,
				    &timing) == value, "member %s changes with "
				    "bit %u, outside its fields",
				    cm2_bundle_members[m].name, b);
				if (member->form != NULL)
					TEST_CHECK(context, member->form(&w,
					    &dp) == hook_value,
					    "hook of %s changes with bit %u",
					    cm2_bundle_members[m].name, b);
			}
		}
	}
}

/*
 * Change the view member a MICROWORD_VIEW_ bit names to another canonical
 * value. A view member the table adds without a case here fails the test
 * that uses it.
 */
static bool
perturb_view(uint32_t view, uint64_t random, microword_datapath_t *dp)
{
	uint32_t change = (uint32_t)random | 1u;

	if (view == MICROWORD_VIEW_YBUS)
		dp->ybus ^= change;
	else if (view == MICROWORD_VIEW_MADDR)
		dp->maddr ^= change & 0xfffffu;
	else if (view == MICROWORD_VIEW_CHIP_SELECT)
		dp->chip_select ^= (uint16_t)(change & 0x1fffu);
	else if (view == MICROWORD_VIEW_LOADS)
		dp->loads ^= (uint8_t)(random % VIEW_LOAD_BITS + 1u);
	else if (view == MICROWORD_VIEW_SEQ_MARKS)
		dp->seq_marks ^= change & SEQ_MARKS_BITS;
	else if (view == MICROWORD_VIEW_ODD)
		dp->odd = !dp->odd;
	else if (view == MICROWORD_VIEW_NEW_PAGE)
		dp->new_page = !dp->new_page;
	else if (view == MICROWORD_VIEW_BOUND_ERROR)
		dp->bound_error = !dp->bound_error;
	else if (view == MICROWORD_VIEW_IO_SELECT)
		dp->io_select ^= (uint16_t)(change & 0x3ffu);
	else
		return (false);
	return (true);
}

/* Whether a view read applies to the word: ungated, or a gate nonzero. */
static bool
view_read_applies(const microword_view_read_t *read, const microword_t *w)
{
	if (read->ngates == 0)
		return (true);
	for (uint32_t g = 0; g < read->ngates; g++) {
		if (microword_field_value(w, read->gates[g]) != 0)
			return (true);
	}
	return (false);
}

/* The view members member m reads in word w, by its view reads. */
static uint32_t
member_view_reads(int m, const microword_t *w)
{
	const microword_form_member_t *member = &microword_form_members[m];
	uint32_t view = 0;

	for (uint32_t r = 0; r < member->nview_reads; r++) {
		if (view_read_applies(&member->view_reads[r], w))
			view |= member->view_reads[r].view;
	}
	return (view);
}

/*
 * The view reads, member by member. A hook's input structure holds only
 * the view members its line names, which the prototypes enforce; this
 * checks the generated gating: changing a view member that a formed
 * member's view= list leaves out, or names under gates the word does not
 * meet, leaves its unmasked hook result unchanged. microword_reads()
 * reports exactly the union of every member's reads in the word, and
 * changing a view member outside it leaves every member of the records
 * unchanged, which is what idle skipping relies on.
 */
static void
test_view_reads(test_context_t *context)
{
	uint64_t state = 8;

	for (int i = 0; i < RANDOM_CASES; i++) {
		cm2_section_record_t record, changed_record;
		cm2_timing_record_t timing, changed_timing;
		microword_datapath_t dp;
		microword_reads_t reads;
		cm2_microword_t raw;
		uint32_t every = 0;
		microword_t w;

		random_word(&state, &raw);
		microword_decode(&raw, &w);
		canonical_view(&state, &dp);
		for (int m = 0; m < CM2_BUNDLE_MEMBER_COUNT; m++) {
			const microword_form_member_t *member =
			    &microword_form_members[m];
			uint32_t view = member_view_reads(m, &w);

			every |= view;
			if (member->form == NULL)
				continue;
			for (unsigned int v = 0; v < MICROWORD_VIEW_COUNT; v++) {
				microword_datapath_t changed = dp;
				uint32_t bit = UINT32_C(1) << v;

				if ((view & bit) != 0)
					continue;
				if (!TEST_REQUIRE(context, perturb_view(bit,
				    next_random(&state), &changed), "view "
				    "member %s has no case in the test",
				    microword_view_names[v]))
					return;
				TEST_CHECK(context, member->form(&w, &changed) ==
				    member->form(&w, &dp), "hook of %s reads "
				    "view member %s, which its view reads leave "
				    "out", cm2_bundle_members[m].name,
				    microword_view_names[v]);
			}
		}

		microword_reads(&w, &reads);
		TEST_CHECK(context, reads.view == every, "microword_reads() "
		    "gives view 0x%x, the members read 0x%x",
		    (unsigned int)reads.view, (unsigned int)every);

		form(&w, &dp, &record, &timing, 0);
		for (unsigned int v = 0; v < MICROWORD_VIEW_COUNT; v++) {
			microword_datapath_t changed = dp;
			uint32_t bit = UINT32_C(1) << v;

			if ((reads.view & bit) != 0 || !perturb_view(bit,
			    next_random(&state), &changed))
				continue;
			form(&w, &changed, &changed_record, &changed_timing, 0);
			for (int m = 0; m < CM2_BUNDLE_MEMBER_COUNT; m++)
				TEST_CHECK(context, member_value(m,
				    &changed_record, &changed_timing) ==
				    member_value(m, &record, &timing), "member "
				    "%s changes with view member %s, outside "
				    "the read set", cm2_bundle_members[m].name,
				    microword_view_names[v]);
		}
	}
}

/*
 * Three words, the views a sequencer gives them and every member of the
 * records they form: a LOADB in format LIT-20, which loads MADDR from the
 * Y bus and sends on the cube; the same word in LIT-32, whose nonzero ALU
 * byte adds the ALU-BYTE provenance; and a ROUTE, whose INSTR bit 15 comes
 * from the odd flip-flop under the INSTR-ROUTE-ODD inference, in a
 * nine-tick cycle without refresh. The records are the worked examples of
 * docs/design-microword.md section 6.5.
 */
static const struct worked_example {
	uint32_t		words[4];	/* words 0 to 3 */
	microword_datapath_t	view;
	cm2_section_record_t	record;
	cm2_timing_record_t	timing;
} worked_examples[] = {
	{	/* a LOADB in LIT-20 */
		{ 0x0b00025fu, 0x96200123u, 0x01080f19u, 0x0000000eu },
		{ .ybus = 0x123, .maddr = 0x123, .chip_select = 0x003,
		    .loads = CM2_PROVENANCE_MADDR },
		{ .fields = { .maddr = 0x123, .instr = 0x096f,
		    .cm_op = MICROWORD_CM_OP_SF_LOADB, .cube_cntl = 1 },
		    .chip_select = 0x003, .provenance = CM2_PROVENANCE_MADDR },
		{ .clk_cntl = 0 },
	},
	{	/* the same in LIT-32 */
		{ 0x0b00025fu, 0x96200123u, 0x00080f18u, 0x0000000eu },
		{ .ybus = 0x96200123u, .maddr = 0x123, .chip_select = 0x003,
		    .loads = CM2_PROVENANCE_MADDR },
		{ .fields = { .maddr = 0x123, .instr = 0x096f,
		    .cm_op = MICROWORD_CM_OP_SF_LOADB },
		    .chip_select = 0x003, .provenance = CM2_PROVENANCE_MADDR |
		    CM2_PROVENANCE_ALU_BYTE },
		{ .clk_cntl = 0 },
	},
	{	/* a ROUTE */
		{ 0x00000240u, 0x00000000u, 0x011a0303u, 0x001d000eu },
		{ .maddr = 0x400, .chip_select = 0x003, .odd = true },
		{ .fields = { .maddr = 0x400, .instr = 0x8003,
		    .cm_op = MICROWORD_CM_OP_SF_ROUTE,
		    .we_cntl = MICROWORD_WE_CNTL_LO_ON_ODD,
		    .odd = true },
		    .chip_select = 0x003,
		    .inferred = CM2_INFERRED_INSTR_ROUTE_ODD },
		{ .clk_cntl = MICROWORD_CLK_CNTL_9_TICK, .ref_cntl = true },
	},
};

static void
test_worked_examples(test_context_t *context)
{
	for (size_t i = 0; i < CM2_NITEMS(worked_examples); i++) {
		const struct worked_example *example = &worked_examples[i];
		cm2_section_record_t record;
		cm2_timing_record_t timing;
		cm2_microword_t raw;
		microword_t w;

		for (int k = 0; k < 4; k++)
			raw.word[k] = example->words[k];
		microword_decode(&raw, &w);
		form(&w, &example->view, &record, &timing, 0xaa);
		for (int m = 0; m < CM2_BUNDLE_MEMBER_COUNT; m++)
			TEST_CHECK(context, member_value(m, &record, &timing) ==
			    member_value(m, &example->record, &example->timing),
			    "example %zu: %s is 0x%x, expected 0x%x", i + 1,
			    cm2_bundle_members[m].name,
			    (unsigned int)member_value(m, &record, &timing),
			    (unsigned int)member_value(m, &example->record,
			    &example->timing));
	}
}

/* --- Equality and metadata ---------------------------------------------- */

/* Whether two records' cycle members are equal, compared here one by one. */
static bool
cycle_members_equal(const cm2_section_record_t *a,
    const cm2_section_record_t *b)
{
	cm2_timing_record_t timing = { 0 };

	for (int m = 0; m < CM2_BUNDLE_MEMBER_COUNT; m++) {
		if (cm2_bundle_members[m].part == CM2_BUNDLE_PART_CYCLE &&
		    member_value(m, a, &timing) != member_value(m, b, &timing))
			return (false);
	}
	return (true);
}

/*
 * cm2_cycle_fields_equal() is false when any one cycle member differs;
 * true for records that differ only in what was in them before their
 * members were assigned, padding included; and agrees with the
 * member-by-member comparison above for records that share a random set
 * of members.
 */
static void
test_cycle_fields_equal(test_context_t *context)
{
	uint64_t state = 7;

	for (int i = 0; i < RANDOM_CASES; i++) {
		cm2_section_record_t a, b;
		cm2_timing_record_t timing;
		uint64_t changes = next_random(&state);
		microword_datapath_t dp;
		cm2_microword_t raw;
		microword_t w;

		random_word(&state, &raw);
		microword_decode(&raw, &w);
		canonical_view(&state, &dp);
		form(&w, &dp, &a, &timing, 0x00);
		b = a;
		/*
		 * Each member is replaced, with probability 1/4, by a random
		 * canonical value, which may equal the one it had.
		 */
		for (int m = 0; m < CM2_BUNDLE_MEMBER_COUNT; m++) {
			uint32_t value = (uint32_t)next_random(&state) &
			    width_mask(cm2_bundle_members[m].width);

			if (((changes >> (2 * m)) & 3u) == 0)
				set_member_value(m, &b, &timing, value);
		}
		TEST_CHECK(context, cm2_cycle_fields_equal(&a.fields,
		    &b.fields) == cycle_members_equal(&a, &b),
		    "case %d: cm2_cycle_fields_equal() disagrees with the "
		    "member-by-member comparison", i);
	}

	for (int i = 0; i < RANDOM_CASES / 8; i++) {
		cm2_section_record_t a, b;
		cm2_timing_record_t timing_a, timing_b;
		microword_datapath_t dp;
		cm2_microword_t raw;
		microword_t w;

		random_word(&state, &raw);
		microword_decode(&raw, &w);
		canonical_view(&state, &dp);
		form(&w, &dp, &a, &timing_a, 0x00);
		form(&w, &dp, &b, &timing_b, 0xff);
		TEST_CHECK(context, cm2_cycle_fields_equal(&a.fields,
		    &b.fields), "records differing in padding compare "
		    "unequal");
		for (int m = 0; m < CM2_BUNDLE_MEMBER_COUNT; m++) {
			cm2_section_record_t changed = a;
			uint32_t value;

			if (cm2_bundle_members[m].part != CM2_BUNDLE_PART_CYCLE)
				continue;
			value = member_value(m, &a, &timing_a);
			set_member_value(m, &changed, &timing_a, value ^ 1u);
			TEST_CHECK(context, !cm2_cycle_fields_equal(&a.fields,
			    &changed.fields), "a change of %s compares equal",
			    cm2_bundle_members[m].name);
		}
	}
}

/*
 * cm2_section_record_equal() and cm2_timing_record_equal() are true for
 * records formed alike over different padding, and false when any one
 * member of their structure differs: every member of the bundle changes
 * exactly one of the two comparisons.
 */
static void
test_record_equal(test_context_t *context)
{
	uint64_t state = 11;

	for (int i = 0; i < RANDOM_CASES / 8; i++) {
		cm2_section_record_t a, b;
		cm2_timing_record_t timing_a, timing_b;
		microword_datapath_t dp;
		cm2_microword_t raw;
		microword_t w;

		random_word(&state, &raw);
		microword_decode(&raw, &w);
		canonical_view(&state, &dp);
		form(&w, &dp, &a, &timing_a, 0x00);
		form(&w, &dp, &b, &timing_b, 0xff);
		TEST_CHECK(context, cm2_section_record_equal(&a, &b) &&
		    cm2_timing_record_equal(&timing_a, &timing_b),
		    "records differing in padding compare unequal");
		for (int m = 0; m < CM2_BUNDLE_MEMBER_COUNT; m++) {
			cm2_section_record_t changed = a;
			cm2_timing_record_t changed_timing = timing_a;
			bool in_timing = cm2_bundle_members[m].part ==
			    CM2_BUNDLE_PART_TIMING;
			uint32_t value = member_value(m, &a, &timing_a);

			set_member_value(m, &changed, &changed_timing,
			    value ^ 1u);
			TEST_CHECK(context, cm2_section_record_equal(&a,
			    &changed) == in_timing &&
			    cm2_timing_record_equal(&timing_a,
			    &changed_timing) == !in_timing,
			    "a change of %s: section records %s, timing "
			    "records %s", cm2_bundle_members[m].name,
			    cm2_section_record_equal(&a, &changed) ?
			    "equal" : "unequal",
			    cm2_timing_record_equal(&timing_a,
			    &changed_timing) ? "equal" : "unequal");
		}
	}
}

/*
 * The twenty-one members of the cycle bundle, in order, with their parts
 * and widths, written out here so that a change to the table's member
 * lines must be made here too.
 */
static const struct expected_member {
	const char		*name;
	cm2_bundle_part_t	 part;
	uint8_t			 width;
} expected_members[] = {
	{ "maddr", CM2_BUNDLE_PART_CYCLE, 20 },
	{ "fp_instr", CM2_BUNDLE_PART_CYCLE, 24 },
	{ "instr", CM2_BUNDLE_PART_CYCLE, 16 },
	{ "cm_op", CM2_BUNDLE_PART_CYCLE, 3 },
	{ "we_cntl", CM2_BUNDLE_PART_CYCLE, 2 },
	{ "enc_a", CM2_BUNDLE_PART_CYCLE, 4 },
	{ "enc_b", CM2_BUNDLE_PART_CYCLE, 3 },
	{ "cube_cntl", CM2_BUNDLE_PART_CYCLE, 3 },
	{ "io_cntl", CM2_BUNDLE_PART_CYCLE, 3 },
	{ "io_select", CM2_BUNDLE_PART_CYCLE, 10 },
	{ "sprint_op", CM2_BUNDLE_PART_CYCLE, 3 },
	{ "odd", CM2_BUNDLE_PART_CYCLE, 1 },
	{ "fp_ld_stat", CM2_BUNDLE_PART_CYCLE, 1 },
	{ "fp_dynamic", CM2_BUNDLE_PART_CYCLE, 1 },
	{ "chip_select", CM2_BUNDLE_PART_SELECT, 13 },
	{ "provenance", CM2_BUNDLE_PART_RECORDER, 5 },
	{ "inferred", CM2_BUNDLE_PART_RECORDER, 3 },
	{ "seq_marks", CM2_BUNDLE_PART_RECORDER, 32 },
	{ "clk_cntl", CM2_BUNDLE_PART_TIMING, 4 },
	{ "ref_cntl", CM2_BUNDLE_PART_TIMING, 1 },
	{ "sync_cntl", CM2_BUNDLE_PART_TIMING, 1 },
	{ "new_page", CM2_BUNDLE_PART_TIMING, 1 },
};

/* A bit name and the constant the generator made for it. */
typedef struct bit_constant {
	const char	*name;
	uint32_t	 value;
} bit_constant_t;

static const bit_constant_t provenance_bits[] = {
	{ "MADDR", CM2_PROVENANCE_MADDR },
	{ "CHIP-SELECT", CM2_PROVENANCE_CHIP_SELECT },
	{ "ODD", CM2_PROVENANCE_ODD },
	{ "ALU-BYTE", CM2_PROVENANCE_ALU_BYTE },
	{ "IO-SELECT", CM2_PROVENANCE_IO_SELECT },
};

static const bit_constant_t inferred_bits[] = {
	{ "INSTR-ROUTE-ODD", CM2_INFERRED_INSTR_ROUTE_ODD },
	{ "STATIC-FPARG-ABSENT", CM2_INFERRED_STATIC_FPARG_ABSENT },
	{ "OPCODE-IGNORES-BOUND-ERROR",
	    CM2_INFERRED_OPCODE_IGNORES_BOUND_ERROR },
};

/* The readings of design-sequencer.md section 6.13, in its order. */
static const bit_constant_t seq_marks_bits[] = {
	{ "SEQ-START-AT-ZERO", CM2_SEQ_MARKS_SEQ_START_AT_ZERO },
	{ "SEQ-BRANCH-TIMING", CM2_SEQ_MARKS_SEQ_BRANCH_TIMING },
	{ "SEQ-ALU-SHIFT-ENDS", CM2_SEQ_MARKS_SEQ_ALU_SHIFT_ENDS },
	{ "SEQ-ALU-LOGIC-CARRY", CM2_SEQ_MARKS_SEQ_ALU_LOGIC_CARRY },
	{ "SEQ-IFIFO-MODEL", CM2_SEQ_MARKS_SEQ_IFIFO_MODEL },
	{ "SEQ-OFIFO-MODEL", CM2_SEQ_MARKS_SEQ_OFIFO_MODEL },
	{ "SEQ-FIFO-LINES", CM2_SEQ_MARKS_SEQ_FIFO_LINES },
	{ "SEQ-TRAP-MODEL", CM2_SEQ_MARKS_SEQ_TRAP_MODEL },
	{ "SEQ-COMPOSITE-ERROR", CM2_SEQ_MARKS_SEQ_COMPOSITE_ERROR },
	{ "SEQ-BOUNDS-MODEL", CM2_SEQ_MARKS_SEQ_BOUNDS_MODEL },
	{ "SEQ-MADDR-LINE-18", CM2_SEQ_MARKS_SEQ_MADDR_LINE_18 },
	{ "SEQ-NEW-PAGE-ROWS", CM2_SEQ_MARKS_SEQ_NEW_PAGE_ROWS },
	{ "SEQ-TIME-SHARE-FROM-Y", CM2_SEQ_MARKS_SEQ_TIME_SHARE_FROM_Y },
	{ "SEQ-DBUS-LAYOUTS", CM2_SEQ_MARKS_SEQ_DBUS_LAYOUTS },
	{ "SEQ-SCRATCH-MODEL", CM2_SEQ_MARKS_SEQ_SCRATCH_MODEL },
	{ "SEQ-GLOBAL-PATH", CM2_SEQ_MARKS_SEQ_GLOBAL_PATH },
	{ "SEQ-STACK-MODEL", CM2_SEQ_MARKS_SEQ_STACK_MODEL },
	{ "SEQ-BREAKPOINT-HOLD", CM2_SEQ_MARKS_SEQ_BREAKPOINT_HOLD },
	{ "SEQ-CM-ERROR-HALVES", CM2_SEQ_MARKS_SEQ_CM_ERROR_HALVES },
	{ "SEQ-RDATA-PARITY", CM2_SEQ_MARKS_SEQ_RDATA_PARITY },
	{ "SEQ-PM-MODEL", CM2_SEQ_MARKS_SEQ_PM_MODEL },
	{ "SEQ-SPARE-BITS", CM2_SEQ_MARKS_SEQ_SPARE_BITS },
	{ "PAGE-MODE-SAME-WORD", CM2_SEQ_MARKS_PAGE_MODE_SAME_WORD },
	{ "NEXT-ADDRESS-EVERY-FORMAT",
	    CM2_SEQ_MARKS_NEXT_ADDRESS_EVERY_FORMAT },
	{ "COUNT-EVERY-FORMAT", CM2_SEQ_MARKS_COUNT_EVERY_FORMAT },
	{ "NEXUS-SIGNAL-PATH", CM2_SEQ_MARKS_NEXUS_SIGNAL_PATH },
	{ "NEXUS-ERROR-COMBINE", CM2_SEQ_MARKS_NEXUS_ERROR_COMBINE },
	{ "HALTED-SECTION-UNCLOCKED",
	    CM2_SEQ_MARKS_HALTED_SECTION_UNCLOCKED },
	{ "SEQ-DIAGNOSTIC-MODE", CM2_SEQ_MARKS_SEQ_DIAGNOSTIC_MODE },
	{ "IO-READY-ALWAYS", CM2_SEQ_MARKS_IO_READY_ALWAYS },
};

static void
check_bits(test_context_t *context, const cm2_bundle_member_t *member,
    const bit_constant_t *bits, size_t nbits)
{
	if (!TEST_REQUIRE(context, member->nbits == nbits &&
	    member->bits != NULL, "%s names %u bits, expected %zu",
	    member->name, (unsigned int)member->nbits, nbits))
		return;
	for (size_t k = 0; k < nbits; k++) {
		TEST_CHECK(context, strcmp(member->bits[k], bits[k].name) == 0,
		    "%s bit %zu is %s, expected %s", member->name, k,
		    member->bits[k], bits[k].name);
		TEST_CHECK(context, bits[k].value == UINT32_C(1) << k,
		    "%s constant for %s is 0x%x", member->name, bits[k].name,
		    (unsigned int)bits[k].value);
	}
}

/*
 * cm2_bundle_members[] lists the members above with their parts and
 * widths; each member's type is the width's class; the three
 * recorder members name their bits and lie outside the cycle fields.
 */
static void
test_member_metadata(test_context_t *context)
{
	TEST_CHECK(context, cm2_bundle_member_count ==
	    CM2_NITEMS(expected_members) &&
	    CM2_BUNDLE_MEMBER_COUNT == CM2_NITEMS(expected_members),
	    "%zu members, expected %zu", cm2_bundle_member_count,
	    CM2_NITEMS(expected_members));
	for (size_t m = 0; m < CM2_NITEMS(expected_members) &&
	    m < cm2_bundle_member_count; m++) {
		const cm2_bundle_member_t *member = &cm2_bundle_members[m];
		const microword_form_member_t *form_member =
		    &microword_form_members[m];
		size_t size = member->width == 1 ? sizeof(bool) :
		    member->width <= 8 ? 1 : member->width <= 16 ? 2 : 4;

		TEST_CHECK(context, strcmp(member->name,
		    expected_members[m].name) == 0 &&
		    member->part == expected_members[m].part &&
		    member->width == expected_members[m].width,
		    "member %zu is %s, part %d, %u bits", m, member->name,
		    (int)member->part, (unsigned int)member->width);
		TEST_CHECK(context, form_member->size == size, "member %s "
		    "has %zu bytes, expected %zu", member->name,
		    form_member->size, size);
		TEST_CHECK(context, form_member->in_timing ==
		    (member->part == CM2_BUNDLE_PART_TIMING), "member %s is "
		    "in the wrong record", member->name);
		if (member->part == CM2_BUNDLE_PART_CYCLE)
			TEST_CHECK(context, form_member->offset +
			    form_member->size <= sizeof(cm2_cycle_fields_t),
			    "cycle member %s lies outside the cycle fields",
			    member->name);
		if (member->part == CM2_BUNDLE_PART_RECORDER)
			TEST_CHECK(context, form_member->offset >=
			    offsetof(cm2_section_record_t, fields) +
			    sizeof(cm2_cycle_fields_t), "recorder member %s "
			    "lies inside the cycle fields", member->name);
		if (strcmp(member->name, "provenance") == 0)
			check_bits(context, member, provenance_bits,
			    CM2_NITEMS(provenance_bits));
		else if (strcmp(member->name, "inferred") == 0)
			check_bits(context, member, inferred_bits,
			    CM2_NITEMS(inferred_bits));
		else if (strcmp(member->name, "seq_marks") == 0)
			check_bits(context, member, seq_marks_bits,
			    CM2_NITEMS(seq_marks_bits));
		else
			TEST_CHECK(context, member->nbits == 0 &&
			    member->bits == NULL, "%s names bits",
			    member->name);
	}
}

/*
 * The inference registry entries the marks carry: every bit of inferred,
 * by its own name, an entry design-microword.md owns; every bit of
 * seq_marks, by its own name, an entry of whichever design owns it; and
 * the provenance bits, by the reading each value rests on, an entry of
 * the design named beside it. Every entry design-microword.md owns has a
 * mark.
 */
static const struct provenance_entry {
	const char	*bit;
	const char	*inference;
	const char	*owner;
} provenance_entries[] = {
	{ "MADDR", "maddr-same-word", "design-microword.md" },
	{ "CHIP-SELECT", "chip-select-same-word", "design-microword.md" },
	{ "ODD", "odd-before-change", "design-microword.md" },
	{ "ALU-BYTE", "alu-byte-every-format", "design-microword.md" },
	{ "IO-SELECT", "io-select-same-word", "design-framebuffer.md" },
};

#define OWNER			"design-microword.md"

/* "INSTR-ROUTE-ODD" as "instr-route-odd". */
static void
lowercase(const char *name, char *out, size_t size)
{
	size_t i;

	for (i = 0; name[i] != '\0' && i + 1 < size; i++)
		out[i] = (name[i] >= 'A' && name[i] <= 'Z') ?
		    (char)(name[i] - 'A' + 'a') : name[i];
	out[i] = '\0';
}

/* The registry entry of a mark, or CM2_INFERENCE_NONE, failing. */
static cm2_inference_t
registered_inference(test_context_t *context, const char *name)
{
	cm2_inference_t inference = cm2_inference_by_name(name, strlen(name));

	TEST_CHECK(context, inference != CM2_INFERENCE_NONE,
	    "no registry entry %s", name);
	return (inference);
}

static cm2_inference_t
owned_inference(test_context_t *context, const char *name)
{
	cm2_inference_t inference = registered_inference(context, name);

	if (inference == CM2_INFERENCE_NONE)
		return (CM2_INFERENCE_NONE);
	TEST_CHECK(context, strncmp(cm2_inference_info(inference)->owner,
	    OWNER, strlen(OWNER)) == 0, "%s is owned by %s", name,
	    cm2_inference_info(inference)->owner);
	return (inference);
}

static const cm2_bundle_member_t *
member_named(const char *name)
{
	for (size_t m = 0; m < cm2_bundle_member_count; m++) {
		if (strcmp(cm2_bundle_members[m].name, name) == 0)
			return (&cm2_bundle_members[m]);
	}
	return (NULL);
}

static void
test_inference_marks(test_context_t *context)
{
	bool marked[CM2_INFERENCE_COUNT] = { false };
	const cm2_bundle_member_t *inferred = member_named("inferred");
	const cm2_bundle_member_t *seq_marks = member_named("seq_marks");
	const cm2_bundle_member_t *provenance = member_named("provenance");
	char name[64];

	if (!TEST_REQUIRE(context, inferred != NULL && seq_marks != NULL &&
	    provenance != NULL, "no inferred, seq_marks or provenance member"))
		return;

	for (uint8_t k = 0; k < inferred->nbits; k++) {
		lowercase(inferred->bits[k], name, sizeof(name));
		marked[owned_inference(context, name)] = true;
	}
	for (uint8_t k = 0; k < seq_marks->nbits; k++) {
		lowercase(seq_marks->bits[k], name, sizeof(name));
		marked[registered_inference(context, name)] = true;
	}
	for (uint8_t k = 0; k < provenance->nbits; k++) {
		bool found = false;

		for (size_t e = 0; e < CM2_NITEMS(provenance_entries); e++) {
			const struct provenance_entry *entry =
			    &provenance_entries[e];
			cm2_inference_t inference;

			if (strcmp(provenance->bits[k], entry->bit) != 0)
				continue;
			inference = registered_inference(context,
			    entry->inference);
			TEST_CHECK(context, inference == CM2_INFERENCE_NONE ||
			    strncmp(cm2_inference_info(inference)->owner,
			    entry->owner, strlen(entry->owner)) == 0,
			    "%s is owned by %s", entry->inference,
			    cm2_inference_info(inference)->owner);
			marked[inference] = true;
			found = true;
		}
		TEST_CHECK(context, found, "provenance bit %s carries no "
		    "inference", provenance->bits[k]);
	}

	for (int id = CM2_INFERENCE_NONE + 1; id < CM2_INFERENCE_COUNT; id++) {
		const cm2_inference_info_t *info =
		    cm2_inference_info((cm2_inference_t)id);

		if (strncmp(info->owner, OWNER, strlen(OWNER)) != 0)
			continue;
		TEST_CHECK(context, marked[id], "%s has no mark", info->name);
	}
}

static const test_case_t cases[] = {
	TEST_CASE(test_instr_merge),
	TEST_CASE(test_instr_walking_bits),
	TEST_CASE(test_route_bit_15),
	TEST_CASE(test_fp_instr),
	TEST_CASE(test_fp_strobes),
	TEST_CASE(test_provenance),
	TEST_CASE(test_bound_error_mark),
	TEST_CASE(test_static_fparg_mark),
	TEST_CASE(test_sequencer_marks),
	TEST_CASE(test_form_assigns_every_member),
	TEST_CASE(test_zero_word_is_idle),
	TEST_CASE(test_sections_are_independent),
	TEST_CASE(test_worked_examples),
	TEST_CASE(test_canonical_values),
	TEST_CASE(test_declared_sources),
	TEST_CASE(test_view_reads),
	TEST_CASE(test_cycle_fields_equal),
	TEST_CASE(test_record_equal),
	TEST_CASE(test_member_metadata),
	TEST_CASE(test_inference_marks),
};

int
main(void)
{
	return (test_main("microword_form", cases, CM2_NITEMS(cases)));
}

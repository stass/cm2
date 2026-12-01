/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The bundle fields the array side consumes, each with its width, the
 * part that owns it and the value under which it acts on nothing. Fields
 * the sequencer or the cost model consume are not here. Encoded fields
 * list only the codes the array side acts on; their other codes belong to
 * the sequencer.
 *
 * The unmodeled-part rule reads the owners: a record that uses a field of
 * a part that is present but unmodeled stops, and one that uses a field of
 * an absent part acts on nothing.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <cm2/bundle.h>

#include "array/array_tables.h"
#include "core/internal.h"

#define OWNER_CHIPS	{ BUNDLE_OWNER_CHIPS, CM2_ARRAY_PART_COUNT }
#define OWNER_MEMORY	{ BUNDLE_OWNER_MEMORY, CM2_ARRAY_PART_COUNT }
#define OWNER_LIGHTS	{ BUNDLE_OWNER_LIGHTS, CM2_ARRAY_PART_COUNT }
#define OWNER_PART(p)	{ BUNDLE_OWNER_PART, (p) }

/*
 * ENC-FLD-A code 14 forces an instruction-parity error, code 2 latches the
 * front-panel lights (companion 3.9).
 */
static const bundle_code_t enc_a_codes[] = {
	{ ENC_A_LATCH_LED, "latch-led", OWNER_LIGHTS },
	{ ENC_A_CM_PARITY_ERROR, "cm-parity-error", OWNER_CHIPS },
};

/*
 * ENC-FLD-B code 2 forces a parity error on the processor boards' buffers
 * and code 5 selects the direct CM read/write path (companion 3.9).
 */
static const bundle_code_t enc_b_codes[] = {
	{ ENC_B_MATRIX_PARITY_ERROR, "matrix-parity-error",
	    OWNER_PART(CM2_ARRAY_PART_MATRIX_BOARD) },
	{ ENC_B_CM_RW, "cm-rw", OWNER_PART(CM2_ARRAY_PART_DIRECT_PATH) },
};

const bundle_field_t bundle_fields[BUNDLE_FIELD_COUNT] = {
	/*
	 * CM-OP-SF [BETA p. 7; companion 3.11]. The router's decode reads it
	 * for ROUTE and the RUG (design-router.md 6.4).
	 */
	[BUNDLE_FIELD_CM_OP] = {
		.member = "cm_op",
		.name = "CM-OP-SF", .program_name = NULL, .width = 3,
		.owner = OWNER_CHIPS, .zero_is_idle = true,
		.also_read_by = 1U << CM2_ARRAY_PART_ROUTER,
	},
	/*
	 * INSTR<15:0> after the ARG-INSTR merge [BETA p. 7; companion 3.11].
	 * SPRINT may take its controls from the same bits (research survey
	 * 19, finding 2); the router reads ROUTE's fields and the RUG's
	 * operation and register from them (design-router.md 6.4); the I/O
	 * system takes a register write's value from them.
	 */
	[BUNDLE_FIELD_INSTR] = {
		.member = "instr",
		.name = "INSTR", .program_name = NULL, .width = 16,
		.owner = OWNER_CHIPS,
		.also_read_by = 1U << CM2_ARRAY_PART_SPRINT |
		    1U << CM2_ARRAY_PART_ROUTER | 1U << CM2_ARRAY_PART_IO,
	},
	/*
	 * The twenty MADDR lines in effect for this bundle's nanoinstruction
	 * (companion 2.5), carrying the address as the memory-size code
	 * placed it (manual 5.3); in an I/O register command they name the
	 * register (companion 2.8).
	 */
	[BUNDLE_FIELD_MADDR] = {
		.member = "maddr",
		.name = "MADDR", .program_name = "addr", .width = 20,
		.owner = OWNER_MEMORY,
		.also_read_by = 1U << CM2_ARRAY_PART_IO,
	},
	/* WE-CNTL makes WE HI and WE LO with the odd flip-flop (3.11). */
	[BUNDLE_FIELD_WE_CNTL] = {
		.member = "we_cntl",
		.name = "WE-CNTL", .program_name = "we-cntl", .width = 2,
		.owner = OWNER_MEMORY, .zero_is_idle = true,
	},
	[BUNDLE_FIELD_ODD] = {
		.member = "odd",
		.name = "ODD", .program_name = "odd", .width = 1,
		.owner = OWNER_MEMORY,
	},
	/*
	 * The chip-select register [SEQSCH sheets 33, 36; manual 5.8]: the
	 * chips' selection input with bit 12 clear, the matrix board's with
	 * it set; only the selection reads it.
	 */
	[BUNDLE_FIELD_CHIP_SELECT] = {
		.member = "chip_select",
		.name = "CHIP-SEL", .program_name = "chip-select", .width = 13,
		.owner = OWNER_CHIPS,
		.also_read_by = 1U << CM2_ARRAY_PART_MATRIX_BOARD,
	},
	[BUNDLE_FIELD_ENC_A] = {
		.member = "enc_a",
		.name = "ENC-FLD-A", .program_name = "enc", .width = 4,
		.owner = OWNER_CHIPS, .codes = enc_a_codes,
		.code_count = CM2_NITEMS(enc_a_codes),
	},
	[BUNDLE_FIELD_ENC_B] = {
		.member = "enc_b",
		.name = "ENC-FLD-B", .program_name = "enc", .width = 3,
		.owner = OWNER_CHIPS, .codes = enc_b_codes,
		.code_count = CM2_NITEMS(enc_b_codes),
	},
	/*
	 * CUBE-CNTL-SF drives the chips' SENDR and LATCHR pins (3.11); the
	 * chips decode it, and the cube-wire part reads no field
	 * (design-array.md 6.9).
	 */
	[BUNDLE_FIELD_CUBE_CNTL] = {
		.member = "cube_cntl",
		.name = "CUBE-CNTL-SF", .program_name = "cube-cntl", .width = 3,
		.owner = OWNER_CHIPS,
		.zero_is_idle = true,
	},
	[BUNDLE_FIELD_IO_CNTL] = {
		.member = "io_cntl",
		.name = "IO-CNTL-SF", .program_name = "io-cntl", .width = 3,
		.owner = OWNER_PART(CM2_ARRAY_PART_IO),
		.zero_is_idle = true,
	},
	/*
	 * The I/O select register's bits 9:0 [SEQSCH sheet 33]: a backplane
	 * mask and an I/O board number, which the I/O system alone reads, in
	 * a cycle whose IO-CNTL acts. The register keeps its value after an
	 * access, so the select is an operand: with IO-CNTL 0 it acts on
	 * nothing, and it never makes the I/O system an owner of the cycle.
	 */
	[BUNDLE_FIELD_IO_SELECT] = {
		.member = "io_select",
		.name = "IO-SELECT", .program_name = "io-select", .width = 10,
		.owner = OWNER_PART(CM2_ARRAY_PART_IO),
		.operand = true,
	},
	[BUNDLE_FIELD_SPRINT_OP] = {
		.member = "sprint_op",
		.name = "SPRINT-OP-SF", .program_name = "sprint-op", .width = 3,
		.owner = OWNER_PART(CM2_ARRAY_PART_SPRINT),
		.zero_is_idle = true,
	},
	/*
	 * The FPU's instruction and strobes: LD STAT, and STALL carried
	 * negated, so that 0 is idle (companion 2.12). SPRINT owns them: the
	 * part models each node's FPU, and with fpu none they act on nothing
	 * (design-sprint-fpu.md 7.3).
	 */
	[BUNDLE_FIELD_FP_INSTR] = {
		.member = "fp_instr",
		.name = "FP-INSTR", .program_name = "fp-instr", .width = 24,
		.owner = OWNER_PART(CM2_ARRAY_PART_SPRINT),
		.zero_is_idle = true,
	},
	[BUNDLE_FIELD_FP_LD_STAT] = {
		.member = "fp_ld_stat",
		.name = "FP-LD-STAT", .program_name = "fp-ld-stat", .width = 1,
		.owner = OWNER_PART(CM2_ARRAY_PART_SPRINT),
		.zero_is_idle = true,
	},
	[BUNDLE_FIELD_FP_DYNAMIC] = {
		.member = "fp_dynamic",
		.name = "FP-DYNAMIC", .program_name = "fp-dynamic", .width = 1,
		.owner = OWNER_PART(CM2_ARRAY_PART_SPRINT),
		.zero_is_idle = true,
	},
};

static void	check_field(bundle_field_id_t id);

uint32_t
bundle_field_get(const cm2_section_record_t *record, bundle_field_id_t id)
{
	const cm2_cycle_fields_t *fields = &record->fields;

	check_field(id);
	switch (id) {
	case BUNDLE_FIELD_CM_OP:
		return (fields->cm_op);
	case BUNDLE_FIELD_INSTR:
		return (fields->instr);
	case BUNDLE_FIELD_MADDR:
		return (fields->maddr);
	case BUNDLE_FIELD_WE_CNTL:
		return (fields->we_cntl);
	case BUNDLE_FIELD_ODD:
		return (fields->odd ? 1 : 0);
	case BUNDLE_FIELD_CHIP_SELECT:
		return (record->chip_select);
	case BUNDLE_FIELD_ENC_A:
		return (fields->enc_a);
	case BUNDLE_FIELD_ENC_B:
		return (fields->enc_b);
	case BUNDLE_FIELD_CUBE_CNTL:
		return (fields->cube_cntl);
	case BUNDLE_FIELD_IO_CNTL:
		return (fields->io_cntl);
	case BUNDLE_FIELD_IO_SELECT:
		return (fields->io_select);
	case BUNDLE_FIELD_SPRINT_OP:
		return (fields->sprint_op);
	case BUNDLE_FIELD_FP_INSTR:
		return (fields->fp_instr);
	case BUNDLE_FIELD_FP_LD_STAT:
		return (fields->fp_ld_stat ? 1 : 0);
	case BUNDLE_FIELD_FP_DYNAMIC:
		return (fields->fp_dynamic ? 1 : 0);
	case BUNDLE_FIELD_COUNT:
		break;
	}
	cm2_fatal("bundle field %d has no member", (int)id);
}

/* value must fit the field's width; callers check it first. */
void
bundle_field_set(cm2_section_record_t *record, bundle_field_id_t id,
    uint32_t value)
{
	cm2_cycle_fields_t *fields = &record->fields;

	check_field(id);
	if (bundle_fields[id].width < 32 &&
	    value >> bundle_fields[id].width != 0)
		cm2_fatal("bundle field %s: value %u is too wide",
		    bundle_fields[id].name, value);
	switch (id) {
	case BUNDLE_FIELD_CM_OP:
		fields->cm_op = (uint8_t)value;
		return;
	case BUNDLE_FIELD_INSTR:
		fields->instr = (uint16_t)value;
		return;
	case BUNDLE_FIELD_MADDR:
		fields->maddr = value;
		return;
	case BUNDLE_FIELD_WE_CNTL:
		fields->we_cntl = (uint8_t)value;
		return;
	case BUNDLE_FIELD_ODD:
		fields->odd = value != 0;
		return;
	case BUNDLE_FIELD_CHIP_SELECT:
		record->chip_select = (uint16_t)value;
		return;
	case BUNDLE_FIELD_ENC_A:
		fields->enc_a = (uint8_t)value;
		return;
	case BUNDLE_FIELD_ENC_B:
		fields->enc_b = (uint8_t)value;
		return;
	case BUNDLE_FIELD_CUBE_CNTL:
		fields->cube_cntl = (uint8_t)value;
		return;
	case BUNDLE_FIELD_IO_CNTL:
		fields->io_cntl = (uint8_t)value;
		return;
	case BUNDLE_FIELD_IO_SELECT:
		fields->io_select = (uint16_t)value;
		return;
	case BUNDLE_FIELD_SPRINT_OP:
		fields->sprint_op = (uint8_t)value;
		return;
	case BUNDLE_FIELD_FP_INSTR:
		fields->fp_instr = value;
		return;
	case BUNDLE_FIELD_FP_LD_STAT:
		fields->fp_ld_stat = value != 0;
		return;
	case BUNDLE_FIELD_FP_DYNAMIC:
		fields->fp_dynamic = value != 0;
		return;
	case BUNDLE_FIELD_COUNT:
		break;
	}
	cm2_fatal("bundle field %d has no member", (int)id);
}

/*
 * The owners a record's cycle fields act on, in one pass over the field
 * table: an operand field acts through no value; another field without
 * codes acts through any value but 0 when its 0 is idle, and through
 * every value otherwise; an encoded field acts through
 * the code it holds when the table lists it, its other codes being the
 * sequencer's. Chip select is the selection's, never the cycle's.
 */
array_field_owners_t
bundle_fields_owners(const cm2_cycle_fields_t *fields)
{
	cm2_section_record_t record = { .fields = *fields, .chip_select = 0 };
	array_field_owners_t owners = { .parts = 0, .others = false };

	for (int id = 0; id < BUNDLE_FIELD_COUNT; id++) {
		const bundle_field_t *field = &bundle_fields[id];
		const bundle_owner_t *owner = NULL;
		uint32_t value;

		if (id == BUNDLE_FIELD_CHIP_SELECT || field->operand)
			continue;
		value = bundle_field_get(&record, (bundle_field_id_t)id);
		if (field->code_count != 0) {
			for (size_t c = 0; c < field->code_count; c++) {
				if (field->codes[c].code == value)
					owner = &field->codes[c].owner;
			}
		} else if (!field->zero_is_idle || value != 0) {
			owner = &field->owner;
		}
		if (owner == NULL)
			continue;

		switch (owner->kind) {
		case BUNDLE_OWNER_CHIPS:
		case BUNDLE_OWNER_MEMORY:
			break;
		case BUNDLE_OWNER_PART:
			owners.parts |= UINT32_C(1) << owner->part;
			break;
		case BUNDLE_OWNER_LIGHTS:
		case BUNDLE_OWNER_SEQUENCER:
			owners.others = true;
			break;
		}
	}
	return (owners);
}

bool
bundle_field_lists_part(bundle_field_id_t id, cm2_array_part_t part)
{
	const bundle_field_t *field;

	check_field(id);
	field = &bundle_fields[id];
	if (field->owner.kind == BUNDLE_OWNER_PART && field->owner.part == part)
		return (true);
	if ((field->also_read_by >> part & 1) != 0)
		return (true);
	for (size_t c = 0; c < field->code_count; c++) {
		if (field->codes[c].owner.kind == BUNDLE_OWNER_PART &&
		    field->codes[c].owner.part == part)
			return (true);
	}
	return (false);
}

/*
 * The record's inference masks, in the order of their member lines, each
 * with the count of bits its member names from bit 0 (design-microword.md
 * 5.5): the provenance of four values, three inferences formation finds
 * in the word, and the readings the sequencer's execution of the word
 * rests on.
 */
const bundle_recorder_t bundle_recorders[BUNDLE_RECORDER_COUNT] = {
	[BUNDLE_RECORDER_PROVENANCE] = { "provenance", CM2_PROVENANCE_NBITS,
	    false },
	[BUNDLE_RECORDER_INFERRED] = { "inferred", CM2_INFERRED_NBITS, true },
	[BUNDLE_RECORDER_SEQ_MARKS] = { "seq_marks", CM2_SEQ_MARKS_NBITS,
	    true },
};

static void	check_recorder(bundle_recorder_id_t id);

uint32_t
bundle_recorder_get(const cm2_section_record_t *record,
    bundle_recorder_id_t id)
{
	check_recorder(id);
	switch (id) {
	case BUNDLE_RECORDER_PROVENANCE:
		return (record->provenance);
	case BUNDLE_RECORDER_INFERRED:
		return (record->inferred);
	case BUNDLE_RECORDER_SEQ_MARKS:
		return (record->seq_marks);
	case BUNDLE_RECORDER_COUNT:
		break;
	}
	cm2_fatal("bundle recorder %d has no member", (int)id);
}

void
bundle_recorder_set(cm2_section_record_t *record, bundle_recorder_id_t id,
    uint32_t value)
{
	check_recorder(id);
	if ((uint64_t)value >> bundle_recorders[id].nbits != 0)
		cm2_fatal("bundle recorder %s: 0x%x sets an unnamed bit",
		    bundle_recorders[id].member, value);
	switch (id) {
	case BUNDLE_RECORDER_PROVENANCE:
		record->provenance = (uint8_t)value;
		return;
	case BUNDLE_RECORDER_INFERRED:
		record->inferred = (uint8_t)value;
		return;
	case BUNDLE_RECORDER_SEQ_MARKS:
		record->seq_marks = value;
		return;
	case BUNDLE_RECORDER_COUNT:
		break;
	}
	cm2_fatal("bundle recorder %d has no member", (int)id);
}

const cm2_bundle_member_t *
bundle_recorder_member(bundle_recorder_id_t id)
{
	check_recorder(id);
	for (size_t m = 0; m < cm2_bundle_member_count; m++) {
		if (strcmp(cm2_bundle_members[m].name,
		    bundle_recorders[id].member) == 0)
			return (&cm2_bundle_members[m]);
	}
	return (NULL);
}

/*
 * Every field within its width, and every inference mask within the bits
 * its member names: a mask bit without a name marks no inference, so the
 * array could not record it.
 */
bool
cm2_section_record_canonical(const cm2_section_record_t *record)
{
	for (int id = 0; id < BUNDLE_FIELD_COUNT; id++) {
		uint8_t width = bundle_fields[id].width;
		uint32_t value = bundle_field_get(record,
		    (bundle_field_id_t)id);

		if (width < 32 && value >> width != 0)
			return (false);
	}
	/* Read directly: the check runs on every issued record. */
	return ((uint64_t)record->provenance >>
	    bundle_recorders[BUNDLE_RECORDER_PROVENANCE].nbits == 0 &&
	    (uint64_t)record->inferred >>
	    bundle_recorders[BUNDLE_RECORDER_INFERRED].nbits == 0 &&
	    (uint64_t)record->seq_marks >>
	    bundle_recorders[BUNDLE_RECORDER_SEQ_MARKS].nbits == 0);
}

bool
cm2_bundle_groups_canonical(const cm2_bundle_t *bundle)
{
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++) {
		uint8_t group = bundle->group[s];

		if ((bundle->clocked >> s & 1) == 0) {
			if (group != 0)
				return (false);
			continue;
		}
		if (group > s || (bundle->clocked >> group & 1) == 0 ||
		    bundle->group[group] != group)
			return (false);
	}
	return (true);
}

void
cm2_bundle_set_one_group(cm2_bundle_t *bundle)
{
	uint8_t lowest = 0;

	while (lowest < CM2_ARRAY_MAX_SECTIONS &&
	    (bundle->clocked >> lowest & 1) == 0)
		lowest++;
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
		bundle->group[s] = (bundle->clocked >> s & 1) != 0 ? lowest : 0;
}

/* Field identifiers come from cm2 code, never from input. */
static void
check_field(bundle_field_id_t id)
{
	if ((int)id < 0 || id >= BUNDLE_FIELD_COUNT)
		cm2_fatal("bundle field %d out of range", (int)id);
}

static void
check_recorder(bundle_recorder_id_t id)
{
	if ((int)id < 0 || id >= BUNDLE_RECORDER_COUNT)
		cm2_fatal("bundle recorder %d out of range", (int)id);
}

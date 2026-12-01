/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The array side's fixed tables: the INSTR layout of every opcode, the
 * decode tables and the stop reasons, the check-bit code and the flipper,
 * and the bundle fields and inference masks against the field table.
 * Each table is checked against facts derived here independently or
 * against the historical values it reproduces, cited at each case.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include <cm2/bundle.h>
#include <cm2/inference.h>

#include "array/array_impl.h"
#include "array/array_tables.h"

#include "harness.h"

static unsigned int
ones(uint32_t value)
{
	unsigned int count = 0;

	for (; value != 0; value &= value - 1)
		count++;
	return (count);
}

/*
 * For each opcode the INSTR fields, the must-be-zero bits and the
 * don't-care bits are disjoint and together cover bits 15:0 [BETA p. 7].
 */
static void
test_instr_partition(test_context_t *context)
{
	for (int op = 0; op < ARRAY_OP_COUNT; op++) {
		uint32_t covered = instr_mbz_mask[op];
		bool disjoint =
		    (instr_mbz_mask[op] & instr_dont_care_mask[op]) == 0;

		covered |= instr_dont_care_mask[op];
		for (int id = 0; id < INSTR_FIELD_COUNT; id++) {
			uint16_t mask;

			if ((int)instr_fields[id].op != op)
				continue;
			mask = instr_field_mask((instr_field_id_t)id);
			if ((covered & mask) != 0)
				disjoint = false;
			covered |= mask;
		}
		TEST_CHECK(context, disjoint, "opcode %d: fields, must-be-zero "
		    "and don't-care bits overlap", op);
		TEST_CHECK(context, covered == 0xffff, "opcode %d covers "
		    "0x%04x, not every INSTR bit", op, covered);
		TEST_CHECK(context, instr_read_bits((array_op_t)op) ==
		    (uint16_t)(covered & ~(uint32_t)instr_dont_care_mask[op]),
		    "opcode %d: the bits read are not its fields and its "
		    "must-be-zero bits", op);
	}
}

/* Every value of every field is put and read back unchanged. */
static void
test_instr_round_trip(test_context_t *context)
{
	for (int id = 0; id < INSTR_FIELD_COUNT; id++) {
		const instr_field_t *field = &instr_fields[id];
		uint16_t others = (uint16_t)~instr_field_mask(
		    (instr_field_id_t)id);
		instr_field_id_t found;

		for (uint32_t value = 0; value < (1U << field->width);
		    value++) {
			uint16_t word = instr_put(0xffff,
			    (instr_field_id_t)id, (uint16_t)value);

			TEST_CHECK(context, instr_get(word,
			    (instr_field_id_t)id) == value &&
			    (word & others) == others,
			    "%s: value %u does not round-trip", field->name,
			    value);
		}
		TEST_CHECK(context, instr_field_find(field->op, field->name,
		    strlen(field->name), &found) && found ==
		    (instr_field_id_t)id, "%s not found by name",
		    field->name);
	}
}

/*
 * Every entry of every decode table is an action with a name, a part when
 * it uses one, and consistent declarations: a decode-time stop among its
 * stops, buses among the six, no drive both declared always and maybe.
 */
static void
check_action(test_context_t *context, const char *table, size_t index,
    const array_action_t *action)
{
	const uint8_t all_buses = (1U << ARRAY_BUS_COUNT) - 1;

	TEST_CHECK(context, action->name != NULL && action->name[0] != '\0',
	    "%s[%zu] has no name", table, index);
	if (action->name == NULL)
		return;
	TEST_CHECK(context, action->use == ARRAY_PART_USE_NONE ||
	    (int)action->part < CM2_ARRAY_PART_COUNT,
	    "%s %s uses no valid part", table, action->name);
	TEST_CHECK(context, action->decode_stop == ARRAY_STOP_NONE ||
	    (action->stops & ARRAY_STOP_BIT(action->decode_stop)) != 0,
	    "%s %s: its decode-time stop is not among its stops", table,
	    action->name);
	TEST_CHECK(context, (action->stops & ARRAY_STOP_BIT(ARRAY_STOP_NONE))
	    == 0 && action->stops >> ARRAY_STOP_REASON_COUNT == 0,
	    "%s %s declares a stop reason out of range", table, action->name);
	TEST_CHECK(context, ((action->drives | action->may_drive) &
	    ~all_buses) == 0, "%s %s drives a bus outside the six", table,
	    action->name);
	TEST_CHECK(context, (action->drives & action->may_drive) == 0,
	    "%s %s declares a bus both always and maybe driven", table,
	    action->name);
	TEST_CHECK(context, action->errors >> ARRAY_ERROR_CODE_COUNT == 0,
	    "%s %s declares an error code out of range", table, action->name);
	TEST_CHECK(context, action->writes >> CM2_ARRAY_WRITTEN_COUNT == 0 &&
	    action->reads >> CM2_ARRAY_WRITTEN_COUNT == 0,
	    "%s %s names an item out of range", table, action->name);
}

static void
test_decode_tables(test_context_t *context)
{
	size_t entries = 0;

	TEST_CHECK(context, array_decode_table_count >= ARRAY_TABLE_COUNT,
	    "only %zu decode tables", array_decode_table_count);
	for (size_t t = 0; t < array_decode_table_count; t++) {
		const array_decode_table_t *table = &array_decode_tables[t];

		TEST_CHECK(context, table->name != NULL && table->count > 0,
		    "decode table %zu is unnamed or empty", t);
		for (size_t i = 0; i < table->count; i++)
			check_action(context, table->name, i,
			    &table->entries[i]);
		entries += table->count;
	}
	TEST_CHECK(context, entries > 0, "no decode table entries");
}

/*
 * No entry of the select table reads or writes memory. A section's
 * select entry follows its own chip select, while what a cycle does to
 * memory must follow from the cycle fields alone, which every section
 * that shares the cycle has in common: a READ declares the selected
 * chip's memory read in its opcode entry, in every section [BETA pp. 8,
 * 21, 29]. For the same reason no select entry reads the instruction bus
 * or INSTR: the bus-read rule runs on the cycle, and every section of it
 * samples its bus alike.
 */
static void
test_select_table_memory(test_context_t *context)
{
	const uint64_t memory = ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_MEMORY);
	const array_decode_table_t *select = NULL;

	for (size_t t = 0; t < array_decode_table_count; t++) {
		if (strcmp(array_decode_tables[t].name, "select") == 0)
			select = &array_decode_tables[t];
	}
	if (!TEST_REQUIRE(context, select != NULL, "no select table"))
		return;
	for (size_t i = 0; i < select->count; i++) {
		const array_action_t *entry = &select->entries[i];

		TEST_CHECK(context, (entry->reads & memory) == 0 &&
		    (entry->writes & memory) == 0 &&
		    (entry->errors & ARRAY_ERROR_MEMORY_CHECKS) == 0,
		    "select entry %s reads or writes memory", entry->name);
		TEST_CHECK(context, !entry->reads_bus && !entry->reads_instr,
		    "select entry %s reads the bus or INSTR", entry->name);
	}
}

/* Every stop reason has a unique name, a description and a source. */
static void
test_stop_reasons(test_context_t *context)
{
	for (int r = ARRAY_STOP_NONE + 1; r < ARRAY_STOP_REASON_COUNT; r++) {
		const array_stop_reason_info_t *info = &array_stop_reasons[r];

		TEST_CHECK(context, info->name != NULL &&
		    info->description != NULL && info->source != NULL &&
		    info->name[0] != '\0' && info->source[0] != '\0',
		    "stop reason %d is not filled in", r);
		if (info->name == NULL)
			continue;
		for (int other = ARRAY_STOP_NONE + 1; other < r; other++)
			TEST_CHECK(context, array_stop_reasons[other].name ==
			    NULL || strcmp(info->name,
			    array_stop_reasons[other].name) != 0,
			    "stop reasons %d and %d share a name", other, r);
	}
}

/*
 * Every stop reason keeps the value design-array.md 9.2 gives it, with its
 * name, because a machine's stop code and so every recording carry the
 * value: a renumbering, a reused value or a renamed reason fails here.
 * The values are written as literals, not derived from the list. The
 * count pins the list's length, so a reason added without a row here
 * fails too.
 */
static void
test_stop_reason_values(test_context_t *context)
{
	static const struct {
		array_stop_reason_t	 reason;
		uint32_t		 value;
		const char		*name;
	} pinned[] = {
		{ ARRAY_STOP_PART_UNMODELED, 1, "part-unmodeled" },
		{ ARRAY_STOP_RESERVED_FLAG, 2, "reserved-flag" },
		{ ARRAY_STOP_RESERVED_RUG_OP, 3, "reserved-rug-op" },
		{ ARRAY_STOP_UNKNOWN_RUG_READ, 4, "unknown-rug-read" },
		{ ARRAY_STOP_RESERVED_WRITE_ENABLE, 5,
		    "reserved-write-enable" },
		{ ARRAY_STOP_FLOATING_WRITE, 6, "floating-write" },
		{ ARRAY_STOP_BUS_CONFLICT, 7, "bus-conflict" },
		{ ARRAY_STOP_PIN_TEST, 8, "pin-test" },
		{ ARRAY_STOP_RESERVED_CUBE_SELECT, 9, "reserved-cube-select" },
		{ ARRAY_STOP_ECC5_LATCH, 10, "ecc5-latch" },
		{ ARRAY_STOP_LATCHR_CONFLICT, 11, "latchr-conflict" },
		{ ARRAY_STOP_STRICT_INFERENCE, 12, "strict-inference" },
		{ ARRAY_STOP_CUBE_WIRE_CONFLICT, 13, "cube-wire-conflict" },
		{ ARRAY_STOP_BUS_READ_CONFLICT, 14, "bus-read-conflict" },
	};

	TEST_CHECK(context, ARRAY_STOP_NONE == 0, "ARRAY_STOP_NONE is %d, "
	    "expected 0", (int)ARRAY_STOP_NONE);
	TEST_CHECK(context, ARRAY_STOP_REASON_COUNT == CM2_NITEMS(pinned) + 1,
	    "%d stop reasons with NONE, %zu pinned here",
	    ARRAY_STOP_REASON_COUNT, CM2_NITEMS(pinned));
	for (size_t i = 0; i < CM2_NITEMS(pinned); i++) {
		const char *name = array_stop_reasons[pinned[i].reason].name;

		TEST_CHECK(context, (uint32_t)pinned[i].reason ==
		    pinned[i].value, "%s has value %d, expected %u",
		    pinned[i].name, (int)pinned[i].reason, pinned[i].value);
		TEST_CHECK(context, name != NULL &&
		    strcmp(name, pinned[i].name) == 0, "value %u is named %s, "
		    "expected %s", pinned[i].value,
		    name != NULL ? name : "(none)", pinned[i].name);
	}
}

/* E(D) by its definition: row parities, rows 0-3 inverted [BETA p. 22]. */
static uint8_t
reference_check_bits(uint16_t data)
{
	static const uint16_t masks[6] = {
		0xb607, 0x6d38, 0xdbc0, 0x07b6, 0x386d, 0xc0db,
	};
	uint8_t check = 0;

	for (unsigned int k = 0; k < 6; k++) {
		unsigned int bit = ones(data & masks[k]) & 1;

		if (k < 4)
			bit ^= 1;
		check = (uint8_t)(check | bit << k);
	}
	return (check);
}

/* P(D): even parity on check pin 0, data pins 1-5 copied [BETA p. 21]. */
static uint8_t
reference_parity_bits(uint16_t data)
{
	return ((uint8_t)((data & 0x3e) | (ones(data) & 1)));
}

static void
test_ecc_code(test_context_t *context)
{
	static const uint16_t masks[6] = {
		0xb607, 0x6d38, 0xdbc0, 0x07b6, 0x386d, 0xc0db,
	};
	uint8_t columns[16];
	uint32_t both = 0, first_both = 0;

	for (unsigned int k = 0; k < 6; k++)
		TEST_CHECK(context, ecc_row_masks[k] == masks[k],
		    "row mask %u is 0x%04x", k, ecc_row_masks[k]);
	TEST_CHECK(context, ecc_check_bits(0) == 0x0f && ECC_ZERO_CHECK ==
	    0x0f, "E(0) is 0x%02x", ecc_check_bits(0));

	/* The 16 data columns are distinct and of weight 3. */
	for (unsigned int i = 0; i < 16; i++) {
		columns[i] = (uint8_t)(ecc_check_bits((uint16_t)(1U << i)) ^
		    ecc_check_bits(0));
		TEST_CHECK(context, ones(columns[i]) == 3,
		    "column %u has weight %u", i, ones(columns[i]));
		for (unsigned int j = 0; j < i; j++)
			TEST_CHECK(context, columns[i] != columns[j],
			    "columns %u and %u are equal", j, i);
	}

	for (uint32_t d = 0; d < 0x10000; d++) {
		uint16_t data = (uint16_t)d;

		if (ecc_check_bits(data) != reference_check_bits(data) ||
		    ecc_parity_check_bits(data) !=
		    reference_parity_bits(data)) {
			TEST_CHECK(context, false, "check bits of 0x%04x", d);
			break;
		}
		if (ecc_check_bits(data) == ecc_parity_check_bits(data)) {
			if (both == 0)
				first_both = d;
			both++;
		}
	}
	/* 1,024 words are valid in both modes, the first 205 [ecc.lisp]. */
	TEST_CHECK(context, both == 1024 && first_both == 205,
	    "%u words valid in both modes, the first %u", both, first_both);
	TEST_CHECK(context, ecc_mode_check_bits(205, true) ==
	    ecc_mode_check_bits(205, false), "205 differs between modes");
}

/*
 * The syndrome census: 1 clean, 16 data columns, 6 check bits, 31 even
 * and 10 odd uncorrectable [BETA pp. 21-22; ecc.lisp]. The table agrees
 * with the columns derived from the masks.
 */
static void
test_ecc_syndromes(test_context_t *context)
{
	unsigned int census[5] = { 0 };

	for (unsigned int s = 0; s < 64; s++) {
		const ecc_syndrome_t *entry = &ecc_syndromes[s];
		ecc_class_t expected = ECC_UNCORRECTABLE_ODD;
		unsigned int bit = 0;

		if (s == 0)
			expected = ECC_CLEAN;
		else if (ones(s) == 1)
			expected = ECC_CHECK_BIT;
		else if (ones(s) % 2 == 0)
			expected = ECC_UNCORRECTABLE_EVEN;
		for (unsigned int i = 0; i < 16; i++) {
			if ((ecc_check_bits((uint16_t)(1U << i)) ^
			    ecc_check_bits(0)) == s) {
				expected = ECC_DATA_BIT;
				bit = i;
			}
		}
		if (expected == ECC_CHECK_BIT)
			bit = (unsigned int)__builtin_ctz(s);
		TEST_CHECK(context, entry->class == expected &&
		    (expected != ECC_DATA_BIT && expected != ECC_CHECK_BIT ?
		    true : entry->bit == bit), "syndrome 0x%02x: class %d bit "
		    "%u, expected %d bit %u", s, entry->class, entry->bit,
		    expected, bit);
		census[entry->class]++;
	}
	TEST_CHECK(context, census[ECC_CLEAN] == 1 &&
	    census[ECC_DATA_BIT] == 16 && census[ECC_CHECK_BIT] == 6 &&
	    census[ECC_UNCORRECTABLE_EVEN] == 31 &&
	    census[ECC_UNCORRECTABLE_ODD] == 10,
	    "census %u %u %u %u %u", census[0], census[1], census[2],
	    census[3], census[4]);
}

/*
 * Word 73 (0x0049) has E = 0x38 and P = 0x09. Stored in parity mode it
 * reads clean in parity mode and, in ECC mode, as 72 with a corrected
 * error, the syndrome 0x31 being data bit 0's column [BETA pp. 21-22].
 */
static void
test_ecc_word_73(test_context_t *context)
{
	ecc_read_t parity_read, ecc_read;

	TEST_CHECK(context, ecc_check_bits(73) == 0x38 &&
	    ecc_parity_check_bits(73) == 0x09, "E(73) 0x%02x P(73) 0x%02x",
	    ecc_check_bits(73), ecc_parity_check_bits(73));
	parity_read = ecc_check_read(73, 0x09, true);
	TEST_CHECK(context, parity_read.data == 73 &&
	    parity_read.errors == 0, "parity-mode read of 73: 0x%04x "
	    "errors 0x%02x", parity_read.data, parity_read.errors);
	ecc_read = ecc_check_read(73, 0x09, false);
	TEST_CHECK(context, ecc_read.data == 72 && ecc_read.syndrome == 0x31 &&
	    ecc_read.errors == ARRAY_ERROR_BIT(ARRAY_ERROR_CORRECTED) &&
	    ecc_read.corrected, "ECC-mode read of 73: 0x%04x syndrome "
	    "0x%02x errors 0x%02x", ecc_read.data, ecc_read.syndrome,
	    ecc_read.errors);
}

/* Each class of the memory check, in both modes. */
static void
test_ecc_classes(test_context_t *context)
{
	const uint16_t data = 0x1234;
	uint8_t check = ecc_check_bits(data);
	ecc_read_t read;

	read = ecc_check_read(data, check, false);
	TEST_CHECK(context, read.data == data && read.errors == 0 &&
	    read.syndrome == 0, "a clean word raised 0x%02x", read.errors);

	for (unsigned int i = 0; i < 16; i++) {
		read = ecc_check_read((uint16_t)(data ^ (1U << i)), check,
		    false);
		TEST_CHECK(context, read.data == data && read.corrected &&
		    read.errors == ARRAY_ERROR_BIT(ARRAY_ERROR_CORRECTED),
		    "data bit %u was not corrected", i);
	}
	for (unsigned int k = 0; k < 6; k++) {
		read = ecc_check_read(data, (uint8_t)(check ^ (1U << k)),
		    false);
		TEST_CHECK(context, read.data == data && !read.corrected &&
		    read.errors == ARRAY_ERROR_BIT(ARRAY_ERROR_CORRECTED),
		    "check bit %u: errors 0x%02x", k, read.errors);
	}
	read = ecc_check_read((uint16_t)(data ^ 0x0003), check, false);
	TEST_CHECK(context, read.data == (data ^ 0x0003) &&
	    read.errors == ARRAY_ERROR_BIT(ARRAY_ERROR_UNCORRECTABLE) &&
	    !read.odd_uncorrectable, "a double error: errors 0x%02x",
	    read.errors);
	read = ecc_check_read(data, (uint8_t)(check ^ 0x07), false);
	TEST_CHECK(context, read.errors ==
	    ARRAY_ERROR_BIT(ARRAY_ERROR_UNCORRECTABLE) &&
	    read.odd_uncorrectable, "syndrome 0x07: errors 0x%02x",
	    read.errors);

	/* Parity mode compares check bit 0 only. */
	check = ecc_parity_check_bits(data);
	read = ecc_check_read(data, (uint8_t)(check ^ 0x3e), true);
	TEST_CHECK(context, read.data == data && read.errors == 0,
	    "parity mode compared check bits 1-5");
	read = ecc_check_read(data, (uint8_t)(check ^ 0x01), true);
	TEST_CHECK(context, read.data == data &&
	    read.errors == ARRAY_ERROR_BIT(ARRAY_ERROR_MEMORY_PARITY),
	    "a parity mismatch raised 0x%02x", read.errors);
}

/*
 * A flipper setting: its control values and its permutation, entry p the
 * processor whose value drives memory pin p.
 */
typedef struct flip_setting {
	const char	*name;
	uint16_t	 flip0;
	uint16_t	 flip1;
	uint8_t		 source[16];
} flip_setting_t;

/* BETA's Table III, all 25 rows [BETA pp. 19-20]. */
static const flip_setting_t beta_settings[] = {
	{ "identity", 0x0000, 0x0000,
	    { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 } },
	{ "backward", 0xaaff, 0x8088,
	    { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 0 } },
	{ "rotate-14", 0xff00, 0xc0cc,
	    { 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 0, 1 } },
	{ "rotate-13", 0x55ff, 0xe0ee,
	    { 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 0, 1, 2 } },
	{ "rotate-12", 0x0000, 0xf0ff,
	    { 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 0, 1, 2, 3 } },
	{ "rotate-11", 0xaaff, 0xf877,
	    { 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 0, 1, 2, 3, 4 } },
	{ "rotate-10", 0xff00, 0xfc33,
	    { 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 0, 1, 2, 3, 4, 5 } },
	{ "rotate-9", 0x55ff, 0xfe11,
	    { 7, 8, 9, 10, 11, 12, 13, 14, 15, 0, 1, 2, 3, 4, 5, 6 } },
	{ "rotate-8", 0x0000, 0xff00,
	    { 8, 9, 10, 11, 12, 13, 14, 15, 0, 1, 2, 3, 4, 5, 6, 7 } },
	{ "rotate-7", 0xaaff, 0x7f88,
	    { 9, 10, 11, 12, 13, 14, 15, 0, 1, 2, 3, 4, 5, 6, 7, 8 } },
	{ "rotate-6", 0xff00, 0x3fcc,
	    { 10, 11, 12, 13, 14, 15, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9 } },
	{ "rotate-5", 0x55ff, 0x1fee,
	    { 11, 12, 13, 14, 15, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 } },
	{ "rotate-4", 0x0000, 0x0fff,
	    { 12, 13, 14, 15, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 } },
	{ "rotate-3", 0xaaff, 0x0777,
	    { 13, 14, 15, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 } },
	{ "rotate-2", 0xff00, 0x0333,
	    { 14, 15, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13 } },
	{ "forward", 0x55ff, 0x0111,
	    { 15, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14 } },
	{ "west", 0x66ff, 0x0000,
	    { 1, 2, 3, 0, 7, 4, 5, 6, 9, 10, 11, 8, 15, 12, 13, 14 } },
	{ "east", 0x99ff, 0x0000,
	    { 3, 0, 1, 2, 5, 6, 7, 4, 11, 8, 9, 10, 13, 14, 15, 12 } },
	{ "north", 0xffff, 0xf0ff,
	    { 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12, 3, 2, 1, 0 } },
	{ "south", 0xffff, 0x0fff,
	    { 15, 14, 13, 12, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8 } },
	{ "w", 0x00ff, 0x0000,
	    { 1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14 } },
	{ "x", 0xffff, 0x0000,
	    { 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12 } },
	{ "y", 0xffff, 0x00ff,
	    { 7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8 } },
	{ "z", 0xffff, 0xffff,
	    { 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 } },
	{ "reverse", 0xffff, 0xffff,
	    { 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 } },
};

/*
 * The seven settings of the 1991 table whose names BETA's table gives
 * other control values [ARC61 tape 2, cm-optional
 * defs/beta/f6101/chip-specification.sbin4]; the other 18 named settings
 * equal BETA's rows above.
 */
static const flip_setting_t settings_1991[] = {
	{ "west", 0xaaff, 0x0000,
	    { 1, 2, 3, 0, 5, 6, 7, 4, 9, 10, 11, 8, 13, 14, 15, 12 } },
	{ "east", 0x55ff, 0x0000,
	    { 3, 0, 1, 2, 7, 4, 5, 6, 11, 8, 9, 10, 15, 12, 13, 14 } },
	{ "north", 0x0000, 0xf0ff,
	    { 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 0, 1, 2, 3 } },
	{ "south", 0x0000, 0x0fff,
	    { 12, 13, 14, 15, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 } },
	{ "x", 0xff00, 0x0000,
	    { 2, 3, 0, 1, 6, 7, 4, 5, 10, 11, 8, 9, 14, 15, 12, 13 } },
	{ "y", 0x0000, 0x00ff,
	    { 4, 5, 6, 7, 0, 1, 2, 3, 12, 13, 14, 15, 8, 9, 10, 11 } },
	{ "z", 0x0000, 0xff00,
	    { 8, 9, 10, 11, 12, 13, 14, 15, 0, 1, 2, 3, 4, 5, 6, 7 } },
};

/* Whether the flipper sends each processor's value where setting says. */
static bool
setting_holds(const flip_setting_t *setting)
{
	for (unsigned int p = 0; p < 16; p++) {
		uint16_t pins = flip_apply(setting->flip0, setting->flip1,
		    (uint16_t)(1U << p));

		for (unsigned int pin = 0; pin < 16; pin++) {
			bool expected = setting->source[pin] == p;

			if ((((pins >> pin) & 1) != 0) != expected)
				return (false);
		}
	}
	return (true);
}

static void
test_flipper_tables(test_context_t *context)
{
	for (size_t i = 0; i < CM2_NITEMS(beta_settings); i++)
		TEST_CHECK(context, setting_holds(&beta_settings[i]),
		    "BETA Table III %s", beta_settings[i].name);
	for (size_t i = 0; i < CM2_NITEMS(settings_1991); i++)
		TEST_CHECK(context, setting_holds(&settings_1991[i]),
		    "1991 table %s", settings_1991[i].name);

	/* The 1991 table's IFLIP-k sends processor i XOR k to pin i. */
	for (unsigned int k = 0; k < 16; k++) {
		flip_setting_t iflip = {
			.name = "iflip",
			.flip0 = (uint16_t)(((k & 1) != 0 ? 0x00ff : 0) |
			    ((k & 2) != 0 ? 0xff00 : 0)),
			.flip1 = (uint16_t)(((k & 4) != 0 ? 0x00ff : 0) |
			    ((k & 8) != 0 ? 0xff00 : 0)),
		};

		for (unsigned int pin = 0; pin < 16; pin++)
			iflip.source[pin] = (uint8_t)(pin ^ k);
		TEST_CHECK(context, setting_holds(&iflip), "iflip-%u", k);
	}
}

/*
 * Random control words: the exchanger walk against delta swaps, the
 * packed engine's formulation of the same network.
 */
static uint16_t
delta_swap_flip(uint16_t flip0, uint16_t flip1, uint16_t values)
{
	uint32_t control = (uint32_t)flip0 | (uint32_t)flip1 << 16;
	uint32_t x = values;

	for (unsigned int stage = 0; stage < 4; stage++) {
		unsigned int distance = 1U << stage;
		uint32_t mask = 0, t;

		for (unsigned int k = 0; k < 8; k++) {
			const flip_exchanger_t *exchanger =
			    &flip_exchangers[8 * stage + k];

			if ((control >> (8 * stage + k) & 1) != 0)
				mask |= 1U << exchanger->low;
		}
		t = ((x >> distance) ^ x) & mask;
		x ^= t ^ (t << distance);
	}
	return ((uint16_t)x);
}

static void
test_flipper_random(test_context_t *context)
{
	uint64_t state = 0x9e3779b97f4a7c15u;

	for (unsigned int i = 0; i < 20000; i++) {
		uint16_t flip0, flip1, values;

		state ^= state << 13;
		state ^= state >> 7;
		state ^= state << 17;
		flip0 = (uint16_t)state;
		flip1 = (uint16_t)(state >> 16);
		values = (uint16_t)(state >> 32);
		if (flip_apply(flip0, flip1, values) !=
		    delta_swap_flip(flip0, flip1, values)) {
			TEST_CHECK(context, false, "flip 0x%04x 0x%04x of "
			    "0x%04x", flip0, flip1, values);
			break;
		}
	}
	for (unsigned int s = 0; s < 4; s++)
		for (unsigned int k = 0; k < 8; k++)
			TEST_CHECK(context,
			    flip_exchangers[8 * s + k].stage == s &&
			    flip_exchangers[8 * s + k].high ==
			    flip_exchangers[8 * s + k].low + (1U << s) &&
			    (flip_exchangers[8 * s + k].low >> s & 1) == 0,
			    "exchanger %u of stage %u", k, s);
}

/*
 * The MADDR lines the sequencer drives for the address p under a memory-
 * size code of register 2, from the table TMC's MADDR test expects
 * (manual 5.3, after uc-maddr.sbin4), line 18 under the 256K code taking
 * p9: an oracle written from the table, independent of the array, which
 * receives the lines and never forms them.
 */
#define SEQ_CODE_64K	0
#define SEQ_CODE_256K	1
#define SEQ_CODE_1M	2

static uint32_t
bit_of(uint32_t p, unsigned int n)
{
	return ((p >> n) & 1U);
}

static uint32_t
sequencer_lines(unsigned int code, uint32_t p)
{
	uint32_t lines = p & 0xffU;		/* lines 7:0: p7:0 */

	lines |= bit_of(p, 19) << 19;
	switch (code) {
	case SEQ_CODE_64K:
		return (p & 0xfffffU);
	case SEQ_CODE_256K:
		lines |= bit_of(p, 9) << 18;
		lines |= bit_of(p, 17) << 17;
		lines |= bit_of(p, 8) << 16;
		lines |= ((p >> 9) & 0xffU) << 8;	/* 15:8: p16:9 */
		return (lines);
	default:
		lines |= bit_of(p, 9) << 18;
		lines |= bit_of(p, 18) << 17;
		lines |= bit_of(p, 8) << 16;
		lines |= ((p >> 10) & 0xffU) << 8;	/* 15:8: p17:10 */
		return (lines);
	}
}

/*
 * The boards' wiring: lines 0-7, 16 and 18 to the column inputs A0-A9 and
 * lines 8-15, 17 and 19 to the row inputs, each input taking one line;
 * the lines wired to A0-A7, A0-A8 and A0-A9 are exactly lines 0-15, 0-17
 * and 0-19, the lines a memory of 65,536, 262,144 and 1,048,576 bits per
 * processor decodes, so memory_row_index()'s mask is the wiring's
 * (manual 5.3, inference, strong).
 */
static void
test_board_wiring(test_context_t *context)
{
	static const struct {
		uint32_t	memory_bits;
		unsigned int	inputs;		/* A0 to A(inputs - 1) */
	} sizes[] = {
		{ 65536, 8 }, { 262144, 9 }, { 1048576, 10 },
	};
	uint32_t rows_seen = 0, columns_seen = 0;

	for (uint32_t line = 0; line < ARRAY_MADDR_LINES; line++) {
		const array_dram_pin_t *pin = &array_board_wiring[line];
		uint32_t *seen = pin->row ? &rows_seen : &columns_seen;

		TEST_CHECK(context, pin->input < 10 &&
		    (*seen & (1U << pin->input)) == 0, "line %u: input A%u "
		    "of the %s is out of range or taken twice", line,
		    pin->input, pin->row ? "row" : "column");
		*seen |= 1U << pin->input;
	}
	for (size_t i = 0; i < CM2_NITEMS(sizes); i++) {
		uint32_t decoded = 0;
		bool aliased;

		for (uint32_t line = 0; line < ARRAY_MADDR_LINES; line++) {
			if (array_board_wiring[line].input < sizes[i].inputs)
				decoded |= 1U << line;
		}
		TEST_CHECK(context, decoded == sizes[i].memory_bits - 1 &&
		    memory_row_index(sizes[i].memory_bits, 0xfffff,
		    &aliased) == decoded, "%u bits: the lines wired to A0-A%u "
		    "are 0x%05x", sizes[i].memory_bits, sizes[i].inputs - 1,
		    decoded);
	}
}

/*
 * SPRINT's lines for address p, written out line by line (manual 5.3):
 * the RAS/CAS register holds p9:0 in bits 9:0, p19 in bit 19, and in bits
 * 18:10 p16:8, p17:9 or p18:10 under the 64K, 256K or 1M setting; the
 * wiring puts register bits 7:0 on lines 7:0, bits 17:10 on lines 15:8,
 * bit 8 on line 16, bit 18 on 17, bit 9 on 18 and bit 19 on 19.
 */
static uint32_t
sprint_lines_by_layout(uint32_t setting, uint32_t p)
{
	static const unsigned int row_low_bit[] = { 8, 9, 10 };
	uint32_t ras_cas = (p & 0x3ffU) | (bit_of(p, 19) << 19) |
	    (((p >> row_low_bit[setting]) & 0x1ffU) << 10);
	uint32_t lines = ras_cas & 0xffU;

	lines |= ((ras_cas >> 10) & 0xffU) << 8;
	lines |= bit_of(ras_cas, 8) << 16;
	lines |= bit_of(ras_cas, 18) << 17;
	lines |= bit_of(ras_cas, 9) << 18;
	lines |= bit_of(ras_cas, 19) << 19;
	return (lines);
}

/*
 * A processor and SPRINT reach the same cell for the same address under
 * the settings that match the memory: the lines SPRINT's RAS/CAS register
 * reaches through the wiring equal the sequencer's under the 1M and 256K
 * codes on all twenty lines, line 18 carrying p9, and under the 64K code
 * on lines 0-15, all a 65,536-bit memory decodes (manual 5.3; research
 * survey 23, finding 8). Every setting's twenty lines also equal those
 * written out line by line from the RAS/CAS register's layout and the
 * wiring, whatever memory is installed: under the 64K setting a 1M memory
 * decodes lines 16-19 too, and address 0x10000, whose p16 the setting
 * puts in register bit 18, reaches line 17 and row 0x20000. On a 1M
 * machine a processor write and a SPRINT read at 0x400 both reach lines
 * 0x100. SPRINT's setting 3 is reserved and has no lines.
 */
static void
test_sprint_lines(test_context_t *context)
{
	bool aliased;
	static const struct {
		unsigned int	code;
		uint32_t	setting;
		uint32_t	agreeing_lines;
	} matches[] = {
		{ SEQ_CODE_64K, ARRAY_SPRINT_MEMORY_64K, 0x0ffff },
		{ SEQ_CODE_256K, ARRAY_SPRINT_MEMORY_256K, 0xfffff },
		{ SEQ_CODE_1M, ARRAY_SPRINT_MEMORY_1M, 0xfffff },
	};
	uint32_t lines = 0;

	for (size_t i = 0; i < CM2_NITEMS(matches); i++) {
		uint32_t mask = matches[i].agreeing_lines;
		uint32_t p;

		for (p = 0; p < (UINT32_C(1) << 20); p++) {
			if (!memory_sprint_lines(matches[i].setting, p,
			    &lines) || ((lines ^ sequencer_lines(
			    matches[i].code, p)) & mask) != 0)
				break;
		}
		TEST_CHECK(context, p == UINT32_C(1) << 20, "setting %u: "
		    "SPRINT reaches lines 0x%05x for 0x%05x, the sequencer "
		    "0x%05x", matches[i].setting, lines, p,
		    sequencer_lines(matches[i].code, p));
	}
	for (uint32_t setting = 0; setting <= ARRAY_SPRINT_MEMORY_1M;
	    setting++) {
		uint32_t p;

		for (p = 0; p < (UINT32_C(1) << 20); p++) {
			if (!memory_sprint_lines(setting, p, &lines) ||
			    lines != sprint_lines_by_layout(setting, p))
				break;
		}
		TEST_CHECK(context, p == UINT32_C(1) << 20, "setting %u: "
		    "SPRINT reaches lines 0x%05x for 0x%05x, the layout "
		    "0x%05x", setting, lines, p,
		    sprint_lines_by_layout(setting, p));
	}
	TEST_CHECK(context, memory_sprint_lines(ARRAY_SPRINT_MEMORY_64K,
	    0x10000, &lines) && lines == 0x20000 &&
	    memory_row_index(1048576, lines, &aliased) == 0x20000 && !aliased,
	    "under the 64K setting 0x10000 reaches lines 0x%05x", lines);
	TEST_CHECK(context, memory_sprint_lines(ARRAY_SPRINT_MEMORY_1M, 0x400,
	    &lines) && lines == 0x100 &&
	    sequencer_lines(SEQ_CODE_1M, 0x400) == 0x100,
	    "0x400 reaches lines 0x%05x", lines);
	TEST_CHECK(context, !memory_sprint_lines(3, 0x400, &lines),
	    "the reserved setting has lines");
}

/*
 * Which address bits a memory ignores under each code, the manual's
 * table (manual 5.3): with a memory of 2^m bits decoding lines 0 to
 * m - 1, bit b is ignored when the line that carries it lies above.
 */
static void
test_ignored_address_bits(test_context_t *context)
{
	static const struct {
		uint32_t	memory_bits;
		unsigned int	code;
		uint32_t	ignored;	/* bit b: address bit b */
	} cases[] = {
		{ 65536, SEQ_CODE_64K, 0xf0000 },
		{ 65536, SEQ_CODE_256K, 0xe0100 },
		{ 65536, SEQ_CODE_1M, 0xc0300 },
		{ 262144, SEQ_CODE_64K, 0xc0000 },
		{ 262144, SEQ_CODE_256K, 0xc0000 },
		{ 262144, SEQ_CODE_1M, 0x80200 },
		{ 1048576, SEQ_CODE_64K, 0 },
		{ 1048576, SEQ_CODE_256K, 0x40000 },
		{ 1048576, SEQ_CODE_1M, 0 },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		uint32_t ignored = 0;

		for (unsigned int b = 0; b < 20; b++) {
			bool aliased;

			if (memory_row_index(cases[i].memory_bits,
			    sequencer_lines(cases[i].code, 1U << b),
			    &aliased) == 0)
				ignored |= 1U << b;
		}
		TEST_CHECK(context, ignored == cases[i].ignored, "%u bits "
		    "under code %u ignore bits 0x%05x, not 0x%05x",
		    cases[i].memory_bits, cases[i].code, ignored,
		    cases[i].ignored);
	}
}

/* The member of cm2_bundle_members[] with a name; NULL when none has it. */
static const cm2_bundle_member_t *
member_named(const char *name)
{
	for (size_t m = 0; m < cm2_bundle_member_count; m++) {
		if (strcmp(cm2_bundle_members[m].name, name) == 0)
			return (&cm2_bundle_members[m]);
	}
	return (NULL);
}

/*
 * The array-side tables against the field table's members
 * (design-array.md 5.1): each bundle_fields.c row names a cycle or
 * selection member of its own width, and each such member has one row;
 * each recorder row names a recorder member with the bits it says, and
 * each recorder member has one row. So a member the field table adds
 * without an array-side row fails here.
 */
static void
test_bundle_members(test_context_t *context)
{
	for (int f = 0; f < BUNDLE_FIELD_COUNT; f++) {
		const cm2_bundle_member_t *member =
		    member_named(bundle_fields[f].member);

		TEST_CHECK(context, member != NULL &&
		    (member->part == CM2_BUNDLE_PART_CYCLE ||
		    member->part == CM2_BUNDLE_PART_SELECT) &&
		    member->width == bundle_fields[f].width,
		    "field %s: no cycle or selection member %s of width %u",
		    bundle_fields[f].name, bundle_fields[f].member,
		    bundle_fields[f].width);
	}
	for (int r = 0; r < BUNDLE_RECORDER_COUNT; r++) {
		const cm2_bundle_member_t *member =
		    bundle_recorder_member((bundle_recorder_id_t)r);

		TEST_CHECK(context, member != NULL &&
		    member->part == CM2_BUNDLE_PART_RECORDER &&
		    member->bits != NULL &&
		    member->nbits == bundle_recorders[r].nbits &&
		    member->nbits <= member->width && member->nbits <= 32,
		    "recorder %s: no recorder member naming %u bits",
		    bundle_recorders[r].member, bundle_recorders[r].nbits);
	}
	for (size_t m = 0; m < cm2_bundle_member_count; m++) {
		const cm2_bundle_member_t *member = &cm2_bundle_members[m];
		unsigned int rows = 0;

		if (member->part == CM2_BUNDLE_PART_TIMING)
			continue;
		for (int f = 0; f < BUNDLE_FIELD_COUNT; f++)
			rows += strcmp(bundle_fields[f].member,
			    member->name) == 0;
		for (int r = 0; r < BUNDLE_RECORDER_COUNT; r++)
			rows += strcmp(bundle_recorders[r].member,
			    member->name) == 0;
		TEST_CHECK(context, rows == 1, "member %s has %u array-side "
		    "rows, not one", member->name, rows);
	}
}

/*
 * One row per provenance bit, at the bit's position and under its name;
 * each records the inference design-microword.md 16.2 names for its bit,
 * checked against a literal table, so two swapped rows fail; chip
 * select's row alone is recorded with the selection (design-array.md
 * 5.2).
 */
static void
test_provenance_rows(test_context_t *context)
{
	/*
	 * Each provenance bit's inference, written out independently of
	 * array.c from the table of design-microword.md 16.2.
	 */
	static const struct {
		uint32_t	 bit;
		const char	*inference;
		bool		 selection;
	} expected[] = {
		{ CM2_PROVENANCE_MADDR, "maddr-same-word", false },
		{ CM2_PROVENANCE_CHIP_SELECT, "chip-select-same-word", true },
		{ CM2_PROVENANCE_ODD, "odd-before-change", false },
		{ CM2_PROVENANCE_ALU_BYTE, "alu-byte-every-format", false },
		{ CM2_PROVENANCE_IO_SELECT, "io-select-same-word", false },
	};
	const cm2_bundle_member_t *member =
	    bundle_recorder_member(BUNDLE_RECORDER_PROVENANCE);

	if (!TEST_REQUIRE(context, member != NULL && member->bits != NULL,
	    "no provenance member"))
		return;
	TEST_CHECK(context, array_provenance_row_count == member->nbits,
	    "%zu provenance rows for %u bits", array_provenance_row_count,
	    member->nbits);
	for (unsigned int bit = 0; bit < member->nbits; bit++) {
		const array_provenance_row_t *row = NULL;

		for (size_t r = 0; r < array_provenance_row_count; r++) {
			if (strcmp(array_provenance_rows[r].bit_name,
			    member->bits[bit]) == 0)
				row = &array_provenance_rows[r];
		}
		if (row == NULL) {
			TEST_CHECK(context, false, "provenance bit %s has no "
			    "row", member->bits[bit]);
			continue;
		}
		TEST_CHECK(context, row->bit == 1U << bit &&
		    row->selection == (row->field ==
		    BUNDLE_FIELD_CHIP_SELECT), "provenance row %s: bit 0x%x",
		    row->bit_name, row->bit);
	}

	TEST_CHECK(context, CM2_NITEMS(expected) == array_provenance_row_count,
	    "%zu provenance rows, %zu expected", array_provenance_row_count,
	    CM2_NITEMS(expected));
	for (size_t e = 0; e < CM2_NITEMS(expected); e++) {
		const array_provenance_row_t *row = NULL;
		cm2_inference_t inference = cm2_inference_by_name(
		    expected[e].inference, strlen(expected[e].inference));

		for (size_t r = 0; r < array_provenance_row_count; r++) {
			if (array_provenance_rows[r].bit == expected[e].bit)
				row = &array_provenance_rows[r];
		}
		TEST_CHECK(context, row != NULL && inference !=
		    CM2_INFERENCE_NONE && row->inference == inference &&
		    row->selection == expected[e].selection, "provenance bit "
		    "0x%x: not recorded as %s", expected[e].bit,
		    expected[e].inference);
	}
}

/*
 * The array resolves each bit of inferred and seq_marks to its registry
 * entry, and refuses a member table it cannot resolve: a bit naming no
 * inference, a recorder member missing, or one naming other bits than
 * the array records (design-array.md 5.2).
 */
static void
test_mark_resolution(test_context_t *context)
{
	static const char *const unknown_bits[] = {
		"MADDR-SAME-WORD", "NO-SUCH-INFERENCE", "COUNT-EVERY-FORMAT",
	};
	cm2_inference_t resolved[BUNDLE_RECORDER_COUNT][ARRAY_MARK_BITS];
	cm2_bundle_member_t members[CM2_BUNDLE_MEMBER_COUNT];
	const cm2_bundle_member_t *inferred =
	    bundle_recorder_member(BUNDLE_RECORDER_INFERRED);
	size_t inferred_index;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, array_resolve_mark_names(
	    cm2_bundle_members, cm2_bundle_member_count, resolved, &error),
	    CM2_OK, &error) || !TEST_REQUIRE(context, inferred != NULL,
	    "no inferred member"))
		return;
	for (int r = BUNDLE_RECORDER_INFERRED; r < BUNDLE_RECORDER_COUNT;
	    r++) {
		for (unsigned int bit = 0; bit < bundle_recorders[r].nbits;
		    bit++)
			TEST_CHECK(context, resolved[r][bit] !=
			    CM2_INFERENCE_NONE, "%s bit %u resolved to no "
			    "inference", bundle_recorders[r].member, bit);
	}

	inferred_index = (size_t)(inferred - cm2_bundle_members);
	bcopy(cm2_bundle_members, members, sizeof(members));
	members[inferred_index].bits = unknown_bits;
	TEST_CHECK_STATUS(context, array_resolve_mark_names(members,
	    cm2_bundle_member_count, resolved, &error), CM2_ERR_INTERNAL,
	    &error);
	TEST_CHECK(context, strstr(error.message, "NO-SUCH-INFERENCE") !=
	    NULL, "the refusal does not name the bit: %s", error.message);

	bcopy(cm2_bundle_members, members, sizeof(members));
	members[inferred_index].nbits--;
	TEST_CHECK_STATUS(context, array_resolve_mark_names(members,
	    cm2_bundle_member_count, resolved, &error), CM2_ERR_INTERNAL,
	    &error);

	bcopy(cm2_bundle_members, members, sizeof(members));
	members[inferred_index].name = "renamed";
	TEST_CHECK_STATUS(context, array_resolve_mark_names(members,
	    cm2_bundle_member_count, resolved, &error), CM2_ERR_INTERNAL,
	    &error);
}

/*
 * A record is canonical only when each inference mask sets bits its
 * member names: a seq_marks bit beyond the 28 named ones is not.
 */
static void
test_mark_canonical(test_context_t *context)
{
	cm2_section_record_t record;

	for (int r = 0; r < BUNDLE_RECORDER_COUNT; r++) {
		uint32_t named = (uint32_t)((UINT64_C(1) <<
		    bundle_recorders[r].nbits) - 1);

		bzero(&record, sizeof(record));
		bundle_recorder_set(&record, (bundle_recorder_id_t)r, named);
		TEST_CHECK(context, cm2_section_record_canonical(&record),
		    "%s with every named bit is not canonical",
		    bundle_recorders[r].member);
		if (bundle_recorders[r].nbits >= 32)
			continue;
		if (r == BUNDLE_RECORDER_PROVENANCE)
			record.provenance = (uint8_t)(named + 1);
		else if (r == BUNDLE_RECORDER_INFERRED)
			record.inferred = (uint8_t)(named + 1);
		else
			record.seq_marks = named + 1;
		TEST_CHECK(context, !cm2_section_record_canonical(&record),
		    "%s with an unnamed bit is canonical",
		    bundle_recorders[r].member);
	}
}


static const test_case_t cases[] = {
	TEST_CASE(test_instr_partition),
	TEST_CASE(test_instr_round_trip),
	TEST_CASE(test_decode_tables),
	TEST_CASE(test_select_table_memory),
	TEST_CASE(test_stop_reasons),
	TEST_CASE(test_stop_reason_values),
	TEST_CASE(test_ecc_code),
	TEST_CASE(test_ecc_syndromes),
	TEST_CASE(test_ecc_word_73),
	TEST_CASE(test_ecc_classes),
	TEST_CASE(test_flipper_tables),
	TEST_CASE(test_flipper_random),
	TEST_CASE(test_board_wiring),
	TEST_CASE(test_sprint_lines),
	TEST_CASE(test_ignored_address_bits),
	TEST_CASE(test_bundle_members),
	TEST_CASE(test_provenance_rows),
	TEST_CASE(test_mark_resolution),
	TEST_CASE(test_mark_canonical),
};

int
main(void)
{
	return (test_main("array_tables", cases, CM2_NITEMS(cases)));
}

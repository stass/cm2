/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The shared item table: every kind of state element the array keeps, its
 * fields by name, the indices each field uses, its width, and whether it
 * is read-only and part of the canonical state. cm2_array_read(),
 * cm2_array_restore(), array_step_read(), the test-program parser and the
 * trace renderer all name elements through it, so a monitor command, a
 * test expectation and a trace line describe an element identically.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/error.h>

#include "array/array_impl.h"
#include "array/array_tables.h"
#include "core/internal.h"

#define CHIP		CM2_ARRAY_USES_CHIP
#define ROW		CM2_ARRAY_USES_ROW
#define SECTION		CM2_ARRAY_USES_SECTION
#define ENTRY		CM2_ARRAY_USES_ENTRY

#define CANONICAL(field_name, field_width, field_uses)			\
	{ .name = (field_name), .width = (field_width),			\
	    .uses = (field_uses), .canonical = true }

/*
 * The front-panel lights' fields: canonical, so every comparison, digest,
 * trace and snapshot of the canonical state carries them, and
 * observation-only, so that no step function and no holder of a view reads
 * them.
 */
#define OBSERVATION(field_name, field_width, field_uses)		\
	{ .name = (field_name), .width = (field_width),			\
	    .uses = (field_uses), .canonical = true,			\
	    .observation_only = true }

static const cm2_array_field_info_t memory_fields[] = {
	[CM2_ARRAY_MEMORY_DATA] = CANONICAL("data", 16, CHIP | ROW),
	[CM2_ARRAY_MEMORY_CHECK] = CANONICAL("check", 6, CHIP | ROW),
};

static const cm2_array_field_info_t plane_fields[] = {
	[CM2_ARRAY_PLANE_A] = CANONICAL("a", 16, CHIP),
	[CM2_ARRAY_PLANE_B] = CANONICAL("b", 16, CHIP),
	[CM2_ARRAY_PLANE_C] = CANONICAL("c", 16, CHIP),
	[CM2_ARRAY_PLANE_F] = CANONICAL("f", 16, CHIP),
	[CM2_ARRAY_PLANE_COND] = CANONICAL("cond", 16, CHIP),
	[CM2_ARRAY_PLANE_R] = CANONICAL("r", 16, CHIP),
	[CM2_ARRAY_PLANE_CUBE_IN] = CANONICAL("cube-in", 16, CHIP),
	[CM2_ARRAY_PLANE_FLAG0] = CANONICAL("flag0", 16, CHIP),
	[CM2_ARRAY_PLANE_FLAG1] = CANONICAL("flag1", 16, CHIP),
	[CM2_ARRAY_PLANE_FLAG2] = CANONICAL("flag2", 16, CHIP),
	[CM2_ARRAY_PLANE_FLAG3] = CANONICAL("flag3", 16, CHIP),
	[CM2_ARRAY_PLANE_FLAG6] = CANONICAL("flag6", 16, CHIP),
};

/*
 * The serial number follows from the chip's configured kind, so it is
 * read-only and not canonical state.
 */
static const cm2_array_field_info_t chip_fields[] = {
	[CM2_ARRAY_CHIP_CS_LATCH] = CANONICAL("cs-latch", 1, CHIP),
	[CM2_ARRAY_CHIP_IO_LATCH] = CANONICAL("io-latch", 1, CHIP),
	[CM2_ARRAY_CHIP_GLOBAL_LATCH] = CANONICAL("global-latch", 1, CHIP),
	[CM2_ARRAY_CHIP_CUBE_SELECT] = CANONICAL("cube-select", 4, CHIP),
	[CM2_ARRAY_CHIP_FLIP0] = CANONICAL("flip0", 16, CHIP),
	[CM2_ARRAY_CHIP_FLIP1] = CANONICAL("flip1", 16, CHIP),
	[CM2_ARRAY_CHIP_SIGNAL_ALL_ERRORS] =
	    CANONICAL("signal-all-errors", 1, CHIP),
	[CM2_ARRAY_CHIP_ERROR_ENABLE] = CANONICAL("error-enable", 1, CHIP),
	[CM2_ARRAY_CHIP_GLOBAL_ENABLE] = CANONICAL("global-enable", 1, CHIP),
	[CM2_ARRAY_CHIP_LED_ENABLE] = CANONICAL("led-enable", 1, CHIP),
	[CM2_ARRAY_CHIP_SYNDROME] = CANONICAL("syndrome", 6, CHIP),
	[CM2_ARRAY_CHIP_ERROR_CODE] = CANONICAL("error-code", 6, CHIP),
	[CM2_ARRAY_CHIP_PARITY_P] = CANONICAL("parity-p", 1, CHIP),
	[CM2_ARRAY_CHIP_PIN_TEST_P] = CANONICAL("pin-test-p", 1, CHIP),
	[CM2_ARRAY_CHIP_WDR] = CANONICAL("wdr", 5, CHIP),
	[CM2_ARRAY_CHIP_WDS] = CANONICAL("wds", 5, CHIP),
	[CM2_ARRAY_CHIP_CUBE_SEL_XOR] = CANONICAL("cube-sel-xor", 4, CHIP),
	[CM2_ARRAY_CHIP_PENDING_CODES] = CANONICAL("pending-codes", 6, CHIP),
	[CM2_ARRAY_CHIP_PENDING_SYNDROME] =
	    CANONICAL("pending-syndrome", 6, CHIP),
	[CM2_ARRAY_CHIP_PENDING_SUPPRESS] =
	    CANONICAL("pending-suppress", 1, CHIP),
	[CM2_ARRAY_CHIP_SERIAL_NUMBER] = { .name = "serial-number",
	    .width = 4, .uses = CHIP, .read_only = true },
	[CM2_ARRAY_CHIP_IO_FROM_PIN] = CANONICAL("io-from-pin", 1, CHIP),
	[CM2_ARRAY_CHIP_IO_LINE] = CANONICAL("io-line", 2, CHIP),
	[CM2_ARRAY_CHIP_LIGHT_LATCH] = OBSERVATION("light-latch", 1, CHIP),
	[CM2_ARRAY_CHIP_LIGHT_LIT_BEFORE] =
	    OBSERVATION("light-lit-before", 63, CHIP),
};

static const cm2_array_field_info_t section_fields[] = {
	[CM2_ARRAY_SECTION_ALU_SUM] = CANONICAL("alu-sum", 8, SECTION),
	[CM2_ARRAY_SECTION_ALU_CARRY] = CANONICAL("alu-carry", 8, SECTION),
	[CM2_ARRAY_SECTION_EDGE] = CANONICAL("edge", 1, SECTION),
	[CM2_ARRAY_SECTION_ALU_SUM_SOURCE] =
	    CANONICAL("alu-sum-source", 1, SECTION),
	[CM2_ARRAY_SECTION_COND_SOURCE] = CANONICAL("cond-source", 3, SECTION),
	[CM2_ARRAY_SECTION_ROUTER_PENDING] =
	    CANONICAL("router-pending", 6, SECTION),
	[CM2_ARRAY_SECTION_LIGHT_LATCHED_AT] =
	    OBSERVATION("light-latched-at", 63, SECTION),
};

/* The written bits, named as the targets that restore their items. */
#define WRITTEN(field_name)	CANONICAL(field_name, 1, SECTION)

static const cm2_array_field_info_t written_fields[] = {
	[CM2_ARRAY_WRITTEN_MEMORY] = CANONICAL("memory", 1, SECTION | ROW),
	[CM2_ARRAY_WRITTEN_A] = WRITTEN("a"),
	[CM2_ARRAY_WRITTEN_B] = WRITTEN("b"),
	[CM2_ARRAY_WRITTEN_C] = WRITTEN("c"),
	[CM2_ARRAY_WRITTEN_F] = WRITTEN("f"),
	[CM2_ARRAY_WRITTEN_COND] = WRITTEN("cond"),
	[CM2_ARRAY_WRITTEN_R] = WRITTEN("r"),
	[CM2_ARRAY_WRITTEN_CUBE_IN] = WRITTEN("cube-in"),
	[CM2_ARRAY_WRITTEN_FLAG0] = WRITTEN("flag0"),
	[CM2_ARRAY_WRITTEN_FLAG1] = WRITTEN("flag1"),
	[CM2_ARRAY_WRITTEN_FLAG2] = WRITTEN("flag2"),
	[CM2_ARRAY_WRITTEN_FLAG3] = WRITTEN("flag3"),
	[CM2_ARRAY_WRITTEN_FLAG6] = WRITTEN("flag6"),
	[CM2_ARRAY_WRITTEN_ALU_SUM] = WRITTEN("alu-sum"),
	[CM2_ARRAY_WRITTEN_ALU_CARRY] = WRITTEN("alu-carry"),
	[CM2_ARRAY_WRITTEN_EDGE] = WRITTEN("edge"),
	[CM2_ARRAY_WRITTEN_CS_LATCH] = WRITTEN("cs-latch"),
	[CM2_ARRAY_WRITTEN_IO_LATCH] = WRITTEN("io-latch"),
	[CM2_ARRAY_WRITTEN_GLOBAL_LATCH] = WRITTEN("global-latch"),
	[CM2_ARRAY_WRITTEN_CUBE_SELECT] = WRITTEN("cube-select"),
	[CM2_ARRAY_WRITTEN_FLIP0] = WRITTEN("flip0"),
	[CM2_ARRAY_WRITTEN_FLIP1] = WRITTEN("flip1"),
	[CM2_ARRAY_WRITTEN_SIGNAL_ALL_ERRORS] = WRITTEN("signal-all-errors"),
	[CM2_ARRAY_WRITTEN_ERROR_ENABLE] = WRITTEN("error-enable"),
	[CM2_ARRAY_WRITTEN_GLOBAL_ENABLE] = WRITTEN("global-enable"),
	[CM2_ARRAY_WRITTEN_LED_ENABLE] = WRITTEN("led-enable"),
	[CM2_ARRAY_WRITTEN_SYNDROME] = WRITTEN("syndrome"),
	[CM2_ARRAY_WRITTEN_ERROR_CODE] = WRITTEN("error-code"),
	[CM2_ARRAY_WRITTEN_PARITY_P] = WRITTEN("parity-p"),
	[CM2_ARRAY_WRITTEN_PIN_TEST_P] = WRITTEN("pin-test-p"),
	[CM2_ARRAY_WRITTEN_WDR] = WRITTEN("wdr"),
	[CM2_ARRAY_WRITTEN_WDS] = WRITTEN("wds"),
	[CM2_ARRAY_WRITTEN_CUBE_SEL_XOR] = WRITTEN("cube-sel-xor"),
};

/* The kind of element whose item each written bit covers. */
static const cm2_array_item_kind_t written_item_kinds[] = {
	[CM2_ARRAY_WRITTEN_MEMORY] = CM2_ARRAY_ITEM_MEMORY,
	[CM2_ARRAY_WRITTEN_A] = CM2_ARRAY_ITEM_PLANE,
	[CM2_ARRAY_WRITTEN_B] = CM2_ARRAY_ITEM_PLANE,
	[CM2_ARRAY_WRITTEN_C] = CM2_ARRAY_ITEM_PLANE,
	[CM2_ARRAY_WRITTEN_F] = CM2_ARRAY_ITEM_PLANE,
	[CM2_ARRAY_WRITTEN_COND] = CM2_ARRAY_ITEM_PLANE,
	[CM2_ARRAY_WRITTEN_R] = CM2_ARRAY_ITEM_PLANE,
	[CM2_ARRAY_WRITTEN_CUBE_IN] = CM2_ARRAY_ITEM_PLANE,
	[CM2_ARRAY_WRITTEN_FLAG0] = CM2_ARRAY_ITEM_PLANE,
	[CM2_ARRAY_WRITTEN_FLAG1] = CM2_ARRAY_ITEM_PLANE,
	[CM2_ARRAY_WRITTEN_FLAG2] = CM2_ARRAY_ITEM_PLANE,
	[CM2_ARRAY_WRITTEN_FLAG3] = CM2_ARRAY_ITEM_PLANE,
	[CM2_ARRAY_WRITTEN_FLAG6] = CM2_ARRAY_ITEM_PLANE,
	[CM2_ARRAY_WRITTEN_ALU_SUM] = CM2_ARRAY_ITEM_SECTION,
	[CM2_ARRAY_WRITTEN_ALU_CARRY] = CM2_ARRAY_ITEM_SECTION,
	[CM2_ARRAY_WRITTEN_EDGE] = CM2_ARRAY_ITEM_SECTION,
	[CM2_ARRAY_WRITTEN_CS_LATCH] = CM2_ARRAY_ITEM_CHIP,
	[CM2_ARRAY_WRITTEN_IO_LATCH] = CM2_ARRAY_ITEM_CHIP,
	[CM2_ARRAY_WRITTEN_GLOBAL_LATCH] = CM2_ARRAY_ITEM_CHIP,
	[CM2_ARRAY_WRITTEN_CUBE_SELECT] = CM2_ARRAY_ITEM_CHIP,
	[CM2_ARRAY_WRITTEN_FLIP0] = CM2_ARRAY_ITEM_CHIP,
	[CM2_ARRAY_WRITTEN_FLIP1] = CM2_ARRAY_ITEM_CHIP,
	[CM2_ARRAY_WRITTEN_SIGNAL_ALL_ERRORS] = CM2_ARRAY_ITEM_CHIP,
	[CM2_ARRAY_WRITTEN_ERROR_ENABLE] = CM2_ARRAY_ITEM_CHIP,
	[CM2_ARRAY_WRITTEN_GLOBAL_ENABLE] = CM2_ARRAY_ITEM_CHIP,
	[CM2_ARRAY_WRITTEN_LED_ENABLE] = CM2_ARRAY_ITEM_CHIP,
	[CM2_ARRAY_WRITTEN_SYNDROME] = CM2_ARRAY_ITEM_CHIP,
	[CM2_ARRAY_WRITTEN_ERROR_CODE] = CM2_ARRAY_ITEM_CHIP,
	[CM2_ARRAY_WRITTEN_PARITY_P] = CM2_ARRAY_ITEM_CHIP,
	[CM2_ARRAY_WRITTEN_PIN_TEST_P] = CM2_ARRAY_ITEM_CHIP,
	[CM2_ARRAY_WRITTEN_WDR] = CM2_ARRAY_ITEM_CHIP,
	[CM2_ARRAY_WRITTEN_WDS] = CM2_ARRAY_ITEM_CHIP,
	[CM2_ARRAY_WRITTEN_CUBE_SEL_XOR] = CM2_ARRAY_ITEM_CHIP,
};

static const cm2_array_field_info_t pipeline_fields[] = {
	[CM2_ARRAY_PIPELINE_OUTPUTS] = CANONICAL("outputs", 25,
	    SECTION | ENTRY),
	[CM2_ARRAY_PIPELINE_RDATA] = CANONICAL("rdata", 17, SECTION | ENTRY),
	[CM2_ARRAY_PIPELINE_CLOCKED] = CANONICAL("clocked", 64,
	    SECTION | ENTRY),
};

/* The path counters count work for performance; they are not state. */
static const cm2_array_field_info_t counter_fields[] = {
	[CM2_ARRAY_COUNTER_CYCLE] = CANONICAL("cycle", 64, 0),
	[CM2_ARRAY_COUNTER_SERIAL_BUNDLES] = { .name = "serial-bundles",
	    .width = 64, .read_only = true },
	[CM2_ARRAY_COUNTER_PARALLEL_BUNDLES] = { .name = "parallel-bundles",
	    .width = 64, .read_only = true },
	[CM2_ARRAY_COUNTER_FUSED_BUNDLES] = { .name = "fused-bundles",
	    .width = 64, .read_only = true },
	[CM2_ARRAY_COUNTER_RUNS] = { .name = "runs", .width = 64,
	    .read_only = true },
	[CM2_ARRAY_COUNTER_PAGES_COMMITTED] = { .name = "pages-committed",
	    .width = 64, .read_only = true },
	[CM2_ARRAY_COUNTER_CHIPS_ALONE_BUNDLES] = {
	    .name = "chips-alone-bundles", .width = 64, .read_only = true },
	[CM2_ARRAY_COUNTER_DRAINS] = { .name = "drains", .width = 64,
	    .read_only = true },
	[CM2_ARRAY_COUNTER_SKIPPED_CYCLES] = { .name = "skipped-cycles",
	    .width = 64, .read_only = true },
};

_Static_assert(CM2_NITEMS(memory_fields) == CM2_ARRAY_MEMORY_FIELD_COUNT,
    "every memory field is described");
_Static_assert(CM2_NITEMS(plane_fields) == CM2_ARRAY_PLANE_COUNT,
    "every plane is described");
_Static_assert(CM2_NITEMS(chip_fields) == CM2_ARRAY_CHIP_FIELD_COUNT,
    "every per-chip element is described");
_Static_assert(CM2_NITEMS(section_fields) == CM2_ARRAY_SECTION_FIELD_COUNT,
    "every section-wide element is described");
_Static_assert(CM2_NITEMS(written_fields) == CM2_ARRAY_WRITTEN_COUNT,
    "every written bit is described");
_Static_assert(CM2_NITEMS(written_item_kinds) == CM2_ARRAY_WRITTEN_COUNT,
    "every written bit names its element's kind");
_Static_assert(CM2_NITEMS(pipeline_fields) ==
    CM2_ARRAY_PIPELINE_FIELD_COUNT, "every pipeline field is described");
_Static_assert(CM2_NITEMS(counter_fields) == CM2_ARRAY_COUNTER_COUNT,
    "every counter is described");

typedef struct item_kind_info {
	const char			*name;
	const cm2_array_field_info_t	*fields;
	uint32_t			 count;
} item_kind_info_t;

static const item_kind_info_t item_kinds[CM2_ARRAY_ITEM_KIND_COUNT] = {
	[CM2_ARRAY_ITEM_MEMORY] = { "memory", memory_fields,
	    CM2_NITEMS(memory_fields) },
	[CM2_ARRAY_ITEM_PLANE] = { "plane", plane_fields,
	    CM2_NITEMS(plane_fields) },
	[CM2_ARRAY_ITEM_CHIP] = { "chip", chip_fields,
	    CM2_NITEMS(chip_fields) },
	[CM2_ARRAY_ITEM_SECTION] = { "machine", section_fields,
	    CM2_NITEMS(section_fields) },
	[CM2_ARRAY_ITEM_WRITTEN] = { "written", written_fields,
	    CM2_NITEMS(written_fields) },
	[CM2_ARRAY_ITEM_PIPELINE] = { "pipeline", pipeline_fields,
	    CM2_NITEMS(pipeline_fields) },
	[CM2_ARRAY_ITEM_COUNTER] = { "counter", counter_fields,
	    CM2_NITEMS(counter_fields) },
};

static const char *const part_names[CM2_ARRAY_PART_COUNT] = {
	[CM2_ARRAY_PART_ROUTER] = "router",
	[CM2_ARRAY_PART_CUBE_WIRES] = "cube-wires",
	[CM2_ARRAY_PART_SPRINT] = "sprint",
	[CM2_ARRAY_PART_MATRIX_BOARD] = "matrix-board",
	[CM2_ARRAY_PART_DIRECT_PATH] = "direct-path",
	[CM2_ARRAY_PART_IO] = "io",
};

/*
 * The serial-number field of each chip kind's status register, the
 * numbers the 1991 router initialization tests [BETA p. 16; ARC61 tape 2,
 * cm-optional defs/beta/f6101/router-memory.lisp,
 * paris/hardware/router/f6102/router-uc.lisp].
 */
static const uint8_t chip_serial_numbers[] = {
	[CM2_CHIP_BETA] = 1,
	[CM2_CHIP_BOXER] = 2,
	[CM2_CHIP_STUD] = 4,
};

const char *
cm2_array_item_kind_name(cm2_array_item_kind_t kind)
{
	if ((int)kind < 0 || kind >= CM2_ARRAY_ITEM_KIND_COUNT)
		return (NULL);
	return (item_kinds[kind].name);
}

uint32_t
cm2_array_field_count(cm2_array_item_kind_t kind)
{
	if ((int)kind < 0 || kind >= CM2_ARRAY_ITEM_KIND_COUNT)
		return (0);
	return (item_kinds[kind].count);
}

const cm2_array_field_info_t *
cm2_array_field_info(cm2_array_item_kind_t kind, uint32_t field)
{
	if ((int)kind < 0 || kind >= CM2_ARRAY_ITEM_KIND_COUNT ||
	    field >= item_kinds[kind].count)
		return (NULL);
	return (&item_kinds[kind].fields[field]);
}

/*
 * The lights' fields are the observation-only ones; the item tables'
 * flag, not a list, says which they are.
 */
bool
array_item_is_light(const cm2_array_item_t *item)
{
	const cm2_array_field_info_t *info = cm2_array_field_info(item->kind,
	    item->field);

	return (info != NULL && info->observation_only);
}

cm2_array_item_kind_t
array_written_kind(cm2_array_written_t item)
{
	if ((int)item < 0 || item >= CM2_ARRAY_WRITTEN_COUNT)
		cm2_fatal("written item %d out of range", (int)item);
	return (written_item_kinds[item]);
}

const char *
cm2_array_part_name(cm2_array_part_t part)
{
	if ((int)part < 0 || part >= CM2_ARRAY_PART_COUNT)
		return (NULL);
	return (part_names[part]);
}

uint8_t
array_chip_serial_number(cm2_chip_kind_t kind)
{
	if ((int)kind < 0 || kind >= CM2_NITEMS(chip_serial_numbers))
		cm2_fatal("chip kind %d out of range", (int)kind);
	return (chip_serial_numbers[kind]);
}

/*
 * The entries of a section's pipeline each pipeline field holds: entries
 * 0 to 2 the outputs of recent[], entry 3 the read-data register, entry 4
 * the count of clocked bundles.
 */
static const array_index_range_t pipeline_entries[] = {
	[CM2_ARRAY_PIPELINE_OUTPUTS] = { 0, CM2_ARRAY_PIPELINE_RDATA_ENTRY },
	[CM2_ARRAY_PIPELINE_RDATA] = { CM2_ARRAY_PIPELINE_RDATA_ENTRY,
	    CM2_ARRAY_PIPELINE_RDATA_ENTRY + 1 },
	[CM2_ARRAY_PIPELINE_CLOCKED] = { CM2_ARRAY_PIPELINE_CLOCKED_ENTRY,
	    CM2_ARRAY_PIPELINE_CLOCKED_ENTRY + 1 },
};

_Static_assert(CM2_NITEMS(pipeline_entries) ==
    CM2_ARRAY_PIPELINE_FIELD_COUNT, "every pipeline field has its entries");
_Static_assert(CM2_ARRAY_PIPELINE_RDATA_ENTRY ==
    CM2_NITEMS(((array_section_pipeline_t *)NULL)->recent),
    "the outputs' entries are exactly the slots of recent[]");

/*
 * The values one index of a field's elements takes on this machine, the
 * one definition array_item_check() and the canonical walk share: chips,
 * rows and sections from 0 up to the machine's counts, entries those of
 * the field's pipeline slot, and an index the field does not use only 0.
 * index_bit is one of the CM2_ARRAY_USES_* bits; the kind and field must
 * name a field of the tables.
 */
array_index_range_t
array_field_index_range(const cm2_array_t *array, cm2_array_item_kind_t kind,
    uint32_t field, uint32_t index_bit)
{
	const cm2_array_field_info_t *info = cm2_array_field_info(kind, field);
	array_index_range_t range = { .first = 0, .end = 1 };

	if (info == NULL)
		cm2_fatal("item kind %d has no field %u", (int)kind, field);
	if ((info->uses & index_bit) == 0)
		return (range);
	switch (index_bit) {
	case CHIP:
		range.end = array->chips;
		return (range);
	case ROW:
		range.end = array->params.memory_bits;
		return (range);
	case SECTION:
		range.end = array->params.sections;
		return (range);
	case ENTRY:
		return (array_field_entries(kind, field));
	}
	cm2_fatal("0x%x names no one index", index_bit);
}

array_index_range_t
array_field_entries(cm2_array_item_kind_t kind, uint32_t field)
{
	const cm2_array_field_info_t *info = cm2_array_field_info(kind, field);

	if (info == NULL || (info->uses & ENTRY) == 0 ||
	    kind != CM2_ARRAY_ITEM_PIPELINE)
		cm2_fatal("item kind %d field %u has no entries", (int)kind,
		    field);
	return (pipeline_entries[field]);
}

static bool
index_in_range(uint32_t index, array_index_range_t range)
{
	return (index >= range.first && index < range.end);
}

/*
 * Check an item's kind, field and the indices its field uses against the
 * machine, and for a write, that the element is writable and the value
 * fits its width. Values the element's own writer refuses are its
 * writer's to check.
 */
cm2_status_t
array_item_check(const cm2_array_t *array, const cm2_array_item_t *item,
    bool writing, uint64_t value, cm2_error_t *error)
{
	const cm2_array_params_t *params = &array->params;
	array_index_range_t chips, rows, sections, entries;
	const cm2_array_field_info_t *info;
	const char *kind_name;
	uint32_t uses;

	info = cm2_array_field_info(item->kind, item->field);
	if (info == NULL)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "no element of kind %d has field %u", (int)item->kind,
		    item->field));
	kind_name = item_kinds[item->kind].name;
	uses = info->uses;
	chips = array_field_index_range(array, item->kind, item->field, CHIP);
	rows = array_field_index_range(array, item->kind, item->field, ROW);
	sections = array_field_index_range(array, item->kind, item->field,
	    SECTION);
	entries = array_field_index_range(array, item->kind, item->field,
	    ENTRY);

	/*
	 * Each index is checked only if the field uses it: the range of an
	 * unused index is 0 alone, but an item may hold any value there.
	 */
	if ((uses & CHIP) != 0 && !index_in_range(item->chip, chips))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "%s %s: chip %u is beyond the machine's %u chips",
		    kind_name, info->name, item->chip, array->chips));
	if ((uses & ROW) != 0 && !index_in_range(item->row, rows))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "%s %s: row %u is beyond the machine's %u rows",
		    kind_name, info->name, item->row, params->memory_bits));
	if ((uses & SECTION) != 0 && !index_in_range(item->section, sections))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "%s %s: section %u is beyond the machine's %u sections",
		    kind_name, info->name, item->section, params->sections));
	if ((uses & ENTRY) != 0 && !index_in_range(item->entry, entries))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "%s %s: entry %u does not hold this field", kind_name,
		    info->name, item->entry));

	if (!writing)
		return (CM2_OK);
	if (info->read_only)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "%s %s is read-only", kind_name, info->name));
	if (info->width < 64 && value >> info->width != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "%s %s: value 0x%llx is wider than %u bits", kind_name,
		    info->name, (unsigned long long)value, info->width));
	return (CM2_OK);
}

/*
 * The power-up value of an element (inference power-up-zero): zero, but a
 * memory word holds the zero word with valid ECC-mode check bits and a
 * serial number follows from the chip's kind.
 */
uint64_t
array_item_power_up(const cm2_array_t *array, const cm2_array_item_t *item)
{
	if (item->kind == CM2_ARRAY_ITEM_MEMORY &&
	    item->field == CM2_ARRAY_MEMORY_CHECK)
		return (ECC_ZERO_CHECK);
	if (item->kind == CM2_ARRAY_ITEM_CHIP &&
	    item->field == CM2_ARRAY_CHIP_SERIAL_NUMBER)
		return (array_chip_serial_number(
		    array->params.chip_kinds[item->chip]));
	return (0);
}

/* Find a field of a kind by its name. */
bool
array_field_find(cm2_array_item_kind_t kind, const char *name,
    size_t length, uint32_t *field)
{
	uint32_t count = cm2_array_field_count(kind);

	for (uint32_t f = 0; f < count; f++) {
		const char *candidate = item_kinds[kind].fields[f].name;

		if (strlen(candidate) == length &&
		    bcmp(candidate, name, length) == 0) {
			*field = f;
			return (true);
		}
	}
	return (false);
}

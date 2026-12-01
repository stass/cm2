/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The names test programs give field values, and the renderer that writes
 * bundles and elements as test-program lines. Every name here is one the
 * parser accepts.
 */

#include <ctype.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <cm2/array.h>
#include <cm2/bundle.h>

#include "array/array_impl.h"
#include "array/array_tables.h"
#include "array/program_syntax.h"
#include "core/internal.h"

#define SYMBOLS(table)	{ (table), CM2_NITEMS(table) }

/*
 * Flags 0-3 are carry, context, test and overflow in the 1991
 * definitions (manual 4.1); 4 and 5 are undefined [BETA p. 5]; 6 is the
 * router's and 7 reads 0.
 */
static const syntax_symbol_t flag_symbols[] = {
	{ "carry", 0 }, { "context", 1 }, { "test", 2 }, { "overflow", 3 },
	{ "flag4", 4 }, { "flag5", 5 }, { "com-e", 6 }, { "zero", 7 },
};

static const syntax_symbol_t write_enable_symbols[] = {
	{ "none", 0 }, { "hi-lo", 1 }, { "lo-on-odd", 2 },
};

static const syntax_symbol_t alu_sum_source_symbols[] = {
	{ "other", CM2_ARRAY_ALU_SUM_OTHER },
	{ "rug-read", CM2_ARRAY_ALU_SUM_RUG_READ },
};

static const syntax_symbol_t cond_source_symbols[] = {
	{ "other", CM2_ARRAY_COND_OTHER },
	{ "rug-read", CM2_ARRAY_COND_RUG_READ },
	{ "loadi-selected", CM2_ARRAY_COND_LOADI_SELECTED },
	{ "loadi-unmatched", CM2_ARRAY_COND_LOADI_UNMATCHED },
	{ "loadi-selected-same-word", CM2_ARRAY_COND_LOADI_SELECTED_SAME_WORD },
	{ "loadi-unmatched-same-word",
	    CM2_ARRAY_COND_LOADI_UNMATCHED_SAME_WORD },
};

static const syntax_symbol_t read_kind_symbols[] = {
	{ "none", CM2_ARRAY_READ_NONE },
	{ "driven", CM2_ARRAY_READ_DRIVEN },
	{ "undriven", CM2_ARRAY_READ_UNDRIVEN },
};

/* How a part is present, as a machine line's part keys name it. */
static const syntax_symbol_t part_state_symbols[] = {
	{ "absent", CM2_ARRAY_PART_ABSENT },
	{ "unmodeled", CM2_ARRAY_PART_UNMODELED },
	{ "modeled", CM2_ARRAY_PART_MODELED },
};

static const syntax_symbol_t chip_kind_symbols[] = {
	{ "beta", CM2_CHIP_BETA },
	{ "boxer", CM2_CHIP_BOXER },
	{ "stud", CM2_CHIP_STUD },
};

const syntax_symbols_t syntax_flags = SYMBOLS(flag_symbols);
const syntax_symbols_t syntax_write_enables = SYMBOLS(write_enable_symbols);
const syntax_symbols_t syntax_alu_sum_sources =
    SYMBOLS(alu_sum_source_symbols);
const syntax_symbols_t syntax_cond_sources = SYMBOLS(cond_source_symbols);
const syntax_symbols_t syntax_read_kinds = SYMBOLS(read_kind_symbols);
const syntax_symbols_t syntax_chip_kinds = SYMBOLS(chip_kind_symbols);
const syntax_symbols_t syntax_part_states = SYMBOLS(part_state_symbols);

const syntax_index_key_info_t syntax_index_keys[SYNTAX_INDEX_KEY_COUNT] = {
	[SYNTAX_KEY_CHIP] = { "chip", CM2_ARRAY_USES_CHIP },
	[SYNTAX_KEY_ROW] = { "row", CM2_ARRAY_USES_ROW },
	[SYNTAX_KEY_SECTION] = { "section", CM2_ARRAY_USES_SECTION },
	[SYNTAX_KEY_ENTRY] = { "entry", CM2_ARRAY_USES_ENTRY },
};

/* The packing of CM2_ARRAY_OUTPUTS_PACK() and CM2_ARRAY_RDATA_PACK(). */
static const syntax_packed_key_t outputs_keys[] = {
	{ "global", 0, 2, true, false, NULL },
	{ "error", 2, 2, true, false, NULL },
	{ "global-cycle", 4, 1, false, false, NULL },
	{ "read", 5, 2, false, false, &syntax_read_kinds },
	{ "read-data", 7, 16, false, true, NULL },
	{ "late-global", 23, 2, true, false, NULL },
};

static const syntax_packed_key_t rdata_keys[] = {
	{ "rdata", 0, 16, false, true, NULL },
	{ "rdata-undriven", 16, 1, false, false, NULL },
};

const syntax_packed_keys_t syntax_outputs_keys = {
	outputs_keys, CM2_NITEMS(outputs_keys)
};
const syntax_packed_keys_t syntax_rdata_keys = {
	rdata_keys, CM2_NITEMS(rdata_keys)
};

const char *const syntax_output_names[SYNTAX_OUTPUT_COUNT] = {
	[CM2_ARRAY_OUTPUT_GLOBAL] = "global",
	[CM2_ARRAY_OUTPUT_READ_DATA] = "read",
	[CM2_ARRAY_OUTPUT_ERROR] = "error",
	[CM2_ARRAY_OUTPUT_HALT] = "halt",
};

_Static_assert(CM2_ARRAY_OUTPUT_HALT + 1 == SYNTAX_OUTPUT_COUNT,
    "every sense output has a name");

const syntax_op_info_t syntax_ops[SYNTAX_OP_COUNT] = {
	[SYNTAX_OP_NOP] = { "nop", ARRAY_OP_NOP, false, 0 },
	[SYNTAX_OP_LOADA] = { "loada", ARRAY_OP_LOADA, false, 0 },
	[SYNTAX_OP_LOADB] = { "loadb", ARRAY_OP_LOADB, false, 0 },
	[SYNTAX_OP_STORE] = { "store", ARRAY_OP_STORE, false, 0 },
	[SYNTAX_OP_READ] = { "read", ARRAY_OP_READ, false, 0 },
	[SYNTAX_OP_LOADI] = { "loadi", ARRAY_OP_LOADI, false, 0 },
	[SYNTAX_OP_ROUTE] = { "route", ARRAY_OP_ROUTE, false, 0 },
	[SYNTAX_OP_RUG] = { "rug", ARRAY_OP_RUG, false, 0 },
	[SYNTAX_OP_RUG_W_C] = { "rug-w-c", ARRAY_OP_RUG, true,
	    ARRAY_RUG_W_C },
	[SYNTAX_OP_RUG_R_C] = { "rug-r-c", ARRAY_OP_RUG, true,
	    ARRAY_RUG_R_C },
	[SYNTAX_OP_RUG_W_A] = { "rug-w-a", ARRAY_OP_RUG, true,
	    ARRAY_RUG_W_A },
	[SYNTAX_OP_RUG_R_A] = { "rug-r-a", ARRAY_OP_RUG, true,
	    ARRAY_RUG_R_A },
	[SYNTAX_OP_RUG_NEWS] = { "rug-news", ARRAY_OP_RUG, true,
	    ARRAY_RUG_NEWS },
	[SYNTAX_OP_RUG_CUBE] = { "rug-cube", ARRAY_OP_RUG, true,
	    ARRAY_RUG_CUBE },
	[SYNTAX_OP_RAW] = { "raw", ARRAY_OP_NOP, false, 0 },
};

bool
syntax_lookup(const syntax_symbols_t *table, const char *name, size_t length,
    uint32_t *value)
{
	for (size_t i = 0; i < table->count; i++) {
		const char *candidate = table->symbols[i].name;

		if (strlen(candidate) == length &&
		    memcmp(candidate, name, length) == 0) {
			*value = table->symbols[i].value;
			return (true);
		}
	}
	return (false);
}

const char *
syntax_name(const syntax_symbols_t *table, uint32_t value)
{
	for (size_t i = 0; i < table->count; i++) {
		if (table->symbols[i].value == value)
			return (table->symbols[i].name);
	}
	return (NULL);
}

const syntax_symbols_t *
syntax_item_symbols(cm2_array_item_kind_t kind, uint32_t field)
{
	if (kind == CM2_ARRAY_ITEM_SECTION &&
	    field == CM2_ARRAY_SECTION_ALU_SUM_SOURCE)
		return (&syntax_alu_sum_sources);
	if (kind == CM2_ARRAY_ITEM_SECTION &&
	    field == CM2_ARRAY_SECTION_COND_SOURCE)
		return (&syntax_cond_sources);
	return (NULL);
}

/*
 * Whether the opcode name itself sets an INSTR field: rug-w-a and its
 * siblings set rw, ac and news, so a line of theirs does not name them.
 */
static bool
op_presets(syntax_op_t op, instr_field_id_t id)
{
	return (syntax_ops[op].rug_preset && (id == INSTR_RUG_RW ||
	    id == INSTR_RUG_AC || id == INSTR_RUG_NEWS));
}

/* Copy a field's name; the names come from cm2's tables, never input. */
static void
set_name(syntax_field_t *field, const char *name)
{
	if (snprintf(field->name, sizeof(field->name), "%s", name) >=
	    (int)sizeof(field->name))
		cm2_fatal("syntax field name %s is too long", name);
}

/* How the values of an INSTR field are named. */
static void
describe_instr_field(syntax_field_t *field, instr_field_id_t id)
{
	field->kind = SYNTAX_FIELD_INSTR;
	set_name(field, instr_fields[id].name);
	field->instr = id;
	field->width = instr_fields[id].width;
	field->hex = field->width >= 8;
	field->values = SYNTAX_VALUES_NUMBER;
	if (id == INSTR_LOADA_FLAGR || id == INSTR_LOADB_COND ||
	    id == INSTR_STORE_FLAGW) {
		field->values = SYNTAX_VALUES_SYMBOLS;
		field->symbols = &syntax_flags;
	}
	if (id == INSTR_RUG_REG)
		field->values = SYNTAX_VALUES_RUG_REGISTER;
}

/* How the values of a bundle field are named on a line of op. */
static void
describe_bundle_field(syntax_field_t *field, syntax_op_t op,
    bundle_field_id_t id)
{
	field->kind = SYNTAX_FIELD_BUNDLE;
	set_name(field, bundle_fields[id].program_name);
	field->bundle = id;
	field->width = bundle_fields[id].width;
	field->hex = field->width >= 8;
	field->values = SYNTAX_VALUES_NUMBER;
	if (id == BUNDLE_FIELD_ODD && syntax_ops[op].cm_op == ARRAY_OP_ROUTE &&
	    op != SYNTAX_OP_RAW)
		field->kind = SYNTAX_FIELD_ROUTE_ODD;
	if (id == BUNDLE_FIELD_WE_CNTL) {
		field->values = SYNTAX_VALUES_SYMBOLS;
		field->symbols = &syntax_write_enables;
	}
	if (id == BUNDLE_FIELD_SPRINT_OP) {
		field->values = SYNTAX_VALUES_SPRINT_NAMES;
		field->sprint_names = &sprint_op_names;
	}
	if (bundle_fields[id].code_count != 0)
		field->values = SYNTAX_VALUES_CODES;
}

/* How the values of an INSTR field of a SPRINT layout are named. */
static void
describe_sprint_field(syntax_field_t *field,
    const sprint_instr_field_t *sprint_field)
{
	field->kind = SYNTAX_FIELD_SPRINT_INSTR;
	set_name(field, sprint_field->name);
	field->sprint = sprint_field;
	field->width = sprint_field->width;
	field->hex = field->width >= 8;
	field->values = SYNTAX_VALUES_NUMBER;
	if (sprint_field->values != NULL) {
		field->values = SYNTAX_VALUES_SPRINT_NAMES;
		field->sprint_names = sprint_field->values;
	}
}

/*
 * The INSTR fields of a SPRINT operation's layout, appended to fields;
 * returns their count. A layout's fields are distinct bits of INSTR, so
 * there are at most SYNTAX_SPRINT_FIELDS_MAX.
 */
static size_t
sprint_layout_fields(uint32_t sprint_op, syntax_field_t *fields)
{
	size_t count = 0;

	for (size_t i = 0; i < sprint_instr_field_count; i++) {
		if (sprint_instr_fields[i].op != sprint_op)
			continue;
		if (count == SYNTAX_SPRINT_FIELDS_MAX)
			cm2_fatal("SPRINT operation %u names more than %d "
			    "INSTR fields", sprint_op,
			    SYNTAX_SPRINT_FIELDS_MAX);
		bzero(&fields[count], sizeof(fields[count]));
		describe_sprint_field(&fields[count], &sprint_instr_fields[i]);
		count++;
	}
	return (count);
}

/*
 * A mark bit's name: the member's name with each "_" as "-", "-", the
 * bit's name, all in lowercase.
 */
static void
describe_mark(syntax_field_t *field, bundle_recorder_id_t id,
    const cm2_bundle_member_t *member, unsigned int bit)
{
	char name[SYNTAX_NAME_MAX];

	if (snprintf(name, sizeof(name), "%s-%s", member->name,
	    member->bits[bit]) >= (int)sizeof(name))
		cm2_fatal("mark %s bit %u has too long a name", member->name,
		    bit);
	for (char *c = name; *c != '\0'; c++)
		*c = *c == '_' ? '-' : (char)tolower((unsigned char)*c);
	field->kind = SYNTAX_FIELD_MARK;
	set_name(field, name);
	field->recorder = id;
	field->bit = bit;
	field->width = 1;
	field->values = SYNTAX_VALUES_NUMBER;
}

void
syntax_sprint_op_field(syntax_op_t op, syntax_field_t *field)
{
	bzero(field, sizeof(*field));
	describe_bundle_field(field, op, BUNDLE_FIELD_SPRINT_OP);
}

size_t
syntax_line_fields(syntax_op_t op, uint32_t sprint_op, syntax_field_t *fields)
{
	size_t count = 0;

	if (op == SYNTAX_OP_RAW) {
		bzero(&fields[count], sizeof(fields[count]));
		fields[count].kind = SYNTAX_FIELD_RAW_OPCODE;
		set_name(&fields[count], "opcode");
		fields[count].width = 3;
		count++;
		bzero(&fields[count], sizeof(fields[count]));
		fields[count].kind = SYNTAX_FIELD_RAW_INSTR;
		set_name(&fields[count], "instr");
		fields[count].width = 16;
		fields[count].hex = true;
		count++;
	} else {
		for (int i = 0; i < INSTR_FIELD_COUNT; i++) {
			instr_field_id_t id = (instr_field_id_t)i;

			/* ROUTE's INSTR<15> is set through the odd field. */
			if ((int)instr_fields[id].op != syntax_ops[op].cm_op ||
			    id == INSTR_ROUTE_ODD || op_presets(op, id))
				continue;
			bzero(&fields[count], sizeof(fields[count]));
			describe_instr_field(&fields[count], id);
			count++;
		}
		/* An opcode that reads no INSTR bit leaves it to SPRINT. */
		if (count == 0)
			count = sprint_layout_fields(sprint_op, fields);
	}
	for (int i = 0; i < BUNDLE_FIELD_COUNT; i++) {
		if (bundle_fields[i].program_name == NULL)
			continue;
		bzero(&fields[count], sizeof(fields[count]));
		describe_bundle_field(&fields[count], op, (bundle_field_id_t)i);
		count++;
	}
	for (int id = 0; id < BUNDLE_RECORDER_COUNT; id++) {
		const cm2_bundle_member_t *member =
		    bundle_recorder_member((bundle_recorder_id_t)id);

		if (member == NULL || member->bits == NULL ||
		    member->nbits != bundle_recorders[id].nbits ||
		    member->nbits > 32)
			cm2_fatal("mark %s does not match its member",
			    bundle_recorders[id].member);
		for (unsigned int bit = 0; bit < member->nbits; bit++) {
			bzero(&fields[count], sizeof(fields[count]));
			describe_mark(&fields[count], (bundle_recorder_id_t)id,
			    member, bit);
			count++;
		}
	}
	return (count);
}

void
syntax_line_start(syntax_op_t op, cm2_section_record_t *record)
{
	uint8_t rug_op = syntax_ops[op].rug_op;

	record->fields.cm_op = syntax_ops[op].cm_op;
	record->fields.instr = 0;
	if (!syntax_ops[op].rug_preset)
		return;
	record->fields.instr = instr_put(record->fields.instr, INSTR_RUG_RW,
	    rug_op & 1);
	record->fields.instr = instr_put(record->fields.instr, INSTR_RUG_AC,
	    (rug_op >> 1) & 1);
	record->fields.instr = instr_put(record->fields.instr,
	    INSTR_RUG_NEWS, (rug_op >> 2) & 1);
}

uint32_t
syntax_field_get(const syntax_field_t *field,
    const cm2_section_record_t *record)
{
	switch (field->kind) {
	case SYNTAX_FIELD_INSTR:
		return (instr_get(record->fields.instr, field->instr));
	case SYNTAX_FIELD_BUNDLE:
	case SYNTAX_FIELD_ROUTE_ODD:
		return (bundle_field_get(record, field->bundle));
	case SYNTAX_FIELD_RAW_OPCODE:
		return (record->fields.cm_op);
	case SYNTAX_FIELD_RAW_INSTR:
		return (record->fields.instr);
	case SYNTAX_FIELD_MARK:
		return (bundle_recorder_get(record, field->recorder) >>
		    field->bit & 1);
	case SYNTAX_FIELD_SPRINT_INSTR:
		return ((uint32_t)record->fields.instr >> field->sprint->shift &
		    ((UINT32_C(1) << field->width) - 1));
	}
	cm2_fatal("syntax field kind %d out of range", (int)field->kind);
}

void
syntax_field_set(const syntax_field_t *field, cm2_section_record_t *record,
    uint32_t value)
{
	uint32_t mask;

	switch (field->kind) {
	case SYNTAX_FIELD_INSTR:
		record->fields.instr = instr_put(record->fields.instr,
		    field->instr, (uint16_t)value);
		return;
	case SYNTAX_FIELD_ROUTE_ODD:
		record->fields.instr = instr_put(record->fields.instr,
		    INSTR_ROUTE_ODD, (uint16_t)value);
		bundle_field_set(record, field->bundle, value);
		return;
	case SYNTAX_FIELD_BUNDLE:
		bundle_field_set(record, field->bundle, value);
		return;
	case SYNTAX_FIELD_RAW_OPCODE:
		record->fields.cm_op = (uint8_t)value;
		return;
	case SYNTAX_FIELD_RAW_INSTR:
		record->fields.instr = (uint16_t)value;
		return;
	case SYNTAX_FIELD_MARK:
		bundle_recorder_set(record, field->recorder,
		    (bundle_recorder_get(record, field->recorder) &
		    ~(UINT32_C(1) << field->bit)) | (value & 1) << field->bit);
		return;
	case SYNTAX_FIELD_SPRINT_INSTR:
		mask = (UINT32_C(1) << field->width) - 1;
		record->fields.instr = (uint16_t)((record->fields.instr &
		    ~(mask << field->sprint->shift)) |
		    (value & mask) << field->sprint->shift);
		return;
	}
	cm2_fatal("syntax field kind %d out of range", (int)field->kind);
}

const char *
syntax_field_value_name(const syntax_field_t *field, uint32_t value)
{
	const bundle_field_t *bundle_field;

	switch (field->values) {
	case SYNTAX_VALUES_NUMBER:
		return (NULL);
	case SYNTAX_VALUES_SYMBOLS:
		return (syntax_name(field->symbols, value));
	case SYNTAX_VALUES_RUG_REGISTER:
		return (value < RUG_REG_COUNT ? rug_registers[value].name :
		    NULL);
	case SYNTAX_VALUES_CODES:
		bundle_field = &bundle_fields[field->bundle];
		for (size_t c = 0; c < bundle_field->code_count; c++) {
			if (bundle_field->codes[c].code == value)
				return (bundle_field->codes[c].name);
		}
		return (NULL);
	case SYNTAX_VALUES_SPRINT_NAMES:
		return (value < field->sprint_names->count ?
		    field->sprint_names->names[value] : NULL);
	}
	cm2_fatal("syntax value kind %d out of range", (int)field->values);
}

bool
syntax_field_value_lookup(const syntax_field_t *field, const char *name,
    size_t length, uint32_t *value)
{
	const bundle_field_t *bundle_field;
	uint8_t reg;

	switch (field->values) {
	case SYNTAX_VALUES_NUMBER:
		return (false);
	case SYNTAX_VALUES_SYMBOLS:
		return (syntax_lookup(field->symbols, name, length, value));
	case SYNTAX_VALUES_RUG_REGISTER:
		if (!rug_register_find(name, length, &reg))
			return (false);
		*value = reg;
		return (true);
	case SYNTAX_VALUES_CODES:
		bundle_field = &bundle_fields[field->bundle];
		for (size_t c = 0; c < bundle_field->code_count; c++) {
			const char *code = bundle_field->codes[c].name;

			if (strlen(code) == length &&
			    memcmp(code, name, length) == 0) {
				*value = bundle_field->codes[c].code;
				return (true);
			}
		}
		return (false);
	case SYNTAX_VALUES_SPRINT_NAMES:
		for (uint32_t v = 0; v < field->sprint_names->count; v++) {
			const char *candidate = field->sprint_names->names[v];

			if (candidate != NULL && strlen(candidate) == length &&
			    memcmp(candidate, name, length) == 0) {
				*value = v;
				return (true);
			}
		}
		return (false);
	}
	cm2_fatal("syntax value kind %d out of range", (int)field->values);
}

/*
 * The record a line of op makes from the record's own values of the
 * line's fields, over base: the opcode name's start, then each field set.
 * This is the parser's own construction.
 */
static cm2_section_record_t
rebuilt_record(syntax_op_t op, const syntax_field_t *fields, size_t count,
    const cm2_section_record_t *base, const cm2_section_record_t *record)
{
	cm2_section_record_t rebuilt = *base;

	syntax_line_start(op, &rebuilt);
	for (size_t f = 0; f < count; f++)
		syntax_field_set(&fields[f], &rebuilt,
		    syntax_field_get(&fields[f], record));
	return (rebuilt);
}

/*
 * Whether a line of op gives the record's named fields exactly: rebuilt
 * over the record itself, the record comes back. This covers every rule
 * a line follows (the bits no field names, the RUG bits the name presets,
 * ROUTE's odd setting INSTR<15>) without listing them.
 */
static bool
line_reproduces(syntax_op_t op, const syntax_field_t *fields, size_t count,
    const cm2_section_record_t *record)
{
	cm2_section_record_t rebuilt = rebuilt_record(op, fields, count,
	    record, record);

	return (cm2_cycle_fields_equal(&rebuilt.fields, &record->fields));
}

/*
 * Whether the line names the whole record: rebuilt over the zero record,
 * the record comes back. A record with a field no name covers does not.
 * Every mark bit has a name, so the masks always come back.
 */
static bool
line_names_all(syntax_op_t op, const syntax_field_t *fields, size_t count,
    const cm2_section_record_t *record)
{
	cm2_section_record_t zero, rebuilt;

	bzero(&zero, sizeof(zero));
	rebuilt = rebuilt_record(op, fields, count, &zero, record);
	return (cm2_cycle_fields_equal(&rebuilt.fields, &record->fields) &&
	    rebuilt.chip_select == record->chip_select);
}

/*
 * The SPRINT operation whose INSTR names a bundle's line takes: the first
 * clocked section's, which the line writes as its plain sprint-op= and
 * the parser reads back as the line's layout.
 */
static uint32_t
line_sprint_op(const cm2_bundle_t *bundle)
{
	uint32_t first = array_next_clocked(bundle->clocked, 0);

	if (first == CM2_ARRAY_MAX_SECTIONS)
		return (0);
	return (bundle->section[first].fields.sprint_op);
}

/*
 * The opcode name a bundle's line takes: the first, a RUG name with its
 * preset before plain rug, whose line reproduces every clocked section's
 * record; raw, which reproduces any record, when none does.
 */
static syntax_op_t
line_op(const cm2_bundle_t *bundle)
{
	syntax_field_t fields[SYNTAX_LINE_FIELDS_MAX];
	uint32_t sprint_op = line_sprint_op(bundle);

	for (int preset = 1; preset >= 0; preset--) {
		for (int o = 0; o < SYNTAX_OP_COUNT; o++) {
			syntax_op_t op = (syntax_op_t)o;
			size_t count;
			bool reproduces = true;

			if (op == SYNTAX_OP_RAW ||
			    syntax_ops[op].rug_preset != (preset != 0))
				continue;
			count = syntax_line_fields(op, sprint_op, fields);
			ARRAY_FOREACH_CLOCKED(s, bundle->clocked)
				reproduces = reproduces && line_reproduces(op,
				    fields, count, &bundle->section[s]);
			if (reproduces)
				return (op);
		}
	}
	return (SYNTAX_OP_RAW);
}

/*
 * Write " name=value", or " name.s=value" for one section (section >= 0);
 * false for a value of a coded field that has no name, which is left out.
 */
static bool
render_value(FILE *stream, const syntax_field_t *field, int section,
    uint32_t value)
{
	const char *name = syntax_field_value_name(field, value);

	if (field->values == SYNTAX_VALUES_CODES && name == NULL)
		return (false);
	fprintf(stream, " %s", field->name);
	if (section >= 0)
		fprintf(stream, ".%d", section);
	if (name != NULL)
		fprintf(stream, "=%s", name);
	else if (field->hex)
		fprintf(stream, "=0x%x", value);
	else
		fprintf(stream, "=%u", value);
	return (true);
}

/* Whether every clocked section's record holds the same value of a field. */
static bool
field_agrees(const syntax_field_t *field, const cm2_bundle_t *bundle,
    uint32_t first)
{
	uint32_t plain = syntax_field_get(field, &bundle->section[first]);

	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		if (syntax_field_get(field, &bundle->section[s]) != plain)
			return (false);
	}
	return (true);
}

/*
 * A coded field whose clocked sections differ. A coded field has no name
 * for "no code", so the code is named, with its section's suffix, in
 * each clocked section that has one. False when a code has no name.
 */
static bool
render_coded_field(FILE *stream, const syntax_field_t *field,
    const cm2_bundle_t *bundle)
{
	bool named = true;

	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		uint32_t value = syntax_field_get(field, &bundle->section[s]);

		if (value != 0 && !render_value(stream, field, (int)s, value))
			named = false;
	}
	return (named);
}

/*
 * Any other field: the first clocked section's value as the plain value,
 * left out when it is 0, then the value of each later clocked section
 * that differs, with that section's suffix. False when a value has no
 * name.
 */
static bool
render_plain_field(FILE *stream, const syntax_field_t *field,
    const cm2_bundle_t *bundle, uint32_t first)
{
	uint32_t plain = syntax_field_get(field, &bundle->section[first]);
	bool named = true;

	if (plain != 0 && !render_value(stream, field, -1, plain))
		named = false;
	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		uint32_t value = syntax_field_get(field, &bundle->section[s]);

		if (s != first && value != plain &&
		    !render_value(stream, field, (int)s, value))
			named = false;
	}
	return (named);
}

/*
 * The bundle's line: its opcode name, its mask where it is not every
 * section, then each field of the line, relative to the first clocked
 * section's record, and a comment when some value has no name. The mask
 * names at least one section, as the array and the parser require.
 */
void
syntax_render_bundle(FILE *stream, const cm2_bundle_t *bundle,
    uint32_t sections)
{
	syntax_field_t fields[SYNTAX_LINE_FIELDS_MAX];
	syntax_op_t op = line_op(bundle);
	size_t count = syntax_line_fields(op, line_sprint_op(bundle), fields);
	uint32_t every = (1U << sections) - 1;
	uint32_t first = array_next_clocked(bundle->clocked, 0);
	bool unnamed_fields = false;

	fputs(syntax_ops[op].name, stream);
	if (bundle->clocked != every)
		fprintf(stream, " " SYNTAX_CLOCKED_KEY "=%u", bundle->clocked);
	if (first == CM2_ARRAY_MAX_SECTIONS)
		return;
	for (size_t f = 0; f < count; f++) {
		const syntax_field_t *field = &fields[f];
		bool named;

		if (field->values == SYNTAX_VALUES_CODES &&
		    !field_agrees(field, bundle, first))
			named = render_coded_field(stream, field, bundle);
		else
			named = render_plain_field(stream, field, bundle, first);
		if (!named)
			unnamed_fields = true;
	}

	/* What no name covers: the record rebuilt from the line differs. */
	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		if (!line_names_all(op, fields, count, &bundle->section[s]))
			unnamed_fields = true;
	}
	if (unnamed_fields)
		fputs(SYNTAX_UNNAMED_COMMENT, stream);
}

/* The written item's target, as the init line names it. */
static void
render_written_target(FILE *stream, cm2_array_written_t item)
{
	const char *kind = cm2_array_item_kind_name(array_written_kind(item));

	if (item == CM2_ARRAY_WRITTEN_MEMORY)
		fputs(kind, stream);
	else
		fprintf(stream, "%s %s", kind, cm2_array_field_info(
		    CM2_ARRAY_ITEM_WRITTEN, item)->name);
}

/* " key=index" for each index of uses, in the order of the key table. */
static void
render_indices(FILE *stream, const cm2_array_item_t *item, uint8_t uses)
{
	const uint32_t index[SYNTAX_INDEX_KEY_COUNT] = {
		[SYNTAX_KEY_CHIP] = item->chip,
		[SYNTAX_KEY_ROW] = item->row,
		[SYNTAX_KEY_SECTION] = item->section,
		[SYNTAX_KEY_ENTRY] = item->entry,
	};

	for (int k = 0; k < SYNTAX_INDEX_KEY_COUNT; k++) {
		if ((uses & syntax_index_keys[k].uses) != 0)
			fprintf(stream, " %s=%" PRIu32,
			    syntax_index_keys[k].name, index[k]);
	}
}

/* " name=value", by name where the value has one. */
static void
render_key(FILE *stream, const char *name, uint64_t value,
    const syntax_symbols_t *symbols, bool hex)
{
	const char *symbol = symbols != NULL ?
	    syntax_name(symbols, (uint32_t)value) : NULL;

	if (symbol != NULL)
		fprintf(stream, " %s=%s", name, symbol);
	else if (hex)
		fprintf(stream, " %s=0x%" PRIx64, name, value);
	else
		fprintf(stream, " %s=%" PRIu64, name, value);
}

/* Each field packed into value, as the key table describes it. */
static void
render_packed(FILE *stream, const syntax_packed_keys_t *keys,
    uint64_t value)
{
	for (size_t k = 0; k < keys->count; k++) {
		const syntax_packed_key_t *key = &keys->keys[k];
		uint64_t field = (value >> key->shift) &
		    ((UINT64_C(1) << key->width) - 1);

		render_key(stream, key->name, field, key->symbols, key->hex);
	}
}

void
syntax_render_init(FILE *stream, const cm2_array_t *array,
    const cm2_array_item_t *item, uint64_t value)
{
	const cm2_array_field_info_t *info =
	    cm2_array_field_info(item->kind, item->field);
	const char *kind = cm2_array_item_kind_name(item->kind);
	cm2_array_item_t word = *item;

	fprintf(stream, "init %s", kind);
	switch (item->kind) {
	case CM2_ARRAY_ITEM_MEMORY:
		/* Both fields of the word, the other read from the array. */
		render_indices(stream, item, info->uses);
		for (uint32_t f = 0; f < CM2_ARRAY_MEMORY_FIELD_COUNT; f++) {
			word.field = f;
			render_key(stream, cm2_array_field_info(item->kind,
			    f)->name, f == item->field ? value :
			    array_read_item(array, &word), NULL, true);
		}
		break;
	case CM2_ARRAY_ITEM_PLANE:
		fprintf(stream, " %s", info->name);
		render_indices(stream, item, info->uses);
		render_key(stream, SYNTAX_VALUE_KEY, value, NULL, true);
		break;
	case CM2_ARRAY_ITEM_CHIP:
	case CM2_ARRAY_ITEM_SECTION:
	case CM2_ARRAY_ITEM_COUNTER:
		render_indices(stream, item, info->uses);
		render_key(stream, info->name, value,
		    syntax_item_symbols(item->kind, item->field),
		    item->kind != CM2_ARRAY_ITEM_COUNTER);
		break;
	case CM2_ARRAY_ITEM_WRITTEN:
		fputc(' ', stream);
		render_written_target(stream, (cm2_array_written_t)item->field);
		render_indices(stream, item, info->uses);
		render_key(stream, SYNTAX_VALUE_KEY, value, NULL, false);
		break;
	case CM2_ARRAY_ITEM_PIPELINE:
		/*
		 * The entry of the read-data register and of the count is
		 * implied by their keys.
		 */
		if (item->field == CM2_ARRAY_PIPELINE_RDATA) {
			render_indices(stream, item,
			    info->uses & ~CM2_ARRAY_USES_ENTRY);
			render_packed(stream, &syntax_rdata_keys, value);
		} else if (item->field == CM2_ARRAY_PIPELINE_CLOCKED) {
			render_indices(stream, item,
			    info->uses & ~CM2_ARRAY_USES_ENTRY);
			render_key(stream, info->name, value, NULL, false);
		} else {
			render_indices(stream, item, info->uses);
			render_packed(stream, &syntax_outputs_keys, value);
		}
		break;
	case CM2_ARRAY_ITEM_KIND_COUNT:
		cm2_fatal("item kind %d has no init line", (int)item->kind);
	}
	fputc('\n', stream);
}

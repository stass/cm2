/* SPDX-License-Identifier: BSD-2-Clause */

/* The SPRINT tests' rig (sprint_rig.h). */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/bundle.h>

#include "array/array_impl.h"
#include "array/array_tables.h"
#include "array/array_types.h"
#include "core/schema.h"
#include "support/sprint_rig.h"

cm2_status_t
sprint_rig_open(sprint_rig_t *rig, uint32_t processors, uint32_t memory_bits,
    uint32_t sections, cm2_sprint_t version, cm2_fastpath_set_t fastpaths,
    cm2_error_t *error)
{
	return (sprint_rig_open_fpu(rig, processors, memory_bits, sections,
	    version, CM2_FPU_NONE, fastpaths, error));
}

static cm2_status_t
open_machine(sprint_rig_t *rig, uint32_t processors, uint32_t memory_bits,
    uint32_t sections, cm2_sprint_t version, cm2_fpu_t fpu, bool strict,
    cm2_fastpath_set_t fastpaths, cm2_error_t *error)
{
	array_gen_shape_t shape;

	bzero(rig, sizeof(*rig));
	bzero(&shape, sizeof(shape));
	shape.processors = processors;
	shape.memory_bits = memory_bits;
	shape.sections = sections;
	shape.first_chip = 0;
	shape.chip_kind = CM2_CHIP_BETA;
	shape.strict = strict;
	rig->version = version;
	rig->fpu = fpu;
	rig->processors = processors;
	rig->memory_bits = memory_bits;
	rig->sections = sections;
	rig->fastpaths = fastpaths;
	rig->strict = strict;
	rig->clocked = (uint8_t)((1U << sections) - 1);
	return (array_gen_machine_create_sprint_fpu(&rig->machine, &shape,
	    version, fpu, fastpaths, error));
}

cm2_status_t
sprint_rig_open_fpu(sprint_rig_t *rig, uint32_t processors,
    uint32_t memory_bits, uint32_t sections, cm2_sprint_t version,
    cm2_fpu_t fpu, cm2_fastpath_set_t fastpaths, cm2_error_t *error)
{
	return (open_machine(rig, processors, memory_bits, sections, version,
	    fpu, false, fastpaths, error));
}

cm2_status_t
sprint_rig_open_strict_fpu(sprint_rig_t *rig, uint32_t processors,
    uint32_t memory_bits, uint32_t sections, cm2_sprint_t version,
    cm2_fpu_t fpu, cm2_fastpath_set_t fastpaths, cm2_error_t *error)
{
	return (open_machine(rig, processors, memory_bits, sections, version,
	    fpu, true, fastpaths, error));
}

void
sprint_rig_close(sprint_rig_t *rig)
{
	array_gen_machine_destroy(&rig->machine);
}

/* A saved form being written, into a buffer of the form's longest. */
typedef struct saved_form {
	uint8_t	*bytes;
	size_t	 length;
	size_t	 size;
} saved_form_t;

static void
saved_form_sink(void *self, const uint8_t *bytes, size_t length)
{
	saved_form_t *form = self;

	if (length > form->size - form->length) {
		form->length = form->size + 1;	/* overflowed */
		return;
	}
	memcpy(form->bytes + form->length, bytes, length);
	form->length += length;
}

/* A copy of the array's canonical state into another rig's array. */
typedef struct item_copy {
	sprint_rig_t	*to;
	cm2_error_t	*error;
	cm2_status_t	 status;	/* the first failed restore's */
} item_copy_t;

/* Restore one element into the copy; a refusal stops the walk. */
static bool
copy_array_item(void *self, const cm2_array_item_t *item, uint64_t value)
{
	item_copy_t *copy = self;

	copy->status = cm2_array_restore(copy->to->machine.array, item, value,
	    copy->error);
	return (copy->status == CM2_OK);
}

/*
 * Copy the machine of from, as it stands, into to, a fresh machine of the
 * same configuration: the array's canonical state, clocks included, and
 * then the part from its saved form, taken through its schema hooks as a
 * snapshot takes it. The inference record is not copied. from is
 * observed first, so nothing is left queued in it.
 */
static cm2_status_t
copy_machine_state(sprint_rig_t *from, sprint_rig_t *to, cm2_error_t *error)
{
	uint64_t clocks[CM2_ARRAY_MAX_SECTIONS];
	saved_form_t form = { NULL, 0, 0 };
	cm2_schema_writer_t writer = { saved_form_sink, &form };
	item_copy_t copy = { to, error, CM2_OK };
	cm2_array_view_t view;
	const void *self = NULL;
	cm2_status_t status;

	status = cm2_array_observe(from->machine.array, CM2_ARRAY_NOW, &view,
	    error);
	if (status == CM2_OK)
		status = array_part_settled_at(&view, CM2_ARRAY_PART_SPRINT,
		    &self, error);
	if (status != CM2_OK)
		return (status);
	form.size = sprint_part_ops.max_bytes(self);
	form.bytes = malloc(form.size == 0 ? 1 : form.size);
	if (form.bytes == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM, "sprint rig: no "
		    "memory for a saved form"));
	sprint_part_ops.encode(self, &writer);
	if (form.length > form.size) {
		free(form.bytes);
		return (cm2_error_set(error, CM2_ERR_INTERNAL, "sprint rig: "
		    "the saved form passed its longest"));
	}

	/* The array's own state, clocks included, before the part's. */
	if (!array_canonical_state(from->machine.array, copy_array_item,
	    &copy, ARRAY_STATE_CHANGED_ONLY)) {
		free(form.bytes);
		return (copy.status);
	}
	bzero(clocks, sizeof(clocks));
	for (uint32_t s = 0; s < from->sections; s++) {
		cm2_array_item_t item;

		bzero(&item, sizeof(item));
		item.kind = CM2_ARRAY_ITEM_PIPELINE;
		item.field = CM2_ARRAY_PIPELINE_CLOCKED;
		item.section = s;
		item.entry = CM2_ARRAY_PIPELINE_CLOCKED_ENTRY;
		(void)cm2_array_read(&view, &item, &clocks[s], NULL);
	}
	status = sprint_part_ops.restore(to->machine.sprint, clocks,
	    form.bytes, form.length, error);
	free(form.bytes);
	return (status);
}

/* A fresh machine of the rig's configuration, opened at copy. */
static cm2_status_t
open_like(const sprint_rig_t *rig, sprint_rig_t *copy, cm2_error_t *error)
{
	return (open_machine(copy, rig->processors, rig->memory_bits,
	    rig->sections, rig->version, rig->fpu, rig->strict,
	    rig->fastpaths, error));
}

/*
 * The rig's state, record included, in a fresh machine of its
 * configuration, strict as asked, at copy; nothing is left open on
 * failure. The copy observed the rig, so nothing is queued in it.
 */
static cm2_status_t
copy_into(sprint_rig_t *rig, bool strict, sprint_rig_t *copy,
    cm2_error_t *error)
{
	cm2_status_t status;

	status = open_machine(copy, rig->processors, rig->memory_bits,
	    rig->sections, rig->version, rig->fpu, strict, rig->fastpaths,
	    error);
	if (status != CM2_OK)
		return (status);
	status = copy_machine_state(rig, copy, error);
	if (status != CM2_OK) {
		sprint_rig_close(copy);
		return (status);
	}
	status = array_gen_copy_inferences(rig->machine.array,
	    copy->machine.array, error);
	if (status != CM2_OK)
		sprint_rig_close(copy);
	return (status);
}

cm2_status_t
sprint_rig_copy(sprint_rig_t *rig, sprint_rig_t *copy, cm2_error_t *error)
{
	return (copy_into(rig, rig->strict, copy, error));
}

cm2_status_t
sprint_rig_copy_strict(sprint_rig_t *rig, sprint_rig_t *copy,
    cm2_error_t *error)
{
	return (copy_into(rig, true, copy, error));
}

bool
sprint_rig_differ(sprint_rig_t *a, sprint_rig_t *b, char *difference,
    size_t size)
{
	array_gen_rows_t rows;

	bzero(&rows, sizeof(rows));
	return (array_gen_differ(&a->machine, &b->machine, true, &rows,
	    difference, size));
}

cm2_status_t
sprint_rig_restorable(sprint_rig_t *rig, cm2_error_t *error)
{
	char difference[CM2_ERROR_MESSAGE_MAX];
	sprint_rig_t copy;
	cm2_status_t status;

	status = sprint_rig_copy(rig, &copy, error);
	if (status != CM2_OK)
		return (status);
	if (sprint_rig_differ(rig, &copy, difference, sizeof(difference)))
		status = cm2_error_set(error, CM2_ERR_INTERNAL, "sprint rig: "
		    "the restored copy differs: %s", difference);
	sprint_rig_close(&copy);
	return (status);
}

uint64_t
sprint_rig_clocked(sprint_rig_t *rig, uint32_t section)
{
	cm2_array_item_t item;
	cm2_array_view_t view;
	uint64_t clocked;

	bzero(&item, sizeof(item));
	item.kind = CM2_ARRAY_ITEM_PIPELINE;
	item.field = CM2_ARRAY_PIPELINE_CLOCKED;
	item.section = section;
	item.entry = CM2_ARRAY_PIPELINE_CLOCKED_ENTRY;
	if (cm2_array_observe(rig->machine.array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK)
		return (UINT64_MAX);
	if (cm2_array_read(&view, &item, &clocked, NULL) != CM2_OK)
		return (UINT64_MAX);
	return (clocked);
}

/*
 * The array holds pointers into the rig's machine, so the machine cannot
 * move: its state goes out to a machine parked on the heap, the rig's
 * machine is rebuilt in place, and the state comes back. Both copies are
 * checked: sprint_rig_restorable() first checks a copy made as the parked
 * one is, record included, against the rig, and the rebuilt rig, whose
 * record is empty as the parked machine's is, must not differ from it.
 */
void
sprint_rig_renew(sprint_rig_t *rig)
{
	char difference[CM2_ERROR_MESSAGE_MAX];
	array_gen_rows_t rows;
	sprint_rig_t *parked;
	cm2_error_t error = { 0 };
	cm2_status_t status;

	parked = malloc(sizeof(*parked));
	if (parked == NULL) {
		fprintf(stderr, "sprint_rig_renew: no memory for a machine\n");
		abort();
	}
	status = sprint_rig_restorable(rig, &error);
	if (status == CM2_OK)
		status = open_like(rig, parked, &error);
	if (status == CM2_OK)
		status = copy_machine_state(rig, parked, &error);
	if (status == CM2_OK) {
		sprint_rig_close(rig);
		status = open_like(parked, rig, &error);
	}
	if (status == CM2_OK)
		status = copy_machine_state(parked, rig, &error);
	bzero(&rows, sizeof(rows));
	if (status == CM2_OK && array_gen_differ(&parked->machine,
	    &rig->machine, true, &rows, difference, sizeof(difference)))
		status = cm2_error_set(&error, CM2_ERR_INTERNAL, "the rebuilt "
		    "machine differs: %s", difference);
	if (status != CM2_OK) {
		fprintf(stderr, "sprint_rig_renew: %s\n", error.message);
		abort();
	}
	sprint_rig_close(parked);
	free(parked);
}

uint16_t
sprint_rig_sop(sprint_rig_sop_fields_t f)
{
	return ((uint16_t)((f.fb_read & 1) | (f.sb_write & 1) << 1 |
	    (f.sb_pc & 3) << 2 | (f.fb_device & 7) << 4 | (f.fb_pc & 3) << 7 |
	    (f.mb_read & 1) << 10 | (f.mb_pc & 3) << 11 |
	    (f.mb_device & 7) << 13));
}

uint16_t
sprint_rig_isop(sprint_rig_isop_fields_t f)
{
	return ((uint16_t)((f.odd & 1) | (f.offset_device & 7) << 4 |
	    (f.offset_pc & 3) << 7 | (f.mb_read & 1) << 10 |
	    (f.mb_pc & 3) << 11 | (f.mb_device & 7) << 13));
}

uint16_t
sprint_rig_rug(bool read, uint32_t reg, bool mb_enable)
{
	return ((uint16_t)((read ? 1U : 0U) | (reg & 0xf) << 1 |
	    (mb_enable ? 0x20U : 0U)));
}

cm2_bundle_t
sprint_rig_bundle(const sprint_rig_t *rig, uint32_t op, uint32_t instr,
    uint32_t maddr, uint8_t we_cntl)
{
	cm2_bundle_t bundle;

	bzero(&bundle, sizeof(bundle));
	bundle.clocked = rig->clocked;
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++) {
		cm2_cycle_fields_t *fields = &bundle.section[s].fields;

		fields->cm_op = ARRAY_OP_NOP;
		fields->sprint_op = (uint8_t)op;
		fields->instr = (uint16_t)instr;
		fields->maddr = maddr;
		fields->we_cntl = we_cntl;
	}
	cm2_bundle_set_one_group(&bundle);
	return (bundle);
}

void
sprint_rig_set_fpu(cm2_bundle_t *bundle, bool ld_stat, bool dynamic,
    uint32_t fp_instr)
{
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++) {
		cm2_cycle_fields_t *fields = &bundle->section[s].fields;

		fields->fp_ld_stat = ld_stat;
		fields->fp_dynamic = dynamic;
		fields->fp_instr = fp_instr & 0xffffff;
	}
}

cm2_status_t
sprint_rig_run(sprint_rig_t *rig, const cm2_bundle_t *bundle,
    cm2_error_t *error)
{
	cm2_array_issued_t issued;

	return (sprint_rig_run_marked(rig, bundle, &issued, error));
}

cm2_status_t
sprint_rig_run_marked(sprint_rig_t *rig, const cm2_bundle_t *bundle,
    cm2_array_issued_t *issued, cm2_error_t *error)
{
	cm2_array_view_t view;
	cm2_status_t status;

	status = cm2_array_issue(rig->machine.array, bundle, issued, error);
	if (status == CM2_OK)
		status = cm2_array_observe(rig->machine.array, CM2_ARRAY_NOW,
		    &view, error);
	return (status);
}

cm2_status_t
sprint_rig_word(sprint_rig_t *rig, uint32_t op, uint32_t instr,
    uint32_t maddr, uint8_t we_cntl, cm2_error_t *error)
{
	cm2_bundle_t bundle = sprint_rig_bundle(rig, op, instr, maddr,
	    we_cntl);

	return (sprint_rig_run(rig, &bundle, error));
}

cm2_status_t
sprint_rig_fpu_word(sprint_rig_t *rig, uint32_t op, uint32_t instr,
    bool ld_stat, bool dynamic, uint32_t fp_instr, cm2_error_t *error)
{
	cm2_bundle_t bundle = sprint_rig_bundle(rig, op, instr, 0, 0);

	sprint_rig_set_fpu(&bundle, ld_stat, dynamic, fp_instr);
	return (sprint_rig_run(rig, &bundle, error));
}

cm2_status_t
sprint_rig_load_bypass(sprint_rig_t *rig, uint32_t value, cm2_error_t *error)
{
	cm2_status_t status;

	status = sprint_rig_word(rig, SPRINT_RIG_LBL, value & 0xffff, 0, 0,
	    error);
	if (status == CM2_OK)
		status = sprint_rig_word(rig, SPRINT_RIG_LBH, value >> 16, 0, 0,
		    error);
	return (status);
}

cm2_status_t
sprint_rig_write_register(sprint_rig_t *rig, uint32_t reg, uint32_t value,
    cm2_error_t *error)
{
	cm2_status_t status;

	status = sprint_rig_load_bypass(rig, value, error);
	if (status == CM2_OK)
		status = sprint_rig_word(rig, SPRINT_RIG_RUG,
		    sprint_rig_rug(false, reg, false), 0, 0, error);
	return (status);
}

cm2_status_t
sprint_rig_read_register(sprint_rig_t *rig, uint32_t reg, cm2_error_t *error)
{
	return (sprint_rig_word(rig, SPRINT_RIG_RUG, sprint_rig_rug(true, reg,
	    false), 0, 0, error));
}

static bool
view_of(sprint_rig_t *rig, cm2_array_view_t *view)
{
	return (cm2_array_observe(rig->machine.array, CM2_ARRAY_NOW, view,
	    NULL) == CM2_OK);
}

bool
sprint_rig_node(sprint_rig_t *rig, uint32_t node, sprint_node_t *element)
{
	cm2_array_view_t view;

	bzero(element, sizeof(*element));
	return (view_of(rig, &view) && sprint_node_state(&view, node, element,
	    NULL) == CM2_OK);
}

bool
sprint_rig_control(sprint_rig_t *rig, uint32_t section,
    sprint_control_t *element)
{
	cm2_array_view_t view;

	bzero(element, sizeof(*element));
	return (view_of(rig, &view) && sprint_control_state(&view, section,
	    element, NULL) == CM2_OK);
}

bool
sprint_rig_block(sprint_rig_t *rig, uint32_t block, sprint_block_t *element)
{
	cm2_array_view_t view;

	bzero(element, sizeof(*element));
	return (view_of(rig, &view) && sprint_block_state(&view, block,
	    element, NULL) == CM2_OK);
}

static bool
restore_memory(sprint_rig_t *rig, uint32_t field, uint32_t chip,
    uint32_t row, uint64_t value)
{
	cm2_array_item_t item;

	bzero(&item, sizeof(item));
	item.kind = CM2_ARRAY_ITEM_MEMORY;
	item.field = field;
	item.chip = chip;
	item.row = row;
	return (cm2_array_restore(rig->machine.array, &item, value, NULL) ==
	    CM2_OK);
}

bool
sprint_rig_store(sprint_rig_t *rig, uint32_t node, uint32_t row,
    uint32_t word, uint8_t flips_lo, uint8_t flips_hi)
{
	uint16_t lo = (uint16_t)word, hi = (uint16_t)(word >> 16);

	return (restore_memory(rig, CM2_ARRAY_MEMORY_DATA, 2 * node, row, lo) &&
	    restore_memory(rig, CM2_ARRAY_MEMORY_CHECK, 2 * node, row,
	    (uint8_t)(ecc_check_bits(lo) ^ flips_lo) & ECC_CHECK_MASK) &&
	    restore_memory(rig, CM2_ARRAY_MEMORY_DATA, 2 * node + 1, row, hi) &&
	    restore_memory(rig, CM2_ARRAY_MEMORY_CHECK, 2 * node + 1, row,
	    (uint8_t)(ecc_check_bits(hi) ^ flips_hi) & ECC_CHECK_MASK));
}

static uint64_t
read_memory(sprint_rig_t *rig, uint32_t field, uint32_t chip, uint32_t row)
{
	cm2_array_item_t item;
	cm2_array_view_t view;
	uint64_t value = 0;

	bzero(&item, sizeof(item));
	item.kind = CM2_ARRAY_ITEM_MEMORY;
	item.field = field;
	item.chip = chip;
	item.row = row;
	if (view_of(rig, &view))
		(void)cm2_array_read(&view, &item, &value, NULL);
	return (value);
}

uint32_t
sprint_rig_memory(sprint_rig_t *rig, uint32_t node, uint32_t row)
{
	return ((uint32_t)read_memory(rig, CM2_ARRAY_MEMORY_DATA, 2 * node,
	    row) | (uint32_t)read_memory(rig, CM2_ARRAY_MEMORY_DATA,
	    2 * node + 1, row) << 16);
}

uint8_t
sprint_rig_check(sprint_rig_t *rig, uint32_t chip, uint32_t row)
{
	return ((uint8_t)read_memory(rig, CM2_ARRAY_MEMORY_CHECK, chip, row));
}

static bool
stop_of(sprint_rig_t *rig, cm2_array_stop_info_t *stop)
{
	cm2_array_view_t view;

	return (view_of(rig, &view) && cm2_array_read_stop(&view, stop,
	    NULL) == CM2_OK);
}

const char *
sprint_rig_stop(sprint_rig_t *rig)
{
	cm2_array_stop_info_t stop;

	if (!stop_of(rig, &stop))
		return ("none");
	return (stop.reason);
}

const char *
sprint_rig_stop_action(sprint_rig_t *rig)
{
	cm2_array_stop_info_t stop;

	if (!stop_of(rig, &stop) || stop.action == NULL)
		return ("none");
	return (stop.action);
}

cm2_inference_t
sprint_rig_stop_inference(sprint_rig_t *rig)
{
	cm2_array_stop_info_t stop;

	if (!stop_of(rig, &stop))
		return (CM2_INFERENCE_NONE);
	return (stop.inference);
}

bool
sprint_rig_recorded(const sprint_rig_t *rig, cm2_inference_t inference)
{
	cm2_inference_record_t record;

	cm2_array_inferences(rig->machine.array, &record);
	return (cm2_inference_exercised(&record, inference, NULL));
}

uint16_t
sprint_rig_sample(sprint_rig_t *rig, cm2_array_output_t output,
    uint32_t section)
{
	cm2_array_view_t view;
	uint16_t value = 0xdead;

	if (view_of(rig, &view))
		(void)cm2_array_sample(rig->machine.array, &view, output,
		    section, &value, NULL);
	return (value);
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The header of the SPRINT fuzz target's input, tests/fuzz/fuzz_sprint.c,
 * its one decoder and the restore of the clocks it names, which the
 * target and the check of its seed corpus, tests/test_sprint_seeds.c,
 * share.
 *
 * - byte 0: bit 0 the version (0 version 1, 1 version 2); bits 3:1 the
 *   machine, an index into sprint_input_shapes[]; bits 5:4 its FPUs, an
 *   index into sprint_input_fpus[];
 * - bytes 1-2: each section's count of clocked bundles at the restore,
 *   byte 1 plus section s's two bits of byte 2 (bits 2s+1:2s), so the
 *   sections' clocks may differ; the array takes them first, its cycle
 *   count the largest of them;
 * - bytes 3-5: the saved form's length, little-endian; the form follows,
 *   cut short where the input ends;
 * - then steps of SPRINT_INPUT_STEP_BYTES bytes, which the target reads.
 */

#ifndef CM2_TESTS_FUZZ_SPRINT_INPUT_H
#define CM2_TESTS_FUZZ_SPRINT_INPUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/config.h>
#include <cm2/error.h>

#include "support/sprint_rig.h"

#define SPRINT_INPUT_HEADER_BYTES	6
#define SPRINT_INPUT_STEP_BYTES		4

static const struct {
	uint32_t	processors, sections;
} sprint_input_shapes[8] = {
	{ 32, 1 }, { 96, 1 }, { 1024, 1 }, { 2048, 2 },
	{ 2048, 1 }, { 64, 1 }, { 4096, 2 }, { 4096, 4 }
};

static const cm2_fpu_t sprint_input_fpus[4] = {
	CM2_FPU_NONE, CM2_FPU_WTL3132, CM2_FPU_WTL3164, CM2_FPU_NONE
};

/* A decoded header: the machine, the clocks, the form and the steps. */
typedef struct sprint_input {
	cm2_sprint_t	 version;
	cm2_fpu_t	 fpu;
	uint32_t	 processors;
	uint32_t	 sections;
	uint64_t	 clocks[CM2_ARRAY_MAX_SECTIONS];
	const uint8_t	*form;
	size_t		 form_length;
	const uint8_t	*steps;
	size_t		 step_count;	/* whole steps after the form */
} sprint_input_t;

/* Decode an input's header; false when the input is shorter than it. */
static inline bool
sprint_input_decode(const uint8_t *data, size_t size, sprint_input_t *input)
{
	uint32_t shape;
	size_t length;

	if (size < SPRINT_INPUT_HEADER_BYTES)
		return (false);
	bzero(input, sizeof(*input));
	input->version = (data[0] & 1) != 0 ? CM2_SPRINT_VERSION_2 :
	    CM2_SPRINT_VERSION_1;
	shape = (data[0] >> 1) & 7;
	input->processors = sprint_input_shapes[shape].processors;
	input->sections = sprint_input_shapes[shape].sections;
	input->fpu = sprint_input_fpus[(data[0] >> 4) & 3];
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
		input->clocks[s] = data[1] + ((data[2] >> (2 * s)) & 3);

	length = (size_t)data[3] | (size_t)data[4] << 8 |
	    (size_t)data[5] << 16;
	if (length > size - SPRINT_INPUT_HEADER_BYTES)
		length = size - SPRINT_INPUT_HEADER_BYTES;
	input->form = data + SPRINT_INPUT_HEADER_BYTES;
	input->form_length = length;
	input->steps = input->form + length;
	input->step_count = (size - SPRINT_INPUT_HEADER_BYTES - length) /
	    SPRINT_INPUT_STEP_BYTES;
	return (true);
}

/* Restore the array's cycle count. */
static inline cm2_status_t
sprint_input_restore_cycle(sprint_rig_t *rig, uint64_t cycle,
    cm2_error_t *error)
{
	cm2_array_item_t item;

	bzero(&item, sizeof(item));
	item.kind = CM2_ARRAY_ITEM_COUNTER;
	item.field = CM2_ARRAY_COUNTER_CYCLE;
	return (cm2_array_restore(rig->machine.array, &item, cycle, error));
}

/* Restore a section's count of clocked bundles. */
static inline cm2_status_t
sprint_input_restore_clocked(sprint_rig_t *rig, uint32_t section,
    uint64_t clocked, cm2_error_t *error)
{
	cm2_array_item_t item;

	bzero(&item, sizeof(item));
	item.kind = CM2_ARRAY_ITEM_PIPELINE;
	item.field = CM2_ARRAY_PIPELINE_CLOCKED;
	item.section = section;
	item.entry = CM2_ARRAY_PIPELINE_CLOCKED_ENTRY;
	return (cm2_array_restore(rig->machine.array, &item, clocked, error));
}

/*
 * Give each section of the rig its count of clocked bundles, the cycle
 * count the largest of them first, so that every count lies at or below
 * it; false when the array refuses one.
 */
static inline bool
sprint_input_restore_clocks(sprint_rig_t *rig, const uint64_t *clocks)
{
	uint64_t cycle = 0;

	for (uint32_t s = 0; s < rig->sections; s++)
		if (clocks[s] > cycle)
			cycle = clocks[s];
	if (sprint_input_restore_cycle(rig, cycle, NULL) != CM2_OK)
		return (false);
	for (uint32_t s = 0; s < rig->sections; s++)
		if (sprint_input_restore_clocked(rig, s, clocks[s],
		    NULL) != CM2_OK)
			return (false);
	return (true);
}

#endif /* CM2_TESTS_FUZZ_SPRINT_INPUT_H */

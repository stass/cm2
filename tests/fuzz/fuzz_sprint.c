/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Fuzz target for SPRINT's saved form and the words that run on it
 * (src/sprint/state.schema; docs/design-sprint-fpu.md 5.5, 11.5): a
 * saved form restored into the part of a machine the input describes,
 * then SPRINT words run on it under the default fast paths and under
 * none.
 *
 * An input is a header, the saved form and the steps. The header, which
 * names the version, the machine, its FPUs, the sections' clocks and the
 * form's length, is tests/fuzz/fuzz_sprint_input.h's, decoded there. The
 * target runs with a max_len (tests/fuzz/sprint.max_len) above the
 * header, the form of the largest machine and STEPS_MAX steps. A step is
 * four bytes, bits 7:4 of the first its kind:
 * - 15, a clocked restore in mid-run: byte 1 names the section
 *   (modulo the machine's), and byte 2, signed, the change to its count
 *   of clocked bundles; the cycle count is first taken forward to cover
 *   the new count;
 * - 14, the FPU fields of the next word (6.1): bit 0 of the first byte
 *   LD STAT and bit 1 STALL negated, the dynamic word, then
 *   fp_instr<23:0>, little-endian. A word without such a step before
 *   it carries all three 0, and so does every word on a machine
 *   without FPUs, whose FPU fields the part ignores;
 * - otherwise a word, which clocks the sections of that mask (0, or a
 *   mask naming none of the machine's, clocks them all; so a word
 *   cannot clock sections 1 to 3 of four alone): bits 2:0 of the first
 *   byte the SPRINT-OP and bit 3 a write enable of both halves, then
 *   INSTR, little-endian, then MADDR.
 * The properties:
 * - both machines restore alike; a refused form fails with
 *   CM2_ERR_INVALID or CM2_ERR_MISMATCH and a diagnostic;
 * - an accepted form is canonical: the part's saved form after the
 *   restore gives back exactly its bytes;
 * - a clocked restore that takes a count back is refused with
 *   CM2_ERR_INVALID and a diagnostic, and one that keeps it or takes it
 *   forward is accepted (docs/design-array.md 7.1);
 * - the words never fail either array, and the two machines agree after
 *   the steps on the canonical state, the part's among it, the run state
 *   and stop and the inference record;
 * - every ROUND_TRIP_STEPS steps and after the last, a machine that has
 *   not stopped saves and restores into a fresh one that does not
 *   differ.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/cdefs.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>

#include "array/array_impl.h"
#include "core/schema.h"
#include "sprint/sprint.h"
#include "support/sprint_rig.h"
#include "fuzz.h"
#include "fuzz_sprint_input.h"

#define STEPS_MAX	64
#define MEMORY_BITS	64
#define STEP_RESTORE	15	/* the kind of a clocked restore */
#define STEP_FPU	14	/* the kind of the next word's FPU fields */
#define ROUND_TRIP_STEPS 32	/* steps between save-restore checks */

/* A sink that compares what is written with the input's saved form. */
typedef struct comparing_sink {
	const uint8_t	*expected;
	size_t		 length;
	size_t		 offset;
	bool		 differs;
} comparing_sink_t;

static void	compare_bytes(void *self, const uint8_t *bytes,
		    size_t length);
static void	fail_input(const char *what) CM2_NORETURN;

/* A section's count of clocked bundles. */
static uint64_t
clocked_of(sprint_rig_t *rig, uint32_t section)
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
	    NULL) != CM2_OK || cm2_array_read(&view, &item, &clocked,
	    NULL) != CM2_OK)
		fail_input("a section's clock cannot be read");
	return (clocked);
}

/*
 * A clocked restore in mid-run on one machine: the count of section's
 * clocked bundles changed by delta, stopping at 0, after the cycle count
 * is taken forward to cover it. The array refuses a count taken back on
 * a machine that models a part which settles, as SPRINT does
 * (docs/design-array.md 7.1); any other refusal is a bug. A stopped
 * array takes no more steps, as in run_word().
 */
static void
restore_mid_run(sprint_rig_t *rig, uint32_t section, int delta)
{
	uint64_t clocked, value;
	cm2_error_t error;
	cm2_status_t status;

	if (cm2_array_run_state(rig->machine.array) == CM2_ARRAY_STOPPED)
		return;
	clocked = clocked_of(rig, section);
	if (delta < 0)
		value = clocked > (uint64_t)-delta ? clocked -
		    (uint64_t)-delta : 0;
	else
		value = clocked + (uint64_t)delta;
	cm2_error_clear(&error);
	if (value > cm2_array_next_cycle(rig->machine.array) &&
	    sprint_input_restore_cycle(rig, value, &error) != CM2_OK)
		fail_input(error.message);
	status = sprint_input_restore_clocked(rig, section, value, &error);
	if (value < clocked) {
		if (status != CM2_ERR_INVALID || error.message[0] == '\0')
			fail_input("a count taken back was not refused");
	} else if (status != CM2_OK) {
		fail_input(error.message);
	}
}

/* The settled part's saved form must be the input's form. */
static void
check_canonical(sprint_rig_t *rig, const uint8_t *form, size_t length)
{
	comparing_sink_t compared = { form, length, 0, false };
	cm2_schema_writer_t writer = { compare_bytes, &compared };
	cm2_array_view_t view;

	if (cm2_array_observe(rig->machine.array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK || sprint_save(&view, &writer, NULL) != CM2_OK)
		fail_input("the restored part cannot be read");
	if (compared.differs || compared.offset != length)
		fail_input("an accepted form is not canonical");
}

/*
 * The machine as it stands saves and restores into a fresh one that does
 * not differ (sprint_rig_restorable()): every state a run reaches is a
 * state restore accepts. A stopped array, whose copy would run on, is
 * left alone.
 */
static void
check_restorable(sprint_rig_t *rig)
{
	cm2_error_t error;

	if (cm2_array_run_state(rig->machine.array) == CM2_ARRAY_STOPPED)
		return;
	cm2_error_clear(&error);
	if (sprint_rig_restorable(rig, &error) != CM2_OK)
		fail_input(error.message);
}

/* Run one word on a machine; a failed array is a bug the input found. */
static void
run_word(sprint_rig_t *rig, const cm2_bundle_t *bundle)
{
	cm2_error_t error;

	if (cm2_array_run_state(rig->machine.array) == CM2_ARRAY_STOPPED)
		return;
	if (sprint_rig_run(rig, bundle, &error) != CM2_OK)
		fail_input(error.message);
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	sprint_rig_t main_rig, reference;
	cm2_error_t main_error, reference_error;
	cm2_status_t main_status, reference_status;
	array_gen_rows_t rows;
	char difference[CM2_ERROR_MESSAGE_MAX];
	sprint_input_t input;
	size_t step_count;
	uint32_t all, fp_instr;
	bool ld_stat, dynamic;

	if (!sprint_input_decode(data, size, &input))
		return (0);
	all = (1U << input.sections) - 1;
	step_count = input.step_count;
	if (step_count > STEPS_MAX)
		step_count = STEPS_MAX;

	if (sprint_rig_open_fpu(&main_rig, input.processors, MEMORY_BITS,
	    input.sections, input.version, input.fpu,
	    cm2_fastpath_set_default(), NULL) != CM2_OK)
		fail_input("the machine was refused");
	if (sprint_rig_open_fpu(&reference, input.processors, MEMORY_BITS,
	    input.sections, input.version, input.fpu,
	    cm2_fastpath_set_none(), NULL) != CM2_OK)
		fail_input("the reference machine was refused");
	if (!sprint_input_restore_clocks(&main_rig, input.clocks) ||
	    !sprint_input_restore_clocks(&reference, input.clocks))
		fail_input("the clocks were refused");

	cm2_error_clear(&main_error);
	cm2_error_clear(&reference_error);
	main_status = sprint_restore(main_rig.machine.sprint, input.clocks,
	    input.form, input.form_length, &main_error);
	reference_status = sprint_restore(reference.machine.sprint,
	    input.clocks, input.form, input.form_length, &reference_error);
	if (main_status != reference_status)
		fail_input("the machines restored differently");
	if (main_status != CM2_OK) {
		if ((main_status != CM2_ERR_INVALID &&
		    main_status != CM2_ERR_MISMATCH) ||
		    main_error.message[0] == '\0')
			fail_input("a refusal without status or diagnostic");
		goto out;
	}
	check_canonical(&main_rig, input.form, input.form_length);

	ld_stat = dynamic = false;
	fp_instr = 0;
	for (size_t i = 0; i < step_count; i++) {
		const uint8_t *step = input.steps + i *
		    SPRINT_INPUT_STEP_BYTES;
		uint32_t kind = step[0] >> 4;
		cm2_bundle_t bundle;

		if (kind == STEP_RESTORE) {
			uint32_t section = step[1] % input.sections;
			int delta = (int8_t)step[2];

			restore_mid_run(&main_rig, section, delta);
			restore_mid_run(&reference, section, delta);
			continue;
		}
		if (kind == STEP_FPU) {
			ld_stat = (step[0] & 1) != 0;
			dynamic = (step[0] & 2) != 0;
			fp_instr = (uint32_t)step[1] | (uint32_t)step[2] << 8 |
			    (uint32_t)step[3] << 16;
			continue;
		}
		main_rig.clocked = (kind & all) != 0 ? (uint8_t)(kind & all) :
		    (uint8_t)all;
		bundle = sprint_rig_bundle(&main_rig, step[0] & 7,
		    (uint32_t)step[1] | (uint32_t)step[2] << 8, step[3],
		    (step[0] & 8) != 0 ? 1 : 0);
		sprint_rig_set_fpu(&bundle, ld_stat, dynamic, fp_instr);
		ld_stat = dynamic = false;
		fp_instr = 0;
		run_word(&main_rig, &bundle);
		run_word(&reference, &bundle);
		if (i % ROUND_TRIP_STEPS == ROUND_TRIP_STEPS - 1)
			check_restorable(&main_rig);
	}
	check_restorable(&main_rig);
	bzero(&rows, sizeof(rows));
	if (array_gen_differ(&main_rig.machine, &reference.machine, true,
	    &rows, difference, sizeof(difference)))
		fail_input(difference);
out:
	sprint_rig_close(&main_rig);
	sprint_rig_close(&reference);
	return (0);
}

static void
compare_bytes(void *self, const uint8_t *bytes, size_t length)
{
	comparing_sink_t *compared = self;

	if (length > compared->length - compared->offset ||
	    bcmp(compared->expected + compared->offset, bytes, length) != 0) {
		compared->differs = true;
		return;
	}
	compared->offset += length;
}

static void
fail_input(const char *what)
{
	fprintf(stderr, "fuzz_sprint: %s\n", what);
	abort();
}

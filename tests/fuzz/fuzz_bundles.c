/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Fuzz target for the packed engine against the reference engine.
 *
 * The first eight bytes of an input seed the differential generator
 * (src/array/generator.h), which draws a machine shape, its initial state
 * and a stream that is not legal, so stops are reached. Two machines of
 * the shape take the same initial state: one with the default fast paths,
 * which runs the packed engine, and one with none, the reference engine.
 * The rest of the input is a list of commands of one byte each, the low
 * six bits an operand n:
 * - 0x00-0x3f: issue the stream's next n + 1 bundles;
 * - 0x40-0x7f: issue one bundle read from the input that follows: its
 *   clocked mask, then each section's cycle fields, chip select and
 *   inference masks, each masked to its width or to its named bits (n is
 *   unused);
 * - 0x80-0xbf: drain both machines and compare them without memory but
 *   with the rows the bundles since the last comparison addressed;
 * - 0xc0-0xdf: repeat the last bundle issued (n & 0x1f) + 1 times, and
 *   0xe0-0xff: repeat a period the stream draws (array_gen_period()) that
 *   many times, each through one cm2_array_repeat().
 * Both machines must agree on the issue marks of every bundle and repeat
 * and at every comparison, and at the end of the input on their whole
 * canonical states. A divergence aborts with the difference on standard
 * error. The input stops issuing at a stop or after 2^22
 * processor-bundles (at least one bundle; a repeat may pass the bound by
 * less than its period), so every input is about the same work whatever
 * its machine.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/cdefs.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>

#include "array/array_impl.h"
#include "array/array_tables.h"
#include "array/generator.h"
#include "fuzz.h"

#define FUZZ_PROCESSOR_BUNDLES		(UINT64_C(1) << 22)

/* The input still to be read. */
typedef struct input {
	const uint8_t	*next;
	size_t		 left;
} input_t;

/* The two machines, the stream and what the run has done. */
typedef struct run {
	array_gen_machine_t	 main;
	array_gen_machine_t	 reference;
	array_gen_stream_t	 stream;
	cm2_bundle_t		 last;		/* the last bundle issued */
	uint64_t		 issued;
	uint64_t		 max_bundles;
	array_gen_rows_t	 rows;		/* since a comparison */
	bool			 ended;		/* by a stop or the bound */
} run_t;

static void	compare(run_t *run, bool whole);
static void	diverge(const char *what, const char *detail) CM2_NORETURN;
static void	check_marks(cm2_status_t main_status,
		    const cm2_array_issued_t *main_issued,
		    cm2_status_t reference_status,
		    const cm2_array_issued_t *reference_issued,
		    const cm2_error_t *error);
static void	issue(run_t *run, const cm2_bundle_t *bundle);
static bool	read_bundle(input_t *input, const run_t *run,
		    cm2_bundle_t *bundle);
static void	repeat_command(run_t *run, uint8_t command);
static uint32_t	read_value(input_t *input, unsigned int bytes, bool *ok);
static void	read_groups(cm2_bundle_t *bundle, uint32_t byte, bool raw);
static void	restore_both(void *self, const cm2_array_item_t *item,
		    uint64_t value);

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	input_t input = { .next = data, .left = size };
	array_gen_random_t random;
	array_gen_shape_t shape;
	cm2_error_t error;
	run_t *run;
	uint64_t seed;
	bool ok = true;

	if (size < 8)
		return (0);
	seed = (uint64_t)read_value(&input, 4, &ok) << 32;
	seed |= read_value(&input, 4, &ok);

	run = calloc(1, sizeof(*run));
	if (run == NULL)
		abort();
	array_gen_seed(&random, seed);
	array_gen_shape(&random, &shape);
	if (array_gen_machine_create(&run->main, &shape,
	    cm2_fastpath_set_default(), &error) != CM2_OK ||
	    array_gen_machine_create(&run->reference, &shape,
	    cm2_fastpath_set_none(), &error) != CM2_OK)
		diverge("a machine cannot be created", error.message);
	/*
	 * The bundle a repeat takes before anything is issued: a canonical
	 * NOP clocking every section, so every repeat operand is valid.
	 */
	run->last.clocked = (uint8_t)((1U << shape.sections) - 1);
	for (uint32_t s = 0; s < shape.sections; s++)
		run->last.section[s].fields.cm_op = ARRAY_OP_NOP;
	run->max_bundles = FUZZ_PROCESSOR_BUNDLES / shape.processors;
	if (run->max_bundles == 0)
		run->max_bundles = 1;
	array_gen_stream_init(&run->stream, &shape, array_gen_next(&random),
	    false);
	array_gen_initial_state(&run->stream, restore_both, run);

	while (input.left > 0 && !run->ended) {
		uint8_t command = (uint8_t)read_value(&input, 1, &ok);
		uint32_t count = (uint32_t)(command & 0x3f) + 1;
		cm2_bundle_t bundle;

		switch (command >> 6) {
		case 0:
			for (uint32_t i = 0; i < count && !run->ended; i++) {
				array_gen_bundle(&run->stream, &bundle);
				issue(run, &bundle);
			}
			break;
		case 1:
			if (read_bundle(&input, run, &bundle))
				issue(run, &bundle);
			break;
		case 2:
			compare(run, false);
			break;
		default:
			repeat_command(run, command);
			break;
		}
	}
	compare(run, true);

	array_gen_machine_destroy(&run->main);
	array_gen_machine_destroy(&run->reference);
	free(run);
	return (0);
}

/*
 * Issue a bundle on both machines, which must take it alike, and note
 * the rows it addresses, comparing first when they might not fit, so
 * every addressed row is compared. A stop or the bundle bound ends the
 * run.
 */
static void
issue(run_t *run, const cm2_bundle_t *bundle)
{
	cm2_array_issued_t main_issued, reference_issued;
	cm2_status_t main_status, reference_status;
	cm2_error_t error;

	if (!array_gen_rows_fit(&run->rows, run->main.params.sections, 1)) {
		compare(run, false);
		if (run->ended)
			return;
	}
	array_gen_rows_note(&run->rows, &run->main.params, bundle);
	main_status = cm2_array_issue(run->main.array, bundle, &main_issued,
	    &error);
	reference_status = cm2_array_issue(run->reference.array, bundle,
	    &reference_issued, &error);
	check_marks(main_status, &main_issued, reference_status,
	    &reference_issued, &error);

	run->last = *bundle;
	run->issued++;
	if (main_issued.run != CM2_ARRAY_RUNNING ||
	    run->issued >= run->max_bundles)
		run->ended = true;
}

/*
 * A repeat command: the last bundle issued or a period the stream draws,
 * (n & 0x1f) + 1 copies, cut so the run passes its bundle bound by less
 * than a period. Both machines must take it alike, and the rows it
 * addresses are noted as issue() notes a bundle's.
 */
static void
repeat_command(run_t *run, uint8_t command)
{
	cm2_bundle_t bundles[CM2_ARRAY_PERIOD_MAX];
	cm2_array_issued_t main_issued, reference_issued;
	cm2_status_t main_status, reference_status;
	cm2_error_t error;
	uint64_t copies = (uint64_t)(command & 0x1f) + 1;
	uint64_t left = run->max_bundles - run->issued;
	uint32_t period = 1;

	if ((command & 0x20) != 0)
		period = array_gen_period(&run->stream, bundles);
	else
		bundles[0] = run->last;
	if (copies * period > left)
		copies = (left + period - 1) / period;

	if (!array_gen_rows_fit(&run->rows, run->main.params.sections,
	    period)) {
		compare(run, false);
		if (run->ended)
			return;
	}
	for (uint32_t b = 0; b < period; b++)
		array_gen_rows_note(&run->rows, &run->main.params,
		    &bundles[b]);
	main_status = cm2_array_repeat(run->main.array, bundles, period,
	    copies, &main_issued, &error);
	reference_status = cm2_array_repeat(run->reference.array, bundles,
	    period, copies, &reference_issued, &error);
	check_marks(main_status, &main_issued, reference_status,
	    &reference_issued, &error);

	run->last = bundles[period - 1];
	run->issued += copies * period;
	if (main_issued.run != CM2_ARRAY_RUNNING ||
	    run->issued >= run->max_bundles)
		run->ended = true;
}

/*
 * Both machines took a bundle or a repeat alike: neither refused it, as
 * neither may refuse records within their widths, and their marks and
 * run states agree.
 */
static void
check_marks(cm2_status_t main_status, const cm2_array_issued_t *main_issued,
    cm2_status_t reference_status,
    const cm2_array_issued_t *reference_issued, const cm2_error_t *error)
{
	if (main_status != reference_status)
		diverge("issue", "one machine refused the bundles");
	if (main_status != CM2_OK)
		diverge("issue refused bundles within their widths",
		    error->message);
	if (main_issued->run != reference_issued->run ||
	    main_issued->may_stop != reference_issued->may_stop ||
	    main_issued->may_raise_error !=
	    reference_issued->may_raise_error ||
	    main_issued->idle != reference_issued->idle)
		diverge("issue", "the marks or run states differ");
}

/* Drain both machines and compare them (array_gen_differ()). */
static void
compare(run_t *run, bool whole)
{
	char difference[CM2_ERROR_MESSAGE_MAX];

	if (array_gen_differ(&run->main, &run->reference, whole, &run->rows,
	    difference, sizeof(difference)))
		diverge("the engines differ", difference);
	if (cm2_array_run_state(run->main.array) != CM2_ARRAY_RUNNING)
		run->ended = true;
}

/*
 * A bundle from the input: its clocked mask in a byte, masked to the
 * machine's sections, 0 meaning every section, whose bit 7 asks for raw
 * groups; its groups in a byte (read_groups()); then for each clocked
 * section, MADDR and the FPU instruction in three bytes each, INSTR in
 * two, the seven small fields in a byte each, the three flags in one
 * byte, the chip select in two, each masked to its width, and the three
 * inference masks in a byte, a byte and four bytes, each masked to the
 * bits its member names. The records of the other sections are zero.
 * False when the input runs out first.
 */
static bool
read_bundle(input_t *input, const run_t *run, cm2_bundle_t *bundle)
{
	const uint32_t every = (1U << run->main.params.sections) - 1;
	uint32_t clocked_byte;
	bool ok = true;

	bzero(bundle, sizeof(*bundle));
	clocked_byte = read_value(input, 1, &ok);
	bundle->clocked = (uint8_t)(clocked_byte & every);
	if (bundle->clocked == 0)
		bundle->clocked = (uint8_t)every;
	read_groups(bundle, read_value(input, 1, &ok),
	    (clocked_byte & 0x80) != 0);
	for (uint32_t s = 0; s < run->main.params.sections; s++) {
		cm2_section_record_t *record = &bundle->section[s];
		cm2_cycle_fields_t *fields = &record->fields;
		uint32_t flags;

		if ((bundle->clocked >> s & 1) == 0)
			continue;

		fields->maddr = read_value(input, 3, &ok) & 0xfffff;
		fields->fp_instr = read_value(input, 3, &ok) & 0xffffff;
		fields->instr = (uint16_t)read_value(input, 2, &ok);
		fields->cm_op = (uint8_t)(read_value(input, 1, &ok) & 0x7);
		fields->we_cntl = (uint8_t)(read_value(input, 1, &ok) & 0x3);
		fields->enc_a = (uint8_t)(read_value(input, 1, &ok) & 0xf);
		fields->enc_b = (uint8_t)(read_value(input, 1, &ok) & 0x7);
		fields->cube_cntl = (uint8_t)(read_value(input, 1, &ok) & 0x7);
		fields->io_cntl = (uint8_t)(read_value(input, 1, &ok) & 0x7);
		fields->sprint_op = (uint8_t)(read_value(input, 1, &ok) & 0x7);
		flags = read_value(input, 1, &ok);
		fields->odd = (flags & 1) != 0;
		fields->fp_ld_stat = (flags & 2) != 0;
		fields->fp_dynamic = (flags & 4) != 0;
		record->chip_select = (uint16_t)(read_value(input, 2, &ok) &
		    0x1fff);
		/* Each mask in the bytes its named bits need. */
		for (int id = 0; id < BUNDLE_RECORDER_COUNT; id++) {
			unsigned int nbits = bundle_recorders[id].nbits;
			uint32_t named = (uint32_t)((UINT64_C(1) << nbits) - 1);

			bundle_recorder_set(record, (bundle_recorder_id_t)id,
			    read_value(input, (nbits + 7) / 8, &ok) & named);
		}
	}
	return (ok);
}

/*
 * A bundle's partition groups from a byte, two bits per section: by
 * default canonical groups, each clocked section joining the group of
 * the lower clocked section its bits name when that section leads its
 * own group, and leading a group of its own otherwise; raw, the two-bit
 * values for every section, which the array refuses unless they happen
 * to be canonical (design-router.md 5.1).
 */
static void
read_groups(cm2_bundle_t *bundle, uint32_t byte, bool raw)
{
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++) {
		uint8_t named = (uint8_t)(byte >> (2 * s) & 3);

		if (raw) {
			bundle->group[s] = named;
			continue;
		}
		if ((bundle->clocked >> s & 1) == 0) {
			bundle->group[s] = 0;
			continue;
		}
		bundle->group[s] = (uint8_t)(named < s &&
		    (bundle->clocked >> named & 1) != 0 &&
		    bundle->group[named] == named ? named : s);
	}
}

/*
 * The next bytes of the input as a big-endian value; once the input runs
 * out, *ok becomes false and the missing bytes read as zero.
 */
static uint32_t
read_value(input_t *input, unsigned int bytes, bool *ok)
{
	uint32_t value = 0;

	for (unsigned int i = 0; i < bytes; i++) {
		value <<= 8;
		if (input->left == 0) {
			*ok = false;
			continue;
		}
		value |= *input->next++;
		input->left--;
	}
	return (value);
}

static void
restore_both(void *self, const cm2_array_item_t *item, uint64_t value)
{
	run_t *run = self;
	cm2_error_t error;

	if (cm2_array_restore(run->main.array, item, value, &error) !=
	    CM2_OK || cm2_array_restore(run->reference.array, item, value,
	    &error) != CM2_OK)
		diverge("the initial state cannot be restored", error.message);
}

/* Say what diverged, for the one who reproduces it, and abort. */
static void
diverge(const char *what, const char *detail)
{
	(void)fprintf(stderr, "fuzz_bundles: %s: %s\n", what, detail);
	abort();
}

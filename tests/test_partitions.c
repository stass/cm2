/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The property and differential tests of machines of several
 * sequencers, on the native API of whole machines and, for the call
 * order, on the sequencer's rig as well. Each case below states the
 * property it checks.
 *
 * - Group of one: a sequencer alone in its group behaves as the one
 *   sequencer of a machine of one section. With the other sequencers
 *   halted, the two machines agree in core 0, section 0, every reply,
 *   the inference record and modeled time; beside other partitions that
 *   run, in everything but modeled time, slot by slot of core 0; and a
 *   pinned case shows the one coupling a shared slot clock makes.
 * - Lockstep: four identical sections in one group behave as one, each
 *   equal to the section of the machine of one.
 * - Call order: the order in which a slot's cores are computed changes
 *   nothing, stops included.
 * - Group logs: the members of a group undergo the same host operations
 *   between R0 commits.
 * - In step: every group is in step after every slot and operation, and
 *   a gang-skew stop comes only from the event that would break that.
 * - Framebuffer gangs: a framebuffer answers in its own section alone,
 *   so TMC's register write acts in every gang that holds that section,
 *   and its register read's word reaches the host exactly in the gangs
 *   whose reply member, by the word's quarter tag, is that section.
 *
 * Cold boot is not among the group-of-one traffic: the boot writes R0
 * and a machine-size register for the whole machine, so the machine of
 * four never boots as a group of one.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/inference.h>
#include <cm2/machine.h>
#include <cm2/microcode.h>
#include <cm2/timing.h>

#include "array/array_impl.h"
#include "core/machine_impl.h"
#include "core/machine_sizes.h"
#include "io/io_impl.h"
#include "seq/microword.h"
#include "seq/seq.h"
#include "seq/seq_skip.h"
#include "seq/seq_state_gen.h"
#include "seq/seq_units.h"
#include "support/machine_drive.h"
#include "support/machine_inspect.h"
#include "support/machine_pairs.h"
#include "support/machine_scripts.h"
#include "support/seq_fixture.h"
#include "support/seq_form.h"
#include "support/seq_loops.h"
#include "support/seq_rig.h"
#include "harness.h"

#define FIELD		SEQ_LOOPS_FIELD
#define PUT		SEQ_LOOPS_PUT

/* A microcycle limit no script reaches. */
#define MICROCYCLES	UINT64_C(50000000)

/* The size of a difference's description. */
#define WHAT_SIZE	512

/*
 * The memory rows the section comparison reads on every chip. A row
 * changes only by a bundle whose MADDR addresses it, and no microcode
 * of these tests writes the array's memory, so the rows below the first
 * stand for the rest; a comparison of every row of a section reads 2^25
 * words, seconds of host time.
 */
#define COMPARED_ROWS	8

/* The machines: one section of 8,192 processors, two and four. */
static const cm2_partition_t partition_8k_1 = { 8192, 1 };
static const cm2_partition_t partition_32k_4 = { 32768, 4 };

/* The chips of one section of 8,192 processors, 16 to a chip. */
#define CHIPS_PER_SECTION	512

/*
 * R0 as the host programs it (manual 3.3): a 3-bit write port per
 * sequencer x in bits 3x + 2 to 3x, the host whose writes reach x in its
 * low two bits unless bit 2, the disable bit, is set; and a 3-bit read
 * port per host h in bits 12 + 3h + 2 to 12 + 3h, the sequencer h reads
 * in its low two bits and the direct bit above them. The tests drive
 * host 0 alone, so the other read ports stay 0.
 */
#define R0_PORT_BITS		3
#define R0_PORT_DISABLE		0x4u
#define R0_PORT_HOST		0x3u
#define R0_READ_PORT_SHIFT	12
#define R0_READ_DIRECT		0x4u
#define R0_READ_SEQUENCER	0x3u

/* R0's write port value for sequencer x. */
#define R0_PORT(x, value)	((uint32_t)(value) << (R0_PORT_BITS * (x)))

/*
 * The loader's halted UCSR0 value (manual 10.3): RUN and RESET clear,
 * the diagnostic bit and the masks set. Written after a run, it halts
 * the cores it reaches without holding them in reset.
 */
#define UCSR0_HALTED		0x1c8u

/* What one host step did on one machine. */
typedef struct step_result {
	cm2_status_t		status;
	cm2_machine_reply_t	reply;
	cm2_machine_run_t	run;
	uint64_t		ran;
} step_result_t;

/* How much a case runs in one fast-path set. */
typedef struct extent {
	int			trials;		/* scripts per workload */
	size_t			steps;		/* steps per script */
	machine_script_extent_t	runs;		/* the timed runs' lengths */
	size_t			section_every;	/* steps between section
						   comparisons */
} extent_t;

/* The two drained arrays a section comparison reads, and where. */
typedef struct compared_views {
	cm2_array_view_t	a, b;
	uint32_t		section_a, section_b;
	uint32_t		chip_a, chip_b;
} compared_views_t;

static extent_t	extent_for(const test_context_t *context);
static bool	create_machine(test_context_t *context,
		    const cm2_partition_t *partition, cm2_machine_t **m);
static void	take_step(cm2_machine_t *m, const machine_pair_step_t *step,
		    step_result_t *result);
static bool	step_results_differ(const step_result_t *a,
		    const step_result_t *b, bool with_time, char *what,
		    size_t size);
static bool	cores_differ(const seq_t *a, uint32_t x, const seq_t *b,
		    uint32_t y, bool with_store, char *what, size_t size);
static bool	fifos_differ(const seq_fifo_t *a, const seq_fifo_t *b,
		    char *what, size_t size);
static bool	ofifos_differ(const seq_ofifo_t *a, const seq_ofifo_t *b,
		    char *what, size_t size);
static bool	sections_differ(cm2_machine_t *a, uint32_t section_a,
		    cm2_machine_t *b, uint32_t section_b, char *what,
		    size_t size);
static bool	kind_differs(const compared_views_t *views,
		    cm2_array_item_kind_t kind, uint32_t memory_rows,
		    char *what, size_t size);
static bool	items_differ(const cm2_array_view_t *view_a,
		    const cm2_array_item_t *item_a,
		    const cm2_array_view_t *view_b,
		    const cm2_array_item_t *item_b, char *what, size_t size);
static bool	cycle_counts_differ(cm2_machine_t *a, cm2_machine_t *b,
		    char *what, size_t size);
static bool	records_differ(cm2_machine_t *a, cm2_machine_t *b, char *what,
		    size_t size);
static bool	stops_differ(const cm2_machine_t *a, const cm2_machine_t *b,
		    char *what, size_t size);
static bool	describe(char *what, size_t size, const char *format, ...)
		    CM2_PRINTFLIKE(3, 4);

/*
 * Scripts are sized by the fast-path set, as the engine pairs' are: the
 * reference array engine steps a slot in about 40 us, ten times the
 * packed engine.
 */
static extent_t
extent_for(const test_context_t *context)
{
	static const extent_t full = { .trials = 4, .steps = 160,
	    .runs = { .run_ns = 20000, .long_run_ns = 200000 },
	    .section_every = 16 };
	static const extent_t fast = { .trials = 2, .steps = 120,
	    .runs = { .run_ns = 20000, .long_run_ns = 100000 },
	    .section_every = 20 };
	static const extent_t reference = { .trials = 2, .steps = 60,
	    .runs = { .run_ns = 5000, .long_run_ns = 10000 },
	    .section_every = 30 };

	if (cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default()))
		return (full);
	if (cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_ARRAY_PACKED))
		return (fast);
	return (reference);
}

static bool
create_machine(test_context_t *context, const cm2_partition_t *partition,
    cm2_machine_t **m)
{
	cm2_machine_params_t params;
	cm2_config_t config;
	cm2_error_t error;

	machine_drive_partition_config(&config, partition);
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	return (TEST_REQUIRE_STATUS(context, cm2_machine_create(&config,
	    &params, m, &error), CM2_OK, &error));
}

/*
 * A machine whose every slot the slot observer sees: the fast-path set
 * without idle skipping, since a skip runs a period of slots without the
 * observer.
 */
static bool
create_observed_machine(test_context_t *context,
    const cm2_partition_t *partition, cm2_machine_t **m)
{
	cm2_machine_params_t params;
	cm2_config_t config;
	cm2_error_t error;

	machine_drive_partition_config(&config, partition);
	machine_drive_params(&params, cm2_fastpath_set_without(
	    context->fastpaths, CM2_FASTPATH_SEQ_IDLE_SKIP), MICROCYCLES);
	return (TEST_REQUIRE_STATUS(context, cm2_machine_create(&config,
	    &params, m, &error), CM2_OK, &error));
}

/* One step of a script through the native API, at the current time. */
static void
take_step(cm2_machine_t *m, const machine_pair_step_t *step,
    step_result_t *result)
{
	cm2_error_t error;

	bzero(result, sizeof(*result));
	switch (step->kind) {
	case MACHINE_PAIR_READ:
		result->status = cm2_machine_read(m, 0, step->offset,
		    &result->reply, &error);
		break;
	case MACHINE_PAIR_WRITE:
		result->status = cm2_machine_write(m, 0, step->offset,
		    step->value, &result->reply, &error);
		break;
	case MACHINE_PAIR_PUSH:
		result->status = cm2_machine_write(m, 0, MACHINE_DRIVE_FIFO,
		    step->value, &result->reply, &error);
		break;
	case MACHINE_PAIR_RUN:
		result->status = cm2_machine_run(m, step->amount, &result->run,
		    &error);
		break;
	case MACHINE_PAIR_STEP:
		result->status = cm2_machine_step(m, step->amount,
		    &result->ran, &result->run, &error);
		break;
	}
}

/*
 * Whether two machines answered a step differently: its status, the
 * reply's value, bus and run state, the run's outcome and the slots it
 * ran; and, with with_time, the reply's completion.
 */
static bool
step_results_differ(const step_result_t *a, const step_result_t *b,
    bool with_time, char *what, size_t size)
{
	if (a->status != b->status || a->reply.value != b->reply.value ||
	    a->reply.bus != b->reply.bus || a->reply.run != b->reply.run ||
	    a->run != b->run || a->ran != b->ran)
		return (describe(what, size, "status %d and %d, value 0x%08x "
		    "and 0x%08x, bus %u and %u, reply run %d and %d, run %d "
		    "and %d, ran %llu and %llu", (int)a->status,
		    (int)b->status, a->reply.value, b->reply.value,
		    a->reply.bus, b->reply.bus, (int)a->reply.run,
		    (int)b->reply.run, (int)a->run, (int)b->run,
		    (unsigned long long)a->ran, (unsigned long long)b->ran));
	if (with_time && a->reply.completion_ns != b->reply.completion_ns)
		return (describe(what, size, "completions %llu and %llu ns",
		    (unsigned long long)a->reply.completion_ns,
		    (unsigned long long)b->reply.completion_ns));
	return (false);
}

/*
 * Whether core x of sequencer a differs from core y of sequencer b: in
 * its registers, the compared set of the state schema, and in its
 * memories: the scratch RAM, both FIFOs' chips and, with with_store,
 * the control store, which only a host's control-store writes change.
 */
static bool
cores_differ(const seq_t *a, uint32_t x, const seq_t *b, uint32_t y,
    bool with_store, char *what, size_t size)
{
	cm2_schema_difference_t difference = { .path = "" };
	seq_memories_view_t mem_a, mem_b;

	if (seq_core_differs_exempt(seq_core(a, x), seq_core(b, y), NULL,
	    &difference))
		return (describe(what, size, "core %u and core %u differ at "
		    "%s: 0x%llx and 0x%llx", x, y, difference.path,
		    (unsigned long long)difference.a,
		    (unsigned long long)difference.b));

	seq_memories_view(a, x, &mem_a);
	seq_memories_view(b, y, &mem_b);
	if (mem_a.scratch_words != mem_b.scratch_words)
		return (describe(what, size, "scratch sizes %u and %u",
		    mem_a.scratch_words, mem_b.scratch_words));
	for (uint32_t i = 0; i < mem_a.scratch_words; i++) {
		if (mem_a.scratch[i].data != mem_b.scratch[i].data ||
		    mem_a.scratch[i].parity_ok != mem_b.scratch[i].parity_ok)
			return (describe(what, size, "core %u and core %u "
			    "differ at scratch word %u: 0x%08x (parity %s) and "
			    "0x%08x (parity %s)", x, y, i,
			    mem_a.scratch[i].data, mem_a.scratch[i].parity_ok ?
			    "good" : "bad", mem_b.scratch[i].data,
			    mem_b.scratch[i].parity_ok ? "good" : "bad"));
	}
	if (fifos_differ(mem_a.ififo, mem_b.ififo, what, size) ||
	    ofifos_differ(mem_a.ofifo, mem_b.ofifo, what, size))
		return (true);
	if (with_store && bcmp(mem_a.raw, mem_b.raw,
	    CM2_CONTROL_STORE_WORDS * sizeof(*mem_a.raw)) != 0)
		return (describe(what, size, "core %u and core %u hold "
		    "different control stores", x, y));
	return (false);
}

/* Whether two input FIFOs' chips hold different words, oldest first. */
static bool
fifos_differ(const seq_fifo_t *a, const seq_fifo_t *b, char *what,
    size_t size)
{
	uint32_t count = seq_fifo_count(a);
	cm2_seq_word_t word_a, word_b;

	if (count != seq_fifo_count(b))
		return (describe(what, size, "the input chips hold %u and %u "
		    "words", count, seq_fifo_count(b)));
	for (uint32_t i = 0; i < count; i++) {
		(void)seq_fifo_peek(a, i, &word_a);
		(void)seq_fifo_peek(b, i, &word_b);
		if (word_a.data != word_b.data ||
		    word_a.parity_ok != word_b.parity_ok)
			return (describe(what, size, "the input chips' word "
			    "%u is 0x%08x and 0x%08x", i, word_a.data,
			    word_b.data));
	}
	return (false);
}

/*
 * Whether two output FIFOs' chips hold different words, oldest first,
 * each word with its quarter tag.
 */
static bool
ofifos_differ(const seq_ofifo_t *a, const seq_ofifo_t *b, char *what,
    size_t size)
{
	uint32_t count = seq_ofifo_count(a);
	seq_ofifo_word_t word_a, word_b;

	if (count != seq_ofifo_count(b))
		return (describe(what, size, "the output chips hold %u and "
		    "%u words", count, seq_ofifo_count(b)));
	for (uint32_t i = 0; i < count; i++) {
		(void)seq_ofifo_peek(a, i, &word_a);
		(void)seq_ofifo_peek(b, i, &word_b);
		if (word_a.data != word_b.data ||
		    word_a.parity_ok != word_b.parity_ok ||
		    word_a.quarter != word_b.quarter)
			return (describe(what, size, "the output chips' word "
			    "%u is 0x%08x (quarter %u) and 0x%08x (quarter "
			    "%u)", i, word_a.data, word_a.quarter,
			    word_b.data, word_b.quarter));
	}
	return (false);
}

/*
 * Whether section section_a of machine a differs from section section_b
 * of machine b, sections of one size: every canonical latch and source
 * field of the section, its written bits, its sense pipeline and count
 * of clocked bundles, and every canonical plane and element of each of
 * its chips, with the first COMPARED_ROWS rows of memory. Both arrays
 * are drained first.
 */
static bool
sections_differ(cm2_machine_t *a, uint32_t section_a, cm2_machine_t *b,
    uint32_t section_b, char *what, size_t size)
{
	static const cm2_array_item_kind_t section_kinds[] = {
		CM2_ARRAY_ITEM_SECTION, CM2_ARRAY_ITEM_WRITTEN,
		CM2_ARRAY_ITEM_PIPELINE,
	};
	static const cm2_array_item_kind_t chip_kinds[] = {
		CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_ITEM_CHIP,
		CM2_ARRAY_ITEM_MEMORY,
	};
	const cm2_array_params_t *params;
	compared_views_t views;
	uint32_t chips;
	cm2_error_t error;

	if (machine_array_view(a, &views.a, &error) != CM2_OK ||
	    machine_array_view(b, &views.b, &error) != CM2_OK)
		return (describe(what, size, "a drain failed: %s",
		    error.message));
	params = cm2_array_parameters(views.a.array);
	chips = params->processors / params->sections / 16;
	if (chips != CHIPS_PER_SECTION)
		return (describe(what, size, "a section of %u chips", chips));

	/* A section's items name no chip, and a chip's no section. */
	views.section_a = section_a;
	views.section_b = section_b;
	views.chip_a = views.chip_b = 0;
	for (size_t k = 0; k < CM2_NITEMS(section_kinds); k++) {
		if (kind_differs(&views, section_kinds[k], params->memory_bits,
		    what, size))
			return (true);
	}
	views.section_a = views.section_b = 0;
	for (uint32_t chip = 0; chip < chips; chip++) {
		views.chip_a = section_a * chips + chip;
		views.chip_b = section_b * chips + chip;
		for (size_t k = 0; k < CM2_NITEMS(chip_kinds); k++) {
			if (kind_differs(&views, chip_kinds[k], COMPARED_ROWS,
			    what, size))
				return (true);
		}
	}
	return (false);
}

/*
 * Whether any canonical, non-observation field of kind differs between
 * the two places views names: memory_rows rows of the fields that have
 * a row per memory row (the written-memory bits and a chip's memory),
 * one row of every other; and, of the sense pipeline, the outputs'
 * three entries and the one entry of the read-data register and of the
 * clocked count.
 */
static bool
kind_differs(const compared_views_t *views, cm2_array_item_kind_t kind,
    uint32_t memory_rows, char *what, size_t size)
{
	cm2_array_item_t item_a, item_b;

	for (uint32_t field = 0; field < cm2_array_field_count(kind);
	    field++) {
		const cm2_array_field_info_t *info =
		    cm2_array_field_info(kind, field);
		uint32_t rows = 1, first_entry = 0, entries = 1;

		if (!info->canonical || info->observation_only)
			continue;
		if (kind == CM2_ARRAY_ITEM_MEMORY ||
		    (kind == CM2_ARRAY_ITEM_WRITTEN &&
		    field == CM2_ARRAY_WRITTEN_MEMORY))
			rows = memory_rows;
		if (kind == CM2_ARRAY_ITEM_PIPELINE &&
		    field == CM2_ARRAY_PIPELINE_OUTPUTS)
			entries = CM2_ARRAY_PIPELINE_RDATA_ENTRY;
		if (kind == CM2_ARRAY_ITEM_PIPELINE &&
		    field == CM2_ARRAY_PIPELINE_RDATA)
			first_entry = CM2_ARRAY_PIPELINE_RDATA_ENTRY;
		if (kind == CM2_ARRAY_ITEM_PIPELINE &&
		    field == CM2_ARRAY_PIPELINE_CLOCKED)
			first_entry = CM2_ARRAY_PIPELINE_CLOCKED_ENTRY;

		for (uint32_t row = 0; row < rows; row++) {
			for (uint32_t e = first_entry;
			    e < first_entry + entries; e++) {
				bzero(&item_a, sizeof(item_a));
				item_a.kind = kind;
				item_a.field = field;
				item_a.row = row;
				item_a.entry = e;
				item_b = item_a;
				item_a.section = views->section_a;
				item_b.section = views->section_b;
				item_a.chip = views->chip_a;
				item_b.chip = views->chip_b;
				if (items_differ(&views->a, &item_a, &views->b,
				    &item_b, what, size))
					return (true);
			}
		}
	}
	return (false);
}

/* Whether one element reads differently in two views. */
static bool
items_differ(const cm2_array_view_t *view_a, const cm2_array_item_t *item_a,
    const cm2_array_view_t *view_b, const cm2_array_item_t *item_b,
    char *what, size_t size)
{
	uint64_t value_a = UINT64_MAX, value_b = UINT64_MAX;
	cm2_error_t error;

	if (cm2_array_read(view_a, item_a, &value_a, &error) != CM2_OK ||
	    cm2_array_read(view_b, item_b, &value_b, &error) != CM2_OK)
		return (describe(what, size, "a read of %s %s failed: %s",
		    cm2_array_item_kind_name(item_a->kind),
		    cm2_array_field_info(item_a->kind, item_a->field)->name,
		    error.message));
	if (value_a == value_b)
		return (false);
	return (describe(what, size, "%s %s of chip %u row %u section %u "
	    "entry %u is 0x%llx, and 0x%llx at chip %u section %u",
	    cm2_array_item_kind_name(item_a->kind),
	    cm2_array_field_info(item_a->kind, item_a->field)->name,
	    item_a->chip, item_a->row, item_a->section, item_a->entry,
	    (unsigned long long)value_a, (unsigned long long)value_b,
	    item_b->chip, item_b->section));
}

/* Whether the two arrays have issued different numbers of bundles. */
static bool
cycle_counts_differ(cm2_machine_t *a, cm2_machine_t *b, char *what,
    size_t size)
{
	const cm2_array_item_t cycle = { .kind = CM2_ARRAY_ITEM_COUNTER,
	    .field = CM2_ARRAY_COUNTER_CYCLE };
	cm2_array_view_t view_a, view_b;
	cm2_error_t error;

	if (machine_array_view(a, &view_a, &error) != CM2_OK ||
	    machine_array_view(b, &view_b, &error) != CM2_OK)
		return (describe(what, size, "a drain failed: %s",
		    error.message));
	return (items_differ(&view_a, &cycle, &view_b, &cycle, what, size));
}

/* Whether the two inference records differ, each read drained. */
static bool
records_differ(cm2_machine_t *a, cm2_machine_t *b, char *what, size_t size)
{
	cm2_inference_record_t record_a, record_b;
	bool has_a, has_b;
	cm2_error_t error;

	if (machine_inferences(a, &record_a, &error) != CM2_OK ||
	    machine_inferences(b, &record_b, &error) != CM2_OK)
		return (describe(what, size, "a drain failed: %s",
		    error.message));
	for (int i = CM2_INFERENCE_NONE + 1; i < CM2_INFERENCE_COUNT; i++) {
		/* A cycle is written only for an inference exercised. */
		uint64_t cycle_a = 0, cycle_b = 0;

		has_a = cm2_inference_exercised(&record_a, (cm2_inference_t)i,
		    &cycle_a);
		has_b = cm2_inference_exercised(&record_b, (cm2_inference_t)i,
		    &cycle_b);
		if (has_a != has_b || (has_a && cycle_a != cycle_b))
			return (describe(what, size, "the records differ at "
			    "%s: %s at %llu, %s at %llu",
			    cm2_inference_info((cm2_inference_t)i)->name,
			    has_a ? "exercised" : "not", (unsigned long long)
			    cycle_a, has_b ? "exercised" : "not",
			    (unsigned long long)cycle_b));
	}
	return (false);
}

/* Whether the two machines' stop records differ, text included. */
static bool
stops_differ(const cm2_machine_t *a, const cm2_machine_t *b, char *what,
    size_t size)
{
	cm2_machine_stop_t stop_a, stop_b;
	cm2_status_t status_a, status_b;
	cm2_error_t error;

	status_a = cm2_machine_stop(a, &stop_a, &error);
	status_b = cm2_machine_stop(b, &stop_b, &error);
	if (status_a != status_b)
		return (describe(what, size, "one machine stopped: %s",
		    status_a == CM2_OK ? stop_a.explanation.message :
		    stop_b.explanation.message));
	if (status_a != CM2_OK)
		return (false);
	if (cm2_machine_stop_code(&stop_a) != cm2_machine_stop_code(&stop_b) ||
	    stop_a.cycle != stop_b.cycle || stop_a.time_ns != stop_b.time_ns ||
	    strcmp(stop_a.explanation.message, stop_b.explanation.message) != 0)
		return (describe(what, size, "the stops differ: 0x%08x at "
		    "%llu (%s) and 0x%08x at %llu (%s)",
		    cm2_machine_stop_code(&stop_a),
		    (unsigned long long)stop_a.time_ns,
		    stop_a.explanation.message, cm2_machine_stop_code(&stop_b),
		    (unsigned long long)stop_b.time_ns,
		    stop_b.explanation.message));
	return (false);
}

static bool
describe(char *what, size_t size, const char *format, ...)
{
	va_list arguments;

	va_start(arguments, format);
	(void)vsnprintf(what, size, format, arguments);
	va_end(arguments);
	return (true);
}

/*
 * The bring-up of core 0 as a group of one, the other cores halted.
 * Both machines receive one sequence of writes: the CSR's set-up word,
 * the halting pulse, which R0's power-up value of 0 sends to every
 * core, a download of core 0's words with core 0 alone in host 0's
 * write group, and the starting pulse with core 0 alone again. On the
 * machine of four, sequencers 1 to 3 are then parked, each a group of
 * its own, and halted, held in reset by the halting pulse; on the
 * machine of one the parked ports name sequencers it lacks, which the
 * Nexus ignores (manual 3.3).
 */
static cm2_status_t
bring_up_core_0_alone(cm2_machine_t *m, const seq_loops_program_t *program,
    cm2_error_t *error)
{
	machine_drive_write_t *write = machine_drive_native_write;
	cm2_status_t status;

	status = machine_drive_write(m, MACHINE_DRIVE_CSR,
	    MACHINE_DRIVE_CSR_SETUP, error);
	if (status != CM2_OK)
		return (status);

	status = machine_drive_halt(write, m, error);
	if (status != CM2_OK)
		return (status);

	status = machine_drive_download_each(write, m, 1, program, error);
	if (status != CM2_OK)
		return (status);

	status = machine_drive_alone(write, m, 0, error);
	if (status != CM2_OK)
		return (status);
	return (machine_drive_start(write, m, error));
}

/*
 * Whether the machine of one, one, and the machine of four, four, differ
 * in what a group of one must share with the machine of one while the
 * other cores are halted: modeled time, the stop record, the inference
 * record, the warnings, the microcycles drawn, the array's cycle count
 * and core 0; and, with with_section, section 0 and core 0's control
 * store, both large enough that they are compared only at the sections'
 * cadence.
 */
static bool
alone_differs(cm2_machine_t *one, cm2_machine_t *four, bool with_section,
    char *what, size_t size)
{
	uint8_t running = seq_running_mask(machine_seq(four));
	cm2_machine_route_t route;

	/* The comparison means something only while core 0 is alone. */
	cm2_machine_route(four, &route);
	if ((running & ~1u) != 0 || route.group[0] != 0x1)
		return (describe(what, size, "the machine of four runs cores "
		    "0x%x, and core 0's group is 0x%x", running,
		    route.group[0]));
	if (cm2_machine_now_ns(one) != cm2_machine_now_ns(four))
		return (describe(what, size, "times %llu and %llu ns",
		    (unsigned long long)cm2_machine_now_ns(one),
		    (unsigned long long)cm2_machine_now_ns(four)));
	if (stops_differ(one, four, what, size) ||
	    records_differ(one, four, what, size))
		return (true);
	if (cm2_machine_warning_count(one) != cm2_machine_warning_count(four))
		return (describe(what, size, "%llu and %llu warnings",
		    (unsigned long long)cm2_machine_warning_count(one),
		    (unsigned long long)cm2_machine_warning_count(four)));
	if (machine_microcycles(one) != machine_microcycles(four))
		return (describe(what, size, "%llu and %llu microcycles",
		    (unsigned long long)machine_microcycles(one),
		    (unsigned long long)machine_microcycles(four)));
	if (cycle_counts_differ(one, four, what, size))
		return (true);
	if (cores_differ(machine_seq(one), 0, machine_seq(four), 0,
	    with_section, what, size))
		return (true);
	return (with_section && sections_differ(one, 0, four, 0, what, size));
}

/*
 * One script on the machine of one and the machine of four with core 0
 * alone, compared after the bring-up and after every step; the sections
 * every extent->section_every steps and after the last. The comparison
 * ends at the first difference or when the machine of one stops.
 */
static void
run_alone_script(test_context_t *context, const machine_script_t *script,
    const extent_t *extent, const char *label)
{
	cm2_machine_t *one = NULL, *four = NULL;
	step_result_t result_one, result_four;
	char what[WHAT_SIZE];
	cm2_error_t error;

	if (!create_machine(context, &partition_8k_1, &one) ||
	    !create_machine(context, &partition_32k_4, &four))
		goto out;
	if (!TEST_REQUIRE_STATUS(context, bring_up_core_0_alone(one,
	    &script->program, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, bring_up_core_0_alone(four,
	    &script->program, &error), CM2_OK, &error))
		goto out;
	if (!TEST_REQUIRE(context, !alone_differs(one, four, true, what,
	    sizeof(what)), "%s, after the bring-up: %s", label, what))
		goto out;

	for (size_t i = 0; i < script->pair.count; i++) {
		bool with_section = (i + 1) % extent->section_every == 0 ||
		    i + 1 == script->pair.count;

		take_step(one, &script->steps[i], &result_one);
		take_step(four, &script->steps[i], &result_four);
		if (!TEST_REQUIRE(context, !step_results_differ(&result_one,
		    &result_four, true, what, sizeof(what)), "%s, step %zu: %s",
		    label, i, what))
			break;
		if (!TEST_REQUIRE(context, !alone_differs(one, four,
		    with_section, what, sizeof(what)), "%s, after step %zu: %s",
		    label, i, what))
			break;
		if (result_one.reply.run == CM2_MACHINE_STOPPED ||
		    result_one.run == CM2_MACHINE_STOPPED)
			break;
	}
out:
	cm2_machine_destroy(four);
	cm2_machine_destroy(one);
}

/*
 * Remove from script the input-FIFO writes it issues while a reset
 * pulse holds the core in reset: from a UCSR0 write with the reset bit
 * set until the UCSR0 write that clears it. Such a push stops the run
 * with push-in-reset (the engine pairs keep them to cover that stop),
 * which would end these comparisons after a few steps.
 */
static void
drop_pushes_in_reset(machine_script_t *script)
{
	bool in_reset = false;
	size_t kept = 0;

	for (size_t i = 0; i < script->pair.count; i++) {
		const machine_pair_step_t *step = &script->steps[i];

		if (step->kind == MACHINE_PAIR_WRITE &&
		    step->offset == MACHINE_DRIVE_UCSR0)
			in_reset = (step->value & SEQ_UCSR0_RESET) != 0;
		if (step->kind == MACHINE_PAIR_PUSH && in_reset)
			continue;
		script->steps[kept++] = *step;
	}
	script->pair.count = kept;
}

/*
 * The group of one, the others halted: a sequencer alone in its group,
 * with every other core halted, is the machine of one sequencer. Each
 * workload of machine_scripts.h, the copy loop with its resets, the core
 * that pops nothing and random loop programs, runs random scripts on
 * both machines.
 */
static void
test_group_of_one_alone(test_context_t *context)
{
	static const machine_script_workload_t workloads[] = {
	    MACHINE_SCRIPT_COPY, MACHINE_SCRIPT_POP_NOTHING,
	    MACHINE_SCRIPT_LOOPS
	};
	extent_t extent = extent_for(context);
	uint64_t rng = UINT64_C(0x6a09e667f3bcc908);
	machine_script_t *script;
	char label[64];

	script = malloc(sizeof(*script));
	if (!TEST_REQUIRE(context, script != NULL, "no memory for a script"))
		return;
	for (size_t w = 0; w < CM2_NITEMS(workloads); w++) {
		for (int trial = 0; trial < extent.trials; trial++) {
			machine_script_build(&rng, script, &extent.runs,
			    workloads[w], NULL, extent.steps, MICROCYCLES, false);
			drop_pushes_in_reset(script);
			(void)snprintf(label, sizeof(label), "workload %zu, "
			    "trial %d", w, trial);
			run_alone_script(context, script, &extent, label);
		}
	}
	free(script);
}

/*
 * The group of one beside running partitions: core 0, alone in its
 * group, behaves as on the machine of one while the other cores run
 * microcode of their own, slot by slot of core 0, in its registers, its
 * section and every reply, though not in modeled time. Shared slots
 * last as long as the longest record among the cores that execute them,
 * so the two machines reach core 0's slots at different times, and the
 * comparison is by core 0's own slots: a log of each machine's core-0
 * slots, kept by the slot observer, and host operations issued on both
 * machines between the same two of them.
 *
 * A host access completes some time after its cut, and each machine
 * runs the slots that begin before the completion, so after an access
 * the machines may have run different numbers of core 0's slots. The
 * lagging machine is then stepped, slot by slot, until both have run as
 * many. The next access is stamped at the machine's current time, which
 * is either an access's completion, after which every slot that began
 * before it has run, or the first nanosecond after the start of the last
 * slot stepped; either way it is cut before core 0's next slot.
 *
 * Idle skipping is off on both machines: a skip runs many slots without
 * the observer, and the two machines skip different periods, since the
 * other cores of the machine of four take part in its loops.
 */

/* The slots of core 0 a script's run of amount ns stands for. */
#define RUN_NS_PER_SLOT		150u

/* Core 0's slots on one machine, as the slot observer reports them. */
typedef struct core_0_log {
	seq_slot_observer_t	 observer;
	const seq_params_t	*params;	/* for the core's encoding */
	uint64_t		*digest;	/* one per slot of core 0 */
	size_t			 count;
	size_t			 capacity;
	bool			 full;		/* a digest found no room */
} core_0_log_t;

/* FNV-1a over bytes, continuing from *digest. */
static void
fold_bytes(uint64_t *digest, const void *bytes, size_t length)
{
	const uint8_t *p = bytes;

	for (size_t i = 0; i < length; i++)
		*digest = (*digest ^ p[i]) * UINT64_C(0x100000001b3);
}

static void
fold_sink(void *self, const uint8_t *bytes, size_t length)
{
	fold_bytes(self, bytes, length);
}

/*
 * The slot observer of a core-0 log: one digest of what core 0 received
 * and produced in each slot it executed, its samples, its registers
 * after the slot in their saved encoding, whether the word loaded the
 * monitor's count, and its effects record, which holds its section
 * record and its timing record. The samples and the effects record are
 * folded byte for byte, padding included, as the run-ahead pair
 * compares them: the scheduler zeroes both before it writes a member.
 */
static void
log_core_0_slot(void *self, uint32_t core, const seq_samples_t *samples,
    const seq_delta_t *delta, const seq_effects_t *fx)
{
	core_0_log_t *log = self;
	uint64_t digest = UINT64_C(0xcbf29ce484222325);
	const cm2_schema_writer_t writer = { .sink = fold_sink,
	    .self = &digest };
	uint64_t *grown;

	if (core != 0)
		return;
	fold_bytes(&digest, samples, sizeof(*samples));
	seq_core_encode(&delta->next, log->params, &writer);
	fold_bytes(&digest, &delta->pm_replaced, sizeof(delta->pm_replaced));
	fold_bytes(&digest, fx, sizeof(*fx));

	if (log->count == log->capacity) {
		size_t capacity = log->capacity == 0 ? 1024 :
		    2 * log->capacity;

		grown = realloc(log->digest, capacity * sizeof(*grown));
		if (grown == NULL) {
			log->full = true;
			return;
		}
		log->digest = grown;
		log->capacity = capacity;
	}
	log->digest[log->count++] = digest;
}

static void
log_attach(core_0_log_t *log, cm2_machine_t *m)
{
	bzero(log, sizeof(*log));
	log->observer.self = log;
	log->observer.core_slot = log_core_0_slot;
	log->params = seq_params_of(machine_seq(m));
	machine_observe_slots(m, &log->observer);
}

static void
log_release(core_0_log_t *log)
{
	free(log->digest);
	log->digest = NULL;
}

static bool
core_0_runs(const cm2_machine_t *m)
{
	return ((seq_running_mask(machine_seq(m)) & 1u) != 0);
}

/*
 * Step m slot by slot until core 0 has executed target slots; false when
 * core 0 stops running first, the run ends or the log has no room for
 * another slot. With idle skipping off,
 * every slot of a machine whose core 0 runs is one of core 0's.
 */
static bool
step_core_0_to(cm2_machine_t *m, const core_0_log_t *log, uint64_t target)
{
	cm2_machine_run_t run;
	cm2_error_t error;
	uint64_t ran;

	while (log->count < target) {
		if (!core_0_runs(m) || log->full)
			return (false);
		if (cm2_machine_step(m, 1, &ran, &run, &error) != CM2_OK ||
		    run != CM2_MACHINE_REACHED || ran != 1)
			return (false);
	}
	return (true);
}

/* Whether the machine's run has ended in a stop or a failure. */
static bool
machine_stopped(const cm2_machine_t *m)
{
	cm2_machine_stop_t stop;
	cm2_error_t error;

	return (cm2_machine_stop(m, &stop, &error) == CM2_OK);
}

/* The explanation of m's stop, or a note that it has none. */
static const char *
stop_text(const cm2_machine_t *m, cm2_machine_stop_t *stop)
{
	cm2_error_t error;

	if (cm2_machine_stop(m, stop, &error) != CM2_OK)
		return ("no stop");
	return (stop->explanation.message);
}

/*
 * Bring both machines to the same count of core 0's slots, the larger:
 * true, described, when the lagging machine cannot get there, its core 0
 * halted or its run ended.
 */
static bool
align_core_0(cm2_machine_t *one, core_0_log_t *log_one, cm2_machine_t *four,
    core_0_log_t *log_four, char *what, size_t size)
{
	uint64_t target = log_one->count > log_four->count ? log_one->count :
	    log_four->count;
	cm2_machine_stop_t stop_one, stop_four;

	if (!step_core_0_to(one, log_one, target) ||
	    !step_core_0_to(four, log_four, target))
		return (describe(what, size, "core 0 ran %zu and %zu slots, "
		    "and the lagging machine cannot run to %llu (%s; %s)",
		    log_one->count, log_four->count,
		    (unsigned long long)target, stop_text(one, &stop_one),
		    stop_text(four, &stop_four)));
	return (false);
}

/*
 * Whether the two machines differ in what a group of one beside running
 * partitions shares with the machine of one, once aligned: the logs of
 * core 0's slots, slot by slot, core 0 itself and, with with_section,
 * section 0 and core 0's control store.
 */
static bool
beside_differs(cm2_machine_t *one, const core_0_log_t *log_one,
    cm2_machine_t *four, const core_0_log_t *log_four, bool with_section,
    char *what, size_t size)
{
	if (log_one->full || log_four->full)
		return (describe(what, size, "no memory for a slot log"));
	if (log_one->count != log_four->count)
		return (describe(what, size, "core 0 ran %zu and %zu slots",
		    log_one->count, log_four->count));
	for (size_t k = 0; k < log_one->count; k++) {
		if (log_one->digest[k] != log_four->digest[k])
			return (describe(what, size, "core 0's slot %zu "
			    "differs", k));
	}
	if (cores_differ(machine_seq(one), 0, machine_seq(four), 0,
	    with_section, what, size))
		return (true);
	return (with_section && sections_differ(one, 0, four, 0, what, size));
}

/* Whether a word of program pushes an output word. */
static bool
pushes_output(const seq_loops_program_t *program)
{
	microword_t w;

	for (size_t i = 0; i < program->count; i++) {
		microword_decode(&program->words[i].raw, &w);
		if (w.ybus_dest_sel == MICROWORD_YBUS_DEST_SEL_OFIFO)
			return (true);
	}
	return (false);
}

/*
 * A random loop program for core into *program, from *rng: the first
 * drawn that pushes no output word, since no host reads the other
 * partitions' output FIFOs and a FIFO that overruns stops the machine.
 */
static void
draw_quiet_program(uint64_t *rng, uint32_t core,
    seq_loops_program_t *program)
{
	for (int tries = 0; tries < 256; tries++) {
		bzero(program, sizeof(*program));
		seq_loops_random_program(rng, core, program);
		if (!pushes_output(program))
			return;
	}
	fprintf(stderr, "draw_quiet_program: every program pushes\n");
	abort();
}

/*
 * The other partitions of the machine of four: core 1 alone, running a
 * random loop program of its own, and cores 2 and 3 a gang of two in
 * step, running one random loop program, each core entering its program
 * through a jump at address 0. None of their programs pushes an output
 * word. Their words join program, whose core-0 words are the script's.
 */
static void
put_other_partitions(uint64_t *rng, seq_loops_program_t *program)
{
	seq_loops_program_t drawn[3];
	uint64_t gang_rng;

	draw_quiet_program(rng, 1, &drawn[0]);
	gang_rng = *rng;
	draw_quiet_program(rng, 2, &drawn[1]);
	draw_quiet_program(&gang_rng, 3, &drawn[2]);
	for (uint32_t x = 1; x < 4; x++) {
		seq_loops_program_t *own = &drawn[x - 1];

		PUT(own, x, 0, SEQ_LOOPS_JUMP(own->registers[x].next_address));
		if (program->count + own->count > SEQ_LOOPS_PROGRAM_WORDS) {
			fprintf(stderr, "put_other_partitions: the program is "
			    "full\n");
			abort();
		}
		for (size_t i = 0; i < own->count; i++)
			program->words[program->count++] = own->words[i];
	}
}

/*
 * The bring-up of the machine of four beside running partitions: the
 * CSR's set-up word and the halting pulse, every core's own words, then
 * core 1 started alone, cores 2 and 3 started as host 0's write group
 * with cores 0 and 1 parked, then cores 2 and 3 joined as a gang of
 * host 1 and core 0 started alone. Core 0 receives the writes the
 * machine of one does in bring_up_core_0_alone(); the others reach other
 * groups while core 0 is halted. Both bring-ups end with an R0 write
 * leaving core 0 alone in host 0's write group and the starting pulse,
 * so that HSTAT, which shows the last register selected, reads alike.
 */
static cm2_status_t
bring_up_beside(cm2_machine_t *m, const seq_loops_program_t *program,
    cm2_error_t *error)
{
	machine_drive_write_t *write = machine_drive_native_write;
	cm2_status_t status;

	status = machine_drive_write(m, MACHINE_DRIVE_CSR,
	    MACHINE_DRIVE_CSR_SETUP, error);
	if (status != CM2_OK)
		return (status);
	status = machine_drive_halt(write, m, error);
	if (status != CM2_OK)
		return (status);
	status = machine_drive_download_each(write, m, 4, program, error);
	if (status != CM2_OK)
		return (status);

	status = machine_drive_alone(write, m, 1, error);
	if (status != CM2_OK)
		return (status);
	status = machine_drive_start(write, m, error);
	if (status != CM2_OK)
		return (status);

	status = machine_drive_park(write, m, 0x3, error);
	if (status != CM2_OK)
		return (status);
	status = machine_drive_start(write, m, error);
	if (status != CM2_OK)
		return (status);

	/*
	 * Cores 2 and 3, started together on one program, are in step, and
	 * join as host 1's write group; core 1 stays a group alone by its
	 * disable bit, and core 0 is the whole of host 0's write group,
	 * which the starting pulse then reaches.
	 */
	status = machine_drive_write(m, MACHINE_DRIVE_R0, R0_PORT(0, 0) |
	    R0_PORT(1, R0_PORT_DISABLE) | R0_PORT(2, 1) | R0_PORT(3, 1),
	    error);
	if (status != CM2_OK)
		return (status);
	return (machine_drive_start(write, m, error));
}

/*
 * Make core 0's monitor count only what both machines share: a sticky
 * mode that counts real time or refreshes, which the shared slots'
 * lengths decide and the other partitions therefore change, becomes the
 * sticky count of slots, which they do not.
 */
static void
count_slots_only(seq_loops_program_t *program)
{
	microword_t w;

	for (size_t i = 0; i < program->count; i++) {
		cm2_microword_t *raw = &program->words[i].raw;

		if (program->words[i].core != 0)
			continue;
		microword_decode(raw, &w);
		if (w.perf_mon != MICROWORD_PERF_MON_STICKY_COUNT_REAL_TIME &&
		    w.perf_mon != MICROWORD_PERF_MON_STICKY_COUNT_REFRESH)
			continue;
		(void)microword_field_set(raw, MICROWORD_FIELD_PERF_MON,
		    MICROWORD_PERF_MON_STICKY_INCREMENT_COUNTER);
		microword_set_parity(raw);
	}
}

/*
 * Whether a script's step is a host operation that waits on core 0 for
 * modeled time, which the comparison beside running partitions leaves
 * out, since modeled time is not shared there: a pop of an empty output
 * FIFO waits until a word arrives or the FEBI's HBUS timeout ends it,
 * and the timeout counts nanoseconds, which pass at different rates of
 * core 0's slots on the two machines.
 */
static bool
waits_in_time(const cm2_machine_t *one, const machine_pair_step_t *step)
{
	const seq_core_t *core_0 = seq_core(machine_seq(one), 0);
	seq_memories_view_t mem;

	if (step->kind != MACHINE_PAIR_READ ||
	    step->offset != MACHINE_DRIVE_FIFO)
		return (false);
	seq_memories_view(machine_seq(one), 0, &mem);
	return (seq_ofifo_count(mem.ofifo) == 0 && !core_0->ofifo_pending_valid);
}

/* The slots of core 0 a script's run or slot step stands for. */
static uint64_t
core_0_slots_of(const machine_pair_step_t *step)
{
	if (step->kind == MACHINE_PAIR_RUN)
		return (1 + step->amount / RUN_NS_PER_SLOT);
	return (step->amount);
}

/*
 * One step beside running partitions: a host operation on both machines
 * at each one's current time, with the replies compared but for their
 * completions, or core 0's slots a run stands for on each; then the
 * machines aligned on core 0's slots. False, described, at a
 * difference.
 */
static bool
take_beside_step(cm2_machine_t *one, core_0_log_t *log_one,
    cm2_machine_t *four, core_0_log_t *log_four,
    const machine_pair_step_t *step, char *what, size_t size)
{
	step_result_t result_one, result_four;
	uint64_t target;

	switch (step->kind) {
	case MACHINE_PAIR_READ:
	case MACHINE_PAIR_WRITE:
	case MACHINE_PAIR_PUSH:
		take_step(one, step, &result_one);
		take_step(four, step, &result_four);
		if (step_results_differ(&result_one, &result_four, false, what,
		    size))
			return (false);
		break;
	case MACHINE_PAIR_RUN:
	case MACHINE_PAIR_STEP:
		/*
		 * A run may fall short of its slots: a halted core 0 runs
		 * none, and a stop ends the run. Both machines must fall
		 * short alike, which the alignment, the comparison of the
		 * logs and of the stops check.
		 */
		target = log_one->count + core_0_slots_of(step);
		(void)step_core_0_to(one, log_one, target);
		(void)step_core_0_to(four, log_four, target);
		break;
	}
	return (!align_core_0(one, log_one, four, log_four, what, size));
}

/*
 * Whether the two machines' runs ended differently: one stopped and not
 * the other, or with another stop or explanation. The stamps may
 * differ. The other partitions' programs cannot stop, so a stop is core
 * 0's and both machines must meet it.
 */
static bool
beside_stops_differ(const cm2_machine_t *one, const cm2_machine_t *four,
    char *what, size_t size)
{
	cm2_machine_stop_t stop_one, stop_four;
	const char *text_one = stop_text(one, &stop_one);
	const char *text_four = stop_text(four, &stop_four);

	if (machine_stopped(one) != machine_stopped(four) ||
	    strcmp(text_one, text_four) != 0 || (machine_stopped(one) &&
	    cm2_machine_stop_code(&stop_one) !=
	    cm2_machine_stop_code(&stop_four)))
		return (describe(what, size, "the runs ended in %s and %s",
		    text_one, text_four));
	return (false);
}

/*
 * When one machine's run has ended, step the other's core 0 to one slot
 * past the stopped machine's count, so that a stop of core 0 is met on
 * both: a host access's completion may have run the stopping slot on
 * one machine only. A stopped slot commits nothing and is not logged.
 */
static void
meet_stop(cm2_machine_t *one, core_0_log_t *log_one, cm2_machine_t *four,
    core_0_log_t *log_four)
{
	if (machine_stopped(one) && !machine_stopped(four))
		(void)step_core_0_to(four, log_four, log_one->count + 1);
	else if (machine_stopped(four) && !machine_stopped(one))
		(void)step_core_0_to(one, log_one, log_four->count + 1);
}

/*
 * Whether the machine of four is not laid out as the bring-up forms it:
 * core 0 alone, core 1 alone and cores 2 and 3 a gang, cores 1 to 3
 * running, which their programs, never halting, keep doing until a stop.
 */
static bool
beside_groups_wrong(const cm2_machine_t *four, char *what, size_t size)
{
	static const uint8_t expected[] = { 0x1, 0x2, 0xc, 0xc };
	uint8_t others = seq_running_mask(machine_seq(four)) & 0xe;
	cm2_machine_route_t route;

	cm2_machine_route(four, &route);
	if (bcmp(route.group, expected, sizeof(expected)) != 0)
		return (describe(what, size, "the groups are %x %x %x %x, not "
		    "1 2 c c", route.group[0], route.group[1], route.group[2],
		    route.group[3]));
	if (others != 0xe)
		return (describe(what, size, "the other partitions run only "
		    "cores 0x%x", others));
	return (false);
}

/*
 * One script on the machine of one and on the machine of four beside
 * its running partitions. The comparison ends at the first difference,
 * or when a run ends, which both must end alike.
 */
static void
run_beside_script(test_context_t *context, machine_script_t *script,
    uint64_t *rng, const extent_t *extent, const char *label)
{
	cm2_machine_t *one = NULL, *four = NULL;
	core_0_log_t log_one, log_four;
	char what[WHAT_SIZE];
	cm2_error_t error;
	bool diverged;

	bzero(&log_one, sizeof(log_one));
	bzero(&log_four, sizeof(log_four));
	if (!create_observed_machine(context, &partition_8k_1, &one) ||
	    !create_observed_machine(context, &partition_32k_4, &four))
		goto out;
	log_attach(&log_one, one);
	log_attach(&log_four, four);

	/*
	 * Both programs are complete before either bring-up: the machine of
	 * one downloads core 0's words alone, so the other partitions' words
	 * reach only the machine of four.
	 */
	count_slots_only(&script->program);
	put_other_partitions(rng, &script->program);
	if (!TEST_REQUIRE_STATUS(context, bring_up_core_0_alone(one,
	    &script->program, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, bring_up_beside(four,
	    &script->program, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE(context, !beside_groups_wrong(four, what,
	    sizeof(what)), "%s: %s", label, what))
		goto out;
	diverged = align_core_0(one, &log_one, four, &log_four, what,
	    sizeof(what));
	if (!diverged)
		diverged = beside_differs(one, &log_one, four, &log_four, true,
		    what, sizeof(what));
	if (!TEST_REQUIRE(context, !diverged, "%s, after the bring-up: %s",
	    label, what))
		goto out;

	for (size_t i = 0; i < script->pair.count; i++) {
		const machine_pair_step_t *step = &script->steps[i];
		bool with_section = (i + 1) % extent->section_every == 0 ||
		    i + 1 == script->pair.count;

		if (!waits_in_time(one, step) && !TEST_REQUIRE(context,
		    take_beside_step(one, &log_one, four, &log_four, step,
		    what, sizeof(what)), "%s, step %zu: %s", label, i, what))
			break;
		if (machine_stopped(one) || machine_stopped(four)) {
			meet_stop(one, &log_one, four, &log_four);
			diverged = beside_stops_differ(one, four, what,
			    sizeof(what));
			if (!diverged)
				diverged = beside_differs(one, &log_one, four,
				    &log_four, false, what, sizeof(what));
			TEST_CHECK(context, !diverged, "%s, step %zu: %s",
			    label, i, what);
			break;
		}
		if (!TEST_REQUIRE(context, !beside_differs(one, &log_one, four,
		    &log_four, with_section, what, sizeof(what)), "%s, after "
		    "step %zu: %s", label, i, what) ||
		    !TEST_REQUIRE(context, !beside_groups_wrong(four, what,
		    sizeof(what)), "%s, after step %zu: %s", label, i, what))
			break;
	}
out:
	cm2_machine_destroy(four);
	cm2_machine_destroy(one);
	log_release(&log_four);
	log_release(&log_one);
}

/*
 * The group of one beside running partitions: core 0, alone in its
 * group beside a partition of one and a gang of two, each running random
 * microcode of its own, executes on the machine of four what the machine
 * of one executes, given the same host operations between the same pairs
 * of core 0's slots.
 */
static void
test_group_of_one_beside_partitions(test_context_t *context)
{
	static const machine_script_workload_t workloads[] = {
	    MACHINE_SCRIPT_COPY, MACHINE_SCRIPT_POP_NOTHING,
	    MACHINE_SCRIPT_LOOPS
	};
	extent_t extent = extent_for(context);
	uint64_t rng = UINT64_C(0xbb67ae8584caa73b);
	machine_script_t *script;
	char label[64];

	script = malloc(sizeof(*script));
	if (!TEST_REQUIRE(context, script != NULL, "no memory for a script"))
		return;
	for (size_t w = 0; w < CM2_NITEMS(workloads); w++) {
		for (int trial = 0; trial < extent.trials; trial++) {
			machine_script_build(&rng, script, &extent.runs,
			    workloads[w], NULL, extent.steps, MICROCYCLES, false);
			drop_pushes_in_reset(script);
			(void)snprintf(label, sizeof(label), "workload %zu, "
			    "trial %d", w, trial);
			run_beside_script(context, script, &rng, &extent,
			    label);
		}
	}
	free(script);
}

/*
 * The coupling one clock makes: every section's slot begins and ends
 * together, so a long word in one partition stretches the slot of
 * another, and a host access at a fixed stamp finds that partition's
 * count lower than on the machine of one. In the case pinned here core
 * 0, alone in its group, runs 4-tick words, the first clearing a register
 * and each word of the loop after it adding one; core 1, in another
 * partition, runs 14-tick words from the slot 8 ticks after the clearing
 * word's start. The two cores start in one slot and run one delay loop,
 * so that core 1's words keep their place beside core 0's, and are then
 * split into two groups.
 *
 * A slot lasts as long as the timing records its sections hold from
 * their previous slot, the cost model's pending records, so the slot 8
 * ticks after the clearing word lasts 14 ticks because core 1's word in
 * the slot before it, 4 ticks after the clearing word, is a 14-tick
 * word.
 */
#define COUPLING_COUNT_REG	5	/* core 0's count */
#define COUPLING_DELAY_REG	6	/* the delay loop's count */
#define COUPLING_DELAY		100	/* iterations: 800 ticks, 28.6 us */
#define COUPLING_CLEAR		3	/* the clearing word's address */
#define COUPLING_LOOP		4	/* the counting loop's one word */
#define COUPLING_STAMP_NS	429	/* the access, after the clearing */
#define COUPLING_CUT		13	/* its cut, ticks after the clearing */

/* The ticks core 0's three slots after the clearing word begin at. */
typedef struct coupling_timeline {
	const char		*machine;
	const cm2_partition_t	*partition;
	uint64_t		 starts[3];	/* after the clearing word's */
	uint64_t		 count;		/* what the access finds */
} coupling_timeline_t;

static const cm2_partition_t partition_16k_2 = { 16384, 2 };

static void
put_coupling_program(seq_loops_program_t *program)
{
	bzero(program, sizeof(*program));
	for (uint32_t x = 0; x < 2; x++) {
		PUT(program, x, 0, SEQ_LOOPS_LOAD(COUPLING_DELAY_REG,
		    COUPLING_DELAY));
		PUT(program, x, 1, SEQ_LOOPS_COUNT_DOWN(COUPLING_DELAY_REG));
		PUT(program, x, 2, SEQ_LOOPS_BRANCH(MICROWORD_BR_CNTL_ADDR_ZERO,
		    1, 1));
	}
	PUT(program, 0, COUPLING_CLEAR, SEQ_LOOPS_LOAD(COUPLING_COUNT_REG, 0));
	PUT(program, 0, COUPLING_LOOP, SEQ_LOOPS_COUNT_UP(COUPLING_COUNT_REG),
	    SEQ_LOOPS_JUMP(COUPLING_LOOP));
	PUT(program, 1, COUPLING_CLEAR,
	    FIELD(CLK_CNTL, MICROWORD_CLK_CNTL_4_TICK));
	PUT(program, 1, COUPLING_LOOP,
	    FIELD(CLK_CNTL, MICROWORD_CLK_CNTL_14_TICK),
	    SEQ_LOOPS_JUMP(COUPLING_LOOP));
}

/* The start tick of the slot that ran last, from the step's stamp. */
static uint64_t
last_slot_start(const cm2_machine_t *m)
{
	uint64_t tick = 0;
	cm2_error_t error;

	/*
	 * A slot step stamps the first nanosecond strictly after the slot's
	 * start, which lies within the tick after it. The conversion fails
	 * only for a time no case reaches.
	 */
	if (cm2_time_tick_ceil(cm2_machine_now_ns(m), CM2_CLOCK_HZ, &tick,
	    &error) != CM2_OK) {
		fprintf(stderr, "last_slot_start: %s\n", error.message);
		abort();
	}
	return (tick - 1);
}

/*
 * Build the machine of partition, bring both programs up, split the
 * cores and step until core 0 has executed the clearing word; *clear
 * then holds that slot's start tick. False when a step fails.
 */
static bool
start_coupling(test_context_t *context, const cm2_partition_t *partition,
    cm2_machine_t **m, uint64_t *clear)
{
	machine_drive_write_t *write = machine_drive_native_write;
	seq_loops_program_t program;
	cm2_machine_run_t run;
	cm2_error_t error;
	uint64_t ran;

	put_coupling_program(&program);
	if (!create_machine(context, partition, m))
		return (false);
	if (!TEST_REQUIRE_STATUS(context, machine_drive_bring_up_each(write,
	    *m, partition->sequencers, &program, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, machine_drive_alone(write, *m, 0,
	    &error), CM2_OK, &error))
		return (false);
	if (!TEST_REQUIRE(context, machine_inspect_register(context, *m, 0,
	    "micro-address", 0) < COUPLING_CLEAR, "%u/%u: core 0 left the "
	    "delay loop during the bring-up", partition->processors,
	    partition->sequencers))
		return (false);
	/* The delay loop runs 2 * COUPLING_DELAY slots, the bring-up some. */
	for (int n = 0; machine_inspect_register(context, *m, 0,
	    "micro-address", 0) != COUPLING_LOOP; n++) {
		if (!TEST_REQUIRE(context, n < 4 * COUPLING_DELAY, "%u/%u: "
		    "core 0 never reached the counting loop",
		    partition->processors, partition->sequencers) ||
		    !TEST_REQUIRE_STATUS(context, cm2_machine_step(*m, 1, &ran,
		    &run, &error), CM2_OK, &error) ||
		    !TEST_REQUIRE(context, run == CM2_MACHINE_REACHED,
		    "%u/%u: the run ended", partition->processors,
		    partition->sequencers))
			return (false);
	}
	*clear = last_slot_start(*m);
	return (true);
}

/*
 * The timeline on machine: the start ticks of core 0's next three slots,
 * stepped one at a time; then, on a second machine of the same start, an
 * access stamped COUPLING_STAMP_NS after the clearing word's start that
 * halts core 0, and the count it leaves.
 */
static void
check_coupling(test_context_t *context, const coupling_timeline_t *expected)
{
	const cm2_partition_t *partition = expected->partition;
	cm2_machine_t *stepped = NULL, *accessed = NULL;
	cm2_machine_run_t run;
	uint64_t clear, cut = 0, ran, count;
	cm2_error_t error;

	if (!start_coupling(context, partition, &stepped, &clear))
		goto out;
	for (size_t k = 0; k < CM2_NITEMS(expected->starts); k++) {
		uint64_t start;

		if (!TEST_REQUIRE_STATUS(context, cm2_machine_step(stepped, 1,
		    &ran, &run, &error), CM2_OK, &error))
			goto out;
		start = last_slot_start(stepped) - clear;
		TEST_CHECK(context, start == expected->starts[k], "%s: core "
		    "0's slot %zu after the clearing word begins %llu ticks "
		    "after it, not %llu", expected->machine, k + 1,
		    (unsigned long long)start,
		    (unsigned long long)expected->starts[k]);
	}

	if (!start_coupling(context, partition, &accessed, &clear))
		goto out;
	if (!TEST_REQUIRE_STATUS(context, cm2_time_tick_ceil(
	    cm2_machine_now_ns(accessed) + COUPLING_STAMP_NS, CM2_CLOCK_HZ,
	    &cut, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, cm2_machine_run(accessed,
	    COUPLING_STAMP_NS, &run, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, machine_drive_write(accessed,
	    MACHINE_DRIVE_UCSR0, 0x1c8, &error), CM2_OK, &error))
		goto out;
	TEST_CHECK(context, cut - clear == COUPLING_CUT, "%s: the access is "
	    "cut %llu ticks after the clearing word, not %u",
	    expected->machine, (unsigned long long)(cut - clear),
	    COUPLING_CUT);
	count = machine_inspect_register(context, accessed, 0, "reg",
	    COUPLING_COUNT_REG);
	TEST_CHECK(context, count == expected->count, "%s: the access finds "
	    "the count at %llu, not %llu", expected->machine,
	    (unsigned long long)count, (unsigned long long)expected->count);
out:
	cm2_machine_destroy(accessed);
	cm2_machine_destroy(stepped);
}

/*
 * The coupling pinned: on the machine of one, core 0's loop words begin
 * 4, 8 and 12 ticks after the clearing word, and an access 429 ns after
 * it, cut at tick 13, finds the count at 3; on the machine of two, core
 * 1's first 14-tick word, in the slot 4 ticks after the clearing word,
 * stretches the next slot to 14 ticks, core 0's next word begins at tick
 * 22, and the same access finds 2, though core 0 executes the same words
 * in the same order on both.
 */
static void
test_shared_slot_coupling(test_context_t *context)
{
	static const coupling_timeline_t timelines[] = {
		{ .machine = "one sequencer", .partition = &partition_8k_1,
		    .starts = { 4, 8, 12 }, .count = 3 },
		{ .machine = "two sequencers", .partition = &partition_16k_2,
		    .starts = { 4, 8, 22 }, .count = 2 },
	};

	for (size_t t = 0; t < CM2_NITEMS(timelines); t++)
		check_coupling(context, &timelines[t]);
}

/*
 * Lockstep: a gang of four whose sections hold identical memory, fresh
 * memory being zero everywhere, and whose cores start identical, all
 * four receiving one download through host 0's write group. Every slot
 * the gang executes is watched: the four cores must execute in it, in
 * ascending order as the observer reports them, with equal section and
 * timing records.
 */
typedef struct lockstep_watch {
	seq_slot_observer_t	observer;
	cm2_section_record_t	record;		/* core 0's, this slot */
	cm2_timing_record_t	timing;
	uint64_t		slots;		/* slots the gang executed */
	uint32_t		next_core;	/* the next call's core */
	uint32_t		cores;
	bool			differs;
	char			what[WHAT_SIZE];
} lockstep_watch_t;

static bool
section_records_equal(const cm2_section_record_t *a,
    const cm2_section_record_t *b)
{
	return (cm2_cycle_fields_equal(&a->fields, &b->fields) &&
	    a->chip_select == b->chip_select &&
	    a->provenance == b->provenance && a->inferred == b->inferred &&
	    a->seq_marks == b->seq_marks);
}

static bool
timing_records_equal(const cm2_timing_record_t *a,
    const cm2_timing_record_t *b)
{
	return (a->clk_cntl == b->clk_cntl && a->ref_cntl == b->ref_cntl &&
	    a->sync_cntl == b->sync_cntl && a->new_page == b->new_page);
}

/*
 * The lockstep watch's slot observer. A slot's calls come in ascending
 * core order, so core 0's opens a slot, and each other core's must come
 * next, with core 0's records.
 */
static void
watch_lockstep_slot(void *self, uint32_t core,
    const seq_samples_t *samples CM2_UNUSED, const seq_delta_t *delta
    CM2_UNUSED, const seq_effects_t *fx)
{
	lockstep_watch_t *watch = self;

	if (watch->differs)
		return;
	if (core == 0) {
		if (watch->next_core != 0 && watch->next_core != watch->cores)
			watch->differs = describe(watch->what,
			    sizeof(watch->what), "slot %llu executed cores "
			    "below %u only", (unsigned long long)watch->slots,
			    watch->next_core);
		watch->record = fx->record;
		watch->timing = fx->timing;
		watch->next_core = 1;
		watch->slots++;
		return;
	}
	if (core != watch->next_core)
		watch->differs = describe(watch->what, sizeof(watch->what),
		    "slot %llu executed core %u where core %u was next",
		    (unsigned long long)watch->slots, core, watch->next_core);
	else if (!section_records_equal(&fx->record, &watch->record) ||
	    !timing_records_equal(&fx->timing, &watch->timing))
		watch->differs = describe(watch->what, sizeof(watch->what),
		    "slot %llu: core %u's records differ from core 0's",
		    (unsigned long long)watch->slots, core);
	watch->next_core++;
}

/*
 * A random loop program's READs select the chip its chip-select register
 * names, which fresh cores hold at 0: on the gang, a chip of section 0
 * alone, so that the other sections would read their undriven buses and
 * differ from the one section of the machine of one, which holds chip 0.
 * The program is therefore entered through a word that selects physical
 * chip 4,095, which neither machine has, so that every section of both
 * finds nothing; the download writes it over the entry jump at address
 * 0, and a jump at address 1 takes its place.
 */
static void
select_no_chip(seq_loops_program_t *program)
{
	uint16_t entry = (uint16_t)program->registers[0].next_address;

	PUT(program, 0, 0, FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32), FIELD(LIT, 0x0fff),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_CHIP_SEL));
	PUT(program, 0, 1, SEQ_LOOPS_JUMP(entry));
}

/*
 * Whether the gang of four, four, is out of lockstep or differs from the
 * machine of one, one: a slot the watch found wrong, a core other than
 * core 0 differing from it, modeled time, any stop of the gang, or a
 * stop of the machine of one alone; and, with
 * with_section, any of the gang's sections differing from the one
 * section of the machine of one, or any core's control store from
 * another's.
 */
static bool
lockstep_differs(cm2_machine_t *one, cm2_machine_t *four,
    const lockstep_watch_t *watch, bool with_section, char *what,
    size_t size)
{
	cm2_machine_stop_t stop;
	cm2_error_t error;

	if (watch->differs)
		return (describe(what, size, "%s", watch->what));
	if (watch->next_core != 0 && watch->next_core != watch->cores)
		return (describe(what, size, "the last slot executed cores "
		    "below %u only", watch->next_core));
	for (uint32_t x = 1; x < watch->cores; x++) {
		if (cores_differ(machine_seq(four), 0, machine_seq(four), x,
		    with_section, what, size))
			return (true);
	}
	if (cm2_machine_now_ns(one) != cm2_machine_now_ns(four))
		return (describe(what, size, "times %llu and %llu ns",
		    (unsigned long long)cm2_machine_now_ns(one),
		    (unsigned long long)cm2_machine_now_ns(four)));
	if (cm2_machine_stop(four, &stop, &error) == CM2_OK)
		return (describe(what, size, "the gang stopped: %s",
		    stop.explanation.message));
	if (stops_differ(one, four, what, size))
		return (true);
	if (cores_differ(machine_seq(one), 0, machine_seq(four), 0,
	    with_section, what, size))
		return (true);
	for (uint32_t s = 0; with_section && s < watch->cores; s++) {
		if (sections_differ(one, 0, four, s, what, size))
			return (true);
	}
	return (false);
}

/*
 * One script on the machine of one and on the gang of four, both brought
 * up through R0's power-up value, every write reaching every core. The
 * gang runs without idle skipping, so that the watch sees every slot;
 * the machine of one runs the whole fast-path set, which skipping must
 * leave unchanged.
 */
static void
run_lockstep_script(test_context_t *context, const machine_script_t *script,
    const extent_t *extent, const char *label)
{
	cm2_machine_t *one = NULL, *four = NULL;
	step_result_t result_one, result_four;
	lockstep_watch_t watch;
	char what[WHAT_SIZE];
	cm2_error_t error;

	bzero(&watch, sizeof(watch));
	watch.observer.self = &watch;
	watch.observer.core_slot = watch_lockstep_slot;
	watch.cores = partition_32k_4.sequencers;
	if (!create_machine(context, &partition_8k_1, &one) ||
	    !create_observed_machine(context, &partition_32k_4, &four))
		goto out;
	machine_observe_slots(four, &watch.observer);
	if (!TEST_REQUIRE_STATUS(context, machine_drive_load(one,
	    &script->program, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, machine_drive_load(four,
	    &script->program, &error), CM2_OK, &error))
		goto out;
	if (!TEST_REQUIRE(context, !lockstep_differs(one, four, &watch, true,
	    what, sizeof(what)), "%s, after the bring-up: %s", label, what))
		goto out;

	for (size_t i = 0; i < script->pair.count; i++) {
		bool with_section = (i + 1) % extent->section_every == 0 ||
		    i + 1 == script->pair.count;

		take_step(one, &script->steps[i], &result_one);
		take_step(four, &script->steps[i], &result_four);
		if (!TEST_REQUIRE(context, !step_results_differ(&result_one,
		    &result_four, true, what, sizeof(what)), "%s, step %zu: %s",
		    label, i, what))
			break;
		if (!TEST_REQUIRE(context, !lockstep_differs(one, four, &watch,
		    with_section, what, sizeof(what)), "%s, after step %zu: %s",
		    label, i, what))
			break;
		if (machine_stopped(one))
			break;
	}
	TEST_CHECK(context, watch.slots > 0, "%s: the gang executed no slot",
	    label);
out:
	cm2_machine_destroy(four);
	cm2_machine_destroy(one);
}

/*
 * A gang in lockstep is the one section of the machine of one, four
 * times: every bundle's four records agree, the cores stay equal, no
 * stop occurs, and each section equals the machine of one's one
 * section, given the same random traffic through host 0's write group.
 * No script pushes into a core held in reset, which would stop it.
 */
static void
test_lockstep(test_context_t *context)
{
	static const machine_script_workload_t workloads[] = {
	    MACHINE_SCRIPT_COPY, MACHINE_SCRIPT_POP_NOTHING,
	    MACHINE_SCRIPT_LOOPS
	};
	extent_t extent = extent_for(context);
	uint64_t rng = UINT64_C(0x3c6ef372fe94f82b);
	machine_script_t *script;
	char label[64];

	script = malloc(sizeof(*script));
	if (!TEST_REQUIRE(context, script != NULL, "no memory for a script"))
		return;
	for (size_t w = 0; w < CM2_NITEMS(workloads); w++) {
		for (int trial = 0; trial < extent.trials; trial++) {
			machine_script_build(&rng, script, &extent.runs,
			    workloads[w], NULL, extent.steps, MICROCYCLES, false);
			drop_pushes_in_reset(script);
			if (workloads[w] == MACHINE_SCRIPT_LOOPS)
				select_no_chip(&script->program);
			(void)snprintf(label, sizeof(label), "workload %zu, "
			    "trial %d", w, trial);
			run_lockstep_script(context, script, &extent, label);
		}
	}
	free(script);
}

/*
 * A slot computed outside the scheduler, for the call-order and in-step
 * properties.
 *
 * The scheduler computes every running core of a slot with
 * seq_compute(), which reads committed state through the slot
 * environment and the core's memories and writes only the core's delta
 * and effects record. A test can make the same calls itself: it captures
 * the environment by value before the slot, takes each running core's
 * word as the scheduler fetches it, and computes the cores in any order
 * it likes. The decision pass computes them without samples, as the
 * scheduler's first computation does, and decides whether the slot stops
 * at its start; the slot observer, which sees each executing core's
 * samples, delta and effects record before the commit, lets the test
 * compute them again with the samples the slot took and compare with
 * what the scheduler will commit.
 */

/* The most orders of a slot's cores: 4!. */
#define ORDERS_MAX	24
_Static_assert(CM2_ARRAY_MAX_SECTIONS == 4,
    "ORDERS_MAX is the count of orders of four cores");

/* A slot's inputs, as the scheduler takes them. */
typedef struct slot_inputs {
	seq_environment_t	 environment;	/* committed, by value */
	seq_memories_view_t	 mem[CM2_ARRAY_MAX_SECTIONS];
	microword_t		 decoded[CM2_ARRAY_MAX_SECTIONS];
	const microword_t	*word[CM2_ARRAY_MAX_SECTIONS];
	bool			 own_idle[CM2_ARRAY_MAX_SECTIONS];
	uint32_t		 cores;
	uint8_t			 running;	/* the cores that execute */
} slot_inputs_t;

/* What each running core of a slot computes. */
typedef struct slot_outputs {
	seq_delta_t	delta[CM2_ARRAY_MAX_SECTIONS];
	seq_effects_t	fx[CM2_ARRAY_MAX_SECTIONS];
} slot_outputs_t;

/* How a slot ends, decided from its decision pass. */
typedef enum slot_end {
	SLOT_COMMITS,
	SLOT_STOPS_IN_WORD,	/* a word without a source: fx.stop */
	SLOT_STOPS_GANG_SKEW	/* a group would fall out of step */
} slot_end_t;

typedef struct slot_verdict {
	slot_end_t		end;
	cm2_seq_stop_reason_t	reason;		/* SLOT_STOPS_IN_WORD */
	uint8_t			group;		/* SLOT_STOPS_GANG_SKEW */
	uint32_t		core;		/* the core the stop names */
} slot_verdict_t;

/* What a core shows its group: its FIFO lines and its pending word. */
typedef struct member_state {
	cm2_seq_lines_t	lines;
	bool		pending;	/* it holds a pending output word */
} member_state_t;

/*
 * The orders of the running cores of mask, each a list of core numbers,
 * all permutations of them in lexicographic order: *count of them, each
 * of *length cores.
 */
static void
running_orders(uint8_t mask,
    uint32_t orders[ORDERS_MAX][CM2_ARRAY_MAX_SECTIONS], size_t *count,
    uint32_t *length)
{
	uint32_t order[CM2_ARRAY_MAX_SECTIONS] = { 0 };
	uint32_t n = 0;
	size_t made = 0;

	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if ((mask >> x & 1) != 0)
			order[n++] = x;
	}
	*length = n;
	for (;;) {
		uint32_t i, j, t;

		bcopy(order, orders[made++], sizeof(order));
		/* The next permutation: the longest descending suffix. */
		i = n;
		while (i > 1 && order[i - 2] >= order[i - 1])
			i--;
		if (i <= 1)
			break;
		j = n - 1;
		while (order[j] <= order[i - 2])
			j--;
		t = order[i - 2];
		order[i - 2] = order[j];
		order[j] = t;
		for (uint32_t lo = i - 1, hi = n - 1; lo < hi; lo++, hi--) {
			t = order[lo];
			order[lo] = order[hi];
			order[hi] = t;
		}
	}
	*count = made;
}

/*
 * The inputs of seq's next slot: the environment captured by the caller
 * and, for each running core, its memories, its word as the scheduler
 * fetches it and whether that word sends the array anything by itself,
 * which only a word in diagnostic mode asks of array.
 */
static void
capture_slot_inputs(const seq_t *seq, const seq_environment_t *environment,
    const cm2_array_t *array, slot_inputs_t *in)
{
	cm2_fastpath_set_t fastpaths = seq_params_of(seq)->fastpaths;

	bzero(in, sizeof(*in));
	in->environment = *environment;
	in->cores = seq_core_count(seq);
	in->running = seq_running_mask(seq);
	for (uint32_t x = 0; x < in->cores; x++) {
		const seq_core_t *core = &in->environment.core[x];

		if ((in->running >> x & 1) == 0)
			continue;
		seq_memories_view(seq, x, &in->mem[x]);
		in->word[x] = seq_fetch(&in->mem[x], core->next_address,
		    fastpaths, &in->decoded[x]);
		in->own_idle[x] = seq_own_idle(array, core, in->word[x]);
	}
}

/*
 * Compute the running cores in order, each with samples[core], or with
 * none in the decision pass when samples is NULL.
 */
static void
compute_in_order(const slot_inputs_t *in, const uint32_t *order,
    uint32_t length, const seq_samples_t *samples, slot_outputs_t *out)
{
	const seq_samples_t absent = { .taken = 0 };
	seq_environment_view_t view;

	view.core = in->environment.core;
	view.pending = in->environment.pending;
	view.route = &in->environment.route;
	view.host_generation = &in->environment.host_generation;
	bzero(out, sizeof(*out));
	for (uint32_t i = 0; i < length; i++) {
		uint32_t x = order[i];

		seq_compute(&view, x, &in->mem[x], in->word[x],
		    in->own_idle[x], samples != NULL ? &samples[x] : &absent,
		    &out->delta[x], &out->fx[x]);
	}
}

/*
 * Whether two computations of a slot differ in a running core's delta,
 * compared by value since a seq_core_t has padding, or in its effects
 * record, compared byte for byte, as the run-ahead pair compares them:
 * the computation zeroes the record before it writes a member.
 */
static bool
slot_outputs_differ(uint8_t running, const slot_outputs_t *a,
    const slot_outputs_t *b, char *what, size_t size)
{
	cm2_schema_difference_t difference = { .path = "" };

	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if ((running >> x & 1) == 0)
			continue;
		if (seq_core_differs(&a->delta[x].next, &b->delta[x].next,
		    NULL, CM2_SCHEMA_COMPARED, &difference) ||
		    a->delta[x].pm_replaced != b->delta[x].pm_replaced)
			return (describe(what, size, "core %u's delta differs "
			    "at %s", x, difference.path));
		if (memcmp(&a->fx[x], &b->fx[x], sizeof(a->fx[x])) != 0)
			return (describe(what, size, "core %u's effects record "
			    "differs", x));
	}
	return (false);
}

/*
 * Compute the slot in every order of its running cores, with samples or
 * in the decision pass, into *out: false, described, when two orders
 * differ.
 */
static bool
compute_every_order(const slot_inputs_t *in, const seq_samples_t *samples,
    slot_outputs_t *out, char *what, size_t size)
{
	uint32_t orders[ORDERS_MAX][CM2_ARRAY_MAX_SECTIONS];
	slot_outputs_t *other;
	uint32_t length;
	size_t count;
	bool agree = true;

	running_orders(in->running, orders, &count, &length);
	compute_in_order(in, orders[0], length, samples, out);
	other = malloc(sizeof(*other));
	if (other == NULL) {
		(void)describe(what, size, "no memory for a slot");
		return (false);
	}
	for (size_t k = 1; k < count && agree; k++) {
		char difference[WHAT_SIZE / 2], order_text[8];

		compute_in_order(in, orders[k], length, samples, other);
		if (!slot_outputs_differ(in->running, out, other, difference,
		    sizeof(difference)))
			continue;
		for (uint32_t i = 0; i < length; i++)
			order_text[i] = (char)('0' + orders[k][i]);
		order_text[length] = '\0';
		(void)describe(what, size, "%s in order %s, not in the "
		    "ascending order", difference, order_text);
		agree = false;
	}
	free(other);
	return (agree);
}

/*
 * What core x shows its group after the slot: from its delta and
 * effects record when it executes, from its committed registers and
 * lines when it does not.
 */
static void
member_after(const seq_t *seq, uint8_t running, const slot_outputs_t *out,
    uint32_t x, member_state_t *state)
{
	if ((running >> x & 1) != 0) {
		state->lines = out->fx[x].lines;
		state->pending = out->delta[x].next.ofifo_pending_valid;
		return;
	}
	cm2_seq_lines(seq, x, &state->lines);
	state->pending = seq_core(seq, x)->ofifo_pending_valid;
}

/* What core x shows its group now, from committed state. */
static void
member_now(const seq_t *seq, uint32_t x, member_state_t *state)
{
	cm2_seq_lines(seq, x, &state->lines);
	state->pending = seq_core(seq, x)->ofifo_pending_valid;
}

/*
 * The test's own statement of being in step: equal FIFO lines, every
 * line of the input and the output FIFO, and a pending output word on
 * both members or on neither. *line names the first that differs.
 */
static bool
members_in_step(const member_state_t *a, const member_state_t *b,
    const char **line)
{
#define SAME_LINE(type, name)						\
	if (a->lines.name != b->lines.name) {				\
		*line = #name;						\
		return (false);						\
	}
	CM2_SEQ_FIFO_LINES(SAME_LINE)
#undef SAME_LINE
	if (a->pending != b->pending) {
		*line = "ofifo_pending_valid";
		return (false);
	}
	return (true);
}

/*
 * How the slot ends, from its decision pass: at the lowest-numbered core
 * whose word has no source; otherwise at the lowest group with an
 * executing member whose members' states after the slot differ, which
 * the stop names by its lowest member; otherwise it commits.
 */
static void
decide_slot_end(const seq_t *seq, const slot_inputs_t *in,
    const slot_outputs_t *decision, slot_verdict_t *verdict)
{
	const uint8_t *group = in->environment.route.group;
	member_state_t first, other;
	const char *line;

	bzero(verdict, sizeof(*verdict));
	for (uint32_t x = 0; x < in->cores; x++) {
		if ((in->running >> x & 1) == 0 ||
		    (decision->fx[x].kinds & SEQ_FX_STOP) == 0)
			continue;
		verdict->end = SLOT_STOPS_IN_WORD;
		verdict->reason = decision->fx[x].stop.reason;
		verdict->core = x;
		return;
	}
	for (uint32_t x = 0; x < in->cores; x++) {
		/* Each group once, from its lowest member. */
		if ((group[x] & ((1u << x) - 1)) != 0 ||
		    (group[x] & in->running) == 0)
			continue;
		member_after(seq, in->running, decision, x, &first);
		for (uint32_t y = x + 1; y < in->cores; y++) {
			if ((group[x] >> y & 1) == 0)
				continue;
			member_after(seq, in->running, decision, y, &other);
			if (members_in_step(&first, &other, &line))
				continue;
			verdict->end = SLOT_STOPS_GANG_SKEW;
			verdict->group = group[x];
			verdict->core = x;
			return;
		}
	}
	verdict->end = SLOT_COMMITS;
}

/*
 * The slot observer of the call-order and in-step checks. For every slot
 * that commits, it gathers each executing core's samples, delta and
 * effects record, and at the last executing core checks that every
 * group with an executing member is in step after the slot. For a slot
 * the test armed with its inputs, captured before the slot, it also
 * computes the cores again in every order, with the samples the slot
 * took, and requires every order to give what the scheduler commits.
 *
 * The groups are those of the route in force: the rig's, which its
 * test names, or the machine's, read at the slot.
 */
typedef struct order_check {
	seq_slot_observer_t		 observer;
	const seq_slot_observer_t	*chained;	/* the rig's, or NULL */
	const seq_t			*seq;		/* the rig's */
	const cm2_machine_t		*machine;	/* or the machine */
	const cm2_nexus_route_t		*route;		/* the rig's route */
	const slot_inputs_t		*armed;		/* or NULL */
	seq_samples_t			 samples[CM2_ARRAY_MAX_SECTIONS];
	slot_outputs_t			 observed;
	uint64_t			 slots;		/* slots seen */
	uint64_t			 ordered;	/* slots armed */
	uint64_t			 sampled;	/* armed with samples */
	bool				 differs;
	char				 what[WHAT_SIZE];
} order_check_t;

static const seq_t *
checked_seq(const order_check_t *check)
{
	if (check->machine != NULL)
		return (machine_seq(check->machine));
	return (check->seq);
}

static void
checked_groups(const order_check_t *check,
    uint8_t group[CM2_ARRAY_MAX_SECTIONS])
{
	cm2_machine_route_t route;

	if (check->machine == NULL) {
		bcopy(check->route->group, group, CM2_ARRAY_MAX_SECTIONS);
		return;
	}
	cm2_machine_route(check->machine, &route);
	bcopy(route.group, group, CM2_ARRAY_MAX_SECTIONS);
}

/* Every group with an executing member is in step after the slot. */
static void
check_slot_leaves_groups_in_step(order_check_t *check, uint8_t running)
{
	const seq_t *seq = checked_seq(check);
	uint8_t group[CM2_ARRAY_MAX_SECTIONS];
	member_state_t first, other;
	const char *line;

	checked_groups(check, group);
	for (uint32_t x = 0; x < seq_core_count(seq); x++) {
		if ((group[x] & ((1u << x) - 1)) != 0 ||
		    (group[x] & running) == 0)
			continue;
		member_after(seq, running, &check->observed, x, &first);
		for (uint32_t y = x + 1; y < seq_core_count(seq); y++) {
			if ((group[x] >> y & 1) == 0)
				continue;
			member_after(seq, running, &check->observed, y, &other);
			if (members_in_step(&first, &other, &line))
				continue;
			check->differs = describe(check->what,
			    sizeof(check->what), "slot %llu commits with "
			    "group 0x%x out of step: %s differs on cores %u "
			    "and %u", (unsigned long long)check->slots,
			    group[x], line, x, y);
			return;
		}
	}
}

/* The armed slot again, in every order, with the samples it took. */
static void
check_armed_orders(order_check_t *check)
{
	slot_outputs_t *again = malloc(sizeof(*again));
	char what[WHAT_SIZE];

	if (again == NULL) {
		check->differs = describe(check->what, sizeof(check->what),
		    "no memory for a slot");
		return;
	}
	if (!compute_every_order(check->armed, check->samples, again, what,
	    sizeof(what))) {
		check->differs = describe(check->what, sizeof(check->what),
		    "slot %llu: %s", (unsigned long long)check->slots, what);
		free(again);
		return;
	}
	/*
	 * After the computation the scheduler advances each core's monitor
	 * count by the slot's timed events, unless the word replaced the
	 * count; the advance reads only the core and the slot's timing, so
	 * the comparison takes it from what the scheduler commits.
	 */
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if ((check->armed->running >> x & 1) != 0 &&
		    !again->delta[x].pm_replaced)
			again->delta[x].next.pm_count =
			    check->observed.delta[x].next.pm_count;
	}
	if (slot_outputs_differ(check->armed->running, again,
	    &check->observed, what, sizeof(what)))
		check->differs = describe(check->what, sizeof(check->what),
		    "slot %llu: the scheduler commits another result: %s",
		    (unsigned long long)check->slots, what);
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if ((check->armed->running >> x & 1) != 0 &&
		    check->samples[x].taken != 0) {
			check->sampled++;
			break;
		}
	}
	check->ordered++;
	free(again);
}

static void
check_core_slot(void *self, uint32_t core, const seq_samples_t *samples,
    const seq_delta_t *delta, const seq_effects_t *fx)
{
	order_check_t *check = self;
	uint8_t running = seq_running_mask(checked_seq(check));
	uint32_t last = 0;

	if (check->chained != NULL)
		check->chained->core_slot(check->chained->self, core, samples,
		    delta, fx);
	/* Byte copies keep the padding the effects comparison reads. */
	bcopy(samples, &check->samples[core], sizeof(*samples));
	bcopy(delta, &check->observed.delta[core], sizeof(*delta));
	bcopy(fx, &check->observed.fx[core], sizeof(*fx));
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if ((running >> x & 1) != 0)
			last = x;
	}
	if (core != last || check->differs)
		return;

	check->slots++;
	check_slot_leaves_groups_in_step(check, running);
	if (check->armed != NULL && !check->differs)
		check_armed_orders(check);
	check->armed = NULL;
}

static void
order_check_init(order_check_t *check)
{
	bzero(check, sizeof(*check));
	check->observer.self = check;
	check->observer.core_slot = check_core_slot;
}

/*
 * The call order on the sequencer's rig: the order in which a slot's
 * cores are computed changes nothing. Each trial builds a rig of two or
 * four cores in random groups, every core of a group a copy of its
 * lowest member, registers, FIFOs, scratch RAM and words alike, except
 * for its data: its register file, scratch words and FIFO words differ,
 * so members of a gang may branch apart. Before each slot the groups
 * change at random one time in four, and the slot is computed in every
 * order of its running cores; the scheduler's slot must then end as
 * every order says, a stop at its start included, and commit what every
 * order computes with the slot's samples.
 *
 * Most random states stop at their first slot, so the case runs trials
 * until CALL_ORDER_TRIALS of them have committed a slot, and requires
 * minimum counts of what the trials covered.
 */
#define CALL_ORDER_TRIALS	96	/* trials that commit, per core count */
#define CALL_ORDER_ATTEMPTS	(32 * CALL_ORDER_TRIALS)
#define CALL_ORDER_SLOTS	64	/* the most slots of one trial */
#define CALL_ORDER_MIN_SLOTS	400	/* slots checked, and of gangs */
#define CALL_ORDER_MIN_STOPS	10	/* stops of each kind */

/* Random groups of cores cores: each core joins the group a label names. */
static void
random_groups(uint64_t *rng, uint32_t cores,
    uint8_t group[CM2_ARRAY_MAX_SECTIONS])
{
	uint32_t label[CM2_ARRAY_MAX_SECTIONS];

	for (uint32_t x = 0; x < cores; x++)
		label[x] = (uint32_t)(seq_fixture_random(rng) % cores);
	for (uint32_t x = 0; x < cores; x++) {
		group[x] = 0;
		for (uint32_t y = 0; y < cores; y++) {
			if (label[y] == label[x])
				group[x] |= (uint8_t)(1u << y);
		}
	}
}

/*
 * Core x of the rig's open restore a copy of core lowest, its data
 * drawn again: half its registers, every scratch word and the data of
 * every FIFO word, so the copy keeps lowest's FIFO lines and pending
 * word, and every relation between its registers.
 */
static void
copy_core_with_other_data(seq_form_t *form, uint32_t lowest, uint32_t x,
    uint64_t *rng)
{
	form->core[x] = form->core[lowest];
	bcopy(form->store[lowest], form->store[x],
	    CM2_CONTROL_STORE_WORDS * sizeof(cm2_microword_t));
	form->stores_written |= (uint8_t)(1u << x);
	form->ififo[x] = form->ififo[lowest];
	form->ofifo[x] = form->ofifo[lowest];
	for (uint32_t r = 0; r < CM2_NITEMS(form->core[x].reg); r++) {
		if (seq_fixture_random(rng) % 2 == 0)
			form->core[x].reg[r] =
			    (uint32_t)seq_fixture_random(rng);
	}
	for (uint32_t i = 0; i < form->scratch_words; i++)
		form->scratch[x][i].data = (uint32_t)seq_fixture_random(rng);
	for (uint32_t i = 0; i < form->ififo[x].count; i++)
		form->ififo[x].word[i].data = (uint32_t)seq_fixture_random(rng);
	for (uint32_t i = 0; i < form->ofifo[x].count; i++)
		form->ofifo[x].word[i].data = (uint32_t)seq_fixture_random(rng);
}

/* The lowest core of a nonempty mask. */
static uint32_t
lowest_member(uint8_t mask)
{
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if ((mask >> x & 1) != 0)
			return (x);
	}
	fprintf(stderr, "lowest_member: an empty mask\n");
	abort();
}

/*
 * A rig of cores cores in random groups of copies with their own data:
 * false, with no rig, when the rig cannot be built (a failure the case
 * reports) or the restored state stopped its array (no failure).
 */
static bool
open_call_order_rig(test_context_t *context, seq_rig_t *rig, uint32_t cores,
    uint64_t *rng)
{
	seq_rig_params_t params = {
		.fastpaths = context->fastpaths,
		.cores = cores,
		.microcycles = CM2_BUDGET_UNLIMITED,
	};
	cm2_error_t error = { 0 };

	if (!TEST_REQUIRE_STATUS(context, seq_rig_create(rig, &params,
	    &error), CM2_OK, &error))
		return (false);
	random_groups(rng, cores, rig->route.group);
	seq_rig_restore_open(rig);
	for (uint32_t x = 0; x < cores; x++) {
		uint32_t lowest = lowest_member(rig->route.group[x]);

		if (lowest == x)
			seq_fixture_random_form(rig->form, x, rng);
		else
			copy_core_with_other_data(rig->form, lowest, x, rng);
	}
	/* The close aborts on a failure; true reports a stopped array. */
	if (seq_rig_restore_close(rig)) {
		seq_rig_destroy(rig);
		return (false);
	}
	return (true);
}

/*
 * Whether the slot the rig ran ended as its decision pass said: a stop
 * at its start where it said one, with the reason and the core it named
 * and, for gang-skew, the group; a committed slot otherwise.
 */
static bool
slot_end_differs(const seq_t *seq, const seq_slot_result_t *result,
    const slot_verdict_t *verdict, char *what, size_t size)
{
	const cm2_seq_stop_t *stop = seq_stop_record(seq);
	bool stopped_at_start = result->outcome == SEQ_STOPPED &&
	    result->executed == 0;

	if (verdict->end == SLOT_COMMITS && !stopped_at_start)
		return (false);
	if (verdict->end == SLOT_COMMITS)
		return (describe(what, size, "the slot stopped at its start "
		    "(%s), where every order commits", stop != NULL ?
		    cm2_seq_stop_name(stop->reason) : "no stop record"));
	if (!stopped_at_start || stop == NULL)
		return (describe(what, size, "the slot committed, where every "
		    "order stops it"));
	if (verdict->end == SLOT_STOPS_IN_WORD && (stop->reason !=
	    verdict->reason || stop->core != verdict->core))
		return (describe(what, size, "the slot stopped with %s on core "
		    "%u, where every order stops it with %s on core %u",
		    cm2_seq_stop_name(stop->reason), stop->core,
		    cm2_seq_stop_name(verdict->reason), verdict->core));
	if (verdict->end == SLOT_STOPS_GANG_SKEW &&
	    (stop->reason != CM2_SEQ_STOP_GANG_SKEW ||
	    stop->skew.cores != verdict->group ||
	    stop->core != verdict->core))
		return (describe(what, size, "the slot stopped with %s on core "
		    "%u, group 0x%x, where every order makes group 0x%x skew",
		    cm2_seq_stop_name(stop->reason), stop->core,
		    stop->skew.cores, verdict->group));
	return (false);
}

/* Counts that show the property test covered what it claims to. */
typedef struct call_order_coverage {
	uint64_t	committed;	/* slots armed and checked */
	uint64_t	sampled;	/* of them, slots that took a sample */
	uint64_t	word_stops;	/* slots stopped by a word */
	uint64_t	skew_stops;	/* slots stopped by gang-skew */
	uint64_t	gang_slots;	/* slots with a gang executing */
	uint64_t	four_core_slots; /* committed, four cores running */
	int		short_counts;	/* core counts short of their trials */
} call_order_coverage_t;

/*
 * One trial: slots until the rig stops, halts or reaches the limit.
 * Returns the count of slots it checked in every order.
 */
static uint64_t
run_call_order_trial(test_context_t *context, seq_rig_t *rig, uint64_t *rng,
    call_order_coverage_t *coverage, const char *label)
{
	uint64_t checked = 0;
	order_check_t check;
	seq_slot_result_t result;
	seq_environment_view_t view;
	slot_outputs_t *decision;
	slot_verdict_t verdict;
	slot_inputs_t *in;
	char what[WHAT_SIZE];
	cm2_error_t error = { 0 };

	decision = malloc(sizeof(*decision));
	in = malloc(sizeof(*in));
	if (!TEST_REQUIRE(context, decision != NULL && in != NULL, "no "
	    "memory for a slot"))
		goto out;
	order_check_init(&check);
	check.chained = rig->env.observer;
	check.route = &rig->route;
	rig->env.observer = &check.observer;

	for (int n = 0; n < CALL_ORDER_SLOTS; n++) {
		seq_environment_t environment;

		if (seq_fixture_random(rng) % 4 == 0)
			random_groups(rng, rig->cores, rig->route.group);
		if (seq_running_mask(rig->seq) == 0)
			break;
		seq_environment_view(rig->seq, rig->timing.pending,
		    &rig->route, &view);
		seq_environment_capture(&view, &environment);
		capture_slot_inputs(rig->seq, &environment, rig->array, in);
		if (!TEST_REQUIRE(context, compute_every_order(in, NULL,
		    decision, what, sizeof(what)), "%s, slot %d, decision "
		    "pass: %s", label, n, what))
			break;
		decide_slot_end(rig->seq, in, decision, &verdict);
		for (uint32_t x = 0; x < rig->cores; x++) {
			if ((rig->route.group[x] & in->running) !=
			    (1u << x) && (in->running >> x & 1) != 0) {
				coverage->gang_slots++;
				break;
			}
		}

		check.seq = rig->seq;
		check.armed = in;
		if (!TEST_REQUIRE_STATUS(context, seq_rig_slot(rig, &result,
		    &error), CM2_OK, &error))
			break;
		check.armed = NULL;
		if (!TEST_REQUIRE(context, !check.differs, "%s, slot %d: %s",
		    label, n, check.what) ||
		    !TEST_REQUIRE(context, !slot_end_differs(rig->seq, &result,
		    &verdict, what, sizeof(what)), "%s, slot %d: %s", label, n,
		    what))
			break;
		/* All 24 orders: a slot of four running cores that commits. */
		if (verdict.end == SLOT_COMMITS && in->running == 0xf)
			coverage->four_core_slots++;
		if (verdict.end == SLOT_STOPS_IN_WORD)
			coverage->word_stops++;
		if (verdict.end == SLOT_STOPS_GANG_SKEW)
			coverage->skew_stops++;
		if (result.outcome != SEQ_RAN)
			break;
	}
	checked = check.ordered;
	coverage->committed += check.ordered;
	coverage->sampled += check.sampled;
	rig->env.observer = check.chained;
out:
	free(in);
	free(decision);
	return (checked);
}

/*
 * The call order: the cores of a slot computed in all 24 orders, and in
 * the scheduler's, give one result, stops included, over random gangs
 * whose members hold different data and groups that change between
 * slots. The coverage counts make a generator that drifted into never
 * sampling, never stopping or never ganging fail the case.
 */
static void
test_call_order(test_context_t *context)
{
	static const uint32_t core_counts[] = { 2, 4 };
	call_order_coverage_t coverage;
	uint64_t rng = UINT64_C(0xa54ff53a5f1d36f1);
	char label[64];
	seq_rig_t rig;

	bzero(&coverage, sizeof(coverage));
	for (size_t c = 0; c < CM2_NITEMS(core_counts); c++) {
		int productive = 0;

		/* A failed trial commits nothing; stop at the first. */
		for (int attempt = 0; productive < CALL_ORDER_TRIALS &&
		    attempt < CALL_ORDER_ATTEMPTS && context->failures == 0;
		    attempt++) {
			(void)snprintf(label, sizeof(label), "%u cores, "
			    "attempt %d", core_counts[c], attempt);
			if (!open_call_order_rig(context, &rig, core_counts[c],
			    &rng))
				continue;
			if (run_call_order_trial(context, &rig, &rng, &coverage,
			    label) > 0)
				productive++;
			seq_rig_destroy(&rig);
		}
		if (productive < CALL_ORDER_TRIALS)
			coverage.short_counts++;
	}
	TEST_CHECK(context, coverage.short_counts == 0 &&
	    coverage.committed >= CALL_ORDER_MIN_SLOTS &&
	    coverage.sampled >= CALL_ORDER_MIN_SLOTS / 10 &&
	    coverage.word_stops >= CALL_ORDER_MIN_STOPS &&
	    coverage.skew_stops >= CALL_ORDER_MIN_STOPS &&
	    coverage.four_core_slots >= CALL_ORDER_MIN_STOPS &&
	    coverage.gang_slots >= CALL_ORDER_MIN_SLOTS, "the trials covered "
	    "%llu committed slots, %llu with samples, %llu of four running "
	    "cores, %llu stops by a word, %llu by gang-skew and %llu slots "
	    "of gangs; %d core counts fell short of their trials",
	    (unsigned long long)coverage.committed,
	    (unsigned long long)coverage.sampled,
	    (unsigned long long)coverage.four_core_slots,
	    (unsigned long long)coverage.word_stops,
	    (unsigned long long)coverage.skew_stops,
	    (unsigned long long)coverage.gang_slots, coverage.short_counts);
}

/* What R0 makes of the groups and of host 0's reach. */
typedef struct r0_route {
	uint8_t	group[CM2_ARRAY_MAX_SECTIONS];	/* G(x), below the count */
	uint8_t	write_group;			/* W(0) */
	int	read_source;			/* r(0), or -1 */
} r0_route_t;

/*
 * The test's own reading of R0 on a machine of sequencers sequencers:
 * the sequencers whose write ports name one host with the disable bit
 * clear form a group, and a disabled port is a group alone; host 0's
 * write group holds the enabled ports that name host 0; host 0 reads the
 * sequencer its read port names with the direct bit, if the machine has
 * it, and otherwise the lowest member of its write group.
 */
static void
derive_r0_route(uint32_t r0, uint32_t sequencers, r0_route_t *route)
{
	uint32_t read_port = r0 >> R0_READ_PORT_SHIFT & 0x7u;

	bzero(route, sizeof(*route));
	for (uint32_t x = 0; x < sequencers; x++) {
		uint32_t port = r0 >> (R0_PORT_BITS * x) & 0x7u;

		if ((port & R0_PORT_DISABLE) != 0) {
			route->group[x] = (uint8_t)(1u << x);
			continue;
		}
		for (uint32_t y = 0; y < sequencers; y++) {
			if ((r0 >> (R0_PORT_BITS * y) & 0x7u) == port)
				route->group[x] |= (uint8_t)(1u << y);
		}
		if ((port & R0_PORT_HOST) == 0)
			route->write_group |= (uint8_t)(1u << x);
	}
	if ((read_port & R0_READ_DIRECT) != 0)
		route->read_source = (read_port & R0_READ_SEQUENCER) <
		    sequencers ? (int)(read_port & R0_READ_SEQUENCER) : -1;
	else
		route->read_source = route->write_group != 0 ?
		    (int)lowest_member(route->write_group) : -1;
}

/*
 * A random R0: each write port names host 0 one time in two, host 1 one
 * time in four, and is disabled otherwise; host 0's read port names any
 * of the four sequencers a port can name, so on the machine of two a
 * direct read may name one the machine lacks, with the direct bit one
 * time in three.
 */
static uint32_t
random_r0(uint64_t *rng, uint32_t sequencers)
{
	uint32_t r0 = 0;

	for (uint32_t x = 0; x < sequencers; x++) {
		uint64_t pick = seq_fixture_random(rng) % 4;
		uint32_t port = pick < 2 ? 0 : pick == 2 ? 1 : R0_PORT_DISABLE;

		r0 |= R0_PORT(x, port);
	}
	r0 |= ((uint32_t)seq_fixture_random(rng) & R0_READ_SEQUENCER) <<
	    R0_READ_PORT_SHIFT;
	if (seq_fixture_random(rng) % 3 == 0)
		r0 |= R0_READ_DIRECT << R0_READ_PORT_SHIFT;
	return (r0);
}

/*
 * Whether a group of the masks in group, one per core below cores, is out
 * of step in seq's committed state; the first such group is described.
 */
static bool
group_out_of_step_now(const seq_t *seq, const uint8_t *group, uint32_t cores,
    char *what, size_t size)
{
	member_state_t first, other;
	const char *line;

	for (uint32_t x = 0; x < cores; x++) {
		if ((group[x] & ((1u << x) - 1)) != 0)
			continue;
		member_now(seq, x, &first);
		for (uint32_t y = x + 1; y < cores; y++) {
			if ((group[x] >> y & 1) == 0)
				continue;
			member_now(seq, y, &other);
			if (members_in_step(&first, &other, &line))
				continue;
			return (describe(what, size, "group 0x%x is out of "
			    "step: %s differs on cores %u and %u", group[x],
			    line, x, y));
		}
	}
	return (false);
}

/*
 * Whether the machine's committed route is the one R0 derives, in its
 * groups, host 0's write group and host 0's read source.
 */
static bool
route_differs(const cm2_machine_t *m, const r0_route_t *expected,
    char *what, size_t size)
{
	cm2_machine_route_t route;

	cm2_machine_route(m, &route);
	if (bcmp(route.group, expected->group, route.sequencers) != 0 ||
	    route.write_group[0] != expected->write_group ||
	    route.read_source[0] != expected->read_source)
		return (describe(what, size, "the route has groups %x %x %x "
		    "%x, write group %x, read source %d; R0 gives %x %x %x "
		    "%x, %x, %d", route.group[0], route.group[1],
		    route.group[2], route.group[3], route.write_group[0],
		    route.read_source[0], expected->group[0],
		    expected->group[1], expected->group[2], expected->group[3],
		    expected->write_group, expected->read_source));
	return (false);
}

/*
 * The slot inputs of m's next slot, with the array drained into a view
 * for the cores that ask it whether it is idle by itself. Fails as the
 * drain fails.
 */
static cm2_status_t
capture_machine_slot(cm2_machine_t *m, slot_inputs_t *in, cm2_error_t *error)
{
	seq_environment_t environment;
	cm2_array_view_t view;
	cm2_status_t status;

	status = machine_array_view(m, &view, error);
	if (status != CM2_OK)
		return (status);
	machine_slot_environment(m, &environment);
	capture_slot_inputs(machine_seq(m), &environment, view.array, in);
	return (CM2_OK);
}

/*
 * In step, on machines of two and four sequencers: the members of every
 * group hold equal FIFO lines and pending output words after every slot
 * and every host operation.
 *
 * Every trial runs random host traffic through host 0, microcode whose
 * cores meet different data and random R0 writes. The slot observer
 * checks that every slot that commits leaves its groups in step, and
 * computes each slot the test steps itself in every order of its cores,
 * so the call order is also checked on whole machines; after every step
 * the test checks every group of the committed route in step and the
 * route against its own reading of R0. A run that stops must stop with
 * gang-skew, and the event that raised it must be one that would have
 * broken a group's step: an R0 write refused, R0 and the route left as
 * they were, whose route groups cores that differ now; or a slot, which
 * stops at its start and commits nothing, so the stopped machine still
 * holds its inputs, and its decision pass, computed again from them,
 * puts the named group out of step.
 *
 * The microcode's data is per section in the probe workloads: each core
 * takes a chip number from its input FIFO, selects that chip, READs it
 * and branches on the data, which only the section that holds the chip
 * drives; every other section reads its undriven bus. In the padded
 * probe both paths push one output word, so a gang stays in step on
 * different data; in the unpadded probe only one path pushes, so a gang
 * that reads one section's chip falls out of step. The loop workload
 * gives each core either the gang's common random loop program or one
 * of its own. With the fixed seeds no trial runs long enough to fill the
 * 512 words of an output FIFO host 0 does not read; a trial that did
 * would end in an ofifo-overrun stop, which the case reports.
 *
 * Idle skipping is off: a skipped period is many slots in one step, and
 * the decision pass the test checks is one slot's.
 */
typedef enum in_step_workload {
	IN_STEP_PADDED_PROBE,
	IN_STEP_UNPADDED_PROBE,
	IN_STEP_LOOPS,
	IN_STEP_WORKLOADS
} in_step_workload_t;

#define IN_STEP_TRIALS		16	/* per machine and workload */
#define IN_STEP_STEPS		240	/* the most steps of one trial */
#define PROBE_DATA_REG		7	/* the probe's read data */

/* What the in-step trials covered, so a weak generator fails the case. */
typedef struct in_step_coverage {
	uint64_t	slots;		/* slots the observer checked */
	uint64_t	ordered;	/* of them, computed in every order */
	uint64_t	r0_commits;	/* R0 writes that regrouped */
	uint64_t	r0_skews;	/* R0 writes refused with gang-skew */
	uint64_t	slot_skews;	/* slots stopped with gang-skew */
} in_step_coverage_t;

/* A word at address of core that pushes the literal value as output. */
static void
put_push_literal(seq_loops_program_t *program, uint32_t core,
    uint16_t address, uint32_t value)
{
	PUT(program, core, address,
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32), FIELD(LIT, value),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_OFIFO));
}

/*
 * The probe, as each core's words from address 0: wait for a chip
 * number, select the chip and pop the number, READ, wait three words for
 * the data, load it into PROBE_DATA_REG, which sets the ALU's zero
 * status, and branch on it: the nonzero path pushes 0xa, the zero path
 * pushes 0xb when padded and nothing otherwise; both return to the wait.
 */
static void
put_probe(seq_loops_program_t *program, uint32_t cores, bool padded)
{
	for (uint32_t x = 0; x < cores; x++) {
		PUT(program, x, 0, SEQ_LOOPS_BRANCH(MICROWORD_BR_CNTL_IFOR, 1,
		    0));
		PUT(program, x, 1,
		    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_IFIFO),
		    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
		    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_CHIP_SEL),
		    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_POP_IFIFO));
		PUT(program, x, 2, FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_READ));
		PUT(program, x, 3, FIELD(CLK_CNTL, MICROWORD_CLK_CNTL_4_TICK));
		PUT(program, x, 4, FIELD(CLK_CNTL, MICROWORD_CLK_CNTL_4_TICK));
		PUT(program, x, 5, FIELD(CLK_CNTL, MICROWORD_CLK_CNTL_4_TICK));
		PUT(program, x, 6,
		    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_RDATA),
		    FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_DZ),
		    FIELD(DP_ALU, MICROWORD_DP_ALU_ADD),
		    FIELD(DP_B, PROBE_DATA_REG),
		    FIELD(DP_DESTINATION, MICROWORD_DP_DESTINATION_RAMF));
		PUT(program, x, 7, SEQ_LOOPS_BRANCH(MICROWORD_BR_CNTL_ADDR_ZERO,
		    0, 10));
		put_push_literal(program, x, 8, 0xa);
		PUT(program, x, 9, SEQ_LOOPS_JUMP(0));
		if (padded)
			put_push_literal(program, x, 10, 0xb);
		else
			PUT(program, x, 10,
			    FIELD(CLK_CNTL, MICROWORD_CLK_CNTL_4_TICK));
		PUT(program, x, 11, SEQ_LOOPS_JUMP(0));
	}
}

/*
 * The loop workload's programs: core 0 runs the common random loop
 * program, and each other core either the same program, drawn again
 * from the common generator state, or, one time in two, one of its own;
 * each core enters its program through a jump at address 0. A program's
 * generator state is a xorshift state, which must not be 0.
 */
static void
put_loops(uint64_t *rng, seq_loops_program_t *program, uint32_t cores)
{
	uint64_t common = seq_fixture_random(rng) | 1;

	for (uint32_t x = 0; x < cores; x++) {
		uint64_t state = common;

		if (x > 0 && seq_fixture_random(rng) % 2 == 0)
			state = seq_fixture_random(rng) | 1;
		seq_loops_random_program(&state, x, program);
		PUT(program, x, 0,
		    SEQ_LOOPS_JUMP(program->registers[x].next_address));
	}
}

/* What one step of the in-step traffic did. */
typedef enum in_step_action {
	IN_STEP_SLOT,		/* stepped one slot */
	IN_STEP_R0_WRITE,	/* wrote R0 */
	IN_STEP_ACCESS,		/* any other host operation */
	IN_STEP_NOTHING		/* the operation had no target */
} in_step_action_t;

/* The words a description of a slot's end uses. */
static const char *
slot_end_name(slot_end_t end)
{
	switch (end) {
	case SLOT_COMMITS:
		return ("commits");
	case SLOT_STOPS_IN_WORD:
		return ("stops in a word");
	case SLOT_STOPS_GANG_SKEW:
		return ("stops with gang-skew");
	}
	return ("?");
}

/*
 * Whether the stop of a slot was not the gang-skew its decision pass
 * raises. The slot stopped at its start, so m still holds its inputs:
 * the pass computed again from them, in every order, must end the slot
 * with gang-skew of the group the stop names, named by the same core.
 */
static bool
slot_stop_not_allowed(cm2_machine_t *m, char *what, size_t size)
{
	const cm2_seq_stop_t *seq_stop = seq_stop_record(machine_seq(m));
	slot_outputs_t *decision = malloc(sizeof(*decision));
	slot_inputs_t *in = malloc(sizeof(*in));
	slot_verdict_t verdict;
	cm2_error_t error;
	bool not_allowed = true;

	if (seq_stop == NULL || decision == NULL || in == NULL) {
		(void)describe(what, size, "no stop record or no memory");
		goto out;
	}
	if (capture_machine_slot(m, in, &error) != CM2_OK) {
		(void)describe(what, size, "a drain failed: %s", error.message);
		goto out;
	}
	if (!compute_every_order(in, NULL, decision, what, size))
		goto out;
	decide_slot_end(machine_seq(m), in, decision, &verdict);
	not_allowed = verdict.end != SLOT_STOPS_GANG_SKEW ||
	    verdict.group != seq_stop->skew.cores ||
	    verdict.core != seq_stop->core;
	if (not_allowed)
		(void)describe(what, size, "a slot stopped with gang-skew of "
		    "group 0x%x on core %u, where its decision pass %s, group "
		    "0x%x, core %u", seq_stop->skew.cores, seq_stop->core,
		    slot_end_name(verdict.end), verdict.group, verdict.core);
out:
	free(in);
	free(decision);
	return (not_allowed);
}

/*
 * Whether two routes differ in what R0 gives them: the groups and each
 * host's write group, read source and direct bit.
 */
static bool
routes_differ(const cm2_machine_route_t *a, const cm2_machine_route_t *b)
{
	return (bcmp(a->group, b->group, sizeof(a->group)) != 0 ||
	    bcmp(a->write_group, b->write_group, sizeof(a->write_group)) != 0 ||
	    bcmp(a->read_source, b->read_source, sizeof(a->read_source)) != 0 ||
	    bcmp(a->direct, b->direct, sizeof(a->direct)) != 0);
}

/*
 * Whether the stop that ended m's run was not one the in-step property
 * allows: every stop is a gang-skew, raised by the event that would have
 * broken a group's step. The sequencer records a stop its slot raises,
 * and slot_stop_not_allowed() checks it, whatever step ran the slot: a
 * host operation runs the machine to its completion. Otherwise the stop
 * is an R0 write's, which must be the step's; it leaves the route before
 * as it was, and the groups of the R0 written, r0_written, hold cores out
 * of step.
 */
static bool
stop_not_allowed(cm2_machine_t *m, in_step_action_t action,
    uint32_t r0_written, const cm2_machine_route_t *before,
    in_step_coverage_t *coverage, char *what, size_t size)
{
	const cm2_seq_stop_t *seq_stop = seq_stop_record(machine_seq(m));
	cm2_machine_route_t now;
	cm2_machine_stop_t stop;
	r0_route_t written;
	cm2_error_t error;
	char why[WHAT_SIZE / 2];

	if (cm2_machine_stop(m, &stop, &error) != CM2_OK)
		return (describe(what, size, "the run ended in no stop"));
	if (stop.source != CM2_STOP_SEQUENCER ||
	    stop.reason != CM2_SEQ_STOP_GANG_SKEW)
		return (describe(what, size, "the run stopped with 0x%08x: %s",
		    cm2_machine_stop_code(&stop), stop.explanation.message));

	if (seq_stop != NULL) {
		coverage->slot_skews++;
		return (slot_stop_not_allowed(m, what, size));
	}
	if (action != IN_STEP_R0_WRITE)
		return (describe(what, size, "a host operation other than an "
		    "R0 write raised gang-skew: %s", stop.explanation.message));
	coverage->r0_skews++;
	cm2_machine_route(m, &now);
	if (routes_differ(&now, before))
		return (describe(what, size, "an R0 write of 0x%08x raised "
		    "gang-skew and changed the route", r0_written));
	derive_r0_route(r0_written, now.sequencers, &written);
	if (!group_out_of_step_now(machine_seq(m), written.group,
	    now.sequencers, why, sizeof(why)))
		return (describe(what, size, "an R0 write of 0x%08x raised "
		    "gang-skew, but its groups are in step", r0_written));
	return (false);
}

/*
 * One host operation of unit 0 at the current time, its reply unused:
 * the property tests judge the state it leaves. Fails as the native API
 * fails.
 */
static cm2_status_t
host_access(cm2_machine_t *m, uint32_t offset, bool write, uint32_t value,
    cm2_error_t *error)
{
	cm2_machine_reply_t reply;

	if (write)
		return (cm2_machine_write(m, 0, offset, value, &reply, error));
	return (cm2_machine_read(m, 0, offset, &reply, error));
}

/*
 * Draw up to tries random R0 values into *r0, stopping at the first
 * whose groups are in step in m's committed state: whether one was.
 */
static bool
draw_in_step_r0(uint64_t *rng, const cm2_machine_t *m, uint32_t sequencers,
    int tries, uint32_t *r0)
{
	char what[WHAT_SIZE];
	r0_route_t route;

	for (int n = 0; n < tries; n++) {
		*r0 = random_r0(rng, sequencers);
		derive_r0_route(*r0, sequencers, &route);
		if (!group_out_of_step_now(machine_seq(m), route.group,
		    sequencers, what, sizeof(what)))
			return (true);
	}
	return (false);
}

/*
 * An R0 value for the traffic: three times in four the first of up to
 * eight random values whose groups are in step now, so trials go on
 * regrouping; otherwise any random value, which may join cores out of
 * step.
 */
static uint32_t
traffic_r0(uint64_t *rng, const cm2_machine_t *m, uint32_t sequencers)
{
	uint32_t r0;

	if (seq_fixture_random(rng) % 4 != 0)
		(void)draw_in_step_r0(rng, m, sequencers, 8, &r0);
	else
		r0 = random_r0(rng, sequencers);
	return (r0);
}

/*
 * One step of the in-step traffic. One time in two a slot, armed so the
 * observer computes it in every order; otherwise a host operation of
 * unit 0: an input-FIFO write (of a chip number, which the probe selects,
 * up to 64 beyond the machine's chips), an output-FIFO or UCSR0 read, an
 * HSTAT read, or an R0 write. An operation goes only where R0 gives it a
 * target. *r0 is R0 as the test wrote it. *status is the operation's or
 * the slot step's.
 */
static in_step_action_t
take_in_step_step(cm2_machine_t *m, order_check_t *check, slot_inputs_t *in,
    uint64_t *rng, uint32_t *r0, cm2_status_t *status, cm2_error_t *error)
{
	uint32_t sequencers = seq_core_count(machine_seq(m));
	uint32_t chips = sequencers * CHIPS_PER_SECTION;
	cm2_machine_run_t run;
	r0_route_t route;
	uint32_t offset;
	uint64_t ran;

	*status = CM2_OK;
	derive_r0_route(*r0, sequencers, &route);
	switch (seq_fixture_random(rng) % 12) {
	case 0:
	case 1:
		if (route.write_group == 0)
			return (IN_STEP_NOTHING);
		*status = host_access(m, MACHINE_DRIVE_FIFO, true,
		    (uint32_t)(seq_fixture_random(rng) % (chips + 64)), error);
		return (IN_STEP_ACCESS);
	case 2:
	case 3:
		if (route.read_source < 0)
			return (IN_STEP_NOTHING);
		offset = seq_fixture_random(rng) % 2 == 0 ?
		    MACHINE_DRIVE_FIFO : MACHINE_DRIVE_UCSR0;
		*status = host_access(m, offset, false, 0, error);
		return (IN_STEP_ACCESS);
	case 4:
		*status = host_access(m, MACHINE_DRIVE_HSTAT, false, 0, error);
		return (IN_STEP_ACCESS);
	case 5:
		*r0 = traffic_r0(rng, m, sequencers);
		*status = host_access(m, MACHINE_DRIVE_R0, true, *r0, error);
		return (IN_STEP_R0_WRITE);
	default:
		*status = capture_machine_slot(m, in, error);
		if (*status != CM2_OK)
			return (IN_STEP_SLOT);
		check->armed = in;
		*status = cm2_machine_step(m, 1, &ran, &run, error);
		check->armed = NULL;
		return (IN_STEP_SLOT);
	}
}

/*
 * One in-step trial on a machine of partition running workload. The
 * bring-up leaves every core in host 0's write group, R0 0; the traffic
 * regroups them. The trial ends at its first stop or after
 * IN_STEP_STEPS steps.
 */
static void
run_in_step_trial(test_context_t *context, const cm2_partition_t *partition,
    in_step_workload_t workload, uint64_t *rng,
    in_step_coverage_t *coverage, const char *label)
{
	uint32_t sequencers = partition->sequencers;
	cm2_machine_route_t before, after;
	seq_loops_program_t program;
	cm2_machine_t *m = NULL;
	in_step_action_t action;
	order_check_t check;
	char what[WHAT_SIZE];
	r0_route_t expected;
	cm2_status_t status;
	slot_inputs_t *in;
	cm2_error_t error;
	uint32_t r0 = 0;

	in = malloc(sizeof(*in));
	if (!TEST_REQUIRE(context, in != NULL, "no memory for a slot"))
		return;
	if (!create_observed_machine(context, partition, &m))
		goto out;
	order_check_init(&check);
	check.machine = m;
	machine_observe_slots(m, &check.observer);

	bzero(&program, sizeof(program));
	if (workload == IN_STEP_LOOPS)
		put_loops(rng, &program, sequencers);
	else
		put_probe(&program, sequencers,
		    workload == IN_STEP_PADDED_PROBE);
	if (!TEST_REQUIRE_STATUS(context, machine_drive_bring_up_each(
	    machine_drive_native_write, m, sequencers, &program, &error),
	    CM2_OK, &error))
		goto out;

	for (int n = 0; n < IN_STEP_STEPS; n++) {
		cm2_machine_route(m, &before);
		action = take_in_step_step(m, &check, in, rng, &r0, &status,
		    &error);
		if (!TEST_REQUIRE(context, !check.differs, "%s, step %d: %s",
		    label, n, check.what))
			break;
		/* A step that stops may fail with the stop; no other may. */
		if (!TEST_REQUIRE(context, status == CM2_OK ||
		    machine_stopped(m), "%s, step %d failed: %s", label, n,
		    error.message))
			break;
		if (machine_stopped(m)) {
			/* A stop commits nothing that breaks a group's step. */
			cm2_machine_route(m, &after);
			TEST_CHECK(context, !group_out_of_step_now(
			    machine_seq(m), after.group, sequencers, what,
			    sizeof(what)), "%s, stopped at step %d: %s", label,
			    n, what);
			TEST_CHECK(context, !stop_not_allowed(m, action, r0,
			    &before, coverage, what, sizeof(what)), "%s, step "
			    "%d: %s", label, n, what);
			break;
		}
		cm2_machine_route(m, &after);
		if (action == IN_STEP_R0_WRITE &&
		    bcmp(after.group, before.group, sizeof(after.group)) != 0)
			coverage->r0_commits++;
		derive_r0_route(r0, sequencers, &expected);
		if (!TEST_REQUIRE(context, !route_differs(m, &expected, what,
		    sizeof(what)), "%s, after step %d: %s", label, n, what) ||
		    !TEST_REQUIRE(context, !group_out_of_step_now(
		    machine_seq(m), after.group, sequencers, what,
		    sizeof(what)), "%s, after step %d: %s", label, n, what))
			break;
	}
	coverage->slots += check.slots;
	coverage->ordered += check.ordered;
out:
	cm2_machine_destroy(m);
	free(in);
}

/*
 * In step on the machines of 16,384 processors in two sections and
 * 32,768 in four. The coverage counts make a generator that drifted into
 * never regrouping, never computing a slot in every order or never
 * raising either gang-skew fail the case.
 */
static void
test_in_step(test_context_t *context)
{
	static const cm2_partition_t *partitions[] = {
		&partition_16k_2, &partition_32k_4,
	};
	in_step_coverage_t coverage;
	uint64_t rng = UINT64_C(0x510e527fade682d1);
	char label[64];

	bzero(&coverage, sizeof(coverage));
	for (size_t p = 0; p < CM2_NITEMS(partitions); p++) {
		for (int w = 0; w < IN_STEP_WORKLOADS; w++) {
			for (int trial = 0; trial < IN_STEP_TRIALS; trial++) {
				(void)snprintf(label, sizeof(label), "%u/%u, "
				    "workload %d, trial %d",
				    partitions[p]->processors,
				    partitions[p]->sequencers, w, trial);
				run_in_step_trial(context, partitions[p],
				    (in_step_workload_t)w, &rng, &coverage,
				    label);
			}
		}
	}
	TEST_CHECK(context, coverage.ordered > 0 && coverage.r0_commits > 0 &&
	    coverage.r0_skews > 0 && coverage.slot_skews > 0, "the trials "
	    "covered %llu slots, %llu in every order, %llu regroupings, %llu "
	    "R0 writes and %llu slots stopped with gang-skew",
	    (unsigned long long)coverage.slots,
	    (unsigned long long)coverage.ordered,
	    (unsigned long long)coverage.r0_commits,
	    (unsigned long long)coverage.r0_skews,
	    (unsigned long long)coverage.slot_skews);
}

/*
 * Group logs, on the machines of two and four sequencers: between R0
 * commits, the members of a group undergo the same host operations.
 *
 * The cores stand halted, so host operations alone change them: each
 * trial brings the machine up with a program that pushes
 * LOG_PREFILL_WORDS output words and spins, runs it until every core
 * has pushed them, and halts every core through UCSR0, which leaves
 * reset clear, so pushes are accepted. Random traffic through host 0
 * follows: input-FIFO writes of words no other write uses, output-FIFO
 * reads, reads of HSTAT, UCSR0 and UCSR1, writes of UCSR0 values that
 * keep the cores halted, UCCSA writes into a window of the store and
 * UCCSD writes there, and R0 writes whose groups are in step.
 *
 * A core's operation log lists the operations that changed it, each by
 * its index in the trial and what it delivered to the core: the word a
 * push added, the value a register write left, and for a UCCSD write
 * the word it placed in the assembly; a pop's entry is its index. A
 * digest of each core's registers, FIFO words, scratch words and the
 * store's window before and after every operation tells which cores it
 * changed; those must lie within the group the operation reaches, and
 * at every R0 commit, and at the end, the members of each group of the
 * route that held must have identical logs since the last commit.
 *
 * The log is what can be observed: an operation that reaches a core
 * but leaves it unchanged leaves no entry. The traffic therefore writes
 * UCSR0 and UCCSA values that differ from every target member's, so a
 * write that reaches a member always changes it; a push to a full input
 * FIFO, which changes no member, cannot happen in a trial's few hundred
 * operations.
 */
#define LOG_TRIALS		12	/* per machine */
#define LOG_STEPS		200	/* operations of one trial */
#define LOG_PREFILL_WORDS	16	/* output words each core pushes */
#define LOG_STORE_WINDOW	0x3f00u	/* the store UCCSA addresses */
#define LOG_STORE_WINDOW_WORDS	64	/* the UCCSA values written */

/* The trial's operations. */
typedef enum log_op {
	LOG_PUSH,
	LOG_POP,
	LOG_READ,
	LOG_WRITE_UCSR0,
	LOG_WRITE_UCCSA,
	LOG_WRITE_UCCSD,
	LOG_WRITE_R0,
	LOG_OPS
} log_op_t;

/*
 * The operation logs since the last R0 commit, one per core: each entry
 * a digest of an operation's index and what it delivered.
 */
typedef struct op_logs {
	uint64_t	entry[CM2_ARRAY_MAX_SECTIONS][LOG_STEPS];
	uint32_t	count[CM2_ARRAY_MAX_SECTIONS];
} op_logs_t;

/* What a core held before an operation, to find what it delivered. */
typedef struct member_before {
	uint64_t	digest;		/* host_state_digest() */
	uint32_t	ififo_count;	/* words in the input chips */
	bool		head_full;	/* the holding register's word */
} member_before_t;

/* What the group-log trials covered, so a weak generator fails the case. */
typedef struct log_coverage {
	uint64_t	changed[LOG_OPS];	/* operations changing cores */
	uint64_t	gang_changes;	/* that changed more than one core */
	uint64_t	regroupings;	/* R0 commits that changed groups */
	uint64_t	compared;	/* log comparisons of two members */
} log_coverage_t;

/*
 * A digest of what host operations can change on core x: its registers
 * in their saved encoding, the words of its input and output FIFO
 * chips (each output word with its quarter tag), its scratch words and
 * the store's window.
 */
static uint64_t
host_state_digest(const seq_t *seq, uint32_t x)
{
	uint64_t digest = UINT64_C(0xcbf29ce484222325);
	const cm2_schema_writer_t writer = { .sink = fold_sink,
	    .self = &digest };
	seq_memories_view_t mem;
	seq_ofifo_word_t out_word;
	cm2_seq_word_t word;
	uint32_t count;

	seq_core_encode(seq_core(seq, x), seq_params_of(seq), &writer);
	seq_memories_view(seq, x, &mem);
	count = seq_fifo_count(mem.ififo);
	fold_bytes(&digest, &count, sizeof(count));
	for (uint32_t i = 0; i < count; i++) {
		(void)seq_fifo_peek(mem.ififo, i, &word);
		fold_bytes(&digest, &word.data, sizeof(word.data));
		fold_bytes(&digest, &word.parity_ok, sizeof(word.parity_ok));
	}
	count = seq_ofifo_count(mem.ofifo);
	fold_bytes(&digest, &count, sizeof(count));
	for (uint32_t i = 0; i < count; i++) {
		(void)seq_ofifo_peek(mem.ofifo, i, &out_word);
		fold_bytes(&digest, &out_word.data, sizeof(out_word.data));
		fold_bytes(&digest, &out_word.parity_ok,
		    sizeof(out_word.parity_ok));
		fold_bytes(&digest, &out_word.quarter,
		    sizeof(out_word.quarter));
	}
	for (uint32_t i = 0; i < mem.scratch_words; i++) {
		fold_bytes(&digest, &mem.scratch[i].data,
		    sizeof(mem.scratch[i].data));
		fold_bytes(&digest, &mem.scratch[i].parity_ok,
		    sizeof(mem.scratch[i].parity_ok));
	}
	fold_bytes(&digest, &mem.raw[LOG_STORE_WINDOW],
	    LOG_STORE_WINDOW_WORDS * sizeof(*mem.raw));
	return (digest);
}

static void
take_member_before(const seq_t *seq, uint32_t x, member_before_t *before)
{
	const seq_core_t *core = seq_core(seq, x);
	seq_memories_view_t mem;

	seq_memories_view(seq, x, &mem);
	before->digest = host_state_digest(seq, x);
	before->ififo_count = seq_fifo_count(mem.ififo);
	before->head_full = core->ififo_head_full;
}

/*
 * The log entry of operation n, of kind op, which changed core x: a
 * digest of n and of what op delivered to x. A push delivered the word
 * the input chips or the holding register gained; a UCSR0 or UCCSA
 * write the value the register holds; a UCCSD write the word it placed
 * in the assembly, the one before the assembly's next position. Where
 * that word lands, and whether it completes a store word, rests on each
 * member's UCCSA and assembly position, which the members need not
 * share, since being in step asks only for equal FIFO lines. A pop adds
 * nothing beyond the index: the output words it takes are each member's
 * own data.
 */
static uint64_t
log_entry(const seq_t *seq, uint32_t x, uint32_t n, log_op_t op,
    const member_before_t *before)
{
	const seq_core_t *core = seq_core(seq, x);
	uint64_t digest = UINT64_C(0xcbf29ce484222325);
	seq_memories_view_t mem;
	cm2_seq_word_t word;
	uint32_t count;

	seq_memories_view(seq, x, &mem);
	fold_bytes(&digest, &n, sizeof(n));
	switch (op) {
	case LOG_PUSH:
		count = seq_fifo_count(mem.ififo);
		if (count > before->ififo_count) {
			(void)seq_fifo_peek(mem.ififo, count - 1, &word);
			fold_bytes(&digest, &word.data, sizeof(word.data));
			fold_bytes(&digest, &word.parity_ok,
			    sizeof(word.parity_ok));
		} else if (core->ififo_head_full && !before->head_full) {
			fold_bytes(&digest, &core->ififo_head,
			    sizeof(core->ififo_head));
			fold_bytes(&digest, &core->ififo_head_parity_ok,
			    sizeof(core->ififo_head_parity_ok));
		}
		break;
	case LOG_WRITE_UCSR0:
		fold_bytes(&digest, &core->ucsr0_written,
		    sizeof(core->ucsr0_written));
		break;
	case LOG_WRITE_UCCSA:
		fold_bytes(&digest, &core->uccsa, sizeof(core->uccsa));
		break;
	case LOG_WRITE_UCCSD:
		fold_bytes(&digest, &core->uccsd_word.word[(core->uccsd_cursor +
		    3u) & 3u], sizeof(core->uccsd_word.word[0]));
		break;
	case LOG_POP:
	case LOG_READ:
	case LOG_WRITE_R0:
	case LOG_OPS:
		break;
	}
	return (digest);
}

/*
 * The prefill program, core 0's words for every core: LOG_PREFILL_WORDS
 * words each pushing a literal output word, then a word that jumps to
 * itself.
 */
static void
put_prefill(seq_loops_program_t *program)
{
	for (uint32_t k = 0; k < LOG_PREFILL_WORDS; k++)
		put_push_literal(program, 0, (uint16_t)k, k + 1);
	PUT(program, 0, LOG_PREFILL_WORDS, SEQ_LOOPS_JUMP(LOG_PREFILL_WORDS));
}

/*
 * How long the prefill program runs: its LOG_PREFILL_WORDS pushes and
 * the reset word take about 20 slots of a few hundred nanoseconds, so
 * 20 us is ample.
 */
#define LOG_PREFILL_RUN_NS	20000u

/*
 * Bring m up halted with every core's output words pushed: the prefill
 * program run for LOG_PREFILL_RUN_NS, then the halted UCSR0 value written
 * to every core. Fails as the bring-up, the run or the write fails, or
 * with CM2_ERR_INTERNAL when a core still runs or did not push every
 * word.
 */
static cm2_status_t
bring_up_halted(cm2_machine_t *m, cm2_error_t *error)
{
	const seq_t *seq = machine_seq(m);
	seq_loops_program_t program;
	seq_memories_view_t mem;
	cm2_machine_run_t run;
	cm2_status_t status;

	bzero(&program, sizeof(program));
	put_prefill(&program);
	status = machine_drive_load(m, &program, error);
	if (status != CM2_OK)
		return (status);
	status = cm2_machine_run(m, LOG_PREFILL_RUN_NS, &run, error);
	if (status != CM2_OK)
		return (status);
	status = machine_drive_write(m, MACHINE_DRIVE_UCSR0, UCSR0_HALTED,
	    error);
	if (status != CM2_OK)
		return (status);

	if (seq_running_mask(seq) != 0)
		return (cm2_error_set(error, CM2_ERR_INTERNAL, "cores 0x%x "
		    "still run", (unsigned int)seq_running_mask(seq)));
	for (uint32_t x = 0; x < seq_core_count(seq); x++) {
		seq_memories_view(seq, x, &mem);
		if (seq_ofifo_count(mem.ofifo) != LOG_PREFILL_WORDS)
			return (cm2_error_set(error, CM2_ERR_INTERNAL, "core "
			    "%u pushed %u output words, not %u", x,
			    seq_ofifo_count(mem.ofifo), LOG_PREFILL_WORDS));
	}
	return (CM2_OK);
}

/*
 * The UCSR0 values the traffic writes: RUN and RESET clear, so the cores
 * stay halted and out of reset, register mode 0, with the masks and the
 * diagnostic bit in every combination but one.
 */
static const uint32_t log_ucsr0_values[] = {
	0x1c8, 0x0c8, 0x148, 0x188, 0x1c0, 0x0c0, 0x140, 0x180,
};

/*
 * A UCSR0 value that differs from what every core of cores last had
 * written, so the write changes each of them; false when there is none.
 */
static bool
pick_ucsr0_value(uint64_t *rng, const seq_t *seq, uint8_t cores,
    uint32_t *value)
{
	size_t first = (size_t)(seq_fixture_random(rng) %
	    CM2_NITEMS(log_ucsr0_values));

	for (size_t k = 0; k < CM2_NITEMS(log_ucsr0_values); k++) {
		uint32_t candidate = log_ucsr0_values[(first + k) %
		    CM2_NITEMS(log_ucsr0_values)];
		bool differs_on_all = true;

		for (uint32_t x = 0; x < seq_core_count(seq); x++) {
			if ((cores >> x & 1) != 0 &&
			    seq_core(seq, x)->ucsr0_written == candidate)
				differs_on_all = false;
		}
		if (differs_on_all) {
			*value = candidate;
			return (true);
		}
	}
	return (false);
}

/*
 * A UCCSA value in the store's window that differs from every core of
 * cores' UCCSA, so the write changes each of them: a write of the value
 * a core holds, with its UCCSD assembly at its start, would leave it as
 * it was.
 */
static uint32_t
pick_uccsa_value(uint64_t *rng, const seq_t *seq, uint8_t cores)
{
	uint32_t first = (uint32_t)(seq_fixture_random(rng) %
	    LOG_STORE_WINDOW_WORDS);

	/* Four cores rule out at most four of the window's values. */
	for (uint32_t k = 0; k < LOG_STORE_WINDOW_WORDS; k++) {
		uint32_t candidate = LOG_STORE_WINDOW +
		    (first + k) % LOG_STORE_WINDOW_WORDS;
		bool differs_on_all = true;

		for (uint32_t x = 0; x < seq_core_count(seq); x++) {
			if ((cores >> x & 1) != 0 &&
			    seq_core(seq, x)->uccsa == candidate)
				differs_on_all = false;
		}
		if (differs_on_all)
			return (candidate);
	}
	fprintf(stderr, "pick_uccsa_value: every value is taken\n");
	abort();
}

/*
 * Whether two members of a group of route kept different logs; then the
 * first such pair is described.
 */
static bool
logs_differ(const op_logs_t *logs, const cm2_machine_route_t *route,
    log_coverage_t *coverage, char *what, size_t size)
{
	for (uint32_t x = 0; x < route->sequencers; x++) {
		uint32_t lowest = lowest_member(route->group[x]);

		if (lowest == x)
			continue;
		coverage->compared++;
		if (logs->count[x] != logs->count[lowest] ||
		    bcmp(logs->entry[x], logs->entry[lowest], logs->count[x] *
		    sizeof(logs->entry[x][0])) != 0)
			return (describe(what, size, "cores %u and %u of group "
			    "0x%x logged %u and %u operations, which differ",
			    lowest, x, route->group[x], logs->count[lowest],
			    logs->count[x]));
	}
	return (false);
}

/* One operation of a group-log trial, chosen before it is issued. */
typedef struct log_access {
	log_op_t	op;		/* LOG_OPS: no operation */
	uint32_t	offset;		/* the register it selects */
	bool		write;
	uint32_t	value;		/* a write's */
	uint8_t		reach;		/* the cores it may change */
} log_access_t;

/*
 * Choose one operation of the trial at random among those R0 gives a
 * target under route, into *access with the cores it reaches: PUSH and
 * register writes reach host 0's write group, POP and the UCSR0 and
 * UCSR1 reads the group of its read source, an HSTAT read and an R0
 * write no core. access->op is LOG_OPS when the chosen operation has no
 * target. *word numbers the input-FIFO writes.
 */
static void
choose_log_access(const cm2_machine_t *m, const cm2_machine_route_t *route,
    uint64_t *rng, uint32_t *word, log_access_t *access)
{
	static const uint32_t read_offsets[] = {
		MACHINE_DRIVE_HSTAT, MACHINE_DRIVE_UCSR0, MACHINE_DRIVE_UCSR1,
	};
	const seq_t *seq = machine_seq(m);
	uint8_t write_group = route->write_group[0];
	uint8_t read_group = route->read_source[0] < 0 ? 0 :
	    route->group[route->read_source[0]];
	log_op_t op = (log_op_t)(seq_fixture_random(rng) % LOG_OPS);
	seq_memories_view_t mem;

	bzero(access, sizeof(*access));
	access->op = LOG_OPS;
	switch (op) {
	case LOG_PUSH:
		if (write_group == 0)
			return;
		access->offset = MACHINE_DRIVE_FIFO;
		access->write = true;
		access->value = ++*word;
		access->reach = write_group;
		break;
	case LOG_POP:
		if (read_group == 0)
			return;
		seq_memories_view(seq, (uint32_t)route->read_source[0], &mem);
		if (seq_ofifo_count(mem.ofifo) == 0)
			return;
		access->offset = MACHINE_DRIVE_FIFO;
		access->reach = read_group;
		break;
	case LOG_READ:
		access->offset = read_offsets[seq_fixture_random(rng) %
		    CM2_NITEMS(read_offsets)];
		if (access->offset != MACHINE_DRIVE_HSTAT && read_group == 0)
			return;
		if (access->offset != MACHINE_DRIVE_HSTAT)
			access->reach = read_group;
		break;
	case LOG_WRITE_UCSR0:
		if (write_group == 0 || !pick_ucsr0_value(rng, seq,
		    write_group, &access->value))
			return;
		access->offset = MACHINE_DRIVE_UCSR0;
		access->write = true;
		access->reach = write_group;
		break;
	case LOG_WRITE_UCCSA:
		if (write_group == 0)
			return;
		access->offset = MACHINE_DRIVE_UCCSA;
		access->write = true;
		access->value = pick_uccsa_value(rng, seq, write_group);
		access->reach = write_group;
		break;
	case LOG_WRITE_UCCSD:
		if (write_group == 0)
			return;
		access->offset = MACHINE_DRIVE_UCCSD;
		access->write = true;
		access->value = (uint32_t)seq_fixture_random(rng);
		access->reach = write_group;
		break;
	case LOG_WRITE_R0:
		if (!draw_in_step_r0(rng, m, route->sequencers, 16,
		    &access->value))
			return;
		access->offset = MACHINE_DRIVE_R0;
		access->write = true;
		break;
	case LOG_OPS:
		return;
	}
	access->op = op;
}

/* One group-log trial on a machine of partition. */
static void
run_log_trial(test_context_t *context, const cm2_partition_t *partition,
    uint64_t *rng, log_coverage_t *coverage, const char *label)
{
	member_before_t before[CM2_ARRAY_MAX_SECTIONS];
	cm2_machine_route_t route, after;
	cm2_machine_t *m = NULL;
	log_access_t access;
	char what[WHAT_SIZE];
	cm2_status_t status;
	cm2_error_t error;
	op_logs_t *logs;
	uint32_t word = 0;
	uint8_t changed;

	logs = calloc(1, sizeof(*logs));
	if (!TEST_REQUIRE(context, logs != NULL, "no memory for the logs"))
		return;
	if (!create_machine(context, partition, &m) ||
	    !TEST_REQUIRE_STATUS(context, bring_up_halted(m, &error), CM2_OK,
	    &error))
		goto out;

	for (uint32_t n = 0; n < LOG_STEPS; n++) {
		const seq_t *seq = machine_seq(m);

		cm2_machine_route(m, &route);
		choose_log_access(m, &route, rng, &word, &access);
		if (access.op == LOG_OPS)
			continue;
		for (uint32_t x = 0; x < route.sequencers; x++)
			take_member_before(seq, x, &before[x]);
		status = host_access(m, access.offset, access.write,
		    access.value, &error);
		if (!TEST_REQUIRE_STATUS(context, status, CM2_OK, &error) ||
		    !TEST_REQUIRE(context, !machine_stopped(m), "%s, operation "
		    "%u (%d): the run stopped", label, n, access.op))
			goto out;

		changed = 0;
		for (uint32_t x = 0; x < route.sequencers; x++) {
			if (host_state_digest(seq, x) == before[x].digest)
				continue;
			changed |= (uint8_t)(1u << x);
			logs->entry[x][logs->count[x]++] = log_entry(seq, x, n,
			    access.op, &before[x]);
		}
		if (!TEST_REQUIRE(context, (changed & ~access.reach) == 0,
		    "%s, operation %u (%d) reaches cores 0x%x and changed "
		    "0x%x", label, n, access.op, access.reach, changed))
			goto out;
		if (changed != 0)
			coverage->changed[access.op]++;
		if ((changed & (changed - 1)) != 0)
			coverage->gang_changes++;

		if (access.op != LOG_WRITE_R0)
			continue;
		if (!TEST_REQUIRE(context, !logs_differ(logs, &route,
		    coverage, what, sizeof(what)), "%s, at the R0 commit of "
		    "operation %u: %s", label, n, what))
			goto out;
		bzero(logs->count, sizeof(logs->count));
		cm2_machine_route(m, &after);
		if (bcmp(after.group, route.group, sizeof(route.group)) != 0)
			coverage->regroupings++;
	}
	cm2_machine_route(m, &route);
	TEST_CHECK(context, !logs_differ(logs, &route, coverage, what,
	    sizeof(what)), "%s, at the end: %s", label, what);
out:
	cm2_machine_destroy(m);
	free(logs);
}

/*
 * Group logs on the machines of 16,384 processors in two sections and
 * 32,768 in four. The coverage counts make a generator that drifted into
 * never changing a gang, never regrouping or never comparing two
 * members' logs fail the case.
 */
static void
test_group_logs(test_context_t *context)
{
	static const cm2_partition_t *partitions[] = {
		&partition_16k_2, &partition_32k_4,
	};
	log_coverage_t coverage;
	uint64_t rng = UINT64_C(0x9b05688c2b3e6c1f);
	bool every_kind = true;
	char label[64];

	bzero(&coverage, sizeof(coverage));
	for (size_t p = 0; p < CM2_NITEMS(partitions); p++) {
		for (int trial = 0; trial < LOG_TRIALS; trial++) {
			(void)snprintf(label, sizeof(label), "%u/%u, trial %d",
			    partitions[p]->processors,
			    partitions[p]->sequencers, trial);
			run_log_trial(context, partitions[p], &rng, &coverage,
			    label);
		}
	}
	for (int op = 0; op < LOG_OPS; op++) {
		if (op != LOG_READ && op != LOG_WRITE_R0 &&
		    coverage.changed[op] == 0)
			every_kind = false;
	}
	TEST_CHECK(context, every_kind && coverage.gang_changes > 0 &&
	    coverage.regroupings > 0 && coverage.compared > 0, "the trials "
	    "covered %llu pushes, %llu pops, %llu UCSR0, %llu UCCSA and %llu "
	    "UCCSD writes that changed cores, %llu that changed a gang, %llu "
	    "regroupings and %llu comparisons of two logs",
	    (unsigned long long)coverage.changed[LOG_PUSH],
	    (unsigned long long)coverage.changed[LOG_POP],
	    (unsigned long long)coverage.changed[LOG_WRITE_UCSR0],
	    (unsigned long long)coverage.changed[LOG_WRITE_UCCSA],
	    (unsigned long long)coverage.changed[LOG_WRITE_UCCSD],
	    (unsigned long long)coverage.gang_changes,
	    (unsigned long long)coverage.regroupings,
	    (unsigned long long)coverage.compared);
}

/*
 * The framebuffer's register commands in gangs. Every core runs TMC's
 * write routine and then its read routine against the board's readback
 * register, register 0x30, as the presence test does: the routines'
 * words, one bundle each, but for the read's wait for room in the
 * output FIFO, which the empty FIFO makes one word, and the read's
 * second MADDR load, which repeats the first's 0x30 (research survey 58,
 * findings 4, 5 and 7; the listing of research survey 67). The host
 * pushes the I/O select, backplane B's bit and board number 1, and then
 * the read's chip select, the routine's argument AND 0xC00, the board's
 * backplane pair in bits 11:10, which is the board's section u. Each
 * gang's routines write a word of their own, FB_VALUE plus 0x100 for
 * each gang before it, so a write that reaches the board is told from
 * an earlier gang's.
 */
#define FB_VALUE	0x0042u		/* the walking one's word written */
#define FB_UNDRIVEN	0xffffu
#define FB_RUN_NS	UINT64_C(60000)	/* about 25 words of 14 ticks */

enum {
	FB_WAIT_SELECT,		/* wait for the I/O select */
	FB_LOAD_SELECT,		/* I/O select <- the word */
	FB_SET_ADDRESS,		/* MADDR <- 0x30 */
	FB_WRITE,		/* WRITE-REG, FB_VALUE on INSTR */
	FB_HOLD,		/* INSTR held one word more */
	FB_WAIT_CHIP,		/* wait for the chip select */
	FB_LOAD_CHIP,		/* chip select <- the word */
	FB_READ_FIRST,		/* READ-REG at 0x30 */
	FB_GAP,			/* nine empty words */
	FB_READ_SECOND = FB_GAP + 9,	/* READ-REG at 0x30 again */
	FB_SPACER,		/* the read data reaches RDATA */
	FB_PUSH			/* RDATA to the output FIFO; to the start */
};

/* The routines into program, which they fill, the write's word value. */
static void
put_fb_routines(seq_loops_program_t *program, uint16_t value)
{
	bzero(program, sizeof(*program));
	PUT(program, 0, FB_WAIT_SELECT,
	    SEQ_LOOPS_BRANCH(MICROWORD_BR_CNTL_IFOR, 1, FB_WAIT_SELECT));
	PUT(program, 0, FB_LOAD_SELECT,
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_IFIFO),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_IO_SEL),
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_POP_IFIFO));
	PUT(program, 0, FB_SET_ADDRESS,
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_20),
	    FIELD(LIT_20_SF, 0x30),
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_DZ),
	    FIELD(DP_ALU, MICROWORD_DP_ALU_ADD),
	    FIELD(LD_MADDR, MICROWORD_LD_MADDR_MADDR));
	PUT(program, 0, FB_WRITE,
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_16),
	    FIELD(IO_CNTL_SF, MICROWORD_IO_CNTL_SF_WRITE_REG),
	    FIELD(FLAG, value & 0xfu), FIELD(ALU_SF, value >> 4));
	PUT(program, 0, FB_HOLD,
	    FIELD(FLAG, value & 0xfu), FIELD(ALU_SF, value >> 4));
	PUT(program, 0, FB_WAIT_CHIP,
	    SEQ_LOOPS_BRANCH(MICROWORD_BR_CNTL_IFOR, 1, FB_WAIT_CHIP));
	PUT(program, 0, FB_LOAD_CHIP,
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_IFIFO),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_CHIP_SEL),
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_POP_IFIFO));
	PUT(program, 0, FB_READ_FIRST,
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_16),
	    FIELD(IO_CNTL_SF, MICROWORD_IO_CNTL_SF_READ_REG));
	for (uint16_t k = 0; k < 9; k++)
		PUT(program, 0, (uint16_t)(FB_GAP + k),
		    FIELD(SEQ_I, MICROWORD_SEQ_I_CONT));
	PUT(program, 0, FB_READ_SECOND,
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_16),
	    FIELD(IO_CNTL_SF, MICROWORD_IO_CNTL_SF_READ_REG));
	PUT(program, 0, FB_SPACER, FIELD(SEQ_I, MICROWORD_SEQ_I_CONT));
	PUT(program, 0, FB_PUSH,
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_RDATA),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_OFIFO),
	    SEQ_LOOPS_JUMP(FB_WAIT_SELECT));
}

/*
 * The member whose word host 0's pop takes, without the direct bit:
 * the one the word's quarter tag names, chip-select bits above the
 * section's chips, when the tag names a member of the gang, and the
 * gang's lowest member otherwise (reading nexus-read-arbitration).
 */
static uint32_t
fb_reply_member(uint32_t gang, uint32_t section_chips, uint32_t chip_select)
{
	uint32_t tag = (chip_select / section_chips) & 3u;

	if ((gang >> tag & 1u) != 0)
		return (tag);
	return (lowest_member((uint8_t)gang));
}

/* The I/O part of m, drained, which the test reads. */
static const io_part_t *
fb_machine_part(test_context_t *context, cm2_machine_t *m)
{
	cm2_array_view_t view;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, machine_array_view(m, &view,
	    &error), CM2_OK, &error))
		return (NULL);
	return (machine_array(m)->params.part_self[CM2_ARRAY_PART_IO]);
}

/*
 * One gang's run of the routines on m, whose board is in backplane
 * backplane of section u and whose routines write value: the write
 * reaches the board exactly when the gang holds u, leaving the readback
 * register at board_word, an earlier gang's word or 0, otherwise; host 0
 * pops the board's word exactly when the reply member is u, the undriven
 * bus's 0xFFFF otherwise. board_word becomes the register's word after
 * the run.
 */
static void
check_fb_gang(test_context_t *context, cm2_machine_t *m,
    const cm2_partition_t *partition, uint8_t backplane, uint32_t gang,
    uint16_t value, uint16_t *board_word)
{
	uint32_t sections = partition->sequencers;
	uint32_t section_chips = partition->processors / 16 / sections;
	uint32_t u = (backplane - 1u) / 2u;
	uint32_t chip_select = u << 10;
	bool holds = (gang >> u & 1u) != 0;
	uint16_t written = holds ? value : *board_word;
	uint32_t expected = fb_reply_member(gang, section_chips,
	    chip_select) == u ? value : FB_UNDRIVEN;
	uint32_t parked = MACHINE_DRIVE_EVERY_SEQUENCER & ~gang;
	cm2_machine_reply_t reply;
	cm2_machine_run_t run;
	cm2_error_t error;
	const io_part_t *io;

	if (!TEST_REQUIRE_STATUS(context, machine_drive_park(
	    machine_drive_native_write, m, parked, &error), CM2_OK, &error))
		return;
	if (!TEST_REQUIRE_STATUS(context, machine_drive_write(m,
	    MACHINE_DRIVE_FIFO, IO_SELECT_BACKPLANE(backplane) | 1u, &error),
	    CM2_OK, &error))
		return;
	if (!TEST_REQUIRE_STATUS(context, machine_drive_write(m,
	    MACHINE_DRIVE_FIFO, chip_select, &error), CM2_OK, &error))
		return;
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_run(m, FB_RUN_NS, &run,
	    &error), CM2_OK, &error))
		return;
	if (!TEST_REQUIRE(context, run == CM2_MACHINE_REACHED, "%u/%u, "
	    "backplane %u, gang 0x%x: the run stopped", partition->processors,
	    sections, backplane, gang))
		return;
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_read(m, 0,
	    MACHINE_DRIVE_FIFO, &reply, &error), CM2_OK, &error))
		return;
	if (!TEST_REQUIRE(context, reply.bus == CM2_MACHINE_BUS_OK, "%u/%u, "
	    "backplane %u, gang 0x%x: the pop's bus %u",
	    partition->processors, sections, backplane, gang, reply.bus))
		return;
	io = fb_machine_part(context, m);
	if (io == NULL)
		return;
	TEST_CHECK(context, io->board->regs.readback == written, "%u/%u, "
	    "backplane %u, gang 0x%x: the board's readback register holds "
	    "0x%04x after the write, not 0x%04x", partition->processors,
	    sections, backplane, gang, io->board->regs.readback, written);
	TEST_CHECK(context, reply.value == expected, "%u/%u, backplane %u, "
	    "gang 0x%x: host 0 pops 0x%04x, not 0x%04x",
	    partition->processors, sections, backplane, gang,
	    (unsigned)reply.value, (unsigned)expected);
	*board_word = io->board->regs.readback;
}

/*
 * For every machine of several sections, every backplane it has and
 * every gang of the partitions manual 3.2 lists, a pair and its halves
 * and the whole machine, the board in backplane B answers in its own
 * section alone: the write acts in every gang that holds the board's
 * section, and the read's word reaches the host exactly in the gangs
 * whose reply member is that section. On every machine the gang of the
 * board's section alone receives the board's word.
 */
static void
test_fb_gangs(test_context_t *context)
{
	static const cm2_partition_t machines[] = {
		{ 16384, 2 }, { 32768, 2 }, { 32768, 4 }, { 65536, 4 },
	};
	static const uint32_t gangs_2[] = { 0x1, 0x2, 0x3 };
	static const uint32_t gangs_4[] = {
		0x1, 0x2, 0x4, 0x8, 0x3, 0xc, 0xf,
	};
	seq_loops_program_t program;

	for (size_t i = 0; i < CM2_NITEMS(machines); i++) {
		const cm2_partition_t *partition = &machines[i];
		const uint32_t *gangs = partition->sequencers == 2 ? gangs_2 :
		    gangs_4;
		size_t gang_count = partition->sequencers == 2 ?
		    CM2_NITEMS(gangs_2) : CM2_NITEMS(gangs_4);

		for (uint8_t b = 1; b <= CM2_IO_BACKPLANES; b++) {
			cm2_machine_params_t params;
			cm2_config_t config;
			cm2_machine_t *m;
			cm2_error_t error;
			uint16_t board_word = 0;

			if (!cm2_backplane_present(partition->processors,
			    partition->sequencers, b))
				continue;
			machine_drive_partition_config(&config, partition);
			config.io = (cm2_io_config_t){ true, b, 1 };
			machine_drive_params(&params, context->fastpaths,
			    MICROCYCLES);
			if (!TEST_REQUIRE_STATUS(context, cm2_machine_create(
			    &config, &params, &m, &error), CM2_OK, &error))
				return;
			for (size_t g = 0; g < gang_count; g++) {
				uint16_t value = (uint16_t)(FB_VALUE +
				    0x100u * g);

				put_fb_routines(&program, value);
				if (!TEST_REQUIRE_STATUS(context,
				    machine_drive_load(m, &program, &error),
				    CM2_OK, &error))
					break;
				check_fb_gang(context, m, partition, b,
				    gangs[g], value, &board_word);
			}
			cm2_machine_destroy(m);
		}
	}
}

static const test_case_t cases[] = {
	TEST_CASE(test_group_of_one_alone),
	TEST_CASE(test_group_of_one_beside_partitions),
	TEST_CASE(test_shared_slot_coupling),
	TEST_CASE(test_lockstep),
	TEST_CASE(test_call_order),
	TEST_CASE(test_in_step),
	TEST_CASE(test_group_logs),
	TEST_CASE(test_fb_gangs),
};

int
main(void)
{
	return (test_main("partitions", cases, CM2_NITEMS(cases)));
}

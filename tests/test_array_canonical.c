/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The canonical state and its one walk, array_canonical_state(), against
 * the item tables:
 * - the walk visits exactly the canonical fields of the tables, at exactly
 *   the index tuples array_item_check() accepts, each once, in the order
 *   kind, field, chip, row, section, entry; its options skip memory and
 *   power-up values;
 * - every canonical field, at its first and its last index tuple, reaches
 *   every consumer of the walk once restored to another value: the walk
 *   itself, the engine comparison, the state digest of a run and the init
 *   lines of a trace, which replays to that digest; the lights' fields
 *   are also checked by name;
 * - restores of a state commute but for the cycle count, which a
 *   section's count of clocked bundles may not exceed: the walk's order
 *   restores a state whole, and so does any order that puts the cycle
 *   count first.
 *
 * The expected visits come from the tables' canonical flags and from the
 * machine's shape and the interface's description of the pipeline, swept
 * wider than the machine; array_item_check() must accept exactly the
 * elements that exist. A field the walk leaves out, or an index range it
 * or the check cuts short or runs past, is a failure.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/testprog.h>

#include "array/array_impl.h"
#include "array/generator.h"
#include "array/program_syntax.h"

#include "harness.h"

/*
 * A machine of one section, whose 96 processors leave the last word of
 * each plane partial, and the smallest machine of two sections, each a
 * whole block of 1,024 processors.
 */
static const array_gen_shape_t shapes[] = {
	{ .processors = 96, .memory_bits = 64, .sections = 1,
	    .chip_kind = CM2_CHIP_BETA },
	{ .processors = 2048, .memory_bits = 64, .sections = 2,
	    .chip_kind = CM2_CHIP_BETA },
};

/*
 * The cycle count every machine of the per-field cases starts from, so
 * that a section's count of clocked bundles, which restore bounds by the
 * cycle count, has values other than 0 to take.
 */
#define BASE_CYCLE	UINT64_C(1000)

/* How far past the machine's last chip, row and section the sweep goes. */
#define SWEEP_BEYOND	2
/* The pipeline entries swept: past the five a section has. */
#define SWEEP_ENTRIES	8

/* One element of the canonical state as the walk hands it out. */
typedef struct element {
	cm2_array_item_t	item;
	uint64_t		value;
} element_t;

typedef struct element_list {
	element_t	*element;
	size_t		 count;
	size_t		 capacity;
	bool		 out_of_memory;
} element_list_t;

static void
list_append(element_list_t *list, const cm2_array_item_t *item,
    uint64_t value)
{
	element_t *grown;
	size_t capacity;

	if (list->out_of_memory)
		return;
	if (list->count == list->capacity) {
		capacity = list->capacity == 0 ? 256 : 2 * list->capacity;
		grown = realloc(list->element, capacity * sizeof(*grown));
		if (grown == NULL) {
			list->out_of_memory = true;
			return;
		}
		list->element = grown;
		list->capacity = capacity;
	}
	list->element[list->count].item = *item;
	list->element[list->count].value = value;
	list->count++;
}

static void
list_free(element_list_t *list)
{
	free(list->element);
	bzero(list, sizeof(*list));
}

/* The walk's visitor: append each element to the list. */
static bool
collect(void *self, const cm2_array_item_t *item, uint64_t value)
{
	list_append(self, item, value);
	return (true);
}

/* A walk into a fresh list; false, with the list freed, if out of memory. */
static bool
walk_into(test_context_t *context, const cm2_array_t *array,
    unsigned int which, element_list_t *list)
{
	bzero(list, sizeof(*list));
	array_canonical_state(array, collect, list, which);
	if (TEST_REQUIRE(context, !list->out_of_memory, "out of memory "
	    "collecting a walk"))
		return (true);
	list_free(list);
	return (false);
}

/*
 * The walk's stated order: kind, then field, then chip, row, section and
 * entry, each compared as a number.
 */
static int
item_order(const cm2_array_item_t *a, const cm2_array_item_t *b)
{
	const uint64_t key_a[] = { (uint64_t)a->kind, a->field, a->chip,
	    a->row, a->section, a->entry };
	const uint64_t key_b[] = { (uint64_t)b->kind, b->field, b->chip,
	    b->row, b->section, b->entry };

	for (size_t i = 0; i < CM2_NITEMS(key_a); i++) {
		if (key_a[i] != key_b[i])
			return (key_a[i] < key_b[i] ? -1 : 1);
	}
	return (0);
}

static int
element_order(const void *a, const void *b)
{
	return (item_order(&((const element_t *)a)->item,
	    &((const element_t *)b)->item));
}

static bool
same_field(const cm2_array_item_t *a, const cm2_array_item_t *b)
{
	return (a->kind == b->kind && a->field == b->field);
}

static void
describe(const cm2_array_item_t *item, char *text, size_t size)
{
	const cm2_array_field_info_t *info;

	info = cm2_array_field_info(item->kind, item->field);
	(void)snprintf(text, size, "%s %s chip %u row %u section %u entry %u",
	    cm2_array_item_kind_name(item->kind),
	    info != NULL ? info->name : "(no field)", item->chip, item->row,
	    item->section, item->entry);
}

/*
 * How far the sweep of expected elements runs in each index: past the
 * machine's chips, rows, sections and pipeline entries for an index the
 * field uses, and only 0 for one it does not.
 */
typedef struct sweep {
	uint32_t	chip_end;
	uint32_t	row_end;
	uint32_t	section_end;
	uint32_t	entry_end;
} sweep_t;

static sweep_t
sweep_of(const cm2_array_params_t *params, uint32_t uses)
{
	sweep_t sweep = { 1, 1, 1, 1 };

	if ((uses & CM2_ARRAY_USES_CHIP) != 0)
		sweep.chip_end = params->processors / 16 + SWEEP_BEYOND;
	if ((uses & CM2_ARRAY_USES_ROW) != 0)
		sweep.row_end = params->memory_bits + SWEEP_BEYOND;
	if ((uses & CM2_ARRAY_USES_SECTION) != 0)
		sweep.section_end = params->sections + SWEEP_BEYOND;
	if ((uses & CM2_ARRAY_USES_ENTRY) != 0)
		sweep.entry_end = SWEEP_ENTRIES;
	return (sweep);
}

/*
 * Whether an element exists, from the machine's shape and the interface's
 * description of the pipeline alone: a chip below processors / 16, a row
 * below memory_bits and a section below sections; a pipeline's outputs at
 * entries 0 to 2, its read-data register at entry 3 and its count of
 * clocked bundles at entry 4. The sweep holds an index the field does not
 * use at 0.
 */
static bool
element_exists(const cm2_array_params_t *params, uint32_t uses,
    const cm2_array_item_t *item)
{
	if ((uses & CM2_ARRAY_USES_CHIP) != 0 &&
	    item->chip >= params->processors / 16)
		return (false);
	if ((uses & CM2_ARRAY_USES_ROW) != 0 &&
	    item->row >= params->memory_bits)
		return (false);
	if ((uses & CM2_ARRAY_USES_SECTION) != 0 &&
	    item->section >= params->sections)
		return (false);
	if ((uses & CM2_ARRAY_USES_ENTRY) == 0)
		return (true);
	if (item->kind != CM2_ARRAY_ITEM_PIPELINE)
		return (false);
	switch ((cm2_array_pipeline_field_t)item->field) {
	case CM2_ARRAY_PIPELINE_OUTPUTS:
		return (item->entry < CM2_ARRAY_PIPELINE_RDATA_ENTRY);
	case CM2_ARRAY_PIPELINE_RDATA:
		return (item->entry == CM2_ARRAY_PIPELINE_RDATA_ENTRY);
	case CM2_ARRAY_PIPELINE_CLOCKED:
		return (item->entry == CM2_ARRAY_PIPELINE_CLOCKED_ENTRY);
	case CM2_ARRAY_PIPELINE_FIELD_COUNT:
		break;
	}
	return (false);
}

/*
 * One tuple of the sweep: kept if the element exists, and checked against
 * array_item_check(), whose first disagreement in a field is reported.
 */
static void
sweep_tuple(test_context_t *context, const cm2_array_t *array,
    const cm2_array_item_t *item, bool exists, bool *disagreement_reported,
    element_list_t *list)
{
	bool accepted;
	char text[128];

	accepted = array_item_check(array, item, false, 0, NULL) == CM2_OK;
	if (accepted != exists && !*disagreement_reported) {
		describe(item, text, sizeof(text));
		TEST_CHECK(context, false, "array_item_check() %s %s, which "
		    "%s on this machine", accepted ? "accepts" : "refuses",
		    text, exists ? "exists" : "does not exist");
		*disagreement_reported = true;
	}
	if (exists)
		list_append(list, item, array_read_item(array, item));
}

/*
 * The elements of one field the walk must visit: every tuple of the sweep
 * that element_exists() keeps, in the walk's stated order, which the loops
 * follow. array_item_check(), the check behind every read and restore,
 * must accept exactly those tuples of the sweep; the first tuple where it
 * does not is reported.
 */
static void
sweep_field(test_context_t *context, const cm2_array_t *array,
    cm2_array_item_kind_t kind, uint32_t field, element_list_t *list)
{
	const cm2_array_params_t *params = cm2_array_parameters(array);
	const cm2_array_field_info_t *info = cm2_array_field_info(kind, field);
	sweep_t sweep = sweep_of(params, info->uses);
	cm2_array_item_t item = { .kind = kind, .field = field };
	bool disagreement_reported = false;

	for (item.chip = 0; item.chip < sweep.chip_end; item.chip++) {
		for (item.row = 0; item.row < sweep.row_end; item.row++) {
			for (item.section = 0; item.section <
			    sweep.section_end; item.section++) {
				for (item.entry = 0; item.entry <
				    sweep.entry_end; item.entry++) {
					sweep_tuple(context, array, &item,
					    element_exists(params, info->uses,
					    &item), &disagreement_reported,
					    list);
				}
			}
		}
	}
}

/*
 * The elements the walk must visit, in its stated order: those of every
 * canonical field of every table, in table order, at the tuples
 * element_exists() keeps. Neither the ranges nor the check of the item
 * table decide them, so a range the walk and the check share that is too
 * short or too long is a failure.
 */
static void
expected_elements(test_context_t *context, const cm2_array_t *array,
    bool with_memory, element_list_t *list)
{
	bzero(list, sizeof(*list));
	for (int k = 0; k < CM2_ARRAY_ITEM_KIND_COUNT; k++) {
		cm2_array_item_kind_t kind = (cm2_array_item_kind_t)k;

		if (kind == CM2_ARRAY_ITEM_MEMORY && !with_memory)
			continue;
		for (uint32_t f = 0; f < cm2_array_field_count(kind); f++) {
			if (cm2_array_field_info(kind, f)->canonical)
				sweep_field(context, array, kind, f, list);
		}
	}
}

/* The first visit out of the stated order, which also catches a repeat. */
static void
check_walk_order(test_context_t *context, const char *label,
    const element_list_t *walked)
{
	char text[128];

	for (size_t i = 1; i < walked->count; i++) {
		if (item_order(&walked->element[i - 1].item,
		    &walked->element[i].item) < 0)
			continue;
		describe(&walked->element[i].item, text, sizeof(text));
		TEST_CHECK(context, false, "%s: visit %zu, %s, does not follow "
		    "the visit before it in the stated order", label, i, text);
		return;
	}
}

/*
 * Two lists in the stated order, the walk's sorted and the expected one,
 * merged: the first element the walk misses, the first it visits that is
 * not expected or is visited twice, and every value it reports other than
 * the array's. Comparing sorted lists keeps a wrong order, which
 * check_walk_order() reports, from hiding what is missing.
 */
static void
check_walk_members(test_context_t *context, const char *label,
    const element_list_t *sorted_walk, const element_list_t *expected)
{
	bool missing_reported = false, extra_reported = false;
	size_t seen = 0, want = 0;
	char text[128];

	while (seen < sorted_walk->count || want < expected->count) {
		const element_t *walked_element = NULL;
		const element_t *expected_element = NULL;
		int order;

		if (seen < sorted_walk->count)
			walked_element = &sorted_walk->element[seen];
		if (want < expected->count)
			expected_element = &expected->element[want];
		if (walked_element == NULL)
			order = 1;
		else if (expected_element == NULL)
			order = -1;
		else
			order = item_order(&walked_element->item,
			    &expected_element->item);

		if (order == 0) {
			describe(&walked_element->item, text, sizeof(text));
			TEST_CHECK(context, walked_element->value ==
			    expected_element->value, "%s: %s visited as 0x%"
			    PRIx64 ", holds 0x%" PRIx64, label, text,
			    walked_element->value, expected_element->value);
			seen++;
			want++;
		} else if (order > 0) {
			if (!missing_reported) {
				describe(&expected_element->item, text,
				    sizeof(text));
				TEST_CHECK(context, false, "%s: the walk "
				    "misses %s", label, text);
				missing_reported = true;
			}
			want++;
		} else {
			if (!extra_reported) {
				describe(&walked_element->item, text,
				    sizeof(text));
				TEST_CHECK(context, false, "%s: the walk "
				    "visits %s, not a canonical element or not "
				    "once",
				    label, text);
				extra_reported = true;
			}
			seen++;
		}
	}
	TEST_CHECK(context, sorted_walk->count == expected->count, "%s: the "
	    "walk visits %zu elements, the tables name %zu", label,
	    sorted_walk->count, expected->count);
}

/* One walk of a machine against the elements the tables name. */
static void
check_walk(test_context_t *context, const char *label,
    const cm2_array_t *array, unsigned int which)
{
	element_list_t walked, expected;

	if (!walk_into(context, array, which, &walked))
		return;
	expected_elements(context, array, (which & ARRAY_STATE_NO_MEMORY) == 0,
	    &expected);
	if (TEST_REQUIRE(context, !expected.out_of_memory, "%s: out of "
	    "memory", label)) {
		check_walk_order(context, label, &walked);
		qsort(walked.element, walked.count, sizeof(*walked.element),
		    element_order);
		check_walk_members(context, label, &walked, &expected);
	}
	list_free(&walked);
	list_free(&expected);
}

/*
 * The walk on machines of one and of two sections covers exactly the
 * canonical elements of the tables, in order, with and without memory;
 * on a machine at power-up the walk of changed elements visits none.
 */
static void
test_walk_follows_tables(test_context_t *context)
{
	for (size_t s = 0; s < CM2_NITEMS(shapes); s++) {
		array_gen_machine_t machine;
		element_list_t changed;
		cm2_error_t error;
		char label[64];

		if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create(
		    &machine, &shapes[s], context->fastpaths, &error), CM2_OK,
		    &error))
			return;
		(void)snprintf(label, sizeof(label), "%u processors, %u "
		    "sections", shapes[s].processors, shapes[s].sections);
		check_walk(context, label, machine.array, 0);
		check_walk(context, label, machine.array,
		    ARRAY_STATE_NO_MEMORY);

		if (walk_into(context, machine.array, ARRAY_STATE_CHANGED_ONLY,
		    &changed)) {
			TEST_CHECK(context, changed.count == 0, "%s: at "
			    "power-up, the walk of changed elements visits %zu",
			    label, changed.count);
			list_free(&changed);
		}
		array_gen_machine_destroy(&machine);
	}
}

/* A message of a run, a failed expectation or a refused init, as a failure. */
static void
report_run_failure(void *self, uint32_t line, const char *message)
{
	test_context_t *context = self;

	test_fail(context, __FILE__, __LINE__, "program line %u: %s", line,
	    message);
}

/*
 * The state digest of a run of a program text. False, with the failure
 * recorded, if the program did not parse, did not run, or reported a
 * failure, such as an init line that restore refused.
 */
static bool
program_digest(test_context_t *context, const char *text, size_t length,
    uint64_t *digest)
{
	cm2_testprog_options_t options;
	cm2_testprog_result_t result;
	cm2_testprog_t *program;
	uint32_t line;
	cm2_error_t error;
	bool ran;

	if (!TEST_REQUIRE_STATUS(context, cm2_testprog_parse(text, length,
	    &program, &line, &error), CM2_OK, &error))
		return (false);
	bzero(&options, sizeof(options));
	options.fastpaths = context->fastpaths;
	options.report = report_run_failure;
	options.report_self = context;
	ran = TEST_REQUIRE_STATUS(context, cm2_testprog_run(program, &options,
	    &result, &error), CM2_OK, &error);
	cm2_testprog_free(program);
	if (!ran)
		return (false);
	if (!TEST_REQUIRE(context, result.failures == 0, "the program "
	    "reported %u failures", result.failures))
		return (false);
	*digest = result.state_digest;
	return (true);
}

/*
 * The text trace a sink writes on attaching, the state as init lines, or
 * NULL if it could not be written. The caller frees it.
 */
static char *
attach_trace(cm2_array_t *array, size_t *length)
{
	cm2_array_text_trace_t trace;
	cm2_array_trace_sink_t sink;
	char *text = NULL;
	FILE *stream;

	*length = 0;
	stream = open_memstream(&text, length);
	if (stream == NULL)
		return (NULL);
	cm2_array_text_trace(&trace, stream, false, 0, &sink);
	if (cm2_array_trace_attach(array, &sink, NULL) != CM2_OK) {
		(void)fclose(stream);
		free(text);
		return (NULL);
	}
	if (cm2_array_trace_detach(array, NULL) != CM2_OK) {
		(void)fclose(stream);
		free(text);
		return (NULL);
	}
	if (fclose(stream) != 0) {
		free(text);
		return (NULL);
	}
	return (text);
}

/* The init line that restores one element, with its line end, or NULL. */
static char *
init_line(const cm2_array_t *array, const cm2_array_item_t *item,
    uint64_t value)
{
	char *line = NULL;
	size_t length = 0;
	FILE *stream = open_memstream(&line, &length);

	if (stream == NULL)
		return (NULL);
	syntax_render_init(stream, array, item, value);
	if (fclose(stream) != 0) {
		free(line);
		return (NULL);
	}
	return (line);
}

/*
 * The machines of the per-field cases. Both start from the baseline, the
 * power-up state with the cycle count at BASE_CYCLE; changed then takes
 * one element at a time to another value and back.
 */
typedef struct field_rig {
	test_context_t		*context;
	array_gen_machine_t	 changed;
	array_gen_machine_t	 unchanged;
	char			*baseline_trace;	/* as a program */
	size_t			 baseline_length;
	uint64_t		 baseline_digest;	/* of its run */
} field_rig_t;

static bool
restore_base_cycle(test_context_t *context, array_gen_machine_t *machine)
{
	cm2_array_item_t cycle = {
		.kind = CM2_ARRAY_ITEM_COUNTER,
		.field = CM2_ARRAY_COUNTER_CYCLE,
	};
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, cm2_array_restore(machine->array,
	    &cycle, BASE_CYCLE, &error), CM2_OK, &error));
}

static void
rig_close(field_rig_t *rig)
{
	free(rig->baseline_trace);
	rig->baseline_trace = NULL;
	array_gen_machine_destroy(&rig->unchanged);
	array_gen_machine_destroy(&rig->changed);
}

/*
 * Create both machines, bring both to the baseline, and take the
 * baseline's trace and the digest of its run. On failure nothing is left
 * open.
 */
static bool
rig_open(field_rig_t *rig, test_context_t *context,
    const array_gen_shape_t *shape)
{
	cm2_error_t error;

	bzero(rig, sizeof(*rig));
	rig->context = context;
	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create(
	    &rig->changed, shape, context->fastpaths, &error), CM2_OK, &error))
		return (false);
	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create(
	    &rig->unchanged, shape, context->fastpaths, &error), CM2_OK,
	    &error)) {
		array_gen_machine_destroy(&rig->changed);
		return (false);
	}

	if (!restore_base_cycle(context, &rig->changed))
		goto fail;
	if (!restore_base_cycle(context, &rig->unchanged))
		goto fail;

	rig->baseline_trace = attach_trace(rig->unchanged.array,
	    &rig->baseline_length);
	if (!TEST_REQUIRE(context, rig->baseline_trace != NULL,
	    "no baseline trace"))
		goto fail;
	if (!program_digest(context, rig->baseline_trace,
	    rig->baseline_length, &rig->baseline_digest))
		goto fail;
	return (true);

fail:
	rig_close(rig);
	return (false);
}

/*
 * Restore an element to a value other than its present one: the first
 * restore takes of each single-bit value of its width, then the width's
 * largest value. False if restore refused them all.
 */
static bool
restore_other_value(cm2_array_t *array, const cm2_array_item_t *item,
    uint64_t present, uint64_t *value)
{
	const cm2_array_field_info_t *info;
	uint64_t largest;

	info = cm2_array_field_info(item->kind, item->field);
	largest = info->width == 64 ? UINT64_MAX :
	    (UINT64_C(1) << info->width) - 1;
	for (uint32_t bit = 0; bit <= info->width; bit++) {
		uint64_t candidate = bit < info->width ? UINT64_C(1) << bit :
		    largest;

		if (candidate == present)
			continue;
		if (cm2_array_restore(array, item, candidate, NULL) == CM2_OK) {
			*value = candidate;
			return (true);
		}
	}
	return (false);
}

/* Whether a walk's list holds the element with the value. */
static bool
list_holds(const element_list_t *list, const cm2_array_item_t *item,
    uint64_t value)
{
	for (size_t i = 0; i < list->count; i++) {
		if (item_order(&list->element[i].item, item) == 0)
			return (list->element[i].value == value);
	}
	return (false);
}

/*
 * The walk of the changed machine reports the element at value. Its walk
 * of changed elements holds exactly what differs from power-up: the
 * element and the baseline's cycle count, or, when the element is the
 * cycle count, the element alone.
 */
static void
check_walk_reports(field_rig_t *rig, const cm2_array_item_t *item,
    uint64_t value, const char *text)
{
	test_context_t *context = rig->context;
	const cm2_array_item_t cycle = {
		.kind = CM2_ARRAY_ITEM_COUNTER,
		.field = CM2_ARRAY_COUNTER_CYCLE,
	};
	element_list_t walked;
	size_t changed_elements;
	bool is_cycle;

	if (!walk_into(context, rig->changed.array, 0, &walked))
		return;
	TEST_CHECK(context, list_holds(&walked, item, value), "%s = 0x%"
	    PRIx64 ": the walk does not report it", text, value);
	list_free(&walked);

	is_cycle = item_order(item, &cycle) == 0;
	changed_elements = is_cycle ? 1 : 2;
	if (!walk_into(context, rig->changed.array, ARRAY_STATE_CHANGED_ONLY,
	    &walked))
		return;
	TEST_CHECK(context, walked.count == changed_elements &&
	    list_holds(&walked, item, value) && (is_cycle ||
	    list_holds(&walked, &cycle, BASE_CYCLE)), "%s = 0x%" PRIx64 ": "
	    "the walk of changed elements visits %zu, not %zu", text, value,
	    walked.count, changed_elements);
	list_free(&walked);
}

/*
 * The engine comparison of the changed machine against the unchanged one
 * names the element as their first difference. array_gen_differ() calls
 * its first machine's values those "with the fast paths" and its second's
 * those "without", as in a differential run; here only the element tells
 * the machines apart.
 */
static void
check_comparison_names(field_rig_t *rig, const cm2_array_item_t *item,
    uint64_t value, const char *text)
{
	char difference[CM2_ERROR_MESSAGE_MAX];
	array_gen_rows_t rows;
	char named[256];
	bool differs;

	(void)snprintf(named, sizeof(named), "state: %s is 0x%" PRIx64 " with "
	    "the fast paths and 0x%" PRIx64 " without", text, value,
	    array_read_item(rig->unchanged.array, item));
	bzero(&rows, sizeof(rows));
	differs = array_gen_differ(&rig->changed, &rig->unchanged, true,
	    &rows, difference, sizeof(difference));
	TEST_CHECK(rig->context, differs && strcmp(difference, named) == 0,
	    "%s = 0x%" PRIx64 ": the engine comparison reports \"%s\"", text,
	    value, differs ? difference : "no difference");
}

/*
 * A trace attached to the changed machine carries the element's init line,
 * runs to a state digest other than the baseline's, and so replays to the
 * digest of the baseline's program with that one line added.
 */
static void
check_trace_carries(field_rig_t *rig, const cm2_array_item_t *item,
    uint64_t value, const char *text)
{
	test_context_t *context = rig->context;
	char *trace = NULL, *line = NULL, *program = NULL;
	uint64_t trace_digest, line_digest;
	size_t trace_length, program_length;

	trace = attach_trace(rig->changed.array, &trace_length);
	line = init_line(rig->changed.array, item, value);
	if (!TEST_REQUIRE(context, trace != NULL && line != NULL, "%s: no "
	    "trace or init line", text))
		goto out;
	TEST_CHECK(context, strstr(trace, line) != NULL, "%s: the trace "
	    "lacks \"%.*s\":\n%s", text, (int)strcspn(line, "\n"), line,
	    trace);
	if (!program_digest(context, trace, trace_length, &trace_digest))
		goto out;
	TEST_CHECK(context, trace_digest != rig->baseline_digest, "%s = 0x%"
	    PRIx64 ": the state digest does not change", text, value);

	program_length = rig->baseline_length + strlen(line);
	program = malloc(program_length + 1);
	if (!TEST_REQUIRE(context, program != NULL, "out of memory"))
		goto out;
	(void)snprintf(program, program_length + 1, "%s%s",
	    rig->baseline_trace, line);
	if (!program_digest(context, program, program_length, &line_digest))
		goto out;
	TEST_CHECK(context, line_digest == trace_digest, "%s: the trace "
	    "replays to digest 0x%" PRIx64 ", the baseline with its init line "
	    "to 0x%" PRIx64, text, trace_digest, line_digest);
out:
	free(program);
	free(line);
	free(trace);
}

/*
 * One element through every consumer of the walk, then back to its
 * present value, which restore takes as it took the value before.
 */
static void
check_element(field_rig_t *rig, const cm2_array_item_t *item)
{
	test_context_t *context = rig->context;
	const cm2_array_field_info_t *info;
	uint64_t present, value;
	cm2_error_t error;
	char text[128];

	info = cm2_array_field_info(item->kind, item->field);
	describe(item, text, sizeof(text));
	present = array_read_item(rig->changed.array, item);
	if (!restore_other_value(rig->changed.array, item, present, &value)) {
		/* A one-bit field had both its values tried. */
		TEST_CHECK(context, info->width == 1, "%s: restore refuses "
		    "every value tried", text);
		return;
	}

	check_walk_reports(rig, item, value, text);
	check_comparison_names(rig, item, value, text);
	check_trace_carries(rig, item, value, text);

	TEST_CHECK_STATUS(context, cm2_array_restore(rig->changed.array,
	    item, present, &error), CM2_OK, &error);
}

/*
 * Every canonical field of the tables, at the first and the last index
 * tuple array_item_check() accepts, reaches every consumer of the walk
 * (check_element()). A field restore refuses at every value tried fails,
 * unless it is one bit wide, so that both its values were tried:
 * pin-test-p, whose restore takes only 0, has no second state to cover.
 */
static void
test_each_field_reaches_consumers(test_context_t *context)
{
	for (size_t s = 0; s < CM2_NITEMS(shapes); s++) {
		element_list_t expected;
		field_rig_t rig;

		if (!rig_open(&rig, context, &shapes[s]))
			return;
		expected_elements(context, rig.changed.array, true, &expected);
		if (!TEST_REQUIRE(context, !expected.out_of_memory,
		    "out of memory")) {
			list_free(&expected);
			rig_close(&rig);
			return;
		}
		for (size_t i = 0; i < expected.count; i++) {
			const element_t *element = &expected.element[i];
			bool first, last;

			first = i == 0 || !same_field(&element->item,
			    &element[-1].item);
			last = i + 1 == expected.count ||
			    !same_field(&element->item, &element[1].item);
			if (first || last)
				check_element(&rig, &element->item);
		}
		list_free(&expected);
		rig_close(&rig);
	}
}

/*
 * The lights' three fields by name: each is canonical and observation-only
 * in the tables, and at the first and the last chip or section of the
 * machine of two sections it reaches every consumer of the walk
 * (check_element()). The sweep above covers them through the flag; this
 * case fails if a table edit drops it.
 */
static void
test_lights_fields_reach_consumers(test_context_t *context)
{
	static const struct {
		cm2_array_item_kind_t	kind;
		uint32_t		field;
	} lights[] = {
		{ CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_LIGHT_LATCH },
		{ CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_LIGHT_LIT_BEFORE },
		{ CM2_ARRAY_ITEM_SECTION, CM2_ARRAY_SECTION_LIGHT_LATCHED_AT },
	};
	const array_gen_shape_t *shape = &shapes[1];
	field_rig_t rig;

	if (!rig_open(&rig, context, shape))
		return;
	for (size_t l = 0; l < CM2_NITEMS(lights); l++) {
		const cm2_array_field_info_t *info =
		    cm2_array_field_info(lights[l].kind, lights[l].field);
		uint32_t last = lights[l].kind == CM2_ARRAY_ITEM_CHIP ?
		    shape->processors / 16 - 1 : shape->sections - 1;

		TEST_CHECK(context, info->canonical && info->observation_only,
		    "%s: canonical %d, observation-only %d", info->name,
		    info->canonical, info->observation_only);
		for (int end = 0; end < 2; end++) {
			cm2_array_item_t item = {
				.kind = lights[l].kind,
				.field = lights[l].field,
			};
			uint32_t index = end == 0 ? 0 : last;

			if (lights[l].kind == CM2_ARRAY_ITEM_CHIP)
				item.chip = index;
			else
				item.section = index;
			check_element(&rig, &item);
		}
	}
	rig_close(&rig);
}

/*
 * The orders test_restore_order() restores a state in: the walk's, then
 * the walk's backwards, plainly and with the cycle count moved first, and
 * a shuffle with the cycle count first. Only the plain reverse order
 * restores a count of clocked bundles before the cycle count that bounds
 * it, so only it has restores refused.
 */
typedef struct restore_order {
	const char	*name;
	bool		 reverse;
	bool		 shuffle;	/* after any reversal */
	bool		 cycle_first;
	bool		 refuses_counts;	/* the clocked counts */
} restore_order_t;

static const restore_order_t restore_orders[] = {
	{ .name = "walk order" },
	{ .name = "reverse order", .reverse = true, .refuses_counts = true },
	{ .name = "reverse order, cycle count first", .reverse = true,
	    .cycle_first = true },
	{ .name = "shuffled order, cycle count first", .shuffle = true,
	    .cycle_first = true },
};

static bool
is_cycle_count(const cm2_array_item_t *item)
{
	return (item->kind == CM2_ARRAY_ITEM_COUNTER &&
	    item->field == CM2_ARRAY_COUNTER_CYCLE);
}

static bool
is_clocked_count(const cm2_array_item_t *item)
{
	return (item->kind == CM2_ARRAY_ITEM_PIPELINE &&
	    item->field == CM2_ARRAY_PIPELINE_CLOCKED);
}

/*
 * Arrange a list in an order: reversed, then shuffled by a Fisher-Yates
 * shuffle from a fixed seed, so every run tries the same order, then with
 * the cycle count moved to the front.
 */
static void
arrange(element_list_t *list, const restore_order_t *order)
{
	array_gen_random_t random;
	element_t swap;

	if (order->reverse) {
		for (size_t i = 0; i < list->count / 2; i++) {
			swap = list->element[i];
			list->element[i] = list->element[list->count - 1 - i];
			list->element[list->count - 1 - i] = swap;
		}
	}
	if (order->shuffle) {
		array_gen_seed(&random, UINT64_C(0x0cde5eed));
		for (size_t i = list->count; i > 1; i--) {
			size_t j = (size_t)array_gen_below(&random,
			    (uint32_t)i);

			swap = list->element[i - 1];
			list->element[i - 1] = list->element[j];
			list->element[j] = swap;
		}
	}
	for (size_t i = 0; order->cycle_first && i < list->count; i++) {
		if (!is_cycle_count(&list->element[i].item))
			continue;
		swap = list->element[i];
		memmove(&list->element[1], &list->element[0],
		    i * sizeof(*list->element));
		list->element[0] = swap;
		break;
	}
}

/* Restore every element of the list in its order, keeping the refused. */
static void
restore_all(cm2_array_t *array, const element_list_t *state,
    element_list_t *refused)
{
	for (size_t i = 0; i < state->count; i++) {
		const element_t *element = &state->element[i];

		if (cm2_array_restore(array, &element->item, element->value,
		    NULL) != CM2_OK)
			list_append(refused, &element->item, element->value);
	}
}

/* Whether two machines' walks visit the same elements and values. */
static bool
same_state(test_context_t *context, const cm2_array_t *a,
    const cm2_array_t *b)
{
	element_list_t walk_a, walk_b;
	bool same;

	if (!walk_into(context, a, 0, &walk_a))
		return (false);
	if (!walk_into(context, b, 0, &walk_b)) {
		list_free(&walk_a);
		return (false);
	}
	same = walk_a.count == walk_b.count;
	for (size_t i = 0; same && i < walk_a.count; i++) {
		if (item_order(&walk_a.element[i].item,
		    &walk_b.element[i].item) != 0 ||
		    walk_a.element[i].value != walk_b.element[i].value)
			same = false;
	}
	list_free(&walk_a);
	list_free(&walk_b);
	return (same);
}

static size_t
clocked_counts(const element_list_t *list)
{
	size_t counts = 0;

	for (size_t i = 0; i < list->count; i++) {
		if (is_clocked_count(&list->element[i].item))
			counts++;
	}
	return (counts);
}

/* Run legal bundles of a fixed stream, so the state differs widely. */
static bool
run_source(test_context_t *context, array_gen_machine_t *source,
    const array_gen_shape_t *shape)
{
	array_gen_stream_t stream;
	cm2_array_view_t view;
	cm2_error_t error;

	array_gen_stream_init(&stream, shape, UINT64_C(0x0cde0001), true);
	for (int b = 0; b < 64; b++) {
		cm2_array_issued_t issued;
		cm2_bundle_t bundle;

		array_gen_bundle(&stream, &bundle);
		if (!TEST_REQUIRE_STATUS(context, cm2_array_issue(
		    source->array, &bundle, &issued, &error), CM2_OK, &error))
			return (false);
	}
	/* Observing executes what is queued, so the walk sees the run. */
	return (TEST_REQUIRE_STATUS(context, cm2_array_observe(source->array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error));
}

/*
 * The changed elements of a run's state, every section's count of clocked
 * bundles among them, restored into fresh machines in each order of
 * restore_orders[]. Restores commute but for the cycle count: restore
 * takes a section's count of clocked bundles only up to the cycle count,
 * so the walk's order, which visits the counter kind first, restores the
 * state whole, as does every order that restores the cycle count first,
 * and the plain reverse order has exactly the counts refused.
 */
static void
test_restore_order(test_context_t *context)
{
	const array_gen_shape_t *shape = &shapes[1];
	array_gen_machine_t source;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create(&source,
	    shape, context->fastpaths, &error), CM2_OK, &error))
		return;
	if (!run_source(context, &source, shape))
		goto out;

	for (size_t o = 0; o < CM2_NITEMS(restore_orders); o++) {
		const restore_order_t *order = &restore_orders[o];
		element_list_t state, refused;
		array_gen_machine_t copy;

		if (!walk_into(context, source.array, ARRAY_STATE_CHANGED_ONLY,
		    &state))
			goto out;
		if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create(
		    &copy, shape, context->fastpaths, &error), CM2_OK,
		    &error)) {
			list_free(&state);
			goto out;
		}
		arrange(&state, order);
		bzero(&refused, sizeof(refused));
		restore_all(copy.array, &state, &refused);

		TEST_CHECK(context, !refused.out_of_memory &&
		    state.count > 100 &&
		    clocked_counts(&state) == shape->sections, "%s: the run "
		    "changed %zu elements, %zu of them counts of clocked "
		    "bundles", order->name, state.count,
		    clocked_counts(&state));
		if (order->refuses_counts)
			TEST_CHECK(context, refused.count ==
			    clocked_counts(&state) &&
			    clocked_counts(&refused) == refused.count, "%s: "
			    "restore refused %zu elements, not just the %zu "
			    "counts of clocked bundles", order->name,
			    refused.count, clocked_counts(&state));
		else
			TEST_CHECK(context, refused.count == 0 &&
			    same_state(context, source.array, copy.array),
			    "%s: %zu restores refused, or the state differs",
			    order->name, refused.count);
		list_free(&refused);
		list_free(&state);
		array_gen_machine_destroy(&copy);
	}
out:
	array_gen_machine_destroy(&source);
}

/* A visitor that collects elements until its list holds limit of them. */
typedef struct limited_list {
	element_list_t	list;
	size_t		limit;
} limited_list_t;

static bool
collect_until(void *self, const cm2_array_item_t *item, uint64_t value)
{
	limited_list_t *limited = self;

	list_append(&limited->list, item, value);
	return (limited->list.count < limited->limit);
}

/* Whether every element of prefix is the same element of whole. */
static bool
same_prefix(const element_list_t *prefix, const element_list_t *whole)
{
	for (size_t i = 0; i < prefix->count; i++) {
		if (i >= whole->count ||
		    item_order(&prefix->element[i].item,
		    &whole->element[i].item) != 0 ||
		    prefix->element[i].value != whole->element[i].value)
			return (false);
	}
	return (true);
}

/*
 * A visitor that returns false ends the walk at once (design-snapshot.md
 * 5.4): the walk reports that it stopped, and the elements visited are
 * the first ones of a whole walk, the last being the one that stopped
 * it. A walk the visitor never stops reports that it ended.
 */
static void
test_walk_stops(test_context_t *context)
{
	const array_gen_shape_t *shape = &shapes[0];
	array_gen_machine_t machine;
	element_list_t whole;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create(&machine,
	    shape, context->fastpaths, &error), CM2_OK, &error))
		return;
	if (!walk_into(context, machine.array, 0, &whole))
		goto out;
	for (size_t limit = 1; limit <= whole.count; limit += whole.count / 7) {
		limited_list_t limited = { .limit = limit };
		bool ended = array_canonical_state(machine.array,
		    collect_until, &limited, 0);

		TEST_CHECK(context, !ended && !limited.list.out_of_memory &&
		    limited.list.count == limit &&
		    same_prefix(&limited.list, &whole),
		    "a walk stopped at element %zu ended %d after %zu", limit,
		    (int)ended, limited.list.count);
		list_free(&limited.list);
	}
	{
		limited_list_t limited = { .limit = SIZE_MAX };

		TEST_CHECK(context, array_canonical_state(machine.array,
		    collect_until, &limited, 0) &&
		    limited.list.count == whole.count, "a walk never stopped "
		    "did not end, or visited %zu of %zu", limited.list.count,
		    whole.count);
		list_free(&limited.list);
	}
	list_free(&whole);
out:
	array_gen_machine_destroy(&machine);
}

static const test_case_t cases[] = {
	TEST_CASE(test_walk_follows_tables),
	TEST_CASE(test_each_field_reaches_consumers),
	TEST_CASE(test_lights_fields_reach_consumers),
	TEST_CASE(test_restore_order),
	TEST_CASE(test_walk_stops),
};

int
main(void)
{
	return (test_main("array_canonical", cases, CM2_NITEMS(cases)));
}

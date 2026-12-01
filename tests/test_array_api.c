/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The array through its C interface:
 * - creation, the budget, what creation refuses (mixed chip kinds) and
 *   the memory sizes it takes;
 * - the accessors, views and when a view goes stale, restores and their
 *   refusal on a stopped array, the inference record's restores and
 *   recordings, which a stopped array takes, and the cycle limit of issue
 *   and repeat;
 * - the truth tables, the write funnel, chip and board selection, the
 *   instruction bus, RUG register 19 and the cube controls;
 * - the idle mark, quiescence and repeat of one bundle or a period, its
 *   idle shortcut and the agreement of the paths with the shortcut on and
 *   off;
 * - strict-mode precedence, sample-time inferences and the sites that
 *   record each inference, and a pending parity error;
 * - the mark summary, traces and their replay, and the rendering of
 *   values no name covers;
 * - the step's checks of the parts, exercised with test parts that drive
 *   chosen lanes, raise what they do not declare, raise or record on
 *   chips outside their section, and read what they may not;
 * - the one-pass admission: which bundles it takes, each run on both of
 *   the packed engine's steps, and spies on the parts' hooks that check
 *   the step bus by bus calls none the admission rules out.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/budget.h>
#include <cm2/inference.h>
#include <cm2/testprog.h>

#include "array/array_impl.h"
#include "array/generator.h"
#include "array/packed_engine.h"
#include "array/ref_engine.h"
#include "array/testprog_impl.h"
#include "platform/platform.h"
#include "array/array_tables.h"
#include "array/program_syntax.h"
#include "net/net.h"
#include "sprint/sprint.h"

#include "harness.h"
#include "support/fpu_words.h"
#include "support/sprint_rig.h"

/* A machine and what it owns; its inference record is the array's. */
typedef struct machine {
	cm2_budget_t		 budget;
	cm2_chip_kind_t		*kinds;
	cm2_array_params_t	 params;
	cm2_array_t		*array;
} machine_t;

/* The engine-test machine of test programs, before creation. */
static bool
machine_init(test_context_t *context, machine_t *machine,
    uint32_t processors, uint32_t memory_bits, uint32_t sections)
{
	cm2_budget_limits_t limits;
	uint32_t chips = processors / 16;

	bzero(machine, sizeof(*machine));
	bzero(&limits, sizeof(limits));
	limits.limit[CM2_RESOURCE_HOST_MEMORY] = CM2_BUDGET_UNLIMITED;
	cm2_budget_init(&machine->budget, &limits);
	machine->kinds = calloc(chips == 0 ? 1 : chips,
	    sizeof(cm2_chip_kind_t));
	if (!TEST_REQUIRE(context, machine->kinds != NULL, "out of memory"))
		return (false);
	for (uint32_t c = 0; c < chips; c++)
		machine->kinds[c] = CM2_CHIP_BETA;
	machine->params.processors = processors;
	machine->params.memory_bits = memory_bits;
	machine->params.sections = sections;
	machine->params.chip_kinds = machine->kinds;
	machine->params.fastpaths = context->fastpaths;
	machine->params.budget = &machine->budget;
	machine->params.part_state[CM2_ARRAY_PART_ROUTER] =
	    CM2_ARRAY_PART_UNMODELED;
	machine->params.part_state[CM2_ARRAY_PART_CUBE_WIRES] =
	    CM2_ARRAY_PART_UNMODELED;
	machine->params.part_state[CM2_ARRAY_PART_MATRIX_BOARD] =
	    CM2_ARRAY_PART_UNMODELED;
	machine->params.part_state[CM2_ARRAY_PART_DIRECT_PATH] =
	    CM2_ARRAY_PART_UNMODELED;
	return (true);
}

static bool
machine_create(test_context_t *context, machine_t *machine)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, cm2_array_create(&machine->params,
	    &machine->array, &error), CM2_OK, &error));
}

static bool
machine_open(test_context_t *context, machine_t *machine,
    uint32_t processors, uint32_t memory_bits, uint32_t sections)
{
	return (machine_init(context, machine, processors, memory_bits,
	    sections) && machine_create(context, machine));
}

static void
machine_close(machine_t *machine)
{
	cm2_array_destroy(machine->array);
	machine->array = NULL;
	free(machine->kinds);
	machine->kinds = NULL;
}

/*
 * A bundle whose records all hold one cycle, clocking section 0, the one
 * section of most test machines; clock_all() widens the mask.
 */
static cm2_bundle_t
bundle_of(uint8_t op, uint16_t instr, uint32_t maddr, uint8_t we_cntl)
{
	cm2_bundle_t bundle;

	bzero(&bundle, sizeof(bundle));
	bundle.clocked = 1;
	for (int s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++) {
		bundle.section[s].fields.cm_op = op;
		bundle.section[s].fields.instr = instr;
		bundle.section[s].fields.maddr = maddr;
		bundle.section[s].fields.we_cntl = we_cntl;
	}
	return (bundle);
}

/* Clock every section of the machine. */
static void
clock_all(const machine_t *machine, cm2_bundle_t *bundle)
{
	bundle->clocked = (uint8_t)((1U << machine->params.sections) - 1);
}

static void
set_chip_select(cm2_bundle_t *bundle, uint16_t chip_select)
{
	for (int s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
		bundle->section[s].chip_select = chip_select;
}

static void
set_odd(cm2_bundle_t *bundle, bool odd)
{
	for (int s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
		bundle->section[s].fields.odd = odd;
}

static cm2_status_t
issue(machine_t *machine, const cm2_bundle_t *bundle, cm2_error_t *error)
{
	cm2_array_issued_t issued;

	return (cm2_array_issue(machine->array, bundle, &issued, error));
}

static cm2_array_item_t
item_of(cm2_array_item_kind_t kind, uint32_t field, uint32_t chip,
    uint32_t row)
{
	cm2_array_item_t item;

	bzero(&item, sizeof(item));
	item.kind = kind;
	item.field = field;
	item.chip = chip;
	item.row = row;
	return (item);
}

/* An element through a fresh view; UINT64_MAX when it cannot be read. */
static uint64_t
read_element(machine_t *machine, cm2_array_item_kind_t kind, uint32_t field,
    uint32_t chip, uint32_t row)
{
	cm2_array_item_t item = item_of(kind, field, chip, row);
	cm2_array_view_t view;
	uint64_t value;

	if (cm2_array_observe(machine->array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK ||
	    cm2_array_read(&view, &item, &value, NULL) != CM2_OK)
		return (UINT64_MAX);
	return (value);
}

static cm2_status_t
restore_element(machine_t *machine, cm2_array_item_kind_t kind,
    uint32_t field, uint32_t chip, uint32_t row, uint64_t value)
{
	cm2_array_item_t item = item_of(kind, field, chip, row);
	cm2_error_t error;

	return (cm2_array_restore(machine->array, &item, value, &error));
}

static uint16_t
sample(machine_t *machine, cm2_array_output_t output, uint32_t section)
{
	cm2_array_view_t view;
	uint16_t value = 0xdead;

	if (cm2_array_observe(machine->array, CM2_ARRAY_NOW, &view,
	    NULL) == CM2_OK)
		(void)cm2_array_sample(machine->array, &view, output, section,
		    &value, NULL);
	return (value);
}

/*
 * The machine's inference record, read through its one reader, which
 * stops the process if a bundle is queued: the caller observes first.
 */
static cm2_inference_record_t
record_of(const machine_t *machine)
{
	cm2_inference_record_t record;

	cm2_array_inferences(machine->array, &record);
	return (record);
}

/* Whether the record holds the inference; if so, *cycle its first cycle. */
static bool
exercised_at(const machine_t *machine, cm2_inference_t inference,
    uint64_t *cycle)
{
	cm2_inference_record_t record = record_of(machine);

	return (cm2_inference_exercised(&record, inference, cycle));
}

static bool
recorded(const machine_t *machine, cm2_inference_t inference)
{
	return (exercised_at(machine, inference, NULL));
}

/* Whether the machine's inference record is still before. */
static bool
record_unchanged(const machine_t *machine,
    const cm2_inference_record_t *before)
{
	cm2_inference_record_t record = record_of(machine);

	return (memcmp(&record, before, sizeof(record)) == 0);
}

/* The runner's digest of the machine's inference record. */
static uint64_t
record_digest(const machine_t *machine)
{
	cm2_inference_record_t record = record_of(machine);

	return (testrun_inference_digest(&record));
}

/* A section's pipeline element through a fresh view; UINT64_MAX: none. */
static uint64_t
read_pipeline(machine_t *machine, uint32_t section, uint32_t field,
    uint32_t entry)
{
	cm2_array_item_t item = { .kind = CM2_ARRAY_ITEM_PIPELINE };
	cm2_array_view_t view;
	uint64_t value;

	item.field = field;
	item.section = section;
	item.entry = entry;
	if (cm2_array_observe(machine->array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK ||
	    cm2_array_read(&view, &item, &value, NULL) != CM2_OK)
		return (UINT64_MAX);
	return (value);
}

/* Creation refuses what it cannot build and charges nothing then. */
static void
test_create_refusals(test_context_t *context)
{
	static const struct {
		uint32_t	processors, memory_bits, sections, first_chip;
		uint32_t	shards;
	} bad[] = {
		{ 0, 64, 1, 0, 0 },
		{ 48, 64, 1, 0, 0 },
		{ 65568, 64, 1, 0, 0 },
		{ 32, 32, 1, 0, 0 },
		{ 32, 96, 1, 0, 0 },
		{ 32, (1U << 21), 1, 0, 0 },
		{ 32768, 64, 1, 0, 0 },		/* a section over 16,384 */
		{ 2048, 64, 4, 0, 0 },		/* sections not whole blocks */
		{ 4096, 64, 5, 0, 0 },
		{ 32, 64, 1, 16, 0 },
		{ 65536, 64, 4, 32, 0 },	/* past physical chip 4095 */
		{ 32, 64, 1, 0, 65 },
	};
	machine_t machine;
	cm2_error_t error;

	for (size_t i = 0; i < CM2_NITEMS(bad); i++) {
		if (!machine_init(context, &machine, bad[i].processors,
		    bad[i].memory_bits, bad[i].sections))
			return;
		machine.params.first_chip = bad[i].first_chip;
		machine.params.shards = bad[i].shards;
		TEST_CHECK_STATUS(context, cm2_array_create(&machine.params,
		    &machine.array, &error), CM2_ERR_INVALID, &error);
		TEST_CHECK(context, cm2_budget_used(&machine.budget,
		    CM2_RESOURCE_HOST_MEMORY) == 0, "case %zu charged the "
		    "budget", i);
		machine_close(&machine);
	}

	/* The chip kinds are part of the machine's identity: no default. */
	if (!machine_init(context, &machine, 32, 64, 1))
		return;
	machine.params.chip_kinds = NULL;
	TEST_CHECK_STATUS(context, cm2_array_create(&machine.params,
	    &machine.array, &error), CM2_ERR_INVALID, &error);
	machine_close(&machine);

	/* The parts: every machine has a router; cube wires have no model. */
	if (!machine_init(context, &machine, 32, 64, 1))
		return;
	machine.params.part_state[CM2_ARRAY_PART_ROUTER] =
	    CM2_ARRAY_PART_ABSENT;
	TEST_CHECK_STATUS(context, cm2_array_create(&machine.params,
	    &machine.array, &error), CM2_ERR_INVALID, &error);
	machine.params.part_state[CM2_ARRAY_PART_ROUTER] =
	    CM2_ARRAY_PART_UNMODELED;
	machine.params.part_state[CM2_ARRAY_PART_IO] =
	    CM2_ARRAY_PART_UNMODELED;
	TEST_CHECK_STATUS(context, cm2_array_create(&machine.params,
	    &machine.array, &error), CM2_ERR_UNSUPPORTED, &error);
	machine.params.part_state[CM2_ARRAY_PART_IO] = CM2_ARRAY_PART_ABSENT;
	machine.params.part_state[CM2_ARRAY_PART_ROUTER] =
	    CM2_ARRAY_PART_MODELED;
	TEST_CHECK_STATUS(context, cm2_array_create(&machine.params,
	    &machine.array, &error), CM2_ERR_INVALID, &error);
	machine_close(&machine);
}

/*
 * The reference engine charges exactly what ref_create() allocates: the
 * engine structure, two copies of the chip state, the coverage, the
 * syndromes, the deviating-row bitmap, and the data and check regions
 * rounded to whole pages. The sum is written here from the allocations,
 * apart from ref_host_bytes(), so a missed allocation shows.
 */
static void
test_engine_footprint(test_context_t *context)
{
	static const struct {
		uint32_t	processors, memory_bits;
	} sizes[] = { { 32, 64 }, { 2048, 4096 }, { 65536, 1U << 20 } };
	uint64_t page = cm2_vm_page_size();

	for (size_t i = 0; i < CM2_NITEMS(sizes); i++) {
		cm2_array_params_t params = {
			.processors = sizes[i].processors,
			.memory_bits = sizes[i].memory_bits,
		};
		uint64_t chips = sizes[i].processors / 16;
		uint64_t words = chips * sizes[i].memory_bits;
		uint64_t expected = sizeof(ref_engine_t) +
		    2 * chips * sizeof(ref_chip_t) +
		    chips * CM2_ARRAY_WRITTEN_COUNT * sizeof(uint16_t) +
		    chips * sizeof(uint8_t) +
		    (sizes[i].memory_bits + 63) / 64 * sizeof(uint64_t) +
		    (words * 2 + page - 1) / page * page +
		    (words + page - 1) / page * page;
		uint64_t charged = ref_engine_ops.host_bytes(&params);

		TEST_CHECK(context, charged == expected, "%u processors, %u "
		    "bits: the engine charges %llu bytes and allocates %llu",
		    sizes[i].processors, sizes[i].memory_bits,
		    (unsigned long long)charged, (unsigned long long)expected);
	}
}

/* A store's unit: the larger of its row stride and the host page. */
static uint64_t
store_unit(uint64_t stride)
{
	uint64_t page = cm2_vm_page_size();

	return (stride > page ? stride : page);
}

/* The reservation of a store of rows at stride, in whole units. */
static uint64_t
store_reservation(uint64_t rows, uint64_t stride)
{
	uint64_t unit = store_unit(stride);

	return ((rows * stride + unit - 1) / unit * unit);
}

/* The bytes of a store's commit bitmap, one bit per unit. */
static uint64_t
store_bitmap(uint64_t rows, uint64_t stride)
{
	uint64_t units = store_reservation(rows, stride) / store_unit(stride);

	return ((units + 63) / 64 * sizeof(uint64_t));
}

/*
 * The packed engine's charge, from figures worked out by hand from the
 * packed layout rather than from packed_sizes(), and checked against an
 * engine that packed_create() builds: the words per element (a bit per
 * processor in 64-bit words, a count rounded up to even), the data row's
 * stride (P/8 bytes rounded up to a power of two of at least 16) and the
 * deviation row's (a byte per chip, rounded the same way). The heap holds
 * the engine structure, two copies of every element, the flipper masks
 * (four words per word), five scratch rows of words, a row of words for
 * the values the chips read from parts and three per-chip byte arrays; the
 * reservations hold the two stores and their bitmaps and the deviating-row
 * marks. At 49,152 processors the 6 KiB data row takes an 8 KiB stride.
 */
static void
test_packed_engine_footprint(test_context_t *context)
{
	static const struct {
		uint32_t	processors, memory_bits;
		uint32_t	words;		/* per element */
		uint32_t	data_stride;	/* bytes */
		uint32_t	deviation_stride;
	} sizes[] = {
		{ 32, 64, 2, 16, 16 },
		{ 2048, 4096, 32, 256, 128 },
		{ 49152, 64, 768, 8192, 4096 },
		{ 65536, 1U << 20, 1024, 8192, 4096 },
	};

	for (size_t i = 0; i < CM2_NITEMS(sizes); i++) {
		cm2_array_params_t params = {
			.processors = sizes[i].processors,
			.memory_bits = sizes[i].memory_bits,
			.sections = 1,
		};
		uint64_t chips = sizes[i].processors / 16;
		uint64_t rows = sizes[i].memory_bits;
		uint64_t word_bytes = (uint64_t)sizes[i].words * 8;
		uint64_t data = store_reservation(rows, sizes[i].data_stride);
		uint64_t deviation = store_reservation(rows,
		    sizes[i].deviation_stride);
		uint64_t heap = sizeof(packed_engine_t) +
		    (2 * PACKED_ELEMENT_COUNT + 4 + 5 + 1) * word_bytes +
		    3 * chips;
		uint64_t bitmaps = store_bitmap(rows, sizes[i].data_stride) +
		    store_bitmap(rows, sizes[i].deviation_stride) +
		    (rows + 63) / 64 * 8;
		uint64_t expected = heap + data + deviation + bitmaps;
		uint64_t charged = packed_engine_ops.host_bytes(&params);
		cm2_chip_kind_t *kinds;
		packed_engine_t *engine;
		void *opaque = NULL;
		cm2_error_t error;

		TEST_CHECK(context, charged == expected, "%u processors, %u "
		    "bits: the packed engine charges %llu bytes, by hand %llu",
		    sizes[i].processors, sizes[i].memory_bits,
		    (unsigned long long)charged, (unsigned long long)expected);

		kinds = calloc(chips, sizeof(*kinds));
		if (!TEST_REQUIRE(context, kinds != NULL, "out of memory"))
			return;
		params.chip_kinds = kinds;
		if (!TEST_REQUIRE_STATUS(context, packed_engine_ops.create(
		    &params, &opaque, &error), CM2_OK, &error)) {
			free(kinds);
			return;
		}
		engine = opaque;
		TEST_CHECK(context, engine->words == sizes[i].words &&
		    engine->data.stride == sizes[i].data_stride &&
		    engine->deviation.stride == sizes[i].deviation_stride &&
		    engine->data.region.size == data &&
		    engine->deviation.region.size == deviation,
		    "%u processors: the engine has %u words, strides %zu and "
		    "%zu, reservations %zu and %zu", sizes[i].processors,
		    engine->words, engine->data.stride,
		    engine->deviation.stride, engine->data.region.size,
		    engine->deviation.region.size);
		packed_engine_ops.destroy(opaque);
		free(kinds);
	}
}

/*
 * N4: the largest machine, 65,536 processors with 1 Mbit each, charges
 * its whole host memory at creation, refuses a budget one byte short and
 * releases the charge when destroyed.
 */
static void
test_create_largest(test_context_t *context)
{
	cm2_budget_limits_t limits;
	machine_t machine;
	cm2_error_t error;
	uint64_t needed;

	if (!machine_init(context, &machine, 65536,
	    CM2_ARRAY_MAX_MEMORY_BITS, 4))
		return;
	needed = array_engine_for(&machine.params)->host_bytes(
	    &machine.params);
	TEST_CHECK(context, needed >= (uint64_t)4096 *
	    CM2_ARRAY_MAX_MEMORY_BITS * 3, "the engine needs only %llu bytes",
	    (unsigned long long)needed);

	bzero(&limits, sizeof(limits));
	limits.limit[CM2_RESOURCE_HOST_MEMORY] = needed;
	cm2_budget_init(&machine.budget, &limits);
	TEST_CHECK_STATUS(context, cm2_array_create(&machine.params,
	    &machine.array, &error), CM2_ERR_BUDGET, &error);
	TEST_CHECK(context, cm2_budget_used(&machine.budget,
	    CM2_RESOURCE_HOST_MEMORY) == 0, "a refused creation charged");

	limits.limit[CM2_RESOURCE_HOST_MEMORY] = CM2_BUDGET_UNLIMITED;
	cm2_budget_init(&machine.budget, &limits);
	if (machine_create(context, &machine)) {
		uint64_t charged = cm2_budget_used(&machine.budget,
		    CM2_RESOURCE_HOST_MEMORY);

		TEST_CHECK(context, charged >= needed, "charged %llu of at "
		    "least %llu bytes", (unsigned long long)charged,
		    (unsigned long long)needed);
		limits.limit[CM2_RESOURCE_HOST_MEMORY] = charged - 1;
		cm2_array_destroy(machine.array);
		machine.array = NULL;
		TEST_CHECK(context, cm2_budget_used(&machine.budget,
		    CM2_RESOURCE_HOST_MEMORY) == 0, "destroy kept a charge");
		cm2_budget_init(&machine.budget, &limits);
		TEST_CHECK_STATUS(context, cm2_array_create(&machine.params,
		    &machine.array, &error), CM2_ERR_BUDGET, &error);
	}
	machine_close(&machine);
}

/*
 * All 256 tables over all 8 inputs: bit n of a table is its output for
 * n = 4A + 2B + F [BETA pp. 4-5]. Processor p of chip 0 gets input
 * n = p mod 8; a STORE with COND set everywhere writes the sum table's
 * output to memory and the carry table's to flag 0 [BETA p. 8].
 */
static void
test_truth_tables(test_context_t *context)
{
	const uint16_t input_a = 0xf0f0, input_b = 0xcccc, input_f = 0xaaaa;
	machine_t machine;
	cm2_error_t error;

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	(void)restore_element(&machine, CM2_ARRAY_ITEM_PLANE,
	    CM2_ARRAY_PLANE_A, 0, 0, input_a);
	(void)restore_element(&machine, CM2_ARRAY_ITEM_PLANE,
	    CM2_ARRAY_PLANE_B, 0, 0, input_b);
	(void)restore_element(&machine, CM2_ARRAY_ITEM_PLANE,
	    CM2_ARRAY_PLANE_F, 0, 0, input_f);
	(void)restore_element(&machine, CM2_ARRAY_ITEM_PLANE,
	    CM2_ARRAY_PLANE_COND, 0, 0, 0xffff);

	for (unsigned int table = 0; table < 256; table++) {
		cm2_bundle_t store = bundle_of(ARRAY_OP_STORE, 0, table % 64,
		    1);
		uint16_t expected_sum = 0, expected_carry = 0;
		uint8_t carry_table = (uint8_t)(255 - table);

		for (unsigned int p = 0; p < 16; p++) {
			unsigned int n = p % 8;

			expected_sum |= (uint16_t)(((table >> n) & 1) << p);
			expected_carry |=
			    (uint16_t)(((carry_table >> n) & 1) << p);
		}
		(void)restore_element(&machine, CM2_ARRAY_ITEM_SECTION,
		    CM2_ARRAY_SECTION_ALU_SUM, 0, 0, table);
		(void)restore_element(&machine, CM2_ARRAY_ITEM_SECTION,
		    CM2_ARRAY_SECTION_ALU_CARRY, 0, 0, carry_table);
		if (!TEST_REQUIRE_STATUS(context, issue(&machine, &store,
		    &error), CM2_OK, &error))
			break;
		TEST_CHECK(context, read_element(&machine,
		    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, 0,
		    table % 64) == expected_sum, "sum table 0x%02x", table);
		TEST_CHECK(context, read_element(&machine,
		    CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_FLAG0, 0, 0) ==
		    expected_carry, "carry table 0x%02x", carry_table);
	}
	machine_close(&machine);
}

/*
 * The write funnel: a full write stores the chips' check bits G(D); a
 * write of one half stores the other half as it was and the check bits of
 * the word the chips drive (inference partial-write) [BETA pp. 9, 21].
 */
static void
test_write_funnel(test_context_t *context)
{
	static const struct {
		uint8_t		we_cntl;
		bool		odd;
		bool		pmode;
		uint16_t	stored;		/* data after the write */
	} shapes[] = {
		{ 1, false, false, 0x1234 },
		{ 1, false, true, 0x1234 },
		{ 2, true, false, 0xab34 },	/* WE LO */
		{ 2, false, false, 0x12cd },	/* WE HI */
		{ 2, true, true, 0xab34 },
		{ 2, false, true, 0x12cd },
	};
	machine_t machine;
	cm2_error_t error;

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	for (size_t i = 0; i < CM2_NITEMS(shapes); i++) {
		uint16_t instr = shapes[i].pmode ? 0x8007 : 0x0007;
		cm2_bundle_t store = bundle_of(ARRAY_OP_STORE, instr,
		    (uint32_t)i, shapes[i].we_cntl);
		uint8_t expected_check = ecc_mode_check_bits(0x1234,
		    shapes[i].pmode);

		set_odd(&store, shapes[i].odd);
		(void)restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
		    CM2_ARRAY_MEMORY_DATA, 0, (uint32_t)i, 0xabcd);
		(void)restore_element(&machine, CM2_ARRAY_ITEM_PLANE,
		    CM2_ARRAY_PLANE_C, 0, 0, 0x1234);
		if (!TEST_REQUIRE_STATUS(context, issue(&machine, &store,
		    &error), CM2_OK, &error))
			break;
		TEST_CHECK(context, read_element(&machine,
		    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, 0,
		    (uint32_t)i) == shapes[i].stored &&
		    read_element(&machine, CM2_ARRAY_ITEM_MEMORY,
		    CM2_ARRAY_MEMORY_CHECK, 0, (uint32_t)i) == expected_check,
		    "shape %zu stored 0x%04llx check 0x%02llx", i,
		    (unsigned long long)read_element(&machine,
		    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, 0,
		    (uint32_t)i), (unsigned long long)read_element(&machine,
		    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_CHECK, 0,
		    (uint32_t)i));
	}
	TEST_CHECK(context, recorded(&machine, CM2_INFERENCE_PARTIAL_WRITE),
	    "partial-write not recorded");
	machine_close(&machine);
}

/*
 * The flipper-identity fixture: 2,048 processors, two 1,024-processor
 * blocks of 64 chips, four chips to a 64-bit word. Chip 0 shares block 0
 * with each flipped chip of the cases but not a word; block 1 stays at
 * the identity.
 */
#define FLIP_FIXTURE_PROCESSORS	2048
#define FLIP_FIXTURE_RESTORED	0	/* FORWARD, then the identity */
#define FLIP_FIXTURE_STORE_ROW	1
#define FLIP_FIXTURE_RUG_ROW	2

/* FORWARD: pin p receives processor (p + 15) mod 16 [BETA Table III]. */
#define FORWARD_FLIP0		0x55ff
#define FORWARD_FLIP1		0x0111

/* A different A word in every chip, none of them rotation-invariant. */
static uint16_t
flip_fixture_a(uint32_t chip)
{
	return ((uint16_t)(0x1234 ^ chip * 0x0101));
}

/* One restore of the fixture, which must succeed. */
static bool
flip_fixture_restore(test_context_t *context, machine_t *machine,
    cm2_array_item_kind_t kind, uint32_t field, uint32_t chip,
    uint64_t value)
{
	cm2_array_item_t item = item_of(kind, field, chip, 0);
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, cm2_array_restore(machine->array,
	    &item, value, &error), CM2_OK, &error));
}

/*
 * The fixture under fastpaths: A from flip_fixture_a(), COND 1 everywhere
 * and ALU-SUM 0xf0, so a STORE's sum is A. The flipped chip holds
 * FORWARD; chip 0 holds FORWARD and is then restored to the identity, so
 * the last restore rederives only chip 0's word, and the flipped chip is
 * left the one chip of block 0 out of the identity. On the packed engine
 * block 0's identity flag is then clear and block 1's set.
 */
static bool
flip_fixture_open(test_context_t *context, machine_t *machine,
    cm2_fastpath_set_t fastpaths, uint32_t flipped_chip)
{
	const struct {
		uint32_t	chip;
		uint32_t	field;
		uint16_t	value;
	} flips[] = {
		{ flipped_chip, CM2_ARRAY_CHIP_FLIP0, FORWARD_FLIP0 },
		{ flipped_chip, CM2_ARRAY_CHIP_FLIP1, FORWARD_FLIP1 },
		{ FLIP_FIXTURE_RESTORED, CM2_ARRAY_CHIP_FLIP0, FORWARD_FLIP0 },
		{ FLIP_FIXTURE_RESTORED, CM2_ARRAY_CHIP_FLIP1, FORWARD_FLIP1 },
		{ FLIP_FIXTURE_RESTORED, CM2_ARRAY_CHIP_FLIP0, 0 },
		{ FLIP_FIXTURE_RESTORED, CM2_ARRAY_CHIP_FLIP1, 0 },
	};

	if (!machine_init(context, machine, FLIP_FIXTURE_PROCESSORS, 64, 1))
		return (false);
	machine->params.fastpaths = fastpaths;
	if (!machine_create(context, machine))
		return (false);

	for (uint32_t chip = 0; chip < FLIP_FIXTURE_PROCESSORS / 16; chip++) {
		if (!flip_fixture_restore(context, machine,
		    CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_A, chip,
		    flip_fixture_a(chip)) ||
		    !flip_fixture_restore(context, machine,
		    CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_COND, chip, 0xffff))
			return (false);
	}
	if (!flip_fixture_restore(context, machine, CM2_ARRAY_ITEM_SECTION,
	    CM2_ARRAY_SECTION_ALU_SUM, 0, 0xf0))
		return (false);
	for (size_t i = 0; i < CM2_NITEMS(flips); i++) {
		if (!flip_fixture_restore(context, machine, CM2_ARRAY_ITEM_CHIP,
		    flips[i].field, flips[i].chip, flips[i].value))
			return (false);
	}

	if (machine->array->engine_ops == &packed_engine_ops) {
		const packed_engine_t *engine = machine->array->engine;

		TEST_CHECK(context, !engine->flip_identity[0] &&
		    engine->flip_identity[1], "chip %u flipped: block 0 at the "
		    "identity %d, block 1 %d", flipped_chip,
		    (int)engine->flip_identity[0],
		    (int)engine->flip_identity[1]);
	}
	return (true);
}

/*
 * A STORE of the sum A and a RUG-R-C, which both drive flip(A) to memory,
 * store on every chip what the reference engine stores: in block 1,
 * whose flippers are all at the identity, and in block 0, whose one chip
 * out of the identity is chip 40 in one case and chip 63, the block's
 * last, in the other. Chip 0's restore to the identity is the block's
 * last flip-register change, so a flag derived from the restored word
 * alone, for its block or its section, would leave the flipped chip's
 * words unflipped.
 */
static void
test_flip_identity_results(test_context_t *context)
{
	static const uint32_t flipped_chips[] = { 40, 63 };
	static const uint32_t rows[] = {
		FLIP_FIXTURE_STORE_ROW, FLIP_FIXTURE_RUG_ROW,
	};
	uint16_t rug_r_c = (uint16_t)(ARRAY_RUG_R_C | RUG_REG_SINK << 4);
	cm2_bundle_t store = bundle_of(ARRAY_OP_STORE, 0,
	    FLIP_FIXTURE_STORE_ROW, 1);
	cm2_bundle_t rug_read = bundle_of(ARRAY_OP_RUG, rug_r_c,
	    FLIP_FIXTURE_RUG_ROW, 1);

	for (size_t i = 0; i < CM2_NITEMS(flipped_chips); i++) {
		uint32_t flipped_chip = flipped_chips[i];
		machine_t machine, reference;
		machine_t *both[2] = { &machine, &reference };
		uint64_t flipped;
		cm2_error_t error;

		if (!flip_fixture_open(context, &machine, context->fastpaths,
		    flipped_chip))
			return;
		if (!flip_fixture_open(context, &reference,
		    cm2_fastpath_set_none(), flipped_chip)) {
			machine_close(&machine);
			return;
		}

		for (size_t m = 0; m < CM2_NITEMS(both); m++) {
			TEST_CHECK_STATUS(context, issue(both[m], &store,
			    &error), CM2_OK, &error);
			TEST_CHECK_STATUS(context, issue(both[m], &rug_read,
			    &error), CM2_OK, &error);
		}

		for (uint32_t chip = 0; chip < FLIP_FIXTURE_PROCESSORS / 16;
		    chip++) {
			for (size_t r = 0; r < CM2_NITEMS(rows); r++) {
				uint64_t stored = read_element(&machine,
				    CM2_ARRAY_ITEM_MEMORY,
				    CM2_ARRAY_MEMORY_DATA, chip, rows[r]);
				uint64_t expected = read_element(&reference,
				    CM2_ARRAY_ITEM_MEMORY,
				    CM2_ARRAY_MEMORY_DATA, chip, rows[r]);

				TEST_CHECK(context, stored == expected,
				    "chip %u flipped: chip %u row %u: stored "
				    "0x%04llx, the reference engine 0x%04llx",
				    flipped_chip, chip, rows[r],
				    (unsigned long long)stored,
				    (unsigned long long)expected);
			}
		}

		/* The case is not vacuous: the flipper changed the word. */
		flipped = read_element(&reference, CM2_ARRAY_ITEM_MEMORY,
		    CM2_ARRAY_MEMORY_DATA, flipped_chip,
		    FLIP_FIXTURE_STORE_ROW);
		TEST_CHECK(context, flipped != flip_fixture_a(flipped_chip),
		    "chip %u stored its A word 0x%04llx unflipped",
		    flipped_chip, (unsigned long long)flipped);
		machine_close(&machine);
		machine_close(&reference);
	}
}

/*
 * The flipper-identity-flags oracle. A machine of one of the shapes runs
 * random flip-register changes while the test keeps the registers it
 * should hold; after each change every block's flag must equal a scan of
 * its words' masks, and the model's answer: every chip of the block with
 * Flip0 and Flip1 both 0.
 */
#define FLIP_ORACLE_MAX_CHIPS	512
#define FLIP_ORACLE_EPISODES	3	/* fresh machines per shape */
#define FLIP_ORACLE_CHANGES	24	/* random changes per machine */

typedef struct flip_oracle_shape {
	uint32_t	processors;
	uint32_t	sections;
	uint32_t	shards;		/* 0: the default */
} flip_oracle_shape_t;

/* The two flip registers, as RUG registers and as chip fields. */
static const struct {
	uint8_t			reg;
	cm2_array_chip_field_t	field;
} flip_registers[2] = {
	{ RUG_REG_FLIP0, CM2_ARRAY_CHIP_FLIP0 },
	{ RUG_REG_FLIP1, CM2_ARRAY_CHIP_FLIP1 },
};

typedef struct flip_oracle {
	test_context_t		*context;
	const flip_oracle_shape_t *shape;
	uint64_t		 seed;
	machine_t		 machine;
	array_gen_random_t	 random;
	uint32_t		 chips;
	uint32_t		 chips_per_section;
	/* What the machine should hold: each flip register, and C. */
	uint16_t		 flip[2][FLIP_ORACLE_MAX_CHIPS];
	uint16_t		 c[FLIP_ORACLE_MAX_CHIPS];
} flip_oracle_t;

static bool
flip_oracle_open(flip_oracle_t *oracle, test_context_t *context,
    const flip_oracle_shape_t *shape, uint64_t seed)
{
	bzero(oracle, sizeof(*oracle));
	oracle->context = context;
	oracle->shape = shape;
	oracle->seed = seed;
	oracle->chips = shape->processors / 16;
	oracle->chips_per_section = oracle->chips / shape->sections;
	array_gen_seed(&oracle->random, seed);
	if (!TEST_REQUIRE(context, oracle->chips <= FLIP_ORACLE_MAX_CHIPS,
	    "%u chips do not fit the oracle", oracle->chips))
		return (false);
	if (!machine_init(context, &oracle->machine, shape->processors, 64,
	    shape->sections))
		return (false);
	oracle->machine.params.shards = shape->shards;
	return (machine_create(context, &oracle->machine));
}

/* Whether the model holds every chip of the block at the identity. */
static bool
flip_oracle_model_identity(const flip_oracle_t *oracle, uint32_t block)
{
	uint32_t first_chip = block * ARRAY_BLOCK_CHIPS;
	uint32_t end_chip = first_chip + ARRAY_BLOCK_CHIPS;

	if (end_chip > oracle->chips)
		end_chip = oracle->chips;
	for (uint32_t chip = first_chip; chip < end_chip; chip++) {
		if (oracle->flip[0][chip] != 0 || oracle->flip[1][chip] != 0)
			return (false);
	}
	return (true);
}

/* Whether every mask of the block's words is 0, by the test's own scan. */
static bool
flip_oracle_masks_zero(const packed_engine_t *engine, uint32_t block)
{
	uint32_t first_word = block * PACKED_BLOCK_WORDS;
	uint32_t end_word = first_word + PACKED_BLOCK_WORDS;

	if (end_word > engine->used_words)
		end_word = engine->used_words;
	for (uint32_t w = first_word; w < end_word; w++) {
		for (int stage = 0; stage < 4; stage++) {
			if (engine->flip_masks[w][stage] != 0)
				return (false);
		}
	}
	return (true);
}

/* After the queued bundles drain, every block's flag against both. */
static void
flip_oracle_check(flip_oracle_t *oracle, const char *after)
{
	const packed_engine_t *engine = oracle->machine.array->engine;
	cm2_array_view_t view;
	cm2_error_t error;

	TEST_CHECK_STATUS(oracle->context, cm2_array_observe(
	    oracle->machine.array, CM2_ARRAY_NOW, &view, &error), CM2_OK,
	    &error);
	for (uint32_t b = 0; b < array_block_count(oracle->chips); b++) {
		bool flag = engine->flip_identity[b];
		bool masks_zero = flip_oracle_masks_zero(engine, b);
		bool model = flip_oracle_model_identity(oracle, b);

		TEST_CHECK(oracle->context, flag == masks_zero &&
		    flag == model, "%u processors, %u shards, seed %llu, "
		    "after %s: block %u's flag %d, its masks zero %d, the "
		    "model at the identity %d", oracle->shape->processors,
		    oracle->shape->shards, (unsigned long long)oracle->seed,
		    after, b, (int)flag, (int)masks_zero, (int)model);
	}
}

/* 0, the identity, or a random register value, each half the time. */
static uint16_t
flip_oracle_value(flip_oracle_t *oracle)
{
	if (array_gen_one_in(&oracle->random, 2))
		return (0);
	return ((uint16_t)array_gen_next(&oracle->random));
}

static void
flip_oracle_set_c(flip_oracle_t *oracle, uint32_t chip, uint16_t value)
{
	if (oracle->c[chip] == value)
		return;
	(void)restore_element(&oracle->machine, CM2_ARRAY_ITEM_PLANE,
	    CM2_ARRAY_PLANE_C, chip, 0, value);
	oracle->c[chip] = value;
}

static void
flip_oracle_restore(flip_oracle_t *oracle, uint32_t chip, int flip_reg,
    uint16_t value)
{
	(void)restore_element(&oracle->machine, CM2_ARRAY_ITEM_CHIP,
	    flip_registers[flip_reg].field, chip, 0, value);
	oracle->flip[flip_reg][chip] = value;
}

/*
 * A RUG-W-C of one flip register clocking a random set of sections: each
 * chip of those sections writes its C. C holds every chip's current value
 * but for one to three random chips, each given 0 or a random value; a
 * chosen chip of an unclocked section keeps its register.
 */
static void
flip_oracle_write(flip_oracle_t *oracle)
{
	int flip_reg = (int)array_gen_below(&oracle->random, 2);
	uint32_t sections = oracle->shape->sections;
	uint8_t clocked = (uint8_t)(1 + array_gen_below(&oracle->random,
	    (1U << sections) - 1));
	uint32_t changed = 1 + array_gen_below(&oracle->random, 3);
	uint16_t rug_w_c = instr_put(0, INSTR_RUG_REG,
	    flip_registers[flip_reg].reg);
	cm2_bundle_t write = bundle_of(ARRAY_OP_RUG, rug_w_c, 0, 0);
	cm2_error_t error;

	for (uint32_t chip = 0; chip < oracle->chips; chip++)
		flip_oracle_set_c(oracle, chip, oracle->flip[flip_reg][chip]);
	for (uint32_t i = 0; i < changed; i++) {
		uint32_t chip = array_gen_below(&oracle->random, oracle->chips);

		flip_oracle_set_c(oracle, chip, flip_oracle_value(oracle));
	}

	/* The records of the sections outside the mask are zero. */
	for (uint32_t s = 0; s < sections; s++) {
		if ((clocked >> s & 1) == 0)
			bzero(&write.section[s], sizeof(write.section[s]));
	}
	write.clocked = clocked;
	cm2_bundle_set_one_group(&write);
	TEST_CHECK_STATUS(oracle->context, issue(&oracle->machine, &write,
	    &error), CM2_OK, &error);
	for (uint32_t chip = 0; chip < oracle->chips; chip++) {
		uint32_t section = chip / oracle->chips_per_section;

		if ((clocked >> section & 1) != 0)
			oracle->flip[flip_reg][chip] = oracle->c[chip];
	}
	flip_oracle_check(oracle, "a RUG write");
}

/*
 * Restore every chip of a random block to the identity, one register at
 * a time, checking after each: the last restore returns the block's last
 * chip out of the identity to it. Then restore one random chip of the
 * block, now all at the identity, away from it.
 */
static void
flip_oracle_clear_block(flip_oracle_t *oracle)
{
	uint32_t block = array_gen_below(&oracle->random,
	    array_block_count(oracle->chips));
	uint32_t first_chip = block * ARRAY_BLOCK_CHIPS;
	uint32_t end_chip = first_chip + ARRAY_BLOCK_CHIPS;
	uint32_t chip;
	int flip_reg;

	if (end_chip > oracle->chips)
		end_chip = oracle->chips;
	for (chip = first_chip; chip < end_chip; chip++) {
		for (flip_reg = 0; flip_reg < 2; flip_reg++) {
			if (oracle->flip[flip_reg][chip] == 0)
				continue;
			flip_oracle_restore(oracle, chip, flip_reg, 0);
			flip_oracle_check(oracle, "a restore to the identity");
		}
	}

	chip = first_chip + array_gen_below(&oracle->random,
	    end_chip - first_chip);
	flip_reg = (int)array_gen_below(&oracle->random, 2);
	flip_oracle_restore(oracle, chip, flip_reg,
	    (uint16_t)(1 + array_gen_below(&oracle->random, 0xffff)));
	flip_oracle_check(oracle, "a restore away from the identity");
}

/*
 * One bundle in which section 0 writes Flip0 with random nonzero values
 * while section 1 writes the status register with pin-test-p set, a
 * modeled stop. Block 0's chips are first restored to the identity, so
 * the write would clear block 0's flag if it were kept. The stop discards
 * the whole step: the flags, the masks and every chip's Flip0 keep what
 * the model holds.
 */
static void
flip_oracle_discarded_write(flip_oracle_t *oracle)
{
	uint16_t write_flip0 = instr_put(0, INSTR_RUG_REG, RUG_REG_FLIP0);
	uint16_t write_status = instr_put(0, INSTR_RUG_REG, RUG_REG_STATUS);
	cm2_bundle_t write = bundle_of(ARRAY_OP_RUG, write_flip0, 0, 0);
	uint32_t section1_chip = oracle->chips_per_section;
	cm2_error_t error;

	for (uint32_t chip = 0; chip < ARRAY_BLOCK_CHIPS; chip++) {
		for (int flip_reg = 0; flip_reg < 2; flip_reg++) {
			if (oracle->flip[flip_reg][chip] != 0)
				flip_oracle_restore(oracle, chip, flip_reg, 0);
		}
	}
	flip_oracle_check(oracle, "block 0's restores to the identity");

	for (uint32_t chip = 0; chip < oracle->chips_per_section; chip++)
		flip_oracle_set_c(oracle, chip,
		    (uint16_t)(1 + array_gen_below(&oracle->random, 0xffff)));
	/* Bit 1 of the status register is pin-test-p. */
	flip_oracle_set_c(oracle, section1_chip, 0x0002);
	clock_all(&oracle->machine, &write);
	write.section[1].fields.instr = write_status;

	TEST_CHECK_STATUS(oracle->context, issue(&oracle->machine, &write,
	    &error), CM2_OK, &error);
	flip_oracle_check(oracle, "a write a stop discards");
	TEST_CHECK(oracle->context, cm2_array_run_state(
	    oracle->machine.array) == CM2_ARRAY_STOPPED,
	    "seed %llu: the pin-test write left the array %d",
	    (unsigned long long)oracle->seed,
	    (int)cm2_array_run_state(oracle->machine.array));
	for (uint32_t chip = 0; chip < oracle->chips; chip++) {
		uint64_t flip0 = read_element(&oracle->machine,
		    CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_FLIP0, chip, 0);

		TEST_CHECK(oracle->context, flip0 == oracle->flip[0][chip],
		    "seed %llu: after the discarded write chip %u's Flip0 is "
		    "0x%04llx, the model 0x%04x",
		    (unsigned long long)oracle->seed, chip,
		    (unsigned long long)flip0, oracle->flip[0][chip]);
	}
}

/* One random change: half of them RUG writes, a quarter each the others. */
static void
flip_oracle_random_change(flip_oracle_t *oracle)
{
	uint32_t kind = array_gen_below(&oracle->random, 4);
	uint32_t chip;
	int flip_reg;

	if (kind < 2) {
		flip_oracle_write(oracle);
		return;
	}
	if (kind == 2) {
		chip = array_gen_below(&oracle->random, oracle->chips);
		flip_reg = (int)array_gen_below(&oracle->random, 2);
		flip_oracle_restore(oracle, chip, flip_reg,
		    flip_oracle_value(oracle));
		flip_oracle_check(oracle, "a random restore");
		return;
	}
	flip_oracle_clear_block(oracle);
}

/*
 * The flags follow every way the flip registers change: RUG writes of
 * random and identity values, clocking some sections or all; restores
 * of random values, a restore that returns a block's last chip to the
 * identity and one that takes a chip of an identity block away from it;
 * and, in a machine of two sections, a write a stop discards. Shapes: 96
 * processors, whose one block is partial, and 8,192 in two sections,
 * with the default shards and with eight. The array has no parallel path
 * yet, so the eight-shard shape runs the serial path; it covers the
 * parallel path once that exists.
 */
static void
test_flip_identity_flags(test_context_t *context)
{
	static const flip_oracle_shape_t shapes[] = {
		{ .processors = 96, .sections = 1, .shards = 0 },
		{ .processors = 8192, .sections = 2, .shards = 0 },
		{ .processors = 8192, .sections = 2, .shards = 8 },
	};
	flip_oracle_t oracle;

	if (!cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_ARRAY_PACKED))
		return;		/* the flags are the packed engine's */
	for (size_t s = 0; s < CM2_NITEMS(shapes); s++) {
		for (uint64_t episode = 0; episode < FLIP_ORACLE_EPISODES;
		    episode++) {
			if (!flip_oracle_open(&oracle, context, &shapes[s],
			    16 * s + episode + 1))
				return;
			flip_oracle_check(&oracle, "creation");
			for (int i = 0; i < FLIP_ORACLE_CHANGES; i++)
				flip_oracle_random_change(&oracle);
			if (shapes[s].sections > 1)
				flip_oracle_discarded_write(&oracle);
			machine_close(&oracle.machine);
		}
	}
}

/*
 * array_write_may_deviate() against the funnel's result: a write it
 * calls clean leaves a word with zero deviation on every chip.
 */
static void
test_may_deviate(test_context_t *context)
{
	static const uint8_t ops[] = { ARRAY_OP_STORE, ARRAY_OP_RUG };
	machine_t machine;
	cm2_error_t error;
	uint32_t row = 0;

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	(void)restore_element(&machine, CM2_ARRAY_ITEM_PLANE,
	    CM2_ARRAY_PLANE_C, 0, 0, 0x5a3c);
	(void)restore_element(&machine, CM2_ARRAY_ITEM_PLANE,
	    CM2_ARRAY_PLANE_A, 0, 0, 0x0ff0);
	for (size_t o = 0; o < CM2_NITEMS(ops); o++) {
		for (unsigned int shape = 0; shape < 8; shape++) {
			uint8_t we = (shape & 1) != 0 ? 2 : 1;
			bool odd = (shape & 2) != 0, pmode = (shape & 4) != 0;
			uint16_t instr = ops[o] == ARRAY_OP_STORE ? 0x0007 :
			    (uint16_t)(ARRAY_RUG_R_C | RUG_REG_SINK << 4);
			cm2_bundle_t write;
			array_cycle_t cycle;
			array_stop_t stop = { .reason = ARRAY_STOP_NONE };
			uint16_t data;
			uint8_t check;
			bool deviates;

			if (pmode)
				instr |= 0x8000;
			write = bundle_of(ops[o], instr, row, we);
			set_odd(&write, odd);
			array_decode(&machine.params, &write.section[0].fields,
			    &cycle, &stop);
			deviates = array_write_may_deviate(&cycle, pmode);
			(void)restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
			    CM2_ARRAY_MEMORY_DATA, 0, row, 0xffff);
			if (!TEST_REQUIRE_STATUS(context, issue(&machine,
			    &write, &error), CM2_OK, &error))
				break;
			data = (uint16_t)read_element(&machine,
			    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, 0,
			    row);
			check = (uint8_t)read_element(&machine,
			    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_CHECK, 0,
			    row);
			if (!deviates)
				TEST_CHECK(context, check ==
				    ecc_check_bits(data), "op %u shape %u: "
				    "called clean, stored 0x%04x check 0x%02x",
				    ops[o], shape, data, check);
			TEST_CHECK(context, deviates == (pmode || we == 2),
			    "op %u shape %u: may deviate %d", ops[o], shape,
			    deviates);
			row++;
		}
	}
	machine_close(&machine);
}

/*
 * array_write_may_deviate() with a part on the lanes: a full write that
 * a part drives whole, check lanes included, under ecc_check_lanes is
 * clean in any chip mode, since every lane it writes carries E of its
 * data and a second driver of any lane stops the bundle (bus-conflict);
 * one that drives without ecc_check_lanes, drives only the data lanes or
 * only may drive the lanes is suspect, and so is a half-word write
 * whoever drives it.
 */
static void
test_may_deviate_parts(test_context_t *context)
{
	static const struct {
		uint8_t	drives, may_drive, we;
		bool	ecc, deviates;
	} cases[] = {
		{ ARRAY_BUS_MEMORY, 0, 1, true, false },
		{ ARRAY_BUS_MEMORY, 0, 1, false, true },
		{ ARRAY_BUS_LO | ARRAY_BUS_HI, 0, 1, true, true },
		{ 0, ARRAY_BUS_MEMORY, 1, true, true },
		{ ARRAY_BUS_MEMORY, 0, 2, true, true },
	};
	machine_t machine;

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		cm2_bundle_t write = bundle_of(ARRAY_OP_NOP, 0, 0, cases[i].we);
		array_stop_t stop = { .reason = ARRAY_STOP_NONE };
		array_part_cycle_t *slot;
		array_cycle_t cycle;

		array_decode(&machine.params, &write.section[0].fields, &cycle,
		    &stop);
		slot = &cycle.parts.slot[CM2_ARRAY_PART_SPRINT];
		slot->acts = true;
		slot->action.drives = cases[i].drives;
		slot->action.may_drive = cases[i].may_drive;
		slot->action.ecc_check_lanes = cases[i].ecc;
		for (int parity = 0; parity < 2; parity++)
			TEST_CHECK(context, array_write_may_deviate(&cycle,
			    parity != 0) == cases[i].deviates, "case %zu, "
			    "parity %d: may deviate %d", i, parity,
			    (int)array_write_may_deviate(&cycle, parity != 0));
	}
	machine_close(&machine);
}

static uint64_t	counter_of(const cm2_array_t *array,
		    cm2_array_counter_t field);
static cm2_status_t	issue_and_run(cm2_array_t *array,
			    const cm2_bundle_t *bundle, cm2_error_t *error);

/*
 * The rows of the stored-words test: clean words, words whose check bits
 * deviate, words a STORE wrote in parity mode, and the machine's last
 * row, in a unit of both stores that no write commits.
 */
typedef enum stored_row {
	STORED_ROW_CLEAN,
	STORED_ROW_DEVIATING,
	STORED_ROW_PARITY,
	STORED_ROW_UNCOMMITTED,
	STORED_ROW_COUNT
} stored_row_t;

static const char *const stored_row_names[] = {
	[STORED_ROW_CLEAN] = "clean", [STORED_ROW_DEVIATING] = "deviating",
	[STORED_ROW_PARITY] = "parity-written",
	[STORED_ROW_UNCOMMITTED] = "uncommitted",
};

/* Entries on each side of the machine's chips in the output arrays. */
#define STORED_GUARD		8
#define STORED_DATA_PATTERN	0xa5a5
#define STORED_CHECK_PATTERN	0xc5	/* high bits set: never a check */

/*
 * The fixture of one shape: a machine on each engine holding the same
 * words, and what each chip of each row was given, the test's own
 * oracle beside the array's read.
 */
typedef struct stored_fixture {
	machine_t	 engines[2];	/* [0] packed, [1] reference */
	uint32_t	 rows[STORED_ROW_COUNT];
	uint16_t	*data[STORED_ROW_COUNT];	/* per chip */
	uint8_t		*check[STORED_ROW_COUNT];
	uint32_t	 chips;
} stored_fixture_t;

static void
stored_fixture_close(stored_fixture_t *fixture)
{
	for (int e = 0; e < 2; e++)
		machine_close(&fixture->engines[e]);
	for (int r = 0; r < STORED_ROW_COUNT; r++) {
		free(fixture->data[r]);
		free(fixture->check[r]);
	}
}

/*
 * Give both machines the same words: random clean words and random words
 * with random check bits by restore, a parity-mode STORE of a random C
 * plane, and nothing in the last row. The expected words go into the
 * fixture.
 */
static bool
stored_fixture_fill(test_context_t *context, stored_fixture_t *fixture,
    uint64_t seed)
{
	array_gen_random_t random;
	cm2_bundle_t store;
	cm2_error_t error;

	array_gen_seed(&random, seed);
	store = bundle_of(ARRAY_OP_STORE, 0x8007,
	    fixture->rows[STORED_ROW_PARITY], 1);
	clock_all(&fixture->engines[0], &store);
	for (uint32_t chip = 0; chip < fixture->chips; chip++) {
		uint16_t clean = (uint16_t)array_gen_next(&random);
		uint16_t deviating = (uint16_t)array_gen_next(&random);
		uint8_t check = (uint8_t)(array_gen_next(&random) &
		    ECC_CHECK_MASK);
		uint16_t stored = (uint16_t)array_gen_next(&random);

		if (check == ecc_check_bits(deviating))
			check ^= 0x01;
		fixture->data[STORED_ROW_CLEAN][chip] = clean;
		fixture->check[STORED_ROW_CLEAN][chip] = ecc_check_bits(clean);
		fixture->data[STORED_ROW_DEVIATING][chip] = deviating;
		fixture->check[STORED_ROW_DEVIATING][chip] = check;
		fixture->data[STORED_ROW_PARITY][chip] = stored;
		fixture->check[STORED_ROW_PARITY][chip] =
		    ecc_mode_check_bits(stored, true);
		fixture->data[STORED_ROW_UNCOMMITTED][chip] = 0;
		fixture->check[STORED_ROW_UNCOMMITTED][chip] =
		    ecc_check_bits(0);
		for (int e = 0; e < 2; e++) {
			machine_t *machine = &fixture->engines[e];

			for (int r = STORED_ROW_CLEAN;
			    r <= STORED_ROW_DEVIATING; r++) {
				if (restore_element(machine,
				    CM2_ARRAY_ITEM_MEMORY,
				    CM2_ARRAY_MEMORY_DATA, chip,
				    fixture->rows[r], fixture->data[r][chip]) !=
				    CM2_OK ||
				    restore_element(machine,
				    CM2_ARRAY_ITEM_MEMORY,
				    CM2_ARRAY_MEMORY_CHECK, chip,
				    fixture->rows[r],
				    fixture->check[r][chip]) != CM2_OK)
					return (TEST_REQUIRE(context, false,
					    "chip %u: a memory restore failed",
					    chip));
			}
			if (restore_element(machine, CM2_ARRAY_ITEM_PLANE,
			    CM2_ARRAY_PLANE_C, chip, 0, stored) != CM2_OK)
				return (TEST_REQUIRE(context, false, "chip %u: "
				    "the C restore failed", chip));
		}
	}
	for (int e = 0; e < 2; e++) {
		if (!TEST_REQUIRE_STATUS(context, issue(&fixture->engines[e],
		    &store, &error), CM2_OK, &error) ||
		    !TEST_REQUIRE(context, read_element(&fixture->engines[e],
		    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, 0, 0) !=
		    UINT64_MAX, "the parity-mode STORE did not drain"))
			return (false);
	}
	return (true);
}

/*
 * One shape's fixture: memory_bits rows, the last of them in a unit of
 * its own in both of the packed engine's stores at these shapes.
 */
static bool
stored_fixture_open(test_context_t *context, stored_fixture_t *fixture,
    uint32_t processors, uint32_t sections, uint32_t memory_bits,
    cm2_fastpath_set_t fastpaths)
{
	cm2_fastpath_set_t sets[2] = {
		fastpaths,
		cm2_fastpath_set_without(fastpaths, CM2_FASTPATH_ARRAY_PACKED),
	};
	const array_engine_ops_t *expected[2] = {
		&packed_engine_ops, &ref_engine_ops,
	};

	bzero(fixture, sizeof(*fixture));
	fixture->chips = processors / 16;
	fixture->rows[STORED_ROW_CLEAN] = 1;
	fixture->rows[STORED_ROW_DEVIATING] = 2;
	fixture->rows[STORED_ROW_PARITY] = 3;
	fixture->rows[STORED_ROW_UNCOMMITTED] = memory_bits - 1;
	for (int r = 0; r < STORED_ROW_COUNT; r++) {
		fixture->data[r] = calloc(fixture->chips, sizeof(uint16_t));
		fixture->check[r] = calloc(fixture->chips, sizeof(uint8_t));
		if (!TEST_REQUIRE(context, fixture->data[r] != NULL &&
		    fixture->check[r] != NULL, "out of memory"))
			return (false);
	}
	for (int e = 0; e < 2; e++) {
		machine_t *machine = &fixture->engines[e];

		if (!machine_init(context, machine, processors, memory_bits,
		    sections))
			return (false);
		machine->params.fastpaths = sets[e];
		if (!machine_create(context, machine))
			return (false);
		if (!TEST_REQUIRE(context, machine->array->engine_ops ==
		    expected[e], "%u processors: engine %d is the %s engine",
		    processors, e, machine->array->engine_ops->name))
			return (false);
	}
	return (stored_fixture_fill(context, fixture,
	    UINT64_C(0x5703ed0000000000) + processors));
}

/*
 * One call of an engine's stored_words() over the chips of section s, at
 * the rows cycle names, into arrays of the machine's chips with guards
 * on both sides. Every entry outside the section's chips, the guards
 * among them, must keep its pattern, and every check entry inside must
 * have its two high bits clear. The entries go to data and check, one
 * per chip of the machine.
 */
static void
stored_words_call(test_context_t *context, machine_t *machine, uint32_t s,
    const array_cycle_t *cycle, const char *what, uint16_t *data,
    uint8_t *check)
{
	cm2_array_t *array = machine->array;
	uint32_t total = array->chips + 2 * STORED_GUARD;
	uint16_t guarded_data[CM2_ARRAY_MAX_PROCESSORS / 16 +
	    2 * STORED_GUARD];
	uint8_t guarded_check[CM2_ARRAY_MAX_PROCESSORS / 16 +
	    2 * STORED_GUARD];
	uint32_t first, end, wrong = 0, first_wrong = 0;

	for (uint32_t i = 0; i < total; i++) {
		guarded_data[i] = STORED_DATA_PATTERN;
		guarded_check[i] = STORED_CHECK_PATTERN;
	}
	array_range_chips(array, array_section_range(array, s), &first, &end);
	array->engine_ops->stored_words(array->engine, &array->step, cycle,
	    first, end, guarded_data + STORED_GUARD,
	    guarded_check + STORED_GUARD);

	for (uint32_t i = 0; i < total; i++) {
		bool inside = i >= first + STORED_GUARD &&
		    i < end + STORED_GUARD;
		bool kept = guarded_data[i] == STORED_DATA_PATTERN &&
		    guarded_check[i] == STORED_CHECK_PATTERN;

		if (inside ? (guarded_check[i] & ~ECC_CHECK_MASK) == 0 :
		    kept)
			continue;
		if (wrong++ == 0)
			first_wrong = i;
	}
	TEST_CHECK(context, wrong == 0, "%s engine, %u processors, section "
	    "%u, %s: %u entries wrong, the first at index %u of the guarded "
	    "arrays (chips %u to %u, guards of %u)", array->engine_ops->name,
	    array->params.processors, s, what, wrong, first_wrong, first, end,
	    STORED_GUARD);
	for (uint32_t chip = first; chip < end; chip++) {
		data[chip] = guarded_data[chip + STORED_GUARD];
		check[chip] = guarded_check[chip + STORED_GUARD];
	}
}

/*
 * Whether chip's entry is the stored word at row: the word the fixture
 * gave the chip there, and the word the array's read of its memory
 * element gives.
 */
static bool
stored_word_expected(const stored_fixture_t *fixture, machine_t *machine,
    uint32_t chip, int r, uint16_t data, uint8_t check)
{
	cm2_array_item_t item = item_of(CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_DATA, chip, fixture->rows[r]);
	uint64_t read_data, read_check;

	read_data = array_read_item(machine->array, &item);
	item.field = CM2_ARRAY_MEMORY_CHECK;
	read_check = array_read_item(machine->array, &item);
	return (data == fixture->data[r][chip] &&
	    check == fixture->check[r][chip] && data == read_data &&
	    check == read_check);
}

/*
 * stored_words() of each engine, section by section, at one row for
 * every chip and at per-node rows: each chip's entry is its stored word
 * at its row, the two engines give the same entries, and no entry
 * outside the section is written.
 */
static void
check_stored_words(test_context_t *context, stored_fixture_t *fixture)
{
	static uint16_t data[2][CM2_ARRAY_MAX_PROCESSORS / 16];
	static uint8_t check[2][CM2_ARRAY_MAX_PROCESSORS / 16];
	const cm2_array_params_t *params = &fixture->engines[0].params;
	char what[64];

	for (int view = 0; view <= STORED_ROW_COUNT; view++) {
		bool node_rows = view == STORED_ROW_COUNT;
		array_cycle_t cycle;

		bzero(&cycle, sizeof(cycle));
		if (node_rows) {
			/* A rows hook's rows: the row changes irregularly. */
			cycle.node_rows_parts = 1;
			(void)snprintf(what, sizeof(what), "per-node rows");
		} else {
			cycle.maddr_row = fixture->rows[view];
			(void)snprintf(what, sizeof(what), "the %s row",
			    stored_row_names[view]);
		}
		for (uint32_t s = 0; s < params->sections; s++) {
			uint32_t first, end, wrong = 0, first_wrong = 0;

			for (int e = 0; e < 2; e++) {
				machine_t *machine = &fixture->engines[e];

				for (uint32_t n = 0; n < fixture->chips / 2;
				    n++)
					machine->array->step.node_rows[n] =
					    fixture->rows[(n / 2 + n % 3) %
					    STORED_ROW_COUNT];
				stored_words_call(context, machine, s, &cycle,
				    what, data[e], check[e]);
			}
			array_range_chips(fixture->engines[0].array,
			    array_section_range(fixture->engines[0].array, s),
			    &first, &end);
			for (uint32_t chip = first; chip < end; chip++) {
				int r = node_rows ? (int)((chip / 4 +
				    chip / 2 % 3) % STORED_ROW_COUNT) : view;
				bool good = data[0][chip] == data[1][chip] &&
				    check[0][chip] == check[1][chip];

				for (int e = 0; e < 2; e++)
					good &= stored_word_expected(fixture,
					    &fixture->engines[e], chip, r,
					    data[e][chip], check[e][chip]);
				if (good)
					continue;
				if (wrong++ == 0)
					first_wrong = chip;
			}
			TEST_CHECK(context, wrong == 0, "%u processors, "
			    "section %u, %s: %u chips' words wrong, the first "
			    "chip %u: packed 0x%04x/0x%02x, reference "
			    "0x%04x/0x%02x", params->processors, s, what,
			    wrong, first_wrong, data[0][first_wrong],
			    check[0][first_wrong], data[1][first_wrong],
			    check[1][first_wrong]);
		}
	}
}

/*
 * The lanes of the fixture's rows reach the chips through the step bus by
 * bus on both engines, the packed one with array-chips-alone off: a LOADA
 * of each row puts each chip's stored data word in its A plane on both
 * machines wherever the stored check bits are the word's ECC (elsewhere
 * the load may correct the word), the two end in one canonical state,
 * and under
 * AddressSanitizer the run shows that the fill of a machine with a
 * partial block stays within step->data and step->check.
 */
static void
check_stored_loads(test_context_t *context, stored_fixture_t *fixture)
{
	uint64_t digest[2] = { 0, 0 };
	cm2_error_t error;

	for (int r = 0; r < STORED_ROW_COUNT; r++) {
		cm2_bundle_t load = bundle_of(ARRAY_OP_LOADA, 0,
		    fixture->rows[r], 0);

		clock_all(&fixture->engines[0], &load);
		for (int e = 0; e < 2; e++) {
			machine_t *machine = &fixture->engines[e];
			uint32_t wrong = 0, first_wrong = 0;
			uint64_t first_a = 0;

			if (!TEST_REQUIRE_STATUS(context, issue(machine, &load,
			    &error), CM2_OK, &error))
				return;
			for (uint32_t chip = 0; chip < fixture->chips; chip++) {
				uint64_t a = read_element(machine,
				    CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_A, chip,
				    0);

				if (fixture->check[r][chip] !=
				    ecc_check_bits(fixture->data[r][chip]) ||
				    a == fixture->data[r][chip])
					continue;
				if (wrong++ == 0) {
					first_wrong = chip;
					first_a = a;
				}
			}
			TEST_CHECK(context, wrong == 0, "%s engine, %u "
			    "processors, the %s row: %u chips' A planes differ "
			    "from the stored words, the first chip %u: 0x%llx "
			    "for 0x%04x", machine->array->engine_ops->name,
			    machine->params.processors, stored_row_names[r],
			    wrong, first_wrong, (unsigned long long)first_a,
			    fixture->data[r][first_wrong]);
		}
	}
	for (int e = 0; e < 2; e++) {
		if (!TEST_REQUIRE_STATUS(context, cm2_array_state_digest(
		    fixture->engines[e].array, true, &digest[e], &error),
		    CM2_OK, &error))
			return;
	}
	TEST_CHECK(context, digest[0] == digest[1], "%u processors: the "
	    "engines' loads of the stored words differ: 0x%llx and 0x%llx",
	    fixture->engines[0].params.processors,
	    (unsigned long long)digest[0], (unsigned long long)digest[1]);
}

/* An SOP's INSTR that writes transposer A from the memory bus. */
#define SOP_WRITES_TA \
	SPRINT_RIG_SOP_FIELDS(.mb_device = SPRINT_RIG_TA)

/*
 * SPRINT's memory-bus write beside a NOP on a machine of a partial
 * block, which the packed engine takes in one pass with the lanes
 * filled first, against the same word on the reference engine: the two
 * machines agree, and under AddressSanitizer the fill stays within
 * step->data and step->check.
 */
static void
check_stored_sprint_load(test_context_t *context, uint32_t processors)
{
	array_gen_shape_t shape = {
		.processors = processors, .memory_bits = 64, .sections = 1,
		.chip_kind = CM2_CHIP_BETA,
	};
	cm2_bundle_t load = bundle_of(ARRAY_OP_NOP, SOP_WRITES_TA, 3, 0);
	char difference[CM2_ERROR_MESSAGE_MAX];
	array_gen_rows_t rows = { .count = 0 };
	array_gen_machine_t main, reference;
	cm2_error_t error;

	load.section[0].fields.sprint_op = SPRINT_RIG_SOP;
	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create_sprint(
	    &main, &shape, CM2_SPRINT_VERSION_2, cm2_fastpath_set_default(),
	    &error), CM2_OK, &error))
		return;
	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create_sprint(
	    &reference, &shape, CM2_SPRINT_VERSION_2, cm2_fastpath_set_none(),
	    &error), CM2_OK, &error)) {
		array_gen_machine_destroy(&main);
		return;
	}
	TEST_CHECK_STATUS(context, issue_and_run(main.array, &load, &error),
	    CM2_OK, &error);
	TEST_CHECK_STATUS(context, issue_and_run(reference.array, &load,
	    &error), CM2_OK, &error);
	TEST_CHECK(context, counter_of(main.array,
	    CM2_ARRAY_COUNTER_CHIPS_ALONE_BUNDLES) == 1, "%u processors: the "
	    "memory-bus write took the step bus by bus", processors);
	TEST_CHECK(context, !array_gen_differ(&main, &reference, true, &rows,
	    difference, sizeof(difference)), "%u processors: the engines "
	    "differ after the memory-bus write: %s", processors, difference);
	array_gen_machine_destroy(&main);
	array_gen_machine_destroy(&reference);
}

/*
 * The engines' stored words, the lanes' fill: on machines of 32 and 96
 * processors, whose one section is part of a block, of 8,192 processors
 * in one section and of 65,536 in four; and on the first two, a SPRINT
 * memory-bus write taken in one pass.
 */
static void
test_stored_words(test_context_t *context)
{
	static const struct {
		uint32_t	processors, sections, memory_bits;
	} shapes[] = {
		{ 32, 1, 4096 }, { 96, 1, 4096 }, { 8192, 1, 256 },
		{ 65536, 4, 256 },
	};
	cm2_fastpath_set_t step_bus_by_bus = cm2_fastpath_set_without(
	    cm2_fastpath_set_default(), CM2_FASTPATH_ARRAY_CHIPS_ALONE);

	for (size_t i = 0; i < CM2_NITEMS(shapes); i++) {
		stored_fixture_t fixture;

		if (stored_fixture_open(context, &fixture,
		    shapes[i].processors, shapes[i].sections,
		    shapes[i].memory_bits, step_bus_by_bus)) {
			check_stored_words(context, &fixture);
			check_stored_loads(context, &fixture);
		}
		stored_fixture_close(&fixture);
		if (shapes[i].processors < 1024)
			check_stored_sprint_load(context,
			    shapes[i].processors);
	}
}

/* Read and restore of every kind; refusals change nothing. */
static void
test_accessors(test_context_t *context)
{
	machine_t machine;
	cm2_array_item_t item;
	cm2_array_view_t view, kept;
	cm2_error_t error;
	uint64_t value;

	if (!machine_open(context, &machine, 64, 64, 1))
		return;

	/* Every element restores and reads back. */
	for (int kind = 0; kind < CM2_ARRAY_ITEM_KIND_COUNT; kind++) {
		for (uint32_t f = 0; f < cm2_array_field_count(
		    (cm2_array_item_kind_t)kind); f++) {
			const cm2_array_field_info_t *info =
			    cm2_array_field_info((cm2_array_item_kind_t)kind,
			    f);
			uint64_t probe = info->width >= 64 ? 0x123456789 :
			    (UINT64_C(1) << (info->width - 1));

			item = item_of((cm2_array_item_kind_t)kind, f, 3, 5);
			if (kind == CM2_ARRAY_ITEM_PIPELINE)
				item.entry = f == CM2_ARRAY_PIPELINE_RDATA ?
				    CM2_ARRAY_PIPELINE_RDATA_ENTRY :
				    f == CM2_ARRAY_PIPELINE_CLOCKED ?
				    CM2_ARRAY_PIPELINE_CLOCKED_ENTRY : 1;
			if (kind == CM2_ARRAY_ITEM_PIPELINE &&
			    f == CM2_ARRAY_PIPELINE_OUTPUTS)
				probe = CM2_ARRAY_OUTPUTS_PACK(1, 0, 1, 0, 0, 0);
			if (kind == CM2_ARRAY_ITEM_PIPELINE &&
			    f == CM2_ARRAY_PIPELINE_RDATA)
				probe = 0x1234;
			if (kind == CM2_ARRAY_ITEM_CHIP &&
			    f == CM2_ARRAY_CHIP_PIN_TEST_P)
				probe = 0;
			/* A pending CUBE field needs the pending STORE. */
			if (kind == CM2_ARRAY_ITEM_SECTION &&
			    f == CM2_ARRAY_SECTION_ROUTER_PENDING)
				probe |= CM2_ARRAY_ROUTER_PENDING_STORE;
			if (info->read_only) {
				TEST_CHECK_STATUS(context, cm2_array_restore(
				    machine.array, &item, 0, &error),
				    CM2_ERR_INVALID, &error);
				continue;
			}
			/* A count of clocked bundles is at most the cycles. */
			if (kind == CM2_ARRAY_ITEM_PIPELINE &&
			    f == CM2_ARRAY_PIPELINE_CLOCKED)
				(void)restore_element(&machine,
				    CM2_ARRAY_ITEM_COUNTER,
				    CM2_ARRAY_COUNTER_CYCLE, 0, 0, probe);
			if (!TEST_REQUIRE_STATUS(context, cm2_array_restore(
			    machine.array, &item, probe, &error), CM2_OK,
			    &error))
				continue;
			(void)cm2_array_observe(machine.array, CM2_ARRAY_NOW,
			    &view, NULL);
			/*
			 * An observation-only item reads only through the
			 * observation read; every item reads through it.
			 */
			if (info->observation_only)
				TEST_CHECK_STATUS(context, cm2_array_read(
				    &view, &item, &value, &error),
				    CM2_ERR_INVALID, &error);
			else
				TEST_CHECK(context, cm2_array_read(&view,
				    &item, &value, &error) == CM2_OK &&
				    value == probe, "%s %s read back 0x%llx",
				    cm2_array_item_kind_name(
				    (cm2_array_item_kind_t)kind), info->name,
				    (unsigned long long)value);
			value = UINT64_MAX;
			TEST_CHECK(context, cm2_array_read_observation(&view,
			    &item, &value, &error) == CM2_OK && value == probe,
			    "%s %s read back 0x%llx",
			    cm2_array_item_kind_name(
			    (cm2_array_item_kind_t)kind), info->name,
			    (unsigned long long)value);
			if (info->width < 64)
				TEST_CHECK_STATUS(context, cm2_array_restore(
				    machine.array, &item,
				    UINT64_C(1) << info->width, &error),
				    CM2_ERR_INVALID, &error);
		}
	}

	/* Out-of-range indices. */
	item = item_of(CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_A, 4, 0);
	TEST_CHECK_STATUS(context, cm2_array_restore(machine.array, &item, 0,
	    &error), CM2_ERR_INVALID, &error);
	item = item_of(CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, 0, 64);
	TEST_CHECK_STATUS(context, cm2_array_restore(machine.array, &item, 0,
	    &error), CM2_ERR_INVALID, &error);
	item = item_of(CM2_ARRAY_ITEM_SECTION, CM2_ARRAY_SECTION_EDGE, 0, 0);
	item.section = 1;
	TEST_CHECK_STATUS(context, cm2_array_restore(machine.array, &item, 0,
	    &error), CM2_ERR_INVALID, &error);
	item = item_of(CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_COUNT, 0, 0);
	TEST_CHECK_STATUS(context, cm2_array_restore(machine.array, &item, 0,
	    &error), CM2_ERR_INVALID, &error);
	/* An index the kind does not use is ignored. */
	item = item_of(CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, 0, 1);
	item.section = UINT32_MAX;
	item.entry = UINT32_MAX;
	TEST_CHECK_STATUS(context, cm2_array_restore(machine.array, &item,
	    0x77, &error), CM2_OK, &error);

	/* pin-test-p = 1 is refused naming pin-test. */
	item = item_of(CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_PIN_TEST_P, 0, 0);
	TEST_CHECK(context, cm2_array_restore(machine.array, &item, 1,
	    &error) == CM2_ERR_INVALID && strstr(error.message, "pin-test") !=
	    NULL, "pin-test-p = 1 restored or refused without naming it");

	/* A pipeline entry out of canonical form. */
	item = item_of(CM2_ARRAY_ITEM_PIPELINE, CM2_ARRAY_PIPELINE_OUTPUTS, 0,
	    0);
	TEST_CHECK_STATUS(context, cm2_array_restore(machine.array, &item,
	    CM2_ARRAY_OUTPUTS_PACK(0, 0, 0, CM2_ARRAY_READ_NONE, 0x1234, 0),
	    &error), CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_array_restore(machine.array, &item,
	    CM2_ARRAY_OUTPUTS_PACK(1, 0, 0, CM2_ARRAY_READ_NONE, 0, 0),
	    &error), CM2_ERR_INVALID, &error);
	item.field = CM2_ARRAY_PIPELINE_RDATA;
	item.entry = CM2_ARRAY_PIPELINE_RDATA_ENTRY;
	TEST_CHECK_STATUS(context, cm2_array_restore(machine.array, &item,
	    CM2_ARRAY_RDATA_PACK(0x1234, 1), &error), CM2_ERR_INVALID, &error);

	/* The cycle count above 2^32, and refused at 2^63. */
	TEST_CHECK_STATUS(context, restore_element(&machine,
	    CM2_ARRAY_ITEM_COUNTER, CM2_ARRAY_COUNTER_CYCLE, 0, 0,
	    UINT64_C(0x123456789)), CM2_OK, NULL);
	TEST_CHECK(context, read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CYCLE, 0, 0) == UINT64_C(0x123456789),
	    "cycle count not restored");
	TEST_CHECK_STATUS(context, restore_element(&machine,
	    CM2_ARRAY_ITEM_COUNTER, CM2_ARRAY_COUNTER_CYCLE, 0, 0,
	    CM2_ARRAY_CYCLE_LIMIT), CM2_ERR_INVALID, NULL);

	/* A view kept from an earlier observe is refused. */
	(void)cm2_array_observe(machine.array, CM2_ARRAY_NOW, &kept, NULL);
	(void)restore_element(&machine, CM2_ARRAY_ITEM_PLANE,
	    CM2_ARRAY_PLANE_B, 0, 0, 1);
	item = item_of(CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_B, 0, 0);
	TEST_CHECK_STATUS(context, cm2_array_read(&kept, &item, &value,
	    &error), CM2_ERR_INVALID, &error);
	view = kept;
	TEST_CHECK_STATUS(context, cm2_array_read(&view, &item, &value,
	    &error), CM2_ERR_INVALID, &error);
	machine_close(&machine);
}

/* The same elements restored in two orders give the same state. */
typedef struct state_list {
	cm2_array_item_t	items[512];
	uint64_t		values[512];
	size_t			count;
} state_list_t;

static bool
collect(void *self, const cm2_array_item_t *item, uint64_t value)
{
	state_list_t *list = self;

	if (list->count < CM2_NITEMS(list->items)) {
		list->items[list->count] = *item;
		list->values[list->count] = value;
	}
	list->count++;
	return (true);
}

/*
 * Two lists hold the same elements with the same values, in the same order,
 * every element of both collected.
 */
static bool
state_lists_equal(const state_list_t *a, const state_list_t *b)
{
	return (a->count == b->count && a->count <= CM2_NITEMS(a->items) &&
	    bcmp(a->items, b->items, a->count * sizeof(a->items[0])) == 0 &&
	    bcmp(a->values, b->values, a->count * sizeof(a->values[0])) == 0);
}

static void
test_restore_order(test_context_t *context)
{
	static const struct {
		cm2_array_item_kind_t	kind;
		uint32_t		field, chip, row;
		uint64_t		value;
	} elements[] = {
		{ CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, 1, 3, 0xbeef },
		{ CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_CHECK, 1, 3, 0x2a },
		{ CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_PARITY_P, 0, 0, 1 },
		{ CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_FLAG2, 1, 0, 0x8000 },
		{ CM2_ARRAY_ITEM_SECTION, CM2_ARRAY_SECTION_ALU_SUM, 0, 0,
		    0x96 },
		{ CM2_ARRAY_ITEM_WRITTEN, CM2_ARRAY_WRITTEN_MEMORY, 0, 3, 1 },
	};
	static state_list_t lists[2];
	machine_t machines[2];

	for (int m = 0; m < 2; m++) {
		if (!machine_open(context, &machines[m], 32, 64, 1))
			return;
		for (size_t i = 0; i < CM2_NITEMS(elements); i++) {
			size_t e = m == 0 ? i : CM2_NITEMS(elements) - 1 - i;

			TEST_CHECK_STATUS(context, restore_element(&machines[m],
			    elements[e].kind, elements[e].field,
			    elements[e].chip, elements[e].row,
			    elements[e].value), CM2_OK, NULL);
		}
		bzero(&lists[m], sizeof(lists[m]));
		array_canonical_state(machines[m].array, collect, &lists[m],
		    ARRAY_STATE_CHANGED_ONLY);
	}
	TEST_CHECK(context, lists[0].count == lists[1].count &&
	    lists[0].count == CM2_NITEMS(elements) &&
	    memcmp(lists[0].values, lists[1].values,
	    lists[0].count * sizeof(uint64_t)) == 0,
	    "the orders gave %zu and %zu changed elements", lists[0].count,
	    lists[1].count);
	machine_close(&machines[0]);
	machine_close(&machines[1]);
}

/*
 * Repeat: idle bundles on a quiescent array advance the cycle count in
 * constant time; other bundles execute one by one and give what issuing
 * them would; a count that passes 2^63 is refused.
 */
static void
test_repeat(test_context_t *context)
{
	static const struct {
		uint8_t		op;
		uint16_t	instr;
		uint32_t	maddr;
		uint8_t		we;
	} bundles[] = {
		{ ARRAY_OP_NOP, 0, 0, 0 },
		{ ARRAY_OP_NOP, 0x1234, 77, 0 },
		{ ARRAY_OP_LOADA, 0x0e80, 5, 0 },
		{ ARRAY_OP_STORE, 0x0007, 9, 1 },
		{ ARRAY_OP_READ, 0, 2, 0 },
	};
	cm2_array_issued_t issued;
	cm2_error_t error;

	for (size_t b = 0; b < CM2_NITEMS(bundles); b++) {
		static state_list_t lists[2];
		machine_t machines[2];
		cm2_bundle_t bundle = bundle_of(bundles[b].op,
		    bundles[b].instr, bundles[b].maddr, bundles[b].we);

		for (int m = 0; m < 2; m++) {
			if (!machine_open(context, &machines[m], 32, 64, 1))
				return;
			(void)restore_element(&machines[m],
			    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, 0,
			    bundles[b].maddr % 64, 0x0f0f);
			if (m == 0)
				TEST_CHECK_STATUS(context, cm2_array_repeat(
				    machines[m].array, &bundle, 1, 7, &issued,
				    &error), CM2_OK, &error);
			for (int i = 0; m == 1 && i < 7; i++)
				TEST_CHECK_STATUS(context, issue(&machines[m],
				    &bundle, &error), CM2_OK, &error);
			bzero(&lists[m], sizeof(lists[m]));
			(void)read_element(&machines[m],
			    CM2_ARRAY_ITEM_COUNTER, CM2_ARRAY_COUNTER_CYCLE, 0,
			    0);
			array_canonical_state(machines[m].array, collect,
			    &lists[m], ARRAY_STATE_CHANGED_ONLY);
		}
		TEST_CHECK(context, state_lists_equal(&lists[0], &lists[1]) &&
		    record_digest(&machines[0]) ==
		    record_digest(&machines[1]),
		    "bundle %zu: repeat differs from issuing", b);
		machine_close(&machines[0]);
		machine_close(&machines[1]);
	}

	/*
	 * Stepping 2^40 copies would take hours: only the shortcut runs it.
	 * The shortcut steps the first copy and counts the others in the
	 * path counter skipped-cycles; stepping every copy skips none.
	 */
	{
		machine_t machine;
		cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
		bool shortcut = cm2_fastpath_enabled(context->fastpaths,
		    CM2_FASTPATH_ARRAY_IDLE_SKIP);
		uint64_t copies = shortcut ? UINT64_C(1) << 40 : 1000;
		uint64_t skipped;

		if (!machine_open(context, &machine, 32, 64, 1))
			return;
		TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array,
		    &nop, 1, copies, &issued, &error), CM2_OK, &error);
		TEST_CHECK(context, read_element(&machine,
		    CM2_ARRAY_ITEM_COUNTER, CM2_ARRAY_COUNTER_CYCLE, 0, 0) ==
		    copies, "%llu NOPs did not advance the count",
		    (unsigned long long)copies);
		skipped = read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
		    CM2_ARRAY_COUNTER_SKIPPED_CYCLES, 0, 0);
		TEST_CHECK(context, skipped == (shortcut ? copies - 1 : 0),
		    "%llu NOPs, idle skipping %s: %llu cycles skipped",
		    (unsigned long long)copies, shortcut ? "on" : "off",
		    (unsigned long long)skipped);
		TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array,
		    &nop, 1, CM2_ARRAY_CYCLE_LIMIT - copies, &issued, &error),
		    CM2_ERR_INVALID, &error);
		TEST_CHECK(context, read_element(&machine,
		    CM2_ARRAY_ITEM_COUNTER, CM2_ARRAY_COUNTER_CYCLE, 0, 0) ==
		    copies, "a refused repeat issued");
		machine_close(&machine);
	}
}

/* Set a written bit in every section, as init written does. */
static void
mark_written(machine_t *machine, cm2_array_written_t field, uint32_t row)
{
	for (uint32_t s = 0; s < machine->params.sections; s++) {
		cm2_array_item_t item = item_of(CM2_ARRAY_ITEM_WRITTEN, field,
		    0, row);

		item.section = s;
		(void)cm2_array_restore(machine->array, &item, 1, NULL);
	}
}

/*
 * Strict-mode precedence: a LOADA with must-be-zero bits set at an
 * aliased address stops with the inference the registry lists first,
 * instr-unused-bits-ignored, naming no chip, in one section and in two.
 */
static void
test_strict_precedence(test_context_t *context)
{
	static const uint32_t shapes[][2] = { { 32, 1 }, { 2048, 2 } };

	for (size_t i = 0; i < CM2_NITEMS(shapes); i++) {
		cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0x1000, 64, 0);
		cm2_array_stop_info_t stop;
		cm2_array_view_t view;
		machine_t machine;
		cm2_error_t error;

		if (!machine_init(context, &machine, shapes[i][0], 64,
		    shapes[i][1]))
			return;
		machine.params.strict = true;
		if (!machine_create(context, &machine))
			return;
		clock_all(&machine, &loada);
		mark_written(&machine, CM2_ARRAY_WRITTEN_MEMORY, 0);
		mark_written(&machine, CM2_ARRAY_WRITTEN_FLAG0, 0);
		mark_written(&machine, CM2_ARRAY_WRITTEN_PARITY_P, 0);
		mark_written(&machine, CM2_ARRAY_WRITTEN_ERROR_ENABLE, 0);
		mark_written(&machine, CM2_ARRAY_WRITTEN_SIGNAL_ALL_ERRORS, 0);
		(void)issue(&machine, &loada, &error);
		(void)cm2_array_observe(machine.array, CM2_ARRAY_NOW, &view,
		    NULL);
		if (TEST_REQUIRE_STATUS(context, cm2_array_read_stop(&view,
		    &stop, &error), CM2_OK, &error))
			TEST_CHECK(context, strcmp(stop.reason,
			    "strict-inference") == 0 &&
			    stop.reason_value == 12 && stop.inference ==
			    CM2_INFERENCE_INSTR_UNUSED_BITS_IGNORED &&
			    stop.chip == CM2_ARRAY_NO_CHIP,
			    "shape %zu stopped with %s (value %u), inference "
			    "%d, chip %u", i, stop.reason, stop.reason_value,
			    (int)stop.inference, stop.chip);
		TEST_CHECK(context, read_element(&machine,
		    CM2_ARRAY_ITEM_COUNTER, CM2_ARRAY_COUNTER_CYCLE, 0, 0) == 0,
		    "the stopped bundle executed");
		machine_close(&machine);
	}
}

/*
 * The next cycle is the count of bundles issued, repeats included, and
 * reading it executes nothing: a queued bundle that will stop (the LOADA
 * of the precedence test, on a strict machine) has not stopped the array
 * when it is read; executed, it stops the array, which discards it, and
 * the next cycle returns to its cycle.
 */
static void
test_next_cycle(test_context_t *context)
{
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0x1000, 64, 0);
	cm2_array_issued_t issued;
	cm2_array_view_t view;
	machine_t machine;
	cm2_error_t error;

	if (!machine_init(context, &machine, 32, 64, 1))
		return;
	machine.params.strict = true;
	if (!machine_create(context, &machine))
		return;
	mark_written(&machine, CM2_ARRAY_WRITTEN_MEMORY, 0);
	mark_written(&machine, CM2_ARRAY_WRITTEN_FLAG0, 0);
	mark_written(&machine, CM2_ARRAY_WRITTEN_PARITY_P, 0);
	mark_written(&machine, CM2_ARRAY_WRITTEN_ERROR_ENABLE, 0);
	mark_written(&machine, CM2_ARRAY_WRITTEN_SIGNAL_ALL_ERRORS, 0);
	TEST_CHECK(context, cm2_array_next_cycle(machine.array) == 0,
	    "a fresh array issues cycle 0 next");
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, &nop, 1, 5,
	    &issued, &error), CM2_OK, &error);
	TEST_CHECK(context, cm2_array_next_cycle(machine.array) == 5,
	    "five repeated bundles: next %llu", (unsigned long long)
	    cm2_array_next_cycle(machine.array));
	TEST_CHECK_STATUS(context, issue(&machine, &loada, &error), CM2_OK,
	    &error);
	TEST_CHECK(context, cm2_array_next_cycle(machine.array) == 6 &&
	    cm2_array_run_state(machine.array) == CM2_ARRAY_RUNNING,
	    "the queued LOADA counts and has not executed");
	TEST_CHECK_STATUS(context, cm2_array_observe(machine.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error);
	TEST_CHECK(context, cm2_array_run_state(machine.array) ==
	    CM2_ARRAY_STOPPED && cm2_array_next_cycle(machine.array) == 5,
	    "executed, it stops the array, and the next cycle returns to "
	    "the LOADA's: %llu", (unsigned long long)
	    cm2_array_next_cycle(machine.array));
	machine_close(&machine);
}

/*
 * The one idle test: a record whose only field is a sequencer-only code
 * (ENC-FLD-A 15, which clears the performance monitor) or an operand is
 * idle, as is an absent part's operation; a write enable, a present
 * part's operation or an opcode is not. A decoded bundle is idle exactly
 * when no clocked section's record is active: over every clocked mask
 * of four sections and every choice of the sections holding a LOADA
 * beside the others' idle records, an active record counts only where
 * its section is clocked.
 */
static void
test_record_idle(test_context_t *context)
{
	cm2_section_record_t record;
	array_bundle_t *decoded;
	machine_t machine;

	if (!machine_open(context, &machine, 4096, 64, 4))
		return;
	bzero(&record, sizeof(record));
	record.fields.enc_a = 15;
	record.fields.instr = 0xffff;
	record.fields.maddr = 0xfffff;
	record.fields.odd = true;
	record.chip_select = 0x1000;
	TEST_CHECK(context, cm2_array_record_idle(machine.array, &record),
	    "ENC-FLD-A 15 beside operands is idle");
	record.fields.we_cntl = 1;
	TEST_CHECK(context, !cm2_array_record_idle(machine.array, &record),
	    "a write enable is not");
	record.fields.we_cntl = 0;
	record.fields.io_cntl = 1;
	TEST_CHECK(context, cm2_array_record_idle(machine.array, &record),
	    "an absent part's operation (I/O) is idle");
	record.fields.io_cntl = 0;
	record.fields.enc_b = ENC_B_CM_RW;
	TEST_CHECK(context, !cm2_array_record_idle(machine.array, &record),
	    "a present part's operation (the direct path's cm-rw) is not");
	record.fields.enc_b = 0;
	record.fields.cm_op = ARRAY_OP_LOADA;
	TEST_CHECK(context, !cm2_array_record_idle(machine.array, &record),
	    "a LOADA is not");

	decoded = calloc(1, sizeof(*decoded) +
	    CM2_ARRAY_MAX_SECTIONS * sizeof(array_cycle_t));
	if (!TEST_REQUIRE(context, decoded != NULL, "out of memory")) {
		machine_close(&machine);
		return;
	}
	/* Case i: clocked mask 1 + i / 16, the active sections i % 16. */
	for (uint32_t i = 0; i < 15 * 16; i++) {
		uint32_t clocked = 1 + i / 16, active = i % 16;
		bool expected = (clocked & active) == 0;
		cm2_bundle_t bundle;

		bzero(&bundle, sizeof(bundle));
		bundle.clocked = (uint8_t)clocked;
		cm2_bundle_set_one_group(&bundle);
		for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++) {
			bundle.section[s].fields.enc_a = 15;
			bundle.section[s].fields.instr = (uint16_t)(0x1111 * s);
			if ((active >> s & 1) != 0)
				bundle.section[s].fields.cm_op = ARRAY_OP_LOADA;
		}
		array_decode_bundle(machine.array, &bundle, i, decoded);
		if (decoded->marks.idle != expected) {
			TEST_CHECK(context, false, "clocked 0x%x, active 0x%x: "
			    "decoded idle %d", (unsigned int)clocked,
			    (unsigned int)active, decoded->marks.idle);
			break;
		}
	}
	free(decoded);
	machine_close(&machine);
}

/*
 * read-data-timing is recorded at distance 2 after a READ and not at
 * distance 3, where a latency of 3 gives the same word.
 */
static void
test_read_data_timing_record(test_context_t *context)
{
	cm2_bundle_t read = bundle_of(ARRAY_OP_READ, 0, 1, 0);
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	machine_t machine;
	cm2_error_t error;

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	(void)issue(&machine, &read, &error);
	(void)issue(&machine, &nop, &error);
	(void)issue(&machine, &nop, &error);
	(void)sample(&machine, CM2_ARRAY_OUTPUT_READ_DATA, 0);
	TEST_CHECK(context, !recorded(&machine,
	    CM2_INFERENCE_READ_DATA_TIMING), "recorded at distance 3");
	machine_close(&machine);

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	(void)issue(&machine, &read, &error);
	(void)issue(&machine, &nop, &error);
	(void)sample(&machine, CM2_ARRAY_OUTPUT_READ_DATA, 0);
	TEST_CHECK(context, recorded(&machine,
	    CM2_INFERENCE_READ_DATA_TIMING), "not recorded at distance 2");
	TEST_CHECK(context, !recorded(&machine,
	    CM2_INFERENCE_UNDRIVEN_BUS_ONES), "chip 0 answered, yet "
	    "undriven-bus-ones");
	machine_close(&machine);
}

/*
 * The error mark follows the summary: no memory check can fail in ECC
 * mode on clean rows; a Parity-p restore or a deviating word sets it.
 */
static void
test_mark_summary(test_context_t *context)
{
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0, 4, 0);
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_array_issued_t issued;
	machine_t machine;
	cm2_error_t error;

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	(void)cm2_array_issue(machine.array, &loada, &issued, &error);
	TEST_CHECK(context, !issued.may_raise_error && !issued.may_stop,
	    "a clean LOADA marked %d %d", issued.may_raise_error,
	    issued.may_stop);
	(void)cm2_array_issue(machine.array, &nop, &issued, &error);
	TEST_CHECK(context, !issued.may_raise_error && !issued.may_stop,
	    "a NOP marked");

	(void)restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_CHECK, 1, 4, 0x01);
	(void)cm2_array_issue(machine.array, &loada, &issued, &error);
	TEST_CHECK(context, issued.may_raise_error, "a deviating row left "
	    "the LOADA unmarked");
	loada.section[0].fields.maddr = 5;
	(void)cm2_array_issue(machine.array, &loada, &issued, &error);
	TEST_CHECK(context, !issued.may_raise_error, "a clean row marked");

	(void)restore_element(&machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_PARITY_P, 1, 0, 1);
	(void)cm2_array_issue(machine.array, &loada, &issued, &error);
	TEST_CHECK(context, issued.may_raise_error, "Parity-p left the "
	    "LOADA unmarked");
	machine_close(&machine);
}

/* A trace as a program: its own text, then the traced state expected. */
typedef struct expect_writer {
	FILE			*stream;
	const cm2_array_t	*array;
} expect_writer_t;

static bool
write_expect(void *self, const cm2_array_item_t *item, uint64_t value)
{
	expect_writer_t *writer = self;
	char *line = NULL;
	size_t size = 0;
	FILE *buffer = open_memstream(&line, &size);

	if (buffer == NULL)
		return (true);
	syntax_render_init(buffer, writer->array, item, value);
	(void)fclose(buffer);
	if (line != NULL && strncmp(line, "init ", 5) == 0)
		(void)fprintf(writer->stream, "expect %s", line + 5);
	free(line);
	return (true);
}

static void
count_failure(void *self, uint32_t line, const char *message)
{
	test_context_t *context = self;

	test_fail(context, __FILE__, __LINE__, "replay line %u: %s", line,
	    message);
}

/*
 * A trace attached after restores and bundles starts with the header,
 * the machine line and the state's init lines, and its replay reaches the
 * traced run's state; one attached at power-up has no init lines.
 */
static void
test_trace_round_trip(test_context_t *context)
{
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0x0e80, 3, 0);
	cm2_bundle_t store = bundle_of(ARRAY_OP_STORE, 0x0000, 4, 1);
	cm2_bundle_t read = bundle_of(ARRAY_OP_READ, 0, 4, 0);
	cm2_array_text_trace_t trace;
	cm2_array_trace_sink_t sink;
	cm2_testprog_options_t options;
	cm2_testprog_result_t result;
	cm2_testprog_t *program;
	uint32_t error_line;
	expect_writer_t writer;
	machine_t machine;
	cm2_error_t error;
	char *text = NULL;
	size_t size = 0;
	FILE *stream;

	if (!machine_open(context, &machine, 64, 64, 1))
		return;
	(void)restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_DATA, 2, 3, 0x1357);
	(void)restore_element(&machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_FLIP0, 1, 0, 0x00ff);
	(void)issue(&machine, &loada, &error);
	(void)issue(&machine, &store, &error);

	stream = open_memstream(&text, &size);
	if (!TEST_REQUIRE(context, stream != NULL, "no memory stream")) {
		machine_close(&machine);
		return;
	}
	cm2_array_text_trace(&trace, stream, true, 0, &sink);
	TEST_CHECK_STATUS(context, cm2_array_trace_attach(machine.array,
	    &sink, &error), CM2_OK, &error);
	set_chip_select(&read, 2);
	(void)issue(&machine, &read, &error);
	(void)restore_element(&machine, CM2_ARRAY_ITEM_PLANE,
	    CM2_ARRAY_PLANE_FLAG3, 3, 0, 0x4242);
	(void)issue(&machine, &loada, &error);
	(void)issue(&machine, &store, &error);
	(void)read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CYCLE, 0, 0);
	TEST_CHECK_STATUS(context, cm2_array_trace_detach(machine.array,
	    &error), CM2_OK, &error);
	writer.stream = stream;
	writer.array = machine.array;
	array_canonical_state(machine.array, write_expect, &writer,
	    ARRAY_STATE_CHANGED_ONLY);
	(void)fclose(stream);

	TEST_CHECK(context, text != NULL && strncmp(text,
	    "cm2-array-test 1\nmachine processors 64 memory-bits 64", 52) == 0
	    && strstr(text, "\ninit memory chip=2 row=3 data=0x1357") != NULL
	    && strstr(text, "\ninit counter cycle=2") != NULL,
	    "the trace does not start as it should:\n%s", text);
	if (TEST_REQUIRE_STATUS(context, cm2_testprog_parse(text, size,
	    &program, &error_line, &error), CM2_OK, &error)) {
		bzero(&options, sizeof(options));
		options.fastpaths = context->fastpaths;
		options.report = count_failure;
		options.report_self = context;
		TEST_CHECK_STATUS(context, cm2_testprog_run(program, &options,
		    &result, &error), CM2_OK, &error);
		TEST_CHECK(context, result.failures == 0 &&
		    result.expectations > 10 && result.bundles == 3,
		    "replay: %u of %u expectations failed, %llu bundles",
		    result.failures, result.expectations,
		    (unsigned long long)result.bundles);
		cm2_testprog_free(program);
	}
	free(text);
	machine_close(&machine);

	/* At power-up: no init lines. */
	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	text = NULL;
	stream = open_memstream(&text, &size);
	if (stream != NULL) {
		cm2_array_text_trace(&trace, stream, false, 0, &sink);
		(void)cm2_array_trace_attach(machine.array, &sink, &error);
		(void)issue(&machine, &loada, &error);
		(void)read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
		    CM2_ARRAY_COUNTER_CYCLE, 0, 0);
		TEST_CHECK_STATUS(context, cm2_array_trace_detach(machine.array,
		    &error), CM2_OK, &error);
		(void)fclose(stream);
		TEST_CHECK(context, text != NULL && strstr(text, "init ") ==
		    NULL && strstr(text, "\nloada ") != NULL,
		    "a power-up trace:\n%s", text);
		free(text);
	}
	machine_close(&machine);
}

/*
 * A trace attached after the run has exercised inferences replays with
 * the same inference record: a LOADA of an unwritten row records
 * power-up-zero at cycle 0, a trace attaches, and a NOP follows; the
 * replay of the trace ends with the original machine's record, compared
 * by the digest the runner reports, in strict mode too.
 */
static void
test_trace_late_attach(test_context_t *context)
{
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0, 0, 0);
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);

	for (int strict = 0; strict < 2; strict++) {
		cm2_array_text_trace_t trace;
		cm2_array_trace_sink_t sink;
		cm2_testprog_options_t options;
		cm2_testprog_result_t result;
		cm2_testprog_t *program;
		uint32_t error_line;
		machine_t machine;
		cm2_error_t error;
		char *text = NULL;
		size_t size = 0;
		FILE *stream;

		if (!machine_open(context, &machine, 32, 64, 1))
			return;
		(void)issue(&machine, &loada, &error);
		(void)read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
		    CM2_ARRAY_COUNTER_CYCLE, 0, 0);
		TEST_CHECK(context, recorded(&machine,
		    CM2_INFERENCE_POWER_UP_ZERO), "the LOADA did not record "
		    "power-up-zero");
		stream = open_memstream(&text, &size);
		if (!TEST_REQUIRE(context, stream != NULL, "no memory "
		    "stream")) {
			machine_close(&machine);
			return;
		}
		cm2_array_text_trace(&trace, stream, false, 0, &sink);
		(void)cm2_array_trace_attach(machine.array, &sink, &error);
		(void)issue(&machine, &nop, &error);
		(void)read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
		    CM2_ARRAY_COUNTER_CYCLE, 0, 0);
		TEST_CHECK_STATUS(context, cm2_array_trace_detach(machine.array,
		    &error), CM2_OK, &error);
		(void)fclose(stream);
		if (TEST_REQUIRE_STATUS(context, cm2_testprog_parse(text, size,
		    &program, &error_line, &error), CM2_OK, &error)) {
			bzero(&options, sizeof(options));
			options.fastpaths = context->fastpaths;
			options.strict = strict != 0;
			options.report = count_failure;
			options.report_self = context;
			TEST_CHECK_STATUS(context, cm2_testprog_run(program,
			    &options, &result, &error), CM2_OK, &error);
			TEST_CHECK(context, result.failures == 0 &&
			    result.bundles == 1 && result.inference_digest ==
			    record_digest(&machine),
			    "strict %d: the replay differs from the run:\n%s",
			    strict, text);
			cm2_testprog_free(program);
		}
		free(text);
		machine_close(&machine);
	}
}

/*
 * A sink attaches only to a running array: a trace of a stopped array
 * would lack the stop, and its replay would not end as the run did.
 */
static void
test_trace_attach_stopped(test_context_t *context)
{
	cm2_bundle_t stop = bundle_of(ARRAY_OP_NOP, 0, 0, 3);
	cm2_array_text_trace_t trace;
	cm2_array_trace_sink_t sink;
	machine_t machine;
	cm2_error_t error;
	char *text = NULL;
	size_t size = 0;
	FILE *stream;

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	(void)issue(&machine, &stop, &error);
	stream = open_memstream(&text, &size);
	if (TEST_REQUIRE(context, stream != NULL, "no memory stream")) {
		cm2_array_text_trace(&trace, stream, false, 0, &sink);
		TEST_CHECK_STATUS(context, cm2_array_trace_attach(
		    machine.array, &sink, &error), CM2_ERR_INVALID, &error);
		(void)fclose(stream);
		TEST_CHECK(context, size == 0,
		    "a refused attachment wrote:\n%s", text);
		free(text);
	}
	machine_close(&machine);
}

/*
 * Attaching a text trace to the machine's array fails with
 * CM2_ERR_UNSUPPORTED and a message holding reason, writing nothing.
 */
static void
check_text_trace_unsupported(test_context_t *context, machine_t *machine,
    const char *reason)
{
	cm2_array_text_trace_t trace;
	cm2_array_trace_sink_t sink;
	cm2_status_t status;
	cm2_error_t error;
	char *text = NULL;
	size_t size = 0;
	FILE *stream;

	stream = open_memstream(&text, &size);
	if (!TEST_REQUIRE(context, stream != NULL, "no memory stream"))
		return;
	cm2_array_text_trace(&trace, stream, false, 0, &sink);
	status = cm2_array_trace_attach(machine->array, &sink, &error);
	if (status == CM2_OK)
		(void)cm2_array_trace_detach(machine->array, NULL);
	if (TEST_REQUIRE_STATUS(context, status, CM2_ERR_UNSUPPORTED, &error))
		TEST_CHECK(context, strstr(error.message, reason) != NULL,
		    "the refusal says \"%s\", not \"%s\"", error.message,
		    reason);
	(void)fclose(stream);
	TEST_CHECK(context, size == 0, "a refused attachment wrote:\n%s", text);
	free(text);
}

/*
 * The text trace replays on the engine-test machine of its machine line,
 * which names SPRINT with its variant, which makes it modeled, or leaves
 * it absent, so it refuses an array with SPRINT unmodeled.
 */
static void
test_trace_attach_unbuildable_parts(test_context_t *context)
{
	machine_t machine;

	if (!machine_init(context, &machine, 32, 64, 1))
		return;
	machine.params.part_state[CM2_ARRAY_PART_SPRINT] =
	    CM2_ARRAY_PART_UNMODELED;
	if (machine_create(context, &machine))
		check_text_trace_unsupported(context, &machine, "part sprint: "
		    "a machine line names it with its variant");
	machine_close(&machine);
}

/* The stop record's reason and cycle, or NULL when it has not stopped. */
static const char *
stop_at(machine_t *machine, uint64_t *cycle)
{
	cm2_array_stop_info_t stop;
	cm2_array_view_t view;

	if (cm2_array_observe(machine->array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK || cm2_array_read_stop(&view, &stop, NULL) !=
	    CM2_OK)
		return (NULL);
	*cycle = stop.cycle;
	return (stop.reason);
}

/*
 * cm2_array_restore_inference() writes the record, keeping the earlier
 * cycle, and refuses an inference outside the registry and a cycle of
 * 2^63 or more, changing nothing. A stopped array takes an entry and
 * stays stopped, with its stop record: the record is not part of the
 * state a stop freezes.
 */
static void
test_restore_inference(test_context_t *context)
{
	cm2_bundle_t stop = bundle_of(ARRAY_OP_NOP, 0, 0, 3);
	machine_t machine;
	cm2_error_t error;
	const char *reason;
	uint64_t cycle = 0;

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	TEST_CHECK_STATUS(context, cm2_array_restore_inference(machine.array,
	    CM2_INFERENCE_PARTIAL_WRITE, 9, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_array_restore_inference(machine.array,
	    CM2_INFERENCE_PARTIAL_WRITE, 12, &error), CM2_OK, &error);
	TEST_CHECK(context, exercised_at(&machine,
	    CM2_INFERENCE_PARTIAL_WRITE, &cycle) && cycle == 9,
	    "the record holds cycle %llu, not 9", (unsigned long long)cycle);
	TEST_CHECK_STATUS(context, cm2_array_restore_inference(machine.array,
	    CM2_INFERENCE_NONE, 0, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_array_restore_inference(machine.array,
	    CM2_INFERENCE_COUNT, 0, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_array_restore_inference(machine.array,
	    CM2_INFERENCE_POWER_UP_ZERO, CM2_ARRAY_CYCLE_LIMIT, &error),
	    CM2_ERR_INVALID, &error);
	TEST_CHECK(context, !recorded(&machine, CM2_INFERENCE_POWER_UP_ZERO),
	    "a refused restore wrote the record");

	/* A refusal executes nothing queued, not even a bundle that stops. */
	(void)issue(&machine, &stop, &error);
	TEST_CHECK_STATUS(context, cm2_array_restore_inference(machine.array,
	    CM2_INFERENCE_NONE, 0, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_array_restore_inference(machine.array,
	    CM2_INFERENCE_POWER_UP_ZERO, CM2_ARRAY_CYCLE_LIMIT, &error),
	    CM2_ERR_INVALID, &error);
	TEST_CHECK(context, machine.array->next_execute == 0 &&
	    cm2_array_run_state(machine.array) == CM2_ARRAY_RUNNING,
	    "a refused restore executed the queue: executed to cycle %llu, "
	    "run %d", (unsigned long long)machine.array->next_execute,
	    (int)cm2_array_run_state(machine.array));

	TEST_CHECK_STATUS(context, cm2_array_restore_inference(machine.array,
	    CM2_INFERENCE_POWER_UP_ZERO, 5, &error), CM2_OK, &error);
	TEST_CHECK(context, exercised_at(&machine,
	    CM2_INFERENCE_POWER_UP_ZERO, &cycle) && cycle == 5,
	    "a stopped array did not take the entry at cycle 5");
	cycle = UINT64_MAX;
	reason = stop_at(&machine, &cycle);
	TEST_CHECK(context, cm2_array_run_state(machine.array) ==
	    CM2_ARRAY_STOPPED && reason != NULL &&
	    strcmp(reason, "reserved-write-enable") == 0 && cycle == 0,
	    "the restore changed the stop: run %d, stop %s at cycle %llu",
	    (int)cm2_array_run_state(machine.array),
	    reason != NULL ? reason : "none", (unsigned long long)cycle);
	machine_close(&machine);
}

static void	replay_trace(test_context_t *context, const char *text,
		    size_t size);

/*
 * A trace carries an entry recorded after the run's stop as an init
 * inference line after its expect stop, and the replay, which applies it
 * to the stopped machine, ends with the same stop and the same record.
 */
static void
test_trace_entry_after_stop(test_context_t *context)
{
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0, 1, 0);
	cm2_bundle_t stop = bundle_of(ARRAY_OP_NOP, 0, 0, 3);
	cm2_array_text_trace_t trace;
	cm2_array_trace_sink_t sink;
	const char *stop_line, *entry_line;
	machine_t machine;
	cm2_error_t error;
	char *text = NULL;
	size_t size = 0;
	FILE *stream;

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	stream = open_memstream(&text, &size);
	if (!TEST_REQUIRE(context, stream != NULL, "no memory stream")) {
		machine_close(&machine);
		return;
	}
	cm2_array_text_trace(&trace, stream, false, 0, &sink);
	(void)cm2_array_trace_attach(machine.array, &sink, &error);
	(void)issue(&machine, &loada, &error);
	(void)issue(&machine, &stop, &error);
	(void)read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CYCLE, 0, 0);
	TEST_CHECK_STATUS(context, cm2_array_record_inference(machine.array,
	    CM2_INFERENCE_UNDRIVEN_BUS_ONES, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_array_trace_detach(machine.array,
	    &error), CM2_OK, &error);
	(void)fprintf(stream, "expect inference undriven-bus-ones\n");
	(void)fclose(stream);
	if (!TEST_REQUIRE(context, text != NULL, "no trace")) {
		machine_close(&machine);
		return;
	}

	stop_line = strstr(text, "\nexpect stop reserved-write-enable");
	entry_line = strstr(text, "\ninit inference undriven-bus-ones "
	    "cycle=1\n");
	TEST_CHECK(context, stop_line != NULL && entry_line != NULL &&
	    entry_line > stop_line, "the entry does not follow the stop:\n%s",
	    text);
	replay_trace(context, text, size);
	free(text);
	machine_close(&machine);
}

/*
 * The step functions a test part can call with an index. The first five
 * read: a chip's lanes, data lanes, cycle or plane A, or whether the
 * bundle clocks a chip's section. The others act on a chip of the step's
 * section: a stop, an error code, an inference, the error pin, the error
 * codes.
 */
typedef enum test_probe {
	PROBE_NONE,
	PROBE_LANES,
	PROBE_DATA_LANES,
	PROBE_CHIP_CYCLE,
	PROBE_READ,
	PROBE_CLOCKS,
	PROBE_RAISE,
	PROBE_RAISE_ERROR,
	PROBE_RECORD,
	PROBE_ERROR_PIN,
	PROBE_ERROR_CODES,
	PROBE_COUNT
} test_probe_t;

#define PROBE_FIRST_ACT	PROBE_RAISE

/*
 * The step functions whose callers the step restricts, which a test part
 * can call on the first chip or block of its range, from its receive or
 * from its value hook: the lanes, the data lanes, the node words, the
 * light inputs, the cube pins.
 */
typedef enum test_step_call {
	CALL_NONE,
	CALL_LANES,
	CALL_DATA_LANES,
	CALL_NODE_WORDS,
	CALL_LIGHT_INPUTS,
	CALL_CUBE_PINS
} test_step_call_t;

/* A test part calls as itself unless it poses as another caller. */
#define CALL_AS_SELF	INT32_MIN

/* Where a probe points: the step's own section, another, or nowhere. */
typedef enum test_target {
	TARGET_OWN,
	TARGET_OTHER,		/* the other section's first chip */
	TARGET_SENTINEL,	/* UINT32_MAX, CM2_ARRAY_NO_CHIP */
	TARGET_COUNT
} test_target_t;

/*
 * A test part, installed as the router or the matrix board: it acts in
 * cycles of one opcode with the configured declaration, drives the
 * configured lanes, and can raise, record or read what a test asks.
 */
typedef struct test_part {
	cm2_array_part_t	 slot;		/* where it is installed */
	uint8_t			 op;		/* acts in this opcode */
	array_action_t		 action;	/* its declaration */
	uint8_t			 buses;		/* the buses it drives */
	uint16_t		 lanes[3];	/* LO, HI, CHECK lines driven */
	uint16_t		 instr_lanes;	/* on the range's first chip */
	bool			 every_chip;	/* drives past its range */
	uint16_t		 value;		/* their levels */
	array_stop_reason_t	 raise_stop;
	int			 raise_error;	/* a code, or -1 */
	bool			 record;	/* records power-up-zero */
	uint32_t		 record_chip;	/* naming this chip */
	bool			 read_item;
	cm2_array_item_t	 item;		/* what it reads */
	uint64_t		 item_value;	/* what it saw */
	test_probe_t		 probe;		/* an accessor it calls */
	test_target_t		 target;	/* with this index */
	uint32_t		 probe_lanes;	/* PROBE_LANES's answer */
	bool			 wide;		/* of reach any-records */
	bool			 value_reads;	/* its value hook reads item */
	uint32_t		 receives;	/* calls of its receive */
	/* Calls of its value hook, and of its receive before the first. */
	uint32_t		 values;
	uint32_t		 receives_at_value;
	uint32_t		 commits;	/* calls of its commit */
	/* Of the calls of PROBE_CLOCKS, those that answered clocked. */
	uint32_t		 clocks_asked;
	uint32_t		 clocks_clocked;
	/*
	 * The step functions of a part that keeps time and reads words:
	 * its late global on the range's first chip; the node words of its
	 * range (32 or 64 processors: one or two nodes); a part's state
	 * through the funnel, which no step may do; and the section clock
	 * each receive saw.
	 */
	bool			 late_global;
	bool			 node_words;
	uint32_t		 words[2];
	uint8_t			 syndromes[4];
	/*
	 * With every_lane, the lanes of each chip of its range (32
	 * processors: two chips) through array_step_lanes(); and the buses
	 * resolved when its receive ran, step->resolved.
	 */
	bool			 every_lane;
	uint32_t		 lanes_seen[2];
	uint8_t			 resolved_seen;
	bool			 read_settled;
	uint64_t		 clocks_seen[4];
	/*
	 * The issue and settle hooks (test_part_hooked_ops): the errors the
	 * issue hook keeps and what it was given, the instruction whose
	 * action declares arms, and the settle hook's calls and clocks.
	 */
	uint8_t			 issue_keeps;
	uint32_t		 issue_calls;
	array_issue_facts_t	 issue_facts;
	uint16_t		 arms_instr;
	uint32_t		 settles;
	uint64_t		 settle_clocks[CM2_ARRAY_MAX_SECTIONS];
	bool			 hooked;
	/*
	 * The rows hook (test_part_rows_ops): the MADDR lines of each node
	 * of a 64-processor machine, given through the row accessor, or
	 * with raw_rows the rows as they are.
	 */
	bool			 rows_hook;
	bool			 raw_rows;
	uint32_t		 node_lines[2];
	/*
	 * With rows_by_section, on a machine of any size, every node's
	 * lines are its section's section_lines, but node outlier_node's
	 * outlier_lines (UINT32_MAX for no outlier).
	 */
	bool			 rows_by_section;
	uint32_t		 section_lines[CM2_ARRAY_MAX_SECTIONS];
	uint32_t		 outlier_node;
	uint32_t		 outlier_lines;
	/*
	 * The step hooks that ran, in order, a letter each: S settle,
	 * R rows, D drive, V receive, C commit; the first
	 * sizeof(hooks) - 1 are kept, and hook_count counts them all.
	 */
	char			 hooks[24];
	uint32_t		 hook_count;
	/* Acts in every cycle, whatever op says. */
	bool			 every_cycle;
	/*
	 * A restricted step function the part calls (test_part_call()), in
	 * its receive or, with call_in_value, in its value hook, as itself
	 * or as call_as (an ARRAY_CALLER_*); the low 32 bits of what it
	 * returned.
	 */
	test_step_call_t	 call;
	bool			 call_in_value;
	int			 call_as;
	uint32_t		 call_result;
} test_part_t;

/* Note that one of the part's step hooks ran. */
static void
note_hook(test_part_t *part, char hook)
{
	if (part->hook_count < sizeof(part->hooks) - 1)
		part->hooks[part->hook_count] = hook;
	part->hook_count++;
}

static void
test_part_decode(const void *config, const cm2_cycle_fields_t *fields,
    array_part_cycle_t *slot)
{
	const test_part_t *part = config;

	if (!part->every_cycle && fields->cm_op != part->op)
		return;
	slot->acts = true;
	slot->action = part->action;
	if (part->arms_instr != 0 && fields->instr == part->arms_instr)
		slot->action.arms = true;
}

static void
test_part_drive(const void *self, const array_step_t *step, array_bus_t bus,
    array_range_t range, array_part_drive_t *mine)
{
	test_part_t *part = (test_part_t *)(uintptr_t)self;
	int lane = bus == ARRAY_BUS_LO ? 0 : bus == ARRAY_BUS_HI ? 1 :
	    bus == ARRAY_BUS_CHECK ? 2 : -1;
	uint32_t first, end;

	note_hook(part, 'D');
	if ((part->buses & bus) == 0)
		return;
	array_range_chips(step->array, range, &first, &end);
	/* A broken part: the slot is indexed by the machine's chips. */
	if (part->every_chip) {
		first = 0;
		end = step->array->chips;
	}
	if (bus == ARRAY_BUS_INSTR && first < end) {
		mine->driven[first] = part->instr_lanes;
		mine->value[first] = part->value;
	}
	if (lane < 0)
		return;
	for (uint32_t chip = first; chip < end; chip++) {
		mine->driven[chip] = part->lanes[lane];
		mine->value[chip] = part->value;
	}
}

static void	test_part_probe(test_part_t *part, array_step_t *step,
		    uint32_t first);
static void	test_part_call(test_part_t *part, array_step_t *step,
		    uint32_t chip);

static void
test_part_receive(void *self, array_step_t *step, array_range_t range)
{
	test_part_t *part = self;
	const array_action_t *action =
	    &array_step_cycle(step)->parts.slot[part->slot].action;
	uint32_t first, end;

	array_range_chips(step->array, range, &first, &end);
	note_hook(part, 'V');
	part->receives++;
	part->resolved_seen = step->resolved;
	if (part->raise_stop != ARRAY_STOP_NONE)
		array_raise(step, action, part->raise_stop, first);
	if (part->raise_error >= 0)
		(void)array_raise_error(step, action,
		    (array_error_code_t)part->raise_error, first);
	if (part->record)
		array_record(step, CM2_INFERENCE_POWER_UP_ZERO,
		    part->record_chip);
	if (part->read_item)
		part->item_value = array_step_read(step, &part->item);
	if (part->probe != PROBE_NONE)
		test_part_probe(part, step, first);
	if (part->call != CALL_NONE && !part->call_in_value)
		test_part_call(part, step, first);
	if (part->receives <= CM2_NITEMS(part->clocks_seen))
		part->clocks_seen[part->receives - 1] =
		    array_step_section_clock(step);
	if (part->late_global)
		array_part_late_global(step, action, first);
	if (part->every_lane) {
		for (uint32_t chip = first; chip < end &&
		    chip - first < CM2_NITEMS(part->lanes_seen); chip++)
			part->lanes_seen[chip - first] =
			    array_step_lanes(step, chip);
	}
	if (part->node_words)
		array_step_node_words(step, range, part->words,
		    part->syndromes);
	if (part->read_settled)
		(void)array_part_settled(step->array, part->slot);
}

/*
 * Call the part's probe on the first chip of its range, on the first
 * chip of the other section (a machine of two sections), or on the
 * sentinel index.
 */
static void
test_part_probe(test_part_t *part, array_step_t *step, uint32_t first)
{
	const array_action_t *action =
	    &array_step_cycle(step)->parts.slot[part->slot].action;
	uint32_t chips_per_section = step->array->chips /
	    step->array->params.sections;
	uint32_t chip = first;
	cm2_array_item_t item;

	if (part->target == TARGET_OTHER)
		chip = (1 - array_step_section(step)) * chips_per_section;
	else if (part->target == TARGET_SENTINEL)
		chip = UINT32_MAX;
	item = item_of(CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_A, chip, 0);
	switch (part->probe) {
	case PROBE_LANES:
		part->probe_lanes = array_step_lanes(step, chip);
		break;
	case PROBE_DATA_LANES:
		(void)array_step_data_lanes(step, chip);
		break;
	case PROBE_CHIP_CYCLE:
		(void)array_step_chip_cycle(step, chip);
		break;
	case PROBE_READ:
		(void)array_step_read(step, &item);
		break;
	case PROBE_CLOCKS:
		part->clocks_asked++;
		if (array_step_clocks_chip(step, chip))
			part->clocks_clocked++;
		break;
	case PROBE_RAISE:
		array_raise(step, action, ARRAY_STOP_PIN_TEST, chip);
		break;
	case PROBE_RAISE_ERROR:
		(void)array_raise_error(step, action, ARRAY_ERROR_ROUTER,
		    chip);
		break;
	case PROBE_RECORD:
		array_record(step, CM2_INFERENCE_POWER_UP_ZERO, chip);
		break;
	case PROBE_ERROR_PIN:
		array_step_error_pin(step, chip);
		break;
	case PROBE_ERROR_CODES:
		(void)array_step_error_codes(step, chip);
		break;
	case PROBE_NONE:
	case PROBE_COUNT:
		break;
	}
}

/*
 * Call the part's restricted step function on chip, or for the node words
 * and the light inputs on the step's range and its first block, as the
 * part or as the caller it poses as, whom the step names while the call
 * runs. The step's range is the calling hook's, a receive's or, in a
 * value hook, the reading chips'.
 */
static void
test_part_call(test_part_t *part, array_step_t *step, uint32_t chip)
{
	const array_light_inputs_t *inputs;
	array_cube_pins_t pins;
	int caller = step->caller;

	if (part->call_as != CALL_AS_SELF)
		step->caller = part->call_as;
	switch (part->call) {
	case CALL_LANES:
		part->call_result = array_step_lanes(step, chip);
		break;
	case CALL_DATA_LANES:
		part->call_result = array_step_data_lanes(step, chip);
		break;
	case CALL_NODE_WORDS:
		array_step_node_words(step, step->range, part->words,
		    part->syndromes);
		part->call_result = part->words[0];
		break;
	case CALL_LIGHT_INPUTS:
		inputs = array_step_light_inputs(step,
		    step->range.first_block);
		part->call_result = inputs != NULL ?
		    (uint32_t)inputs->led_enable : 0;
		break;
	case CALL_CUBE_PINS:
		pins = array_step_cube_pins(step, chip);
		part->call_result = pins.value;
		break;
	case CALL_NONE:
		break;
	}
	step->caller = caller;
}

static void
test_part_commit(void *self, array_range_t range CM2_UNUSED)
{
	test_part_t *part = self;

	note_hook(part, 'C');
	part->commits++;
}

static void
test_part_discard(void *self CM2_UNUSED)
{
}

static bool
test_part_idle(const void *self CM2_UNUSED)
{
	return (true);
}

/* Every value the chips read from the part is its configured value. */
static uint16_t
test_part_value(const void *self, array_step_t *step,
    array_part_value_t what CM2_UNUSED, uint32_t chip,
    uint32_t arg CM2_UNUSED)
{
	test_part_t *part = (test_part_t *)(uintptr_t)self;

	if (part->values++ == 0)
		part->receives_at_value = part->receives;
	if (part->value_reads)
		(void)array_step_read(step, &part->item);
	if (part->call != CALL_NONE && part->call_in_value)
		test_part_call(part, step, chip);
	return (part->value);
}

static const cm2_array_part_ops_t test_part_ops = {
	.reach = CM2_ARRAY_REACH_OWN_SECTION,
	.decode = test_part_decode,
	.drive = test_part_drive,
	.receive = test_part_receive,
	.commit = test_part_commit,
	.discard = test_part_discard,
	.idle = test_part_idle,
	.value = test_part_value,
};

/*
 * In the cube wires' slot, whose part must resolve the cube pins: every
 * chip's pins resolve to nothing.
 */
static void
test_part_resolve(const void *self CM2_UNUSED, const array_step_t *step,
    const array_part_drive_t *chips CM2_UNUSED, array_cube_pins_t *out)
{
	bzero(out, (size_t)step->array->chips * sizeof(*out));
}

/* The same part with a resolve hook, for the cube wires' slot. */
static const cm2_array_part_ops_t test_part_cube_ops = {
	.reach = CM2_ARRAY_REACH_OWN_SECTION,
	.decode = test_part_decode,
	.drive = test_part_drive,
	.receive = test_part_receive,
	.commit = test_part_commit,
	.discard = test_part_discard,
	.idle = test_part_idle,
	.value = test_part_value,
	.resolve = test_part_resolve,
};

/* The issue hook keeps the configured errors and keeps what it saw. */
static uint8_t
test_part_issue(const void *self, const array_part_cycle_t *slot,
    uint32_t section CM2_UNUSED, const array_issue_facts_t *facts)
{
	test_part_t *part = (test_part_t *)(uintptr_t)self;

	part->issue_calls++;
	part->issue_facts = *facts;
	return ((uint8_t)(slot->action.errors & part->issue_keeps));
}

static void
test_part_settle(void *self, const uint64_t *clocks)
{
	test_part_t *part = self;

	note_hook(part, 'S');
	part->settles++;
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
		part->settle_clocks[s] = clocks[s];
}

/* The same part with an issue hook and a settle hook. */
static const cm2_array_part_ops_t test_part_hooked_ops = {
	.reach = CM2_ARRAY_REACH_OWN_SECTION,
	.decode = test_part_decode,
	.issue = test_part_issue,
	.drive = test_part_drive,
	.receive = test_part_receive,
	.commit = test_part_commit,
	.discard = test_part_discard,
	.idle = test_part_idle,
	.value = test_part_value,
	.settle = test_part_settle,
};

/* Each node's row from its configured lines. */
static void
test_part_rows(const void *self, array_step_t *step, array_range_t range,
    uint32_t *rows)
{
	test_part_t *part = (test_part_t *)(uintptr_t)self;
	uint32_t first, end;

	note_hook(part, 'R');
	array_range_chips(step->array, range, &first, &end);
	if (part->rows_by_section) {
		for (uint32_t chip = first; chip < end; chip += 2) {
			uint32_t lines = chip / 2 == part->outlier_node ?
			    part->outlier_lines : part->section_lines[
			    array_chip_section(step->array, chip)];

			rows[(chip - first) / 2] = array_step_node_row(step,
			    chip, lines);
		}
		return;
	}
	for (uint32_t chip = first; chip < end && chip / 2 < 2; chip += 2)
		rows[(chip - first) / 2] = part->raw_rows ?
		    part->node_lines[chip / 2] : array_step_node_row(step, chip,
		    part->node_lines[chip / 2]);
}

/* The same part with a rows hook, for an action that takes node rows. */
static const cm2_array_part_ops_t test_part_rows_ops = {
	.reach = CM2_ARRAY_REACH_OWN_SECTION,
	.decode = test_part_decode,
	.rows = test_part_rows,
	.drive = test_part_drive,
	.receive = test_part_receive,
	.commit = test_part_commit,
	.discard = test_part_discard,
	.idle = test_part_idle,
	.value = test_part_value,
};

/* The same part with a rows hook and a settle hook. */
static const cm2_array_part_ops_t test_part_rows_hooked_ops = {
	.reach = CM2_ARRAY_REACH_OWN_SECTION,
	.decode = test_part_decode,
	.rows = test_part_rows,
	.drive = test_part_drive,
	.receive = test_part_receive,
	.commit = test_part_commit,
	.discard = test_part_discard,
	.idle = test_part_idle,
	.value = test_part_value,
	.settle = test_part_settle,
};

/* The same part with a rows hook and a resolve hook. */
static const cm2_array_part_ops_t test_part_cube_rows_ops = {
	.reach = CM2_ARRAY_REACH_OWN_SECTION,
	.decode = test_part_decode,
	.rows = test_part_rows,
	.drive = test_part_drive,
	.receive = test_part_receive,
	.commit = test_part_commit,
	.discard = test_part_discard,
	.idle = test_part_idle,
	.value = test_part_value,
	.resolve = test_part_resolve,
};

/* The same part with the widest reach, as the router's may be. */
static const cm2_array_part_ops_t test_part_wide_ops = {
	.reach = CM2_ARRAY_REACH_ANY_RECORDS,
	.decode = test_part_decode,
	.drive = test_part_drive,
	.receive = test_part_receive,
	.commit = test_part_commit,
	.discard = test_part_discard,
	.idle = test_part_idle,
	.value = test_part_value,
};

static void
test_part_init(test_part_t *part, cm2_array_part_t slot, uint8_t op)
{
	bzero(part, sizeof(*part));
	part->slot = slot;
	part->op = op;
	part->action.name = "test part";
	part->action.use = ARRAY_PART_USE_OBSERVABLE;
	part->action.part = slot;
	part->raise_stop = ARRAY_STOP_NONE;
	part->raise_error = -1;
	part->call_as = CALL_AS_SELF;
}

static void
install(machine_t *machine, test_part_t *part)
{
	machine->params.part_state[part->slot] = CM2_ARRAY_PART_MODELED;
	if (part->wide)
		machine->params.part_ops[part->slot] = &test_part_wide_ops;
	else if (part->hooked && part->rows_hook)
		machine->params.part_ops[part->slot] =
		    &test_part_rows_hooked_ops;
	else if (part->hooked)
		machine->params.part_ops[part->slot] = &test_part_hooked_ops;
	else if (part->rows_hook && part->slot == CM2_ARRAY_PART_CUBE_WIRES)
		machine->params.part_ops[part->slot] = &test_part_cube_rows_ops;
	else if (part->rows_hook)
		machine->params.part_ops[part->slot] = &test_part_rows_ops;
	else if (part->slot == CM2_ARRAY_PART_CUBE_WIRES)
		machine->params.part_ops[part->slot] = &test_part_cube_ops;
	else
		machine->params.part_ops[part->slot] = &test_part_ops;
	machine->params.part_config[part->slot] = part;
	machine->params.part_self[part->slot] = part;
}

/*
 * A text trace replays on the runner's own models, so it refuses an array
 * whose matrix board is modeled by another model, though a machine line
 * may name the board modeled.
 */
static void
test_trace_attach_foreign_model(test_context_t *context)
{
	test_part_t board;
	machine_t machine;

	if (!machine_init(context, &machine, 32, 64, 1))
		return;
	test_part_init(&board, CM2_ARRAY_PART_MATRIX_BOARD, ARRAY_OP_NOP);
	install(&machine, &board);
	if (machine_create(context, &machine))
		check_text_trace_unsupported(context, &machine,
		    "matrix-board: modeled by another model than the test "
		    "runner's");
	machine_close(&machine);
}

static void
test_part_encode(const void *self CM2_UNUSED,
    const cm2_schema_writer_t *out CM2_UNUSED)
{
}

/*
 * A modeled part has every schema hook or none: the test part, which has
 * none, is accepted, and the same part with an encode hook alone is
 * refused, since a restore and an engine pair would not see the state a
 * snapshot and the digest cover. The router and SPRINT have all five.
 */
static void
test_part_schema_hooks(test_context_t *context)
{
	cm2_array_part_ops_t half = test_part_ops;
	test_part_t board;
	machine_t machine;
	cm2_error_t error;

	if (!machine_init(context, &machine, 32, 64, 1))
		return;
	test_part_init(&board, CM2_ARRAY_PART_MATRIX_BOARD, ARRAY_OP_NOP);
	install(&machine, &board);
	TEST_CHECK_STATUS(context, array_validate_params(&machine.params,
	    &error), CM2_OK, &error);
	half.encode = test_part_encode;
	machine.params.part_ops[CM2_ARRAY_PART_MATRIX_BOARD] = &half;
	if (TEST_REQUIRE_STATUS(context, array_validate_params(
	    &machine.params, &error), CM2_ERR_INVALID, &error))
		TEST_CHECK(context, strcmp(error.message, "part matrix-board: "
		    "a part has every schema hook or none") == 0,
		    "\"%s\"", error.message);
	machine_close(&machine);

	TEST_CHECK(context, router_part_ops.differs != NULL &&
	    router_part_ops.encode != NULL &&
	    router_part_ops.restore != NULL && router_part_ops.layout != NULL &&
	    router_part_ops.max_bytes != NULL,
	    "the router lacks a schema hook");
	TEST_CHECK(context, sprint_part_ops.differs != NULL &&
	    sprint_part_ops.encode != NULL &&
	    sprint_part_ops.restore != NULL && sprint_part_ops.layout != NULL &&
	    sprint_part_ops.max_bytes != NULL, "SPRINT lacks a schema hook");
}

/* Run one bundle on a 32-processor machine with the given parts. */
static cm2_status_t
run_with_parts(test_context_t *context, machine_t *machine,
    test_part_t *first, test_part_t *second, const cm2_bundle_t *bundle,
    cm2_error_t *error)
{
	cm2_array_view_t view;
	cm2_status_t status;

	cm2_error_clear(error);
	if (!machine_init(context, machine, 32, 64, 1))
		return (CM2_ERR_NOMEM);
	install(machine, first);
	if (second != NULL)
		install(machine, second);
	if (!machine_create(context, machine))
		return (CM2_ERR_INVALID);
	(void)restore_element(machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_DATA, 0, 0, 0xabcd);
	status = issue(machine, bundle, error);
	if (status == CM2_OK)
		status = cm2_array_observe(machine->array, CM2_ARRAY_NOW,
		    &view, error);
	return (status);
}

/* A path counter of an array. */
static uint64_t
counter_of(const cm2_array_t *array, cm2_array_counter_t field)
{
	cm2_array_item_t item = {
		.kind = CM2_ARRAY_ITEM_COUNTER, .field = field,
	};

	return (array_read_item(array, &item));
}

/*
 * Run one bundle with a part installed in a 32-processor machine, as
 * run_with_parts() does, on one of the packed engine's steps: the
 * one-pass step where the admission takes the bundle when one_pass is
 * set, else the step bus by bus for every bundle (array-chips-alone off).
 * Chip 0's word at row 0 is 0xabcd and its WDS 19, so a LOADA with BSEL
 * reads the part's value there.
 */
static cm2_status_t
run_on_step(test_context_t *context, machine_t *machine, test_part_t *part,
    const cm2_bundle_t *bundle, bool one_pass, cm2_error_t *error)
{
	cm2_array_view_t view;
	cm2_status_t status;

	cm2_error_clear(error);
	if (!machine_init(context, machine, 32, 64, 1))
		return (CM2_ERR_NOMEM);
	if (!one_pass)
		machine->params.fastpaths = cm2_fastpath_set_without(
		    machine->params.fastpaths, CM2_FASTPATH_ARRAY_CHIPS_ALONE);
	install(machine, part);
	if (!machine_create(context, machine))
		return (CM2_ERR_INVALID);
	(void)restore_element(machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_DATA, 0, 0, 0xabcd);
	(void)restore_element(machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS,
	    0, 0, 19);
	status = issue(machine, bundle, error);
	if (status == CM2_OK)
		status = cm2_array_observe(machine->array, CM2_ARRAY_NOW,
		    &view, error);
	return (status);
}

/*
 * Whether run_on_step()'s bundle ran on the step expected of it, by the
 * path counter, which counts a bundle the one-pass step commits: counted
 * says the admission takes the bundle and the step does not stop it.
 * The count is one where the machine's set also runs the packed engine
 * with array-chips-alone, which run_on_step() turns off for the step bus
 * by bus, and zero otherwise.
 */
static void
check_step_taken(test_context_t *context, machine_t *machine, bool counted,
    const char *what)
{
	cm2_fastpath_set_t set = machine->params.fastpaths;
	bool one_pass = counted &&
	    cm2_fastpath_enabled(set, CM2_FASTPATH_ARRAY_PACKED) &&
	    cm2_fastpath_enabled(set, CM2_FASTPATH_ARRAY_CHIPS_ALONE);
	uint64_t ran = counter_of(machine->array,
	    CM2_ARRAY_COUNTER_CHIPS_ALONE_BUNDLES);

	TEST_CHECK(context, ran == (one_pass ? 1U : 0U), "%s: %llu bundles "
	    "on the one-pass step, expected %d", what,
	    (unsigned long long)ran, one_pass ? 1 : 0);
}

static const char *
stop_reason(machine_t *machine)
{
	cm2_array_stop_info_t stop;
	cm2_array_view_t view;

	if (cm2_array_observe(machine->array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK || cm2_array_read_stop(&view, &stop, NULL) !=
	    CM2_OK)
		return ("none");
	return (stop.reason);
}

/* The action the stop names, or "none". */
static const char *
stop_action(machine_t *machine)
{
	cm2_array_stop_info_t stop;
	cm2_array_view_t view;

	if (cm2_array_observe(machine->array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK || cm2_array_read_stop(&view, &stop, NULL) !=
	    CM2_OK || stop.action == NULL)
		return ("none");
	return (stop.action);
}

/*
 * The records of one bundle line, through the test-program parser, on a
 * 32-processor machine.
 */
static bool
records_of(test_context_t *context, const char *line, cm2_bundle_t *records)
{
	char text[256];
	cm2_testprog_t *program = NULL;
	uint32_t error_line;
	cm2_error_t error;
	bool ok;

	(void)snprintf(text, sizeof(text), "cm2-array-test 1\nmachine "
	    "processors 32 memory-bits 64 chip beta\n%s\n", line);
	if (!TEST_REQUIRE_STATUS(context, cm2_testprog_parse(text,
	    strlen(text), &program, &error_line, &error), CM2_OK, &error))
		return (false);
	ok = program->statement_count == 1 &&
	    program->statements[0].kind == TESTPROG_BUNDLE;
	if (ok)
		*records = *testprog_statement_records(program,
		    &program->statements[0]);
	cm2_testprog_free(program);
	return (TEST_REQUIRE(context, ok, "\"%s\" is not one bundle", line));
}

/*
 * The stop record names the action and the part of a part-unmodeled stop.
 * A bundle whose ROUTE needs the router and whose cube control latches
 * through the unmodeled cube wires raises the stop twice in one cycle; the
 * earlier action, the opcode entry's, wins the tie. Under RUG-CUBE, which
 * loads cube-in itself, a latching cube code also raises latchr-conflict
 * [BETA p. 7], and part-unmodeled precedes it by reason.
 */
static void
test_unmodeled_stop_fields(test_context_t *context)
{
	static const struct {
		const char	*bundle;
		const char	*action;
		const char	*part;
	} cases[] = {
		{ "route", "route odd 0", "router" },
		{ "nop cube-cntl=2", "sendr even latchr odd", "cube-wires" },
		{ "route cube-cntl=2", "route odd 0", "router" },
		{ "rug-cube cube-cntl=2", "sendr even latchr odd",
		    "cube-wires" },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		cm2_array_stop_info_t stop;
		cm2_array_view_t view;
		cm2_bundle_t records;
		machine_t machine;
		cm2_error_t error;
		bool read;

		if (!records_of(context, cases[i].bundle, &records) ||
		    !machine_open(context, &machine, 32, 64, 1))
			return;
		(void)issue(&machine, &records, &error);
		read = cm2_array_observe(machine.array, CM2_ARRAY_NOW, &view,
		    NULL) == CM2_OK && cm2_array_read_stop(&view, &stop,
		    NULL) == CM2_OK;
		TEST_CHECK(context, read && stop.cycle == 0 &&
		    strcmp(stop.reason, "part-unmodeled") == 0 &&
		    stop.chip == CM2_ARRAY_NO_CHIP && stop.action != NULL &&
		    strcmp(stop.action, cases[i].action) == 0 &&
		    stop.part != NULL &&
		    strcmp(stop.part, cases[i].part) == 0,
		    "%s: stop %s, action %s, part %s; expected part-unmodeled, "
		    "action %s, part %s", cases[i].bundle,
		    read ? stop.reason : "none",
		    read && stop.action != NULL ? stop.action : "none",
		    read && stop.part != NULL ? stop.part : "none",
		    cases[i].action, cases[i].part);
		machine_close(&machine);
	}
}

/*
 * The public stop record carries the reason's value beside its name, the
 * value that a machine places in its stop code: decode-time and
 * resolve-time stops, and a RUG-CUBE whose latching cube code raises both
 * part-unmodeled (1) and latchr-conflict (11) in one cycle, where the
 * smaller value is the stop kept.
 */
static void
test_stop_reason_value(test_context_t *context)
{
	static const struct {
		const char	*bundle;
		uint32_t	 value;
		const char	*reason;
	} cases[] = {
		{ "route", 1, "part-unmodeled" },
		{ "nop we-cntl=3", 5, "reserved-write-enable" },
		{ "nop we-cntl=1", 6, "floating-write" },
		{ "rug-cube cube-cntl=2", 1, "part-unmodeled" },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		cm2_array_stop_info_t stop;
		cm2_array_view_t view;
		cm2_bundle_t records;
		machine_t machine;
		cm2_error_t error;
		bool read;

		if (!records_of(context, cases[i].bundle, &records) ||
		    !machine_open(context, &machine, 32, 64, 1))
			return;
		(void)issue(&machine, &records, &error);
		read = cm2_array_observe(machine.array, CM2_ARRAY_NOW, &view,
		    NULL) == CM2_OK && cm2_array_read_stop(&view, &stop,
		    NULL) == CM2_OK;
		TEST_CHECK(context, read && stop.reason_value ==
		    cases[i].value && strcmp(stop.reason, cases[i].reason) == 0,
		    "%s: stop %s, value %u; expected %s, value %u",
		    cases[i].bundle, read ? stop.reason : "none",
		    read ? stop.reason_value : 0, cases[i].reason,
		    cases[i].value);
		machine_close(&machine);
	}
}

/*
 * Lanes: a part that drives every lane writes them; floating writes,
 * conflicts and half writes; check lanes from another driver; a load
 * partly driven; a drive outside the part's range.
 */
static void
test_parts_lanes(test_context_t *context)
{
	cm2_bundle_t nop_write = bundle_of(ARRAY_OP_NOP, 0, 0, 1);
	cm2_bundle_t store = bundle_of(ARRAY_OP_STORE, 0x0007, 0, 1);
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0, 0, 0);
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	test_part_t router, board;
	cm2_array_view_t view;
	machine_t machine;
	cm2_error_t error;

	/* Every lane from the part. */
	test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
	router.action.drives = ARRAY_BUS_MEMORY;
	router.buses = ARRAY_BUS_MEMORY;
	router.lanes[0] = 0x00ff;
	router.lanes[1] = 0xff00;
	router.lanes[2] = 0x003f;
	router.value = 0x5a15;
	TEST_CHECK_STATUS(context, run_with_parts(context, &machine, &router,
	    NULL, &nop_write, &error), CM2_OK, &error);
	TEST_CHECK(context, read_element(&machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_DATA, 1, 0) == 0x5a15 && read_element(&machine,
	    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_CHECK, 1, 0) == 0x15,
	    "the part's lanes were not written");
	machine_close(&machine);

	/* A NOP that writes with no driver: floating-write. */
	if (machine_open(context, &machine, 32, 64, 1)) {
		(void)issue(&machine, &nop_write, &error);
		TEST_CHECK(context, strcmp(stop_reason(&machine),
		    "floating-write") == 0, "stopped with %s",
		    stop_reason(&machine));
		machine_close(&machine);
	}

	/* The part may drive LO while the chips drive it: bus-conflict. */
	test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_STORE);
	router.action.may_drive = ARRAY_BUS_LO;
	router.buses = ARRAY_BUS_LO;
	router.lanes[0] = 0x0001;
	TEST_CHECK_STATUS(context, run_with_parts(context, &machine, &router,
	    NULL, &store, &error), CM2_OK, &error);
	TEST_CHECK(context, strcmp(stop_reason(&machine), "bus-conflict") == 0,
	    "stopped with %s", stop_reason(&machine));
	machine_close(&machine);

	/* The same declaration, not driving: no stop. */
	router.buses = 0;
	TEST_CHECK_STATUS(context, run_with_parts(context, &machine, &router,
	    NULL, &store, &error), CM2_OK, &error);
	TEST_CHECK(context, strcmp(stop_reason(&machine), "none") == 0,
	    "stopped with %s", stop_reason(&machine));
	machine_close(&machine);

	/*
	 * A write of the low half: the part drives LO and the check lanes,
	 * the high half keeps the stored 0xab.
	 */
	test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
	router.action.drives = ARRAY_BUS_LO | ARRAY_BUS_CHECK;
	router.buses = ARRAY_BUS_LO | ARRAY_BUS_CHECK;
	router.lanes[0] = 0x00ff;
	router.lanes[2] = 0x003f;
	router.value = 0x0012;
	nop_write = bundle_of(ARRAY_OP_NOP, 0, 0, 2);
	set_odd(&nop_write, true);
	TEST_CHECK_STATUS(context, run_with_parts(context, &machine, &router,
	    NULL, &nop_write, &error), CM2_OK, &error);
	TEST_CHECK(context, read_element(&machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_DATA, 0, 0) == 0xab12 && read_element(&machine,
	    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_CHECK, 0, 0) == 0x12,
	    "the half write stored 0x%04llx",
	    (unsigned long long)read_element(&machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_DATA, 0, 0));
	machine_close(&machine);

	/* The data lanes from one part, the check lanes from another. */
	test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
	router.action.drives = ARRAY_BUS_LO | ARRAY_BUS_HI;
	router.buses = ARRAY_BUS_LO | ARRAY_BUS_HI;
	router.lanes[0] = 0x00ff;
	router.lanes[1] = 0xff00;
	router.value = 0x0f0f;
	test_part_init(&board, CM2_ARRAY_PART_MATRIX_BOARD, ARRAY_OP_NOP);
	board.action.drives = ARRAY_BUS_CHECK;
	board.buses = ARRAY_BUS_CHECK;
	board.lanes[2] = 0x003f;
	board.value = 0x0021;
	nop_write = bundle_of(ARRAY_OP_NOP, 0, 0, 1);
	TEST_CHECK_STATUS(context, run_with_parts(context, &machine, &router,
	    &board, &nop_write, &error), CM2_OK, &error);
	TEST_CHECK(context, read_element(&machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_DATA, 0, 0) == 0x0f0f && read_element(&machine,
	    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_CHECK, 0, 0) == 0x21,
	    "two drivers' lanes were not combined");
	machine_close(&machine);

	/*
	 * A part that drives some memory lanes of a load: the chips load its
	 * levels there and the stored bits in every lane it leaves, so A is
	 * the stored 0xabcd with its low four bits driven to 0.
	 */
	test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_LOADA);
	router.action.may_drive = ARRAY_BUS_LO;
	router.buses = ARRAY_BUS_LO;
	router.lanes[0] = 0x000f;
	router.value = 0x0000;
	TEST_CHECK_STATUS(context, run_with_parts(context, &machine, &router,
	    NULL, &loada, &error), CM2_OK, &error);
	TEST_CHECK(context, read_element(&machine, CM2_ARRAY_ITEM_PLANE,
	    CM2_ARRAY_PLANE_A, 0, 0) == 0xabc0, "a partly driven load gave "
	    "A = 0x%04llx", (unsigned long long)read_element(&machine,
	    CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_A, 0, 0));
	machine_close(&machine);

	/*
	 * A part whose drive writes its slot beyond its range, on a chip of
	 * a section the bundle does not clock, drives lanes nothing there
	 * declares, and fails the array.
	 */
	test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
	router.action.may_drive = ARRAY_BUS_LO;
	router.buses = ARRAY_BUS_LO;
	router.lanes[0] = 0x00ff;
	router.every_chip = true;
	if (!machine_init(context, &machine, 2048, 64, 2))
		return;
	install(&machine, &router);
	if (!machine_create(context, &machine))
		return;
	cm2_error_clear(&error);
	(void)issue(&machine, &nop, &error);
	TEST_CHECK_STATUS(context, cm2_array_observe(machine.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_ERR_INTERNAL, &error);
	TEST_CHECK(context, strstr(error.message, "router drives the data "
	    "lanes 0-7 of chip 64 without declaring it") != NULL,
	    "the failure names no undeclared drive on chip 64: %s",
	    error.message);
	machine_close(&machine);
}

/*
 * ROUTE with odd 1: the chips drive the low half with the test router's
 * output; the memory drives the high half; the chips drive the check lanes
 * with P of the resolved lanes (inference route-check-lanes)
 * [BETA pp. 9, 21].
 */
static void
test_parts_route_check(test_context_t *context)
{
	cm2_bundle_t route = bundle_of(ARRAY_OP_ROUTE,
	    instr_put(0, INSTR_ROUTE_ODD, 1), 0, 2);
	test_part_t router;
	machine_t machine;
	cm2_error_t error;

	test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_ROUTE);
	router.value = 0x0003;
	set_odd(&route, true);
	TEST_CHECK_STATUS(context, run_with_parts(context, &machine, &router,
	    NULL, &route, &error), CM2_OK, &error);
	TEST_CHECK(context, strcmp(stop_reason(&machine), "none") == 0,
	    "stopped with %s", stop_reason(&machine));
	TEST_CHECK(context, read_element(&machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_DATA, 0, 0) == 0xab03 && read_element(&machine,
	    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_CHECK, 0, 0) ==
	    ecc_parity_check_bits(0xab03), "ROUTE stored 0x%04llx check "
	    "0x%02llx", (unsigned long long)read_element(&machine,
	    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, 0, 0),
	    (unsigned long long)read_element(&machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_CHECK, 0, 0));
	TEST_CHECK(context, recorded(&machine,
	    CM2_INFERENCE_ROUTE_CHECK_LANES), "route-check-lanes not recorded");
	machine_close(&machine);
}

/*
 * A machine whose every written bit is set, row 0 of memory included, so
 * that a bundle records power-up-zero nowhere; with the given router, in
 * normal or in strict mode.
 */
static bool
open_written_with_router(test_context_t *context, machine_t *machine,
    test_part_t *router, bool strict)
{
	if (!machine_init(context, machine, 32, 64, 1))
		return (false);
	install(machine, router);
	machine->params.strict = strict;
	if (!machine_create(context, machine))
		return (false);
	for (int w = 0; w < CM2_ARRAY_WRITTEN_COUNT; w++)
		mark_written(machine, (cm2_array_written_t)w, 0);
	return (true);
}

/*
 * route-check-lanes is recorded exactly when a ROUTE writes memory: a
 * ROUTE with odd 0 that writes the high half, the half its chips drive
 * with the router's output, records it, partial-write and
 * route-memory-check, which every ROUTE records, and nothing else, and
 * in strict mode stops at its own cycle on the first of them,
 * partial-write, naming no chip; a ROUTE that
 * writes nothing records route-memory-check alone. Only a router part
 * completes a ROUTE, so tests/test_array_inferences.c, whose programs
 * install no part, defer this inference to here.
 */
static void
test_route_check_lanes_recording(test_context_t *context)
{
	cm2_bundle_t writing = bundle_of(ARRAY_OP_ROUTE, 0, 0, 2);
	cm2_bundle_t silent = bundle_of(ARRAY_OP_ROUTE, 0, 0, 0);
	cm2_array_stop_info_t stop;
	cm2_array_view_t view;
	test_part_t router;
	machine_t machine;
	cm2_error_t error;

	test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_ROUTE);
	router.value = 0x0003;

	if (open_written_with_router(context, &machine, &router, false)) {
		TEST_CHECK_STATUS(context, issue(&machine, &writing, &error),
		    CM2_OK, &error);
		TEST_CHECK(context, strcmp(stop_reason(&machine), "none") == 0,
		    "the writing ROUTE stopped with %s", stop_reason(&machine));
		for (int i = CM2_INFERENCE_NONE + 1; i < CM2_INFERENCE_COUNT;
		    i++)
			TEST_CHECK(context, recorded(&machine,
			    (cm2_inference_t)i) ==
			    (i == CM2_INFERENCE_ROUTE_CHECK_LANES ||
			    i == CM2_INFERENCE_PARTIAL_WRITE ||
			    i == CM2_INFERENCE_ROUTE_MEMORY_CHECK),
			    "the writing ROUTE: %s %srecorded",
			    cm2_inference_info((cm2_inference_t)i)->name,
			    recorded(&machine, (cm2_inference_t)i) ? "" :
			    "not ");
	}
	machine_close(&machine);

	if (open_written_with_router(context, &machine, &router, true) &&
	    TEST_REQUIRE_STATUS(context, issue(&machine, &writing, &error),
	    CM2_OK, &error) &&
	    TEST_REQUIRE_STATUS(context, cm2_array_observe(machine.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error) &&
	    TEST_REQUIRE_STATUS(context, cm2_array_read_stop(&view, &stop,
	    &error), CM2_OK, &error)) {
		TEST_CHECK(context, strcmp(stop.reason, "strict-inference") ==
		    0, "strict: the writing ROUTE stopped with %s",
		    stop.reason);
		TEST_CHECK(context, stop.cycle == 0, "strict: the stop is at "
		    "cycle %llu", (unsigned long long)stop.cycle);
		TEST_CHECK(context, stop.inference ==
		    CM2_INFERENCE_PARTIAL_WRITE, "strict: the stop names "
		    "inference %d", (int)stop.inference);
		TEST_CHECK(context, stop.chip == CM2_ARRAY_NO_CHIP,
		    "strict: the stop names chip %u", stop.chip);
	}
	machine_close(&machine);

	if (open_written_with_router(context, &machine, &router, false)) {
		TEST_CHECK_STATUS(context, issue(&machine, &silent, &error),
		    CM2_OK, &error);
		TEST_CHECK(context, strcmp(stop_reason(&machine), "none") == 0,
		    "a ROUTE that writes nothing stopped with %s",
		    stop_reason(&machine));
		for (int i = CM2_INFERENCE_NONE + 1; i < CM2_INFERENCE_COUNT;
		    i++)
			TEST_CHECK(context, recorded(&machine,
			    (cm2_inference_t)i) ==
			    (i == CM2_INFERENCE_ROUTE_MEMORY_CHECK),
			    "the silent ROUTE: %s %srecorded",
			    cm2_inference_info((cm2_inference_t)i)->name,
			    recorded(&machine, (cm2_inference_t)i) ? "" :
			    "not ");
	}
	machine_close(&machine);
}

/*
 * A part that drives outside its declaration, leaves a bus of its drives
 * undriven, raises a stop or an error it does not declare, or reads a
 * written bit or a pipeline entry fails the array with CM2_ERR_INTERNAL.
 */
static void
test_parts_checked(test_context_t *context)
{
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_bundle_t nop_write = bundle_of(ARRAY_OP_NOP, 0, 0, 1);
	test_part_t router;
	machine_t machine;
	cm2_error_t error;

	/*
	 * A part is asked to drive only the buses it declares, so one that
	 * drives outside its declaration drives pins of another bus.
	 */
	test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
	router.action.may_drive = ARRAY_BUS_LO;
	router.buses = ARRAY_BUS_LO;
	router.lanes[0] = 0x0100;
	TEST_CHECK_STATUS(context, run_with_parts(context, &machine, &router,
	    NULL, &nop, &error), CM2_ERR_INTERNAL, &error);
	TEST_CHECK(context, cm2_array_run_state(machine.array) ==
	    CM2_ARRAY_FAILED, "the array did not fail");
	machine_close(&machine);

	test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
	router.action.drives = ARRAY_BUS_MEMORY;
	router.buses = ARRAY_BUS_LO | ARRAY_BUS_HI;
	router.lanes[0] = 0x00ff;
	router.lanes[1] = 0xff00;
	TEST_CHECK_STATUS(context, run_with_parts(context, &machine, &router,
	    NULL, &nop_write, &error), CM2_ERR_INTERNAL, &error);
	machine_close(&machine);

	/*
	 * A bus declared in drives is driven whole on every chip, whether
	 * or not the cycle writes: here nothing writes, so no lane stop
	 * can catch the undriven lines, and the driver check must.
	 */
	test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
	router.action.drives = ARRAY_BUS_LO;
	router.buses = ARRAY_BUS_LO;
	router.lanes[0] = 0x00fe;
	TEST_CHECK_STATUS(context, run_with_parts(context, &machine, &router,
	    NULL, &nop, &error), CM2_ERR_INTERNAL, &error);
	TEST_CHECK(context, strstr(error.message, "router leaves the "
	    "data lanes 0-7 of chip 0 partly undriven") != NULL,
	    "the failure names no partly driven chip 0: %s", error.message);
	machine_close(&machine);

	test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
	router.raise_stop = ARRAY_STOP_PIN_TEST;
	TEST_CHECK_STATUS(context, run_with_parts(context, &machine, &router,
	    NULL, &nop, &error), CM2_ERR_INTERNAL, &error);
	machine_close(&machine);
	router.action.stops = ARRAY_STOP_BIT(ARRAY_STOP_PIN_TEST);
	TEST_CHECK_STATUS(context, run_with_parts(context, &machine, &router,
	    NULL, &nop, &error), CM2_OK, &error);
	TEST_CHECK(context, strcmp(stop_reason(&machine), "pin-test") == 0,
	    "a declared stop gave %s", stop_reason(&machine));
	machine_close(&machine);

	test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
	router.raise_error = ARRAY_ERROR_ROUTER;
	TEST_CHECK_STATUS(context, run_with_parts(context, &machine, &router,
	    NULL, &nop, &error), CM2_ERR_INTERNAL, &error);
	machine_close(&machine);
	router.action.errors = ARRAY_ERROR_BIT(ARRAY_ERROR_ROUTER);
	TEST_CHECK_STATUS(context, run_with_parts(context, &machine, &router,
	    NULL, &nop, &error), CM2_OK, &error);
	TEST_CHECK(context, read_element(&machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_PENDING_CODES, 0, 0) == 1, "the declared error "
	    "was not raised");
	machine_close(&machine);

	test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
	router.read_item = true;
	router.item = item_of(CM2_ARRAY_ITEM_WRITTEN, CM2_ARRAY_WRITTEN_A, 0,
	    0);
	TEST_CHECK_STATUS(context, run_with_parts(context, &machine, &router,
	    NULL, &nop, &error), CM2_ERR_INTERNAL, &error);
	machine_close(&machine);
	router.item = item_of(CM2_ARRAY_ITEM_PIPELINE,
	    CM2_ARRAY_PIPELINE_OUTPUTS, 0, 0);
	TEST_CHECK_STATUS(context, run_with_parts(context, &machine, &router,
	    NULL, &nop, &error), CM2_ERR_INTERNAL, &error);
	machine_close(&machine);
}

/*
 * One case of test_parts_reach(), with the NOP clocking both sections or,
 * partial, section 0 alone.
 */
static void
reach_case(test_context_t *context, bool wide, test_probe_t probe,
    test_target_t target, bool partial)
{
	static const char *const names[PROBE_COUNT] = {
		[PROBE_LANES] = "lanes", [PROBE_DATA_LANES] = "data lanes",
		[PROBE_CHIP_CYCLE] = "chip cycle", [PROBE_READ] = "read",
		[PROBE_CLOCKS] = "clocks",
		[PROBE_RAISE] = "raise", [PROBE_RAISE_ERROR] = "raise error",
		[PROBE_RECORD] = "record", [PROBE_ERROR_PIN] = "error pin",
		[PROBE_ERROR_CODES] = "error codes",
	};
	static const char *const targets[TARGET_COUNT] = {
		"its own section", "another section", "the sentinel",
	};
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	bool acts = probe >= PROBE_FIRST_ACT;
	bool no_chip = probe == PROBE_RAISE || probe == PROBE_RECORD;
	/* What the step itself resolves or decodes for a chip or section. */
	bool step_state = probe == PROBE_LANES || probe == PROBE_DATA_LANES ||
	    probe == PROBE_CHIP_CYCLE;
	bool other_unclocked = target == TARGET_OTHER && partial;
	bool allowed = target == TARGET_OWN ||
	    (target == TARGET_OTHER && wide && !acts &&
	    !(other_unclocked && step_state)) ||
	    (target == TARGET_SENTINEL && no_chip);
	test_part_t router;
	machine_t machine;
	cm2_array_view_t view;
	cm2_error_t error;
	cm2_status_t status;

	test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
	router.probe = probe;
	router.target = target;
	router.wide = wide;
	router.action.stops = ARRAY_STOP_BIT(ARRAY_STOP_PIN_TEST);
	router.action.errors = ARRAY_ERROR_BIT(ARRAY_ERROR_ROUTER);
	/* The lanes serve a part whose action declares the memory read. */
	router.action.reads = ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_MEMORY);
	if (!machine_init(context, &machine, 2048, 64, 2))
		return;
	install(&machine, &router);
	if (!machine_create(context, &machine))
		return;
	if (!partial)
		clock_all(&machine, &nop);
	status = issue(&machine, &nop, &error);
	if (status == CM2_OK)
		status = cm2_array_observe(machine.array, CM2_ARRAY_NOW, &view,
		    &error);
	TEST_CHECK(context, status == (allowed ? CM2_OK : CM2_ERR_INTERNAL),
	    "%s part, %s of %s, %s: status %d", wide ? "a wide" :
	    "an own-section", names[probe], targets[target], partial ?
	    "section 0 clocked" : "both clocked", (int)status);
	if (probe == PROBE_CLOCKS && allowed)
		TEST_CHECK(context, router.clocks_asked > 0 &&
		    (router.clocks_clocked == router.clocks_asked) ==
		    !other_unclocked && (router.clocks_clocked == 0) ==
		    other_unclocked, "%s part, clocks of %s, %s: %u of %u "
		    "answers clocked", wide ? "a wide" : "an own-section",
		    targets[target], partial ? "section 0 clocked" :
		    "both clocked", router.clocks_clocked,
		    router.clocks_asked);
	machine_close(&machine);
}

/*
 * Every indexed step function checks its index against the caller's
 * reach, in a machine of two sections of 1,024 processors, for a part of
 * its own section only and for one of the widest reach:
 * - a read of the own section succeeds; of the other section it fails
 *   for the narrow part and succeeds for the wide one;
 * - a stop, an error, an inference, the error pin and the error codes
 *   act on a chip of the step's own section, so another section's chip
 *   fails for either part;
 * - the sentinel index UINT32_MAX fails everywhere but where it means
 *   "no chip": a stop and an inference that name no chip;
 * - with a bundle that clocks section 0 alone, the wide part still reads
 *   section 1's state, which the bundle leaves as it was, but not what
 *   the step resolves or decodes there (lanes, data lanes, cycle):
 *   section 1 has none, and a part learns so first
 *   from array_step_clocks_chip(), which answers clocked exactly for a
 *   chip of a clocked section.
 */
static void
test_parts_reach(test_context_t *context)
{
	for (int partial = 0; partial < 2; partial++) {
		for (int wide = 0; wide < 2; wide++) {
			for (int probe = PROBE_NONE + 1; probe < PROBE_COUNT;
			    probe++) {
				for (int target = 0; target < TARGET_COUNT;
				    target++)
					reach_case(context, wide != 0,
					    (test_probe_t)probe,
					    (test_target_t)target,
					    partial != 0);
			}
		}
	}
}

/*
 * Receive order: a part that reads R in a LOADB, which loads R, and the
 * row's word in a STORE, which writes it, sees the values before the
 * step, and in a LOADA with BSEL, where chip 0 reads the part's value,
 * receives before the chips read it, on both of the packed engine's
 * steps; the admission takes all three bundles, in which the part only
 * receives.
 */
static void
test_parts_receive_order(test_context_t *context)
{
	cm2_bundle_t loadb = bundle_of(ARRAY_OP_LOADB, 0, 0, 0);
	cm2_bundle_t store = bundle_of(ARRAY_OP_STORE, 0x0007, 0, 1);
	cm2_bundle_t loada_bsel = bundle_of(ARRAY_OP_LOADA,
	    instr_put(0, INSTR_LOADA_BSEL, 1), 0, 0);
	test_part_t router;
	machine_t machine;
	cm2_error_t error;

	for (int one_pass = 0; one_pass < 2; one_pass++) {
		const char *step = one_pass ? "one pass allowed" :
		    "bus by bus";

		test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_LOADB);
		router.action.node_local = true;
		router.read_item = true;
		router.item = item_of(CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_R,
		    0, 0);
		TEST_CHECK_STATUS(context, run_on_step(context, &machine,
		    &router, &loadb, one_pass != 0, &error), CM2_OK, &error);
		TEST_CHECK(context, router.item_value == 0 && read_element(
		    &machine, CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_R, 0, 0) ==
		    0xabcd, "%s: the part saw R = 0x%llx", step,
		    (unsigned long long)router.item_value);
		check_step_taken(context, &machine, true, step);
		machine_close(&machine);

		test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_STORE);
		router.action.node_local = true;
		router.read_item = true;
		router.item = item_of(CM2_ARRAY_ITEM_MEMORY,
		    CM2_ARRAY_MEMORY_DATA, 0, 0);
		TEST_CHECK_STATUS(context, run_on_step(context, &machine,
		    &router, &store, one_pass != 0, &error), CM2_OK, &error);
		TEST_CHECK(context, router.item_value == 0xabcd &&
		    read_element(&machine, CM2_ARRAY_ITEM_MEMORY,
		    CM2_ARRAY_MEMORY_DATA, 0, 0) == 0, "%s: the part saw the "
		    "word 0x%llx", step,
		    (unsigned long long)router.item_value);
		check_step_taken(context, &machine, true, step);
		machine_close(&machine);

		/*
		 * In a LOADA with BSEL the chips read the part's value in
		 * their receive, after the part's own receive on both steps.
		 */
		test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_LOADA);
		router.action.node_local = true;
		TEST_CHECK_STATUS(context, run_on_step(context, &machine,
		    &router, &loada_bsel, one_pass != 0, &error), CM2_OK,
		    &error);
		TEST_CHECK(context, router.values > 0 &&
		    router.receives_at_value == 1, "%s: the value hook ran %u "
		    "times, first after %u receives", step, router.values,
		    router.receives_at_value);
		check_step_taken(context, &machine, true, step);
		machine_close(&machine);
	}

	/* A node-local part reading a section-wide element fails. */
	test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_LOADB);
	router.action.node_local = true;
	router.read_item = true;
	router.item = item_of(CM2_ARRAY_ITEM_SECTION,
	    CM2_ARRAY_SECTION_ALU_SUM, 0, 0);
	TEST_CHECK_STATUS(context, run_with_parts(context, &machine, &router,
	    NULL, &loadb, &error), CM2_ERR_INTERNAL, &error);
	machine_close(&machine);
}

/*
 * Run bundles on a machine with one installed part, observing after the
 * last; returns the status of the first call that fails.
 */
static cm2_status_t
run_bundles(test_context_t *context, machine_t *machine, test_part_t *part,
    uint32_t processors, const cm2_bundle_t *bundles, size_t count,
    cm2_array_issued_t *first_issued, cm2_error_t *error)
{
	cm2_array_issued_t issued;
	cm2_array_view_t view;
	cm2_status_t status = CM2_OK;

	cm2_error_clear(error);
	if (!machine_init(context, machine, processors, 64, 1))
		return (CM2_ERR_NOMEM);
	install(machine, part);
	if (!machine_create(context, machine))
		return (CM2_ERR_INVALID);
	for (size_t i = 0; i < count && status == CM2_OK; i++) {
		status = cm2_array_issue(machine->array, &bundles[i], &issued,
		    error);
		if (i == 0 && first_issued != NULL)
			*first_issued = issued;
	}
	if (status == CM2_OK)
		status = cm2_array_observe(machine->array, CM2_ARRAY_NOW,
		    &view, error);
	return (status);
}

/*
 * The part error code: a part that declares it raises it on a chip, the
 * bundle carries the error mark, and the code joins the error line of the
 * chip's half, which the sample of cycle M shows for bundle M - 3, without
 * entering the chip's error codes; the line shows it at that latency on
 * the step bus by bus as on the one-pass step, which the admission allows
 * for the LOADB. A part whose action does not declare the code fails the
 * array.
 */
static void
test_parts_part_error(test_context_t *context)
{
	cm2_bundle_t bundles[3];
	cm2_array_issued_t issued;
	test_part_t part;
	machine_t machine;
	cm2_error_t error;

	bundles[0] = bundle_of(ARRAY_OP_LOADB, 0, 0, 0);
	bundles[1] = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	bundles[2] = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	test_part_init(&part, CM2_ARRAY_PART_ROUTER, ARRAY_OP_LOADB);
	part.action.node_local = true;
	part.action.errors = ARRAY_ERROR_BIT(ARRAY_ERROR_PART);
	part.raise_error = ARRAY_ERROR_PART;
	TEST_CHECK_STATUS(context, run_bundles(context, &machine, &part, 32,
	    bundles, 2, &issued, &error), CM2_OK, &error);
	TEST_CHECK(context, issued.may_raise_error, "a bundle whose part "
	    "declares the part code is not marked may_raise_error");
	TEST_CHECK(context, sample(&machine, CM2_ARRAY_OUTPUT_ERROR, 0) == 0,
	    "the error line showed at M - 2");
	(void)issue(&machine, &bundles[2], &error);
	TEST_CHECK(context, sample(&machine, CM2_ARRAY_OUTPUT_ERROR, 0) == 1,
	    "the sample at M - 3 showed 0x%x, not half 0's line",
	    sample(&machine, CM2_ARRAY_OUTPUT_ERROR, 0));
	TEST_CHECK(context, read_element(&machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_ERROR_CODE, 0, 0) == 0, "the part code entered "
	    "chip 0's error codes: 0x%llx", (unsigned long long)read_element(
	    &machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_ERROR_CODE, 0, 0));
	machine_close(&machine);

	/* The same on the step bus by bus. */
	TEST_CHECK_STATUS(context, run_on_step(context, &machine, &part,
	    &bundles[0], false, &error), CM2_OK, &error);
	(void)issue(&machine, &bundles[1], &error);
	TEST_CHECK(context, sample(&machine, CM2_ARRAY_OUTPUT_ERROR, 0) == 0,
	    "bus by bus: the error line showed at M - 2");
	(void)issue(&machine, &bundles[2], &error);
	TEST_CHECK(context, sample(&machine, CM2_ARRAY_OUTPUT_ERROR, 0) == 1,
	    "bus by bus: the sample at M - 3 showed 0x%x",
	    sample(&machine, CM2_ARRAY_OUTPUT_ERROR, 0));
	machine_close(&machine);

	/* Undeclared: the array fails. */
	part.action.errors = 0;
	TEST_CHECK_STATUS(context, run_bundles(context, &machine, &part, 32,
	    bundles, 1, NULL, &error), CM2_ERR_INTERNAL, &error);
	machine_close(&machine);
}

/*
 * The issue hook narrows the part code: the mark follows what the hook
 * keeps, a part code raised in a bundle the hook left unmarked fails the
 * array, and the hook learns of a queued bundle whose action declares arms
 * until that bundle executes.
 */
static void
test_parts_issue_hook(test_context_t *context)
{
	cm2_bundle_t loadb = bundle_of(ARRAY_OP_LOADB, 0, 0, 0);
	cm2_bundle_t arming = bundle_of(ARRAY_OP_LOADB, 0x0040, 0, 0);
	cm2_array_issued_t issued;
	cm2_array_view_t view;
	test_part_t part;
	machine_t machine;
	cm2_error_t error;

	test_part_init(&part, CM2_ARRAY_PART_ROUTER, ARRAY_OP_LOADB);
	part.hooked = true;
	part.action.node_local = true;
	part.action.errors = ARRAY_ERROR_BIT(ARRAY_ERROR_PART);
	part.issue_keeps = ARRAY_ERROR_BIT(ARRAY_ERROR_PART);
	TEST_CHECK_STATUS(context, run_bundles(context, &machine, &part, 32,
	    &loadb, 1, &issued, &error), CM2_OK, &error);
	TEST_CHECK(context, issued.may_raise_error && part.issue_calls >= 1 &&
	    !part.issue_facts.lanes_may_fail_check &&
	    !part.issue_facts.queued_arming, "kept: mark %d, %u calls, "
	    "lanes %d, queued arming %d", (int)issued.may_raise_error,
	    part.issue_calls, (int)part.issue_facts.lanes_may_fail_check,
	    (int)part.issue_facts.queued_arming);
	machine_close(&machine);

	part.issue_keeps = 0;
	part.issue_calls = 0;
	TEST_CHECK_STATUS(context, run_bundles(context, &machine, &part, 32,
	    &loadb, 1, &issued, &error), CM2_OK, &error);
	TEST_CHECK(context, !issued.may_raise_error && part.issue_calls >= 1,
	    "narrowed: mark %d, %u calls", (int)issued.may_raise_error,
	    part.issue_calls);
	machine_close(&machine);

	/* Narrowed too far: the raise fails the array. */
	part.raise_error = ARRAY_ERROR_PART;
	TEST_CHECK_STATUS(context, run_bundles(context, &machine, &part, 32,
	    &loadb, 1, NULL, &error), CM2_ERR_INTERNAL, &error);
	machine_close(&machine);

	/* A queued arming bundle reaches the hook of a later issue. */
	part.raise_error = -1;
	part.arms_instr = 0x0040;
	if (!machine_init(context, &machine, 32, 64, 1))
		return;
	install(&machine, &part);
	if (!machine_create(context, &machine))
		return;
	(void)cm2_array_issue(machine.array, &arming, &issued, &error);
	(void)cm2_array_issue(machine.array, &loadb, &issued, &error);
	TEST_CHECK(context, part.issue_facts.queued_arming,
	    "the hook did not learn of the queued arming bundle");
	(void)cm2_array_observe(machine.array, CM2_ARRAY_NOW, &view, &error);
	(void)cm2_array_issue(machine.array, &loadb, &issued, &error);
	TEST_CHECK(context, !part.issue_facts.queued_arming,
	    "the arming bundle stayed queued after it executed");
	machine_close(&machine);
}

/*
 * The late global: an action that declares it asserts its half's line,
 * which the global sample of cycle M takes from bundle M - 3, one cycle
 * after the chips' lines, recording sprint-outputs. An action that does
 * not declare it fails the array.
 */
static void
test_parts_late_global(test_context_t *context)
{
	cm2_bundle_t bundles[3];
	test_part_t part;
	machine_t machine;
	cm2_error_t error;

	bundles[0] = bundle_of(ARRAY_OP_LOADB, 0, 0, 0);
	bundles[1] = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	bundles[2] = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	test_part_init(&part, CM2_ARRAY_PART_ROUTER, ARRAY_OP_LOADB);
	part.action.node_local = true;
	part.action.late_global = true;
	part.late_global = true;
	TEST_CHECK_STATUS(context, run_bundles(context, &machine, &part, 32,
	    bundles, 2, NULL, &error), CM2_OK, &error);
	TEST_CHECK(context, sample(&machine, CM2_ARRAY_OUTPUT_GLOBAL, 0) == 0,
	    "the late global showed at M - 2");
	(void)issue(&machine, &bundles[2], &error);
	TEST_CHECK(context, sample(&machine, CM2_ARRAY_OUTPUT_GLOBAL, 0) == 1 &&
	    recorded(&machine, CM2_INFERENCE_SPRINT_OUTPUTS),
	    "the sample at M - 3 showed 0x%x, sprint-outputs %d",
	    sample(&machine, CM2_ARRAY_OUTPUT_GLOBAL, 0),
	    (int)recorded(&machine, CM2_INFERENCE_SPRINT_OUTPUTS));
	machine_close(&machine);

	part.action.late_global = false;
	TEST_CHECK_STATUS(context, run_bundles(context, &machine, &part, 32,
	    bundles, 1, NULL, &error), CM2_ERR_INTERNAL, &error);
	machine_close(&machine);
}

/*
 * The node words: node n's word holds chip 2n's resolved data lanes in
 * bits 15:0 and chip 2n + 1's in 31:16, and each half's syndrome is its
 * check lanes XOR E of its data lanes; here the stored words, chip 3's
 * with one check bit inverted. An action that does not declare the memory
 * read cannot take them: the array fails.
 */
static void
test_parts_node_words(test_context_t *context)
{
	static const uint16_t data[4] = { 0xabcd, 0x1234, 0x0f0f, 0x8001 };
	cm2_bundle_t loadb = bundle_of(ARRAY_OP_LOADB, 0, 0, 0);
	cm2_array_view_t view;
	test_part_t part;
	machine_t machine;
	cm2_error_t error;

	test_part_init(&part, CM2_ARRAY_PART_ROUTER, ARRAY_OP_LOADB);
	part.action.node_local = true;
	part.action.reads = ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_MEMORY);
	part.node_words = true;
	if (!machine_init(context, &machine, 64, 64, 1))
		return;
	install(&machine, &part);
	if (!machine_create(context, &machine))
		return;
	for (uint32_t chip = 0; chip < 4; chip++) {
		(void)restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
		    CM2_ARRAY_MEMORY_DATA, chip, 0, data[chip]);
		(void)restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
		    CM2_ARRAY_MEMORY_CHECK, chip, 0, ecc_check_bits(data[chip]) ^
		    (chip == 3 ? 0x04 : 0));
	}
	TEST_CHECK_STATUS(context, issue(&machine, &loadb, &error), CM2_OK,
	    &error);
	TEST_CHECK_STATUS(context, cm2_array_observe(machine.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error);
	TEST_CHECK(context, part.words[0] == 0x1234abcd &&
	    part.words[1] == 0x80010f0f && part.syndromes[0] == 0 &&
	    part.syndromes[1] == 0 && part.syndromes[2] == 0 &&
	    part.syndromes[3] == 0x04, "words 0x%08x 0x%08x, syndromes "
	    "%02x %02x %02x %02x", part.words[0], part.words[1],
	    part.syndromes[0], part.syndromes[1], part.syndromes[2],
	    part.syndromes[3]);
	machine_close(&machine);

	/* Undeclared: the array fails. */
	part.action.reads = 0;
	if (!machine_init(context, &machine, 64, 64, 1))
		return;
	install(&machine, &part);
	if (!machine_create(context, &machine))
		return;
	(void)issue(&machine, &loadb, &error);
	TEST_CHECK_STATUS(context, cm2_array_observe(machine.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_ERR_INTERNAL, &error);
	machine_close(&machine);
}

/* Open a 64-processor machine with a part installed. */
static bool
open_with_part(test_context_t *context, machine_t *machine,
    test_part_t *part)
{
	if (!machine_init(context, machine, 64, 64, 1))
		return (false);
	install(machine, part);
	return (machine_create(context, machine));
}

/*
 * Per-node rows: a part whose action declares node_rows gives each node's
 * row through its rows hook, before any drive, and the memory port serves
 * every node at its own row, under each engine.
 * - A write: the part drives every lane and the chips' write enable
 *   stores node 0's word at row 5 and node 1's at row 9; MADDR's row, 0,
 *   keeps its word.
 * - Rows the nodes do not share are not marked written; a row both
 *   nodes use is, by a whole write and not by a write of one half.
 * - Writes of either half keep the other half's stored byte, chip by
 *   chip, and store the driven check bits; the other node's row keeps
 *   its word.
 * - A load: the node words come from each node's row.
 * - Lines above the memory's size alias through the row accessor,
 *   recorded in a cycle that reaches memory.
 * - A row the hook gives beyond the memory fails the array
 *   (test_parts_node_rows_failures()).
 * - A chip action that reads memory at MADDR's row beside the part's
 *   rows stops at decode as part-unmodeled, naming the part's action.
 */
static void
test_parts_node_rows(test_context_t *context)
{
	cm2_bundle_t nop_write = bundle_of(ARRAY_OP_NOP, 0, 0, 1);
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_bundle_t loadb = bundle_of(ARRAY_OP_LOADB, 0, 0, 0);
	cm2_array_view_t view;
	test_part_t part;
	machine_t machine;
	cm2_error_t error;

	test_part_init(&part, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
	part.rows_hook = true;
	part.action.node_local = true;
	part.action.node_rows = true;
	part.action.drives = ARRAY_BUS_MEMORY;
	part.buses = ARRAY_BUS_MEMORY;
	part.lanes[0] = 0x00ff;
	part.lanes[1] = 0xff00;
	part.lanes[2] = 0x003f;
	part.value = 0x5a15;
	part.node_lines[0] = 5;
	part.node_lines[1] = 9;
	if (!open_with_part(context, &machine, &part))
		return;
	(void)restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_DATA, 0, 0, 0xabcd);
	TEST_CHECK_STATUS(context, issue(&machine, &nop_write, &error), CM2_OK,
	    &error);
	for (uint32_t chip = 0; chip < 4; chip++) {
		uint32_t row = chip < 2 ? 5 : 9, other = chip < 2 ? 9 : 5;

		TEST_CHECK(context, read_element(&machine,
		    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, chip, row) ==
		    0x5a15 && read_element(&machine, CM2_ARRAY_ITEM_MEMORY,
		    CM2_ARRAY_MEMORY_CHECK, chip, row) == 0x15 &&
		    read_element(&machine, CM2_ARRAY_ITEM_MEMORY,
		    CM2_ARRAY_MEMORY_DATA, chip, other) == 0,
		    "chip %u: row %u holds 0x%04llx, row %u 0x%04llx", chip,
		    row, (unsigned long long)read_element(&machine,
		    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, chip, row),
		    other, (unsigned long long)read_element(&machine,
		    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, chip,
		    other));
	}
	TEST_CHECK(context, read_element(&machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_DATA, 0, 0) == 0xabcd && !exercised_at(
	    &machine, CM2_INFERENCE_MEMORY_ADDRESS_ALIAS, NULL),
	    "MADDR's row was written, or an alias recorded");
	TEST_CHECK(context, read_element(&machine, CM2_ARRAY_ITEM_WRITTEN,
	    CM2_ARRAY_WRITTEN_MEMORY, 0, 5) == 0 && read_element(&machine,
	    CM2_ARRAY_ITEM_WRITTEN, CM2_ARRAY_WRITTEN_MEMORY, 0, 9) == 0,
	    "a row only some nodes used was marked written");
	machine_close(&machine);

	/*
	 * Both nodes at row 5: a whole write marks the row written, a
	 * write of one half does not.
	 */
	part.node_lines[1] = 5;
	for (uint8_t we = 1; we <= 2; we++) {
		nop_write = bundle_of(ARRAY_OP_NOP, 0, 0, we);
		set_odd(&nop_write, true);
		if (!open_with_part(context, &machine, &part))
			return;
		TEST_CHECK_STATUS(context, issue(&machine, &nop_write, &error),
		    CM2_OK, &error);
		TEST_CHECK(context, read_element(&machine,
		    CM2_ARRAY_ITEM_WRITTEN, CM2_ARRAY_WRITTEN_MEMORY, 0, 5) ==
		    (we == 1), "WE-CNTL %u at one common row: written %llu",
		    we, (unsigned long long)read_element(&machine,
		    CM2_ARRAY_ITEM_WRITTEN, CM2_ARRAY_WRITTEN_MEMORY, 0, 5));
		machine_close(&machine);
	}
	part.node_lines[1] = 9;

	/*
	 * A write of the low half (WE-CNTL 2 with odd set): each chip's high
	 * half keeps its stored byte at its own row, and the check bits are
	 * the lanes the part drove.
	 */
	nop_write = bundle_of(ARRAY_OP_NOP, 0, 0, 2);
	set_odd(&nop_write, true);
	if (!open_with_part(context, &machine, &part))
		return;
	for (uint32_t chip = 0; chip < 4; chip++)
		(void)restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
		    CM2_ARRAY_MEMORY_DATA, chip, chip < 2 ? 5 : 9,
		    0xab00 | chip);
	TEST_CHECK_STATUS(context, issue(&machine, &nop_write, &error), CM2_OK,
	    &error);
	for (uint32_t chip = 0; chip < 4; chip++) {
		uint32_t row = chip < 2 ? 5 : 9;

		TEST_CHECK(context, read_element(&machine,
		    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, chip, row) ==
		    0xab15 && read_element(&machine, CM2_ARRAY_ITEM_MEMORY,
		    CM2_ARRAY_MEMORY_CHECK, chip, row) == 0x15, "the half "
		    "write, chip %u: row %u holds 0x%04llx", chip, row,
		    (unsigned long long)read_element(&machine,
		    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, chip, row));
	}
	machine_close(&machine);

	/*
	 * A write of the high half (WE-CNTL 2 with odd clear) of 0xcd15 at
	 * rows 5 and 9 over 0x12ab, a different low byte kept by each chip:
	 * each chip's word becomes 0xcd and its own low byte, its check bits
	 * the lanes the part drove, 0x15, and the row the other node uses
	 * keeps its word and check bits on every chip.
	 */
	nop_write = bundle_of(ARRAY_OP_NOP, 0, 0, 2);
	set_odd(&nop_write, false);
	part.value = 0xcd15;
	if (!open_with_part(context, &machine, &part))
		return;
	for (uint32_t chip = 0; chip < 4; chip++) {
		uint32_t row = chip < 2 ? 5 : 9, other = chip < 2 ? 9 : 5;

		(void)restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
		    CM2_ARRAY_MEMORY_DATA, chip, row, 0x12ab + 0x11 * chip);
		(void)restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
		    CM2_ARRAY_MEMORY_DATA, chip, other, 0x6600 + chip);
		(void)restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
		    CM2_ARRAY_MEMORY_CHECK, chip, other, 0x2a);
	}
	TEST_CHECK_STATUS(context, issue(&machine, &nop_write, &error), CM2_OK,
	    &error);
	for (uint32_t chip = 0; chip < 4; chip++) {
		uint32_t row = chip < 2 ? 5 : 9, other = chip < 2 ? 9 : 5;
		uint64_t expected = 0xcd00 | ((0x12ab + 0x11 * chip) & 0xff);
		uint64_t data = read_element(&machine, CM2_ARRAY_ITEM_MEMORY,
		    CM2_ARRAY_MEMORY_DATA, chip, row);
		uint64_t check = read_element(&machine, CM2_ARRAY_ITEM_MEMORY,
		    CM2_ARRAY_MEMORY_CHECK, chip, row);
		uint64_t other_data = read_element(&machine,
		    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, chip, other);
		uint64_t other_check = read_element(&machine,
		    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_CHECK, chip, other);

		TEST_CHECK(context, data == expected && check == 0x15 &&
		    other_data == 0x6600 + chip && other_check == 0x2a,
		    "the high half, chip %u: row %u holds 0x%04llx check "
		    "0x%02llx, expected 0x%04llx check 0x15; row %u holds "
		    "0x%04llx check 0x%02llx", chip, row,
		    (unsigned long long)data, (unsigned long long)check,
		    (unsigned long long)expected, other,
		    (unsigned long long)other_data,
		    (unsigned long long)other_check);
	}
	machine_close(&machine);
	part.value = 0x5a15;
	nop_write = bundle_of(ARRAY_OP_NOP, 0, 0, 1);

	/* A load at the nodes' rows, through lines that alias. */
	part.action.drives = 0;
	part.buses = 0;
	part.action.reads = ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_MEMORY);
	part.node_words = true;
	part.node_lines[0] = 0x40 | 7;
	part.node_lines[1] = 3;
	if (!open_with_part(context, &machine, &part))
		return;
	(void)restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_DATA, 0, 7, 0x1111);
	(void)restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_DATA, 1, 7, 0x2222);
	(void)restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_DATA, 2, 3, 0x3333);
	(void)restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_DATA, 3, 3, 0x4444);
	TEST_CHECK_STATUS(context, issue(&machine, &nop, &error), CM2_OK,
	    &error);
	TEST_CHECK_STATUS(context, cm2_array_observe(machine.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error);
	TEST_CHECK(context, part.words[0] == 0x22221111 &&
	    part.words[1] == 0x44443333 && exercised_at(
	    &machine, CM2_INFERENCE_MEMORY_ADDRESS_ALIAS, NULL),
	    "words 0x%08x 0x%08x", part.words[0], part.words[1]);
	machine_close(&machine);

	/* Beside a chip action that reads MADDR's row: a decode stop. */
	part.raw_rows = false;
	part.node_lines[0] = 5;
	part.op = ARRAY_OP_LOADB;
	part.action.name = "test part rows";
	part.receives = 0;
	if (!open_with_part(context, &machine, &part))
		return;
	(void)issue(&machine, &loadb, &error);
	TEST_CHECK(context, strcmp(stop_reason(&machine), "part-unmodeled") ==
	    0 && part.receives == 0, "beside a LOADB: stop %s, %u receives",
	    stop_reason(&machine), part.receives);
	machine_close(&machine);

	/*
	 * Beside another part that reaches memory at the cycle's row, by a
	 * read, a drive of the lanes or a possible drive: the same stop,
	 * naming the node_rows action, with no hook of either part run.
	 */
	{
		static const struct {
			const char	*what;
			uint64_t	 reads;
			uint8_t		 drives, may_drive;
		} others[] = {
			{ "a reading part",
			    ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_MEMORY), 0, 0 },
			{ "a part driving the lanes", 0, ARRAY_BUS_LO, 0 },
			{ "a part that may drive the lanes", 0, 0,
			    ARRAY_BUS_CHECK },
		};

		part.op = ARRAY_OP_NOP;
		for (size_t i = 0; i < CM2_NITEMS(others); i++) {
			test_part_t other;

			part.receives = 0;
			part.commits = 0;
			part.hook_count = 0;
			test_part_init(&other, CM2_ARRAY_PART_MATRIX_BOARD,
			    ARRAY_OP_NOP);
			other.action.node_local = true;
			other.action.reads = others[i].reads;
			other.action.drives = others[i].drives;
			other.action.may_drive = others[i].may_drive;
			if (!machine_init(context, &machine, 64, 64, 1))
				return;
			install(&machine, &part);
			install(&machine, &other);
			if (!machine_create(context, &machine))
				return;
			(void)issue(&machine, &nop, &error);
			TEST_CHECK(context, strcmp(stop_reason(&machine),
			    "part-unmodeled") == 0 && strcmp(stop_action(
			    &machine), part.action.name) == 0 &&
			    part.hook_count == 0 && other.hook_count == 0,
			    "beside %s: stop %s naming %s; %u and %u hooks run",
			    others[i].what, stop_reason(&machine),
			    stop_action(&machine), part.hook_count,
			    other.hook_count);
			machine_close(&machine);
		}
	}
}

/* Whether section s holds memory row `row` as written. */
static bool
memory_row_written(machine_t *machine, uint32_t s, uint32_t row)
{
	cm2_array_item_t item = item_of(CM2_ARRAY_ITEM_WRITTEN,
	    CM2_ARRAY_WRITTEN_MEMORY, 0, row);
	cm2_array_view_t view;
	uint64_t value = 0;

	item.section = s;
	if (cm2_array_observe(machine->array, CM2_ARRAY_NOW, &view,
	    NULL) == CM2_OK)
		(void)cm2_array_read(&view, &item, &value, NULL);
	return (value != 0);
}

/*
 * Open a 4,096-processor machine, 128 nodes in four blocks, in one or
 * two sections, with a part whose rows follow the sections.
 */
static bool
open_wide_with_part(test_context_t *context, machine_t *machine,
    test_part_t *part, uint32_t sections)
{
	if (!machine_init(context, machine, 4096, 64, sections))
		return (false);
	install(machine, part);
	return (machine_create(context, machine));
}

/*
 * The written bits of memory under per-node rows across blocks and
 * sections (section_memory_row(), memory_rows_written()), on 4,096
 * processors, 128 nodes in four blocks, with whole writes:
 * - one section, every node at row 5: row 5 written;
 * - one section, every node at row 5 but node 100, in the last block,
 *   at row 9: neither row written;
 * - two sections clocked together, section 0's nodes at row 5 and
 *   section 1's at row 9: row 5 written in section 0 alone and row 9 in
 *   section 1 alone; then section 1 clocked alone, its nodes at row 5:
 *   row 5 written there too;
 * - a load, row 5 written, every node at row 5: no power-up-zero; with
 *   node 100 at the unwritten row 9, power-up-zero.
 */
static void
test_parts_node_rows_coverage(test_context_t *context)
{
	cm2_bundle_t nop_write = bundle_of(ARRAY_OP_NOP, 0, 0, 1);
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	test_part_t part;
	machine_t machine;
	cm2_error_t error;

	test_part_init(&part, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
	part.rows_hook = true;
	part.rows_by_section = true;
	part.action.node_local = true;
	part.action.node_rows = true;
	part.action.drives = ARRAY_BUS_MEMORY;
	part.buses = ARRAY_BUS_MEMORY;
	part.lanes[0] = 0x00ff;
	part.lanes[1] = 0xff00;
	part.lanes[2] = 0x003f;
	part.value = 0x5a15;
	part.section_lines[0] = 5;
	part.section_lines[1] = 5;
	part.outlier_node = UINT32_MAX;
	if (!open_wide_with_part(context, &machine, &part, 1))
		return;
	TEST_CHECK_STATUS(context, issue(&machine, &nop_write, &error), CM2_OK,
	    &error);
	TEST_CHECK(context, memory_row_written(&machine, 0, 5), "every node "
	    "at row 5: the row is not written");
	machine_close(&machine);

	part.outlier_node = 100;
	part.outlier_lines = 9;
	if (!open_wide_with_part(context, &machine, &part, 1))
		return;
	TEST_CHECK_STATUS(context, issue(&machine, &nop_write, &error), CM2_OK,
	    &error);
	TEST_CHECK(context, !memory_row_written(&machine, 0, 5) &&
	    !memory_row_written(&machine, 0, 9) && read_element(&machine,
	    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, 200, 9) == 0x5a15,
	    "node 100 at row 9: row 5 written %d, row 9 written %d",
	    (int)memory_row_written(&machine, 0, 5),
	    (int)memory_row_written(&machine, 0, 9));
	machine_close(&machine);

	part.outlier_node = UINT32_MAX;
	part.section_lines[1] = 9;
	if (!open_wide_with_part(context, &machine, &part, 2))
		return;
	clock_all(&machine, &nop_write);
	cm2_bundle_set_one_group(&nop_write);
	TEST_CHECK_STATUS(context, issue(&machine, &nop_write, &error), CM2_OK,
	    &error);
	TEST_CHECK(context, memory_row_written(&machine, 0, 5) &&
	    !memory_row_written(&machine, 0, 9) &&
	    !memory_row_written(&machine, 1, 5) &&
	    memory_row_written(&machine, 1, 9), "two sections: row 5 "
	    "written %d and %d, row 9 written %d and %d",
	    (int)memory_row_written(&machine, 0, 5),
	    (int)memory_row_written(&machine, 1, 5),
	    (int)memory_row_written(&machine, 0, 9),
	    (int)memory_row_written(&machine, 1, 9));
	part.section_lines[1] = 5;
	nop_write.clocked = 2;
	cm2_bundle_set_one_group(&nop_write);
	TEST_CHECK_STATUS(context, issue(&machine, &nop_write, &error), CM2_OK,
	    &error);
	TEST_CHECK(context, memory_row_written(&machine, 1, 5), "section 1 "
	    "alone at row 5: the row is not written");
	machine_close(&machine);

	/* Loads: power-up-zero rests on every node's row. */
	part.action.drives = 0;
	part.buses = 0;
	part.action.reads = ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_MEMORY);
	part.section_lines[1] = 5;
	for (uint32_t outlier = 0; outlier < 2; outlier++) {
		part.outlier_node = outlier ? 100 : UINT32_MAX;
		if (!open_wide_with_part(context, &machine, &part, 1))
			return;
		mark_written(&machine, CM2_ARRAY_WRITTEN_MEMORY, 5);
		TEST_CHECK_STATUS(context, issue(&machine, &nop, &error),
		    CM2_OK, &error);
		TEST_CHECK(context, read_element(&machine,
		    CM2_ARRAY_ITEM_COUNTER, CM2_ARRAY_COUNTER_CYCLE, 0, 0) ==
		    1 &&
		    exercised_at(&machine,
		    CM2_INFERENCE_POWER_UP_ZERO, NULL) == (outlier == 1),
		    "a load, outlier %u: power-up-zero %d", outlier,
		    (int)exercised_at(&machine,
		    CM2_INFERENCE_POWER_UP_ZERO, NULL));
		machine_close(&machine);
	}
}

/* An element of a failed array, through the array's own reader. */
static uint64_t
failed_element(machine_t *machine, cm2_array_item_kind_t kind,
    uint32_t field, uint32_t chip, uint32_t row)
{
	cm2_array_item_t item = item_of(kind, field, chip, row);

	return (array_read_item(machine->array, &item));
}

/*
 * Check that a failed per-node-rows step left the machine as it was:
 * each chip's word at row 0, row 5 and far_row, the written bits of
 * those rows, the cycle count and the part's commits.
 */
static void
check_node_rows_unchanged(test_context_t *context, machine_t *machine,
    const test_part_t *part, const char *what, uint32_t far_row)
{
	const uint32_t rows[] = { 0, 5, far_row };

	for (size_t i = 0; i < CM2_NITEMS(rows); i++) {
		for (uint32_t chip = 0; chip < 4; chip++) {
			uint64_t data = failed_element(machine,
			    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, chip,
			    rows[i]);
			uint64_t expected = 0x0100 * (i + 1) + chip;

			TEST_CHECK(context, data == expected, "%s: chip %u, "
			    "row %u holds 0x%04llx, expected 0x%04llx", what,
			    chip, rows[i], (unsigned long long)data,
			    (unsigned long long)expected);
		}
		TEST_CHECK(context, failed_element(machine,
		    CM2_ARRAY_ITEM_WRITTEN, CM2_ARRAY_WRITTEN_MEMORY, 0,
		    rows[i]) == 0, "%s: row %u marked written", what, rows[i]);
	}
	TEST_CHECK(context, failed_element(machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CYCLE, 0, 0) == 0 && part->commits == 0,
	    "%s: cycle %llu, %u commits", what,
	    (unsigned long long)failed_element(machine,
	    CM2_ARRAY_ITEM_COUNTER, CM2_ARRAY_COUNTER_CYCLE, 0, 0),
	    part->commits);
}

/* Seed row 0, row 5 and far_row of each chip with distinct words. */
static void
seed_node_rows(machine_t *machine, uint32_t far_row)
{
	const uint32_t rows[] = { 0, 5, far_row };

	for (size_t i = 0; i < CM2_NITEMS(rows); i++) {
		for (uint32_t chip = 0; chip < 4; chip++)
			(void)restore_element(machine, CM2_ARRAY_ITEM_MEMORY,
			    CM2_ARRAY_MEMORY_DATA, chip, rows[i],
			    0x0100 * (i + 1) + chip);
	}
}

/*
 * A per-node-rows step that fails leaves the machine as it was, with whole
 * writes by a part driving every lane, on 64 processors with 65,536 rows:
 * - the rows hook gives node 0 a row beyond the memory: the array fails
 *   with an internal error;
 * - node 1's row lies in a unit of memory not yet committed, and the
 *   host refuses to commit it, after node 0's row reserved without a
 *   commit: the array fails with CM2_ERR_NOMEM, the packed engine
 *   having committed no unit, and destroy releases every charge;
 * - two parts take per-node rows in one cycle without reaching memory,
 *   which no decode stop catches: the array fails with an internal
 *   error.
 * In each, no word, written bit, cycle count or part commit changes.
 */
static void
test_parts_node_rows_failures(test_context_t *context)
{
	cm2_bundle_t nop_write = bundle_of(ARRAY_OP_NOP, 0, 0, 1);
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	const uint32_t far_row = 60000;
	cm2_array_view_t view;
	test_part_t part, second;
	machine_t machine;
	cm2_error_t error;

	test_part_init(&part, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
	part.rows_hook = true;
	part.action.node_local = true;
	part.action.node_rows = true;
	part.action.drives = ARRAY_BUS_MEMORY;
	part.buses = ARRAY_BUS_MEMORY;
	part.lanes[0] = 0x00ff;
	part.lanes[1] = 0xff00;
	part.lanes[2] = 0x003f;
	part.value = 0x5a15;

	/* A row beyond the memory. */
	part.raw_rows = true;
	part.node_lines[0] = 65536;
	part.node_lines[1] = 5;
	if (!machine_init(context, &machine, 64, 65536, 1))
		return;
	install(&machine, &part);
	if (!machine_create(context, &machine))
		return;
	seed_node_rows(&machine, far_row);
	(void)issue(&machine, &nop_write, &error);
	TEST_CHECK_STATUS(context, cm2_array_observe(machine.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_ERR_INTERNAL, &error);
	check_node_rows_unchanged(context, &machine, &part,
	    "a row beyond the memory", far_row);
	machine_close(&machine);

	/* The host refuses node 1's unit. */
	part.raw_rows = false;
	part.commits = 0;
	part.node_lines[0] = 5;
	part.node_lines[1] = far_row;
	if (cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_ARRAY_PACKED)) {
		const packed_engine_t *engine;
		uint64_t data_units, deviation_units;

		if (!machine_init(context, &machine, 64, 65536, 1))
			return;
		install(&machine, &part);
		if (!machine_create(context, &machine))
			return;
		engine = machine.array->engine;
		seed_node_rows(&machine, 9);
		for (uint32_t chip = 0; chip < 2; chip++)
			(void)restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
			    CM2_ARRAY_MEMORY_CHECK, chip, 5, 0x3f);
		data_units = engine->data.units_committed;
		deviation_units = engine->deviation.units_committed;
		cm2_vm_inject_failure(CM2_VM_COMMIT, 0);
		(void)issue(&machine, &nop_write, &error);
		(void)cm2_array_observe(machine.array, CM2_ARRAY_NOW, &view,
		    &error);
		cm2_vm_inject_failure(CM2_VM_COMMIT, UINT32_MAX);
		TEST_CHECK(context, cm2_array_run_state(machine.array) ==
		    CM2_ARRAY_FAILED && machine.array->failure_status ==
		    CM2_ERR_NOMEM && engine->data.units_committed ==
		    data_units && engine->deviation.units_committed ==
		    deviation_units, "the refused unit: run state %d with %s, "
		    "%llu data and %llu deviation units committed",
		    (int)cm2_array_run_state(machine.array),
		    cm2_status_name(machine.array->failure_status),
		    (unsigned long long)engine->data.units_committed,
		    (unsigned long long)engine->deviation.units_committed);
		check_node_rows_unchanged(context, &machine, &part,
		    "the refused unit", 9);
		TEST_CHECK(context, failed_element(&machine,
		    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, 2,
		    far_row) == 0, "the refused unit holds a word");
		machine_close(&machine);
		TEST_CHECK(context, cm2_budget_used(&machine.budget,
		    CM2_RESOURCE_HOST_MEMORY) == 0, "destroy keeps a charge");
	}

	/* Two parts' rows in one cycle, neither reaching memory. */
	part.action.drives = 0;
	part.buses = 0;
	part.commits = 0;
	part.node_lines[1] = 9;
	test_part_init(&second, CM2_ARRAY_PART_MATRIX_BOARD, ARRAY_OP_NOP);
	second.rows_hook = true;
	second.action.node_local = true;
	second.action.node_rows = true;
	second.node_lines[0] = 7;
	second.node_lines[1] = 7;
	if (!machine_init(context, &machine, 64, 65536, 1))
		return;
	install(&machine, &part);
	install(&machine, &second);
	if (!machine_create(context, &machine))
		return;
	seed_node_rows(&machine, far_row);
	(void)issue(&machine, &nop, &error);
	TEST_CHECK_STATUS(context, cm2_array_observe(machine.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_ERR_INTERNAL, &error);
	check_node_rows_unchanged(context, &machine, &part,
	    "two parts' rows", far_row);
	TEST_CHECK(context, second.commits == 0, "two parts' rows: the "
	    "second part committed");
	machine_close(&machine);
}

/*
 * The error mark of a load at per-node rows: the rows are known only in
 * the step, so at issue every row may be the one a node reaches. A part
 * loading at its rows, declaring the memory checks, with MADDR at the
 * clean row 0: no error is possible while no row deviates, and one is once
 * row 9, which no MADDR names, holds check bits off from its word.
 */
static void
test_parts_node_rows_deviation_mark(test_context_t *context)
{
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_array_issued_t issued;
	test_part_t part;
	machine_t machine;
	cm2_error_t error;

	test_part_init(&part, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
	part.rows_hook = true;
	part.action.node_local = true;
	part.action.node_rows = true;
	part.action.reads = ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_MEMORY);
	part.action.errors = ARRAY_ERROR_MEMORY_CHECKS;
	part.node_lines[0] = 5;
	part.node_lines[1] = 9;
	for (uint32_t deviating = 0; deviating < 2; deviating++) {
		if (!open_with_part(context, &machine, &part))
			return;
		if (deviating)
			(void)restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
			    CM2_ARRAY_MEMORY_CHECK, 2, 9, 0x01);
		TEST_CHECK_STATUS(context, cm2_array_issue(machine.array, &nop,
		    &issued, &error), CM2_OK, &error);
		TEST_CHECK(context, issued.may_raise_error == (deviating == 1),
		    "row 9 %s: the bundle %s raise an error",
		    deviating ? "deviating" : "clean",
		    issued.may_raise_error ? "may" : "may not");
		machine_close(&machine);
	}
}

/*
 * The order of a node_rows part's hooks in a step: the array settles the
 * part through its funnel, then calls the rows hook, then the drives, then
 * the receive and the commit. A write with the part driving the memory
 * lanes runs them all; the hooks' log must open with that order.
 */
static void
test_parts_rows_order(test_context_t *context)
{
	cm2_bundle_t nop_write = bundle_of(ARRAY_OP_NOP, 0, 0, 1);
	const char *first_s, *first_r, *first_d, *first_v, *first_c;
	test_part_t part;
	machine_t machine;
	cm2_error_t error;

	test_part_init(&part, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
	part.rows_hook = true;
	part.hooked = true;
	part.action.node_local = true;
	part.action.node_rows = true;
	part.action.drives = ARRAY_BUS_MEMORY;
	part.buses = ARRAY_BUS_MEMORY;
	part.lanes[0] = 0x00ff;
	part.lanes[1] = 0xff00;
	part.lanes[2] = 0x003f;
	part.value = 0x5a15;
	part.node_lines[0] = 5;
	part.node_lines[1] = 9;
	if (!open_with_part(context, &machine, &part))
		return;
	part.hook_count = 0;
	bzero(part.hooks, sizeof(part.hooks));
	TEST_CHECK_STATUS(context, issue(&machine, &nop_write, &error), CM2_OK,
	    &error);
	(void)read_element(&machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_DATA, 0, 5);
	first_s = strchr(part.hooks, 'S');
	first_r = strchr(part.hooks, 'R');
	first_d = strchr(part.hooks, 'D');
	first_v = strchr(part.hooks, 'V');
	first_c = strchr(part.hooks, 'C');
	TEST_CHECK(context, part.hook_count < sizeof(part.hooks) &&
	    first_s == part.hooks && first_r == first_s + 1 &&
	    first_d == first_r + 1 && first_v != NULL && first_v > first_d &&
	    first_c != NULL && first_c > first_v &&
	    strchr(first_d, 'R') == NULL, "the hooks ran in the order \"%s\"",
	    part.hooks);
	machine_close(&machine);
}

/*
 * Time and the funnel: each receive sees its section's count of clocked
 * bundles before the bundle; the settle hook runs only through the funnel,
 * between bundles, with every section's count; and a part reading a part's
 * state through the funnel during a step fails the step, which commits
 * nothing, and the array.
 */
static void
test_parts_clock_and_settle(test_context_t *context)
{
	cm2_bundle_t bundles[3];
	cm2_array_view_t view;
	const void *self = NULL;
	test_part_t part;
	machine_t machine;
	cm2_error_t error;

	bundles[0] = bundle_of(ARRAY_OP_LOADB, 0, 0, 0);
	bundles[1] = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	bundles[2] = bundle_of(ARRAY_OP_LOADB, 0, 0, 0);
	test_part_init(&part, CM2_ARRAY_PART_ROUTER, ARRAY_OP_LOADB);
	part.hooked = true;
	part.action.node_local = true;
	TEST_CHECK_STATUS(context, run_bundles(context, &machine, &part, 32,
	    bundles, 3, NULL, &error), CM2_OK, &error);
	TEST_CHECK(context, part.receives == 2 && part.clocks_seen[0] == 0 &&
	    part.clocks_seen[1] == 2 && part.settles == 0, "%u receives saw "
	    "clocks %llu and %llu; %u settles", part.receives,
	    (unsigned long long)part.clocks_seen[0],
	    (unsigned long long)part.clocks_seen[1], part.settles);
	TEST_CHECK_STATUS(context, cm2_array_observe(machine.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, array_part_settled_at(&view,
	    CM2_ARRAY_PART_ROUTER, &self, &error), CM2_OK, &error);
	TEST_CHECK(context, self == &part && part.settles == 1 &&
	    part.settle_clocks[0] == 3, "the funnel gave %p after %u settles "
	    "to %llu", self, part.settles,
	    (unsigned long long)part.settle_clocks[0]);
	TEST_CHECK_STATUS(context, array_part_settled_at(&view,
	    CM2_ARRAY_PART_MATRIX_BOARD, &self, &error), CM2_ERR_INVALID,
	    &error);
	(void)issue(&machine, &bundles[1], &error);
	TEST_CHECK_STATUS(context, array_part_settled_at(&view,
	    CM2_ARRAY_PART_ROUTER, &self, &error), CM2_ERR_INVALID, &error);
	machine_close(&machine);

	/* The read fails the step itself, which commits nothing. */
	part.read_settled = true;
	part.commits = 0;
	TEST_CHECK_STATUS(context, run_bundles(context, &machine, &part, 32,
	    bundles, 1, NULL, &error), CM2_ERR_INTERNAL, &error);
	TEST_CHECK(context, part.commits == 0, "the failed step committed "
	    "%u times", part.commits);
	machine_close(&machine);
}

/*
 * Creation when the host refuses a reservation or a commit: each of the
 * first calls in turn fails, creation fails with CM2_ERR_NOMEM and leaves
 * nothing charged, and once the injection lies beyond every call creation
 * succeeds.
 */
static void
test_creation_failures(test_context_t *context)
{
	static const cm2_vm_op_t ops[] = { CM2_VM_RESERVE, CM2_VM_COMMIT };

	for (size_t i = 0; i < CM2_NITEMS(ops); i++) {
		bool created = false;

		for (uint32_t successes = 0; successes < 16 && !created;
		    successes++) {
			machine_t machine;
			cm2_error_t error;
			cm2_status_t status;

			if (!machine_init(context, &machine, 64, 64, 1))
				return;
			cm2_vm_inject_failure(ops[i], successes);
			status = cm2_array_create(&machine.params,
			    &machine.array, &error);
			cm2_vm_inject_failure(ops[i], UINT32_MAX);
			created = status == CM2_OK;
			TEST_CHECK(context, created || status == CM2_ERR_NOMEM,
			    "op %d after %u: %s", (int)ops[i], successes,
			    cm2_status_name(status));
			TEST_CHECK(context, created || cm2_budget_used(
			    &machine.budget, CM2_RESOURCE_HOST_MEMORY) == 0,
			    "op %d after %u: a failed creation keeps a charge",
			    (int)ops[i], successes);
			TEST_CHECK(context, ops[i] != CM2_VM_RESERVE ||
			    successes > 0 || !created, "the first reservation "
			    "failed and creation succeeded");
			machine_close(&machine);
			TEST_CHECK(context, cm2_budget_used(&machine.budget,
			    CM2_RESOURCE_HOST_MEMORY) == 0, "op %d after %u: "
			    "destroy keeps a charge", (int)ops[i], successes);
		}
		TEST_CHECK(context, created, "op %d: creation never succeeded",
		    (int)ops[i]);
	}
}

/*
 * A unit commit the host refuses in the step. A parity-mode RUG-R-C writes
 * a nonzero word to a fresh row, so the packed engine commits the row's
 * data unit and then its deviation unit; with the second refused, the
 * array fails with CM2_ERR_NOMEM, the staged write is discarded (the row
 * still reads 0), the data unit stays committed and the deviation unit
 * does not, and destroy releases every charge.
 */
static void
test_commit_failure(test_context_t *context)
{
	cm2_bundle_t loadi = bundle_of(ARRAY_OP_LOADI, 0xffff, 0, 0);
	uint16_t rug = instr_put(instr_put(instr_put(0, INSTR_RUG_RW, 1),
	    INSTR_RUG_REG, RUG_REG_SINK), INSTR_RUG_PMODE, 1);
	cm2_bundle_t write = bundle_of(ARRAY_OP_RUG, rug, 5, 1);
	cm2_array_item_t word = item_of(CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_DATA, 0, 5);
	const packed_engine_t *engine;
	cm2_array_view_t view;
	machine_t machine;
	cm2_error_t error;

	if (!cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_ARRAY_PACKED))
		return;		/* the reference engine commits at creation */
	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	engine = machine.array->engine;
	TEST_CHECK_STATUS(context, issue(&machine, &loadi, &error), CM2_OK,
	    &error);
	TEST_CHECK_STATUS(context, cm2_array_observe(machine.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error);

	cm2_vm_inject_failure(CM2_VM_COMMIT, 1);
	TEST_CHECK_STATUS(context, issue(&machine, &write, &error), CM2_OK,
	    &error);
	(void)cm2_array_observe(machine.array, CM2_ARRAY_NOW, &view, &error);
	cm2_vm_inject_failure(CM2_VM_COMMIT, UINT32_MAX);
	TEST_CHECK(context, cm2_array_run_state(machine.array) ==
	    CM2_ARRAY_FAILED && machine.array->failure_status ==
	    CM2_ERR_NOMEM, "the array is %d with %s",
	    (int)cm2_array_run_state(machine.array),
	    cm2_status_name(machine.array->failure_status));
	TEST_CHECK(context, engine->data.units_committed == 1 &&
	    engine->deviation.units_committed == 0, "%llu data and %llu "
	    "deviation units committed",
	    (unsigned long long)engine->data.units_committed,
	    (unsigned long long)engine->deviation.units_committed);
	TEST_CHECK(context, array_read_item(machine.array, &word) == 0,
	    "the refused write left 0x%llx in its row",
	    (unsigned long long)array_read_item(machine.array, &word));
	machine_close(&machine);
	TEST_CHECK(context, cm2_budget_used(&machine.budget,
	    CM2_RESOURCE_HOST_MEMORY) == 0, "destroy keeps a charge");
}

/*
 * The path counters count committed bundles only. In strict mode a LOADI
 * of 0x0001 stops on loadi-bit-order, a bundle the chips take alone; it
 * leaves the cycle count and both bundle counters at 0.
 */
static void
test_counters_at_commit(test_context_t *context)
{
	static const cm2_array_counter_t counters[] = {
		CM2_ARRAY_COUNTER_CYCLE, CM2_ARRAY_COUNTER_SERIAL_BUNDLES,
		CM2_ARRAY_COUNTER_CHIPS_ALONE_BUNDLES,
	};
	cm2_bundle_t loadi = bundle_of(ARRAY_OP_LOADI, 0x0001, 0, 0);
	machine_t machine;
	cm2_error_t error;

	if (!machine_init(context, &machine, 32, 64, 1))
		return;
	machine.params.strict = true;
	if (!machine_create(context, &machine))
		return;
	TEST_CHECK_STATUS(context, issue(&machine, &loadi, &error), CM2_OK,
	    &error);
	TEST_CHECK(context, strcmp(stop_reason(&machine), "strict-inference")
	    == 0, "the LOADI stopped with %s", stop_reason(&machine));
	for (size_t i = 0; i < CM2_NITEMS(counters); i++) {
		uint64_t value = read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
		    counters[i], 0, 0);

		TEST_CHECK(context, value == 0, "counter %d is %llu after a "
		    "stop", (int)counters[i], (unsigned long long)value);
	}
	machine_close(&machine);
}

/*
 * The drains counter counts the drains that execute a bundle, however
 * many they execute: two queued bundles drain in one, and an observe
 * that finds the queue empty adds nothing. cm2_array_has_queued() tells
 * beforehand whether a drain will execute anything, and reading it
 * drains nothing.
 */
static void
test_drains_counter(test_context_t *context)
{
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	machine_t machine;
	cm2_error_t error;
	uint64_t drains;

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	TEST_CHECK(context, !cm2_array_has_queued(machine.array),
	    "a fresh array holds queued bundles");
	for (int i = 0; i < 2; i++)
		TEST_CHECK_STATUS(context, issue(&machine, &nop, &error),
		    CM2_OK, &error);
	TEST_CHECK(context, cm2_array_has_queued(machine.array),
	    "two bundles issued, none queued");
	/* Asked again: the first reading drained nothing. */
	TEST_CHECK(context, cm2_array_has_queued(machine.array),
	    "reading whether bundles are queued drained them");
	drains = read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_DRAINS, 0, 0);
	TEST_CHECK(context, drains == 1, "two bundles drained in %llu",
	    (unsigned long long)drains);
	TEST_CHECK(context, !cm2_array_has_queued(machine.array),
	    "bundles queued after a drain");
	drains = read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_DRAINS, 0, 0);
	TEST_CHECK(context, drains == 1, "an empty queue's observe counted: "
	    "%llu", (unsigned long long)drains);
	TEST_CHECK_STATUS(context, issue(&machine, &nop, &error), CM2_OK,
	    &error);
	drains = read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_DRAINS, 0, 0);
	TEST_CHECK(context, drains == 2, "a third bundle's drain: %llu",
	    (unsigned long long)drains);
	machine_close(&machine);
}

/*
 * The owner test: whether a cycle is the chips' alone or involves a part.
 * LOADA and STORE use no part: their effects on the router are kept by the
 * section's pending field, so with the router modeled a plain LOADA is the
 * chips' alone and the step never calls the router's receive. A LOADA with
 * BSEL declares the router's values, since a chip whose WDS is 19 loads B
 * from the route bus, so with the router modeled the owner test refuses
 * the cycle, yet the step calls none of the router's hooks: a value read
 * changes no part's state. With the router unmodeled the cycle is the
 * chips' alone, and a chip that reads the router stops in receive. A
 * ROUTE involves the router. The lights' code counts whatever the parts'
 * states.
 *
 * The one-pass admission, array_chips_alone(), admits every cycle the
 * owner test admits here and also the LOADA with BSEL and the strobing
 * STORE, in which the step bus by bus calls no rows, drive or resolve
 * hook; it refuses the ROUTE, whose opcode entry drives the lanes and
 * reads the router.
 */
static void
test_owner_test(test_context_t *context)
{
	static const struct {
		uint8_t		op;
		bool		bsel;
		uint8_t		enc_a;
		bool		router_modeled;
		bool		chips_only;
		bool		alone;
	} cases[] = {
		{ ARRAY_OP_LOADA, false, 0, false, true, true },
		{ ARRAY_OP_LOADA, false, 0, true, true, true },
		{ ARRAY_OP_LOADA, true, 0, false, true, true },
		{ ARRAY_OP_LOADA, true, 0, true, false, true },
		{ ARRAY_OP_LOADB, false, 0, true, true, true },
		{ ARRAY_OP_STORE, false, 0, false, true, true },
		{ ARRAY_OP_STORE, false, 0, true, true, true },
		{ ARRAY_OP_STORE, false, ENC_A_LATCH_LED, false, false, true },
		{ ARRAY_OP_ROUTE, false, 0, true, false, false },
	};
	static const struct {
		uint8_t		op;
		bool		bsel;
		uint32_t	receives;
	} runs[] = {
		{ ARRAY_OP_LOADA, false, 0 },
		{ ARRAY_OP_LOADA, true, 0 },
		{ ARRAY_OP_LOADB, false, 0 },
		{ ARRAY_OP_STORE, false, 0 },
	};
	test_part_t router;
	machine_t machine;
	cm2_error_t error;

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		cm2_cycle_fields_t fields;
		array_cycle_t cycle;
		array_stop_t stop = { .reason = ARRAY_STOP_NONE };
		bool chips_only, alone;

		if (!machine_init(context, &machine, 32, 64, 1))
			return;
		/* Installed, the router acts in ROUTE only. */
		test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_ROUTE);
		if (cases[i].router_modeled)
			install(&machine, &router);
		bzero(&fields, sizeof(fields));
		fields.cm_op = cases[i].op;
		fields.instr = cases[i].bsel ?
		    instr_put(0, INSTR_LOADA_BSEL, 1) : 0;
		fields.enc_a = cases[i].enc_a;
		bzero(&cycle, sizeof(cycle));
		array_decode(&machine.params, &fields, &cycle, &stop);
		array_select(&machine.params, 0, 0, &cycle, &stop);
		chips_only = array_cycle_chips_only(&cycle, 0);
		alone = array_chips_alone(&machine.params, &cycle, 0);
		TEST_CHECK(context, chips_only == cases[i].chips_only,
		    "case %zu: chips only %d", i, (int)chips_only);
		TEST_CHECK(context, alone == cases[i].alone, "case %zu: "
		    "admitted to the one pass %d", i, (int)alone);
		machine_close(&machine);
	}

	for (size_t i = 0; i < CM2_NITEMS(runs); i++) {
		cm2_bundle_t bundle = bundle_of(runs[i].op, runs[i].bsel ?
		    instr_put(0, INSTR_LOADA_BSEL, 1) : 0, 0, 0);

		test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_ROUTE);
		TEST_CHECK_STATUS(context, run_with_parts(context, &machine,
		    &router, NULL, &bundle, &error), CM2_OK, &error);
		TEST_CHECK(context, router.receives == runs[i].receives,
		    "run %zu: the router received %u times, expected %u", i,
		    router.receives, runs[i].receives);
		machine_close(&machine);
	}
}

/*
 * The lane rule of each group of memory lanes, on a machine without
 * parts. A NOP's chips drive no lane, so the rule is open on exactly the
 * groups the cycle writes: WE-CNTL 1 writes both halves, WE-CNTL 2 the
 * low half when the odd flip-flop is 1 and the high half when it is 0,
 * and a write of either half writes the check lanes. A STORE's chips
 * drive every memory lane, which closes the rule on all three. Each
 * group's verdict from array_lane_rule_open() is its bit of
 * array_lane_rules_open(), and the buses that are not memory lanes are
 * never open.
 */
static void
test_lane_rules_by_group(test_context_t *context)
{
	static const struct {
		uint8_t		op;
		uint8_t		we_cntl;
		bool		odd;
		uint8_t		open;	/* the expected ARRAY_BUS_ bits */
	} cases[] = {
		{ ARRAY_OP_NOP, 0, false, 0 },
		{ ARRAY_OP_NOP, 1, false, ARRAY_BUS_MEMORY },
		{ ARRAY_OP_NOP, 2, true, ARRAY_BUS_LO | ARRAY_BUS_CHECK },
		{ ARRAY_OP_NOP, 2, false, ARRAY_BUS_HI | ARRAY_BUS_CHECK },
		{ ARRAY_OP_STORE, 1, false, 0 },
	};
	static const array_bus_t buses[] = {
		ARRAY_BUS_LO, ARRAY_BUS_HI, ARRAY_BUS_CHECK, ARRAY_BUS_INSTR,
		ARRAY_BUS_CUBE, ARRAY_BUS_GLOBAL,
	};
	machine_t machine;

	if (!machine_init(context, &machine, 32, 64, 1))
		return;
	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		array_stop_t stop = { .reason = ARRAY_STOP_NONE };
		cm2_cycle_fields_t fields;
		array_cycle_t cycle;
		uint8_t open;

		bzero(&fields, sizeof(fields));
		fields.cm_op = cases[i].op;
		fields.we_cntl = cases[i].we_cntl;
		fields.odd = cases[i].odd;
		bzero(&cycle, sizeof(cycle));
		array_decode(&machine.params, &fields, &cycle, &stop);
		array_select(&machine.params, 0, 0, &cycle, &stop);

		open = array_lane_rules_open(&machine.params, &cycle, 0);
		TEST_CHECK(context, open == cases[i].open, "case %zu: open "
		    "groups 0x%x, expected 0x%x", i, (unsigned int)open,
		    (unsigned int)cases[i].open);
		for (size_t b = 0; b < CM2_NITEMS(buses); b++) {
			bool bus_open = array_lane_rule_open(&machine.params,
			    &cycle, 0, buses[b]);

			TEST_CHECK(context, bus_open ==
			    ((cases[i].open & buses[b]) != 0), "case %zu: bus "
			    "0x%x open %d", i, (unsigned int)buses[b],
			    (int)bus_open);
		}
	}
	machine_close(&machine);
}

/*
 * A part reached through a value read is held to the reading chips'
 * action: under a LOADA with BSEL, a node-local action, the value hook of
 * a part of the widest reach reads the reading chip's own planes, and its
 * read of a chip in another section fails the array. Chip 0's WDS 19 makes
 * it read the part's route bus; the step calls none of the part's hooks.
 */
static void
test_part_value_reach(test_context_t *context)
{
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA,
	    instr_put(0, INSTR_LOADA_BSEL, 1), 0, 0);
	cm2_array_view_t view;
	test_part_t router;
	machine_t machine;
	cm2_error_t error;

	for (int far = 0; far < 2; far++) {
		cm2_status_t status;

		test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_ROUTE);
		router.wide = true;
		router.value_reads = true;
		router.item = item_of(CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_A,
		    far ? 64 : 0, 0);
		if (!machine_init(context, &machine, 2048, 64, 2))
			return;
		install(&machine, &router);
		if (!machine_create(context, &machine))
			return;
		(void)restore_element(&machine, CM2_ARRAY_ITEM_CHIP,
		    CM2_ARRAY_CHIP_WDS, 0, 0, 19);
		status = issue(&machine, &loada, &error);
		if (status == CM2_OK)
			status = cm2_array_observe(machine.array,
			    CM2_ARRAY_NOW, &view, &error);
		TEST_CHECK(context, far ? status != CM2_OK : status == CM2_OK,
		    "%s chip: the value read returned status %d",
		    far ? "another section's" : "its own", (int)status);
		TEST_CHECK(context, router.receives == 0, "the read called the "
		    "part's receive %u times", router.receives);
		machine_close(&machine);
	}
}

/*
 * No step function reads the lights' state: array_step_read() of each
 * lights item, from a part's receive and from its value hook, which the
 * chips' drive calls in their own cycle, fails the array, naming the item
 * as observation-only state.
 */
static void
test_lights_refused_to_parts(test_context_t *context)
{
	static const cm2_array_item_t lights[] = {
		{ .kind = CM2_ARRAY_ITEM_CHIP,
		    .field = CM2_ARRAY_CHIP_LIGHT_LATCH },
		{ .kind = CM2_ARRAY_ITEM_CHIP,
		    .field = CM2_ARRAY_CHIP_LIGHT_LIT_BEFORE },
		{ .kind = CM2_ARRAY_ITEM_SECTION,
		    .field = CM2_ARRAY_SECTION_LIGHT_LATCHED_AT },
	};
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA,
	    instr_put(0, INSTR_LOADA_BSEL, 1), 0, 0);
	cm2_array_view_t view;
	test_part_t router;
	machine_t machine;
	cm2_error_t error;
	cm2_status_t status;

	for (size_t l = 0; l < CM2_NITEMS(lights); l++) {
		const char *name = cm2_array_field_info(lights[l].kind,
		    lights[l].field)->name;

		test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
		router.read_item = true;
		router.item = lights[l];
		status = run_with_parts(context, &machine, &router, NULL, &nop,
		    &error);
		TEST_CHECK(context, status == CM2_ERR_INTERNAL &&
		    strstr(error.message, "observation-only") != NULL,
		    "%s read in a receive: status %d, \"%s\"", name,
		    (int)status, error.message);
		machine_close(&machine);

		test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_ROUTE);
		router.value_reads = true;
		router.item = lights[l];
		if (!machine_init(context, &machine, 32, 64, 1))
			return;
		install(&machine, &router);
		if (!machine_create(context, &machine))
			return;
		(void)restore_element(&machine, CM2_ARRAY_ITEM_CHIP,
		    CM2_ARRAY_CHIP_WDS, 0, 0, 19);
		status = issue(&machine, &loada, &error);
		if (status == CM2_OK)
			status = cm2_array_observe(machine.array,
			    CM2_ARRAY_NOW, &view, &error);
		TEST_CHECK(context, status == CM2_ERR_INTERNAL &&
		    strstr(error.message, "observation-only") != NULL,
		    "%s read in a value hook: status %d, \"%s\"", name,
		    (int)status, error.message);
		machine_close(&machine);
	}
}

/*
 * The bundle fails the array on both of the packed engine's steps, with a
 * failure that names expected and is the same text on both.
 */
static void
check_fails_alike(test_context_t *context, test_part_t *part,
    const cm2_bundle_t *bundle, const char *expected, const char *what)
{
	char failure[2][CM2_ERROR_MESSAGE_MAX];
	machine_t machine;
	cm2_error_t error;

	for (int one_pass = 0; one_pass < 2; one_pass++) {
		cm2_status_t status = run_on_step(context, &machine, part,
		    bundle, one_pass != 0, &error);

		TEST_CHECK(context, status == CM2_ERR_INTERNAL &&
		    strstr(error.message, expected) != NULL, "%s, %s: status "
		    "%d, \"%s\"", what, one_pass ? "one pass allowed" :
		    "bus by bus", (int)status, error.message);
		(void)snprintf(failure[one_pass], sizeof(failure[one_pass]),
		    "%s", error.message);
		machine_close(&machine);
	}
	TEST_CHECK(context, strcmp(failure[0], failure[1]) == 0, "%s: the "
	    "failures differ: \"%s\" bus by bus, \"%s\" with the one pass",
	    what, failure[0], failure[1]);
}

/*
 * The lanes' gate: array_step_lanes(), array_step_data_lanes() and
 * array_step_node_words() serve a part only where its acting action
 * declares a memory read.
 * - A part whose action in a LOADA declares no memory read and that calls
 *   one of them from its receive fails the array, with the same text on
 *   both of the packed engine's steps; so does the value hook of a part
 *   that does not act, which a LOADA with BSEL calls on chip 0, whose WDS
 *   is 19, since the hook is gated as its part.
 * - A part that declares the read reads the resolved lanes: from its
 *   receive beside a STORE, on the step bus by bus, the chips' drive of
 *   chip 0, its C plane 0, and beside a NOP on either step chip 0's
 *   stored 0xabcd; from its value hook, in the LOADA with BSEL, the
 *   stored 0xabcd on either step.
 * - The front-panel lights' caller is refused by all three.
 */
static void
test_lane_gate(test_context_t *context)
{
	static const struct {
		test_step_call_t	 call;
		const char		*what;
	} reads[] = {
		{ CALL_LANES, "the lanes" },
		{ CALL_DATA_LANES, "the data lanes" },
		{ CALL_NODE_WORDS, "the node words" },
	};
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0, 0, 0);
	cm2_bundle_t loada_bsel = bundle_of(ARRAY_OP_LOADA,
	    instr_put(0, INSTR_LOADA_BSEL, 1), 0, 0);
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_bundle_t store = bundle_of(ARRAY_OP_STORE, 0x0007, 0, 1);
	char expected[128], what[128];
	test_part_t router;
	machine_t machine;
	cm2_error_t error;

	for (size_t r = 0; r < CM2_NITEMS(reads); r++) {
		for (int in_value = 0; in_value < 2; in_value++) {
			const char *hook = in_value ? "value hook" : "receive";
			const cm2_bundle_t *bundle = in_value ? &loada_bsel :
			    &loada;

			/*
			 * Undeclared: in the LOADA with BSEL the router acts
			 * in ROUTE only, so its value hook runs for a part
			 * that does not act.
			 */
			test_part_init(&router, CM2_ARRAY_PART_ROUTER,
			    in_value ? ARRAY_OP_ROUTE : ARRAY_OP_LOADA);
			router.call = reads[r].call;
			router.call_in_value = in_value != 0;
			(void)snprintf(expected, sizeof(expected), "router "
			    "read %s, which only the chips and a part whose "
			    "action declares a memory read may read",
			    reads[r].what);
			(void)snprintf(what, sizeof(what), "%s from an "
			    "undeclared %s", reads[r].what, hook);
			check_fails_alike(context, &router, bundle, expected,
			    what);

			/*
			 * Declared, on either step: the router acts and reads,
			 * in the LOADA with BSEL from its value hook, else
			 * from its receive beside a NOP.
			 */
			for (int one_pass = 0; one_pass < 2; one_pass++) {
				test_part_init(&router, CM2_ARRAY_PART_ROUTER,
				    in_value ? ARRAY_OP_LOADA : ARRAY_OP_NOP);
				router.action.reads =
				    ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_MEMORY);
				router.call = reads[r].call;
				router.call_in_value = in_value != 0;
				(void)snprintf(what, sizeof(what), "%s from a "
				    "declared %s, %s", reads[r].what, hook,
				    one_pass ? "one pass allowed" :
				    "bus by bus");
				TEST_CHECK_STATUS(context, run_on_step(context,
				    &machine, &router, in_value ? &loada_bsel :
				    &nop, one_pass != 0, &error), CM2_OK,
				    &error);
				TEST_CHECK(context, (router.call_result &
				    0xffff) == 0xabcd, "%s: 0x%08x", what,
				    router.call_result);
				check_step_taken(context, &machine, true,
				    what);
				machine_close(&machine);
			}
		}

		/* Declared beside a STORE, which drives chip 0's C, 0. */
		test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_STORE);
		router.action.reads = ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_MEMORY);
		router.call = reads[r].call;
		router.call_result = 0xffffffff;
		(void)snprintf(what, sizeof(what), "%s from a declared "
		    "receive beside a STORE", reads[r].what);
		TEST_CHECK_STATUS(context, run_on_step(context, &machine,
		    &router, &store, true, &error), CM2_OK, &error);
		TEST_CHECK(context, (router.call_result & 0xffff) == 0, "%s: "
		    "0x%08x", what, router.call_result);
		check_step_taken(context, &machine, false, what);
		machine_close(&machine);

		test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_LOADA);
		router.action.reads = ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_MEMORY);
		router.call = reads[r].call;
		router.call_as = ARRAY_CALLER_LIGHTS;
		(void)snprintf(expected, sizeof(expected), "the front-panel "
		    "lights read %s", reads[r].what);
		(void)snprintf(what, sizeof(what), "%s for the lights",
		    reads[r].what);
		check_fails_alike(context, &router, &loada, expected, what);
	}
}

/*
 * The router's ROUTE action declares the memory read its receive makes
 * through array_step_lanes(), so the lanes' gate serves it; a RUG write
 * of a router register declares none.
 */
static void
test_route_declares_memory_read(test_context_t *context)
{
	const uint64_t memory = ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_MEMORY);
	array_part_cycle_t slot;
	cm2_cycle_fields_t fields;

	bzero(&fields, sizeof(fields));
	fields.cm_op = ARRAY_OP_ROUTE;
	bzero(&slot, sizeof(slot));
	router_part_ops.decode(NULL, &fields, &slot);
	TEST_CHECK(context, slot.acts && (slot.action.reads & memory) != 0,
	    "the router's ROUTE action: acts %d, reads 0x%llx", (int)slot.acts,
	    (unsigned long long)slot.action.reads);

	bzero(&fields, sizeof(fields));
	fields.cm_op = ARRAY_OP_RUG;
	fields.instr = instr_put(instr_put(0, INSTR_RUG_AC, 1), INSTR_RUG_REG,
	    3);
	bzero(&slot, sizeof(slot));
	router_part_ops.decode(NULL, &fields, &slot);
	TEST_CHECK(context, slot.acts && (slot.action.reads & memory) == 0,
	    "the router's register write: acts %d, reads 0x%llx",
	    (int)slot.acts, (unsigned long long)slot.action.reads);
}

/*
 * array_step_read() serves a step only canonical state: each path
 * counter, whose value depends on the path a bundle took, fails the
 * array when a part reads it, and the cycle count, which is canonical,
 * reads as the count before the step, 1 after a first NOP.
 */
static void
test_step_read_canonical(test_context_t *context)
{
	cm2_bundle_t bundles[2];
	test_part_t router;
	machine_t machine;
	cm2_error_t error;

	bundles[0] = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	bundles[1] = bundle_of(ARRAY_OP_LOADB, 0, 0, 0);
	for (uint32_t c = 0; c < CM2_ARRAY_COUNTER_COUNT; c++) {
		const char *name = cm2_array_field_info(CM2_ARRAY_ITEM_COUNTER,
		    c)->name;
		cm2_status_t status;

		test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_LOADB);
		/* A counter belongs to the whole machine. */
		router.wide = true;
		router.read_item = true;
		router.item = item_of(CM2_ARRAY_ITEM_COUNTER, c, 0, 0);
		status = run_bundles(context, &machine, &router, 32, bundles,
		    2, NULL, &error);
		if (c == CM2_ARRAY_COUNTER_CYCLE)
			TEST_CHECK(context, status == CM2_OK &&
			    router.item_value == 1, "the cycle count: status "
			    "%d, read %llu", (int)status,
			    (unsigned long long)router.item_value);
		else
			TEST_CHECK(context, status == CM2_ERR_INTERNAL &&
			    strstr(error.message, "not canonical state") !=
			    NULL, "counter %s: status %d, \"%s\"", name,
			    (int)status, error.message);
		machine_close(&machine);
	}
}

/*
 * The light inputs serve the lights' receive alone: a part acting in a
 * strobing STORE that reads them as itself or as the chips fails the
 * array, with the same text on both steps; without the read the strobe
 * runs, the lights' receive taking the inputs.
 */
static void
test_light_inputs_refused(test_context_t *context)
{
	cm2_bundle_t strobe = bundle_of(ARRAY_OP_STORE,
	    instr_put(0, INSTR_STORE_FLAGW, 7), 0, 0);
	test_part_t router;
	machine_t machine;
	cm2_error_t error;

	for (int s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
		strobe.section[s].fields.enc_a = ENC_A_LATCH_LED;
	test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_STORE);
	router.call = CALL_LIGHT_INPUTS;
	check_fails_alike(context, &router, &strobe, "router read the light "
	    "inputs, which only the front-panel lights read",
	    "the light inputs for a part");
	router.call_as = ARRAY_CALLER_CHIPS;
	check_fails_alike(context, &router, &strobe, "the chips read the "
	    "light inputs, which only the front-panel lights read",
	    "the light inputs for the chips");

	router.call = CALL_NONE;
	for (int one_pass = 0; one_pass < 2; one_pass++) {
		TEST_CHECK_STATUS(context, run_on_step(context, &machine,
		    &router, &strobe, one_pass != 0, &error), CM2_OK, &error);
		check_step_taken(context, &machine, true, "the strobe");
		machine_close(&machine);
	}
}

/*
 * The cube pins serve the chips alone: a part that reads them from its
 * receive fails the array on both steps, in a bundle that does not latch
 * and so resolves no pins.
 */
static void
test_cube_pins_refused(test_context_t *context)
{
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0, 0, 0);
	test_part_t router;

	test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_LOADA);
	router.call = CALL_CUBE_PINS;
	check_fails_alike(context, &router, &loada, "only the chips read the "
	    "cube pins", "the cube pins for a part");
}

/*
 * The hook observation of the one-pass admission. Spies wrap the rows,
 * drive, resolve, value and receive hooks of every modeled part; a spy
 * wraps only a hook the part has, so the step sees the same set of
 * hooks, finds its part by the self the hook receives, notes the call
 * against the executing bundle and calls the part's own hook. In a
 * bundle the admission takes (array_bundle_t.chips_alone), the step bus
 * by bus must call no rows or drive hook, and a resolve or value hook
 * before its first receive only while it resolves the cube pins, which
 * the one-pass step runs through the same function: the memory lanes
 * and the instruction bus resolved, the cube pins and the global lines
 * not yet. At its first receive the step must hold no error code and no
 * failure, and a stop or an inference record only in a bundle whose cube
 * bus runs (array_bundle_t.cube_bus): outside the cube bus the drive and
 * resolve phase raised, recorded and failed nothing. The expectation is
 * the calls the step makes, not the admission's definition, so a hook
 * call behind a predicate the admission does not negate fails here.
 */
typedef enum spy_hook {
	SPY_ROWS,
	SPY_DRIVE,
	SPY_RESOLVE,
	SPY_VALUE,
	SPY_RECEIVE
} spy_hook_t;

static const char *const spy_hook_names[] = {
	[SPY_ROWS] = "rows", [SPY_DRIVE] = "drive", [SPY_RESOLVE] = "resolve",
	[SPY_VALUE] = "value", [SPY_RECEIVE] = "receive",
};

typedef struct spy_state {
	/* Each spied part's own hooks and self, and the spies' hooks. */
	const cm2_array_part_ops_t	*real[CM2_ARRAY_PART_COUNT];
	const void			*self[CM2_ARRAY_PART_COUNT];
	cm2_array_part_ops_t		 ops[CM2_ARRAY_PART_COUNT];
	/* The executing bundle, by its cycle, and whether it received. */
	bool				 in_bundle;
	uint64_t			 cycle;
	bool				 received;
	/* Every drive call, by part, in admitted bundles or not. */
	uint64_t			 drive_calls[CM2_ARRAY_PART_COUNT];
	/*
	 * Of the executing bundle: the buses resolved at the first resolve
	 * call and at the first receive (resolved_at_resolve is 0 while no
	 * resolve came); and of every bundle since the spies' install,
	 * whether a read of a wire output gave a nonzero value.
	 */
	bool				 resolve_seen;
	uint8_t				 resolved_at_resolve;
	uint8_t				 resolved_at_receive;
	bool				 wire_out_nonzero;
	/* Admitted bundles that reached a receive, and the violations. */
	uint64_t			 admitted;
	uint64_t			 violations;
	char				 first_violation[160];
} spy_state_t;

/* A hook receives only its part's self, so the spies' state is here. */
static spy_state_t spies;

static void
spy_violation(const array_step_t *step, int part, const char *what)
{
	if (spies.violations++ != 0)
		return;
	(void)snprintf(spies.first_violation, sizeof(spies.first_violation),
	    "cycle %llu, %s: %s", (unsigned long long)step->bundle->cycle,
	    cm2_array_part_name((cm2_array_part_t)part), what);
}

/*
 * Whether the step has raised, recorded or failed nothing so far that
 * the drive and resolve phase may not: an error code or a failure ever,
 * and a stop or an inference record outside a bundle whose cube bus
 * runs.
 */
static bool
step_holds_nothing(const array_step_t *step)
{
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++) {
		if (step->errors_raised[s])
			return (false);
	}
	if (step->failed)
		return (false);
	return (step->bundle->cube_bus || (step->stop.reason ==
	    ARRAY_STOP_NONE && step->recorded_count == 0));
}

/*
 * Whether the step bus by bus is resolving the cube pins: in its fixed
 * order the memory lanes and the instruction bus have resolved, and the
 * cube pins and the global lines have not.
 */
static bool
step_resolving_cube(const array_step_t *step)
{
	const uint8_t before = ARRAY_BUS_MEMORY | ARRAY_BUS_INSTR;
	const uint8_t from = ARRAY_BUS_CUBE | ARRAY_BUS_GLOBAL;

	return ((step->resolved & (before | from)) == before);
}

static void
spy_note(const array_step_t *step, int part, spy_hook_t hook)
{
	const array_bundle_t *bundle = step->bundle;

	if (!spies.in_bundle || bundle->cycle != spies.cycle) {
		spies.in_bundle = true;
		spies.cycle = bundle->cycle;
		spies.received = false;
		spies.resolve_seen = false;
		spies.resolved_at_resolve = 0;
	}
	if (hook == SPY_DRIVE)
		spies.drive_calls[part]++;
	if (hook == SPY_RESOLVE && !spies.resolve_seen) {
		spies.resolve_seen = true;
		spies.resolved_at_resolve = step->resolved;
	}
	if (hook == SPY_RECEIVE && !spies.received)
		spies.resolved_at_receive = step->resolved;
	if (!bundle->chips_alone)
		return;
	switch (hook) {
	case SPY_ROWS:
	case SPY_DRIVE:
		spy_violation(step, part, spy_hook_names[hook]);
		break;
	case SPY_RESOLVE:
		if (spies.received || !step_resolving_cube(step))
			spy_violation(step, part, "resolve outside the cube "
			    "bus");
		break;
	case SPY_VALUE:
		if (!spies.received && !step_resolving_cube(step))
			spy_violation(step, part, "value before a receive, "
			    "outside the cube bus");
		break;
	case SPY_RECEIVE:
		if (spies.received)
			break;
		spies.received = true;
		spies.admitted++;
		if (!step_holds_nothing(step))
			spy_violation(step, part, "the step raised, recorded "
			    "or failed before its first receive");
		break;
	}
}

static int
spy_part(const void *self)
{
	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		if (spies.real[p] != NULL && spies.self[p] == self)
			return (p);
	}
	(void)fprintf(stderr, "test_array_api: a spy of no spied part\n");
	abort();
}

static void
spy_rows(const void *self, array_step_t *step, array_range_t range,
    uint32_t *rows)
{
	int p = spy_part(self);

	spy_note(step, p, SPY_ROWS);
	spies.real[p]->rows(self, step, range, rows);
}

static void
spy_drive(const void *self, const array_step_t *step, array_bus_t bus,
    array_range_t range, array_part_drive_t *mine)
{
	int p = spy_part(self);

	spy_note(step, p, SPY_DRIVE);
	spies.real[p]->drive(self, step, bus, range, mine);
}

static void
spy_resolve(const void *self, const array_step_t *step,
    const array_part_drive_t *chips, array_cube_pins_t *out)
{
	int p = spy_part(self);

	spy_note(step, p, SPY_RESOLVE);
	spies.real[p]->resolve(self, step, chips, out);
}

static uint16_t
spy_value(const void *self, array_step_t *step, array_part_value_t what,
    uint32_t chip, uint32_t arg)
{
	int p = spy_part(self);
	uint16_t value;

	spy_note(step, p, SPY_VALUE);
	value = spies.real[p]->value(self, step, what, chip, arg);
	if (what == ARRAY_VALUE_WIRE_OUT && value != 0)
		spies.wire_out_nonzero = true;
	return (value);
}

static void
spy_receive(void *self, array_step_t *step, array_range_t range)
{
	int p = spy_part(self);

	spy_note(step, p, SPY_RECEIVE);
	spies.real[p]->receive(self, step, range);
}

/*
 * Before an array is created over params: the test part every in the
 * direct path's slot, acting in every cycle with an action that declares
 * nothing the admission reads, so that every step calls a receive; then
 * spies on every modeled part, every among them. The spies' state starts
 * afresh. Every part must have a distinct self.
 */
static void
spy_install(cm2_array_params_t *params, test_part_t *every)
{
	bzero(&spies, sizeof(spies));
	test_part_init(every, CM2_ARRAY_PART_DIRECT_PATH, ARRAY_OP_NOP);
	every->every_cycle = true;
	params->part_state[CM2_ARRAY_PART_DIRECT_PATH] =
	    CM2_ARRAY_PART_MODELED;
	params->part_ops[CM2_ARRAY_PART_DIRECT_PATH] = &test_part_ops;
	params->part_config[CM2_ARRAY_PART_DIRECT_PATH] = every;
	params->part_self[CM2_ARRAY_PART_DIRECT_PATH] = every;
	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		const cm2_array_part_ops_t *real = params->part_ops[p];
		cm2_array_part_ops_t *spy = &spies.ops[p];

		if (params->part_state[p] != CM2_ARRAY_PART_MODELED)
			continue;
		spies.real[p] = real;
		spies.self[p] = params->part_self[p];
		*spy = *real;
		spy->rows = real->rows != NULL ? spy_rows : NULL;
		spy->drive = real->drive != NULL ? spy_drive : NULL;
		spy->resolve = real->resolve != NULL ? spy_resolve : NULL;
		spy->value = real->value != NULL ? spy_value : NULL;
		spy->receive = real->receive != NULL ? spy_receive : NULL;
		params->part_ops[p] = spy;
	}
}

/*
 * Spy on a generator machine that has not stepped, under its own fast
 * paths: its array is created again over the same parts with the spies
 * and the every-cycle test part installed.
 */
static bool
spy_on_machine_as_is(test_context_t *context, array_gen_machine_t *machine,
    test_part_t *every)
{
	cm2_error_t error;

	cm2_array_destroy(machine->array);
	machine->array = NULL;
	spy_install(&machine->params, every);
	return (TEST_REQUIRE_STATUS(context, cm2_array_create(&machine->params,
	    &machine->array, &error), CM2_OK, &error));
}

/*
 * Spy on a generator machine that has not stepped, with array-chips-alone
 * off, so that every bundle takes the step bus by bus.
 */
static bool
spy_on_machine(test_context_t *context, array_gen_machine_t *machine,
    test_part_t *every)
{
	machine->params.fastpaths = cm2_fastpath_set_without(
	    machine->params.fastpaths, CM2_FASTPATH_ARRAY_CHIPS_ALONE);
	return (spy_on_machine_as_is(context, machine, every));
}

/* A bundle with room for a cycle per section, as the queue holds one. */
static array_bundle_t *
bundle_room(void)
{
	return (calloc(1, sizeof(array_bundle_t) +
	    CM2_ARRAY_MAX_SECTIONS * sizeof(array_cycle_t)));
}

/*
 * The admission of records on an array: their decode into a bundle,
 * which a caller may decode into again, sets chips_alone; *decode_stop
 * tells whether the decode stopped them.
 */
static bool
decoded_alone(cm2_array_t *array, const cm2_bundle_t *records,
    array_bundle_t *into, bool *decode_stop)
{
	array_decode_bundle(array, records, 0, into);
	*decode_stop = into->decode_stop.reason != ARRAY_STOP_NONE;
	return (into->chips_alone);
}

/* Restore one item, failing the case if the array refuses it. */
static bool
restore_pinned(test_context_t *context, cm2_array_t *array,
    cm2_array_item_t item, uint64_t value)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, cm2_array_restore(array, &item,
	    value, &error), CM2_OK, &error));
}

/*
 * The state of the pinned cases. Every chip's WDS is 19, so that a LOADA
 * with BSEL reads the router's route bus and a RUG read of cube-out the
 * router's wire output. Every chip's Led-Enable is set and every
 * section's carry table is all ones, so a strobing STORE's global term is
 * whether COND is nonzero: COND is 0x0101 on the even chips and zero on
 * the odd ones. A strobe lights a light where Led-Enable is set and the
 * term is 0 (array_lights_lit_word()), chip 1's and not chip 0's.
 */
static bool
pinned_state(test_context_t *context, cm2_array_t *array)
{
	cm2_array_item_t carry = item_of(CM2_ARRAY_ITEM_SECTION,
	    CM2_ARRAY_SECTION_ALU_CARRY, 0, 0);

	for (uint32_t chip = 0; chip < array->chips; chip++) {
		if (!restore_pinned(context, array, item_of(
		    CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS, chip, 0), 19) ||
		    !restore_pinned(context, array, item_of(
		    CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_LED_ENABLE, chip, 0),
		    1) ||
		    !restore_pinned(context, array, item_of(
		    CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_COND, chip, 0),
		    chip % 2 == 0 ? 0x0101 : 0))
			return (false);
	}
	for (carry.section = 0; carry.section < array->params.sections;
	    carry.section++) {
		if (!restore_pinned(context, array, carry, 0xff))
			return (false);
	}
	return (true);
}

/*
 * The words a pinned case's machines hold at rows 0 and 1 of every chip,
 * the rows its records name: none written, so the rows lie in a unit no
 * write has committed; random words with their check bits, with one
 * check bit off or with two off; or words a STORE wrote in parity mode.
 */
typedef enum pinned_words {
	PINNED_UNCOMMITTED,
	PINNED_CLEAN,
	PINNED_SINGLE,
	PINNED_DOUBLE,
	PINNED_PARITY,
	PINNED_WORDS_COUNT
} pinned_words_t;

static const char *const pinned_words_names[] = {
	[PINNED_UNCOMMITTED] = "uncommitted", [PINNED_CLEAN] = "clean",
	[PINNED_SINGLE] = "single-bit", [PINNED_DOUBLE] = "double-bit",
	[PINNED_PARITY] = "parity-written",
};

/*
 * The cube controls a pinned case gives every chip, Which-Dims-Send and
 * Which-Dims-Receive, and one chip, other_chip, with values of its own
 * (CM2_ARRAY_NO_CHIP for none).
 */
typedef struct pinned_cube {
	uint8_t		wds;
	uint8_t		wdr;
	uint32_t	other_chip;
	uint8_t		other_wds;
	uint8_t		other_wdr;
} pinned_cube_t;

/*
 * The router of a pinned case: modeled, as created; modeled with a busy
 * heart, its valves open, forward or turned backward (pinned_busy()); or
 * unmodeled. Every machine has a router, so none is absent.
 */
typedef enum pinned_router {
	PINNED_ROUTER_RESET,
	PINNED_ROUTER_BUSY,
	PINNED_ROUTER_BUSY_BACKWARD,
	PINNED_ROUTER_UNMODELED
} pinned_router_t;

/*
 * What a pinned case's machines hold beyond the pinned state: FPUs of a
 * type, the words at rows 0 and 1, and with error_enables SPRINT's
 * configuration register holding ERROR-EN, ERR-ON-SBE and ERR-ON-DBE in
 * every node, so a load that detects raises the part code; the I/O
 * system where io is not NULL; and for the cube bus's cases, a machine
 * of `processors` in one section where that is not 0, strict mode, the
 * router's state and the chips' cube controls where cube is not NULL.
 */
typedef struct pinned_setup {
	cm2_fpu_t		 fpu;
	pinned_words_t		 words;
	bool			 error_enables;
	const cm2_io_config_t	*io;	/* NULL: no I/O system */
	uint32_t		 processors;
	bool			 strict;
	pinned_router_t		 router;
	const pinned_cube_t	*cube;
} pinned_setup_t;

static const pinned_setup_t	pinned_plain = {
	.fpu = CM2_FPU_NONE, .words = PINNED_UNCOMMITTED,
	.error_enables = false,
};

/* SPRINT's configuration bits error_enables sets. */
#define PINNED_ERROR_ENABLES	0x000d

/* A bundle clocking `sections` sections of one partition group. */
static cm2_bundle_t
pinned_bundle(uint32_t sections, uint8_t op, uint16_t instr, uint8_t we_cntl)
{
	cm2_bundle_t bundle = bundle_of(op, instr, 0, we_cntl);

	bundle.clocked = (uint8_t)((1U << sections) - 1);
	cm2_bundle_set_one_group(&bundle);
	return (bundle);
}

/* A SPRINT word beside a NOP in every section of a pinned bundle. */
static cm2_bundle_t
pinned_sprint_word(uint32_t sections, uint8_t sprint_op, uint16_t instr)
{
	cm2_bundle_t bundle = pinned_bundle(sections, ARRAY_OP_NOP, instr, 0);

	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
		bundle.section[s].fields.sprint_op = sprint_op;
	return (bundle);
}

/*
 * The pinned machine without its state: the generator's, with the
 * router, the cube wires, the matrix boards' bounded model and SPRINT
 * modeled with the setup's FPUs, of one section or two of one partition
 * group, or of the setup's processors in one section; in strict mode
 * where the setup says so. With the setup's io the I/O system is modeled
 * with its board or none, and SPRINT has no FPUs; without it the I/O
 * system is absent. A section has 1,024 processors, or 8,192 with a
 * board, which needs whole backplanes. With the router unmodeled the
 * array is created again without its model.
 */
static bool
pinned_machine_create(test_context_t *context, array_gen_machine_t *machine,
    uint32_t sections, cm2_fastpath_set_t fastpaths,
    const pinned_setup_t *setup)
{
	uint32_t section_processors =
	    setup->io != NULL && setup->io->framebuffer ? 8192 : 1024;
	array_gen_shape_t shape = {
		.processors = setup->processors != 0 ? setup->processors :
		    section_processors * sections,
		.memory_bits = 64, .sections = sections,
		.chip_kind = CM2_CHIP_BETA, .strict = setup->strict,
	};
	cm2_array_params_t *params = &machine->params;
	const int router = CM2_ARRAY_PART_ROUTER;
	cm2_error_t error;

	if (setup->io == NULL) {
		if (!TEST_REQUIRE_STATUS(context,
		    array_gen_machine_create_sprint_fpu(machine, &shape,
		    CM2_SPRINT_VERSION_2, setup->fpu, fastpaths, &error),
		    CM2_OK, &error))
			return (false);
	} else {
		if (!TEST_REQUIRE(context, setup->fpu == CM2_FPU_NONE, "an I/O "
		    "setup with FPUs"))
			return (false);
		if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create_io(
		    machine, &shape, CM2_SPRINT_VERSION_2, setup->io, fastpaths,
		    &error), CM2_OK, &error))
			return (false);
	}
	if (setup->router != PINNED_ROUTER_UNMODELED)
		return (true);
	cm2_array_destroy(machine->array);
	machine->array = NULL;
	params->part_state[router] = CM2_ARRAY_PART_UNMODELED;
	params->part_ops[router] = NULL;
	params->part_config[router] = NULL;
	params->part_self[router] = NULL;
	if (TEST_REQUIRE_STATUS(context, cm2_array_create(params,
	    &machine->array, &error), CM2_OK, &error))
		return (true);
	array_gen_machine_destroy(machine);
	return (false);
}

/*
 * A busy heart on every chip, as the router-wires benchmark builds it:
 * random valves, merges and cells within a Beta's five rows, a random
 * backward entry and last cycle, and random message, request and latch
 * state, from a fixed seed so that every machine of a case gets the
 * same; turned backward where asked. The router's state is written in
 * place, as the router's own tests do, before any bundle runs.
 */
static void
pinned_busy(array_gen_machine_t *machine, bool backward)
{
	router_state_t *state = router_current(machine->net.router);
	array_gen_random_t random;

	array_gen_seed(&random, UINT64_C(0xb05e7a11));
	for (uint32_t chip = 0; chip < machine->array->chips; chip++) {
		router_chip_t *router = &state->chip[chip];
		uint64_t draw;

		for (uint32_t d = 0; d < 12; d++) {
			router->live.dimension[d] =
			    (uint16_t)(array_gen_next(&random) & 0x3ff);
			router->live.cell_s[d] =
			    (uint8_t)(array_gen_next(&random) & 0x1f);
			router->live.cell_h[d] =
			    (uint8_t)(array_gen_next(&random) & 0x1f);
		}
		draw = array_gen_next(&random);
		router->live.bwd_entry = (uint8_t)(draw & 0x1f);
		router->live.last_cycle = (uint8_t)(draw >> 5 & 0x3f);
		router->live.fwd_msgp = (uint8_t)(draw >> 11 & 0x1f);
		router->live.exit[0] = (uint8_t)(draw >> 16 & 0x1f);
		router->deferred.rbi = (uint8_t)(draw >> 24 & 0xff);
		router->deferred.heart_out = (uint8_t)(draw >> 32 & 0x1f);
		router->live.backward = backward;
	}
}

/* Every chip's cube controls as a pinned case gives them. */
static bool
pinned_cube_controls(test_context_t *context, cm2_array_t *array,
    const pinned_cube_t *cube)
{
	for (uint32_t chip = 0; chip < array->chips; chip++) {
		bool other = chip == cube->other_chip;

		if (!restore_pinned(context, array, item_of(
		    CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS, chip, 0),
		    other ? cube->other_wds : cube->wds) ||
		    !restore_pinned(context, array, item_of(
		    CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDR, chip, 0),
		    other ? cube->other_wdr : cube->wdr))
			return (false);
	}
	return (true);
}

/* Issue one bundle of a setup, which must run. */
static bool
pinned_setup_run(test_context_t *context, array_gen_machine_t *machine,
    const cm2_bundle_t *bundle, const char *what)
{
	cm2_array_issued_t issued;
	cm2_array_view_t view;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, cm2_array_issue(machine->array,
	    bundle, &issued, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, cm2_array_observe(machine->array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error))
		return (false);
	return (TEST_REQUIRE(context, cm2_array_run_state(machine->array) ==
	    CM2_ARRAY_RUNNING, "the setup's %s stopped the machine", what));
}

/*
 * Put a created pinned machine in the pinned state (pinned_state()) and
 * the setup's words and enables: the words at rows 0 and 1 by restore,
 * or by a parity-mode STORE of a C plane restored with them; the enables
 * by loading SPRINT's bypass with LBL and LBH and writing the
 * configuration register from it with a SPRINT-RUG word.
 */
static bool
pinned_prepare(test_context_t *context, array_gen_machine_t *machine,
    const pinned_setup_t *setup)
{
	static const uint8_t flips[PINNED_WORDS_COUNT] = {
		[PINNED_SINGLE] = 0x01, [PINNED_DOUBLE] = 0x03,
	};
	cm2_array_t *array = machine->array;
	uint32_t sections = machine->params.sections;

	if (!pinned_state(context, array))
		return (false);
	if (setup->cube != NULL && !pinned_cube_controls(context, array,
	    setup->cube))
		return (false);
	if (setup->router == PINNED_ROUTER_BUSY ||
	    setup->router == PINNED_ROUTER_BUSY_BACKWARD)
		pinned_busy(machine, setup->router ==
		    PINNED_ROUTER_BUSY_BACKWARD);
	for (uint32_t row = 0; row < 2 &&
	    setup->words != PINNED_UNCOMMITTED; row++) {
		for (uint32_t chip = 0; chip < array->chips; chip++) {
			uint16_t word = (uint16_t)(0x9e37 * (chip + 1) +
			    0x1234 * row);
			uint8_t check = (uint8_t)(ecc_check_bits(word) ^
			    flips[setup->words]);

			if (setup->words == PINNED_PARITY) {
				if (!restore_pinned(context, array, item_of(
				    CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_C,
				    chip, 0), word))
					return (false);
				continue;
			}
			if (!restore_pinned(context, array, item_of(
			    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, chip,
			    row), word) ||
			    !restore_pinned(context, array, item_of(
			    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_CHECK, chip,
			    row), check))
				return (false);
		}
		if (setup->words == PINNED_PARITY) {
			cm2_bundle_t store = pinned_bundle(sections,
			    ARRAY_OP_STORE, 0x8007, 1);

			for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
				store.section[s].fields.maddr = row;
			if (!pinned_setup_run(context, machine, &store,
			    "parity-mode STORE"))
				return (false);
		}
	}
	if (setup->error_enables) {
		cm2_bundle_t lbl = pinned_sprint_word(sections, SPRINT_RIG_LBL,
		    PINNED_ERROR_ENABLES);
		cm2_bundle_t lbh = pinned_sprint_word(sections, SPRINT_RIG_LBH,
		    0);
		cm2_bundle_t write = pinned_sprint_word(sections,
		    SPRINT_RIG_RUG, sprint_rig_rug(false, 4, false));

		if (!pinned_setup_run(context, machine, &lbl, "LBL") ||
		    !pinned_setup_run(context, machine, &lbh, "LBH") ||
		    !pinned_setup_run(context, machine, &write,
		    "configuration write"))
			return (false);
	}
	return (true);
}

/*
 * The machine of the pinned cases (pinned_machine_create()) in the
 * pinned state and the setup's words and enables (pinned_prepare()).
 */
static bool
pinned_machine_open(test_context_t *context, array_gen_machine_t *machine,
    uint32_t sections, cm2_fastpath_set_t fastpaths,
    const pinned_setup_t *setup)
{
	if (!pinned_machine_create(context, machine, sections, fastpaths,
	    setup))
		return (false);
	return (pinned_prepare(context, machine, setup));
}

/* Issue a bundle and execute it; the status of the first call to fail. */
static cm2_status_t
issue_and_run(cm2_array_t *array, const cm2_bundle_t *bundle,
    cm2_error_t *error)
{
	cm2_array_issued_t issued;
	cm2_array_view_t view;
	cm2_status_t status;

	status = cm2_array_issue(array, bundle, &issued, error);
	if (status == CM2_OK)
		status = cm2_array_observe(array, CM2_ARRAY_NOW, &view, error);
	return (status);
}

/*
 * Whether two drained arrays of one shape differ in the front-panel
 * lights' items, which are observation-only and so outside the
 * canonical state.
 */
static bool
lights_differ(const cm2_array_t *a, const cm2_array_t *b)
{
	static const uint32_t chip_fields[] = {
		CM2_ARRAY_CHIP_LIGHT_LATCH, CM2_ARRAY_CHIP_LIGHT_LIT_BEFORE,
	};
	cm2_array_item_t item;

	for (size_t f = 0; f < CM2_NITEMS(chip_fields); f++) {
		item = item_of(CM2_ARRAY_ITEM_CHIP, chip_fields[f], 0, 0);
		for (item.chip = 0; item.chip < a->chips; item.chip++) {
			if (array_read_item(a, &item) !=
			    array_read_item(b, &item))
				return (true);
		}
	}
	item = item_of(CM2_ARRAY_ITEM_SECTION,
	    CM2_ARRAY_SECTION_LIGHT_LATCHED_AT, 0, 0);
	for (item.section = 0; item.section < a->params.sections;
	    item.section++) {
		if (array_read_item(a, &item) != array_read_item(b, &item))
			return (true);
	}
	return (false);
}

/* A bundle fact a pinned case may check. */
typedef enum pinned_fact {
	FACT_ANY,
	FACT_CLEAR,
	FACT_SET
} pinned_fact_t;

/*
 * What a pinned case expects of its bundle: whether the one pass takes
 * it, or that its decode stops it; the stop its run ends in, by name
 * (NULL: none checked); its cube_bus and lanes_read; an inference its
 * run records (CM2_INFERENCE_NONE: none checked); and that the spied run
 * read a nonzero wire output from the router.
 */
typedef struct pinned_expect {
	bool		 admitted;
	bool		 decode_stop;
	const char	*stop;
	pinned_fact_t	 cube_bus;
	pinned_fact_t	 lanes_read;
	cm2_inference_t	 recorded;
	bool		 wire_out_nonzero;
} pinned_expect_t;

/* Whether a bundle fact is as a pinned case expects it. */
static bool
fact_as_expected(pinned_fact_t expected, bool fact)
{
	return (expected == FACT_ANY || fact == (expected == FACT_SET));
}

/*
 * The decode of a pinned case on its machine: the admission, the decode
 * stop and the bundle facts are as the case expects. A bundle the decode
 * stops never steps, so its admission is not judged.
 */
static void
check_pinned_decode(test_context_t *context, const char *name,
    cm2_array_t *array, const cm2_bundle_t *bundle,
    const pinned_expect_t *expect)
{
	array_bundle_t *decoded = bundle_room();
	bool alone, decode_stop;

	if (!TEST_REQUIRE(context, decoded != NULL, "out of memory"))
		return;
	alone = decoded_alone(array, bundle, decoded, &decode_stop);
	TEST_CHECK(context, decode_stop == expect->decode_stop &&
	    (decode_stop || alone == expect->admitted), "%s: decoded %s the "
	    "one pass%s", name, alone ? "onto" : "off", decode_stop ?
	    ", stopping" : "");
	TEST_CHECK(context, fact_as_expected(expect->cube_bus,
	    decoded->cube_bus) && fact_as_expected(expect->lanes_read,
	    decoded->lanes_read), "%s: cube_bus %d, lanes_read %d", name,
	    (int)decoded->cube_bus, (int)decoded->lanes_read);
	free(decoded);
}

/*
 * The stop a machine's array holds, reason "none" while it runs, with the
 * inference of a strict-inference stop.
 */
static cm2_array_stop_info_t
machine_stop(array_gen_machine_t *machine)
{
	cm2_array_stop_info_t stop = { .reason = "none" };
	cm2_array_view_t view;

	if (cm2_array_observe(machine->array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK || cm2_array_read_stop(&view, &stop, NULL) !=
	    CM2_OK) {
		bzero(&stop, sizeof(stop));
		stop.reason = "none";
	}
	return (stop);
}

/*
 * Whether a pinned case's run gave the inference it expects: recorded,
 * or, where the run stopped on it in strict mode, its strict-inference
 * stop's.
 */
static bool
expected_inference(array_gen_machine_t *machine,
    const cm2_array_stop_info_t *stop, const pinned_expect_t *expect)
{
	if (expect->recorded == CM2_INFERENCE_NONE)
		return (true);
	if (strcmp(stop->reason, "strict-inference") == 0)
		return (stop->inference == expect->recorded);
	return (array_gen_exercised(machine, expect->recorded, NULL));
}

/*
 * One pinned case, a bundle on the pinned machine of `sections`:
 * - its decode is as expected (check_pinned_decode());
 * - the unit-scale engine pair: run with array-chips-alone on and off
 *   from the same state, the two machines agree on the canonical state,
 *   the sense pipelines and the parts' states among it, the run state and
 *   stop, the inference record and the lights' items; the stop and the
 *   inference are the ones expected; the chips-alone counter shows the
 *   bundle took the one pass exactly when admitted and committed, in a
 *   set that runs the packed engine with array-chips-alone, since a
 *   bundle that stops commits nothing;
 * - the hook observation, on a machine with spies: no spy sees a call
 *   the admission rules out, an admitted bundle reaches a receive, and
 *   where expected the router gave a nonzero wire output.
 * Every machine is put in the pinned state and the setup's words,
 * enables, router and cube controls first; the counts are taken from
 * there.
 */
static void
check_pinned_case(test_context_t *context, const char *name,
    uint32_t sections, const cm2_bundle_t *bundle,
    const pinned_setup_t *setup, const pinned_expect_t *expect)
{
	cm2_fastpath_set_t off = cm2_fastpath_set_without(context->fastpaths,
	    CM2_FASTPATH_ARRAY_CHIPS_ALONE);
	bool one_pass = cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_ARRAY_PACKED) && cm2_fastpath_enabled(
	    context->fastpaths, CM2_FASTPATH_ARRAY_CHIPS_ALONE);
	bool stepped = expect->admitted && !expect->decode_stop;
	char difference[CM2_ERROR_MESSAGE_MAX];
	array_gen_machine_t on_machine, off_machine, spied;
	array_gen_rows_t rows = { .count = 0 };
	cm2_array_stop_info_t stop;
	test_part_t every;
	cm2_error_t error;
	uint64_t one_pass_bundles, admitted_before;
	bool committed;

	if (!pinned_machine_open(context, &on_machine, sections,
	    context->fastpaths, setup))
		return;
	check_pinned_decode(context, name, on_machine.array, bundle, expect);

	one_pass_bundles = counter_of(on_machine.array,
	    CM2_ARRAY_COUNTER_CHIPS_ALONE_BUNDLES);
	if (pinned_machine_open(context, &off_machine, sections, off, setup)) {
		(void)issue_and_run(on_machine.array, bundle, &error);
		(void)issue_and_run(off_machine.array, bundle, &error);
		TEST_CHECK(context, !array_gen_differ(&on_machine, &off_machine,
		    true, &rows, difference, sizeof(difference)), "%s: the "
		    "steps differ: %s", name, difference);
		TEST_CHECK(context, !lights_differ(on_machine.array,
		    off_machine.array), "%s: the lights differ", name);
		stop = machine_stop(&on_machine);
		TEST_CHECK(context, expect->stop == NULL ||
		    strcmp(stop.reason, expect->stop) == 0, "%s: stopped with "
		    "%s, expected %s", name, stop.reason, expect->stop != NULL ?
		    expect->stop : "any");
		TEST_CHECK(context, expected_inference(&on_machine, &stop,
		    expect), "%s: inference %d neither recorded nor stopped "
		    "on", name, (int)expect->recorded);
		committed = strcmp(stop.reason, "none") == 0;
		one_pass_bundles = counter_of(on_machine.array,
		    CM2_ARRAY_COUNTER_CHIPS_ALONE_BUNDLES) - one_pass_bundles;
		TEST_CHECK(context, one_pass_bundles == (one_pass && stepped &&
		    committed ? 1 : 0), "%s: %llu bundles took the one pass",
		    name, (unsigned long long)one_pass_bundles);
		array_gen_machine_destroy(&off_machine);
	}
	array_gen_machine_destroy(&on_machine);

	if (!pinned_machine_create(context, &spied, sections, off, setup))
		return;
	if (spy_on_machine(context, &spied, &every) &&
	    pinned_prepare(context, &spied, setup)) {
		admitted_before = spies.admitted;
		(void)issue_and_run(spied.array, bundle, &error);
		TEST_CHECK(context, spies.violations == 0, "%s: %llu hook "
		    "calls the admission rules out; the first: %s", name,
		    (unsigned long long)spies.violations,
		    spies.first_violation);
		TEST_CHECK(context, spies.admitted - admitted_before ==
		    (stepped ? 1 : 0), "%s: %llu admitted bundles reached a "
		    "receive", name, (unsigned long long)(spies.admitted -
		    admitted_before));
		TEST_CHECK(context, !expect->wire_out_nonzero ||
		    spies.wire_out_nonzero, "%s: every wire output read was 0",
		    name);
	}
	array_gen_machine_destroy(&spied);
}

/*
 * A pinned case expected to run without a decode stop, taken by the one
 * pass exactly when admitted says.
 */
static void
check_pinned_setup(test_context_t *context, const char *name,
    uint32_t sections, const cm2_bundle_t *bundle, bool admitted,
    const pinned_setup_t *setup)
{
	const pinned_expect_t expect = { .admitted = admitted };

	check_pinned_case(context, name, sections, bundle, setup, &expect);
}

/*
 * Each clocked section of the pinned machine of two sections passes
 * array_chips_alone() alone, and the bundle is kept off the one pass all
 * the same: by its lane condition, a part reading the lanes while some
 * section's chips drive them.
 */
static void
check_sections_alone(test_context_t *context, const cm2_bundle_t *bundle)
{
	array_gen_machine_t machine;
	array_bundle_t *decoded = bundle_room();
	bool decode_stop;

	if (!TEST_REQUIRE(context, decoded != NULL, "out of memory"))
		return;
	if (pinned_machine_open(context, &machine, 2, context->fastpaths,
	    &pinned_plain)) {
		bool alone = decoded_alone(machine.array, bundle, decoded,
		    &decode_stop);

		ARRAY_FOREACH_CLOCKED(s, decoded->clocked)
			TEST_CHECK(context, array_chips_alone(
			    &machine.params, array_bundle_cycle(decoded, s), s),
			    "section %u alone is refused", s);
		TEST_CHECK(context, !alone && decoded->lanes_read &&
		    !decode_stop, "the two sections: admitted %d, parts "
		    "reading the lanes %d", (int)alone,
		    (int)decoded->lanes_read);
		array_gen_machine_destroy(&machine);
	}
	free(decoded);
}

/* One pinned case on the pinned machine as pinned_state() leaves it. */
static void
check_pinned(test_context_t *context, const char *name, uint32_t sections,
    const cm2_bundle_t *bundle, bool admitted)
{
	check_pinned_setup(context, name, sections, bundle, admitted,
	    &pinned_plain);
}

/* A RUG word: RW 1 reads; AC 1 moves A (R-A, W-A), AC 0 moves C. */
static uint16_t
rug_instr(uint16_t rw, uint16_t ac, uint16_t reg)
{
	return (instr_put(instr_put(instr_put(0, INSTR_RUG_RW, rw),
	    INSTR_RUG_AC, ac), INSTR_RUG_REG, reg));
}

/*
 * A LOADA under each CUBE-CNTL code, with the router and the cube wires
 * modeled, in one section and in two sections of one partition group of
 * which section 1 latches under code 7. Every bundle is admitted, code 7
 * though no chip sends under it, and so are codes 1 and 4, which only
 * send, alone and beside the latching section that hears them; the one
 * pass runs the cube bus through step_bus(). cube_bus is set exactly
 * where a section of the bundle latches: codes 2, 3, 5, 6 and 7 alone,
 * every code beside section 1.
 */
static void
test_admission_cube_codes(test_context_t *context)
{
	char name[64];

	for (uint8_t code = 0; code < 8; code++) {
		cm2_bundle_t alone = pinned_bundle(1, ARRAY_OP_LOADA, 0, 0);
		cm2_bundle_t paired = pinned_bundle(2, ARRAY_OP_LOADA, 0, 0);
		bool latches = code != 0 && code != 1 && code != 4;
		pinned_expect_t expect = {
			.admitted = true,
			.cube_bus = latches ? FACT_SET : FACT_CLEAR,
		};

		alone.section[0].fields.cube_cntl = code;
		(void)snprintf(name, sizeof(name), "a LOADA under code %u",
		    code);
		check_pinned_case(context, name, 1, &alone, &pinned_plain,
		    &expect);

		paired.section[0].fields.cube_cntl = code;
		paired.section[1].fields.cube_cntl = 7;
		expect.cube_bus = FACT_SET;
		(void)snprintf(name, sizeof(name), "a LOADA under code %u "
		    "beside a latching section", code);
		check_pinned_case(context, name, 2, &paired, &pinned_plain,
		    &expect);
	}
}

/* An I/O command of IO-CNTL code in a one-section pinned bundle. */
static cm2_bundle_t
io_bundle(uint8_t op, uint8_t we_cntl, uint8_t code, uint16_t select)
{
	cm2_bundle_t bundle = pinned_bundle(1, op, 0, we_cntl);

	bundle.section[0].fields.io_cntl = code;
	bundle.section[0].fields.io_select = select;
	if (code == 2)
		bundle.section[0].fields.instr = 0x1234;
	return (bundle);
}

/*
 * The I/O commands on the one-pass step. No I/O action declares a memory
 * read or rows, so every command is admitted unless it declares the
 * instruction bus, which only a register read on a machine with a board
 * does: then the bundle keeps the step bus by bus and the I/O part's
 * drive runs. Without a board a register read takes the one pass, and
 * its section's bus read of 0xFFFF agrees with the step bus by bus (the
 * engine pair compares the sense pipelines). On the board machine the
 * select 0 names no board, so every command runs to its commit.
 */
static void
test_admission_io(test_context_t *context)
{
	static const struct {
		uint8_t		op;
		uint8_t		we_cntl;
		const char	*name;
	} beside[] = {
		{ ARRAY_OP_NOP, 0, "NOP" },
		{ ARRAY_OP_LOADA, 0, "LOADA" },
		{ ARRAY_OP_STORE, 1, "STORE" },
	};
	static const struct {
		cm2_io_config_t	 io;
		const char	*name;
	} machines[] = {
		{ { .framebuffer = false }, "io none" },
		{ { .framebuffer = true, .backplane = 1, .board_id = 1 },
		    "io framebuffer:1:1" },
	};
	char name[96];

	for (uint8_t code = 1; code <= 6; code++) {
		for (size_t b = 0; b < CM2_NITEMS(beside); b++) {
			cm2_bundle_t bundle = io_bundle(beside[b].op,
			    beside[b].we_cntl, code, 0);

			/* A register command beside a chips' operation. */
			if (code <= 2 && beside[b].op != ARRAY_OP_NOP)
				continue;
			for (size_t m = 0; m < CM2_NITEMS(machines); m++) {
				pinned_setup_t setup = pinned_plain;
				bool drives = machines[m].io.framebuffer &&
				    code == 1;

				setup.io = &machines[m].io;
				(void)snprintf(name, sizeof(name), "IO-CNTL %u "
				    "beside %s, %s", code, beside[b].name,
				    machines[m].name);
				check_pinned_setup(context, name, 1, &bundle,
				    !drives, &setup);
				TEST_CHECK(context, (spies.drive_calls[
				    CM2_ARRAY_PART_IO] != 0) == drives,
				    "%s: %llu drive calls of the I/O part",
				    name, (unsigned long long)
				    spies.drive_calls[CM2_ARRAY_PART_IO]);
			}
		}
	}
}

/*
 * The decode reads no stale latching: a LOADA under code 7, which
 * latches, decoded into a bundle, then a LOADA under code 0 decoded into
 * the same bundle, which still holds the first's latching while the
 * second decodes, gives the first cube_bus set and the second clear,
 * both admitted.
 */
static void
test_admission_latching_not_stale(test_context_t *context)
{
	cm2_bundle_t latching = pinned_bundle(1, ARRAY_OP_LOADA, 0, 0);
	cm2_bundle_t plain = pinned_bundle(1, ARRAY_OP_LOADA, 0, 0);
	array_gen_machine_t machine;
	array_bundle_t *decoded;
	bool first, second, first_stop, second_stop;
	bool first_latching, first_cube_bus;

	decoded = bundle_room();
	if (!TEST_REQUIRE(context, decoded != NULL, "out of memory"))
		return;
	if (!pinned_machine_open(context, &machine, 1, context->fastpaths,
	    &pinned_plain)) {
		free(decoded);
		return;
	}
	latching.section[0].fields.cube_cntl = 7;
	first = decoded_alone(machine.array, &latching, decoded, &first_stop);
	first_latching = decoded->latching;
	first_cube_bus = decoded->cube_bus;
	second = decoded_alone(machine.array, &plain, decoded, &second_stop);
	TEST_CHECK(context, first_latching && first_cube_bus && first &&
	    second && !decoded->cube_bus && !decoded->latching &&
	    !first_stop && !second_stop, "code 7 then code 0 in one bundle: "
	    "latching %d, cube bus %d then %d, admitted %d then %d",
	    (int)first_latching, (int)first_cube_bus, (int)decoded->cube_bus,
	    (int)first, (int)second);
	free(decoded);
	array_gen_machine_destroy(&machine);
}

/* A bundle of `sections` sections of one group, every one under code. */
static cm2_bundle_t
pinned_cube_bundle(uint32_t sections, uint8_t op, uint16_t instr,
    uint8_t we_cntl, uint8_t code)
{
	cm2_bundle_t bundle = pinned_bundle(sections, op, instr, we_cntl);

	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
		bundle.section[s].fields.cube_cntl = code;
	return (bundle);
}

/* The cube controls of the cases below. */
#define NO_OTHER	.other_chip = CM2_ARRAY_NO_CHIP
static const pinned_cube_t	cube_wires_all = {
	.wds = 19, .wdr = 18, NO_OTHER,		/* the llsr's */
};
static const pinned_cube_t	cube_news = { .wds = 3, .wdr = 3, NO_OTHER };
static const pinned_cube_t	cube_swap = { .wds = 18, .wdr = 18, NO_OTHER };
/* Chip 0, of the even group, sends under a reserved WDS. */
static const pinned_cube_t	cube_reserved_wds = {
	.wds = 18, .wdr = 18, .other_chip = 0, .other_wds = 20,
	.other_wdr = 18,
};
/* Chip 1, of the odd group, latches under WDR 28 or a reserved one. */
static const pinned_cube_t	cube_ecc5_wdr = {
	.wds = 18, .wdr = 18, .other_chip = 1, .other_wds = 18,
	.other_wdr = 28,
};
static const pinned_cube_t	cube_reserved_wdr = {
	.wds = 18, .wdr = 18, .other_chip = 1, .other_wds = 18,
	.other_wdr = 20,
};

/*
 * The latching pinned cases that run on both steps (check_pinned_case()),
 * with the router and the cube wires modeled on the pinned machine:
 *
 * - admitted: the llsr's LOADB under code 2 and STORE under code 3 at WDS
 *   19 and WDR 18 with a busy heart, forward and backward, whose wire
 *   outputs are not all 0; a NEWS STORE that loads Cube-Sel at WDS and
 *   WDR 3 under codes 2 and 3; a cube swap's NOP at WDS 18 under codes 2
 *   and 3; a LOADB under code 2 at WDS 18, whose sends take R from the
 *   lanes the one pass fills, over clean, single-bit and parity-written
 *   words; a LATCH-LED STORE under code 3; a RUG read of a router
 *   register under code 2;
 * - admitted, with the same stop or record on both steps: a reserved
 *   WDS on one sending chip; WDR 28 and a reserved WDR on one latching
 *   chip; codes 5 and 6 in two sections of one group, so that both ends
 *   of a wire drive and a latching chip stops on cube-wire-conflict; two
 *   groups, one latching, whose cut pins record cube-group-cut;
 * - admitted at the edges of the cube bus: the WDS-18 LOADB on machines
 *   of 32 and 96 processors, whose fill writes exactly their 2 and 6
 *   chips; a RUG-NEWS under the send-only code 1 beside a section of its
 *   group latching under code 2, so the send is heard, loads R and sets
 *   lanes_read; two groups, one latching under code 2 beside a LOADB of
 *   the other under code 1, which no latch hears, so it declares nothing,
 *   sends nothing and leaves lanes_read clear; the WDS-19 LOADB in strict
 *   mode, whose cube-pin-undriven record stops it with strict-inference;
 *   the WDS-19 LOADB in section 0 of a two-section machine whose section
 *   1 is not clocked;
 * - admitted and stopped, the same on both steps: the WDS-19 LOADB with
 *   the router unmodeled, whose cube entry declares the router's values,
 *   so that its sends' first read of a wire output stops on
 *   part-unmodeled inside the cube bus, before any receive;
 * - kept bus by bus: a LOADB under code 2 in section 0 beside a STORE
 *   under code 3 in section 1, since section 0's send loads R and
 *   section 1's chips drive the lanes.
 *
 * The router's absent state has no case: every machine has a router.
 */
static void
test_admission_latching_pinned(test_context_t *context)
{
	const uint16_t store_instr = instr_put(0, INSTR_STORE_FLAGW, 7);
	const uint16_t rug_news = (uint16_t)(rug_instr(1, 0, 0) |
	    instr_put(0, INSTR_RUG_NEWS, 1));
	static const pinned_words_t loadb_words[] = {
		PINNED_CLEAN, PINNED_SINGLE, PINNED_PARITY,
	};
	static const pinned_router_t busy[] = {
		PINNED_ROUTER_BUSY, PINNED_ROUTER_BUSY_BACKWARD,
	};
	const pinned_expect_t admitted = { .admitted = true,
	    .cube_bus = FACT_SET };
	pinned_setup_t setup;
	pinned_expect_t expect;
	cm2_bundle_t bundle;
	char name[96];

	/* The llsr's latching bundles against a busy heart. */
	for (size_t b = 0; b < CM2_NITEMS(busy); b++) {
		const char *way = b == 0 ? "forward" : "backward";

		setup = (pinned_setup_t){ .router = busy[b],
		    .cube = &cube_wires_all };
		expect = admitted;
		expect.wire_out_nonzero = true;
		expect.lanes_read = FACT_SET;
		bundle = pinned_cube_bundle(1, ARRAY_OP_LOADB, 0, 0, 2);
		(void)snprintf(name, sizeof(name), "the llsr's LOADB, %s",
		    way);
		check_pinned_case(context, name, 1, &bundle, &setup, &expect);
		expect.lanes_read = FACT_CLEAR;
		bundle = pinned_cube_bundle(1, ARRAY_OP_STORE, store_instr, 1,
		    3);
		(void)snprintf(name, sizeof(name), "the llsr's STORE, %s",
		    way);
		check_pinned_case(context, name, 1, &bundle, &setup, &expect);
	}

	/* NEWS and cube swaps, under both of each pair's codes. */
	for (uint8_t code = 2; code <= 3; code++) {
		setup = (pinned_setup_t){ .cube = &cube_news };
		expect = admitted;
		expect.lanes_read = FACT_CLEAR;
		bundle = pinned_cube_bundle(1, ARRAY_OP_STORE,
		    instr_put(0, INSTR_STORE_CUBE, 5), 0, code);
		(void)snprintf(name, sizeof(name), "a NEWS STORE under code "
		    "%u", code);
		check_pinned_case(context, name, 1, &bundle, &setup, &expect);
		setup.cube = &cube_swap;
		bundle = pinned_cube_bundle(1, ARRAY_OP_NOP, 0, 0, code);
		(void)snprintf(name, sizeof(name), "a cube swap's NOP under "
		    "code %u", code);
		check_pinned_case(context, name, 1, &bundle, &setup, &expect);
	}

	/* A send of R loaded from the filled lanes, over each kind of word. */
	for (size_t w = 0; w < CM2_NITEMS(loadb_words); w++) {
		setup = (pinned_setup_t){ .words = loadb_words[w],
		    .cube = &cube_swap };
		expect = admitted;
		expect.lanes_read = FACT_SET;
		bundle = pinned_cube_bundle(1, ARRAY_OP_LOADB, 0, 0, 2);
		(void)snprintf(name, sizeof(name), "a WDS-18 LOADB over %s "
		    "words", pinned_words_names[loadb_words[w]]);
		check_pinned_case(context, name, 1, &bundle, &setup, &expect);
	}

	bundle = pinned_cube_bundle(1, ARRAY_OP_STORE, store_instr, 0, 3);
	bundle.section[0].fields.enc_a = ENC_A_LATCH_LED;
	check_pinned_case(context, "a LATCH-LED STORE under code 3", 1,
	    &bundle, &pinned_plain, &admitted);
	bundle = pinned_cube_bundle(1, ARRAY_OP_RUG, rug_instr(1, 1, 3), 0, 2);
	check_pinned_case(context, "a RUG read of a router register under "
	    "code 2", 1, &bundle, &pinned_plain, &admitted);

	/* Stops and records of the cube bus, the same on both steps. */
	bundle = pinned_cube_bundle(1, ARRAY_OP_NOP, 0, 0, 2);
	setup = (pinned_setup_t){ .cube = &cube_reserved_wds };
	expect = admitted;
	expect.stop = "reserved-cube-select";
	check_pinned_case(context, "a reserved WDS on a sending chip", 1,
	    &bundle, &setup, &expect);
	setup.cube = &cube_ecc5_wdr;
	expect.stop = "ecc5-latch";
	check_pinned_case(context, "WDR 28 on a latching chip", 1, &bundle,
	    &setup, &expect);
	setup.cube = &cube_reserved_wdr;
	expect.stop = "reserved-cube-select";
	check_pinned_case(context, "a reserved WDR on a latching chip", 1,
	    &bundle, &setup, &expect);

	bundle = pinned_cube_bundle(2, ARRAY_OP_NOP, 0, 0, 5);
	bundle.section[1].fields.cube_cntl = 6;
	setup = (pinned_setup_t){ .cube = &cube_swap };
	expect = admitted;
	expect.stop = "cube-wire-conflict";
	check_pinned_case(context, "codes 5 and 6 in one group", 2, &bundle,
	    &setup, &expect);

	bundle = pinned_cube_bundle(2, ARRAY_OP_NOP, 0, 0, 2);
	bundle.section[1].fields.cube_cntl = 0;
	bundle.group[1] = 1;
	expect = admitted;
	expect.stop = "none";
	expect.recorded = CM2_INFERENCE_CUBE_GROUP_CUT;
	check_pinned_case(context, "a latching group beside another", 2,
	    &bundle, &setup, &expect);

	/* The edges of the cube bus. */
	for (uint32_t processors = 32; processors <= 96; processors += 64) {
		setup = (pinned_setup_t){ .processors = processors,
		    .cube = &cube_swap };
		expect = admitted;
		expect.lanes_read = FACT_SET;
		bundle = pinned_cube_bundle(1, ARRAY_OP_LOADB, 0, 0, 2);
		(void)snprintf(name, sizeof(name), "a WDS-18 LOADB on %u "
		    "processors", processors);
		check_pinned_case(context, name, 1, &bundle, &setup, &expect);
	}

	bundle = pinned_cube_bundle(2, ARRAY_OP_RUG, rug_news, 0, 1);
	bundle.section[1].fields.cm_op = ARRAY_OP_NOP;
	bundle.section[1].fields.instr = 0;
	bundle.section[1].fields.cube_cntl = 2;
	setup = (pinned_setup_t){ .cube = &cube_swap };
	expect = admitted;
	expect.lanes_read = FACT_SET;
	check_pinned_case(context, "a heard RUG-NEWS under code 1", 2,
	    &bundle, &setup, &expect);

	bundle = pinned_cube_bundle(2, ARRAY_OP_NOP, 0, 0, 2);
	bundle.section[1].fields.cm_op = ARRAY_OP_LOADB;
	bundle.section[1].fields.cube_cntl = 1;
	bundle.group[1] = 1;
	expect.lanes_read = FACT_CLEAR;
	check_pinned_case(context, "an unheard LOADB under code 1", 2,
	    &bundle, &setup, &expect);

	bundle = pinned_cube_bundle(1, ARRAY_OP_LOADB, 0, 0, 2);
	setup = (pinned_setup_t){ .strict = true, .cube = &cube_wires_all };
	expect = admitted;
	expect.stop = "strict-inference";
	expect.recorded = CM2_INFERENCE_CUBE_PIN_UNDRIVEN;
	check_pinned_case(context, "the WDS-19 LOADB in strict mode", 1,
	    &bundle, &setup, &expect);

	bundle = pinned_cube_bundle(2, ARRAY_OP_LOADB, 0, 0, 2);
	bundle.clocked = 0x1;
	bzero(&bundle.section[1], sizeof(bundle.section[1]));
	cm2_bundle_set_one_group(&bundle);
	setup = (pinned_setup_t){ .cube = &cube_wires_all };
	expect = admitted;
	expect.lanes_read = FACT_SET;
	check_pinned_case(context, "the WDS-19 LOADB beside an unclocked "
	    "section", 2, &bundle, &setup, &expect);

	bundle = pinned_cube_bundle(1, ARRAY_OP_LOADB, 0, 0, 2);
	setup = (pinned_setup_t){ .router = PINNED_ROUTER_UNMODELED,
	    .cube = &cube_wires_all };
	expect = admitted;
	expect.stop = "part-unmodeled";
	check_pinned_case(context, "the WDS-19 LOADB with the router "
	    "unmodeled", 1, &bundle, &setup, &expect);

	bundle = pinned_cube_bundle(2, ARRAY_OP_LOADB, 0, 0, 2);
	bundle.section[1].fields.cm_op = ARRAY_OP_STORE;
	bundle.section[1].fields.instr = store_instr;
	bundle.section[1].fields.we_cntl = 1;
	bundle.section[1].fields.cube_cntl = 3;
	setup = (pinned_setup_t){ .cube = &cube_swap };
	expect = (pinned_expect_t){ .admitted = false,
	    .lanes_read = FACT_SET };
	check_pinned_case(context, "a LOADB beside a STORE in another "
	    "section", 2, &bundle, &setup, &expect);
}

/* Whether the machine's set runs the packed engine's one-pass step. */
static bool
runs_one_pass(cm2_fastpath_set_t fastpaths)
{
	return (cm2_fastpath_enabled(fastpaths, CM2_FASTPATH_ARRAY_PACKED) &&
	    cm2_fastpath_enabled(fastpaths, CM2_FASTPATH_ARRAY_CHIPS_ALONE));
}

/* The bundle an array issued last, while it waits in the queue. */
static array_bundle_t *
last_queued(cm2_array_t *array)
{
	uint32_t index = (array->queue_head + array->queue_count - 1) %
	    array->queue_capacity;

	return ((array_bundle_t *)(void *)(array->queue +
	    (size_t)index * array->queue_stride));
}

/*
 * The cube send's lanes. A send whose cycle loads R reads the lanes, so
 * a decode whose array_cube_send_reads_lanes() missed it would leave the
 * one pass to run the cube bus without the fill. The test stands in for
 * such a decode: it issues the WDS-18 LOADB under code 2, whose decode
 * sets chips_alone and lanes_read, and clears the queued bundle's
 * lanes_read before it executes, which is what the decode would have
 * left. The one pass then fails the array at the first sending chip's
 * read of its lanes, chip 0, with the lanes' own check, rather than
 * sending an R the step bus by bus would not send.
 */
static void
test_admission_cube_send_lanes(test_context_t *context)
{
	const pinned_setup_t setup = { .cube = &cube_swap };
	cm2_bundle_t loadb = pinned_cube_bundle(1, ARRAY_OP_LOADB, 0, 0, 2);
	array_gen_machine_t machine;
	cm2_array_issued_t issued;
	cm2_array_view_t view;
	array_bundle_t *queued;
	cm2_error_t error;
	cm2_status_t status;

	if (!runs_one_pass(context->fastpaths))
		return;
	if (!pinned_machine_open(context, &machine, 1, context->fastpaths,
	    &setup))
		return;
	if (TEST_REQUIRE_STATUS(context, cm2_array_issue(machine.array, &loadb,
	    &issued, &error), CM2_OK, &error)) {
		queued = last_queued(machine.array);
		TEST_CHECK(context, queued->chips_alone && queued->lanes_read &&
		    queued->cube_bus, "the LOADB decoded with chips_alone %d, "
		    "lanes_read %d, cube_bus %d", (int)queued->chips_alone,
		    (int)queued->lanes_read, (int)queued->cube_bus);
		queued->lanes_read = false;
		status = cm2_array_observe(machine.array, CM2_ARRAY_NOW, &view,
		    &error);
		TEST_CHECK(context, status == CM2_ERR_INTERNAL &&
		    strstr(error.message, "chip 0's lanes were read before "
		    "they resolved") != NULL, "the LOADB without its fill: "
		    "status %d, \"%s\"", (int)status, status == CM2_OK ? "" :
		    error.message);
	}
	array_gen_machine_destroy(&machine);
}

/*
 * The resolved bit on the one pass. A one-pass step whose lanes_read is
 * set holds the memory lanes resolved at the cube bus, at the cube-wire
 * part's resolve hook, and at the first receive; one whose lanes_read is
 * clear holds them at neither. Spies on a machine that takes the one
 * pass keep step->resolved at both: the WDS-18 LOADB under code 2 and
 * SPRINT's transposer-A SOP beside a NOP set it, the second at the
 * receive alone since it runs no cube bus, and a STORE under code 3 does
 * not.
 */
static void
test_admission_resolved_bit(test_context_t *context)
{
	const struct {
		const char	*name;
		uint8_t		 op;
		uint16_t	 instr;
		uint8_t		 we_cntl;
		uint8_t		 code;
		uint8_t		 sprint_op;
		bool		 lanes_read;
	} cases[] = {
		{ "the WDS-18 LOADB under code 2", ARRAY_OP_LOADB, 0, 0, 2, 0,
		    true },
		{ "a STORE under code 3", ARRAY_OP_STORE, 0x0007, 1, 3, 0,
		    false },
		{ "the transposer-A SOP beside a NOP", ARRAY_OP_NOP,
		    SOP_WRITES_TA, 0, 0, SPRINT_RIG_SOP, true },
	};
	const pinned_setup_t setup = { .cube = &cube_swap };

	if (!runs_one_pass(context->fastpaths))
		return;
	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		cm2_bundle_t bundle = pinned_cube_bundle(1, cases[i].op,
		    cases[i].instr, cases[i].we_cntl, cases[i].code);
		uint8_t memory = ARRAY_BUS_MEMORY;
		array_gen_machine_t machine;
		test_part_t every;
		cm2_error_t error;
		bool at_resolve, at_receive;

		bundle.section[0].fields.sprint_op = cases[i].sprint_op;
		if (!pinned_machine_create(context, &machine, 1,
		    context->fastpaths, &setup))
			return;
		if (spy_on_machine_as_is(context, &machine, &every) &&
		    pinned_prepare(context, &machine, &setup)) {
			TEST_CHECK_STATUS(context, issue_and_run(machine.array,
			    &bundle, &error), CM2_OK, &error);
			at_resolve = (spies.resolved_at_resolve & memory) ==
			    memory;
			at_receive = (spies.resolved_at_receive & memory) ==
			    memory;
			TEST_CHECK(context, spies.resolve_seen ==
			    (cases[i].code != 0) && at_resolve ==
			    (cases[i].code != 0 && cases[i].lanes_read) &&
			    at_receive == cases[i].lanes_read, "%s: resolve "
			    "called %d, the lanes resolved at it %d and at the "
			    "first receive %d", cases[i].name,
			    (int)spies.resolve_seen, (int)at_resolve,
			    (int)at_receive);
		}
		array_gen_machine_destroy(&machine);
	}
}

/* A one-section pinned case of a chips' or SPRINT word. */
static void
check_pinned_word(test_context_t *context, const char *name, uint8_t op,
    uint16_t instr, uint8_t sprint_op, uint16_t chip_select, uint8_t enc_a,
    uint8_t we_cntl, bool admitted)
{
	cm2_bundle_t bundle = pinned_bundle(1, op, instr, we_cntl);

	bundle.section[0].fields.sprint_op = sprint_op;
	bundle.section[0].fields.enc_a = enc_a;
	bundle.section[0].chip_select = chip_select;
	check_pinned(context, name, 1, &bundle, admitted);
}

/*
 * The pinned strobe takes its inputs from the pinned state: after a STORE
 * with LATCH-LED on the pinned machine, chip 0, whose global term is 1,
 * holds a dark light and chip 1, whose term is 0, a lit one, both under
 * Led-Enable, so the pinned case compares light inputs that are neither
 * all zero nor all one.
 */
static void
check_strobe_lights(test_context_t *context, const cm2_bundle_t *strobe)
{
	array_gen_machine_t machine;
	cm2_array_item_t latch = item_of(CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_LIGHT_LATCH, 0, 0);
	cm2_error_t error;
	uint64_t lit[2];

	if (!pinned_machine_open(context, &machine, 1, context->fastpaths,
	    &pinned_plain))
		return;
	TEST_CHECK_STATUS(context, issue_and_run(machine.array, strobe,
	    &error), CM2_OK, &error);
	for (latch.chip = 0; latch.chip < 2; latch.chip++)
		lit[latch.chip] = array_read_item(machine.array, &latch);
	TEST_CHECK(context, lit[0] == 0 && lit[1] == 1, "the pinned strobe "
	    "latched %llu on chip 0 and %llu on chip 1",
	    (unsigned long long)lit[0], (unsigned long long)lit[1]);
	array_gen_machine_destroy(&machine);
}

/*
 * The pinned cases of the admission (check_pinned()). Admitted: a STORE
 * with LATCH-LED; a LOADA with BSEL, a read of flag 6, a RUG read, W-A
 * write and W-C write of router register 3, a RUG read of cube-out; a
 * LOADI at board 0's status register; SPRINT's LBL. Kept bus by bus: a
 * ROUTE, whose opcode entry drives the lanes and reads the router; a
 * READ of a board's status register, which the board drives onto the
 * instruction bus; a SPRINT SOP whose memory-bus read stores.
 */
static void
test_admission_pinned(test_context_t *context)
{
	cm2_bundle_t strobe = pinned_bundle(1, ARRAY_OP_STORE,
	    instr_put(0, INSTR_STORE_FLAGW, 7), 0);

	strobe.section[0].fields.enc_a = ENC_A_LATCH_LED;
	check_pinned(context, "a STORE with LATCH-LED", 1, &strobe, true);
	check_strobe_lights(context, &strobe);
	check_pinned_word(context, "a LOADA with BSEL", ARRAY_OP_LOADA,
	    instr_put(0, INSTR_LOADA_BSEL, 1), 0, 0, 0, 0, true);
	check_pinned_word(context, "a read of flag 6", ARRAY_OP_LOADA,
	    instr_put(0, INSTR_LOADA_FLAGR, 6), 0, 0, 0, 0, true);
	check_pinned_word(context, "a RUG read of a router register",
	    ARRAY_OP_RUG, rug_instr(1, 1, 3), 0, 0, 0, 0, true);
	check_pinned_word(context, "a W-A write of a router register",
	    ARRAY_OP_RUG, rug_instr(0, 1, 3), 0, 0, 0, 0, true);
	check_pinned_word(context, "a W-C write of a router register",
	    ARRAY_OP_RUG, rug_instr(0, 0, 3), 0, 0, 0, 0, true);
	check_pinned_word(context, "a RUG read of cube-out", ARRAY_OP_RUG,
	    rug_instr(1, 1, RUG_REG_CUBE_OUT), 0, 0, 0, 0, true);
	check_pinned_word(context, "a LOADI at a board", ARRAY_OP_LOADI,
	    0x1234, 0, 0x1000, 0, 0, true);
	check_pinned_word(context, "SPRINT's LBL", ARRAY_OP_NOP, 0x5a5a,
	    SPRINT_RIG_LBL, 0, 0, 0, true);
	check_pinned_word(context, "a ROUTE", ARRAY_OP_ROUTE,
	    instr_put(instr_put(0, INSTR_ROUTE_CYCLE, 62), INSTR_ROUTE_CHECK,
	    3), 0, 0, 0, 0, false);
	check_pinned_word(context, "a READ at a board", ARRAY_OP_READ, 0, 0,
	    0x1000, 0, 0, false);
	check_pinned_word(context, "a SPRINT SOP that stores", ARRAY_OP_NOP,
	    SPRINT_RIG_SOP_FIELDS(.mb_read = 1,
	    .mb_device = SPRINT_RIG_BYPASS), SPRINT_RIG_SOP, 0, 0, 1, false);
}

/*
 * A ROUTE with a test part in the router's slot whose action declares
 * nothing is kept bus by bus by the value condition alone: the chips'
 * opcode entry drives the lanes and reads the router's values. It runs
 * on the step bus by bus only, under spies.
 */
static void
test_admission_route_value_condition(test_context_t *context)
{
	cm2_bundle_t route = bundle_of(ARRAY_OP_ROUTE, 0, 0, 0);
	array_bundle_t *decoded;
	test_part_t router, every;
	machine_t machine;
	cm2_error_t error;
	bool alone, decode_stop;

	decoded = bundle_room();
	if (!TEST_REQUIRE(context, decoded != NULL, "out of memory"))
		return;
	if (!machine_init(context, &machine, 32, 64, 1)) {
		free(decoded);
		return;
	}
	machine.params.fastpaths = cm2_fastpath_set_without(
	    machine.params.fastpaths, CM2_FASTPATH_ARRAY_CHIPS_ALONE);
	test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_ROUTE);
	router.value = 0x0003;
	install(&machine, &router);
	spy_install(&machine.params, &every);
	if (machine_create(context, &machine)) {
		alone = decoded_alone(machine.array, &route, decoded,
		    &decode_stop);
		TEST_CHECK(context, !alone && !decode_stop, "the ROUTE beside "
		    "a router that declares nothing: admitted %d, stopping %d",
		    (int)alone, (int)decode_stop);
		TEST_CHECK_STATUS(context, issue_and_run(machine.array, &route,
		    &error), CM2_OK, &error);
		TEST_CHECK(context, spies.violations == 0 &&
		    spies.admitted == 0, "the ROUTE beside a router that "
		    "declares nothing: %llu violations, %llu admitted",
		    (unsigned long long)spies.violations,
		    (unsigned long long)spies.admitted);
	}
	free(decoded);
	machine_close(&machine);
}

/* Whether the admission takes a bundle on run_on_step()'s machine. */
static bool
part_admits(test_context_t *context, test_part_t *part,
    const cm2_bundle_t *bundle)
{
	array_bundle_t *decoded = bundle_room();
	machine_t machine;
	bool alone = false, decode_stop;

	if (!TEST_REQUIRE(context, decoded != NULL, "out of memory"))
		return (false);
	if (machine_init(context, &machine, 32, 64, 1)) {
		install(&machine, part);
		if (machine_create(context, &machine))
			alone = decoded_alone(machine.array, bundle, decoded,
			    &decode_stop);
		machine_close(&machine);
	}
	free(decoded);
	return (alone);
}

/*
 * The members of a test part's declaration the admission reads or must
 * ignore, one varied at a time (test_admission_test_parts()).
 */
typedef enum part_member {
	MEMBER_NONE,
	MEMBER_NODE_ROWS,
	MEMBER_DRIVES,
	MEMBER_MAY_DRIVE,
	MEMBER_MEMORY_READ,
	MEMBER_LATE_GLOBAL,
	MEMBER_STOP,
	MEMBER_ERROR,
	MEMBER_NODE_LOCAL,
	MEMBER_COUNT
} part_member_t;

static const char *const part_member_names[] = {
	[MEMBER_NONE] = "nothing", [MEMBER_NODE_ROWS] = "node_rows",
	[MEMBER_DRIVES] = "drives", [MEMBER_MAY_DRIVE] = "may_drive",
	[MEMBER_MEMORY_READ] = "a memory read",
	[MEMBER_LATE_GLOBAL] = "late_global", [MEMBER_STOP] = "a stop",
	[MEMBER_ERROR] = "an error code", [MEMBER_NODE_LOCAL] = "node_local",
};

/* A test part acting in a LOADA whose action declares one member. */
static void
part_with_member(test_part_t *part, cm2_array_part_t slot,
    part_member_t member)
{
	test_part_init(part, slot, ARRAY_OP_LOADA);
	switch (member) {
	case MEMBER_NODE_ROWS:
		part->action.node_rows = true;
		part->rows_hook = true;
		break;
	case MEMBER_DRIVES:
		part->action.drives = ARRAY_BUS_LO;
		part->buses = ARRAY_BUS_LO;
		part->lanes[0] = 0x00ff;	/* the low byte's lanes */
		part->value = 0x5555;
		break;
	case MEMBER_MAY_DRIVE:
		part->action.may_drive = ARRAY_BUS_LO;
		break;
	case MEMBER_MEMORY_READ:
		part->action.reads = ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_MEMORY);
		break;
	case MEMBER_LATE_GLOBAL:
		part->action.late_global = true;
		part->late_global = true;
		break;
	case MEMBER_STOP:
		part->action.stops = ARRAY_STOP_BIT(ARRAY_STOP_PIN_TEST);
		part->raise_stop = ARRAY_STOP_PIN_TEST;
		break;
	case MEMBER_ERROR:
		part->action.errors = ARRAY_ERROR_BIT(ARRAY_ERROR_PART);
		part->raise_error = ARRAY_ERROR_PART;
		break;
	case MEMBER_NODE_LOCAL:
		part->action.node_local = true;
		break;
	case MEMBER_NONE:
	case MEMBER_COUNT:
		break;
	}
}

/*
 * One test part's case on both of the packed engine's steps: the
 * admission takes the bundle exactly when admitted says; each step
 * succeeds from the same state and takes the step expected of it, the
 * one pass where counted (check_step_taken()); and the two agree on the
 * state digest with memory and on the inference record.
 */
static void
check_part_both_steps(test_context_t *context, const test_part_t *configured,
    const cm2_bundle_t *bundle, bool admitted, bool counted,
    const char *what)
{
	uint64_t digest[2] = { 0, 0 }, record[2] = { 0, 0 };
	bool digested[2] = { false, false };
	test_part_t part = *configured;
	machine_t machine;
	cm2_error_t error;
	bool alone;

	alone = part_admits(context, &part, bundle);
	TEST_CHECK(context, alone == admitted, "%s: admitted %d", what,
	    (int)alone);
	for (int one_pass = 0; one_pass < 2; one_pass++) {
		part = *configured;
		if (TEST_REQUIRE_STATUS(context, run_on_step(context, &machine,
		    &part, bundle, one_pass != 0, &error), CM2_OK, &error)) {
			check_step_taken(context, &machine, counted, what);
			digested[one_pass] = TEST_REQUIRE_STATUS(context,
			    cm2_array_state_digest(machine.array, true,
			    &digest[one_pass], &error), CM2_OK, &error);
			record[one_pass] = record_digest(&machine);
		}
		machine_close(&machine);
	}
	TEST_CHECK(context, digested[0] && digested[1] &&
	    digest[0] == digest[1] && record[0] == record[1], "%s: the steps "
	    "differ: digests 0x%llx and 0x%llx, records 0x%llx and 0x%llx",
	    what, (unsigned long long)digest[0],
	    (unsigned long long)digest[1], (unsigned long long)record[0],
	    (unsigned long long)record[1]);
}

/*
 * A test part in each slot that accepts a model, acting in a LOADA:
 * node_rows or a bus in drives or in may_drive keeps the bundle bus by
 * bus; a memory read, a late global, a stop and an error code, each
 * declared and raised, and the node-local flag leave it admitted. A
 * memory read keeps it bus by bus beside a STORE, whose chips drive and
 * write the lanes, and leaves it admitted beside a NOP. Each case runs
 * on both of the packed engine's steps (check_part_both_steps()).
 */
static void
test_admission_test_parts(test_context_t *context)
{
	static const cm2_array_part_t slots[] = {
		CM2_ARRAY_PART_ROUTER, CM2_ARRAY_PART_CUBE_WIRES,
		CM2_ARRAY_PART_SPRINT, CM2_ARRAY_PART_MATRIX_BOARD,
		CM2_ARRAY_PART_DIRECT_PATH,
	};
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0, 0, 0);
	cm2_bundle_t store = bundle_of(ARRAY_OP_STORE, 0x0007, 0, 1);
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	char what[96];

	for (size_t s = 0; s < CM2_NITEMS(slots); s++) {
		const char *slot = cm2_array_part_name(slots[s]);
		test_part_t part;

		for (int m = 0; m < MEMBER_COUNT; m++) {
			bool kept = m == MEMBER_NODE_ROWS ||
			    m == MEMBER_DRIVES || m == MEMBER_MAY_DRIVE;

			part_with_member(&part, slots[s], (part_member_t)m);
			(void)snprintf(what, sizeof(what), "%s declaring %s",
			    slot, part_member_names[m]);
			check_part_both_steps(context, &part, &loada, !kept,
			    !kept && m != MEMBER_STOP, what);
		}

		part_with_member(&part, slots[s], MEMBER_MEMORY_READ);
		part.op = ARRAY_OP_STORE;
		(void)snprintf(what, sizeof(what), "%s declaring a memory read "
		    "beside a STORE", slot);
		check_part_both_steps(context, &part, &store, false, false,
		    what);
		part.op = ARRAY_OP_NOP;
		(void)snprintf(what, sizeof(what), "%s declaring a memory read "
		    "beside a NOP", slot);
		check_part_both_steps(context, &part, &nop, true, true, what);
	}
}

/*
 * A part whose action declares a memory read beside a NOP reads the
 * stored words on both of the packed engine's steps, the one pass filling
 * the lanes before its receive: through array_step_lanes() chip 0's
 * 0xabcd, whose check bits still hold E(0) and so deviate, and chip 1's
 * zero word with its check bits E(0); through array_step_node_words()
 * the node's word and each chip's syndrome. At its receive the memory
 * lanes are resolved on both steps; on the one pass, beside a part that
 * declares no read, they are not.
 */
static void
test_admission_lanes_stored(test_context_t *context)
{
	const uint8_t zero_check = ecc_check_bits(0);
	const uint32_t expected_lanes[2] = {
		0xabcd | (uint32_t)zero_check << 16, (uint32_t)zero_check << 16,
	};
	const uint8_t expected_syndromes[2] = {
		(uint8_t)(zero_check ^ ecc_check_bits(0xabcd)), 0,
	};
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);

	for (int one_pass = 0; one_pass < 2; one_pass++) {
		const char *step = one_pass ? "one pass allowed" : "bus by bus";
		test_part_t reader, other;
		machine_t machine;
		cm2_error_t error;
		bool resolved;

		test_part_init(&reader, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
		reader.action.reads = ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_MEMORY);
		reader.every_lane = true;
		reader.node_words = true;
		if (TEST_REQUIRE_STATUS(context, run_on_step(context, &machine,
		    &reader, &nop, one_pass != 0, &error), CM2_OK, &error)) {
			check_step_taken(context, &machine, true, step);
			resolved = (reader.resolved_seen & ARRAY_BUS_MEMORY) ==
			    ARRAY_BUS_MEMORY;
			TEST_CHECK(context, reader.lanes_seen[0] ==
			    expected_lanes[0] && reader.lanes_seen[1] ==
			    expected_lanes[1], "%s: the lanes read 0x%08x and "
			    "0x%08x, expected 0x%08x and 0x%08x", step,
			    reader.lanes_seen[0], reader.lanes_seen[1],
			    expected_lanes[0], expected_lanes[1]);
			TEST_CHECK(context, reader.words[0] == 0xabcd &&
			    reader.syndromes[0] == expected_syndromes[0] &&
			    reader.syndromes[1] == expected_syndromes[1],
			    "%s: the node word 0x%08x, syndromes 0x%02x and "
			    "0x%02x", step, reader.words[0],
			    reader.syndromes[0], reader.syndromes[1]);
			TEST_CHECK(context, resolved, "%s: the memory lanes "
			    "were unresolved at the reading part's receive",
			    step);
		}
		machine_close(&machine);

		test_part_init(&other, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
		if (TEST_REQUIRE_STATUS(context, run_on_step(context, &machine,
		    &other, &nop, one_pass != 0, &error), CM2_OK, &error)) {
			cm2_fastpath_set_t set = machine.params.fastpaths;
			bool took_one_pass = cm2_fastpath_enabled(set,
			    CM2_FASTPATH_ARRAY_PACKED) &&
			    cm2_fastpath_enabled(set,
			    CM2_FASTPATH_ARRAY_CHIPS_ALONE);

			resolved = (other.resolved_seen & ARRAY_BUS_MEMORY) !=
			    0;
			TEST_CHECK(context, resolved == !took_one_pass, "%s: "
			    "a part that reads no lanes found them %s",
			    step, resolved ? "resolved" : "unresolved");
		}
		machine_close(&machine);
	}
}

/*
 * A part whose reach crosses sections reads another section's filled
 * lanes. A part of reach any-records acts with a memory read in section
 * 0 alone, beside a NOP at row 3, in a bundle of two clocked sections
 * whose records differ: section 1's is a LOADA at row 5, without the
 * part. Its receive reads section 1's first chip through
 * array_step_lanes() and gets that chip's word at row 5, not at row 3,
 * on both of the packed engine's steps; the admission takes the bundle,
 * since neither section's chips drive or write a lane.
 */
static void
test_admission_lanes_cross_section(test_context_t *context)
{
	const uint32_t other_chip = 64;	/* section 1's first chip */
	const uint16_t row3_word = 0x2468, row5_word = 0x1357;
	const uint8_t row5_check = (uint8_t)(ecc_check_bits(row5_word) ^ 0x01);
	const uint32_t expected = row5_word | (uint32_t)row5_check << 16;
	cm2_bundle_t bundle = bundle_of(ARRAY_OP_NOP, 0, 3, 0);

	bundle.clocked = 0x3;
	bundle.section[1].fields.cm_op = ARRAY_OP_LOADA;
	bundle.section[1].fields.maddr = 5;
	for (int one_pass = 0; one_pass < 2; one_pass++) {
		const char *step = one_pass ? "one pass allowed" : "bus by bus";
		test_part_t wide;
		machine_t machine;
		cm2_error_t error;
		cm2_status_t status = CM2_ERR_INVALID;

		test_part_init(&wide, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
		wide.wide = true;
		wide.action.reads = ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_MEMORY);
		wide.probe = PROBE_LANES;
		wide.target = TARGET_OTHER;
		if (!machine_init(context, &machine, 2048, 64, 2))
			return;
		if (one_pass == 0)
			machine.params.fastpaths = cm2_fastpath_set_without(
			    machine.params.fastpaths,
			    CM2_FASTPATH_ARRAY_CHIPS_ALONE);
		install(&machine, &wide);
		if (machine_create(context, &machine) &&
		    restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
		    CM2_ARRAY_MEMORY_DATA, other_chip, 3, row3_word) ==
		    CM2_OK &&
		    restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
		    CM2_ARRAY_MEMORY_DATA, other_chip, 5, row5_word) ==
		    CM2_OK &&
		    restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
		    CM2_ARRAY_MEMORY_CHECK, other_chip, 5, row5_check) ==
		    CM2_OK) {
			status = issue(&machine, &bundle, &error);
			if (status == CM2_OK)
				(void)read_element(&machine,
				    CM2_ARRAY_ITEM_MEMORY,
				    CM2_ARRAY_MEMORY_DATA, 0, 0);
		}
		TEST_CHECK_STATUS(context, status, CM2_OK, &error);
		TEST_CHECK(context, wide.probe_lanes == expected, "%s: section "
		    "1's chip read 0x%08x, expected 0x%08x", step,
		    wide.probe_lanes, expected);
		if (status == CM2_OK)
			check_step_taken(context, &machine, true, step);
		machine_close(&machine);
	}
}

/*
 * A pinned SPRINT case: SPRINT's word in every section beside the chips'
 * opcode, INSTR the two's fields ORed, as the bus carries one word, on
 * the pinned machine of one section with FPUs of a type and FPU fields.
 */
typedef struct sprint_pinned {
	const char	*name;
	uint8_t		 op;		/* the chips' opcode */
	uint16_t	 chips_instr;
	uint16_t	 chip_select;
	uint8_t		 we_cntl;
	uint8_t		 sprint_op;
	uint16_t	 sprint_instr;
	cm2_fpu_t	 fpu;
	bool		 fp_dynamic;
	uint32_t	 fp_instr;
} sprint_pinned_t;

static cm2_bundle_t
sprint_pinned_bundle(const sprint_pinned_t *word)
{
	cm2_bundle_t bundle = pinned_bundle(1, word->op,
	    (uint16_t)(word->chips_instr | word->sprint_instr),
	    word->we_cntl);

	bundle.section[0].fields.sprint_op = word->sprint_op;
	bundle.section[0].fields.fp_dynamic = word->fp_dynamic;
	bundle.section[0].fields.fp_instr = word->fp_instr;
	bundle.section[0].chip_select = word->chip_select;
	return (bundle);
}

/*
 * One admitted SPRINT memory-bus write (check_pinned_setup()) from rows
 * of every kind of word, with SPRINT's error enables clear and set, so
 * the load check's status bits, its part code at the error pin's
 * latency and the inference record agree on both steps.
 */
static void
check_sprint_load(test_context_t *context, const char *name,
    uint32_t sections, const cm2_bundle_t *bundle, cm2_fpu_t fpu)
{
	char what[160];

	for (int w = 0; w < PINNED_WORDS_COUNT; w++) {
		for (int enables = 0; enables < 2; enables++) {
			pinned_setup_t setup = {
				.fpu = fpu, .words = (pinned_words_t)w,
				.error_enables = enables != 0,
			};

			(void)snprintf(what, sizeof(what), "%s, %s words, "
			    "error enables %s", name, pinned_words_names[w],
			    enables ? "set" : "clear");
			check_pinned_setup(context, what, sections, bundle,
			    true, &setup);
		}
	}
}

/*
 * The pinned SPRINT cases of the lanes' fill. Admitted, a part reading
 * the lanes (lanes_read): an SOP that writes transposer A from the
 * memory bus beside a NOP, a LOADA, a LOADB, a RUG-W-C of a chip
 * register, RUG-NEWS, RUG-CUBE and a LOADI (a READ beside it is the
 * decode-time stop bus-read-conflict, since the SOP reads INSTR); an MB
 * write of the sink and a SPRINT-RUG write with MB-ENABLE beside a NOP;
 * the transposer-A SOP while its float-bus transfer feeds an FPU load,
 * on machines with WTL3132 and with WTL3164 FPUs; and in two sections
 * whose records differ, rows 0 and 1, the SOP beside a NOP in one and a
 * LOADA without SPRINT in the other. Each runs from every kind of word
 * (check_sprint_load()). Kept bus by bus: an ISOP, whose rows are the
 * nodes' own; the transposer-A SOP beside a STORE and beside a RUG-R-A,
 * whose chips drive the lanes, and beside a NOP whose write enable is
 * set, which nothing drives, a floating write; and in two sections, the
 * SOP beside a NOP
 * in one and a STORE without SPRINT in the other, kept by the bundle's
 * lane condition though each section alone passes array_chips_alone().
 */
static void
test_admission_sprint_loads(test_context_t *context)
{
	const sprint_pinned_t admitted[] = {
		{ .name = "the transposer-A SOP beside a NOP",
		    .op = ARRAY_OP_NOP },
		{ .name = "the transposer-A SOP beside a LOADA",
		    .op = ARRAY_OP_LOADA },
		{ .name = "the transposer-A SOP beside a LOADB",
		    .op = ARRAY_OP_LOADB },
		{ .name = "the transposer-A SOP beside a RUG-W-C",
		    .op = ARRAY_OP_RUG,
		    .chips_instr = rug_instr(0, 0, RUG_REG_FLIP0) },
		{ .name = "the transposer-A SOP beside RUG-NEWS",
		    .op = ARRAY_OP_RUG,
		    .chips_instr = (uint16_t)(rug_instr(1, 0, 0) |
		    instr_put(0, INSTR_RUG_NEWS, 1)) },
		{ .name = "the transposer-A SOP beside RUG-CUBE",
		    .op = ARRAY_OP_RUG,
		    .chips_instr = (uint16_t)(rug_instr(1, 1, 0) |
		    instr_put(0, INSTR_RUG_NEWS, 1)) },
		{ .name = "the transposer-A SOP beside a LOADI",
		    .op = ARRAY_OP_LOADI, .chips_instr = 0x0123 },
		{ .name = "an MB write of the sink beside a NOP",
		    .op = ARRAY_OP_NOP, .sprint_op = SPRINT_RIG_SOP,
		    .sprint_instr = SPRINT_RIG_SOP_FIELDS(
		    .mb_device = SPRINT_RIG_SINK, .mb_pc = SPRINT_RIG_PC_ADD) },
		{ .name = "a SPRINT-RUG write with MB-ENABLE beside a NOP",
		    .op = ARRAY_OP_NOP, .sprint_op = SPRINT_RIG_RUG,
		    .sprint_instr = sprint_rig_rug(false, 1, true) },
		{ .name = "the transposer-A SOP feeding a WTL3132 load",
		    .op = ARRAY_OP_NOP, .sprint_op = SPRINT_RIG_SOP,
		    .sprint_instr = SPRINT_RIG_SOP_FIELDS(
		    .mb_device = SPRINT_RIG_TA, .fb_read = 1,
		    .fb_device = SPRINT_RIG_TB),
		    .fpu = CM2_FPU_WTL3132, .fp_dynamic = true,
		    .fp_instr = W32_DYN(.cadd = 5, .io = W32_IO_FLOAD,
		    .dst = W32_DST_NONE, .abin = W32_ABIN_ZERO) },
		{ .name = "the transposer-A SOP feeding a WTL3164 load",
		    .op = ARRAY_OP_NOP, .sprint_op = SPRINT_RIG_SOP,
		    .sprint_instr = SPRINT_RIG_SOP_FIELDS(
		    .mb_device = SPRINT_RIG_TA, .fb_read = 1,
		    .fb_device = SPRINT_RIG_TB),
		    .fpu = CM2_FPU_WTL3164, .fp_dynamic = true,
		    .fp_instr = w64_dynamic(0, 5, 0, W64_G_NOP,
		    W64_X_REG_LOW) },
	};
	const sprint_pinned_t kept[] = {
		{ .name = "an ISOP that writes transposer A",
		    .op = ARRAY_OP_NOP, .sprint_op = SPRINT_RIG_ISOP,
		    .sprint_instr = SPRINT_RIG_ISOP_FIELDS(
		    .mb_device = SPRINT_RIG_TA) },
		{ .name = "the transposer-A SOP beside a STORE",
		    .op = ARRAY_OP_STORE, .chips_instr = 0x0007,
		    .we_cntl = 1 },
		{ .name = "the transposer-A SOP beside a RUG-R-A",
		    .op = ARRAY_OP_RUG,
		    .chips_instr = rug_instr(1, 1, RUG_REG_FLIP0) },
		{ .name = "the transposer-A SOP beside a NOP that writes",
		    .op = ARRAY_OP_NOP, .we_cntl = 1 },
	};
	cm2_bundle_t loada_beside = pinned_bundle(2, ARRAY_OP_NOP,
	    SOP_WRITES_TA, 0);
	cm2_bundle_t store_beside = pinned_bundle(2, ARRAY_OP_NOP,
	    SOP_WRITES_TA, 0);

	for (size_t i = 0; i < CM2_NITEMS(admitted); i++) {
		sprint_pinned_t word = admitted[i];
		cm2_bundle_t bundle;

		if (word.sprint_op == 0) {
			word.sprint_op = SPRINT_RIG_SOP;
			word.sprint_instr = SOP_WRITES_TA;
		}
		bundle = sprint_pinned_bundle(&word);
		check_sprint_load(context, word.name, 1, &bundle, word.fpu);
	}
	for (size_t i = 0; i < CM2_NITEMS(kept); i++) {
		sprint_pinned_t word = kept[i];
		pinned_setup_t setup = {
			.fpu = CM2_FPU_NONE, .words = PINNED_SINGLE,
			.error_enables = true,
		};
		cm2_bundle_t bundle;

		if (word.sprint_op == 0) {
			word.sprint_op = SPRINT_RIG_SOP;
			word.sprint_instr = SOP_WRITES_TA;
		}
		bundle = sprint_pinned_bundle(&word);
		check_pinned_setup(context, word.name, 1, &bundle, false,
		    &setup);
	}

	/* Two sections whose records differ, MADDR naming rows 0 and 1. */
	loada_beside.section[0].fields.sprint_op = SPRINT_RIG_SOP;
	loada_beside.section[1].fields.cm_op = ARRAY_OP_LOADA;
	loada_beside.section[1].fields.instr = 0;
	loada_beside.section[1].fields.maddr = 1;
	check_sprint_load(context, "the transposer-A SOP beside a NOP in "
	    "section 0, a LOADA in section 1", 2, &loada_beside,
	    CM2_FPU_NONE);

	store_beside.section[0].fields.sprint_op = SPRINT_RIG_SOP;
	store_beside.section[1].fields.cm_op = ARRAY_OP_STORE;
	store_beside.section[1].fields.instr = 0x0007;
	store_beside.section[1].fields.we_cntl = 1;
	store_beside.section[1].fields.maddr = 1;
	check_pinned_setup(context, "the transposer-A SOP beside a NOP in "
	    "section 0, a STORE in section 1", 2, &store_beside, false,
	    &pinned_plain);
	check_sections_alone(context, &store_beside);
}

/*
 * The hook observation over the differential generator's streams, with
 * array-chips-alone off: HOOK_BUNDLES bundles under the default set and
 * a tenth of that under each other set, on random machines with the
 * router, the cube wires and the matrix boards' model, SPRINT's on every
 * other machine where the shape allows it, whose streams then draw
 * SPRINT's words, the every-cycle test part and the spies. No spy may
 * see a call the admission rules out (spy_note()), and admitted bundles
 * must have run. A machine that stops is replaced.
 */
#define HOOK_BUNDLES	100000
#define HOOK_DRAIN	64	/* bundles between drains */

static void
test_admission_hook_observation(test_context_t *context)
{
	bool default_set = cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default());
	uint64_t total = default_set ? HOOK_BUNDLES : HOOK_BUNDLES / 10;
	uint64_t executed = 0, admitted = 0, violations = 0;
	char first_violation[sizeof(spies.first_violation) + 32] = "";

	for (uint64_t seed = 1; executed < total; seed++) {
		array_gen_random_t random;
		array_gen_shape_t shape;
		array_gen_machine_t machine;
		array_gen_stream_t stream;
		cm2_array_view_t view;
		test_part_t every;
		cm2_error_t error;
		cm2_status_t status = CM2_ERR_INVALID;
		uint64_t length;

		array_gen_seed(&random, UINT64_C(0x5b1e500000000000) + seed);
		array_gen_shape(&random, &shape);
		length = shape.processors > 8192 ?
		    ARRAY_GEN_FULL_SECTION_BUNDLES : 4096;
		if (length > total - executed)
			length = total - executed;
		if (seed % 2 == 1)
			status = array_gen_machine_create_sprint(&machine,
			    &shape, CM2_SPRINT_VERSION_2, context->fastpaths,
			    &error);
		if (status != CM2_OK && !TEST_REQUIRE_STATUS(context,
		    array_gen_machine_create(&machine, &shape,
		    context->fastpaths, &error), CM2_OK, &error))
			return;
		if (!spy_on_machine(context, &machine, &every)) {
			array_gen_machine_destroy(&machine);
			return;
		}
		array_gen_stream_init(&stream, &shape, array_gen_next(&random),
		    false);
		if (machine.sprint != NULL)
			array_gen_stream_sprint(&stream,
			    &machine.sprint_config);
		for (uint64_t b = 0; b < length; b++) {
			cm2_array_issued_t issued;
			cm2_bundle_t bundle;

			array_gen_bundle(&stream, &bundle);
			if (cm2_array_issue(machine.array, &bundle, &issued,
			    &error) != CM2_OK)
				break;
			if (b % HOOK_DRAIN == HOOK_DRAIN - 1 &&
			    (cm2_array_observe(machine.array, CM2_ARRAY_NOW,
			    &view, &error) != CM2_OK ||
			    cm2_array_run_state(machine.array) !=
			    CM2_ARRAY_RUNNING))
				break;
		}
		(void)cm2_array_observe(machine.array, CM2_ARRAY_NOW, &view,
		    &error);
		/* At least one bundle, so that a stopping stream advances. */
		executed += counter_of(machine.array,
		    CM2_ARRAY_COUNTER_SERIAL_BUNDLES) + 1;
		admitted += spies.admitted;
		if (violations == 0 && spies.violations != 0)
			(void)snprintf(first_violation,
			    sizeof(first_violation), "seed %llu, %s",
			    (unsigned long long)seed, spies.first_violation);
		violations += spies.violations;
		array_gen_machine_destroy(&machine);
	}
	TEST_CHECK(context, violations == 0, "%llu hook calls the admission "
	    "rules out; the first: %s", (unsigned long long)violations,
	    first_violation);
	TEST_CHECK(context, admitted > 0, "none of %llu bundles was "
	    "admitted", (unsigned long long)executed);
}

/*
 * Decode: the latch codes in a cycle that loads cube-in decode to
 * latchr-conflict when the cube wires are modeled [BETA p. 7], and the
 * send-only codes involve the wires internally, the others observably.
 */
static void
test_decode_cube(test_context_t *context)
{
	test_part_t wires;
	machine_t machine;

	if (!machine_init(context, &machine, 32, 64, 1))
		return;
	/* Decoding needs only the part's own decode, which never acts here. */
	test_part_init(&wires, CM2_ARRAY_PART_CUBE_WIRES, 0xff);
	install(&machine, &wires);
	for (uint8_t code = 1; code <= 7; code++) {
		cm2_cycle_fields_t fields;
		array_cycle_t cycle;
		array_stop_t stop = { .reason = ARRAY_STOP_NONE };
		const array_action_t *cube;
		bool latches = code != 1 && code != 4;

		bzero(&fields, sizeof(fields));
		fields.cm_op = ARRAY_OP_RUG;
		fields.instr = ARRAY_RUG_CUBE;
		fields.cube_cntl = code;
		array_decode(&machine.params, &fields, &cycle, &stop);
		cube = cycle.actions[ARRAY_TABLE_CUBE];
		TEST_CHECK(context, cube != NULL && cube->part ==
		    CM2_ARRAY_PART_CUBE_WIRES && cube->use == (latches ?
		    ARRAY_PART_USE_OBSERVABLE : ARRAY_PART_USE_INTERNAL),
		    "code %u: cube entry", code);
		TEST_CHECK(context, stop.reason == (latches ?
		    ARRAY_STOP_LATCHR_CONFLICT : ARRAY_STOP_NONE),
		    "code %u: decode stop %d", code, (int)stop.reason);

		/*
		 * In a NOP, which loads no cube-in, every code under which
		 * chips send declares the cube pins, and a send-only code
		 * is a node-local internal use that declares its drive's
		 * reads. None stops at decode. A send-only code whose
		 * partition group does not latch declares nothing
		 * (test_cube_send_declares_nothing()).
		 */
		fields.cm_op = ARRAY_OP_NOP;
		fields.instr = 0;
		stop.reason = ARRAY_STOP_NONE;
		array_decode(&machine.params, &fields, &cycle, &stop);
		cube = cycle.actions[ARRAY_TABLE_CUBE];
		TEST_CHECK(context, cube != NULL && stop.reason ==
		    ARRAY_STOP_NONE && ((cube->may_drive & ARRAY_BUS_CUBE) !=
		    0) == (code != 7) && ((cube->writes &
		    ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_CUBE_IN)) != 0) ==
		    latches, "code %u in a NOP: declarations", code);
		TEST_CHECK(context, latches || (cube->node_local &&
		    (cube->reads & ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_WDS)) !=
		    0), "code %u in a NOP: the send-only declaration", code);
	}
	machine_close(&machine);
}

/* The opcode's decoded INSTR fields, by the member the opcode uses. */
static bool
instr_fields_agree(const array_cycle_t *a, const array_cycle_t *b)
{
	switch (a->op) {
	case ARRAY_OP_LOADA:
		return (a->u.loada.flagr == b->u.loada.flagr &&
		    a->u.loada.bsel == b->u.loada.bsel &&
		    a->u.loada.aluc == b->u.loada.aluc);
	case ARRAY_OP_LOADB:
		return (a->u.loadb.cond == b->u.loadb.cond &&
		    a->u.loadb.inv == b->u.loadb.inv &&
		    a->u.loadb.alus == b->u.loadb.alus);
	case ARRAY_OP_STORE:
		return (a->u.store.flagw == b->u.store.flagw &&
		    a->u.store.edge == b->u.store.edge &&
		    a->u.store.cube == b->u.store.cube);
	case ARRAY_OP_LOADI:
		return (a->u.loadi_data == b->u.loadi_data);
	case ARRAY_OP_ROUTE:
		return (a->u.route.cycle == b->u.route.cycle &&
		    a->u.route.check == b->u.route.check &&
		    a->u.route.xor_bits == b->u.route.xor_bits &&
		    a->u.route.snarf == b->u.route.snarf &&
		    a->u.route.odd == b->u.route.odd);
	case ARRAY_OP_RUG:
		return (a->u.rug.op == b->u.rug.op &&
		    a->u.rug.reg == b->u.rug.reg);
	case ARRAY_OP_NOP:
	case ARRAY_OP_READ:
	case ARRAY_OP_COUNT:
		break;		/* no chip reads the bits */
	}
	return (true);
}

static bool
selections_agree(const array_selection_t *a, const array_selection_t *b)
{
	return (a->kind == b->kind && a->index == b->index &&
	    a->first_chip == b->first_chip && a->board_reg == b->board_reg &&
	    a->entry == b->entry);
}

/*
 * Sections share a decoded cycle exactly: for random bundles in a machine
 * of four sections and random clocked masks, each group's cycle equals,
 * member by member, the cycle each member's fields decode to alone, each
 * member's selection equals the one its chip select gives alone, and a
 * section outside the mask has no decoded cycle.
 */
static bool
cycles_agree(const array_cycle_t *a, const array_cycle_t *b)
{
	if (a->op != b->op || !instr_fields_agree(a, b) ||
	    a->maddr_row != b->maddr_row ||
	    a->row_aliased != b->row_aliased || a->write.lo != b->write.lo ||
	    a->write.hi != b->write.hi || a->pmode != b->pmode ||
	    a->parity_bad != b->parity_bad || a->mbz_set != b->mbz_set ||
	    a->reads != b->reads || a->writes != b->writes ||
	    a->uses != b->uses)
		return (false);
	for (int t = 0; t < ARRAY_TABLE_COUNT; t++)
		if (a->actions[t] != b->actions[t])
			return (false);
	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++)
		if (a->parts.slot[p].acts != b->parts.slot[p].acts)
			return (false);
	return (true);
}

static void
test_decode_sharing(test_context_t *context)
{
	uint64_t state = 0x2545f4914f6cdd1du;
	array_bundle_t *decoded;
	machine_t machine;

	if (!machine_open(context, &machine, 4096, 64, 4))
		return;
	decoded = calloc(1, sizeof(*decoded) +
	    CM2_ARRAY_MAX_SECTIONS * sizeof(array_cycle_t));
	if (!TEST_REQUIRE(context, decoded != NULL, "out of memory")) {
		machine_close(&machine);
		return;
	}
	for (unsigned int i = 0; i < 2000; i++) {
		cm2_bundle_t bundle;

		bzero(&bundle, sizeof(bundle));
		for (int s = 0; s < 4; s++) {
			cm2_cycle_fields_t *f = &bundle.section[s].fields;
			bool own = s > 0 && (state >> 60) % 3 == 0;

			state ^= state << 13;
			state ^= state >> 7;
			state ^= state << 17;
			if (s > 0 && !own) {
				*f = bundle.section[0].fields;
				continue;
			}
			f->cm_op = (uint8_t)(state % 8);
			f->instr = (uint16_t)(state >> 8);
			f->maddr = (uint32_t)(state >> 24) % 128;
			f->we_cntl = (uint8_t)((state >> 40) % 3);
			f->odd = ((state >> 43) & 1) != 0;
			bundle.section[s].chip_select =
			    (uint16_t)((state >> 44) & 0x0fff);
		}
		bundle.clocked = (uint8_t)(1 + (state >> 52) % 15);
		cm2_bundle_set_one_group(&bundle);
		array_decode_bundle(machine.array, &bundle, i, decoded);
		for (uint32_t s = 0; s < 4; s++) {
			const array_cycle_t *cycle;
			array_cycle_t alone;
			array_stop_t stop = { .reason = ARRAY_STOP_NONE };

			if ((bundle.clocked >> s & 1) == 0) {
				if (decoded->cycle_of[s] != ARRAY_NO_CYCLE) {
					TEST_CHECK(context, false, "bundle %u "
					    "decoded unclocked section %u", i,
					    s);
					i = 2000;
					break;
				}
				continue;
			}
			cycle = &decoded->cycles[decoded->cycle_of[s]];
			array_decode(&machine.params, &bundle.section[s].fields,
			    &alone, &stop);
			array_select(&machine.params, s,
			    bundle.section[s].chip_select, &alone, &stop);
			if (!cycles_agree(cycle, &alone) ||
			    !selections_agree(&cycle->selection[s],
			    &alone.selection[s])) {
				TEST_CHECK(context, false, "bundle %u section "
				    "%u: the shared cycle differs", i, s);
				i = 2000;
				break;
			}
		}
	}
	free(decoded);
	machine_close(&machine);
}

/*
 * The cycle count stays below 2^63: issue refuses the bundle that would
 * take it there, as repeat does, so every count is restorable.
 */
static void
test_issue_cycle_limit(test_context_t *context)
{
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_array_issued_t issued;
	machine_t machine;
	cm2_error_t error;
	uint64_t cycle;

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	TEST_CHECK_STATUS(context, restore_element(&machine,
	    CM2_ARRAY_ITEM_COUNTER, CM2_ARRAY_COUNTER_CYCLE, 0, 0,
	    CM2_ARRAY_CYCLE_LIMIT - 2), CM2_OK, NULL);
	TEST_CHECK_STATUS(context, issue(&machine, &nop, &error), CM2_OK,
	    &error);
	TEST_CHECK_STATUS(context, issue(&machine, &nop, &error),
	    CM2_ERR_INVALID, &error);
	cycle = read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CYCLE, 0, 0);
	TEST_CHECK(context, cycle == CM2_ARRAY_CYCLE_LIMIT - 1,
	    "the cycle count reached 0x%llx", (unsigned long long)cycle);
	TEST_CHECK_STATUS(context, restore_element(&machine,
	    CM2_ARRAY_ITEM_COUNTER, CM2_ARRAY_COUNTER_CYCLE, 0, 0, cycle),
	    CM2_OK, NULL);
	machine_close(&machine);

	/* A repeat may end at 2^63 - 1 too, and no further. */
	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	TEST_CHECK_STATUS(context, restore_element(&machine,
	    CM2_ARRAY_ITEM_COUNTER, CM2_ARRAY_COUNTER_CYCLE, 0, 0,
	    CM2_ARRAY_CYCLE_LIMIT - 1 - 1000), CM2_OK, NULL);
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, &nop, 1,
	    1000, &issued, &error), CM2_OK, &error);
	cycle = read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CYCLE, 0, 0);
	TEST_CHECK(context, cycle == CM2_ARRAY_CYCLE_LIMIT - 1,
	    "the repeat ended at cycle 0x%llx", (unsigned long long)cycle);
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, &nop, 1, 1,
	    &issued, &error), CM2_ERR_INVALID, &error);
	machine_close(&machine);
}

/* A stopped array refuses restores, which would change a stopped state. */
static void
test_restore_refused_when_stopped(test_context_t *context)
{
	cm2_bundle_t reserved = bundle_of(ARRAY_OP_LOADA,
	    instr_put(0, INSTR_LOADA_FLAGR, 4), 0, 0);
	cm2_array_item_t item = item_of(CM2_ARRAY_ITEM_PLANE,
	    CM2_ARRAY_PLANE_A, 0, 0);
	machine_t machine;
	cm2_error_t error;

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	(void)issue(&machine, &reserved, &error);
	(void)read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CYCLE, 0, 0);
	TEST_CHECK(context, cm2_array_run_state(machine.array) ==
	    CM2_ARRAY_STOPPED, "flag 4 did not stop the array");
	cm2_error_clear(&error);
	TEST_CHECK(context, cm2_array_restore(machine.array, &item, 1,
	    &error) == CM2_ERR_INVALID && strstr(error.message,
	    "array is stopped") != NULL,
	    "a stopped array took a restore (%s)", error.message);
	TEST_CHECK(context, read_element(&machine, CM2_ARRAY_ITEM_PLANE,
	    CM2_ARRAY_PLANE_A, 0, 0) == 0, "the refused restore wrote");
	machine_close(&machine);
}

/*
 * A view filled while bundles are still queued goes stale when a later
 * call executes them, even a restore that the stop they reach refuses:
 * the state the view reads has changed.
 */
static void
test_view_stale_after_drain(test_context_t *context)
{
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0, 0, 0);
	cm2_bundle_t reserved = bundle_of(ARRAY_OP_LOADA,
	    instr_put(0, INSTR_LOADA_FLAGR, 4), 0, 0);
	cm2_array_item_t plane_a = item_of(CM2_ARRAY_ITEM_PLANE,
	    CM2_ARRAY_PLANE_A, 0, 0);
	cm2_array_item_t plane_b = item_of(CM2_ARRAY_ITEM_PLANE,
	    CM2_ARRAY_PLANE_B, 0, 0);
	cm2_array_view_t view;
	machine_t machine;
	cm2_error_t error;
	uint64_t value;

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	TEST_CHECK_STATUS(context, restore_element(&machine,
	    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, 0, 0, 0x00ff),
	    CM2_OK, NULL);
	(void)issue(&machine, &nop, &error);
	(void)issue(&machine, &loada, &error);
	(void)issue(&machine, &reserved, &error);
	if (!TEST_REQUIRE_STATUS(context, cm2_array_observe(machine.array, 1,
	    &view, &error), CM2_OK, &error)) {
		machine_close(&machine);
		return;
	}
	TEST_CHECK(context, cm2_array_read(&view, &plane_a, &value,
	    &error) == CM2_OK && value == 0, "plane A before the LOADA: "
	    "0x%llx", (unsigned long long)value);

	/* The restore drains the LOADA and the stopping bundle. */
	TEST_CHECK(context, cm2_array_restore(machine.array, &plane_b, 1,
	    &error) == CM2_ERR_INVALID && cm2_array_run_state(machine.array)
	    == CM2_ARRAY_STOPPED, "the restore was not refused at the stop");
	cm2_error_clear(&error);
	TEST_CHECK(context, cm2_array_read(&view, &plane_a, &value,
	    &error) == CM2_ERR_INVALID && strstr(error.message,
	    "the view is stale") != NULL, "the view filled before the "
	    "drain still reads plane A (0x%llx)", (unsigned long long)value);
	TEST_CHECK(context, read_element(&machine, CM2_ARRAY_ITEM_PLANE,
	    CM2_ARRAY_PLANE_A, 0, 0) == 0x00ff, "the LOADA did not execute");
	machine_close(&machine);
}

/* A machine has one chip kind; creation refuses a mixed population. */
static void
test_mixed_kinds_refused(test_context_t *context)
{
	machine_t machine;
	cm2_error_t error;

	if (!machine_init(context, &machine, 64, 64, 1))
		return;
	machine.kinds[3] = CM2_CHIP_STUD;
	cm2_error_clear(&error);
	TEST_CHECK(context, cm2_array_create(&machine.params, &machine.array,
	    &error) == CM2_ERR_INVALID && machine.array == NULL &&
	    strstr(error.message, "one chip kind") != NULL,
	    "a mixed population was created (%s)", error.message);
	TEST_CHECK(context, cm2_budget_used(&machine.budget,
	    CM2_RESOURCE_HOST_MEMORY) == 0, "the refusal charged the budget");
	machine_close(&machine);
}

/*
 * Every memory size that was built, 65,536, 262,144 and 1,048,576 bits per
 * processor [TS87 p. 24; CMIS p. 7; TS90 p. 12], decodes MADDR's lines 0
 * to m - 1 (manual 5.3), and so does each small power-of-two size of the
 * engine tests: the array creates them all.
 */
static void
test_memory_sizes_created(test_context_t *context)
{
	static const uint32_t sizes[] = {
		64, 65536, 131072, 262144, 1048576,
	};
	machine_t machine;
	cm2_error_t error;

	for (size_t i = 0; i < CM2_NITEMS(sizes); i++) {
		if (!machine_init(context, &machine, 32, sizes[i], 1))
			return;
		cm2_error_clear(&error);
		TEST_CHECK_STATUS(context, cm2_array_create(&machine.params,
		    &machine.array, &error), CM2_OK, &error);
		machine_close(&machine);
	}
}

/*
 * A board's index is relative to the partition, as a chip's is: with
 * first chip 32, the board at physical chips 32-63 is the partition's
 * board 0 and holds its chips 0-31; physical board 0 lies outside.
 */
static void
test_board_index_relative(test_context_t *context)
{
	machine_t machine;
	array_selection_t selection;

	if (!machine_init(context, &machine, 1024, 64, 1))
		return;
	machine.params.first_chip = 32;
	selection = selected_chip(&machine.params, 0,
	    (uint16_t)(0x1000 | 1U << 5 | 2));
	TEST_CHECK(context, selection.kind == ARRAY_SELECT_BOARD &&
	    selection.index == 0 && selection.first_chip == 0 &&
	    selection.board_reg == 2, "physical board 1 selected as kind %d, "
	    "board %u, first chip %u, register %u", (int)selection.kind,
	    selection.index, selection.first_chip, selection.board_reg);
	selection = selected_chip(&machine.params, 0,
	    (uint16_t)(0x1000 | 2U << 5));
	TEST_CHECK(context, selection.kind == ARRAY_SELECT_BOARD &&
	    selection.index == 1 && selection.first_chip == 32,
	    "physical board 2 selected as board %u, first chip %u",
	    selection.index, selection.first_chip);
	selection = selected_chip(&machine.params, 0, (uint16_t)0x1000);
	TEST_CHECK(context, selection.kind == ARRAY_SELECT_NONE,
	    "physical board 0, outside the partition, was selected");
	selection = selected_chip(&machine.params, 0, (uint16_t)33);
	TEST_CHECK(context, selection.kind == ARRAY_SELECT_CHIP &&
	    selection.index == 1, "physical chip 33 selected as %u",
	    selection.index);
	machine_close(&machine);
}

/*
 * Stop reasons, error codes and chips out of range fail the array, never
 * index; an inference recorded on a chip outside the section does too.
 */
static void
test_raise_out_of_range(test_context_t *context)
{
	static const int stops[] = { ARRAY_STOP_REASON_COUNT, 40, -1 };
	static const int codes[] = { ARRAY_ERROR_CODE_COUNT, 40 };
	/* The machine of run_with_parts() has chips 0 and 1. */
	static const struct {
		uint32_t	chip;
		cm2_status_t	status;
	} record_chips[] = {
		{ 1, CM2_OK }, { CM2_ARRAY_NO_CHIP, CM2_OK },
		{ 2, CM2_ERR_INTERNAL }, { 4096, CM2_ERR_INTERNAL },
	};
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	test_part_t router;
	machine_t machine;
	cm2_error_t error;

	for (size_t i = 0; i < CM2_NITEMS(stops); i++) {
		test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
		router.action.stops = UINT32_MAX;
		router.raise_stop = (array_stop_reason_t)stops[i];
		TEST_CHECK_STATUS(context, run_with_parts(context, &machine,
		    &router, NULL, &nop, &error), CM2_ERR_INTERNAL, &error);
		machine_close(&machine);
	}
	for (size_t i = 0; i < CM2_NITEMS(codes); i++) {
		test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
		router.action.errors = UINT8_MAX;
		router.raise_error = codes[i];
		TEST_CHECK_STATUS(context, run_with_parts(context, &machine,
		    &router, NULL, &nop, &error), CM2_ERR_INTERNAL, &error);
		machine_close(&machine);
	}
	for (size_t i = 0; i < CM2_NITEMS(record_chips); i++) {
		test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
		router.record = true;
		router.record_chip = record_chips[i].chip;
		TEST_CHECK_STATUS(context, run_with_parts(context, &machine,
		    &router, NULL, &nop, &error), record_chips[i].status,
		    &error);
		machine_close(&machine);
	}
}

/*
 * A RUG write of register 19 sets both enables of the error pin before
 * the pin reads them [BETA pp. 14, 21-22], so the cycle reads neither's
 * power-up value: in strict mode it records nothing and runs.
 */
static void
test_register_19_write(test_context_t *context)
{
	cm2_bundle_t write = bundle_of(ARRAY_OP_RUG,
	    (uint16_t)(ARRAY_RUG_W_A | RUG_REG_ERROR << 4), 0, 0);
	machine_t machine;
	cm2_error_t error;

	if (!machine_init(context, &machine, 32, 64, 1))
		return;
	machine.params.strict = true;
	if (!machine_create(context, &machine))
		return;
	mark_written(&machine, CM2_ARRAY_WRITTEN_MEMORY, 0);
	mark_written(&machine, CM2_ARRAY_WRITTEN_A, 0);
	mark_written(&machine, CM2_ARRAY_WRITTEN_PARITY_P, 0);
	(void)issue(&machine, &write, &error);
	(void)read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CYCLE, 0, 0);
	TEST_CHECK(context, cm2_array_run_state(machine.array) ==
	    CM2_ARRAY_RUNNING, "the register 19 write stopped with %s",
	    stop_reason(&machine));
	machine_close(&machine);
}

/*
 * The instruction bus is driven whole or not at all: a board register
 * that drives part of it fails the array, and one that drives all of it
 * is the READ's word.
 */
static void
test_instr_bus_whole(test_context_t *context)
{
	cm2_bundle_t read = bundle_of(ARRAY_OP_READ, 0, 0, 0);
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	test_part_t board;
	machine_t machine;
	cm2_error_t error;

	set_chip_select(&read, (uint16_t)(0x1000 | 3));
	test_part_init(&board, CM2_ARRAY_PART_MATRIX_BOARD, UINT8_MAX);
	board.buses = ARRAY_BUS_INSTR;
	board.instr_lanes = 0x00ff;
	board.value = 0x1234;
	TEST_CHECK_STATUS(context, run_with_parts(context, &machine, &board,
	    NULL, &read, &error), CM2_ERR_INTERNAL, &error);
	TEST_CHECK(context, strstr(error.message, "matrix-board leaves the "
	    "instruction bus of chip 0 partly undriven") != NULL,
	    "the failure names no partly driven chip 0: %s", error.message);
	machine_close(&machine);

	test_part_init(&board, CM2_ARRAY_PART_MATRIX_BOARD, UINT8_MAX);
	board.buses = ARRAY_BUS_INSTR;
	board.instr_lanes = 0xffff;
	board.value = 0x1234;
	if (!TEST_REQUIRE_STATUS(context, run_with_parts(context, &machine,
	    &board, NULL, &read, &error), CM2_OK, &error)) {
		machine_close(&machine);
		return;
	}
	(void)issue(&machine, &nop, &error);
	TEST_CHECK(context, sample(&machine, CM2_ARRAY_OUTPUT_READ_DATA, 0) ==
	    0x1234, "the board's word read 0x%04x",
	    sample(&machine, CM2_ARRAY_OUTPUT_READ_DATA, 0));
	machine_close(&machine);
}

/*
 * A cube control under which chips only send, in a bundle in which no
 * section of their partition group latches, drives nothing, as on the
 * machine the group would be alone, so it declares nothing: it marks no
 * stop and reads no power-up value. The cube decoder still records
 * cube-cntl-pins for its nonzero code, which a strict machine stops on.
 */
static void
test_cube_send_declares_nothing(test_context_t *context)
{
	cm2_bundle_t send = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_array_issued_t issued;
	cm2_array_view_t view;
	cm2_array_stop_info_t stop;
	machine_t machine;
	cm2_error_t error;

	for (int s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
		send.section[s].fields.cube_cntl = 1;
	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	(void)cm2_array_issue(machine.array, &send, &issued, &error);
	(void)read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CYCLE, 0, 0);
	TEST_CHECK(context, !issued.may_stop && !recorded(&machine,
	    CM2_INFERENCE_POWER_UP_ZERO), "a send-only cube control marked "
	    "may_stop %d or read a power-up value", issued.may_stop);
	TEST_CHECK(context, recorded(&machine, CM2_INFERENCE_CUBE_CNTL_PINS),
	    "a send-only cube control did not record cube-cntl-pins");
	machine_close(&machine);

	if (!machine_init(context, &machine, 32, 64, 1))
		return;
	machine.params.strict = true;
	if (!machine_create(context, &machine))
		return;
	(void)issue(&machine, &send, &error);
	if (TEST_REQUIRE_STATUS(context, cm2_array_observe(machine.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error) &&
	    TEST_REQUIRE_STATUS(context, cm2_array_read_stop(&view, &stop,
	    &error), CM2_OK, &error)) {
		TEST_CHECK(context, strcmp(stop.reason, "strict-inference") ==
		    0 && stop.inference == CM2_INFERENCE_CUBE_CNTL_PINS,
		    "strict: a send-only cube control stopped with %s naming "
		    "inference %d", stop.reason, (int)stop.inference);
	}
	machine_close(&machine);
}

/*
 * A READ declares the selected chip's memory read in every section of
 * its cycle, so a section that selects nothing records the inferences
 * of that read as one that selects a chip does: memory-address-alias for
 * a row above the installed size, and power-up-zero for an unwritten
 * row. Only a selected chip checks memory [BETA pp. 8, 21, 29]: a word
 * whose check bits do not match raises an error, and records
 * read-data-corrected, in a chip the READ selects and in no chip of a
 * section that selects nothing. Each case records exactly these and its
 * selection inference.
 */
static void
test_read_unselected(test_context_t *context)
{
	static const uint16_t chip_selects[] = { 0x0fff, 0x0000 };
	/* The inferences each case records, indexed by inference. */
	static const bool expect_unselected[CM2_INFERENCE_COUNT] = {
		[CM2_INFERENCE_CHIP_SELECT_UNMATCHED] = true,
		[CM2_INFERENCE_MEMORY_ADDRESS_ALIAS] = true,
		[CM2_INFERENCE_POWER_UP_ZERO] = true,
	};
	static const bool expect_selected[CM2_INFERENCE_COUNT] = {
		[CM2_INFERENCE_CHIP_SELECT_DECODE] = true,
		[CM2_INFERENCE_MEMORY_ADDRESS_ALIAS] = true,
		[CM2_INFERENCE_POWER_UP_ZERO] = true,
		[CM2_INFERENCE_READ_DATA_CORRECTED] = true,
	};

	for (size_t i = 0; i < CM2_NITEMS(chip_selects); i++) {
		bool selects = chip_selects[i] == 0x0000;
		cm2_bundle_t read = bundle_of(ARRAY_OP_READ, 0, 64, 0);
		machine_t machine;
		cm2_error_t error;
		const bool *expect = selects ? expect_selected :
		    expect_unselected;
		uint64_t codes;

		set_chip_select(&read, chip_selects[i]);
		if (!machine_open(context, &machine, 32, 64, 1))
			return;
		/* Data 1 under the check bits of 0: a single-bit error. */
		(void)restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
		    CM2_ARRAY_MEMORY_DATA, 0, 0, 1);
		(void)issue(&machine, &read, &error);
		codes = read_element(&machine, CM2_ARRAY_ITEM_CHIP,
		    CM2_ARRAY_CHIP_PENDING_CODES, 0, 0);
		for (int n = CM2_INFERENCE_NONE + 1; n < CM2_INFERENCE_COUNT;
		    n++) {
			bool expected = expect[n];

			TEST_CHECK(context, recorded(&machine,
			    (cm2_inference_t)n) == expected, "chip select "
			    "0x%04x: %s is %srecorded", chip_selects[i],
			    cm2_inference_info((cm2_inference_t)n)->name,
			    expected ? "not " : "");
		}
		TEST_CHECK(context, (codes != 0) == selects, "chip select "
		    "0x%04x: chip 0 has pending codes 0x%llx", chip_selects[i],
		    (unsigned long long)codes);
		TEST_CHECK(context, cm2_array_run_state(machine.array) ==
		    CM2_ARRAY_RUNNING, "chip select 0x%04x: the READ stopped "
		    "with %s", chip_selects[i], stop_reason(&machine));
		machine_close(&machine);
	}
}

/*
 * One bundle on a fresh machine of the given size after the given
 * restores, then two NOPs so that the bundle's errors reach the sense
 * lines; whether the inference was recorded.
 */
typedef struct site_restore {
	cm2_array_item_kind_t	kind;
	uint32_t		field;
	uint32_t		chip;
	uint64_t		value;
} site_restore_t;

static bool
records_at_site(test_context_t *context, uint32_t processors,
    const site_restore_t *restores, size_t count, const cm2_bundle_t *bundle,
    cm2_inference_t inference, uint16_t *error_lines)
{
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	machine_t machine;
	cm2_error_t error;
	bool result;

	if (!machine_open(context, &machine, processors, 64, 1))
		return (false);
	for (size_t i = 0; i < count; i++)
		TEST_CHECK(context, restore_element(&machine, restores[i].kind,
		    restores[i].field, restores[i].chip, 0,
		    restores[i].value) == CM2_OK, "restore %zu refused", i);
	(void)issue(&machine, bundle, &error);
	(void)issue(&machine, &nop, &error);
	(void)issue(&machine, &nop, &error);
	if (error_lines != NULL)
		*error_lines = sample(&machine, CM2_ARRAY_OUTPUT_ERROR, 0);
	(void)read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CYCLE, 0, 0);
	result = recorded(&machine, inference);
	machine_close(&machine);
	return (result);
}

/*
 * Inferences are recorded where the reading they name is used, and not
 * where it is not: each case runs a bundle with and without the
 * condition the inference covers.
 * - memory-check-in-loadi: a LOADI that checks a bad word, not a clean
 *   one;
 * - io-pin-released: a RUG read of the status register while the chip
 *   takes its I/O latch from the pin, not otherwise;
 * - parity-error-executes: a forced parity error in a bundle that writes
 *   state, not in a NOP;
 * - section-halves: an error line that differs between the halves of a
 *   section of 16,384 processors, not lines that agree.
 */
static void
test_inference_sites(test_context_t *context)
{
	/* The zero word with check bits E(0) XOR 0x03 [BETA pp. 21-22]. */
	const site_restore_t bad_word = { CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_CHECK, 0, 0x0c };
	const site_restore_t from_pin = { CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_IO_FROM_PIN, 0, 1 };
	const site_restore_t both_halves[] = {
		{ CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_CHECK, 0, 0x0c },
		{ CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_ERROR_ENABLE, 0, 1 },
		{ CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_CHECK, 512, 0x0c },
		{ CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_ERROR_ENABLE, 512, 1 },
	};
	cm2_bundle_t loadi = bundle_of(ARRAY_OP_LOADI, 0x1234, 0, 0);
	cm2_bundle_t status_read = bundle_of(ARRAY_OP_RUG, 0, 0, 0);
	cm2_bundle_t forced_loada = bundle_of(ARRAY_OP_LOADA, 0, 0, 0);
	cm2_bundle_t forced_nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0, 0, 0);
	uint16_t instr = 0, lines = 0;

	TEST_CHECK(context, records_at_site(context, 32, &bad_word, 1, &loadi,
	    CM2_INFERENCE_MEMORY_CHECK_IN_LOADI, NULL),
	    "a LOADI of a bad word did not record memory-check-in-loadi");
	TEST_CHECK(context, !records_at_site(context, 32, NULL, 0, &loadi,
	    CM2_INFERENCE_MEMORY_CHECK_IN_LOADI, NULL),
	    "a LOADI of a clean word recorded memory-check-in-loadi");

	instr = instr_put(instr, INSTR_RUG_RW, ARRAY_RUG_R_A & 1);
	instr = instr_put(instr, INSTR_RUG_AC, (ARRAY_RUG_R_A >> 1) & 1);
	instr = instr_put(instr, INSTR_RUG_NEWS, (ARRAY_RUG_R_A >> 2) & 1);
	instr = instr_put(instr, INSTR_RUG_REG, RUG_REG_STATUS);
	for (int s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
		status_read.section[s].fields.instr = instr;
	TEST_CHECK(context, records_at_site(context, 32, &from_pin, 1,
	    &status_read, CM2_INFERENCE_IO_PIN_RELEASED, NULL),
	    "a status read with the pin released did not record "
	    "io-pin-released");
	TEST_CHECK(context, !records_at_site(context, 32, NULL, 0,
	    &status_read, CM2_INFERENCE_IO_PIN_RELEASED, NULL),
	    "a status read without the pin recorded io-pin-released");

	for (int s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++) {
		forced_loada.section[s].fields.enc_a = ENC_A_CM_PARITY_ERROR;
		forced_nop.section[s].fields.enc_a = ENC_A_CM_PARITY_ERROR;
	}
	TEST_CHECK(context, records_at_site(context, 32, NULL, 0,
	    &forced_loada, CM2_INFERENCE_PARITY_ERROR_EXECUTES, NULL),
	    "a forced parity error in a LOADA did not record "
	    "parity-error-executes");
	TEST_CHECK(context, !records_at_site(context, 32, NULL, 0,
	    &forced_nop, CM2_INFERENCE_PARITY_ERROR_EXECUTES, NULL),
	    "a forced parity error in a NOP recorded parity-error-executes");

	TEST_CHECK(context, records_at_site(context, 16384, both_halves, 2,
	    &loada, CM2_INFERENCE_SECTION_HALVES, &lines) && lines == 0x1,
	    "an error in half 0 only: lines 0x%x; expected 0x1 and "
	    "section-halves recorded", lines);
	TEST_CHECK(context, !records_at_site(context, 16384, both_halves, 4,
	    &loada, CM2_INFERENCE_SECTION_HALVES, &lines) && lines == 0x3,
	    "errors in both halves: lines 0x%x; expected 0x3 and "
	    "section-halves not recorded", lines);
}

/*
 * The engine reports an error pending from the step that raises it to the
 * step that records it, in parity mode too: chip 0 reads in parity mode
 * because Parity-p is set [BETA pp. 7-9, 16, 21], and the word 0x0001
 * with check bits 0 has bad parity. Repeat's quiescence test reads this
 * report.
 */
static void
test_errors_pending_parity_mode(test_context_t *context)
{
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0, 0, 0);
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	machine_t machine;
	cm2_error_t error;

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	(void)restore_element(&machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_PARITY_P, 0, 0, 1);
	(void)restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_DATA, 0, 0, 0x0001);
	(void)restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_CHECK, 0, 0, 0);
	TEST_CHECK(context, !machine.array->engine_ops->errors_pending(
	    machine.array->engine, 0), "an error pending before any step");

	(void)issue(&machine, &loada, &error);
	TEST_CHECK(context, read_element(&machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_PENDING_CODES, 0, 0) == 0x04,
	    "the LOADA left no parity error pending");
	TEST_CHECK(context, machine.array->engine_ops->errors_pending(
	    machine.array->engine, 0), "the engine reports no error pending "
	    "after a parity error in parity mode");

	(void)issue(&machine, &nop, &error);
	TEST_CHECK(context, read_element(&machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_ERROR_CODE, 0, 0) == 0x04,
	    "the NOP did not record the parity error");
	TEST_CHECK(context, !machine.array->engine_ops->errors_pending(
	    machine.array->engine, 0), "the engine reports an error pending "
	    "after the next bundle recorded it");
	machine_close(&machine);
}

/*
 * An init line names a pipeline entry's read kind, or gives its number
 * when the kind has no name (the 2-bit field's value 3), so that the line
 * parses.
 */
static void
test_render_unnamed_read_kind(test_context_t *context)
{
	cm2_array_item_t item = item_of(CM2_ARRAY_ITEM_PIPELINE,
	    CM2_ARRAY_PIPELINE_OUTPUTS, 0, 0);
	const char *machine_lines = "cm2-array-test 1\n"
	    "machine processors 32 memory-bits 64 chip beta\n";
	cm2_testprog_t *program;
	uint32_t error_line;
	machine_t machine;
	cm2_error_t error;
	char *text = NULL;
	size_t size = 0;
	FILE *stream;

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	stream = open_memstream(&text, &size);
	if (!TEST_REQUIRE(context, stream != NULL, "no memory stream")) {
		machine_close(&machine);
		return;
	}
	(void)fputs(machine_lines, stream);
	syntax_render_init(stream, machine.array, &item,
	    CM2_ARRAY_OUTPUTS_PACK(0, 0, 0, 3, 0x1234, 0));
	(void)fclose(stream);
	TEST_CHECK(context, text != NULL && strstr(text, " read=3 ") != NULL,
	    "the line does not give read kind 3 as a number:\n%s", text);
	if (text != NULL && TEST_REQUIRE_STATUS(context,
	    cm2_testprog_parse(text, size, &program, &error_line, &error),
	    CM2_OK, &error))
		cm2_testprog_free(program);
	free(text);
	machine_close(&machine);
}

/*
 * Repeat takes the idle shortcut once the array has become quiescent,
 * within three copies, not only when it is quiescent at the call; with
 * array-idle-skip off it steps every copy, on a quiescent array too. The
 * serial-bundles counter tells how many copies stepped.
 */
static void
test_repeat_idle_skip(test_context_t *context)
{
	cm2_bundle_t store = bundle_of(ARRAY_OP_STORE, 0x0007, 0, 0);
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	bool skipping = cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_ARRAY_IDLE_SKIP);
	const uint64_t copies = UINT64_C(1) << 16;
	cm2_array_issued_t issued;
	machine_t machine;
	cm2_error_t error;
	uint64_t stepped;

	/* A STORE drives the global lines, so the array is not quiescent. */
	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	(void)issue(&machine, &store, &error);
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, &nop, 1,
	    copies, &issued, &error), CM2_OK, &error);
	stepped = read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_SERIAL_BUNDLES, 0, 0);
	TEST_CHECK(context, read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CYCLE, 0, 0) == copies + 1,
	    "the repeat did not reach its cycle");
	TEST_CHECK(context, skipping ? stepped <= 5 : stepped == copies + 1,
	    "after a STORE, %llu bundles stepped with idle skipping %s",
	    (unsigned long long)stepped, skipping ? "on" : "off");
	machine_close(&machine);

	/* A fresh array is quiescent. */
	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, &nop, 1,
	    1000, &issued, &error), CM2_OK, &error);
	stepped = read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_SERIAL_BUNDLES, 0, 0);
	TEST_CHECK(context, skipping ? stepped == 1 : stepped == 1000,
	    "on a quiescent array, %llu bundles stepped with idle skipping "
	    "%s", (unsigned long long)stepped, skipping ? "on" : "off");
	machine_close(&machine);

	/*
	 * Quiescence asks only of the sections the period clocks: a STORE
	 * that leaves section 1's global lines in its pipeline, with section
	 * 1 then halted, does not keep NOPs clocking section 0 from being
	 * skipped.
	 */
	if (!machine_open(context, &machine, 2048, 64, 2))
		return;
	store.clocked = 0x2;
	cm2_bundle_set_one_group(&store);
	(void)issue(&machine, &store, &error);
	nop.clocked = 0x1;
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, &nop, 1,
	    1000, &issued, &error), CM2_OK, &error);
	stepped = read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_SERIAL_BUNDLES, 0, 0);
	TEST_CHECK(context, skipping ? stepped <= 5 : stepped == 1001,
	    "with section 1 halted after a STORE, %llu bundles stepped with "
	    "idle skipping %s", (unsigned long long)stepped, skipping ? "on" :
	    "off");
	TEST_CHECK(context, read_pipeline(&machine, 0,
	    CM2_ARRAY_PIPELINE_CLOCKED, CM2_ARRAY_PIPELINE_CLOCKED_ENTRY) ==
	    1000 && read_pipeline(&machine, 1, CM2_ARRAY_PIPELINE_CLOCKED,
	    CM2_ARRAY_PIPELINE_CLOCKED_ENTRY) == 1, "the counts of clocked "
	    "bundles are not 1000 and 1");
	machine_close(&machine);
}

/*
 * A repeat of an idle bundle leaves the array in the same place with
 * array-idle-skip on or off: the copies are executed when it returns, and
 * its run state is the executed one. After a LOADA of reserved flag 4,
 * which stops in cycle 0, the repeat reports the stop and nothing stays
 * issued; after a STORE, which keeps the array from being quiescent, all
 * eleven bundles have executed. The case runs under every fast-path set,
 * so each answer is checked on both paths. A repeat of an active bundle
 * takes one path whatever the fast paths and leaves its copies queued.
 */
static void
test_repeat_paths_agree(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint16_t	 instr;
		uint8_t		 op;
		cm2_array_run_t	 run;
		uint64_t	 end;
	} cases[] = {
		{ "a stop in cycle 0", 4, ARRAY_OP_LOADA, CM2_ARRAY_STOPPED,
		    0 },
		{ "a STORE", 0x0007, ARRAY_OP_STORE, CM2_ARRAY_RUNNING, 11 },
	};
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0, 1, 0);
	cm2_array_issued_t issued;
	cm2_array_view_t view;
	machine_t machine;
	cm2_error_t error;

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		cm2_bundle_t first = bundle_of(cases[i].op, cases[i].instr, 0,
		    0);

		if (!machine_open(context, &machine, 32, 64, 1))
			return;
		(void)issue(&machine, &first, &error);
		TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array,
		    &nop, 1, 10, &issued, &error), CM2_OK, &error);
		TEST_CHECK(context, issued.run == cases[i].run &&
		    machine.array->next_issue == cases[i].end &&
		    machine.array->next_execute == cases[i].end, "after %s, "
		    "the repeat returned run %d, issued to %llu and executed "
		    "to %llu", cases[i].what, (int)issued.run,
		    (unsigned long long)machine.array->next_issue,
		    (unsigned long long)machine.array->next_execute);
		machine_close(&machine);
	}

	/*
	 * A repeat of an active bundle issues its copies as issue does, so
	 * a cycle inside the repeat can still be observed.
	 */
	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, &loada, 1,
	    10, &issued, &error), CM2_OK, &error);
	TEST_CHECK(context, issued.run == CM2_ARRAY_RUNNING &&
	    machine.array->next_issue == 10, "the active repeat returned run "
	    "%d and issued to %llu", (int)issued.run,
	    (unsigned long long)machine.array->next_issue);
	TEST_CHECK(context, cm2_array_observe(machine.array, 5, &view,
	    &error) == CM2_OK && view.cycle == 5, "cycle 5 inside the active "
	    "repeat cannot be observed (%s)", error.message);
	machine_close(&machine);
}

/*
 * Issue reports a bundle idle exactly when its decoded cycle is: a NOP
 * whatever its INSTR bits and MADDR, but not a NOP that enables writes or
 * drives the cube controls, which declare loads and a part's use, nor any
 * other opcode. A bundle a stopped array discards is not idle. A repeat
 * reports its period idle only when every bundle of it is.
 */
static void
test_issued_idle(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint8_t		 op;
		uint16_t	 instr;
		uint32_t	 maddr;
		uint8_t		 we;
		uint8_t		 cube_cntl;
		bool		 idle;
	} cases[] = {
		{ "a NOP", ARRAY_OP_NOP, 0, 0, 0, 0, true },
		{ "a NOP with INSTR bits and MADDR", ARRAY_OP_NOP, 0xabcd, 99,
		    0, 0, true },
		{ "a NOP enabling writes", ARRAY_OP_NOP, 0, 0, 1, 0, false },
		{ "a NOP with a cube control", ARRAY_OP_NOP, 0, 0, 0, 2,
		    false },
		{ "a LOADA", ARRAY_OP_LOADA, 0, 0, 0, 0, false },
		{ "a READ", ARRAY_OP_READ, 0, 0, 0, 0, false },
	};
	cm2_bundle_t stop = bundle_of(ARRAY_OP_NOP, 0, 0, 3);
	cm2_bundle_t period[2];
	cm2_array_issued_t issued;
	machine_t machine;
	cm2_error_t error;

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		cm2_bundle_t bundle = bundle_of(cases[i].op, cases[i].instr,
		    cases[i].maddr, cases[i].we);

		bundle.section[0].fields.cube_cntl = cases[i].cube_cntl;
		TEST_CHECK_STATUS(context, cm2_array_issue(machine.array,
		    &bundle, &issued, &error), CM2_OK, &error);
		TEST_CHECK(context, issued.idle == cases[i].idle, "%s is "
		    "reported %s", cases[i].what, issued.idle ? "idle" :
		    "active");
	}
	machine_close(&machine);

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	period[0] = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	period[1] = bundle_of(ARRAY_OP_NOP, 0x1234, 7, 0);
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, period, 2,
	    3, &issued, &error), CM2_OK, &error);
	TEST_CHECK(context, issued.idle, "a period of NOPs is not idle");
	period[1] = bundle_of(ARRAY_OP_LOADA, 0, 7, 0);
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, period, 2,
	    3, &issued, &error), CM2_OK, &error);
	TEST_CHECK(context, !issued.idle, "a period with a LOADA is idle");
	(void)issue(&machine, &stop, &error);
	(void)read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CYCLE, 0, 0);
	TEST_CHECK_STATUS(context, cm2_array_issue(machine.array, &period[0],
	    &issued, &error), CM2_OK, &error);
	TEST_CHECK(context, issued.run == CM2_ARRAY_STOPPED && !issued.idle,
	    "a discarded NOP is reported %s, run %d", issued.idle ? "idle" :
	    "active", (int)issued.run);
	period[1] = period[0];
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, period, 2,
	    3, &issued, &error), CM2_OK, &error);
	TEST_CHECK(context, issued.run == CM2_ARRAY_STOPPED && !issued.idle,
	    "a discarded period of NOPs is reported %s, run %d",
	    issued.idle ? "idle" : "active", (int)issued.run);
	machine_close(&machine);
}

/*
 * A repeat of a period gives what issuing its bundles one by one gives:
 * the same canonical state, cycle count and inference record, for idle
 * periods, from power-up and after a STORE that keeps the array from
 * being quiescent, for active periods and for periods that mix the two.
 * The case runs under every fast-path set, so the idle shortcut is
 * checked against stepping.
 */
static void
test_repeat_period_equals_issue(test_context_t *context)
{
	enum { COPIES = 5, PERIOD_MAX = 3 };
	static const struct {
		const char	*what;
		bool		 after_store;
		uint32_t	 period;
		struct {
			uint8_t		op;
			uint16_t	instr;
			uint32_t	maddr;
			uint8_t		we;
		} bundles[PERIOD_MAX];
	} cases[] = {
		{ "idle", false, 3, { { ARRAY_OP_NOP, 0, 0, 0 },
		    { ARRAY_OP_NOP, 0x1234, 77, 0 },
		    { ARRAY_OP_NOP, 0xffff, 5, 0 } } },
		{ "idle after a STORE", true, 2, { { ARRAY_OP_NOP, 0, 0, 0 },
		    { ARRAY_OP_NOP, 0x00f0, 9, 0 } } },
		{ "active", false, 3, { { ARRAY_OP_LOADB, 0x0960, 4, 0 },
		    { ARRAY_OP_LOADA, 0x0e80, 5, 0 },
		    { ARRAY_OP_STORE, 0x0000, 5, 1 } } },
		{ "mixed", true, 2, { { ARRAY_OP_NOP, 0, 0, 0 },
		    { ARRAY_OP_LOADI, 0x8001, 6, 0 } } },
	};
	cm2_bundle_t store = bundle_of(ARRAY_OP_STORE, 0x0007, 2, 1);
	cm2_array_issued_t issued;
	cm2_error_t error;

	for (size_t c = 0; c < CM2_NITEMS(cases); c++) {
		static state_list_t lists[2];
		cm2_bundle_t period[PERIOD_MAX];
		machine_t machines[2];
		uint64_t cycles[2];

		for (uint32_t b = 0; b < cases[c].period; b++)
			period[b] = bundle_of(cases[c].bundles[b].op,
			    cases[c].bundles[b].instr,
			    cases[c].bundles[b].maddr,
			    cases[c].bundles[b].we);
		for (int m = 0; m < 2; m++) {
			if (!machine_open(context, &machines[m], 32, 64, 1))
				return;
			(void)restore_element(&machines[m],
			    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, 0, 5,
			    0x0f0f);
			if (cases[c].after_store)
				(void)issue(&machines[m], &store, &error);
			if (m == 0)
				TEST_CHECK_STATUS(context, cm2_array_repeat(
				    machines[m].array, period,
				    cases[c].period, COPIES, &issued, &error),
				    CM2_OK, &error);
			for (int copy = 0; m == 1 && copy < COPIES; copy++) {
				for (uint32_t b = 0; b < cases[c].period; b++)
					TEST_CHECK_STATUS(context,
					    issue(&machines[m], &period[b],
					    &error), CM2_OK, &error);
			}
			cycles[m] = read_element(&machines[m],
			    CM2_ARRAY_ITEM_COUNTER, CM2_ARRAY_COUNTER_CYCLE, 0,
			    0);
			bzero(&lists[m], sizeof(lists[m]));
			array_canonical_state(machines[m].array, collect,
			    &lists[m], ARRAY_STATE_CHANGED_ONLY);
		}
		TEST_CHECK(context, cycles[0] == cycles[1] &&
		    state_lists_equal(&lists[0], &lists[1]) &&
		    record_digest(&machines[0]) ==
		    record_digest(&machines[1]),
		    "%s period: the repeat differs from issuing (cycles %llu "
		    "and %llu)", cases[c].what, (unsigned long long)cycles[0],
		    (unsigned long long)cycles[1]);
		machine_close(&machines[0]);
		machine_close(&machines[1]);
	}
}

/*
 * The idle shortcut takes a period whole: on a quiescent array the next
 * copy steps and the cycle count advances past the rest, 2^40 copies of
 * three bundles in constant time, which stepping could not do. After a
 * STORE the array is quiescent only from the third copy of a period of
 * two, three bundles later, so seven bundles step. With array-idle-skip
 * off every copy steps.
 */
static void
test_repeat_period_skip(test_context_t *context)
{
	bool skipping = cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_ARRAY_IDLE_SKIP);
	cm2_bundle_t store = bundle_of(ARRAY_OP_STORE, 0x0007, 0, 0);
	cm2_bundle_t period[3];
	cm2_array_issued_t issued;
	machine_t machine;
	cm2_error_t error;
	uint64_t copies, stepped, cycle;

	period[0] = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	period[1] = bundle_of(ARRAY_OP_NOP, 0x1234, 7, 0);
	period[2] = bundle_of(ARRAY_OP_NOP, 0, 63, 0);

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	copies = skipping ? UINT64_C(1) << 40 : 1000;
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, period, 3,
	    copies, &issued, &error), CM2_OK, &error);
	cycle = read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CYCLE, 0, 0);
	stepped = read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_SERIAL_BUNDLES, 0, 0);
	TEST_CHECK(context, cycle == 3 * copies && stepped == (skipping ? 3 :
	    3 * copies), "%llu copies of three NOPs reached cycle %llu "
	    "with %llu bundles stepped", (unsigned long long)copies,
	    (unsigned long long)cycle, (unsigned long long)stepped);
	machine_close(&machine);

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	(void)issue(&machine, &store, &error);
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, period, 2,
	    1000, &issued, &error), CM2_OK, &error);
	cycle = read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CYCLE, 0, 0);
	stepped = read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_SERIAL_BUNDLES, 0, 0);
	TEST_CHECK(context, cycle == 2001 && stepped == (skipping ? 7 : 2001),
	    "after a STORE, the repeat reached cycle %llu with %llu bundles "
	    "stepped", (unsigned long long)cycle,
	    (unsigned long long)stepped);
	machine_close(&machine);
}

/*
 * A repeat's marks combine those of every bundle it issues: may_stop and
 * may_raise_error if any bundle may, idle only if every bundle is. The
 * oracle is cm2_array_issue() on a second machine, the period's bundles
 * issued once each and their marks combined here. In each period one
 * bundle alone supplies the mark, first or last, so a reduction that kept
 * only the first or the last bundle's marks fails one of the pair. A NOP
 * with the reserved write-enable code may stop; a LOADA of a row whose
 * check bits deviate may raise an error.
 */
static void
test_repeat_period_marks(test_context_t *context)
{
	static const struct {
		const char	*what;
		bool		 deviating_row;	/* row 4's check bits */
		bool		 marked_first;	/* the marked bundle first */
		bool		 marks_stop;	/* else marks an error */
	} cases[] = {
		{ "a stop first", false, true, true },
		{ "a stop last", false, false, true },
		{ "an error first", true, true, false },
		{ "an error last", true, false, false },
	};
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_bundle_t stops = bundle_of(ARRAY_OP_NOP, 0, 0, 3);
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0, 4, 0);
	cm2_error_t error;

	for (size_t c = 0; c < CM2_NITEMS(cases); c++) {
		cm2_bundle_t marked = cases[c].marks_stop ? stops : loada;
		cm2_bundle_t period[2];
		cm2_array_issued_t repeated, single, oracle = {
			.may_stop = false, .may_raise_error = false,
			.idle = true,
		};
		machine_t machines[2];

		period[0] = cases[c].marked_first ? marked : nop;
		period[1] = cases[c].marked_first ? nop : marked;
		for (int m = 0; m < 2; m++) {
			if (!machine_open(context, &machines[m], 32, 64, 1))
				return;
			if (cases[c].deviating_row)
				(void)restore_element(&machines[m],
				    CM2_ARRAY_ITEM_MEMORY,
				    CM2_ARRAY_MEMORY_CHECK, 1, 4, 0x01);
		}
		TEST_CHECK_STATUS(context, cm2_array_repeat(machines[0].array,
		    period, 2, 3, &repeated, &error), CM2_OK, &error);
		for (int b = 0; b < 2; b++) {
			TEST_CHECK_STATUS(context, cm2_array_issue(
			    machines[1].array, &period[b], &single, &error),
			    CM2_OK, &error);
			oracle.may_stop = oracle.may_stop || single.may_stop;
			oracle.may_raise_error = oracle.may_raise_error ||
			    single.may_raise_error;
			oracle.idle = oracle.idle && single.idle;
		}
		TEST_CHECK(context, cases[c].marks_stop ? oracle.may_stop :
		    oracle.may_raise_error, "%s: the oracle lacks the mark",
		    cases[c].what);
		TEST_CHECK(context, repeated.may_stop == oracle.may_stop &&
		    repeated.may_raise_error == oracle.may_raise_error &&
		    repeated.idle == oracle.idle, "%s: the repeat marks stop %d "
		    "error %d idle %d; issuing marks %d %d %d", cases[c].what,
		    repeated.may_stop, repeated.may_raise_error, repeated.idle,
		    oracle.may_stop, oracle.may_raise_error, oracle.idle);
		machine_close(&machines[0]);
		machine_close(&machines[1]);
	}
}

/*
 * A repeat refuses, issuing nothing, a period of 0 or of more than
 * CM2_ARRAY_PERIOD_MAX bundles, a period with a record wider than its
 * fields, and a count of periods that would end at 2^63; one that ends at
 * 2^63 - 1 is taken.
 */
static void
test_repeat_period_refusals(test_context_t *context)
{
	cm2_bundle_t period[CM2_ARRAY_PERIOD_MAX + 1];
	cm2_array_issued_t issued;
	machine_t machine;
	cm2_error_t error;
	uint64_t cycle;

	for (uint32_t b = 0; b <= CM2_ARRAY_PERIOD_MAX; b++)
		period[b] = bundle_of(ARRAY_OP_NOP, 0, b, 0);
	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, period, 0,
	    1, &issued, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, period,
	    CM2_ARRAY_PERIOD_MAX + 1, 1, &issued, &error), CM2_ERR_INVALID,
	    &error);
	period[2].section[0].fields.cm_op = 8;
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, period, 3,
	    1, &issued, &error), CM2_ERR_INVALID, &error);
	period[2].section[0].fields.cm_op = ARRAY_OP_NOP;
	TEST_CHECK(context, machine.array->next_issue == 0, "a refused "
	    "repeat issued to cycle %llu",
	    (unsigned long long)machine.array->next_issue);

	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, period,
	    CM2_ARRAY_PERIOD_MAX, 2, &issued, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, restore_element(&machine,
	    CM2_ARRAY_ITEM_COUNTER, CM2_ARRAY_COUNTER_CYCLE, 0, 0,
	    CM2_ARRAY_CYCLE_LIMIT - 1 - 8 - 3), CM2_OK, NULL);
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, period, 4,
	    3, &issued, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, period, 4,
	    2, &issued, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, period, 3,
	    1, &issued, &error), CM2_OK, &error);
	cycle = read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CYCLE, 0, 0);
	TEST_CHECK(context, cycle == CM2_ARRAY_CYCLE_LIMIT - 1,
	    "the repeats ended at cycle 0x%llx", (unsigned long long)cycle);
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, period, 1,
	    1, &issued, &error), CM2_ERR_INVALID, &error);
	machine_close(&machine);
}

static void	expect_state(FILE *stream, const cm2_array_t *array);

/*
 * The copies of a period the shortcut skipped reach a trace as one
 * repeat statement with the period's bundle lines, after the copy that
 * stepped, and the trace replays to the same state.
 */
static void
test_trace_period_replays(test_context_t *context)
{
	bool skipping = cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_ARRAY_IDLE_SKIP);
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0, 1, 0);
	cm2_bundle_t period[2];
	cm2_array_text_trace_t trace;
	cm2_array_trace_sink_t sink;
	cm2_array_issued_t issued;
	machine_t machine;
	cm2_error_t error;
	char *text = NULL;
	size_t size = 0;
	FILE *stream;

	period[0] = bundle_of(ARRAY_OP_NOP, 0, 1, 0);
	period[1] = bundle_of(ARRAY_OP_NOP, 0x0100, 2, 0);
	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	stream = open_memstream(&text, &size);
	if (!TEST_REQUIRE(context, stream != NULL, "no memory stream")) {
		machine_close(&machine);
		return;
	}
	cm2_array_text_trace(&trace, stream, false, 0, &sink);
	(void)cm2_array_trace_attach(machine.array, &sink, &error);
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, period, 2,
	    100, &issued, &error), CM2_OK, &error);
	(void)issue(&machine, &loada, &error);
	(void)read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CYCLE, 0, 0);
	TEST_CHECK_STATUS(context, cm2_array_trace_detach(machine.array,
	    &error), CM2_OK, &error);
	expect_state(stream, machine.array);
	(void)fclose(stream);
	if (!TEST_REQUIRE(context, text != NULL, "no trace")) {
		machine_close(&machine);
		return;
	}
	if (skipping)
		TEST_CHECK(context, strstr(text, "\nrepeat 99 period=2\t# "
		    "cycles 2 to 199\nnop addr=0x1\n") != NULL, "no repeat of "
		    "the skipped copies:\n%s", text);
	replay_trace(context, text, size);
	free(text);
	machine_close(&machine);
}

/* Run a trace text as a program; it must meet every expectation. */
static void
replay_trace(test_context_t *context, const char *text, size_t size)
{
	cm2_testprog_options_t options;
	cm2_testprog_result_t result;
	cm2_testprog_t *program;
	uint32_t error_line;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, cm2_testprog_parse(text, size,
	    &program, &error_line, &error), CM2_OK, &error)) {
		test_fail(context, __FILE__, __LINE__, "the trace:\n%s", text);
		return;
	}
	bzero(&options, sizeof(options));
	options.fastpaths = context->fastpaths;
	options.report = count_failure;
	options.report_self = context;
	TEST_CHECK_STATUS(context, cm2_testprog_run(program, &options,
	    &result, &error), CM2_OK, &error);
	TEST_CHECK(context, result.failures == 0, "the trace failed in "
	    "replay:\n%s", text);
	cm2_testprog_free(program);
}

/* The state a traced run ended in, appended to its trace as expectations. */
static void
expect_state(FILE *stream, const cm2_array_t *array)
{
	expect_writer_t writer = { .stream = stream, .array = array };

	array_canonical_state(array, write_expect, &writer,
	    ARRAY_STATE_CHANGED_ONLY);
}

/*
 * Traces of the runs a trace must replay: one that stops in a bundle,
 * whose stopping bundle precedes its expect stop; one that repeats an
 * idle bundle, whatever repeat skipped; and one that stops in strict mode
 * at a sample, which the trace records as the expect sense that takes it.
 * That sample reads the global lines two NOPs after power-up, which rests
 * on inference global-line-timing; the NOPs themselves rest on nothing.
 */
static void
test_trace_replays(test_context_t *context)
{
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0, 1, 0);
	cm2_bundle_t reserved = bundle_of(ARRAY_OP_LOADA,
	    instr_put(0, INSTR_LOADA_FLAGR, 4), 0, 0);
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_array_text_trace_t trace;
	cm2_array_trace_sink_t sink;
	cm2_array_issued_t issued;
	machine_t machine;
	cm2_error_t error;
	char *text;
	size_t size;
	FILE *stream;

	for (int run = 0; run < 3; run++) {
		const char *stop_line;

		if (!machine_init(context, &machine, 32, 64, 1))
			return;
		machine.params.strict = run == 2;
		if (!machine_create(context, &machine))
			return;
		text = NULL;
		size = 0;
		stream = open_memstream(&text, &size);
		if (!TEST_REQUIRE(context, stream != NULL,
		    "no memory stream")) {
			machine_close(&machine);
			return;
		}
		cm2_array_text_trace(&trace, stream, false, 0, &sink);
		(void)cm2_array_trace_attach(machine.array, &sink, &error);
		switch (run) {
		case 0:
			(void)issue(&machine, &loada, &error);
			(void)issue(&machine, &reserved, &error);
			(void)issue(&machine, &nop, &error);
			break;
		case 1:
			(void)cm2_array_repeat(machine.array, &nop, 1, 5,
			    &issued, &error);
			(void)issue(&machine, &loada, &error);
			break;
		default:
			(void)issue(&machine, &nop, &error);
			(void)issue(&machine, &nop, &error);
			(void)sample(&machine, CM2_ARRAY_OUTPUT_GLOBAL, 0);
			break;
		}
		(void)read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
		    CM2_ARRAY_COUNTER_CYCLE, 0, 0);
		TEST_CHECK_STATUS(context, cm2_array_trace_detach(machine.array,
		    &error), CM2_OK, &error);
		if (run == 1)
			expect_state(stream, machine.array);
		(void)fclose(stream);
		if (!TEST_REQUIRE(context, text != NULL, "no trace")) {
			machine_close(&machine);
			return;
		}
		stop_line = strstr(text, "\nexpect stop ");
		if (run == 0)
			TEST_CHECK(context, stop_line != NULL &&
			    strstr(text, "\nloada flagr=flag4") != NULL &&
			    strstr(text, "\nloada flagr=flag4") < stop_line,
			    "the stopping bundle does not precede expect "
			    "stop:\n%s", text);
		if (run == 2) {
			const char *sense_line = strstr(text,
			    "\nexpect sense section=0 ");

			TEST_CHECK(context, stop_line != NULL &&
			    sense_line != NULL && sense_line < stop_line &&
			    strstr(text, " stops\n") == NULL, "the stop at "
			    "the sample is not traced as its expect sense, "
			    "then expect stop:\n%s", text);
		}
		replay_trace(context, text, size);
		free(text);
		machine_close(&machine);
	}
}

/*
 * A fresh machine of two sections, every written bit set, Error-Enable
 * set on chip 0 of each section, runs a stream run ahead (every bundle
 * issued before any executes) or in lockstep (a drain after each
 * bundle). For a distance d of 1 or more the stream is the illegal
 * register write at row 0, clocking both sections, then d - 1 NOPs clocking
 * section 0 alone, so that the write is section 0's bundle M-d and
 * section 1's bundle M-1; for distance 0 it is three NOPs clocking both.
 */
static bool
run_halt_stream(test_context_t *context, machine_t *machine, int distance,
    bool strict, bool lockstep)
{
	uint16_t illegal_write = instr_put(instr_put(instr_put(0,
	    INSTR_RUG_RW, 0), INSTR_RUG_AC, 1), INSTR_RUG_REG, RUG_REG_ILLEGAL);
	cm2_bundle_t write = bundle_of(ARRAY_OP_RUG, illegal_write, 0, 0);
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_array_view_t view;
	cm2_error_t error;
	int nops;

	if (!machine_init(context, machine, 2048, 64, 2))
		return (false);
	machine->params.strict = strict;
	if (!machine_create(context, machine))
		return (false);
	for (int w = 0; w < CM2_ARRAY_WRITTEN_COUNT; w++)
		mark_written(machine, (cm2_array_written_t)w, 0);
	for (uint32_t chip = 0; chip < 2048 / 16; chip += 2048 / 16 / 2)
		(void)restore_element(machine, CM2_ARRAY_ITEM_CHIP,
		    CM2_ARRAY_CHIP_ERROR_ENABLE, chip, 0, 1);
	clock_all(machine, &write);
	if (distance == 0) {
		clock_all(machine, &nop);
		nops = 3;
	} else {
		(void)issue(machine, &write, &error);
		if (lockstep)
			(void)cm2_array_observe(machine->array, CM2_ARRAY_NOW,
			    &view, NULL);
		nops = distance - 1;
	}
	for (int b = 0; b < nops; b++) {
		(void)issue(machine, &nop, &error);
		if (lockstep)
			(void)cm2_array_observe(machine->array, CM2_ARRAY_NOW,
			    &view, NULL);
	}
	return (true);
}

/*
 * The halt sample: bit h when one of the section's last three clocked
 * bundles asserted CM ERR of half h. With the write at section 0's bundle
 * M-1, M-2 or M-3 it reads 1, records halted-section-unclocked and not
 * error-sense-path; with no write, or the write at M-4, it reads 0 and
 * records nothing. Section 1, which the NOPs do not clock, holds the
 * write's line pending at its M-1. Run ahead and lockstep give the same
 * samples and the same record. In strict mode the nonzero halt sample
 * stops the array at the sample's cycle, naming the inference, and one
 * reading 0 does not stop it.
 */
static void
test_halt_sample(test_context_t *context)
{
	for (int distance = 0; distance <= 4; distance++) {
		cm2_inference_record_t records[2];
		uint16_t expected = distance >= 1 && distance <= 3;

		for (int lockstep = 0; lockstep < 2; lockstep++) {
			cm2_inference_record_t before;
			machine_t machine;
			uint16_t halt;

			if (!run_halt_stream(context, &machine, distance,
			    false, lockstep != 0)) {
				machine_close(&machine);
				return;
			}
			(void)read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
			    CM2_ARRAY_COUNTER_CYCLE, 0, 0);
			before = record_of(&machine);
			halt = sample(&machine, CM2_ARRAY_OUTPUT_HALT, 0);
			TEST_CHECK(context, halt == expected, "distance %d, "
			    "lockstep %d: section 0's halt sample reads 0x%x",
			    distance, lockstep, halt);
			if (expected != 0)
				TEST_CHECK(context, recorded(&machine,
				    CM2_INFERENCE_HALTED_SECTION_UNCLOCKED) &&
				    !recorded(&machine,
				    CM2_INFERENCE_ERROR_SENSE_PATH),
				    "distance %d, lockstep %d: the halt sample "
				    "did not record halted-section-unclocked "
				    "alone", distance, lockstep);
			else
				TEST_CHECK(context, record_unchanged(&machine,
				    &before),
				    "distance %d, lockstep %d: a halt sample "
				    "reading 0 recorded", distance, lockstep);
			halt = sample(&machine, CM2_ARRAY_OUTPUT_HALT, 1);
			TEST_CHECK(context, halt == (distance >= 1),
			    "distance %d, lockstep %d: section 1's halt "
			    "sample reads 0x%x", distance, lockstep, halt);
			records[lockstep] = record_of(&machine);
			machine_close(&machine);
		}
		TEST_CHECK(context, memcmp(&records[0], &records[1],
		    sizeof(records[0])) == 0, "distance %d: run ahead and "
		    "lockstep record differently", distance);
	}

	for (int distance = 0; distance <= 1; distance++) {
		for (int lockstep = 0; lockstep < 2; lockstep++) {
			cm2_array_stop_info_t stop;
			cm2_array_view_t view;
			machine_t machine;
			cm2_error_t error;
			uint16_t halt;

			if (!run_halt_stream(context, &machine, distance, true,
			    lockstep != 0)) {
				machine_close(&machine);
				return;
			}
			halt = sample(&machine, CM2_ARRAY_OUTPUT_HALT, 0);
			(void)cm2_array_observe(machine.array, CM2_ARRAY_NOW,
			    &view, NULL);
			if (distance == 0)
				TEST_CHECK(context, halt == 0 &&
				    cm2_array_run_state(machine.array) ==
				    CM2_ARRAY_RUNNING, "strict, lockstep %d: "
				    "a halt sample reading 0x%x stopped",
				    lockstep, halt);
			else if (TEST_REQUIRE_STATUS(context,
			    cm2_array_read_stop(&view, &stop, &error), CM2_OK,
			    &error))
				TEST_CHECK(context, halt == 1 &&
				    strcmp(stop.reason, "strict-inference") ==
				    0 && stop.inference ==
				    CM2_INFERENCE_HALTED_SECTION_UNCLOCKED &&
				    stop.cycle == 1 && !recorded(&machine,
				    CM2_INFERENCE_HALTED_SECTION_UNCLOCKED),
				    "strict, lockstep %d: the halt sample read "
				    "0x%x and stopped with %s, inference %d, "
				    "at %llu", lockstep, halt, stop.reason,
				    (int)stop.inference,
				    (unsigned long long)stop.cycle);
			machine_close(&machine);
		}
	}
}

/*
 * Later samples of the observe whose first sample stopped the array
 * (cm2_array_sample): in strict mode section 0's nonzero halt sample stops
 * the array; through the same view, section 1's halt sample still returns
 * its value, 1, and section 0's read-data sample still succeeds. Neither
 * records anything or replaces the first stop, although the read-data
 * sample rests on read-data-timing, which precedes the stop's
 * halted-section-unclocked in the registry.
 */
static void
test_samples_after_sample_stop(test_context_t *context)
{
	cm2_array_stop_info_t first, after;
	cm2_inference_record_t before;
	uint16_t halt = 0, halt_1 = 0, read_data = 0;
	cm2_array_view_t view;
	machine_t machine;
	cm2_error_t error;

	if (!run_halt_stream(context, &machine, 1, true, false)) {
		machine_close(&machine);
		return;
	}
	TEST_CHECK_STATUS(context, cm2_array_observe(machine.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_array_sample(machine.array, &view,
	    CM2_ARRAY_OUTPUT_HALT, 0, &halt, &error), CM2_OK, &error);
	if (!TEST_REQUIRE_STATUS(context, cm2_array_read_stop(&view, &first,
	    &error), CM2_OK, &error)) {
		machine_close(&machine);
		return;
	}
	TEST_CHECK(context, halt == 1 && first.inference ==
	    CM2_INFERENCE_HALTED_SECTION_UNCLOCKED, "the first sample read "
	    "0x%x and stopped with inference %d", halt, (int)first.inference);
	before = record_of(&machine);

	TEST_CHECK_STATUS(context, cm2_array_sample(machine.array, &view,
	    CM2_ARRAY_OUTPUT_HALT, 1, &halt_1, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_array_sample(machine.array, &view,
	    CM2_ARRAY_OUTPUT_READ_DATA, 0, &read_data, &error), CM2_OK,
	    &error);
	TEST_CHECK(context, halt_1 == 1, "section 1's halt sample read 0x%x "
	    "on the stopped array", halt_1);
	TEST_CHECK(context, record_unchanged(&machine, &before),
	    "a sample on the stopped array recorded");

	if (TEST_REQUIRE_STATUS(context, cm2_array_observe(machine.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error) &&
	    TEST_REQUIRE_STATUS(context, cm2_array_read_stop(&view, &after,
	    &error), CM2_OK, &error))
		TEST_CHECK(context, testrun_stops_equal(&first, &after) &&
		    cm2_array_run_state(machine.array) == CM2_ARRAY_STOPPED,
		    "the later samples changed the stop: %s, inference %d, at "
		    "cycle %llu", after.reason, (int)after.inference,
		    (unsigned long long)after.cycle);
	machine_close(&machine);
}

/* An output beyond the halt sample, or below the first, is refused. */
static void
test_sample_refusals(test_context_t *context)
{
	static const int outputs[] = { -1, (int)CM2_ARRAY_OUTPUT_HALT + 1 };
	cm2_array_view_t view;
	machine_t machine;
	cm2_error_t error;
	uint16_t value;

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	(void)cm2_array_observe(machine.array, CM2_ARRAY_NOW, &view, NULL);
	for (size_t i = 0; i < CM2_NITEMS(outputs); i++)
		TEST_CHECK_STATUS(context, cm2_array_sample(machine.array,
		    &view, (cm2_array_output_t)outputs[i], 0, &value, &error),
		    CM2_ERR_INVALID, &error);
	machine_close(&machine);
}

/*
 * cm2_array_read() is inspection: reading a section's pipeline entries,
 * its read-data register and its count while chip 0's illegal register
 * write holds its error line asserted reaches no trace sink and records
 * nothing, so a sequencer may inspect the error lines without changing a
 * trace or the record. The sample taken afterwards sees the asserted line
 * and records error-sense-path, so the reads had something to record.
 */
static void
test_read_inspects(test_context_t *context)
{
	uint16_t illegal_write = instr_put(instr_put(instr_put(0,
	    INSTR_RUG_RW, 0), INSTR_RUG_AC, 1), INSTR_RUG_REG, RUG_REG_ILLEGAL);
	cm2_bundle_t write = bundle_of(ARRAY_OP_RUG, illegal_write, 2, 0);
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_inference_record_t before;
	cm2_array_text_trace_t trace;
	cm2_array_trace_sink_t sink;
	cm2_array_view_t view;
	machine_t machine;
	cm2_error_t error;
	char *text = NULL;
	size_t size = 0, traced;
	FILE *stream;

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	stream = open_memstream(&text, &size);
	if (!TEST_REQUIRE(context, stream != NULL, "no memory stream")) {
		machine_close(&machine);
		return;
	}
	cm2_array_text_trace(&trace, stream, false, 0, &sink);
	(void)cm2_array_trace_attach(machine.array, &sink, &error);
	for (int i = 0; i < 3; i++)
		(void)issue(&machine, &nop, &error);
	(void)restore_element(&machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_ERROR_ENABLE, 0, 0, 1);
	(void)issue(&machine, &write, &error);
	TEST_CHECK_STATUS(context, cm2_array_observe(machine.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error);
	(void)fflush(stream);
	traced = size;
	before = record_of(&machine);

	for (uint32_t entry = 0; entry <= CM2_ARRAY_PIPELINE_CLOCKED_ENTRY;
	    entry++) {
		cm2_array_item_t item = { .kind = CM2_ARRAY_ITEM_PIPELINE };
		uint64_t value;

		item.entry = entry;
		item.field = entry < CM2_ARRAY_PIPELINE_RDATA_ENTRY ?
		    CM2_ARRAY_PIPELINE_OUTPUTS :
		    entry == CM2_ARRAY_PIPELINE_RDATA_ENTRY ?
		    CM2_ARRAY_PIPELINE_RDATA : CM2_ARRAY_PIPELINE_CLOCKED;
		TEST_CHECK_STATUS(context, cm2_array_read(&view, &item,
		    &value, &error), CM2_OK, &error);
	}
	(void)fflush(stream);
	TEST_CHECK(context, size == traced, "the reads reached the trace:\n%s",
	    text + traced);
	TEST_CHECK(context, record_unchanged(&machine, &before),
	    "the reads changed the inference record");

	(void)sample(&machine, CM2_ARRAY_OUTPUT_ERROR, 0);
	TEST_CHECK(context, recorded(&machine, CM2_INFERENCE_ERROR_SENSE_PATH),
	    "the sample after the reads recorded nothing");
	TEST_CHECK_STATUS(context, cm2_array_trace_detach(machine.array,
	    &error), CM2_OK, &error);
	(void)fclose(stream);
	free(text);
	machine_close(&machine);
}

/*
 * The marked values a decoded cycle uses: MADDR where an action reads or
 * writes memory (the loads, READ, LOADI, ROUTE, which reads the buffer
 * word, the RUG write, which loads the other latch, and any write enable),
 * the odd flip-flop under WE-CNTL 2 and in a ROUTE, the ALU byte in every
 * opcode but NOP and READ; and the row only where MADDR is used, 0
 * otherwise.
 */
static void
test_cycle_uses(test_context_t *context)
{
	static const struct {
		uint8_t	op, we_cntl;
		uint8_t	uses;
	} cases[] = {
		{ ARRAY_OP_NOP, 0, 0 },
		{ ARRAY_OP_NOP, 2, CM2_PROVENANCE_MADDR | CM2_PROVENANCE_ODD },
		{ ARRAY_OP_LOADA, 0,
		    CM2_PROVENANCE_MADDR | CM2_PROVENANCE_ALU_BYTE },
		{ ARRAY_OP_LOADB, 0,
		    CM2_PROVENANCE_MADDR | CM2_PROVENANCE_ALU_BYTE },
		{ ARRAY_OP_STORE, 0, CM2_PROVENANCE_ALU_BYTE },
		{ ARRAY_OP_STORE, 1,
		    CM2_PROVENANCE_MADDR | CM2_PROVENANCE_ALU_BYTE },
		{ ARRAY_OP_STORE, 2, CM2_PROVENANCE_MADDR |
		    CM2_PROVENANCE_ODD | CM2_PROVENANCE_ALU_BYTE },
		{ ARRAY_OP_READ, 0, CM2_PROVENANCE_MADDR },
		{ ARRAY_OP_LOADI, 0,
		    CM2_PROVENANCE_MADDR | CM2_PROVENANCE_ALU_BYTE },
		{ ARRAY_OP_ROUTE, 0, CM2_PROVENANCE_MADDR |
		    CM2_PROVENANCE_ODD | CM2_PROVENANCE_ALU_BYTE },
		{ ARRAY_OP_RUG, 0,
		    CM2_PROVENANCE_MADDR | CM2_PROVENANCE_ALU_BYTE },
	};
	machine_t machine;

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		cm2_cycle_fields_t fields = {
			.cm_op = cases[i].op, .we_cntl = cases[i].we_cntl,
			.maddr = 45,
		};
		bool uses_maddr = (cases[i].uses & CM2_PROVENANCE_MADDR) != 0;
		bool aliased;
		uint32_t row = uses_maddr ? memory_row_index(
		    machine.params.memory_bits, fields.maddr, &aliased) : 0;
		array_stop_t stop;
		array_cycle_t cycle;

		array_decode(&machine.params, &fields, &cycle, &stop);
		TEST_CHECK(context, cycle.uses == cases[i].uses &&
		    array_cycle_row(&cycle) == row && (row != 0 || !uses_maddr),
		    "opcode %u, WE-CNTL %u: uses 0x%x, row %u; expected 0x%x, "
		    "row %u", cases[i].op, cases[i].we_cntl, cycle.uses,
		    array_cycle_row(&cycle), cases[i].uses, row);
	}
	machine_close(&machine);
}

/*
 * A bundle's clocked mask names one to all of the machine's sections:
 * issue refuses a mask of none, as a zeroed bundle's, or one naming a
 * section the machine lacks with CM2_ERR_INVALID, and repeat with
 * CM2_ERR_INTERNAL a period whose bundles clock different sections, each
 * issuing nothing and leaving the array running. A record outside the mask
 * is not read: one wider than its widths there is accepted, while a
 * clocked one is refused as not canonical.
 */
static void
test_clocked_refusals(test_context_t *context)
{
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_bundle_t period[2];
	cm2_array_issued_t issued;
	machine_t machine;
	cm2_error_t error;

	if (!machine_open(context, &machine, 2048, 64, 2))
		return;
	nop.clocked = 0;
	TEST_CHECK_STATUS(context, cm2_array_issue(machine.array, &nop,
	    &issued, &error), CM2_ERR_INVALID, &error);
	nop.clocked = 0x4;
	TEST_CHECK_STATUS(context, cm2_array_issue(machine.array, &nop,
	    &issued, &error), CM2_ERR_INVALID, &error);
	nop.clocked = 0x3;
	period[0] = nop;
	period[1] = nop;
	period[1].clocked = 0x1;
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, period, 2,
	    3, &issued, &error), CM2_ERR_INTERNAL, &error);
	period[1].clocked = 0;
	period[0].clocked = 0;
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, period, 2,
	    3, &issued, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK(context, read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CYCLE, 0, 0) == 0, "a refused bundle issued");

	nop.clocked = 0x1;
	nop.section[1].fields.cm_op = 0xff;
	TEST_CHECK_STATUS(context, cm2_array_issue(machine.array, &nop,
	    &issued, &error), CM2_OK, &error);
	nop.clocked = 0x3;
	TEST_CHECK_STATUS(context, cm2_array_issue(machine.array, &nop,
	    &issued, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK(context, read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CYCLE, 0, 0) == 1, "the cycle count is not 1");
	machine_close(&machine);
}

/*
 * Only the clocked sections step: in a machine of four sections, a STORE
 * that clocks section 0 alone writes memory there and nowhere else, and
 * each section's count of clocked bundles advances with its own bundles
 * only, by repeats too.
 */
static void
test_partial_clocking(test_context_t *context)
{
	static const uint64_t counts[4] = { 3 + 3, 1 + 3, 2, 1 };
	cm2_bundle_t store = bundle_of(ARRAY_OP_STORE, 0x0007, 9, 1);
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_array_issued_t issued;
	machine_t machine;
	cm2_error_t error;
	uint32_t chips_per_section;

	if (!machine_open(context, &machine, 4096, 64, 4))
		return;
	chips_per_section = 4096 / 16 / 4;
	for (uint32_t s = 0; s < 4; s++)
		(void)restore_element(&machine, CM2_ARRAY_ITEM_MEMORY,
		    CM2_ARRAY_MEMORY_DATA, s * chips_per_section, 9, 0x1234);
	store.clocked = 0x1;
	(void)issue(&machine, &store, &error);
	nop.clocked = 0x5;
	(void)issue(&machine, &nop, &error);
	nop.clocked = 0xf;
	(void)issue(&machine, &nop, &error);
	nop.clocked = 0x3;
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, &nop, 1, 3,
	    &issued, &error), CM2_OK, &error);

	TEST_CHECK(context, read_element(&machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_DATA, 0, 9) != 0x1234, "the clocked section's "
	    "STORE wrote nothing");
	for (uint32_t s = 1; s < 4; s++)
		TEST_CHECK(context, read_element(&machine,
		    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA,
		    s * chips_per_section, 9) == 0x1234, "unclocked section "
		    "%u's memory changed", s);
	for (uint32_t s = 0; s < 4; s++)
		TEST_CHECK(context, read_pipeline(&machine, s,
		    CM2_ARRAY_PIPELINE_CLOCKED,
		    CM2_ARRAY_PIPELINE_CLOCKED_ENTRY) == counts[s], "section "
		    "%u counts %llu clocked bundles, not %llu", s,
		    (unsigned long long)read_pipeline(&machine, s,
		    CM2_ARRAY_PIPELINE_CLOCKED,
		    CM2_ARRAY_PIPELINE_CLOCKED_ENTRY),
		    (unsigned long long)counts[s]);
	TEST_CHECK(context, read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CYCLE, 0, 0) == 6, "the cycle count is not 6");
	machine_close(&machine);
}

/*
 * The inference masks record when the array executes the bundle: a clocked
 * record's inferred and seq_marks bits record, an unclocked record's are
 * not read, and two sections whose records differ in their masks alone
 * share one decoded cycle and record their own masks each.
 */
static void
test_mask_recording(test_context_t *context)
{
	cm2_bundle_t marked = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	array_bundle_t *decoded;
	cm2_array_view_t view;
	machine_t machine;
	cm2_error_t error;

	if (!machine_open(context, &machine, 2048, 64, 2))
		return;
	marked.clocked = 0x1;
	marked.section[0].seq_marks = CM2_SEQ_MARKS_SEQ_START_AT_ZERO;
	marked.section[1].inferred = CM2_INFERRED_INSTR_ROUTE_ODD;
	(void)issue(&machine, &marked, &error);
	(void)cm2_array_observe(machine.array, CM2_ARRAY_NOW, &view, NULL);
	TEST_CHECK(context, recorded(&machine,
	    CM2_INFERENCE_SEQ_START_AT_ZERO) && !recorded(&machine,
	    CM2_INFERENCE_INSTR_ROUTE_ODD), "the clocked record's mark was "
	    "not recorded, or the unclocked one's was");

	clock_all(&machine, &marked);
	decoded = calloc(1, sizeof(*decoded) +
	    CM2_ARRAY_MAX_SECTIONS * sizeof(array_cycle_t));
	if (TEST_REQUIRE(context, decoded != NULL, "out of memory")) {
		array_decode_bundle(machine.array, &marked, 1, decoded);
		TEST_CHECK(context, decoded->ncycles == 1, "records differing "
		    "in their masks alone decode to %u cycles",
		    decoded->ncycles);
		free(decoded);
	}
	(void)issue(&machine, &marked, &error);
	(void)cm2_array_observe(machine.array, CM2_ARRAY_NOW, &view, NULL);
	TEST_CHECK(context, recorded(&machine, CM2_INFERENCE_INSTR_ROUTE_ODD),
	    "section 1's mark was not recorded");
	machine_close(&machine);
}

/*
 * Run a stream on a fresh machine of two sections, run ahead (every
 * bundle issued before any executes) or in lockstep (a drain after each
 * bundle), and give the stop's cycle and reason. False when the machine
 * cannot be made.
 */
static bool
run_marked_stream(test_context_t *context, machine_t *machine,
    const cm2_bundle_t *stream, size_t count, bool strict, bool lockstep,
    cm2_array_stop_info_t *stop)
{
	cm2_array_view_t view;
	cm2_error_t error;

	if (!machine_init(context, machine, 2048, 64, 2))
		return (false);
	machine->params.strict = strict;
	if (!machine_create(context, machine))
		return (false);
	for (int w = 0; w < CM2_ARRAY_WRITTEN_COUNT; w++)
		mark_written(machine, (cm2_array_written_t)w, 0);
	for (size_t b = 0; b < count; b++) {
		(void)issue(machine, &stream[b], &error);
		if (lockstep)
			(void)cm2_array_observe(machine->array, CM2_ARRAY_NOW,
			    &view, NULL);
	}
	stop->reason = "none";
	return (cm2_array_observe(machine->array, CM2_ARRAY_NOW, &view,
	    NULL) == CM2_OK && cm2_array_read_stop(&view, stop, NULL) ==
	    CM2_OK);
}

/*
 * The record does not depend on how far the sequencer runs ahead: a stream
 * whose bundle k stops, by a decode-time stop (a ROUTE, the router
 * unmodeled) or by a step's (a status write that tests pins), with marked
 * bundles before and after k, records the marks before k and none after,
 * run ahead and in lockstep alike; in strict mode, with the first marked
 * bundle at k + 1, the stop is bundle k's.
 */
static void
test_mask_run_ahead(test_context_t *context)
{
	uint16_t status_write = instr_put(instr_put(0, INSTR_RUG_AC, 1),
	    INSTR_RUG_REG, RUG_REG_STATUS);
	cm2_bundle_t before = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_bundle_t after = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_bundle_t streams[2][4];
	const size_t counts[2] = { 3, 4 }, stopping[2] = { 1, 2 };
	const char *const reasons[2] = { "part-unmodeled", "pin-test" };

	before.section[0].inferred = CM2_INFERRED_INSTR_ROUTE_ODD;
	before.section[1].seq_marks = CM2_SEQ_MARKS_SEQ_TRAP_MODEL;
	after.section[0].inferred = CM2_INFERRED_STATIC_FPARG_ABSENT;
	after.section[1].seq_marks = CM2_SEQ_MARKS_SEQ_BRANCH_TIMING;
	streams[0][0] = before;
	streams[0][1] = bundle_of(ARRAY_OP_ROUTE, 0, 0, 0);
	streams[0][2] = after;
	streams[1][0] = before;
	streams[1][1] = bundle_of(ARRAY_OP_LOADI, 0xffff, 0, 0);
	streams[1][2] = bundle_of(ARRAY_OP_RUG, status_write, 0, 0);
	streams[1][3] = after;
	for (int k = 0; k < 2; k++) {
		for (size_t b = 0; b < counts[k]; b++)
			streams[k][b].clocked = 0x3;
	}

	for (int k = 0; k < 2; k++) {
		for (int strict = 0; strict < 2; strict++) {
			for (int lockstep = 0; lockstep < 2; lockstep++) {
				cm2_bundle_t stream[4];
				cm2_array_stop_info_t stop;
				machine_t machine;

				bcopy(streams[k], stream, sizeof(stream));
				if (strict) {
					stream[0] = bundle_of(ARRAY_OP_NOP, 0,
					    0, 0);
					stream[0].clocked = 0x3;
				}
				if (!run_marked_stream(context, &machine,
				    stream, counts[k], strict != 0,
				    lockstep != 0, &stop)) {
					machine_close(&machine);
					continue;
				}
				TEST_CHECK(context, stop.cycle == stopping[k] &&
				    strcmp(stop.reason, reasons[k]) == 0,
				    "stream %d, strict %d, lockstep %d: stop "
				    "%s at %llu", k, strict, lockstep,
				    stop.reason,
				    (unsigned long long)stop.cycle);
				TEST_CHECK(context, recorded(&machine,
				    CM2_INFERENCE_INSTR_ROUTE_ODD) == !strict &&
				    recorded(&machine,
				    CM2_INFERENCE_SEQ_TRAP_MODEL) == !strict &&
				    !recorded(&machine,
				    CM2_INFERENCE_STATIC_FPARG_ABSENT) &&
				    !recorded(&machine,
				    CM2_INFERENCE_SEQ_BRANCH_TIMING),
				    "stream %d, strict %d, lockstep %d: the "
				    "record is not the marks before the stop",
				    k, strict, lockstep);
				machine_close(&machine);
			}
		}
	}
}

/* The source of COND restores only as one of its six values. */
static void
test_cond_source_restore(test_context_t *context)
{
	cm2_array_item_t item = { .kind = CM2_ARRAY_ITEM_SECTION };
	machine_t machine;
	cm2_error_t error;

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	item.field = CM2_ARRAY_SECTION_COND_SOURCE;
	for (uint64_t value = 0; value < 8; value++)
		TEST_CHECK_STATUS(context, cm2_array_restore(machine.array,
		    &item, value, &error), value <=
		    CM2_ARRAY_COND_LOADI_UNMATCHED_SAME_WORD ? CM2_OK :
		    CM2_ERR_INVALID, &error);
	machine_close(&machine);
}

/* Restores into another machine, counting the refusals. */
typedef struct restore_copy {
	machine_t	*machine;
	uint32_t	 refused;
} restore_copy_t;

static bool
restore_into(void *self, const cm2_array_item_t *item, uint64_t value)
{
	restore_copy_t *copy = self;

	if (cm2_array_restore(copy->machine->array, item, value, NULL) !=
	    CM2_OK)
		copy->refused++;
	return (true);
}

/*
 * A section is clocked at most once per bundle, so its count of clocked
 * bundles stays at or below the cycle count, and every state a run
 * reaches restores again. Restore refuses a count above the cycle count,
 * near the cycle limit too, and a cycle count below a section's count.
 * From counts near the limit, stepping, an active repeat and an idle
 * repeat (skipped where idle skipping is on) each end in a state whose
 * every element restores, in the canonical order, into a fresh machine
 * that then reads the same counts.
 */
static void
test_count_domain(test_context_t *context)
{
	const uint64_t start = CM2_ARRAY_CYCLE_LIMIT - 9;
	static const char *const paths[] = { "steps", "an active repeat",
	    "an idle repeat" };
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0, 0, 0);

	for (int path = 0; path < 3; path++) {
		cm2_array_item_t count = { .kind = CM2_ARRAY_ITEM_PIPELINE };
		machine_t machine, fresh;
		restore_copy_t copy = { .machine = &fresh, .refused = 0 };
		cm2_array_issued_t issued;
		cm2_error_t error;

		bzero(&error, sizeof(error));
		count.field = CM2_ARRAY_PIPELINE_CLOCKED;
		count.entry = CM2_ARRAY_PIPELINE_CLOCKED_ENTRY;
		if (!machine_open(context, &machine, 2048, 64, 2))
			return;
		clock_all(&machine, &nop);
		clock_all(&machine, &loada);
		(void)restore_element(&machine, CM2_ARRAY_ITEM_COUNTER,
		    CM2_ARRAY_COUNTER_CYCLE, 0, 0, start);
		TEST_CHECK_STATUS(context, cm2_array_restore(machine.array,
		    &count, start, &error), CM2_OK, &error);
		count.section = 1;
		TEST_CHECK_STATUS(context, cm2_array_restore(machine.array,
		    &count, CM2_ARRAY_CYCLE_LIMIT - 1, &error),
		    CM2_ERR_INVALID, &error);
		TEST_CHECK_STATUS(context, restore_element(&machine,
		    CM2_ARRAY_ITEM_COUNTER, CM2_ARRAY_COUNTER_CYCLE, 0, 0,
		    start - 1), CM2_ERR_INVALID, NULL);

		switch (path) {
		case 0:
			for (int b = 0; b < 4; b++)
				(void)issue(&machine, &nop, &error);
			break;
		case 1:
			TEST_CHECK_STATUS(context, cm2_array_repeat(
			    machine.array, &loada, 1, 4, &issued, &error),
			    CM2_OK, &error);
			break;
		default:
			TEST_CHECK_STATUS(context, cm2_array_repeat(
			    machine.array, &nop, 1, 4, &issued, &error),
			    CM2_OK, &error);
			break;
		}
		TEST_CHECK(context, read_element(&machine,
		    CM2_ARRAY_ITEM_COUNTER, CM2_ARRAY_COUNTER_CYCLE, 0, 0) ==
		    start + 4 && read_pipeline(&machine, 0,
		    CM2_ARRAY_PIPELINE_CLOCKED,
		    CM2_ARRAY_PIPELINE_CLOCKED_ENTRY) == start + 4 &&
		    read_pipeline(&machine, 1, CM2_ARRAY_PIPELINE_CLOCKED,
		    CM2_ARRAY_PIPELINE_CLOCKED_ENTRY) == 4, "after %s, the "
		    "counts are not start + 4, start + 4 and 4", paths[path]);

		if (machine_open(context, &fresh, 2048, 64, 2)) {
			array_canonical_state(machine.array, restore_into,
			    &copy, ARRAY_STATE_CHANGED_ONLY);
			TEST_CHECK(context, copy.refused == 0 &&
			    read_pipeline(&fresh, 0, CM2_ARRAY_PIPELINE_CLOCKED,
			    CM2_ARRAY_PIPELINE_CLOCKED_ENTRY) == start + 4,
			    "after %s, %u elements of the state did not "
			    "restore", paths[path], copy.refused);
			machine_close(&fresh);
		}
		machine_close(&machine);
	}
}

/*
 * A trace of bundles that clock some sections only, with marked records,
 * replays to the same state and record: the line of a bundle clocking
 * sections 1 and 2 writes clocked=6, the plain values of section 1, the
 * first clocked section, and section 2's differing value with its suffix;
 * an idle period of three bundles clocking sections 0 and 3 is written
 * with the mask on each line, as a repeat of the period where idle
 * skipping skips copies.
 */
static void
test_trace_partial_masks(test_context_t *context)
{
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0, 3, 0);
	bool skipping = cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_ARRAY_IDLE_SKIP);
	cm2_bundle_t period[3];
	cm2_array_text_trace_t trace;
	cm2_array_trace_sink_t sink;
	cm2_array_issued_t issued;
	expect_writer_t writer;
	machine_t machine;
	cm2_error_t error;
	char *text = NULL;
	size_t size = 0;
	FILE *stream;

	if (!machine_open(context, &machine, 4096, 64, 4))
		return;
	stream = open_memstream(&text, &size);
	if (!TEST_REQUIRE(context, stream != NULL, "no memory stream")) {
		machine_close(&machine);
		return;
	}
	cm2_array_text_trace(&trace, stream, false, 0, &sink);
	TEST_CHECK_STATUS(context, cm2_array_trace_attach(machine.array,
	    &sink, &error), CM2_OK, &error);
	loada.clocked = 0x6;
	cm2_bundle_set_one_group(&loada);
	loada.section[1].fields.instr = instr_put(0, INSTR_LOADA_ALUC, 0x11);
	loada.section[2].fields.instr = instr_put(0, INSTR_LOADA_ALUC, 0x22);
	loada.section[1].provenance = CM2_PROVENANCE_MADDR;
	loada.section[2].seq_marks = CM2_SEQ_MARKS_SEQ_START_AT_ZERO;
	(void)issue(&machine, &loada, &error);
	for (uint32_t b = 0; b < 3; b++) {
		period[b] = bundle_of(ARRAY_OP_NOP, 0, b + 1, 0);
		period[b].clocked = 0x9;
	}
	TEST_CHECK_STATUS(context, cm2_array_repeat(machine.array, period, 3,
	    50, &issued, &error), CM2_OK, &error);
	(void)read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CYCLE, 0, 0);
	TEST_CHECK_STATUS(context, cm2_array_trace_detach(machine.array,
	    &error), CM2_OK, &error);
	writer.stream = stream;
	writer.array = machine.array;
	array_canonical_state(machine.array, write_expect, &writer,
	    ARRAY_STATE_CHANGED_ONLY);
	(void)fprintf(stream, "expect inference maddr-same-word\n"
	    "expect inference seq-start-at-zero\n");
	(void)fclose(stream);
	if (!TEST_REQUIRE(context, text != NULL, "no trace")) {
		machine_close(&machine);
		return;
	}

	TEST_CHECK(context, strstr(text, "\nloada clocked=6 ") != NULL &&
	    strstr(text, " aluc=0x11 aluc.2=0x22 ") != NULL &&
	    strstr(text, " provenance-maddr=1 provenance-maddr.2=0 ") !=
	    NULL && strstr(text, " seq-marks-seq-start-at-zero.2=1") !=
	    NULL, "the partial bundle's line is not as expected:\n%s",
	    text);
	TEST_CHECK(context, strstr(text, "\nnop clocked=9 addr=0x3") != NULL &&
	    (!skipping || strstr(text, " period=3\t# cycles ") != NULL),
	    "the period is not written with its mask:\n%s", text);
	replay_trace(context, text, size);
	free(text);
	machine_close(&machine);
}

/*
 * A part counts as using the marked values of the fields bundle_fields.c
 * lists for its slot, and of memory when its declaration reads it: a test
 * part in SPRINT's or the router's slot, each listed as a reader of INSTR,
 * acting in a NOP records alu-byte-every-format, while the same part in
 * the matrix board's slot, which the list does not give INSTR, records
 * nothing; a part whose declaration reads memory records maddr-same-word
 * in a NOP; and a ROUTE under a test router records odd-before-change,
 * which the near misses, the same cycles without the marks, never record.
 */
static void
test_part_provenance(test_context_t *context)
{
	static const struct {
		cm2_array_part_t	slot;
		uint8_t			provenance;
		bool			reads_memory;
		cm2_inference_t		recorded;	/* NONE: nothing */
	} cases[] = {
		{ CM2_ARRAY_PART_SPRINT, CM2_PROVENANCE_ALU_BYTE, false,
		    CM2_INFERENCE_ALU_BYTE_EVERY_FORMAT },
		{ CM2_ARRAY_PART_SPRINT, 0, false, CM2_INFERENCE_NONE },
		{ CM2_ARRAY_PART_ROUTER, CM2_PROVENANCE_ALU_BYTE, false,
		    CM2_INFERENCE_ALU_BYTE_EVERY_FORMAT },
		{ CM2_ARRAY_PART_MATRIX_BOARD, CM2_PROVENANCE_ALU_BYTE, false,
		    CM2_INFERENCE_NONE },
		{ CM2_ARRAY_PART_ROUTER, CM2_PROVENANCE_MADDR, true,
		    CM2_INFERENCE_MADDR_SAME_WORD },
		{ CM2_ARRAY_PART_ROUTER, CM2_PROVENANCE_MADDR, false,
		    CM2_INFERENCE_NONE },
	};
	cm2_bundle_t route = bundle_of(ARRAY_OP_ROUTE, 0, 0, 0);
	test_part_t part, router;
	machine_t machine;
	cm2_error_t error;

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
		cm2_inference_t marked[] = {
			CM2_INFERENCE_ALU_BYTE_EVERY_FORMAT,
			CM2_INFERENCE_MADDR_SAME_WORD,
		};

		test_part_init(&part, cases[i].slot, ARRAY_OP_NOP);
		if (cases[i].reads_memory)
			part.action.reads =
			    ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_MEMORY);
		nop.section[0].provenance = cases[i].provenance;
		TEST_CHECK_STATUS(context, run_with_parts(context, &machine,
		    &part, NULL, &nop, &error), CM2_OK, &error);
		for (size_t m = 0; m < CM2_NITEMS(marked); m++)
			TEST_CHECK(context, recorded(&machine, marked[m]) ==
			    (marked[m] == cases[i].recorded), "case %zu: %s "
			    "%srecorded", i,
			    cm2_inference_info(marked[m])->name,
			    recorded(&machine, marked[m]) ? "" : "not ");
		machine_close(&machine);
	}

	test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_ROUTE);
	for (int mark = 0; mark < 2; mark++) {
		route.section[0].provenance = mark ? CM2_PROVENANCE_ODD : 0;
		if (open_written_with_router(context, &machine, &router,
		    false)) {
			TEST_CHECK_STATUS(context, issue(&machine, &route,
			    &error), CM2_OK, &error);
			TEST_CHECK(context, strcmp(stop_reason(&machine),
			    "none") == 0 && recorded(&machine,
			    CM2_INFERENCE_ODD_BEFORE_CHANGE) == (mark != 0),
			    "a ROUTE with provenance 0x%x: stop %s, "
			    "odd-before-change %srecorded",
			    route.section[0].provenance, stop_reason(&machine),
			    mark ? "not " : "");
		}
		machine_close(&machine);
	}
}

/*
 * A sink that counts what it receives, for tests that ask whether a
 * sink was called at all. Only the hooks counted here are installed.
 */
typedef struct counting_sink {
	uint32_t	bundles;
	uint32_t	inferences;
	uint32_t	stops;
} counting_sink_t;

static void
counting_begin(void *self CM2_UNUSED, const cm2_array_t *array CM2_UNUSED)
{
}

static void
counting_bundle(void *self, uint64_t cycle CM2_UNUSED,
    uint32_t sections CM2_UNUSED, const cm2_bundle_t *bundle CM2_UNUSED)
{
	counting_sink_t *counts = self;

	counts->bundles++;
}

static void
counting_inference(void *self, cm2_inference_t inference CM2_UNUSED,
    uint64_t cycle CM2_UNUSED)
{
	counting_sink_t *counts = self;

	counts->inferences++;
}

static void
counting_stop(void *self, const cm2_array_stop_info_t *stop CM2_UNUSED,
    uint32_t sections CM2_UNUSED, const cm2_bundle_t *bundle CM2_UNUSED)
{
	counting_sink_t *counts = self;

	counts->stops++;
}

/* Attach a counting sink to the machine's array, counts zeroed. */
static cm2_status_t
attach_counting(machine_t *machine, counting_sink_t *counts,
    cm2_error_t *error)
{
	cm2_array_trace_sink_t sink = {
		.self = counts,
		.begin = counting_begin,
		.bundle = counting_bundle,
		.inference = counting_inference,
		.stop = counting_stop,
	};

	bzero(counts, sizeof(*counts));
	return (cm2_array_trace_attach(machine->array, &sink, error));
}

static uint32_t
counted(const counting_sink_t *counts)
{
	return (counts->bundles + counts->inferences + counts->stops);
}

static void
read_record(void *argument)
{
	const machine_t *machine = argument;
	cm2_inference_record_t record;

	cm2_array_inferences(machine->array, &record);
}

/*
 * Whether reading the machine's inference record stops the process
 * through cm2_fatal(), which a child checks so that the test survives the
 * abort it expects.
 */
static bool
record_read_stops(const machine_t *machine)
{
	return (test_child_aborts(read_record, (void *)(uintptr_t)machine));
}

/* How many inferences the machine's record holds. */
static uint32_t
record_entries(const machine_t *machine)
{
	cm2_inference_record_t record = record_of(machine);
	uint32_t entries = 0;

	for (int i = CM2_INFERENCE_NONE + 1; i < CM2_INFERENCE_COUNT; i++) {
		if (cm2_inference_exercised(&record, (cm2_inference_t)i, NULL))
			entries++;
	}
	return (entries);
}

/* Whether a view still reads: the cycle count through it. */
static bool
view_reads(const cm2_array_view_t *view)
{
	cm2_array_item_t item = item_of(CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CYCLE, 0, 0);
	uint64_t value;

	return (cm2_array_read(view, &item, &value, NULL) == CM2_OK);
}

/* How many lines of text begin with prefix. */
static size_t
count_lines(const char *text, const char *prefix)
{
	size_t count = 0, length = strlen(prefix);

	for (const char *line = text; line != NULL && *line != '\0';) {
		const char *end = strchr(line, '\n');

		if (strncmp(line, prefix, length) == 0)
			count++;
		line = end != NULL ? end + 1 : NULL;
	}
	return (count);
}

/*
 * One run of a trace scenario: a 32-processor machine, a text trace into
 * memory (its sink prepared, not attached), and whether the run observes
 * the array after every issue, as lockstep does, or lets bundles queue,
 * as run-ahead does. text holds the trace once the run is closed.
 */
typedef struct traced_run {
	machine_t		 machine;
	cm2_array_text_trace_t	 trace;
	cm2_array_trace_sink_t	 sink;
	FILE			*stream;
	char			*text;
	size_t			 size;
	bool			 lockstep;
	uint64_t		 digest;	/* a scenario's record digest */
} traced_run_t;

/*
 * A scenario: what it does on a run, and what it checks of the run's
 * trace once the run is closed (NULL: nothing beyond the comparison).
 */
typedef struct traced_scenario {
	const char	*name;
	void		(*run)(test_context_t *context, traced_run_t *run);
	void		(*check)(test_context_t *context,
			    const traced_run_t *run);
} traced_scenario_t;

static bool
traced_run_open(test_context_t *context, traced_run_t *run, bool lockstep)
{
	bzero(run, sizeof(*run));
	run->lockstep = lockstep;
	if (!machine_open(context, &run->machine, 32, 64, 1))
		return (false);
	run->stream = open_memstream(&run->text, &run->size);
	if (!TEST_REQUIRE(context, run->stream != NULL, "no memory stream")) {
		machine_close(&run->machine);
		return (false);
	}
	cm2_array_text_trace(&run->trace, run->stream, false, 0, &run->sink);
	return (true);
}

/* Issue a bundle; in lockstep, execute it at once. */
static void
traced_issue(test_context_t *context, traced_run_t *run,
    const cm2_bundle_t *bundle)
{
	cm2_array_view_t view;
	cm2_error_t error;

	TEST_CHECK_STATUS(context, issue(&run->machine, bundle, &error),
	    CM2_OK, &error);
	if (run->lockstep)
		TEST_CHECK_STATUS(context, cm2_array_observe(
		    run->machine.array, CM2_ARRAY_NOW, &view, &error), CM2_OK,
		    &error);
}

/*
 * Destroy the machine, which detaches a sink still attached, and only
 * then close the stream the sink writes; text is the caller's to free.
 */
static void
traced_run_close(traced_run_t *run)
{
	machine_close(&run->machine);
	(void)fclose(run->stream);
	run->stream = NULL;
}

/*
 * Run a scenario twice, letting bundles queue and in lockstep: the two
 * traces must be equal byte for byte, since a sink changes only where the
 * queue is empty, and each must pass the scenario's check.
 */
static void
check_trace_lockstep(test_context_t *context,
    const traced_scenario_t *scenario)
{
	traced_run_t runs[2];

	for (int lockstep = 0; lockstep < 2; lockstep++) {
		if (!traced_run_open(context, &runs[lockstep], lockstep != 0)) {
			if (lockstep == 1)
				free(runs[0].text);
			return;
		}
		scenario->run(context, &runs[lockstep]);
		traced_run_close(&runs[lockstep]);
		if (scenario->check != NULL && runs[lockstep].text != NULL)
			scenario->check(context, &runs[lockstep]);
	}
	TEST_CHECK(context, runs[0].text != NULL && runs[1].text != NULL &&
	    strcmp(runs[0].text, runs[1].text) == 0, "%s: the trace with "
	    "bundles queued:\n%s\ndiffers from lockstep's:\n%s",
	    scenario->name, runs[0].text, runs[1].text);
	free(runs[0].text);
	free(runs[1].text);
}

/*
 * cm2_array_record_inference() drains the queue and then writes its entry
 * for work outside the steps at the next cycle to issue, so the record and
 * a trace see it after the bundles issued before it. Refusals of an
 * inference outside the registry come before the drain. With three NOPs
 * queued the record cannot be read; after a recording, which executes
 * them, it can, and holds the entry at cycle 3. A LOADA with must-be-zero
 * bits queued ahead of a recording of the inference it records leaves that
 * inference at its own cycle, and an entry held at an earlier cycle
 * stays. Reading the record leaves a view current.
 */
static void
test_record_inference(test_context_t *context)
{
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0x1000, 0, 0);
	machine_t machine;
	cm2_array_view_t view;
	cm2_error_t error;
	uint64_t cycle = 0;

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	for (int i = 0; i < 3; i++)
		(void)issue(&machine, &nop, &error);
	TEST_CHECK_STATUS(context, cm2_array_record_inference(machine.array,
	    CM2_INFERENCE_NONE, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_array_record_inference(machine.array,
	    CM2_INFERENCE_COUNT, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK(context, cm2_array_has_queued(machine.array) &&
	    machine.array->next_execute == 0, "a refused recording executed "
	    "the queued NOPs");
	TEST_CHECK(context, record_read_stops(&machine), "the record was "
	    "read with three NOPs queued");
	TEST_CHECK_STATUS(context, cm2_array_record_inference(machine.array,
	    CM2_INFERENCE_PARTIAL_WRITE, &error), CM2_OK, &error);
	TEST_CHECK(context, !cm2_array_has_queued(machine.array) &&
	    machine.array->next_execute == 3, "the recording did not execute "
	    "the queued NOPs first: executed to cycle %llu",
	    (unsigned long long)machine.array->next_execute);
	TEST_CHECK(context, exercised_at(&machine,
	    CM2_INFERENCE_PARTIAL_WRITE, &cycle) && cycle == 3 &&
	    record_entries(&machine) == 1, "partial-write at cycle %llu, %u "
	    "entries; expected cycle 3, the refused recordings writing nothing",
	    (unsigned long long)cycle, record_entries(&machine));

	/* The LOADA at cycle 3 records before the entry stamped 4. */
	(void)issue(&machine, &loada, &error);
	TEST_CHECK_STATUS(context, cm2_array_record_inference(machine.array,
	    CM2_INFERENCE_INSTR_UNUSED_BITS_IGNORED, &error), CM2_OK, &error);
	TEST_CHECK(context, exercised_at(&machine,
	    CM2_INFERENCE_INSTR_UNUSED_BITS_IGNORED, &cycle) && cycle == 3,
	    "instr-unused-bits-ignored at cycle %llu, not the LOADA's 3",
	    (unsigned long long)cycle);

	/* An earlier entry stays. */
	TEST_CHECK_STATUS(context, cm2_array_restore_inference(machine.array,
	    CM2_INFERENCE_POWER_UP_ZERO, 1, &error), CM2_OK, &error);
	(void)issue(&machine, &nop, &error);
	TEST_CHECK_STATUS(context, cm2_array_record_inference(machine.array,
	    CM2_INFERENCE_POWER_UP_ZERO, &error), CM2_OK, &error);
	TEST_CHECK(context, exercised_at(&machine,
	    CM2_INFERENCE_POWER_UP_ZERO, &cycle) && cycle == 1,
	    "the recording replaced cycle 1 with %llu",
	    (unsigned long long)cycle);

	/* Reading the record executes nothing and leaves views current. */
	TEST_CHECK_STATUS(context, cm2_array_observe(machine.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error);
	(void)record_entries(&machine);
	TEST_CHECK(context, view_reads(&view), "reading the record made the "
	    "view stale");
	machine_close(&machine);
}

/*
 * A view taken before a recording is stale after it, with a sink attached
 * and without, though nothing was queued for the recording to execute.
 */
static void
test_record_inference_stales_views(test_context_t *context)
{
	counting_sink_t counts;
	cm2_array_view_t view;
	machine_t machine;
	cm2_error_t error;

	for (int traced = 0; traced < 2; traced++) {
		if (!machine_open(context, &machine, 32, 64, 1))
			return;
		if (traced)
			TEST_CHECK_STATUS(context, attach_counting(&machine,
			    &counts, &error), CM2_OK, &error);
		TEST_CHECK_STATUS(context, cm2_array_observe(machine.array,
		    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error);
		TEST_CHECK_STATUS(context, cm2_array_record_inference(
		    machine.array, CM2_INFERENCE_PARTIAL_WRITE, &error), CM2_OK,
		    &error);
		TEST_CHECK(context, !view_reads(&view), "traced %d: the "
		    "recording left the view current", traced);
		TEST_CHECK(context, !traced || counts.inferences == 1,
		    "the sink received %u entries, not the recording's one",
		    counts.inferences);
		machine_close(&machine);
	}
}

/*
 * The recording on a stopped array, in strict mode, and with a bundle that
 * stops queued. A stopped array takes the entry at its stop and stays
 * stopped, and its record reads, leaving a view taken just before it
 * current. A strict array makes no stop of a recording. A stop met while
 * draining breaks the callers' rule, so the recording fails the array with
 * CM2_ERR_INTERNAL, with a sink attached and without; the failed array's
 * record cannot be read, and its destroy calls no hook of the sink.
 */
static void
test_record_inference_bounds(test_context_t *context)
{
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_bundle_t stop = bundle_of(ARRAY_OP_NOP, 0, 0, 3);
	counting_sink_t counts;
	cm2_array_view_t view;
	machine_t machine;
	cm2_error_t error;
	uint64_t cycle = 0;

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	for (int i = 0; i < 4; i++)
		(void)issue(&machine, &nop, &error);
	(void)issue(&machine, &stop, &error);
	(void)read_element(&machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CYCLE, 0, 0);
	TEST_CHECK_STATUS(context, cm2_array_record_inference(machine.array,
	    CM2_INFERENCE_UNDRIVEN_BUS_ONES, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_array_observe(machine.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error);
	TEST_CHECK(context, exercised_at(&machine,
	    CM2_INFERENCE_UNDRIVEN_BUS_ONES, &cycle) && cycle == 4,
	    "on the array stopped at cycle 4: the entry is at cycle %llu",
	    (unsigned long long)cycle);
	TEST_CHECK(context, view_reads(&view), "reading a stopped array's "
	    "record made the view stale");
	cycle = UINT64_MAX;
	TEST_CHECK(context, cm2_array_run_state(machine.array) ==
	    CM2_ARRAY_STOPPED && stop_at(&machine, &cycle) != NULL &&
	    cycle == 4, "the recording changed the stop: run %d, stop at "
	    "cycle %llu", (int)cm2_array_run_state(machine.array),
	    (unsigned long long)cycle);
	machine_close(&machine);

	if (!machine_init(context, &machine, 32, 64, 1))
		return;
	machine.params.strict = true;
	if (!machine_create(context, &machine))
		return;
	TEST_CHECK_STATUS(context, cm2_array_record_inference(machine.array,
	    CM2_INFERENCE_PARTIAL_WRITE, &error), CM2_OK, &error);
	TEST_CHECK(context, cm2_array_run_state(machine.array) ==
	    CM2_ARRAY_RUNNING && recorded(&machine,
	    CM2_INFERENCE_PARTIAL_WRITE), "strict mode stopped the recording "
	    "or dropped its entry");
	machine_close(&machine);

	for (int traced = 0; traced < 2; traced++) {
		uint32_t received = 0;

		if (!machine_open(context, &machine, 32, 64, 1))
			return;
		if (traced)
			TEST_CHECK_STATUS(context, attach_counting(&machine,
			    &counts, &error), CM2_OK, &error);
		(void)issue(&machine, &stop, &error);
		TEST_CHECK_STATUS(context, cm2_array_record_inference(
		    machine.array, CM2_INFERENCE_PARTIAL_WRITE, &error),
		    CM2_ERR_INTERNAL, &error);
		TEST_CHECK(context, cm2_array_run_state(machine.array) ==
		    CM2_ARRAY_FAILED && strstr(error.message, "stopped at "
		    "cycle 0") != NULL, "traced %d: a stop in the drain left "
		    "run %d: %s", traced,
		    (int)cm2_array_run_state(machine.array), error.message);
		TEST_CHECK(context, record_read_stops(&machine), "traced %d: "
		    "the failed array's record was read", traced);
		if (traced)
			received = counted(&counts);
		machine_close(&machine);
		TEST_CHECK(context, !traced || counted(&counts) == received,
		    "the destroy of the failed array called the sink");
	}
}

/*
 * With a sink attached the recorder drains first, so its entry's line
 * follows the bundles issued before it, and the trace equals the one the
 * same calls write with an observe after every issue.
 */
static void
scenario_traced_recording(test_context_t *context, traced_run_t *run)
{
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0, 0, 0);
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_error_t error;

	TEST_CHECK_STATUS(context, cm2_array_trace_attach(run->machine.array,
	    &run->sink, &error), CM2_OK, &error);
	traced_issue(context, run, &loada);
	traced_issue(context, run, &nop);
	TEST_CHECK_STATUS(context, cm2_array_record_inference(
	    run->machine.array, CM2_INFERENCE_UNDRIVEN_BUS_ONES, &error),
	    CM2_OK, &error);
	TEST_CHECK(context, !cm2_array_has_queued(run->machine.array),
	    "lockstep %d: a traced recording left bundles queued",
	    run->lockstep);
	traced_issue(context, run, &nop);
	TEST_CHECK_STATUS(context, cm2_array_trace_detach(run->machine.array,
	    &error), CM2_OK, &error);
}

static void
check_traced_recording(test_context_t *context, const traced_run_t *run)
{
	const char *loada = strstr(run->text, "\nloada");
	const char *first_nop = strstr(run->text, "\nnop");
	const char *entry = strstr(run->text, "\ninit inference "
	    "undriven-bus-ones cycle=2\n");
	const char *last_nop = entry == NULL ? NULL : strstr(entry, "\nnop");

	TEST_CHECK(context, loada != NULL && first_nop != NULL &&
	    entry != NULL && loada < entry && first_nop < entry &&
	    last_nop != NULL, "lockstep %d: the entry is not between the "
	    "bundles issued before it and the one after:\n%s", run->lockstep,
	    run->text);
}

static void
test_trace_recording(test_context_t *context)
{
	const traced_scenario_t scenario = {
		"a traced recording", scenario_traced_recording,
		check_traced_recording,
	};

	check_trace_lockstep(context, &scenario);
}

/*
 * A LOADA from a row no bundle has written cannot stop, and records
 * power-up-zero as it executes. Issued with a text trace attached and
 * detached before any observe, it reaches the trace as a bundle line, as
 * in lockstep, and the trace replays to the run's record, power-up-zero
 * at the LOADA's cycle.
 */
static void
scenario_detach_queued_loada(test_context_t *context, traced_run_t *run)
{
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0, 0, 0);
	cm2_array_view_t view;
	cm2_error_t error;
	uint64_t cycle = UINT64_MAX;

	TEST_CHECK_STATUS(context, cm2_array_trace_attach(run->machine.array,
	    &run->sink, &error), CM2_OK, &error);
	traced_issue(context, run, &loada);
	TEST_CHECK_STATUS(context, cm2_array_trace_detach(run->machine.array,
	    &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_array_observe(run->machine.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error);
	TEST_CHECK(context, exercised_at(&run->machine,
	    CM2_INFERENCE_POWER_UP_ZERO, &cycle) && cycle == 0,
	    "lockstep %d: power-up-zero at cycle %llu, not the LOADA's 0",
	    run->lockstep, (unsigned long long)cycle);
	run->digest = record_digest(&run->machine);
}

static void
check_detach_queued_loada(test_context_t *context, const traced_run_t *run)
{
	cm2_testprog_options_t options;
	cm2_testprog_result_t result;
	cm2_testprog_t *program;
	uint32_t error_line;
	cm2_error_t error;

	TEST_CHECK(context, count_lines(run->text, "loada") == 1,
	    "lockstep %d: the trace lacks the LOADA queued at the "
	    "detach:\n%s", run->lockstep, run->text);
	if (!TEST_REQUIRE_STATUS(context, cm2_testprog_parse(run->text,
	    run->size, &program, &error_line, &error), CM2_OK, &error))
		return;
	bzero(&options, sizeof(options));
	options.fastpaths = context->fastpaths;
	options.report = count_failure;
	options.report_self = context;
	TEST_CHECK_STATUS(context, cm2_testprog_run(program, &options,
	    &result, &error), CM2_OK, &error);
	TEST_CHECK(context, result.failures == 0 &&
	    result.inference_digest == run->digest, "lockstep %d: the "
	    "replay's record differs from the run's, which holds "
	    "power-up-zero at cycle 0:\n%s", run->lockstep, run->text);
	cm2_testprog_free(program);
}

/*
 * With three NOPs queued and a sink attached, the detach executes them
 * through the sink: it returns CM2_OK, nothing is queued after it, a view
 * taken before it is stale, and the trace holds the three bundle lines.
 */
static void
scenario_detach_three_nops(test_context_t *context, traced_run_t *run)
{
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_array_view_t view;
	cm2_error_t error;

	TEST_CHECK_STATUS(context, cm2_array_trace_attach(run->machine.array,
	    &run->sink, &error), CM2_OK, &error);
	for (int i = 0; i < 3; i++)
		traced_issue(context, run, &nop);
	/* A view of the next bundle to execute, which executes nothing. */
	TEST_CHECK_STATUS(context, cm2_array_observe(run->machine.array,
	    run->machine.array->next_execute, &view, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_array_trace_detach(run->machine.array,
	    &error), CM2_OK, &error);
	TEST_CHECK(context, !cm2_array_has_queued(run->machine.array) &&
	    !view_reads(&view), "lockstep %d: after the detach, queued %d, "
	    "the view %s", run->lockstep,
	    (int)cm2_array_has_queued(run->machine.array),
	    view_reads(&view) ? "current" : "stale");
}

static void
check_three_nops(test_context_t *context, const traced_run_t *run)
{
	TEST_CHECK(context, count_lines(run->text, "nop") == 3,
	    "lockstep %d: the trace does not hold the three NOPs:\n%s",
	    run->lockstep, run->text);
}

/*
 * A bundle that stops, queued under a sink, reaches the trace with its
 * expect stop at the detach, which returns CM2_OK and leaves the array
 * stopped.
 */
static void
scenario_detach_queued_stop(test_context_t *context, traced_run_t *run)
{
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_bundle_t stop = bundle_of(ARRAY_OP_NOP, 0, 0, 3);
	cm2_error_t error;

	TEST_CHECK_STATUS(context, cm2_array_trace_attach(run->machine.array,
	    &run->sink, &error), CM2_OK, &error);
	traced_issue(context, run, &nop);
	traced_issue(context, run, &stop);
	TEST_CHECK_STATUS(context, cm2_array_trace_detach(run->machine.array,
	    &error), CM2_OK, &error);
	TEST_CHECK(context, cm2_array_run_state(run->machine.array) ==
	    CM2_ARRAY_STOPPED, "lockstep %d: the detach left run %d",
	    run->lockstep, (int)cm2_array_run_state(run->machine.array));
}

static void
check_queued_stop(test_context_t *context, const traced_run_t *run)
{
	TEST_CHECK(context, strstr(run->text,
	    "\nexpect stop reserved-write-enable") != NULL,
	    "lockstep %d: the trace lacks the queued stop:\n%s",
	    run->lockstep, run->text);
}

/*
 * An array destroyed with a sink attached and three NOPs queued executes
 * them through the sink first, so the trace holds their bundle lines.
 */
static void
scenario_destroy_attached(test_context_t *context, traced_run_t *run)
{
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_error_t error;

	TEST_CHECK_STATUS(context, cm2_array_trace_attach(run->machine.array,
	    &run->sink, &error), CM2_OK, &error);
	for (int i = 0; i < 3; i++)
		traced_issue(context, run, &nop);
}

/*
 * A second attachment is refused before anything executes, and the first
 * sink goes on receiving the bundles issued after it; the second
 * receives nothing.
 */
static void
scenario_second_attach(test_context_t *context, traced_run_t *run)
{
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	counting_sink_t counts;
	cm2_error_t error;
	uint64_t executed;
	cm2_array_trace_sink_t second = {
		.self = &counts,
		.begin = counting_begin,
		.bundle = counting_bundle,
		.inference = counting_inference,
		.stop = counting_stop,
	};

	bzero(&counts, sizeof(counts));
	TEST_CHECK_STATUS(context, cm2_array_trace_attach(run->machine.array,
	    &run->sink, &error), CM2_OK, &error);
	traced_issue(context, run, &nop);
	executed = run->machine.array->next_execute;
	TEST_CHECK_STATUS(context, cm2_array_trace_attach(run->machine.array,
	    &second, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK(context, run->machine.array->next_execute == executed,
	    "lockstep %d: the refused attachment executed bundles",
	    run->lockstep);
	traced_issue(context, run, &nop);
	TEST_CHECK_STATUS(context, cm2_array_trace_detach(run->machine.array,
	    &error), CM2_OK, &error);
	TEST_CHECK(context, counted(&counts) == 0, "lockstep %d: the refused "
	    "sink received %u records", run->lockstep, counted(&counts));
}

static void
check_two_nops(test_context_t *context, const traced_run_t *run)
{
	TEST_CHECK(context, count_lines(run->text, "nop") == 2,
	    "lockstep %d: the first sink does not hold both NOPs:\n%s",
	    run->lockstep, run->text);
}

/*
 * A sink attached with three NOPs queued receives none of their bundle
 * lines: the attach drains first, untraced, and the sink's init lines
 * show the cycle count after them.
 */
static void
scenario_attach_over_queue(test_context_t *context, traced_run_t *run)
{
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	cm2_error_t error;

	for (int i = 0; i < 3; i++)
		traced_issue(context, run, &nop);
	TEST_CHECK_STATUS(context, cm2_array_trace_attach(run->machine.array,
	    &run->sink, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_array_trace_detach(run->machine.array,
	    &error), CM2_OK, &error);
}

static void
check_attach_over_queue(test_context_t *context, const traced_run_t *run)
{
	TEST_CHECK(context, count_lines(run->text, "nop") == 0 &&
	    strstr(run->text, "\ninit counter cycle=3\n") != NULL,
	    "lockstep %d: the trace holds bundles issued before it, or not "
	    "their cycle count:\n%s", run->lockstep, run->text);
}

/*
 * A sink changes only where the queue is empty, so every bundle reaches
 * the sink attached when it was issued and each scenario's trace is the
 * same with bundles queued and in lockstep.
 */
static void
test_trace_detach(test_context_t *context)
{
	static const traced_scenario_t scenarios[] = {
		{ "a LOADA queued at the detach", scenario_detach_queued_loada,
		    check_detach_queued_loada },
		{ "three NOPs queued at the detach",
		    scenario_detach_three_nops, check_three_nops },
		{ "a stop queued at the detach", scenario_detach_queued_stop,
		    check_queued_stop },
		{ "three NOPs queued at the destroy",
		    scenario_destroy_attached, check_three_nops },
		{ "a second attachment", scenario_second_attach,
		    check_two_nops },
		{ "an attachment over three queued NOPs",
		    scenario_attach_over_queue, check_attach_over_queue },
	};

	for (size_t i = 0; i < CM2_NITEMS(scenarios); i++)
		check_trace_lockstep(context, &scenarios[i]);
}

/*
 * The detach drains with no sink attached too, the same way: three
 * queued NOPs execute, it returns CM2_OK, and a view taken after the
 * issues, of the next bundle to execute, is stale after it. A detach
 * whose drain fails, here a queued bundle whose test part drives a lane
 * outside its declaration, returns CM2_ERR_INTERNAL with the array failed
 * and the sink removed, so the destroy that follows calls no hook; a
 * detach of an array that has already failed returns CM2_ERR_INVALID, as
 * every call on a failed array does.
 */
static void
test_trace_detach_untraced_and_failed(test_context_t *context)
{
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0, 0, 0);
	counting_sink_t counts;
	cm2_array_view_t view;
	test_part_t router;
	machine_t machine;
	cm2_error_t error;
	uint32_t received;

	if (!machine_open(context, &machine, 32, 64, 1))
		return;
	for (int i = 0; i < 3; i++)
		(void)issue(&machine, &nop, &error);
	/* A view of the next bundle to execute, which executes nothing. */
	TEST_CHECK_STATUS(context, cm2_array_observe(machine.array,
	    machine.array->next_execute, &view, &error), CM2_OK, &error);
	TEST_CHECK(context, view_reads(&view), "the view is stale before the "
	    "detach");
	TEST_CHECK_STATUS(context, cm2_array_trace_detach(machine.array,
	    &error), CM2_OK, &error);
	TEST_CHECK(context, !cm2_array_has_queued(machine.array) &&
	    machine.array->next_execute == 3 && !view_reads(&view),
	    "a detach with no sink: executed to cycle %llu, the view %s",
	    (unsigned long long)machine.array->next_execute,
	    view_reads(&view) ? "current" : "stale");
	machine_close(&machine);

	test_part_init(&router, CM2_ARRAY_PART_ROUTER, ARRAY_OP_NOP);
	router.action.may_drive = ARRAY_BUS_LO;
	router.buses = ARRAY_BUS_LO;
	router.lanes[0] = 0x0100;
	if (!machine_init(context, &machine, 32, 64, 1))
		return;
	install(&machine, &router);
	if (!machine_create(context, &machine))
		return;
	TEST_CHECK_STATUS(context, attach_counting(&machine, &counts, &error),
	    CM2_OK, &error);
	(void)issue(&machine, &nop, &error);
	TEST_CHECK_STATUS(context, cm2_array_trace_detach(machine.array,
	    &error), CM2_ERR_INTERNAL, &error);
	TEST_CHECK(context, cm2_array_run_state(machine.array) ==
	    CM2_ARRAY_FAILED, "the failed drain left run %d",
	    (int)cm2_array_run_state(machine.array));
	TEST_CHECK_STATUS(context, cm2_array_trace_detach(machine.array,
	    &error), CM2_ERR_INVALID, &error);
	received = counted(&counts);
	machine_close(&machine);
	TEST_CHECK(context, counted(&counts) == received, "the destroy after "
	    "the failed detach called the sink");
}

static const test_case_t cases[] = {
	TEST_CASE(test_create_refusals),
	TEST_CASE(test_engine_footprint),
	TEST_CASE(test_packed_engine_footprint),
	TEST_CASE(test_create_largest),
	TEST_CASE(test_truth_tables),
	TEST_CASE(test_write_funnel),
	TEST_CASE(test_flip_identity_results),
	TEST_CASE(test_flip_identity_flags),
	TEST_CASE(test_may_deviate),
	TEST_CASE(test_may_deviate_parts),
	TEST_CASE(test_stored_words),
	TEST_CASE(test_accessors),
	TEST_CASE(test_restore_order),
	TEST_CASE(test_repeat),
	TEST_CASE(test_strict_precedence),
	TEST_CASE(test_next_cycle),
	TEST_CASE(test_record_idle),
	TEST_CASE(test_read_data_timing_record),
	TEST_CASE(test_mark_summary),
	TEST_CASE(test_trace_round_trip),
	TEST_CASE(test_trace_late_attach),
	TEST_CASE(test_trace_attach_stopped),
	TEST_CASE(test_trace_attach_unbuildable_parts),
	TEST_CASE(test_trace_attach_foreign_model),
	TEST_CASE(test_part_schema_hooks),
	TEST_CASE(test_restore_inference),
	TEST_CASE(test_trace_entry_after_stop),
	TEST_CASE(test_trace_detach),
	TEST_CASE(test_trace_detach_untraced_and_failed),
	TEST_CASE(test_record_inference),
	TEST_CASE(test_record_inference_bounds),
	TEST_CASE(test_record_inference_stales_views),
	TEST_CASE(test_trace_recording),
	TEST_CASE(test_parts_lanes),
	TEST_CASE(test_parts_route_check),
	TEST_CASE(test_route_check_lanes_recording),
	TEST_CASE(test_parts_checked),
	TEST_CASE(test_parts_reach),
	TEST_CASE(test_parts_receive_order),
	TEST_CASE(test_parts_part_error),
	TEST_CASE(test_parts_issue_hook),
	TEST_CASE(test_parts_late_global),
	TEST_CASE(test_parts_node_words),
	TEST_CASE(test_parts_node_rows),
	TEST_CASE(test_parts_node_rows_coverage),
	TEST_CASE(test_parts_rows_order),
	TEST_CASE(test_parts_node_rows_deviation_mark),
	TEST_CASE(test_parts_node_rows_failures),
	TEST_CASE(test_parts_clock_and_settle),
	TEST_CASE(test_creation_failures),
	TEST_CASE(test_commit_failure),
	TEST_CASE(test_counters_at_commit),
	TEST_CASE(test_drains_counter),
	TEST_CASE(test_owner_test),
	TEST_CASE(test_lane_rules_by_group),
	TEST_CASE(test_part_value_reach),
	TEST_CASE(test_lights_refused_to_parts),
	TEST_CASE(test_lane_gate),
	TEST_CASE(test_route_declares_memory_read),
	TEST_CASE(test_step_read_canonical),
	TEST_CASE(test_light_inputs_refused),
	TEST_CASE(test_cube_pins_refused),
	TEST_CASE(test_admission_cube_codes),
	TEST_CASE(test_admission_io),
	TEST_CASE(test_admission_latching_not_stale),
	TEST_CASE(test_admission_latching_pinned),
	TEST_CASE(test_admission_cube_send_lanes),
	TEST_CASE(test_admission_resolved_bit),
	TEST_CASE(test_admission_pinned),
	TEST_CASE(test_admission_route_value_condition),
	TEST_CASE(test_admission_test_parts),
	TEST_CASE(test_admission_lanes_stored),
	TEST_CASE(test_admission_lanes_cross_section),
	TEST_CASE(test_admission_sprint_loads),
	TEST_CASE(test_admission_hook_observation),
	TEST_CASE(test_decode_cube),
	TEST_CASE(test_decode_sharing),
	TEST_CASE(test_issue_cycle_limit),
	TEST_CASE(test_restore_refused_when_stopped),
	TEST_CASE(test_view_stale_after_drain),
	TEST_CASE(test_mixed_kinds_refused),
	TEST_CASE(test_memory_sizes_created),
	TEST_CASE(test_board_index_relative),
	TEST_CASE(test_raise_out_of_range),
	TEST_CASE(test_register_19_write),
	TEST_CASE(test_instr_bus_whole),
	TEST_CASE(test_cube_send_declares_nothing),
	TEST_CASE(test_read_unselected),
	TEST_CASE(test_unmodeled_stop_fields),
	TEST_CASE(test_stop_reason_value),
	TEST_CASE(test_inference_sites),
	TEST_CASE(test_errors_pending_parity_mode),
	TEST_CASE(test_render_unnamed_read_kind),
	TEST_CASE(test_repeat_idle_skip),
	TEST_CASE(test_repeat_paths_agree),
	TEST_CASE(test_issued_idle),
	TEST_CASE(test_repeat_period_equals_issue),
	TEST_CASE(test_repeat_period_skip),
	TEST_CASE(test_repeat_period_marks),
	TEST_CASE(test_repeat_period_refusals),
	TEST_CASE(test_trace_period_replays),
	TEST_CASE(test_trace_replays),
	TEST_CASE(test_read_inspects),
	TEST_CASE(test_halt_sample),
	TEST_CASE(test_samples_after_sample_stop),
	TEST_CASE(test_sample_refusals),
	TEST_CASE(test_cycle_uses),
	TEST_CASE(test_clocked_refusals),
	TEST_CASE(test_partial_clocking),
	TEST_CASE(test_mask_recording),
	TEST_CASE(test_mask_run_ahead),
	TEST_CASE(test_cond_source_restore),
	TEST_CASE(test_count_domain),
	TEST_CASE(test_trace_partial_masks),
	TEST_CASE(test_part_provenance),
};

int
main(void)
{
	return (test_main("array_api", cases, CM2_NITEMS(cases)));
}

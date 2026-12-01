/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * SPRINT's state schema (docs/design-sprint-fpu.md 5.5, 11.1), under each
 * fast-path set:
 * - on the largest machine, 2,048 nodes in four sections, distinctive
 *   values in the last element of the last node's rows and pointers and
 *   an address in flight in every section's control: the saved form
 *   restores into a fresh machine, whose array takes the original's
 *   canonical state first, that compares equal, digests equal and runs on
 *   as the original does; a machine that differs in one element alone
 *   compares unequal, naming the field, and digests differently;
 * - on a small machine the saved form holds its own nodes and no more;
 * - a machine saved at power-up restores, runs and saves again as a
 *   machine that never saved;
 * - on machines with each FPU type, saved with work in every kind of
 *   stage, which the test checks is occupied at the save, the copy
 *   compares equal and runs on as the original does;
 * - restore refuses, naming what it refuses: another version or size, a
 *   truncated or overlong form, a value beyond its field, each relation
 *   of the control_cases, block_cases and node_cases tables broken once,
 *   and FPU state in a class its section has not written, each by
 *   splicing one re-encoded element into a saved form.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/error.h>

#include "array/array_impl.h"
#include "core/schema.h"
#include "sprint/sprint_impl.h"
#include "sprint/sprint_state_gen.h"
#include "support/fpu_words.h"
#include "support/sprint_rig.h"

#include "harness.h"

/* A saved form being built. */
typedef struct buffer {
	uint8_t	*bytes;
	size_t	 length;
	size_t	 size;
	bool	 overflowed;
} buffer_t;

static void
buffer_sink(void *self, const uint8_t *bytes, size_t length)
{
	buffer_t *buffer = self;

	if (buffer->length + length > buffer->size) {
		buffer->overflowed = true;
		return;
	}
	memcpy(buffer->bytes + buffer->length, bytes, length);
	buffer->length += length;
}

static bool
buffer_open(test_context_t *context, buffer_t *buffer, size_t size)
{
	bzero(buffer, sizeof(*buffer));
	buffer->size = size;
	buffer->bytes = malloc(size == 0 ? 1 : size);
	return (TEST_REQUIRE(context, buffer->bytes != NULL, "out of memory"));
}

static void
buffer_close(buffer_t *buffer)
{
	free(buffer->bytes);
	buffer->bytes = NULL;
}

static bool
open_rig(test_context_t *context, sprint_rig_t *rig, uint32_t processors,
    uint32_t sections, cm2_sprint_t version)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_open(rig, processors,
	    64, sections, version, context->fastpaths, &error), CM2_OK,
	    &error));
}

/* The part, settled, through the array's funnel. */
static const sprint_t *
settled(sprint_rig_t *rig)
{
	cm2_array_view_t view;
	const void *self = NULL;

	if (cm2_array_observe(rig->machine.array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK || array_part_settled_at(&view,
	    CM2_ARRAY_PART_SPRINT, &self, NULL) != CM2_OK)
		return (NULL);
	return (self);
}

/* Save the part into a buffer of its longest form. */
static bool
save(test_context_t *context, sprint_rig_t *rig, buffer_t *buffer)
{
	const sprint_t *sprint = settled(rig);
	cm2_schema_writer_t writer = { buffer_sink, buffer };
	cm2_array_view_t view;
	cm2_error_t error;

	if (!TEST_REQUIRE(context, sprint != NULL, "the part is unreadable") ||
	    !buffer_open(context, buffer, sprint_saved_max_bytes(sprint)))
		return (false);
	if (!TEST_REQUIRE_STATUS(context, cm2_array_observe(rig->machine.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, sprint_save(&view, &writer, &error),
	    CM2_OK, &error))
		return (false);
	return (TEST_REQUIRE(context, !buffer->overflowed &&
	    buffer->length == buffer->size, "a saved form of %zu bytes, not "
	    "its longest, %zu", buffer->length, buffer->size));
}

/* Each section's count of clocked bundles. */
static void
clocks_of(sprint_rig_t *rig, uint64_t clocks[CM2_ARRAY_MAX_SECTIONS])
{
	cm2_array_view_t view;

	bzero(clocks, CM2_ARRAY_MAX_SECTIONS * sizeof(*clocks));
	if (cm2_array_observe(rig->machine.array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK)
		return;
	for (uint32_t s = 0; s < rig->sections; s++) {
		cm2_array_item_t item;

		bzero(&item, sizeof(item));
		item.kind = CM2_ARRAY_ITEM_PIPELINE;
		item.field = CM2_ARRAY_PIPELINE_CLOCKED;
		item.section = s;
		item.entry = CM2_ARRAY_PIPELINE_CLOCKED_ENTRY;
		(void)cm2_array_read(&view, &item, &clocks[s], NULL);
	}
}

static bool
restore_visit(void *self, const cm2_array_item_t *item, uint64_t value)
{
	sprint_rig_t *rig = self;

	(void)cm2_array_restore(rig->machine.array, item, value, NULL);
	return (true);
}

/*
 * The array restores its own state, the clocks included, before the
 * part (5.5): the original's canonical state and inference record into
 * the fresh machine, the record entry by entry through its restore, then
 * the part from the saved form with those clocks.
 */
static cm2_status_t
copy_machine(sprint_rig_t *from, sprint_rig_t *to, const buffer_t *saved,
    cm2_error_t *error)
{
	uint64_t clocks[CM2_ARRAY_MAX_SECTIONS];
	cm2_array_view_t view;
	cm2_status_t status;

	status = cm2_array_observe(from->machine.array, CM2_ARRAY_NOW, &view,
	    error);
	if (status != CM2_OK)
		return (status);
	array_canonical_state(from->machine.array, restore_visit, to,
	    ARRAY_STATE_CHANGED_ONLY);
	status = array_gen_copy_inferences(from->machine.array,
	    to->machine.array, error);
	if (status != CM2_OK)
		return (status);
	clocks_of(from, clocks);
	return (sprint_restore(to->machine.sprint, clocks, saved->bytes,
	    saved->length, error));
}

static bool
word(test_context_t *context, sprint_rig_t *rig, uint32_t op, uint32_t instr,
    uint32_t maddr, uint8_t we_cntl)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_word(rig, op, instr,
	    maddr, we_cntl, &error), CM2_OK, &error));
}

static bool
write_register(test_context_t *context, sprint_rig_t *rig, uint32_t reg,
    uint32_t value)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_write_register(rig, reg,
	    value, &error), CM2_OK, &error));
}

/* Store word in node n of a row, 0 in every other node. */
static bool
store_one(test_context_t *context, sprint_rig_t *rig, uint32_t row,
    uint32_t n, uint32_t word_value)
{
	uint32_t nodes = rig->processors / 32;

	for (uint32_t m = 0; m < nodes; m++) {
		if (!TEST_REQUIRE(context, sprint_rig_store(rig, m, row,
		    m == n ? word_value : 0, 0, 0), "store"))
			return (false);
	}
	return (true);
}

/*
 * The last transposer of a version, D or C, and its row 31: the last
 * element of the node's rows on version 2.
 */
static uint32_t
last_transposer(const sprint_rig_t *rig)
{
	return (rig->version == CM2_SPRINT_VERSION_2 ? SPRINT_RIG_TD :
	    SPRINT_RIG_TC);
}

static uint32_t
last_row(const sprint_rig_t *rig)
{
	return ((last_transposer(rig) - SPRINT_RIG_TA) * 32 + 31);
}

/*
 * The largest machine's program: the last node's row 31 of the last
 * transposer from row 1, its slice 12 from row 4, its pointers from row
 * 2 (every other node's 0), then an FB read that leaves an address in
 * flight in every section. Memory rows 1, 2 and 4 are cleared after, so
 * two runs that load different words differ in the part alone.
 */
static bool
largest_program(test_context_t *context, sprint_rig_t *rig, uint32_t row_d,
    uint32_t pointers)
{
	uint32_t last = rig->processors / 32 - 1;
	uint32_t device = last_transposer(rig);

	return (store_one(context, rig, 1, last, row_d) &&
	    store_one(context, rig, 4, last, 0x5ca1ab1e) &&
	    store_one(context, rig, 2, last, pointers) &&
	    write_register(context, rig, 5, 31U << (5 * (device -
	    SPRINT_RIG_TA))) &&
	    write_register(context, rig, 6, 12) &&
	    word(context, rig, SPRINT_RIG_SOP,
	    SPRINT_RIG_SOP_FIELDS(.mb_device = device), 1, 0) &&
	    word(context, rig, SPRINT_RIG_SOP,
	    SPRINT_RIG_SOP_FIELDS(.mb_device = SPRINT_RIG_STATUS), 4, 0) &&
	    word(context, rig, SPRINT_RIG_SOP,
	    SPRINT_RIG_SOP_FIELDS(.mb_device = SPRINT_RIG_BYPASS), 2, 0) &&
	    word(context, rig, SPRINT_RIG_RUG, sprint_rig_rug(false, 5, false),
	    0, 0) &&
	    store_one(context, rig, 1, last, 0) &&
	    store_one(context, rig, 2, last, 0) &&
	    store_one(context, rig, 4, last, 0) &&
	    word(context, rig, SPRINT_RIG_SOP,
	    SPRINT_RIG_SOP_FIELDS(.fb_read = 1, .fb_device = SPRINT_RIG_BYPASS),
	    0, 0));
}

/* The words both machines run on after the copy. */
static bool
continuation(test_context_t *context, sprint_rig_t *rig)
{
	return (word(context, rig, SPRINT_RIG_RUG, sprint_rig_rug(true, 7,
	    false), 0, 0) &&
	    word(context, rig, SPRINT_RIG_SOP,
	    SPRINT_RIG_SOP_FIELDS(.mb_read = 1, .mb_device = SPRINT_RIG_TD,
	    .mb_pc = SPRINT_RIG_PC_ADD), 3, 1) &&
	    word(context, rig, SPRINT_RIG_NOP, 0, 0, 0));
}

static bool
machines_differ(sprint_rig_t *a, sprint_rig_t *b, char *text, size_t size)
{
	array_gen_rows_t rows;

	bzero(&rows, sizeof(rows));
	return (array_gen_differ(&a->machine, &b->machine, true, &rows, text,
	    size));
}

static uint64_t
digest_of(sprint_rig_t *rig)
{
	uint64_t digest = 0;

	(void)cm2_array_state_digest(rig->machine.array, true, &digest, NULL);
	return (digest);
}

static void
test_largest_round_trip(test_context_t *context)
{
	const uint32_t pointers = 1 | 2U << 5 | 3U << 10 | 29U << 15;
	char text[CM2_ERROR_MESSAGE_MAX];
	sprint_rig_t original, copy, other;
	sprint_node_t node;
	sprint_control_t control;
	buffer_t saved;
	cm2_error_t error;

	if (!open_rig(context, &original, 65536, 4, CM2_SPRINT_VERSION_2))
		return;
	if (!largest_program(context, &original, 0xc0ffee01, pointers) ||
	    !save(context, &original, &saved)) {
		sprint_rig_close(&original);
		return;
	}
	(void)sprint_rig_node(&original, 2047, &node);
	(void)sprint_rig_control(&original, 3, &control);
	TEST_CHECK(context, node.rows[last_row(&original)] == 0xc0ffee01 &&
	    node.slices[12] == 0x5ca1ab1e && node.ptr[3] == 29 &&
	    control.ia_clock != 0, "the program left row 0x%08x, slice "
	    "0x%08x, pointer %u, an address landing at %llu",
	    node.rows[last_row(&original)], node.slices[12], node.ptr[3],
	    (unsigned long long)control.ia_clock);

	if (open_rig(context, &copy, 65536, 4, CM2_SPRINT_VERSION_2)) {
		TEST_CHECK_STATUS(context, copy_machine(&original, &copy, &saved,
		    &error), CM2_OK, &error);
		TEST_CHECK(context, !machines_differ(&original, &copy, text,
		    sizeof(text)), "the restored copy differs: %s", text);
		TEST_CHECK(context, digest_of(&original) == digest_of(&copy),
		    "the restored copy digests differently");
		if (continuation(context, &original) &&
		    continuation(context, &copy))
			TEST_CHECK(context, !machines_differ(&original, &copy,
			    text, sizeof(text)), "the copy ran on otherwise: "
			    "%s", text);
		sprint_rig_close(&copy);
	}

	/* One element changed: row 31 of D, then pointer D. */
	for (int which = 0; which < 2; which++) {
		const char *field = which == 0 ? "rows" : "ptr";

		if (!open_rig(context, &other, 65536, 4, CM2_SPRINT_VERSION_2))
			break;
		if (largest_program(context, &other, which == 0 ? 0xc0ffee02 :
		    0xc0ffee01, which == 0 ? pointers : pointers ^ (1U << 15)) &&
		    continuation(context, &other))
			TEST_CHECK(context, machines_differ(&original, &other,
			    text, sizeof(text)) && strstr(text, field) !=
			    NULL && digest_of(&original) != digest_of(&other),
			    "a change of %s alone: \"%s\"", field, text);
		sprint_rig_close(&other);
	}
	buffer_close(&saved);
	sprint_rig_close(&original);
}

/*
 * A machine's saved form holds its sections, blocks and nodes and no
 * more: the header, then one control per section, one block's bits per
 * block and one node per node.
 */
static void
test_saved_sizes(test_context_t *context)
{
	static const struct {
		uint32_t	processors, sections;
	} shapes[] = { { 32, 1 }, { 96, 1 }, { 2048, 2 }, { 65536, 4 } };

	for (size_t i = 0; i < CM2_NITEMS(shapes); i++) {
		sprint_context_t sc;
		sprint_rig_t rig;
		buffer_t saved;
		size_t expected;

		if (!open_rig(context, &rig, shapes[i].processors,
		    shapes[i].sections, CM2_SPRINT_VERSION_1))
			return;
		bzero(&sc, sizeof(sc));
		sc.version = CM2_SPRINT_VERSION_1;
		sc.fpu = CM2_FPU_NONE;
		sc.nodes = shapes[i].processors / 32;
		sc.blocks = (shapes[i].processors + 1023) / 1024;
		sc.sections = shapes[i].sections;
		expected = 7 + sc.sections * sprint_control_max_bytes(&sc) +
		    sc.blocks * sprint_block_max_bytes(&sc) +
		    sc.nodes * sprint_node_max_bytes(&sc);
		if (save(context, &rig, &saved)) {
			TEST_CHECK(context, saved.length == expected,
			    "%u processors: a saved form of %zu bytes, expected "
			    "%zu", shapes[i].processors, saved.length,
			    expected);
			buffer_close(&saved);
		}
		sprint_rig_close(&rig);
	}
}

/*
 * A machine saved at power-up restores into a fresh one, which runs the
 * same words to the same saved form as the original.
 */
static void
test_power_up_round_trip(test_context_t *context)
{
	sprint_rig_t a, b;
	buffer_t first, after_a, after_b;
	cm2_error_t error;

	if (!open_rig(context, &a, 2048, 2, CM2_SPRINT_VERSION_2))
		return;
	if (!open_rig(context, &b, 2048, 2, CM2_SPRINT_VERSION_2)) {
		sprint_rig_close(&a);
		return;
	}
	if (save(context, &a, &first)) {
		TEST_CHECK_STATUS(context, copy_machine(&a, &b, &first, &error),
		    CM2_OK, &error);
		(void)largest_program(context, &a, 0x1234, 5);
		(void)largest_program(context, &b, 0x1234, 5);
		if (save(context, &a, &after_a)) {
			if (save(context, &b, &after_b)) {
				TEST_CHECK(context, after_a.length ==
				    after_b.length && bcmp(after_a.bytes,
				    after_b.bytes, after_a.length) == 0,
				    "the restored machine saved otherwise");
				buffer_close(&after_b);
			}
			buffer_close(&after_a);
		}
		buffer_close(&first);
	}
	sprint_rig_close(&a);
	sprint_rig_close(&b);
}

/* --- Machines with FPUs ------------------------------------------------- */

static bool
open_fpu_rig(test_context_t *context, sprint_rig_t *rig, cm2_fpu_t fpu)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_open_fpu(rig, 4096,
	    64, 2, CM2_SPRINT_VERSION_2, fpu, context->fastpaths, &error),
	    CM2_OK, &error));
}

static bool
rig_fpu_word(test_context_t *context, sprint_rig_t *rig, uint32_t op,
    uint32_t instr, bool ld_stat, bool dynamic, uint32_t fp)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_fpu_word(rig, op,
	    instr, ld_stat, dynamic, fp, &error), CM2_OK, &error));
}

static bool
load_bypass(test_context_t *context, sprint_rig_t *rig, uint32_t value)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_load_bypass(rig, value,
	    &error), CM2_OK, &error));
}

/*
 * One word of an FPU program: the bypass loaded with `bypass` first
 * where `load` is set, then SPRINT's operation beside the FPU fields.
 */
typedef struct fpu_step {
	bool		load;
	uint32_t	bypass;
	uint32_t	op, instr;
	bool		ld_stat, dynamic;
	uint32_t	fp;
} fpu_step_t;

/* Run the steps in order, stopping at the first that fails. */
static bool
run_steps(test_context_t *context, sprint_rig_t *rig, const fpu_step_t *steps,
    size_t count)
{
	for (size_t i = 0; i < count; i++) {
		if (steps[i].load && !load_bypass(context, rig,
		    steps[i].bypass))
			return (false);
		if (!rig_fpu_word(context, rig, steps[i].op, steps[i].instr,
		    steps[i].ld_stat, steps[i].dynamic, steps[i].fp))
			return (false);
	}
	return (true);
}

/*
 * A WTL3132 left with a result in flight, a store's word in its drive
 * stage and an instruction pending (design-fpu.md 6.1): an fload of 1.0
 * into R5, R5 + R5 into R6 issued at w, an fstore of R6 formed at w + 1
 * and decided at w + 2.
 */
static bool
wtl3132_program(test_context_t *context, sprint_rig_t *rig)
{
	uint32_t nop = W32_DYN(.badd = W32_MISC_FABS, .dst = W32_DST_NONE,
	    .abin = W32_ABIN_ZERO);
	const fpu_step_t steps[] = {
		{ true, 0x3f800000, SPRINT_RIG_NOP, 0, true, false,
		    w32_static(W32_F_FADD, false) },
		{ false, 0, SPRINT_RIG_SOP, FB_READ_BYPASS, false, true,
		    W32_DYN(.cadd = 5, .io = W32_IO_FLOAD,
		    .dst = W32_DST_NONE, .abin = W32_ABIN_ZERO) },
		{ false, 0, SPRINT_RIG_NOP, 0, false, true, nop },
		{ false, 0, SPRINT_RIG_NOP, 0, true, false,
		    w32_static(W32_F_FADD, true) },
		{ false, 0, SPRINT_RIG_NOP, 0, false, true,
		    W32_DYN(.aadd = 5, .badd = 5, .cadd = 6,
		    .abin = W32_ABIN_B, .dst = W32_DST_T1) },
		{ false, 0, SPRINT_RIG_NOP, 0, false, true,
		    W32_DYN(.cadd = 6, .io = W32_IO_FSTORE,
		    .dst = W32_DST_NONE, .abin = W32_ABIN_ZERO) },
		{ false, 0, SPRINT_RIG_NOP, 0, false, true, nop },
	};

	return (run_steps(context, rig, steps, CM2_NITEMS(steps)));
}

/*
 * A WTL3164 left with a divide in flight, two chained multiply-adds and
 * a store's word: cold boot's status loads, R1 = 6.0 and R2 = 3.0,
 * R1 / R2 issued at w and two chained multiply-adds at w + 2 and w + 3,
 * the second beside a store of R1.
 */
static bool
wtl3164_program(test_context_t *context, sprint_rig_t *rig)
{
	uint32_t status_load = w64_dynamic(0, 0, 0, W64_G_STATUS_LOAD,
	    W64_X_NONE);
	const fpu_step_t steps[] = {
		{ true, 0x48u << 24, SPRINT_RIG_NOP, 0, true, false,
		    w64_status_static(1) },
		{ false, 0, SPRINT_RIG_SOP, FB_READ_BYPASS, false, true,
		    status_load },
		{ true, 0x01u << 24, SPRINT_RIG_NOP, 0, true, false,
		    w64_status_static(0) },
		{ false, 0, SPRINT_RIG_SOP, FB_READ_BYPASS, false, true,
		    status_load },
		{ true, 0x28u << 24, SPRINT_RIG_NOP, 0, true, false,
		    w64_status_static(2) },
		{ false, 0, SPRINT_RIG_SOP, FB_READ_BYPASS, false, true,
		    status_load },
		{ true, 0x40c00000, SPRINT_RIG_NOP, 0, true, false,
		    w64_static(W64_F_MONADIC, false, false, false, false) },
		{ false, 0, SPRINT_RIG_SOP, FB_READ_BYPASS, false, true,
		    w64_dynamic(0, 1, 0, W64_G_NOP, W64_X_REG_HIGH) },
		{ true, 0x40400000, SPRINT_RIG_SOP, FB_READ_BYPASS, false,
		    true, w64_dynamic(0, 2, 0, W64_G_NOP, W64_X_XREG_HIGH) },
		{ false, 0, SPRINT_RIG_NOP, 0, true, false,
		    w64_static(W64_F_FDIV, false, false, true, true) },
		{ false, 0, SPRINT_RIG_NOP, 0, false, true,
		    w64_dynamic(1, 0, 3, 2, W64_X_NONE) },
		{ false, 0, SPRINT_RIG_NOP, 0, true, false,
		    w64_static(W64_F_CHAIN_ADD, false, false, false, true) },
		{ false, 0, SPRINT_RIG_NOP, 0, false, true,
		    w64_dynamic(1, 0, 4, 2, W64_X_NONE) },
		{ false, 0, SPRINT_RIG_NOP, 0, false, true,
		    w64_dynamic(1, 1, 5, 2, W64_X_STORE_HIGH) },
	};

	return (run_steps(context, rig, steps, CM2_NITEMS(steps)));
}

/* How many of a control state's stages of each kind hold work. */
typedef struct occupancy {
	uint32_t	result, longop, drive;
	bool		pending;
} occupancy_t;

static occupancy_t
occupancy_of(const fpu_control_t *control)
{
	occupancy_t o = { 0, 0, 0, control->pending.valid };

	for (uint32_t p = 0; p < FPU_RESULT_STAGES; p++)
		o.result += control->result[p].writes != 0;
	for (uint32_t p = 0; p < FPU_LONG_STAGES; p++)
		o.longop += control->longop[p].writes != 0;
	for (uint32_t p = 0; p < FPU_DRIVE_STAGES; p++)
		o.drive += control->drive[p].valid;
	return (o);
}

/*
 * Whether the program left the work its comment names in section 0:
 * on a WTL3132 a result, a drive and a pending instruction; on a WTL3164
 * the divide, both chained multiply-adds, each one result stage, and the
 * store.
 */
static bool
program_occupies(test_context_t *context, sprint_rig_t *rig, cm2_fpu_t fpu)
{
	sprint_control_t control;
	occupancy_t o;
	bool expected;

	if (!TEST_REQUIRE(context, sprint_rig_control(rig, 0, &control),
	    "no control"))
		return (false);
	o = occupancy_of(&control.fpu);
	expected = fpu == CM2_FPU_WTL3132 ?
	    o.result >= 1 && o.drive >= 1 && o.pending :
	    o.longop == 1 && o.result == 2 && o.drive == 1;
	return (TEST_REQUIRE(context, expected, "FPU %u at the save: %u "
	    "result, %u long and %u drive stages, pending %d",
	    (unsigned)fpu, o.result, o.longop, o.drive, (int)o.pending));
}

/* The words both machines run on after the copy, until all has landed. */
static bool
fpu_continuation(test_context_t *context, sprint_rig_t *rig)
{
	bool ok = true;

	for (uint32_t i = 0; ok && i < 2; i++)
		ok = rig_fpu_word(context, rig, SPRINT_RIG_SOP, FB_WRITE_BYPASS,
		    false, false, 0) &&
		    rig_fpu_word(context, rig, SPRINT_RIG_SOP, SPRINT_RIG_SOP_FIELDS(
		    .sb_write = 1, .sb_pc = SPRINT_RIG_PC_ADD), false, false, 0);
	for (uint32_t i = 0; ok && i < 12; i++)
		ok = word(context, rig, SPRINT_RIG_NOP, 0, 0, 0);
	return (ok);
}

/*
 * With each FPU type, a machine saved with work in flight restores into
 * a fresh one that compares and digests equal, runs on as the original
 * does, and saves again as it does.
 */
static void
test_fpu_round_trip(test_context_t *context)
{
	static const cm2_fpu_t fpus[] = { CM2_FPU_WTL3132, CM2_FPU_WTL3164 };
	char text[CM2_ERROR_MESSAGE_MAX];

	for (size_t i = 0; i < CM2_NITEMS(fpus); i++) {
		sprint_rig_t original, copy;
		buffer_t saved, after_original, after_copy;
		cm2_error_t error;
		bool ran;

		if (!open_fpu_rig(context, &original, fpus[i]))
			return;
		if (!open_fpu_rig(context, &copy, fpus[i])) {
			sprint_rig_close(&original);
			return;
		}
		ran = fpus[i] == CM2_FPU_WTL3132 ?
		    wtl3132_program(context, &original) :
		    wtl3164_program(context, &original);
		if (ran)
			ran = program_occupies(context, &original, fpus[i]);
		if (ran && save(context, &original, &saved)) {
			TEST_CHECK_STATUS(context, copy_machine(&original,
			    &copy, &saved, &error), CM2_OK, &error);
			TEST_CHECK(context, !machines_differ(&original, &copy,
			    text, sizeof(text)) && digest_of(&original) ==
			    digest_of(&copy), "FPU %u: the restored copy "
			    "differs: %s", (unsigned)fpus[i], text);
			if (fpu_continuation(context, &original) &&
			    fpu_continuation(context, &copy)) {
				TEST_CHECK(context, !machines_differ(&original,
				    &copy, text, sizeof(text)), "FPU %u: the "
				    "copy ran on otherwise: %s",
				    (unsigned)fpus[i], text);
				if (save(context, &original, &after_original)) {
					if (save(context, &copy, &after_copy)) {
						TEST_CHECK(context,
						    after_original.length ==
						    after_copy.length &&
						    bcmp(after_original.bytes,
						    after_copy.bytes,
						    after_copy.length) == 0,
						    "FPU %u: the copy saved "
						    "otherwise", (unsigned)fpus[i]);
						buffer_close(&after_copy);
					}
					buffer_close(&after_original);
				}
			}
			buffer_close(&saved);
		}
		TEST_CHECK(context, strcmp(sprint_rig_stop(&original), "none") ==
		    0, "FPU %u: the program stopped: %s at %s",
		    (unsigned)fpus[i], sprint_rig_stop(&original),
		    sprint_rig_stop_action(&original));
		sprint_rig_close(&copy);
		sprint_rig_close(&original);
	}
}

/* --- Refusals ----------------------------------------------------------- */

/* The context the generated code takes for a rig's machine. */
static sprint_context_t
context_of(const sprint_rig_t *rig, const uint64_t *clocks)
{
	sprint_context_t sc;

	bzero(&sc, sizeof(sc));
	sc.version = rig->version;
	sc.fpu = rig->fpu;
	sc.nodes = rig->processors / 32;
	sc.blocks = (rig->processors + 1023) / 1024;
	sc.sections = rig->sections;
	for (uint32_t s = 0; s < rig->sections; s++)
		sc.clocks[s] = clocks[s];
	return (sc);
}

/* Where each element of a saved form starts. */
#define HEADER_BYTES	7

static size_t
control_at(const sprint_context_t *sc, uint32_t s)
{
	return (HEADER_BYTES + s * sprint_control_max_bytes(sc));
}

static size_t
block_at(const sprint_context_t *sc, uint32_t b)
{
	return (control_at(sc, sc->sections) + b * sprint_block_max_bytes(sc));
}

static size_t
node_at(const sprint_context_t *sc, uint32_t n)
{
	return (block_at(sc, sc->blocks) + n * sprint_node_max_bytes(sc));
}

/* Splice an element's encoding into a copy of a saved form at offset. */
typedef void element_encode_t(const void *element,
    const sprint_context_t *sc, const cm2_schema_writer_t *writer);

static void
encode_control(const void *element, const sprint_context_t *sc,
    const cm2_schema_writer_t *writer)
{
	sprint_control_encode(element, sc, writer);
}

static void
encode_block(const void *element, const sprint_context_t *sc,
    const cm2_schema_writer_t *writer)
{
	sprint_block_encode(element, sc, writer);
}

static void
encode_node(const void *element, const sprint_context_t *sc,
    const cm2_schema_writer_t *writer)
{
	sprint_node_encode(element, sc, writer);
}

static void
splice(const buffer_t *saved, buffer_t *altered, size_t offset,
    element_encode_t *encode, const void *element, const sprint_context_t *sc)
{
	buffer_t piece = { altered->bytes + offset, 0,
	    altered->size - offset, false };
	cm2_schema_writer_t writer = { buffer_sink, &piece };

	memcpy(altered->bytes, saved->bytes, saved->length);
	altered->length = saved->length;
	encode(element, sc, &writer);
}

/*
 * A restore of bytes into a fresh machine like rig ends with the expected
 * status, and a refusal's message contains names, the field or relation
 * it refuses.
 */
static void
check_refused(test_context_t *context, const sprint_rig_t *like,
    const uint64_t *clocks, const uint8_t *bytes, size_t length,
    cm2_status_t expected, const char *names, const char *what)
{
	sprint_rig_t fresh;
	cm2_status_t status;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, sprint_rig_open_fpu(&fresh,
	    like->processors, 64, like->sections, like->version, like->fpu,
	    context->fastpaths, &error), CM2_OK, &error))
		return;
	cm2_error_clear(&error);
	status = sprint_restore(fresh.machine.sprint, clocks, bytes, length,
	    &error);
	TEST_CHECK(context, status == expected && (names == NULL ||
	    strstr(error.message, names) != NULL), "%s: restore gave %s "
	    "(\"%s\"), expected %s naming \"%s\"", what,
	    cm2_status_name(status), error.message, cm2_status_name(expected),
	    names != NULL ? names : "");
	sprint_rig_close(&fresh);
}

/*
 * The relations of 5.5 and of the part's control, each broken once in a
 * version-1 machine of two sections whose section 1 has an address in
 * flight: how each case changes an element, and what its refusal names.
 */
static void
settled_elsewhere(sprint_control_t *control, uint64_t clock)
{
	control->settled = clock + 1;
}

static void
landing_elsewhere(sprint_control_t *control, uint64_t clock)
{
	control->ia_clock = clock + 1;
}

/* No address in flight, while every node holds one (flagged bad). */
static void
nothing_in_flight(sprint_control_t *control, uint64_t clock CM2_UNUSED)
{
	control->ia_clock = 0;
}

static void
last_word_after(sprint_control_t *control, uint64_t clock)
{
	control->last_word = clock + 1;
}

static void
facts_without_word(sprint_control_t *control, uint64_t clock CM2_UNUSED)
{
	control->last_word = 0;
	control->last_facts = SPRINT_LAST_SOP;
}

static void
transposer_d_fact(sprint_control_t *control, uint64_t clock CM2_UNUSED)
{
	control->last_facts |= SPRINT_LAST_MB_TD;
}

static void
fpu_control(sprint_control_t *control, uint64_t clock CM2_UNUSED)
{
	control->fpu.pending.valid = true;
}

static const struct {
	const char	*what;
	const char	*names;
	void		(*change)(sprint_control_t *control, uint64_t clock);
} control_cases[] = {
	{ "a control settled to another clock", "settled to another clock",
	    settled_elsewhere },
	{ "an address landing at another clock", "no run leaves",
	    landing_elsewhere },
	{ "a node's address not in flight", "has not in flight",
	    nothing_in_flight },
	{ "a last word after the clock", "after its section's clock",
	    last_word_after },
	{ "facts without a last word", "names no such word",
	    facts_without_word },
	{ "an MB write of transposer D on version 1", "transposer D",
	    transposer_d_fact },
	{ "FPU control without FPUs", "FPU control", fpu_control },
};

static void
bit_beyond_classes(sprint_block_t *block)
{
	block->written[2] |= UINT64_C(1) << (157 - 128);
}

static void
row_d_written(sprint_block_t *block)
{
	uint32_t class = SPRINT_CLASS_ROW + 3 * SPRINT_ROWS + 7;

	block->written[class / 64] |= UINT64_C(1) << (class % 64);
}

static void
pointer_d_written(sprint_block_t *block)
{
	uint32_t class = SPRINT_CLASS_POINTER + 3;

	block->written[class / 64] |= UINT64_C(1) << (class % 64);
}

static const struct {
	const char	*what;
	const char	*names;
	void		(*change)(sprint_block_t *block);
} block_cases[] = {
	{ "a written bit beyond the classes", "157", bit_beyond_classes },
	{ "a row of transposer D written on version 1", "transposer D",
	    row_d_written },
	{ "pointer D written on version 1", "transposer D",
	    pointer_d_written },
};

static void
test_mode(sprint_node_t *node)
{
	node->config |= SPRINT_CONFIG_FUNCTIONAL_TEST;
}

static void
reserved_size(sprint_node_t *node)
{
	node->config |= SPRINT_CONFIG_MEMORY_MASK;
}

static void
pointer_d(sprint_node_t *node)
{
	node->ptr[3] = 1;
}

static void
row_d(sprint_node_t *node)
{
	node->rows[3 * SPRINT_ROWS + 31] = 1;
}

static void
config_beyond_stored(sprint_node_t *node)
{
	node->config |= 0x08000;
}

static const struct {
	const char	*what;
	const char	*names;
	void		(*change)(sprint_node_t *node);
} node_cases[] = {
	{ "a test mode", "test mode", test_mode },
	{ "the reserved memory size", "reserved memory size",
	    reserved_size },
	{ "pointer D on version 1", "transposer D", pointer_d },
	{ "a row of transposer D on version 1", "transposer D", row_d },
	{ "a configuration bit beyond the stored", "config",
	    config_beyond_stored },
};

/*
 * Restore's refusals: the parameters of another machine (version,
 * nodes) as a mismatch; as invalid, a form cut short at every length up
 * to the first node and in its middle, a byte past its end, a
 * configuration bit beyond those stored, and each relation of the
 * control_cases, block_cases and node_cases tables broken once. The
 * unaltered form restores.
 */
static void
test_restore_refusals(test_context_t *context)
{
	uint64_t clocks[CM2_ARRAY_MAX_SECTIONS];
	sprint_context_t sc;
	sprint_rig_t rig;
	buffer_t saved, altered;
	sprint_control_t control;
	sprint_block_t block;
	sprint_node_t node;

	if (!open_rig(context, &rig, 2048, 2, CM2_SPRINT_VERSION_1))
		return;
	if (!largest_program(context, &rig, 0x77, 3) ||
	    !save(context, &rig, &saved)) {
		sprint_rig_close(&rig);
		return;
	}
	if (!buffer_open(context, &altered, saved.length + 1)) {
		buffer_close(&saved);
		sprint_rig_close(&rig);
		return;
	}
	clocks_of(&rig, clocks);
	sc = context_of(&rig, clocks);
	(void)sprint_rig_control(&rig, 1, &control);
	(void)sprint_rig_block(&rig, 1, &block);
	(void)sprint_rig_node(&rig, 63, &node);
	TEST_CHECK(context, control.ia_clock == clocks[1] &&
	    control.settled == clocks[1] && clocks[1] > 0, "the saved "
	    "control: an address landing at %llu, settled %llu, clock %llu",
	    (unsigned long long)control.ia_clock,
	    (unsigned long long)control.settled,
	    (unsigned long long)clocks[1]);

	check_refused(context, &rig, clocks, saved.bytes, saved.length, CM2_OK,
	    NULL, "the unaltered form");

	/* Another machine's parameters. */
	memcpy(altered.bytes, saved.bytes, saved.length);
	altered.bytes[0] ^= 1;
	check_refused(context, &rig, clocks, altered.bytes, saved.length,
	    CM2_ERR_MISMATCH, "version", "another version");
	memcpy(altered.bytes, saved.bytes, saved.length);
	altered.bytes[2] ^= 1;
	check_refused(context, &rig, clocks, altered.bytes, saved.length,
	    CM2_ERR_MISMATCH, "nodes", "another node count");

	/* Lengths. */
	for (size_t cut = 0; cut <= node_at(&sc, 0) + 1; cut += 3)
		check_refused(context, &rig, clocks, saved.bytes, cut,
		    CM2_ERR_INVALID, NULL, "a form cut short");
	check_refused(context, &rig, clocks, saved.bytes, saved.length / 2,
	    CM2_ERR_INVALID, NULL, "half the form");
	memcpy(altered.bytes, saved.bytes, saved.length);
	altered.bytes[saved.length] = 0;
	check_refused(context, &rig, clocks, altered.bytes, saved.length + 1,
	    CM2_ERR_INVALID, "longest", "a byte past the end");

	/* The control's relations, on section 1. */
	for (size_t i = 0; i < CM2_NITEMS(control_cases); i++) {
		sprint_control_t changed = control;

		control_cases[i].change(&changed, clocks[1]);
		splice(&saved, &altered, control_at(&sc, 1), encode_control,
		    &changed, &sc);
		check_refused(context, &rig, clocks, altered.bytes,
		    altered.length, CM2_ERR_INVALID, control_cases[i].names,
		    control_cases[i].what);
	}

	/* A block's bits, on block 1. */
	for (size_t i = 0; i < CM2_NITEMS(block_cases); i++) {
		sprint_block_t changed = block;

		block_cases[i].change(&changed);
		splice(&saved, &altered, block_at(&sc, 1), encode_block,
		    &changed, &sc);
		check_refused(context, &rig, clocks, altered.bytes,
		    altered.length, CM2_ERR_INVALID, block_cases[i].names,
		    block_cases[i].what);
	}

	/* A node's relations, on the last node. */
	for (size_t i = 0; i < CM2_NITEMS(node_cases); i++) {
		sprint_node_t changed = node;

		node_cases[i].change(&changed);
		splice(&saved, &altered, node_at(&sc, 63), encode_node,
		    &changed, &sc);
		check_refused(context, &rig, clocks, altered.bytes,
		    altered.length, CM2_ERR_INVALID, node_cases[i].names,
		    node_cases[i].what);
	}

	/* The splice itself changes nothing when the element is unchanged. */
	splice(&saved, &altered, node_at(&sc, 63), encode_node, &node, &sc);
	TEST_CHECK(context, bcmp(altered.bytes, saved.bytes, saved.length) ==
	    0, "re-encoding node 63 changed the form");
	check_refused(context, &rig, clocks, altered.bytes, altered.length,
	    CM2_OK, NULL, "the re-encoded form");

	buffer_close(&altered);
	buffer_close(&saved);
	sprint_rig_close(&rig);
}

/* A distinctive value for element k of node field f, nonzero in its width. */
static uint64_t
distinctive(uint32_t f, uint32_t k, const cm2_schema_field_t *field)
{
	uint64_t value = ((uint64_t)(f + 1) * UINT64_C(0x9e3779b97f4a7c15) +
	    (uint64_t)(k + 1) * UINT64_C(0xc2b2ae3d27d4eb4f)) >> 7;

	value &= field->mask;
	if (value > field->maximum)
		value = field->maximum;
	return (value != 0 ? value : 1);
}

/* Store an integer element of field->size bytes at where. */
static void
put_element(uint8_t *where, const cm2_schema_field_t *field, uint64_t value)
{
	switch (field->size) {
	case 1:
		*where = (uint8_t)value;
		break;
	case 2: {
		uint16_t v = (uint16_t)value;

		memcpy(where, &v, sizeof(v));
		break;
	}
	case 4: {
		uint32_t v = (uint32_t)value;

		memcpy(where, &v, sizeof(v));
		break;
	}
	default:
		memcpy(where, &value, sizeof(value));
		break;
	}
}

/*
 * Every field of a node survives the saved form (5.5): a node element
 * with a distinctive nonzero value in every element of every SPRINT
 * field, spliced into a saved form whose section has an address in
 * flight, restores into a fresh machine and reads back whole, and saves
 * to the same bytes. A field the gather or the scatter dropped would
 * read back zero.
 */
static void
test_every_node_field(test_context_t *context)
{
	uint64_t clocks[CM2_ARRAY_MAX_SECTIONS];
	sprint_rig_t rig, copy;
	sprint_context_t sc;
	sprint_node_t node, back;
	buffer_t saved, altered, again;
	cm2_error_t error;

	if (!open_rig(context, &rig, 64, 1, CM2_SPRINT_VERSION_2))
		return;
	if (!word(context, &rig, SPRINT_RIG_SOP,
	    SPRINT_RIG_SOP_FIELDS(.fb_read = 1, .fb_device = SPRINT_RIG_BYPASS),
	    0, 0) || !save(context, &rig, &saved)) {
		sprint_rig_close(&rig);
		return;
	}
	bzero(&node, sizeof(node));
	for (uint32_t f = 0; f < SPRINT_NODE_FIELD_COUNT; f++) {
		const cm2_schema_field_t *field = &sprint_node_fields[f];

		if (field->kind == CM2_SCHEMA_OWNER)
			continue;
		for (uint32_t k = 0; k < field->count; k++)
			put_element((uint8_t *)&node + field->offset +
			    (size_t)k * field->size, field,
			    distinctive(f, k, field));
	}
	/* A configuration no write would have stopped on. */
	node.config &= ~(SPRINT_CONFIG_FUNCTIONAL_TEST |
	    SPRINT_CONFIG_PARAMETRIC_TEST | SPRINT_CONFIG_MEMORY_MASK);
	clocks_of(&rig, clocks);
	sc = context_of(&rig, clocks);
	if (buffer_open(context, &altered, saved.length) &&
	    open_rig(context, &copy, 64, 1, CM2_SPRINT_VERSION_2)) {
		splice(&saved, &altered, node_at(&sc, 1), encode_node, &node,
		    &sc);
		TEST_CHECK_STATUS(context, copy_machine(&rig, &copy, &altered,
		    &error), CM2_OK, &error);
		(void)sprint_rig_node(&copy, 1, &back);
		TEST_CHECK(context, bcmp(&node, &back, sizeof(node)) == 0,
		    "node 1 read back otherwise than restored");
		if (save(context, &copy, &again)) {
			TEST_CHECK(context, again.length == altered.length &&
			    bcmp(again.bytes, altered.bytes,
			    altered.length) == 0, "the copy saved otherwise "
			    "than it restored");
			buffer_close(&again);
		}
		sprint_rig_close(&copy);
	}
	buffer_close(&altered);
	buffer_close(&saved);
	sprint_rig_close(&rig);
}

/* The bundles an array executed through the step, serial or parallel. */
static uint64_t
stepped_of(sprint_rig_t *rig)
{
	cm2_array_view_t view;
	cm2_array_item_t item;
	uint64_t serial = 0, parallel = 0;

	if (cm2_array_observe(rig->machine.array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK)
		return (0);
	bzero(&item, sizeof(item));
	item.kind = CM2_ARRAY_ITEM_COUNTER;
	item.field = CM2_ARRAY_COUNTER_SERIAL_BUNDLES;
	(void)cm2_array_read(&view, &item, &serial, NULL);
	item.field = CM2_ARRAY_COUNTER_PARALLEL_BUNDLES;
	(void)cm2_array_read(&view, &item, &parallel, NULL);
	return (serial + parallel);
}

/*
 * Lazy settling under idle skipping (11.1, the State row): with an
 * address in flight in every section, 1,000 idle bundles repeated
 * through cm2_array_repeat() leave, where the array skips them in
 * constant time, the state the eager run stepping each one reaches:
 * equal canonical states and digests, the same saved form and the
 * address landed; and both run on alike.
 */
static void
test_idle_skip(test_context_t *context)
{
	bool skips = cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_ARRAY_IDLE_SKIP) && cm2_fastpath_enabled(
	    context->fastpaths, CM2_FASTPATH_SPRINT_LAZY);
	char text[CM2_ERROR_MESSAGE_MAX];
	sprint_rig_t lazy, eager;
	cm2_array_issued_t issued;
	cm2_bundle_t idle;
	buffer_t lazy_form, eager_form;
	cm2_error_t error;
	sprint_node_t before, node;
	sprint_control_t flight, landed;
	cm2_error_t open_error;

	if (!open_rig(context, &lazy, 2048, 2, CM2_SPRINT_VERSION_2))
		return;
	if (!TEST_REQUIRE_STATUS(context, sprint_rig_open(&eager, 2048, 64, 2,
	    CM2_SPRINT_VERSION_2, cm2_fastpath_set_none(), &open_error),
	    CM2_OK, &open_error)) {
		sprint_rig_close(&lazy);
		return;
	}
	if (!largest_program(context, &lazy, 0x1234, 5) ||
	    !largest_program(context, &eager, 0x1234, 5))
		goto out;
	(void)sprint_rig_node(&eager, 63, &before);
	(void)sprint_rig_control(&eager, 1, &flight);
	idle = sprint_rig_bundle(&lazy, SPRINT_RIG_NOP, 0, 0, 0);
	TEST_CHECK_STATUS(context, cm2_array_repeat(lazy.machine.array, &idle,
	    1, 1000, &issued, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_array_repeat(eager.machine.array,
	    &idle, 1, 1000, &issued, &error), CM2_OK, &error);
	TEST_CHECK(context, !skips || stepped_of(&lazy) + 900 <
	    stepped_of(&eager), "the array stepped %llu bundles with skipping "
	    "and %llu without", (unsigned long long)stepped_of(&lazy),
	    (unsigned long long)stepped_of(&eager));
	TEST_CHECK(context, !machines_differ(&lazy, &eager, text,
	    sizeof(text)) && digest_of(&lazy) == digest_of(&eager),
	    "after the idle bundles: %s", text);
	if (save(context, &lazy, &lazy_form)) {
		if (save(context, &eager, &eager_form)) {
			TEST_CHECK(context, lazy_form.length ==
			    eager_form.length && bcmp(lazy_form.bytes,
			    eager_form.bytes, lazy_form.length) == 0,
			    "the saved forms differ");
			buffer_close(&eager_form);
		}
		buffer_close(&lazy_form);
	}
	(void)sprint_rig_node(&lazy, 63, &node);
	(void)sprint_rig_control(&lazy, 1, &landed);
	TEST_CHECK(context, flight.ia_clock != 0 && landed.ia_clock == 0 &&
	    node.ras_cas == before.ia_addr && node.ras_cas_flags ==
	    before.ia_flags && node.ia_addr == 0 && node.ia_flags == 0,
	    "the address 0x%05x in flight, due at %llu, landed as 0x%05x, "
	    "with 0x%05x in flight due at %llu", before.ia_addr,
	    (unsigned long long)flight.ia_clock, node.ras_cas, node.ia_addr,
	    (unsigned long long)landed.ia_clock);
	if (continuation(context, &lazy) && continuation(context, &eager))
		TEST_CHECK(context, !machines_differ(&lazy, &eager, text,
		    sizeof(text)), "the runs went on otherwise: %s", text);
out:
	sprint_rig_close(&lazy);
	sprint_rig_close(&eager);
}

/*
 * The part's own guard on time (design-sprint-fpu.md 6.8): a part
 * restored with clocks ahead of its array's, as the array's restore
 * never passes, holds an address in flight landing after the next
 * word's clock. That word fails the array, naming the clock that went
 * back, and writes nothing out of place.
 */
static void
test_part_ahead_of_array(test_context_t *context)
{
	uint64_t clocks[CM2_ARRAY_MAX_SECTIONS];
	sprint_rig_t original, behind;
	buffer_t saved;
	cm2_error_t error;
	cm2_status_t status;

	if (!open_rig(context, &original, 64, 1, CM2_SPRINT_VERSION_2))
		return;
	if (!word(context, &original, SPRINT_RIG_NOP, 0, 0, 0) ||
	    !word(context, &original, SPRINT_RIG_SOP,
	    SPRINT_RIG_SOP_FIELDS(.fb_read = 1, .fb_device = SPRINT_RIG_BYPASS),
	    0, 0) || !save(context, &original, &saved)) {
		sprint_rig_close(&original);
		return;
	}
	clocks_of(&original, clocks);
	if (open_rig(context, &behind, 64, 1, CM2_SPRINT_VERSION_2)) {
		TEST_CHECK_STATUS(context, sprint_restore(behind.machine.sprint,
		    clocks, saved.bytes, saved.length, &error), CM2_OK, &error);
		cm2_error_clear(&error);
		status = sprint_rig_word(&behind, SPRINT_RIG_SOP,
		    SPRINT_RIG_SOP_FIELDS(.fb_read = 1,
		    .fb_device = SPRINT_RIG_BYPASS), 0, 0, &error);
		TEST_CHECK(context, status == CM2_ERR_INTERNAL &&
		    strstr(error.message, "went back") != NULL &&
		    cm2_array_run_state(behind.machine.array) ==
		    CM2_ARRAY_FAILED, "a word behind the part: %s (\"%s\")",
		    cm2_status_name(status), error.message);
		sprint_rig_close(&behind);
	}
	buffer_close(&saved);
	sprint_rig_close(&original);
}

/*
 * A class an FPU's section has not written reads 0 (fpu-power-up-zero),
 * so a restore refuses a saved form whose unwritten classes hold
 * values: a latch, and in a node a register (WTL3132) or a status
 * register (WTL3164), each set on a machine saved at power-up. The
 * unaltered form restores.
 */
static void
test_fpu_unwritten_refusals(test_context_t *context)
{
	static const cm2_fpu_t fpus[] = { CM2_FPU_WTL3132, CM2_FPU_WTL3164 };

	for (size_t i = 0; i < CM2_NITEMS(fpus); i++) {
		uint64_t clocks[CM2_ARRAY_MAX_SECTIONS];
		buffer_t saved, altered;
		sprint_control_t control;
		sprint_context_t sc;
		sprint_node_t node;
		sprint_rig_t rig;

		if (!open_fpu_rig(context, &rig, fpus[i]))
			return;
		if (!save(context, &rig, &saved)) {
			sprint_rig_close(&rig);
			return;
		}
		if (!buffer_open(context, &altered, saved.length + 1)) {
			buffer_close(&saved);
			sprint_rig_close(&rig);
			return;
		}
		clocks_of(&rig, clocks);
		sc = context_of(&rig, clocks);
		check_refused(context, &rig, clocks, saved.bytes, saved.length,
		    CM2_OK, NULL, "the unaltered form");

		if (TEST_REQUIRE(context, sprint_rig_control(&rig, 0,
		    &control), "no control")) {
			control.fpu.static_latch = 1;
			splice(&saved, &altered, control_at(&sc, 0),
			    encode_control, &control, &sc);
			check_refused(context, &rig, clocks, altered.bytes,
			    saved.length, CM2_ERR_INVALID, "a latch holds",
			    "an unwritten static latch");
		}
		if (TEST_REQUIRE(context, sprint_rig_node(&rig, 1, &node),
		    "no node")) {
			if (fpus[i] == CM2_FPU_WTL3132)
				node.wtl3132[0].reg[5] = 0x3f800000;
			else
				node.wtl3164[0].sr[4] = 1;
			splice(&saved, &altered, node_at(&sc, 1), encode_node,
			    &node, &sc);
			check_refused(context, &rig, clocks, altered.bytes,
			    saved.length, CM2_ERR_INVALID, "has not written",
			    "an unwritten node class");
		}
		buffer_close(&altered);
		buffer_close(&saved);
		sprint_rig_close(&rig);
	}
}

static const test_case_t cases[] = {
	TEST_CASE(test_largest_round_trip),
	TEST_CASE(test_saved_sizes),
	TEST_CASE(test_power_up_round_trip),
	TEST_CASE(test_fpu_round_trip),
	TEST_CASE(test_restore_refusals),
	TEST_CASE(test_fpu_unwritten_refusals),
	TEST_CASE(test_part_ahead_of_array),
	TEST_CASE(test_every_node_field),
	TEST_CASE(test_idle_skip),
};

int
main(void)
{
	return (test_main("sprint_state", cases, CM2_NITEMS(cases)));
}

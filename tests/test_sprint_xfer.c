/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * SPRINT's transfers through the array (docs/design-sprint-fpu.md 6.3,
 * 6.4), on a 64-processor machine of two nodes under each fast-path set:
 * every device written from and read onto the memory bus and the float
 * bus, against the table of 6.3; pointer controls; conditional FB
 * writes; status capture and its slices; LBL and LBH; each SPRINT-RUG
 * register's write mask and read value on both versions, with MB-ENABLE
 * both ways; the register-4 stop; the adjacent-word records; and the
 * largest SOP, which fills the effect table. Expected values are worked
 * out here from the design, not from the part's code.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/inference.h>

#include "array/array_tables.h"
#include "sprint/sprint_impl.h"
#include "support/sprint_rig.h"

#include "harness.h"

#define NODES		2
#define WE_BOTH		1	/* the write enable that writes both halves */

static bool
open_rig(test_context_t *context, sprint_rig_t *rig, cm2_sprint_t version)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_open(rig, 64, 64, 1,
	    version, context->fastpaths, &error), CM2_OK, &error));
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
sop(test_context_t *context, sprint_rig_t *rig, uint16_t instr,
    uint32_t maddr, uint8_t we_cntl)
{
	return (word(context, rig, SPRINT_RIG_SOP, instr, maddr, we_cntl));
}

/* Store a node's word at a row, as sprint_rig_store() does; reported. */
static bool
store(test_context_t *context, sprint_rig_t *rig, uint32_t node,
    uint32_t row, uint32_t word, uint8_t flips_lo, uint8_t flips_hi)
{
	return (TEST_REQUIRE(context, sprint_rig_store(rig, node, row, word,
	    flips_lo, flips_hi), "store node %u row %u", node, row));
}

static bool
load_bypass(test_context_t *context, sprint_rig_t *rig, uint32_t value)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_load_bypass(rig, value,
	    &error), CM2_OK, &error));
}

static bool
read_register(test_context_t *context, sprint_rig_t *rig, uint32_t reg)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_read_register(rig, reg,
	    &error), CM2_OK, &error));
}

static bool
write_register(test_context_t *context, sprint_rig_t *rig, uint32_t reg,
    uint32_t value)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_write_register(rig, reg,
	    value, &error), CM2_OK, &error));
}

static sprint_node_t
node_of(sprint_rig_t *rig, uint32_t n)
{
	sprint_node_t node;

	(void)sprint_rig_node(rig, n, &node);
	return (node);
}

/* Register 5's word for pointers A to D (6.4). */
static uint32_t
pointers(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
	return (a | b << 5 | c << 10 | d << 15);
}

/* Node n's word in a test's memory row: distinct per node and row. */
static uint32_t
pattern(uint32_t n, uint32_t row)
{
	return (UINT32_C(0x9e3779b9) * (row + 1) ^ (n + 1) * UINT32_C(0x0101));
}

/* Store pattern(n, row) in every node at a row. */
static bool
store_pattern(test_context_t *context, sprint_rig_t *rig, uint32_t row)
{
	for (uint32_t n = 0; n < NODES; n++) {
		if (!TEST_REQUIRE(context, sprint_rig_store(rig, n, row,
		    pattern(n, row), 0, 0), "store row %u", row))
			return (false);
	}
	return (true);
}

/* Bit p of each row: what a column read at pointer p drives (6.3). */
static uint32_t
column(const uint32_t *rows, uint32_t p)
{
	uint32_t word = 0;

	for (uint32_t r = 0; r < 32; r++)
		word |= ((rows[r] >> p) & 1) << r;
	return (word);
}

/*
 * Fill transposer t's 32 rows with memory rows 0 to 31 by MB writes that
 * post-add its pointer, which leaves it where it began.
 */
static bool
fill_transposer(test_context_t *context, sprint_rig_t *rig, uint32_t device)
{
	for (uint32_t r = 0; r < 32; r++) {
		if (!store_pattern(context, rig, r) ||
		    !sop(context, rig,
		    SPRINT_RIG_SOP_FIELDS(.mb_device = device,
		    .mb_pc = SPRINT_RIG_PC_ADD), r, 0))
			return (false);
	}
	return (true);
}

/*
 * MB writes (6.3): the memory word lands in the bypass, the condition
 * register, row p of a transposer, slice p of the status transposer for
 * p below 13, and nowhere for the sink or for a slice of 13 or more
 * [ARC61 tape 2, cm-optional
 * defs/beta/f6101/sprint-chip-specification.sbin4, the device access
 * table; CMIS pp. 8, 9, 27, 37-38; P547 cols. 6-7].
 */
static void
test_mb_write(test_context_t *context)
{
	static const uint32_t devices[] = {
		SPRINT_RIG_BYPASS, SPRINT_RIG_CONDITION, SPRINT_RIG_TA,
		SPRINT_RIG_TB, SPRINT_RIG_TC, SPRINT_RIG_TD, SPRINT_RIG_STATUS,
		SPRINT_RIG_SINK,
	};
	const uint32_t p[4] = { 3, 7, 11, 31 };

	for (size_t i = 0; i < CM2_NITEMS(devices); i++) {
		sprint_rig_t rig;

		if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
			return;
		if (!write_register(context, &rig, 5, pointers(p[0], p[1], p[2],
		    p[3])) || !write_register(context, &rig, 6, 4) ||
		    !store_pattern(context, &rig, 5) ||
		    !sop(context, &rig,
		    SPRINT_RIG_SOP_FIELDS(.mb_device = devices[i]), 5, 0)) {
			sprint_rig_close(&rig);
			return;
		}
		/* The bypass holds 4, the last register value loaded. */
		for (uint32_t n = 0; n < NODES; n++) {
			sprint_node_t node = node_of(&rig, n);
			uint32_t w = pattern(n, 5), d;
			uint32_t bypass = 4, condition = 0, slice = 0;
			uint32_t row[4] = { 0, 0, 0, 0 };

			switch (devices[i]) {
			case SPRINT_RIG_BYPASS:
				bypass = w;
				break;
			case SPRINT_RIG_CONDITION:
				condition = w;
				break;
			case SPRINT_RIG_STATUS:
				slice = w;
				break;
			case SPRINT_RIG_SINK:
				break;
			default:
				row[devices[i] - SPRINT_RIG_TA] = w;
				break;
			}
			d = 0;
			while (d < 4 && node.rows[d * 32 + p[d]] == row[d])
				d++;
			TEST_CHECK(context, node.bypass == bypass &&
			    node.condition == condition &&
			    node.slices[4] == slice && d == 4 &&
			    node.status == 0, "device %u node %u: bypass "
			    "0x%08x, condition 0x%08x, slice 0x%08x, rows "
			    "%08x %08x %08x %08x; status 0x%x", devices[i], n,
			    node.bypass, node.condition, node.slices[4],
			    node.rows[p[0]], node.rows[32 + p[1]],
			    node.rows[64 + p[2]], node.rows[96 + p[3]],
			    node.status);
		}
		sprint_rig_close(&rig);
	}

	/* Slice 13 and above take no write. */
	{
		sprint_rig_t rig;
		sprint_node_t node;
		bool zero = true;

		if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
			return;
		(void)write_register(context, &rig, 6, 13);
		(void)store_pattern(context, &rig, 2);
		(void)sop(context, &rig,
		    SPRINT_RIG_SOP_FIELDS(.mb_device = SPRINT_RIG_STATUS), 2,
		    0);
		node = node_of(&rig, 0);
		for (uint32_t j = 0; j < 13; j++)
			zero = zero && node.slices[j] == 0;
		TEST_CHECK(context, zero, "an MB write at slice 13 wrote a "
		    "slice");
		sprint_rig_close(&rig);
	}
}

/*
 * MB reads (6.3, 6.7): each device's word drives the lanes, and a write
 * enable stores it with the chips' ECC check bits in each half
 * (sprint-check-bits): the sink transposer A's pointer, zero-extended
 * (sprint-sink-device); the bypass; slice p, 0 for p of 13 or more
 * (sprint-status-slices); a transposer's column p; the condition
 * register.
 */
static void
test_mb_read(test_context_t *context)
{
	static const uint32_t devices[] = {
		SPRINT_RIG_SINK, SPRINT_RIG_BYPASS, SPRINT_RIG_STATUS,
		SPRINT_RIG_TA, SPRINT_RIG_TD, SPRINT_RIG_CONDITION,
	};

	for (size_t i = 0; i < CM2_NITEMS(devices); i++) {
		uint32_t device = devices[i];

		for (uint32_t slice = 9; slice <= 17; slice += 8) {
			sprint_rig_t rig;
			bool ok;

			if (device != SPRINT_RIG_STATUS && slice != 9)
				continue;
			if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
				return;
			ok = device == SPRINT_RIG_TA || device == SPRINT_RIG_TD ?
			    fill_transposer(context, &rig, device) : true;
			ok = ok && write_register(context, &rig, 5,
			    pointers(19, 0, 0, 22)) &&
			    store_pattern(context, &rig, 40) &&
			    write_register(context, &rig, 6, 9) &&
			    sop(context, &rig,
			    SPRINT_RIG_SOP_FIELDS(.mb_device = SPRINT_RIG_STATUS), 40, 0) &&
			    write_register(context, &rig, 6, slice) &&
			    sop(context, &rig,
			    SPRINT_RIG_SOP_FIELDS(.mb_device = SPRINT_RIG_BYPASS), 40, 0) &&
			    sop(context, &rig,
			    SPRINT_RIG_SOP_FIELDS(.mb_device = SPRINT_RIG_CONDITION), 40, 0) &&
			    sop(context, &rig,
			    SPRINT_RIG_SOP_FIELDS(.mb_read = 1,
			    .mb_device = device), 50, WE_BOTH);
			if (!ok) {
				sprint_rig_close(&rig);
				return;
			}
			for (uint32_t n = 0; n < NODES; n++) {
				sprint_node_t node = node_of(&rig, n);
				uint32_t expected, got;
				uint32_t rows[32];

				for (uint32_t r = 0; r < 32; r++)
					rows[r] = pattern(n, r);
				switch (device) {
				case SPRINT_RIG_SINK:
					expected = 19;
					break;
				case SPRINT_RIG_STATUS:
					expected = slice < 13 ? pattern(n, 40) :
					    0;
					break;
				case SPRINT_RIG_TA:
					expected = column(rows, 19);
					break;
				case SPRINT_RIG_TD:
					expected = column(rows, 22);
					break;
				default:
					expected = pattern(n, 40);
					break;
				}
				got = sprint_rig_memory(&rig, n, 50);
				TEST_CHECK(context, got == expected &&
				    sprint_rig_check(&rig, 2 * n, 50) ==
				    ecc_check_bits((uint16_t)expected) &&
				    sprint_rig_check(&rig, 2 * n + 1, 50) ==
				    ecc_check_bits((uint16_t)(expected >> 16)) &&
				    node.bypass == pattern(n, 40),
				    "device %u slice %u node %u: stored 0x%08x, "
				    "expected 0x%08x", device, slice, n, got,
				    expected);
			}
			TEST_CHECK(context, sprint_rig_recorded(&rig,
			    CM2_INFERENCE_SPRINT_CHECK_BITS) &&
			    sprint_rig_recorded(&rig,
			    CM2_INFERENCE_SPRINT_SINK_DEVICE) ==
			    (device == SPRINT_RIG_SINK) &&
			    sprint_rig_recorded(&rig,
			    CM2_INFERENCE_SPRINT_STATUS_SLICES) ==
			    (slice >= 13), "device %u slice %u: the records",
			    device, slice);
			TEST_CHECK(context, strcmp(sprint_rig_stop(&rig),
			    "none") == 0, "device %u: stopped with %s", device,
			    sprint_rig_stop(&rig));
			sprint_rig_close(&rig);
		}
	}
}

/*
 * FB writes on a machine without FPUs (6.3, 6.6): the bypass and a
 * transposer's row p take the undriven bus, all ones
 * (float-bus-undriven-ones); with configuration bit 17 and a 0
 * condition bit at p, the row takes the companion's column at the
 * companion's pointer instead. The pointer control moves the
 * transposer's pointer and its companion's. FB transfers of the status
 * transposer and the condition register do nothing (sprint-fb-no-path);
 * an FB write of the sink moves only transposer A's pointer.
 */
static void
test_fb_write(test_context_t *context)
{
	sprint_rig_t rig;
	sprint_node_t node;

	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
		return;
	(void)sop(context, &rig,
	    SPRINT_RIG_SOP_FIELDS(.fb_device = SPRINT_RIG_BYPASS), 0, 0);
	node = node_of(&rig, 1);
	TEST_CHECK(context, node.bypass == UINT32_MAX && sprint_rig_recorded(
	    &rig, CM2_INFERENCE_FLOAT_BUS_UNDRIVEN_ONES), "an FB write of the "
	    "bypass left 0x%08x", node.bypass);
	sprint_rig_close(&rig);

	/*
	 * Node 0's condition bits all 0, node 1's all 1, under bit 17: node 0
	 * takes C's column at C's pointer, node 1 the bus.
	 */
	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
		return;
	if (fill_transposer(context, &rig, SPRINT_RIG_TC) &&
	    sprint_rig_store(&rig, 0, 60, 0, 0, 0) &&
	    sprint_rig_store(&rig, 1, 60, UINT32_MAX, 0, 0) &&
	    sop(context, &rig,
	    SPRINT_RIG_SOP_FIELDS(.mb_device = SPRINT_RIG_CONDITION), 60, 0) &&
	    write_register(context, &rig, 5, pointers(6, 0, 13, 0)) &&
	    write_register(context, &rig, 4, 0x20000) &&
	    sop(context, &rig, SPRINT_RIG_SOP_FIELDS(.fb_device = SPRINT_RIG_TA,
	    .fb_pc = SPRINT_RIG_PC_ADD), 0, 0)) {
		uint32_t rows[32];

		for (uint32_t r = 0; r < 32; r++)
			rows[r] = pattern(0, r);
		node = node_of(&rig, 0);
		TEST_CHECK(context, node.rows[6] == column(rows, 13) &&
		    node.ptr[0] == 7 && node.ptr[2] == 14 && node.ptr[1] == 0,
		    "node 0: row 6 of A 0x%08x, expected C's column 0x%08x; "
		    "pointers %u %u %u", node.rows[6], column(rows, 13),
		    node.ptr[0], node.ptr[1], node.ptr[2]);
		node = node_of(&rig, 1);
		TEST_CHECK(context, node.rows[6] == UINT32_MAX &&
		    node.ptr[0] == 7 && node.ptr[2] == 14, "node 1: row 6 of A "
		    "0x%08x", node.rows[6]);
	}
	sprint_rig_close(&rig);

	/* No path; the sink. */
	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
		return;
	(void)write_register(context, &rig, 5, pointers(4, 4, 4, 4));
	(void)write_register(context, &rig, 6, 4);
	(void)sop(context, &rig,
	    SPRINT_RIG_SOP_FIELDS(.fb_device = SPRINT_RIG_STATUS,
	    .fb_pc = SPRINT_RIG_PC_ADD), 0, 0);
	(void)sop(context, &rig,
	    SPRINT_RIG_SOP_FIELDS(.fb_device = SPRINT_RIG_CONDITION,
	    .fb_pc = SPRINT_RIG_PC_CLEAR), 0, 0);
	node = node_of(&rig, 0);
	TEST_CHECK(context, node.status_ptr == 4 && node.condition == 0 &&
	    node.slices[4] == 0 && sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_FB_NO_PATH) && sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_POINTERLESS_PC), "FB transfers without a "
	    "path changed the state");
	(void)sop(context, &rig,
	    SPRINT_RIG_SOP_FIELDS(.fb_device = SPRINT_RIG_SINK,
	    .fb_pc = SPRINT_RIG_PC_ADD), 0, 0);
	node = node_of(&rig, 0);
	TEST_CHECK(context, node.ptr[0] == 5 && node.ptr[1] == 4 &&
	    node.ptr[2] == 4 && node.ptr[3] == 4 && node.bypass == 4,
	    "an FB write of the sink moved pointers %u %u %u %u",
	    node.ptr[0], node.ptr[1], node.ptr[2], node.ptr[3]);
	sprint_rig_close(&rig);
}

/*
 * Pointer controls (6.3) [ARC61 tape 2, cm-optional
 * diagnostics/sprint/f6100/pointer-tests.sbin4]: post-add wraps from 31
 * to 0, post-clear sets 0; an MB transfer and an FB read move only their
 * own transposer's pointer; the sink's control moves A's; SB-PC moves
 * the status pointer; the bypass has no pointer.
 */
static void
test_pointer_controls(test_context_t *context)
{
	sprint_rig_t rig;
	sprint_node_t node;

	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
		return;
	(void)write_register(context, &rig, 5, pointers(31, 9, 20, 3));
	(void)write_register(context, &rig, 6, 31);
	(void)sop(context, &rig, SPRINT_RIG_SOP_FIELDS(.mb_read = 1,
	    .mb_device = SPRINT_RIG_TA, .mb_pc = SPRINT_RIG_PC_ADD,
	    .sb_pc = SPRINT_RIG_PC_ADD), 0, 0);
	node = node_of(&rig, 1);
	TEST_CHECK(context, node.ptr[0] == 0 && node.ptr[2] == 20 &&
	    node.status_ptr == 0, "post-add from 31: A %u, C %u, status %u",
	    node.ptr[0], node.ptr[2], node.status_ptr);
	(void)sop(context, &rig, SPRINT_RIG_SOP_FIELDS(.fb_read = 1,
	    .fb_device = SPRINT_RIG_TB, .fb_pc = SPRINT_RIG_PC_CLEAR), 0, 0);
	node = node_of(&rig, 1);
	TEST_CHECK(context, node.ptr[1] == 0 && node.ptr[3] == 3,
	    "an FB read with post-clear: B %u, D %u", node.ptr[1],
	    node.ptr[3]);
	(void)sop(context, &rig, SPRINT_RIG_SOP_FIELDS(.mb_read = 1,
	    .mb_device = SPRINT_RIG_SINK, .mb_pc = SPRINT_RIG_PC_ADD), 0, 0);
	(void)sop(context, &rig, SPRINT_RIG_SOP_FIELDS(.mb_read = 1,
	    .mb_device = SPRINT_RIG_BYPASS, .mb_pc = SPRINT_RIG_PC_ADD), 0, 0);
	node = node_of(&rig, 1);
	TEST_CHECK(context, node.ptr[0] == 1 && node.ptr[1] == 0 &&
	    node.ptr[2] == 20 && node.ptr[3] == 3 && sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_POINTERLESS_PC), "the sink's control: "
	    "pointers %u %u %u %u", node.ptr[0], node.ptr[1], node.ptr[2],
	    node.ptr[3]);
	sprint_rig_close(&rig);
}

/*
 * Status capture (6.3, 6.6): SB-WE sets bit p of every slice j below 13
 * to status line j, all 0 on a node without an FPU, and SB-PC then moves
 * the status pointer. A read of a captured slice records
 * fpu-absent-inputs for lines 0 to 4 and sprint-decoded-status for
 * lines 5 to 12.
 */
static void
test_capture(test_context_t *context)
{
	sprint_rig_t rig;
	sprint_node_t node;
	bool ok = true;

	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
		return;
	(void)write_register(context, &rig, 6, 0);
	(void)store(context, &rig, 0, 1, UINT32_MAX, 0, 0);
	(void)store(context, &rig, 1, 1, UINT32_MAX, 0, 0);
	for (uint32_t j = 0; j < 13; j++)
		(void)sop(context, &rig,
		    SPRINT_RIG_SOP_FIELDS(.mb_device = SPRINT_RIG_STATUS,
		    .mb_pc = SPRINT_RIG_PC_ADD), 1, 0);
	(void)write_register(context, &rig, 6, 5);
	(void)sop(context, &rig, SPRINT_RIG_SOP_FIELDS(.sb_write = 1,
	    .sb_pc = SPRINT_RIG_PC_ADD), 0, 0);
	node = node_of(&rig, 1);
	for (uint32_t j = 0; j < 13; j++)
		ok = ok && node.slices[j] == ~(UINT32_C(1) << 5);
	TEST_CHECK(context, ok && node.status_ptr == 6 && node.status == 0,
	    "a capture at 5: slice 0 0x%08x, status pointer %u",
	    node.slices[0], node.status_ptr);
	TEST_CHECK(context, !sprint_rig_recorded(&rig,
	    CM2_INFERENCE_FPU_ABSENT_INPUTS), "a capture alone recorded "
	    "fpu-absent-inputs");
	(void)write_register(context, &rig, 6, 2);
	(void)sop(context, &rig, SPRINT_RIG_SOP_FIELDS(.mb_read = 1,
	    .mb_device = SPRINT_RIG_STATUS), 3, WE_BOTH);
	TEST_CHECK(context, sprint_rig_recorded(&rig,
	    CM2_INFERENCE_FPU_ABSENT_INPUTS) && !sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_DECODED_STATUS), "slice 2 read after a "
	    "capture: the records");
	(void)write_register(context, &rig, 6, 7);
	(void)sop(context, &rig, SPRINT_RIG_SOP_FIELDS(.mb_read = 1,
	    .mb_device = SPRINT_RIG_STATUS), 3, WE_BOTH);
	TEST_CHECK(context, sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_DECODED_STATUS), "slice 7 read after a "
	    "capture recorded no sprint-decoded-status");
	sprint_rig_close(&rig);
}

/*
 * LBL and LBH load one half of the bypass and keep the other (6.4)
 * [ARC61 tape 2, cm-optional
 * paris/hardware/sprint/f6100/transposer-utils-uc.lisp, the constant
 * routine; P547 col. 7].
 */
static void
test_load_bypass(test_context_t *context)
{
	sprint_rig_t rig;

	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_1))
		return;
	(void)word(context, &rig, SPRINT_RIG_LBL, 0x1234, 0, 0);
	TEST_CHECK(context, node_of(&rig, 0).bypass == 0x00001234,
	    "LBL left 0x%08x", node_of(&rig, 0).bypass);
	(void)word(context, &rig, SPRINT_RIG_LBH, 0xabcd, 0, 0);
	TEST_CHECK(context, node_of(&rig, 1).bypass == 0xabcd1234,
	    "LBH left 0x%08x", node_of(&rig, 1).bypass);
	(void)word(context, &rig, SPRINT_RIG_LBL, 0x5678, 0, 0);
	TEST_CHECK(context, node_of(&rig, 0).bypass == 0xabcd5678,
	    "the second LBL left 0x%08x", node_of(&rig, 0).bypass);
	sprint_rig_close(&rig);
}

/*
 * Each SPRINT-RUG register (6.4) written from a bypass of all ones but
 * the bits register 4 must not set, and read back: the value under the
 * register's write mask [ARC61 tape 2, cm-optional
 * defs/beta/f6101/interpret-rug.lisp], register 4 with the serial
 * number in bits 15:12
 * (sprint-serial-number), register 5 on version 1 without pointer D
 * (sprint-version-1), registers 8 and 9 as written
 * (sprint-fb-registers), register 7 as written, and a nonzero write of
 * register 3 recorded (sprint-status-write).
 */
static void
test_rug_registers(test_context_t *context)
{
	static const uint32_t masks[2][10] = {
		{ 0xfffff, 0xfffff, 0xfffff, 0x3ffff, 0x70fff, 0x07fff, 0x1f,
		    0xfffff, 0xffff, 0xffff },
		{ 0xfffff, 0xfffff, 0xfffff, 0x3ffff, 0x70fff, 0xfffff, 0x1f,
		    0xfffff, 0xffff, 0xffff },
	};
	/* Bits 10:9 clear, memory size 2 in bits 8:7. */
	const uint32_t written = 0xfffff97f;

	for (uint32_t v = 0; v < 2; v++) {
		for (uint32_t reg = 0; reg < 10; reg++) {
			sprint_rig_t rig;
			uint32_t expected = written & masks[v][reg];
			cm2_error_t error;
			sprint_node_t node;

			if (reg == 4)
				expected |= v << 12;
			if (!open_rig(context, &rig, (cm2_sprint_t)v))
				return;
			(void)write_register(context, &rig, reg, written);
			(void)load_bypass(context, &rig, 0);
			(void)TEST_CHECK_STATUS(context,
			    sprint_rig_read_register(&rig, reg, &error), CM2_OK,
			    &error);
			node = node_of(&rig, 1);
			TEST_CHECK(context, node.bypass == expected,
			    "version %u register %u read 0x%05x, expected "
			    "0x%05x", v + 1, reg, node.bypass, expected);
			TEST_CHECK(context, sprint_rig_recorded(&rig,
			    CM2_INFERENCE_SPRINT_SERIAL_NUMBER) == (reg == 4) &&
			    sprint_rig_recorded(&rig,
			    CM2_INFERENCE_SPRINT_VERSION_1) ==
			    (reg == 5 && v == 0) && sprint_rig_recorded(&rig,
			    CM2_INFERENCE_SPRINT_FB_REGISTERS) ==
			    (reg == 8 || reg == 9) && sprint_rig_recorded(&rig,
			    CM2_INFERENCE_SPRINT_STATUS_WRITE) == (reg == 3),
			    "version %u register %u: the records", v + 1, reg);
			TEST_CHECK(context, strcmp(sprint_rig_stop(&rig),
			    "none") == 0, "version %u register %u: stopped "
			    "with %s", v + 1, reg, sprint_rig_stop(&rig));
			sprint_rig_close(&rig);
		}
	}
}

/*
 * A SPRINT-RUG read clears bypass bits 31:20, recording
 * sprint-rug-read-high where some node's were set (6.4); with MB-ENABLE
 * it drives the old bypass onto the lanes. A write with MB-ENABLE gives
 * the register the old bypass and the bypass the memory word [ARC61
 * tape 2, cm-optional cmis/uc/f6101/mi-sprint.lisp,
 * paris/hardware/sprint/f6100/diag-rug-accessors.lisp; VAS87 pp. 9,
 * 13].
 */
static void
test_rug_mb_enable(test_context_t *context)
{
	sprint_rig_t rig;
	sprint_node_t node;

	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
		return;
	(void)write_register(context, &rig, 1, 0x12345);
	(void)read_register(context, &rig, 2);
	TEST_CHECK(context, !sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_RUG_READ_HIGH), "a read over a bypass whose "
	    "bits 31:20 were clear recorded sprint-rug-read-high");
	(void)load_bypass(context, &rig, 0xfed00042);
	(void)word(context, &rig, SPRINT_RIG_RUG, sprint_rig_rug(true, 1, true),
	    7, WE_BOTH);
	node = node_of(&rig, 0);
	TEST_CHECK(context, node.bypass == 0x12345 &&
	    sprint_rig_memory(&rig, 0, 7) == 0xfed00042 &&
	    sprint_rig_recorded(&rig, CM2_INFERENCE_SPRINT_RUG_READ_HIGH),
	    "a read with MB-ENABLE: bypass 0x%08x, memory 0x%08x",
	    node.bypass, sprint_rig_memory(&rig, 0, 7));

	(void)store_pattern(context, &rig, 8);
	(void)load_bypass(context, &rig, 0x000abcde);
	(void)word(context, &rig, SPRINT_RIG_RUG, sprint_rig_rug(false, 0,
	    true), 8, 0);
	node = node_of(&rig, 1);
	TEST_CHECK(context, node.vp_base == 0xabcde &&
	    node.bypass == pattern(1, 8) && node.status == 0,
	    "a write with MB-ENABLE: VP-BASE 0x%05x, bypass 0x%08x",
	    node.vp_base, node.bypass);
	sprint_rig_close(&rig);
}

/*
 * A register-4 value that sets a test mode or memory size 3 stops as
 * part-unmodeled, naming the register (6.4); other values do not.
 */
static void
test_register_4_stop(test_context_t *context)
{
	static const struct {
		uint32_t	value;
		bool		stops;
	} cases[] = {
		{ 0x00200, true }, { 0x00400, true }, { 0x00180, true },
		{ 0x7097f, false }, { 0x00100, false },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		sprint_rig_t rig;
		sprint_node_t node;
		cm2_error_t error;

		if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
			return;
		(void)sprint_rig_write_register(&rig, 4, cases[i].value,
		    &error);
		node = node_of(&rig, 0);
		if (cases[i].stops)
			TEST_CHECK(context, strcmp(sprint_rig_stop(&rig),
			    "part-unmodeled") == 0 && strcmp(
			    sprint_rig_stop_action(&rig),
			    "sprint-rug-write register 4") == 0 &&
			    node.config == 0, "0x%05x: stop %s, action %s, "
			    "configuration 0x%05x", cases[i].value,
			    sprint_rig_stop(&rig), sprint_rig_stop_action(&rig),
			    node.config);
		else
			TEST_CHECK(context, strcmp(sprint_rig_stop(&rig),
			    "none") == 0 && node.config == cases[i].value,
			    "0x%05x: stop %s, configuration 0x%05x",
			    cases[i].value, sprint_rig_stop(&rig), node.config);
		sprint_rig_close(&rig);
	}
}

/*
 * The adjacent-word records (6.3, 6.4): sprint-turnaround for a read of
 * a transposer in the word after an MB write of it, a conditional FB
 * write after an MB write of the condition register, an SOP after a
 * SPRINT-RUG write and a register-4 write after an SOP; never when a
 * clocked bundle without a SPRINT word lies between.
 */
static void
test_turnaround(test_context_t *context)
{
	enum { MB_WRITE_TA, MB_WRITE_COND, RUG_WRITE, SOP_WORD };
	enum { MB_READ_TA, FB_WRITE_TA, SOP_AFTER, REGISTER_4_WRITE };
	static const struct {
		const char	*what;
		int		 first;
		bool		 gap;
		int		 second;
		bool		 records;
	} cases[] = {
		{ "MB read of A after an MB write of A", MB_WRITE_TA, false,
		    MB_READ_TA, true },
		{ "the same with a bundle between", MB_WRITE_TA, true,
		    MB_READ_TA, false },
		{ "a conditional FB write after an MB write of the condition "
		    "register", MB_WRITE_COND, false, FB_WRITE_TA, true },
		{ "an SOP after a SPRINT-RUG write", RUG_WRITE, false,
		    SOP_AFTER, true },
		{ "a register-4 write after an SOP", SOP_WORD, false,
		    REGISTER_4_WRITE, true },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		sprint_rig_t rig;

		if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
			return;
		(void)write_register(context, &rig, 4, 0x20000);
		(void)load_bypass(context, &rig, 0x20000);
		switch (cases[i].first) {
		case MB_WRITE_TA:
			(void)sop(context, &rig,
			    SPRINT_RIG_SOP_FIELDS(.mb_device = SPRINT_RIG_TA),
			    0, 0);
			break;
		case MB_WRITE_COND:
			(void)sop(context, &rig,
			    SPRINT_RIG_SOP_FIELDS(.mb_device =
			    SPRINT_RIG_CONDITION), 0, 0);
			break;
		case RUG_WRITE:
			(void)word(context, &rig, SPRINT_RIG_RUG,
			    sprint_rig_rug(false, 0, false), 0, 0);
			break;
		default:
			(void)sop(context, &rig,
			    SPRINT_RIG_SOP_FIELDS(.mb_read = 1,
			    .mb_device = SPRINT_RIG_BYPASS), 0, 0);
			break;
		}
		if (cases[i].gap)
			(void)word(context, &rig, SPRINT_RIG_NOP, 0, 0, 0);
		TEST_CHECK(context, !sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_TURNAROUND), "%s: recorded before the "
		    "second word", cases[i].what);
		switch (cases[i].second) {
		case MB_READ_TA:
			(void)sop(context, &rig,
			    SPRINT_RIG_SOP_FIELDS(.mb_read = 1,
			    .mb_device = SPRINT_RIG_TA), 0, 0);
			break;
		case FB_WRITE_TA:
			(void)sop(context, &rig,
			    SPRINT_RIG_SOP_FIELDS(.fb_device = SPRINT_RIG_TA),
			    0, 0);
			break;
		case SOP_AFTER:
			(void)sop(context, &rig,
			    SPRINT_RIG_SOP_FIELDS(.mb_read = 1,
			    .mb_device = SPRINT_RIG_BYPASS), 0, 0);
			break;
		default:
			(void)word(context, &rig, SPRINT_RIG_RUG,
			    sprint_rig_rug(false, 4, false), 0, 0);
			break;
		}
		TEST_CHECK(context, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_TURNAROUND) == cases[i].records,
		    "%s: sprint-turnaround %srecorded", cases[i].what,
		    cases[i].records ? "not " : "");
		sprint_rig_close(&rig);
	}
}

/* Whether a class's written bit is set in block 0 (design 5.3, I12). */
static bool
block_written(test_context_t *context, sprint_rig_t *rig, uint32_t class)
{
	sprint_block_t block;

	if (!TEST_REQUIRE(context, sprint_rig_block(rig, 0, &block),
	    "block 0 cannot be read"))
		return (false);
	return ((block.written[class / 64] >> (class % 64) & 1) != 0);
}

/*
 * The written bits (invariant I12; sprint-power-up-zero): LBL and LBH
 * each write only their half of the bypass, so a read of the whole
 * bypass after LBL alone, as a SPRINT-RUG write of register 5 makes,
 * rests on the other half's power-up value, and after both does not; a
 * row written under pointers that differ within the block is written in
 * no class, and under equal pointers in its row's class; a post-clear
 * writes its pointer and a post-add, from a value unknown, does not.
 */
static void
test_written_bits(test_context_t *context)
{
	const uint32_t rug_5 = sprint_rig_rug(false, 5, false);
	const uint32_t row_a = SPRINT_CLASS_ROW + 0 * SPRINT_ROWS;
	sprint_rig_t rig;

	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
		return;
	if (word(context, &rig, SPRINT_RIG_LBL, 0x1234, 0, 0)) {
		TEST_CHECK(context, block_written(context, &rig,
		    SPRINT_CLASS_BYPASS_LOW) && !block_written(context, &rig,
		    SPRINT_CLASS_BYPASS_HIGH), "LBL wrote not just the low "
		    "half");
		(void)word(context, &rig, SPRINT_RIG_RUG, rug_5, 0, 0);
		TEST_CHECK(context, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_POWER_UP_ZERO), "the bypass's high "
		    "half was read unwritten without the record");
	}
	sprint_rig_close(&rig);

	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
		return;
	if (word(context, &rig, SPRINT_RIG_LBH, 0x5678, 0, 0))
		TEST_CHECK(context, block_written(context, &rig,
		    SPRINT_CLASS_BYPASS_HIGH) && !block_written(context, &rig,
		    SPRINT_CLASS_BYPASS_LOW), "LBH wrote not just the high "
		    "half");
	if (word(context, &rig, SPRINT_RIG_LBL, 0x1234, 0, 0) &&
	    word(context, &rig, SPRINT_RIG_RUG, rug_5, 0, 0))
		TEST_CHECK(context, !sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_POWER_UP_ZERO), "a written bypass "
		    "and register 5 recorded sprint-power-up-zero");

	/* Pointer A 5 in node 0 and 6 in node 1, from memory. */
	TEST_REQUIRE(context, sprint_rig_store(&rig, 0, 3, pointers(5, 0, 0,
	    0), 0, 0) && sprint_rig_store(&rig, 1, 3, pointers(6, 0, 0, 0), 0,
	    0), "store the pointers");
	if (sop(context, &rig,
	    SPRINT_RIG_SOP_FIELDS(.mb_device = SPRINT_RIG_BYPASS), 3, 0) &&
	    word(context, &rig, SPRINT_RIG_RUG, rug_5, 0, 0) &&
	    TEST_REQUIRE(context, node_of(&rig, 0).ptr[0] == 5 &&
	    node_of(&rig, 1).ptr[0] == 6, "pointer A is %u and %u",
	    node_of(&rig, 0).ptr[0], node_of(&rig, 1).ptr[0]) &&
	    sop(context, &rig,
	    SPRINT_RIG_SOP_FIELDS(.mb_device = SPRINT_RIG_TA), 4, 0))
		TEST_CHECK(context, !block_written(context, &rig, row_a + 5) &&
		    !block_written(context, &rig, row_a + 6), "a row written "
		    "under differing pointers was marked written");
	if (write_register(context, &rig, 5, pointers(7, 0, 0, 0)) &&
	    sop(context, &rig,
	    SPRINT_RIG_SOP_FIELDS(.mb_device = SPRINT_RIG_TA), 4, 0))
		TEST_CHECK(context, block_written(context, &rig, row_a + 7),
		    "a row written under equal pointers was not marked");
	sprint_rig_close(&rig);

	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
		return;
	if (sop(context, &rig, SPRINT_RIG_SOP_FIELDS(.mb_read = 1,
	    .mb_device = SPRINT_RIG_TA, .mb_pc = SPRINT_RIG_PC_CLEAR), 0, 0) &&
	    sop(context, &rig, SPRINT_RIG_SOP_FIELDS(.mb_read = 1,
	    .mb_device = SPRINT_RIG_TC, .mb_pc = SPRINT_RIG_PC_ADD), 0, 0)) {
		TEST_CHECK(context, block_written(context, &rig,
		    SPRINT_CLASS_POINTER + 0), "a post-clear did not write "
		    "pointer A");
		TEST_CHECK(context, !block_written(context, &rig,
		    SPRINT_CLASS_POINTER + 2), "a post-add wrote pointer C");
	}
	sprint_rig_close(&rig);
}

/*
 * An SOP whose transfers are both inactive, INSTR 0, reads no lanes: with
 * a row whose check bits are off, it records nothing about the sink
 * (sprint-sink-device), which only an active MB write of the sink, moving
 * transposer A's pointer, could rest on.
 */
static void
test_inactive_sop(test_context_t *context)
{
	sprint_rig_t rig;

	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
		return;
	if (write_register(context, &rig, 3, 0) &&
	    write_register(context, &rig, 4, 0) &&
	    store(context, &rig, 0, 0, 0x12345678, 0x01, 0) &&
	    store(context, &rig, 1, 0, 0x12345678, 0, 0x03) &&
	    sop(context, &rig, 0, 0, 0))
		TEST_CHECK(context, !sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_SINK_DEVICE), "an SOP without an "
		    "active transfer recorded sprint-sink-device");
	if (sop(context, &rig, SPRINT_RIG_SOP_FIELDS(.mb_device =
	    SPRINT_RIG_SINK, .mb_pc = SPRINT_RIG_PC_ADD), 0, 0))
		TEST_CHECK(context, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_SINK_DEVICE), "an active MB write of "
		    "the sink over a failing row recorded nothing");
	sprint_rig_close(&rig);
}

/*
 * The largest SOP (5.3): an MB write of A and an FB write of B, each
 * with post-add, and a capture with SB-PC post-add, which writes A's
 * row, B's row, every slice's bit, register 3 and four pointers, B's
 * companion D among them. Unused bit 9 set records
 * sprint-unused-bits-ignored and changes nothing.
 */
static void
test_largest_sop(test_context_t *context)
{
	sprint_rig_t rig;
	sprint_node_t node;

	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
		return;
	(void)write_register(context, &rig, 5, pointers(1, 2, 3, 4));
	(void)write_register(context, &rig, 6, 5);
	(void)store_pattern(context, &rig, 10);
	(void)sop(context, &rig,
	    (uint16_t)(SPRINT_RIG_SOP_FIELDS(.mb_device = SPRINT_RIG_TA,
	    .mb_pc = SPRINT_RIG_PC_ADD, .fb_device = SPRINT_RIG_TB,
	    .fb_pc = SPRINT_RIG_PC_ADD, .sb_write = 1,
	    .sb_pc = SPRINT_RIG_PC_ADD) | 0x200), 10, 0);
	node = node_of(&rig, 1);
	TEST_CHECK(context, strcmp(sprint_rig_stop(&rig), "none") == 0 &&
	    node.rows[1] == pattern(1, 10) && node.rows[32 + 2] == UINT32_MAX &&
	    node.ptr[0] == 2 && node.ptr[1] == 3 && node.ptr[2] == 3 &&
	    node.ptr[3] == 5 && node.status_ptr == 6 &&
	    sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_UNUSED_BITS_IGNORED), "the largest SOP: stop "
	    "%s, rows 0x%08x 0x%08x, pointers %u %u %u %u, status pointer %u",
	    sprint_rig_stop(&rig), node.rows[1], node.rows[34], node.ptr[0],
	    node.ptr[1], node.ptr[2], node.ptr[3], node.status_ptr);
	sprint_rig_close(&rig);
}

/*
 * Two transfers in one SOP (6.1, 6.3), each reading the state before the
 * step and writing the state after it:
 * - an MB transfer of the sink and an FB read of transposer A, both
 *   post-add, reach pointer A with equal controls, which move it once
 *   (sprint-pointer-once); the pair is not in TMC's chart;
 * - an MB write of the bypass with an FB read of the bypass, which CMIS
 *   calls a one-cycle pipeline [CMIS p. 33]: the address the FB read
 *   forms comes from the old bypass while the bypass takes the memory
 *   word, and the pair, charted, records sprint-chart-undefined [VAS87
 *   p. 28].
 */
static void
test_two_transfers(test_context_t *context)
{
	uint32_t formed = 0;
	sprint_rig_t rig;
	sprint_node_t node;

	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
		return;
	(void)write_register(context, &rig, 5, pointers(7, 0, 0, 0));
	(void)sop(context, &rig, SPRINT_RIG_SOP_FIELDS(
	    .mb_device = SPRINT_RIG_SINK, .mb_pc = SPRINT_RIG_PC_ADD,
	    .fb_read = 1, .fb_device = SPRINT_RIG_TA,
	    .fb_pc = SPRINT_RIG_PC_ADD), 0, 0);
	node = node_of(&rig, 1);
	TEST_CHECK(context, node.ptr[0] == 8 && sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_POINTER_ONCE) && !sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_CHART_UNDEFINED), "equal controls on A: "
	    "pointer %u, records %d %d", node.ptr[0],
	    (int)sprint_rig_recorded(&rig, CM2_INFERENCE_SPRINT_POINTER_ONCE),
	    (int)sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_CHART_UNDEFINED));

	(void)write_register(context, &rig, 0, 0x100);
	(void)write_register(context, &rig, 1, 0x80000);
	(void)write_register(context, &rig, 4, 2U << 7);	/* 1M */
	(void)memory_sprint_ras_cas(2, 0x105, &formed);
	(void)store(context, &rig, 0, 3, 0x9, 0, 0);
	(void)store(context, &rig, 1, 3, 0x9, 0, 0);
	(void)load_bypass(context, &rig, 0x5);
	(void)sop(context, &rig, SPRINT_RIG_SOP_FIELDS(
	    .mb_device = SPRINT_RIG_BYPASS, .fb_read = 1,
	    .fb_device = SPRINT_RIG_BYPASS), 3, 0);
	node = node_of(&rig, 1);
	TEST_CHECK(context, node.bypass == 0x9 && sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_CHART_UNDEFINED), "the bypass pipeline: "
	    "bypass 0x%08x after the word", node.bypass);
	(void)word(context, &rig, SPRINT_RIG_NOP, 0, 0, 0);
	(void)read_register(context, &rig, 7);
	node = node_of(&rig, 1);
	TEST_CHECK(context, node.bypass == formed, "the address formed from "
	    "the old bypass: 0x%05x, expected 0x%05x", node.bypass, formed);
	sprint_rig_close(&rig);
}

static const test_case_t cases[] = {
	TEST_CASE(test_mb_write),
	TEST_CASE(test_mb_read),
	TEST_CASE(test_fb_write),
	TEST_CASE(test_pointer_controls),
	TEST_CASE(test_capture),
	TEST_CASE(test_load_bypass),
	TEST_CASE(test_rug_registers),
	TEST_CASE(test_rug_mb_enable),
	TEST_CASE(test_register_4_stop),
	TEST_CASE(test_turnaround),
	TEST_CASE(test_largest_sop),
	TEST_CASE(test_written_bits),
	TEST_CASE(test_inactive_sop),
	TEST_CASE(test_two_transfers),
};

int
main(void)
{
	return (test_main("sprint_xfer", cases, CM2_NITEMS(cases)));
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The router (docs/design-router.md) through the array API, under each
 * fast-path set: the RUG registers on each chip kind, writes from A and
 * from C and the packings the 1991 defaults pin, register 1 on the
 * flag-6 plane, the request write and the grant, register 26 and the
 * wire outputs forward and backward, the pending field and the view, the
 * route bus forward and backward, the quiet ROUTE and its memory check,
 * the ROUTEs outside the model, the forward ROUTE's stages (the
 * decisions, the data path and the wires, the rows' inputs, the address
 * checker, the match boxes, the folds and the combiner, the ejector and
 * the parity units), the eager reference that applies each LOADA and
 * STORE effect in its own bundle, the determinism run of one send, and
 * the router's schema. The expected values are
 * worked out here from design-router.md 5.4 and 6.5 to 6.17, not from
 * the router's code; the decision rule's oracle restates the rule in the
 * words of 6.7.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/inference.h>

#include "array/array_tables.h"
#include "array/array_types.h"
#include "array/generator.h"
#include "core/schema.h"
#include "net/net.h"
#include "net/router_impl.h"
#include "net/router_state_gen.h"

#include "harness.h"

/* A chip kind's rows B, injector rows I, combining rows K, boxes M. */
typedef struct kind_counts {
	cm2_chip_kind_t	kind;
	const char	*name;
	uint32_t	rows, injectors, combining, boxes;
} kind_counts_t;

/* design-router.md 1.3: the Beta's counts, and the Boxer's. */
static const kind_counts_t kinds[] = {
	{ CM2_CHIP_BETA, "beta", 5, 4, 4, 6 },
	{ CM2_CHIP_BOXER, "boxer", 7, 6, 6, 15 },
};

/* The router's RUG registers (design-router.md 5.4). */
static const uint32_t router_registers[] = {
	0, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 20, 23, 24,
	25, 28,
};

static uint32_t
low(uint32_t count)
{
	return (count >= 32 ? UINT32_MAX : (UINT32_C(1) << count) - 1);
}

/*
 * The bits a router register holds on a kind: its fields packed from bit
 * 0, the rest reading 0 (design-router.md 5.4).
 */
static uint16_t
register_mask(const kind_counts_t *n, uint32_t reg)
{
	switch (reg) {
	case 0:
	case 28:
		return ((uint16_t)low(n->rows + n->combining));
	case 2:
		return ((uint16_t)low(n->boxes));
	case 15:
		return ((uint16_t)low(4 * (n->combining < 4 ? n->combining :
		    4)));
	case 16:
		return ((uint16_t)low(n->combining > 4 ?
		    4 * (n->combining - 4) : 0));
	case 20:
	case 25:
		return ((uint16_t)low(2 * n->rows));
	case 23:
		return ((uint16_t)low(3 + n->injectors + n->rows));
	case 24:
		return (0x0fff);
	default:
		return ((uint16_t)low(2 * n->rows));	/* 3-14 */
	}
}

static bool
open_machine(test_context_t *context, array_gen_machine_t *machine,
    uint32_t processors, cm2_chip_kind_t kind)
{
	array_gen_shape_t shape = {
		.processors = processors, .memory_bits = 64, .sections = 1,
		.first_chip = 0, .chip_kind = kind,
	};
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, array_gen_machine_create(machine,
	    &shape, context->fastpaths, &error), CM2_OK, &error));
}

/* A bundle of one cycle in the one section of a test machine. */
static cm2_bundle_t
bundle_of(uint8_t op, uint16_t instr)
{
	cm2_bundle_t bundle;

	bzero(&bundle, sizeof(bundle));
	bundle.clocked = 1;
	bundle.section[0].fields.cm_op = op;
	bundle.section[0].fields.instr = instr;
	cm2_bundle_set_one_group(&bundle);
	return (bundle);
}

static uint16_t
rug_instr(uint32_t rug_op, uint32_t reg)
{
	uint16_t instr = 0;

	instr = instr_put(instr, INSTR_RUG_RW, (uint16_t)(rug_op & 1));
	instr = instr_put(instr, INSTR_RUG_AC, (uint16_t)(rug_op >> 1 & 1));
	instr = instr_put(instr, INSTR_RUG_NEWS, (uint16_t)(rug_op >> 2 & 1));
	return (instr_put(instr, INSTR_RUG_REG, (uint16_t)reg));
}

/*
 * Issue a bundle and execute it: observing the array executes what it
 * has queued, so the router's state, which the tests read directly,
 * includes the bundle.
 */
static bool
issue(test_context_t *context, array_gen_machine_t *machine,
    const cm2_bundle_t *bundle)
{
	cm2_array_issued_t issued;
	cm2_array_view_t view;
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, cm2_array_issue(machine->array,
	    bundle, &issued, &error), CM2_OK, &error) &&
	    TEST_REQUIRE_STATUS(context, cm2_array_observe(machine->array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error));
}

static uint64_t
read_item(array_gen_machine_t *machine, cm2_array_item_kind_t kind,
    uint32_t field, uint32_t chip)
{
	cm2_array_item_t item = { .kind = kind, .field = field, .chip = chip };
	cm2_array_view_t view;
	uint64_t value;

	if (cm2_array_observe(machine->array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK ||
	    cm2_array_read(&view, &item, &value, NULL) != CM2_OK)
		return (UINT64_MAX);
	return (value);
}

static void
restore_item(array_gen_machine_t *machine, cm2_array_item_kind_t kind,
    uint32_t field, uint32_t chip, uint64_t value)
{
	cm2_array_item_t item = { .kind = kind, .field = field, .chip = chip };

	(void)cm2_array_restore(machine->array, &item, value, NULL);
}

static uint16_t
plane(array_gen_machine_t *machine, cm2_array_plane_t which, uint32_t chip)
{
	return ((uint16_t)read_item(machine, CM2_ARRAY_ITEM_PLANE,
	    (uint32_t)which, chip));
}

static void
set_plane(array_gen_machine_t *machine, cm2_array_plane_t which,
    uint32_t chip, uint16_t value)
{
	restore_item(machine, CM2_ARRAY_ITEM_PLANE, (uint32_t)which, chip,
	    value);
}

/*
 * A section's pending field, every bundle issued so far executed. A read
 * that fails fails the check and returns 0xff, which no pending field
 * holds (CM2_ARRAY_ROUTER_PENDING_*: bits 5:0), so no comparison of it
 * passes.
 */
static uint8_t
pending(test_context_t *context, array_gen_machine_t *machine,
    uint32_t section)
{
	cm2_array_item_t item = {
		.kind = CM2_ARRAY_ITEM_SECTION,
		.field = CM2_ARRAY_SECTION_ROUTER_PENDING, .section = section,
	};
	cm2_array_view_t view;
	cm2_error_t error;
	uint64_t value;

	if (!TEST_REQUIRE_STATUS(context, cm2_array_observe(machine->array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error))
		return (0xff);
	if (!TEST_REQUIRE_STATUS(context, cm2_array_read(&view, &item, &value,
	    &error), CM2_OK, &error))
		return (0xff);
	return ((uint8_t)value);
}

/* Write a section's pending field; false, with a check failed, if refused. */
static bool
set_pending(test_context_t *context, array_gen_machine_t *machine,
    uint32_t section, uint8_t value)
{
	cm2_array_item_t item = {
		.kind = CM2_ARRAY_ITEM_SECTION,
		.field = CM2_ARRAY_SECTION_ROUTER_PENDING, .section = section,
	};
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, cm2_array_restore(machine->array,
	    &item, value, &error), CM2_OK, &error));
}

static cm2_array_stop_info_t
stop_of(array_gen_machine_t *machine)
{
	cm2_array_stop_info_t stop = { .reason = "none" };
	cm2_array_view_t view;

	if (cm2_array_observe(machine->array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK || cm2_array_read_stop(&view, &stop, NULL) !=
	    CM2_OK)
		stop.reason = "none";
	return (stop);
}

static bool
recorded(array_gen_machine_t *machine, cm2_inference_t inference)
{
	return (array_gen_exercised(machine, inference, NULL));
}

static router_chip_t *
router_chip(array_gen_machine_t *machine, uint32_t chip)
{
	return (&router_current(machine->net.router)->chip[chip]);
}

/* Set a chip's view heart-out for the next ROUTE, with no LOADA pending. */
static void
set_heart_out(router_chip_t *chip, uint8_t bits)
{
	chip->deferred.heart_out = bits;
}

/*
 * The forward route bus as a chip's stages give it, the oracle the
 * tests hold LOADA reads to: processor p takes the OR, over the
 * combining rows k whose cell address is p, of bit k of the ejector's
 * last stage (manual 7.2: two rows delivering to one processor are
 * ORed). It copies router_route_bus()'s forward formula; the
 * hand-tabulated tests (test_route_bus, test_ejector_or,
 * test_receive_1991, test_receive_sprint, test_ejector_delay and the
 * ejector tester's cases) pin that formula independently. The tests
 * that use this oracle check the plumbing around it: that a forward
 * read depends on the last stage and the cell addresses alone, and that
 * LOADA delivers it in every engine and fast-path set.
 */
static uint16_t
stages_bus(const kind_counts_t *n, const router_chip_t *chip)
{
	uint32_t last = chip->live.eject_stage[ROUTER_EJECT_STAGES - 1];
	uint16_t bus = 0;

	for (uint32_t k = 0; k < n->combining; k++) {
		if ((last >> k & 1) != 0)
			bus = (uint16_t)(bus | 1U <<
			    (chip->live.cell_address[k] & 0xf));
	}
	return (bus);
}

/* Write a router register of every chip from A, chip i's word values[i]. */
static bool
register_write(test_context_t *context, array_gen_machine_t *machine,
    uint32_t reg, const uint16_t *values, uint32_t chips)
{
	cm2_bundle_t write = bundle_of(ARRAY_OP_RUG,
	    rug_instr(ARRAY_RUG_W_A, reg));

	for (uint32_t chip = 0; chip < chips; chip++)
		set_plane(machine, CM2_ARRAY_PLANE_A, chip, values[chip]);
	return (issue(context, machine, &write));
}

/* Read a router register of a chip into A. */
static uint16_t
register_read(test_context_t *context, array_gen_machine_t *machine,
    uint32_t reg, uint32_t chip)
{
	cm2_bundle_t read = bundle_of(ARRAY_OP_RUG,
	    rug_instr(ARRAY_RUG_R_A, reg));

	if (!issue(context, machine, &read))
		return (0xdead);
	return (plane(machine, CM2_ARRAY_PLANE_A, chip));
}

/*
 * Every router register written from A and read back into A on each
 * kind, with a different word on each of two chips: the register holds
 * the word's bits its fields hold, and its unused bits read 0
 * (design-router.md 5.4, inference rug-unused-bits). A few registers are
 * checked against the state's fields as well, which ties the packing to
 * the schema: register 0's empty_p and eject_p, register 23's fields and
 * register 28's heart_out, a deferred latch.
 */
static void
test_registers_per_kind(test_context_t *context)
{
	static const uint16_t words[][2] = {
		{ 0xffff, 0x0000 }, { 0xa5a5, 0x5a5a }, { 0x1234, 0xfedc },
	};

	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		const kind_counts_t *n = &kinds[k];
		array_gen_machine_t machine;

		if (!open_machine(context, &machine, 32, n->kind))
			return;
		for (size_t r = 0; r < CM2_NITEMS(router_registers); r++) {
			uint32_t reg = router_registers[r];
			uint16_t mask = register_mask(n, reg);

			for (size_t w = 0; w < CM2_NITEMS(words); w++) {
				if (!register_write(context, &machine, reg,
				    words[w], 2))
					break;
				for (uint32_t chip = 0; chip < 2; chip++) {
					uint16_t got = register_read(context,
					    &machine, reg, chip);

					TEST_CHECK(context, got ==
					    (words[w][chip] & mask), "%s "
					    "register %u chip %u: wrote 0x%04x, "
					    "read 0x%04x, expected 0x%04x",
					    n->name, reg, chip, words[w][chip],
					    got, words[w][chip] & mask);
				}
			}
		}

		{
			const uint16_t word[2] = { 0xffff, 0xffff };
			const router_chip_t *chip;

			(void)register_write(context, &machine, 0, word, 2);
			(void)register_write(context, &machine, 23, word, 2);
			(void)register_write(context, &machine, 28, word, 2);
			(void)stop_of(&machine);
			chip = router_chip(&machine, 1);
			TEST_CHECK(context, chip->live.empty_p == low(n->rows) &&
			    chip->live.eject_p == low(n->combining) &&
			    chip->live.fop == 3 && chip->live.backward &&
			    chip->live.inject_p == low(n->injectors) &&
			    chip->live.desperate == low(n->rows) &&
			    chip->deferred.heart_out == low(n->rows) &&
			    chip->live.deliver_p == low(n->combining),
			    "%s: the registers' fields", n->name);
		}
		TEST_CHECK(context, strcmp(stop_of(&machine).reason, "none") ==
		    0, "%s: stopped with %s", n->name, stop_of(&machine).reason);
		array_gen_machine_destroy(&machine);
	}
}

/*
 * A router register read records power-up-zero, since a hidden latch may
 * keep its power-up value (design-router.md 6.16), and rug-unused-bits.
 */
static void
test_register_read_records(test_context_t *context)
{
	array_gen_machine_t machine;

	if (!open_machine(context, &machine, 32, CM2_CHIP_BETA))
		return;
	(void)register_read(context, &machine, 23, 0);
	TEST_CHECK(context, recorded(&machine, CM2_INFERENCE_POWER_UP_ZERO) &&
	    recorded(&machine, CM2_INFERENCE_RUG_UNUSED_BITS),
	    "a router register read recorded power-up-zero %d, "
	    "rug-unused-bits %d",
	    (int)recorded(&machine, CM2_INFERENCE_POWER_UP_ZERO),
	    (int)recorded(&machine, CM2_INFERENCE_RUG_UNUSED_BITS));
	array_gen_machine_destroy(&machine);
}

/*
 * RUG register 1 is REQUEST, the flag-6 plane: a write loads the plane
 * from A and a read loads A from it, with no router action, so the
 * pending field stays (design-router.md 5.4, 6.6).
 */
static void
test_request_register(test_context_t *context)
{
	const uint16_t words[2] = { 0x8421, 0x0f0f };
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0);
	array_gen_machine_t machine;

	if (!open_machine(context, &machine, 32, CM2_CHIP_BETA))
		return;
	(void)issue(context, &machine, &loada);
	(void)register_write(context, &machine, 1, words, 2);
	TEST_CHECK(context, plane(&machine, CM2_ARRAY_PLANE_FLAG6, 0) ==
	    0x8421 && plane(&machine, CM2_ARRAY_PLANE_FLAG6, 1) == 0x0f0f,
	    "register 1 wrote flag 6 0x%04x 0x%04x",
	    plane(&machine, CM2_ARRAY_PLANE_FLAG6, 0),
	    plane(&machine, CM2_ARRAY_PLANE_FLAG6, 1));
	TEST_CHECK(context, register_read(context, &machine, 1, 1) == 0x0f0f,
	    "register 1 read back 0x%04x",
	    plane(&machine, CM2_ARRAY_PLANE_A, 1));
	TEST_CHECK(context, pending(context, &machine, 0) ==
	    CM2_ARRAY_ROUTER_PENDING_LOADA, "register 1 changed the pending "
	    "field to 0x%02x", pending(context, &machine, 0));
	array_gen_machine_destroy(&machine);
}

/*
 * A STORE to flag 6 loads REQUEST from R in every processor, whatever
 * COND, and records request-write: processors with COND 0 take R as
 * those with COND 1 do.
 */
static void
test_request_write(test_context_t *context)
{
	cm2_bundle_t store = bundle_of(ARRAY_OP_STORE,
	    instr_put(0, INSTR_STORE_FLAGW, 6));
	array_gen_machine_t machine;

	if (!open_machine(context, &machine, 32, CM2_CHIP_BETA))
		return;
	set_plane(&machine, CM2_ARRAY_PLANE_R, 0, 0x00ff);
	set_plane(&machine, CM2_ARRAY_PLANE_COND, 0, 0x0f0f);
	set_plane(&machine, CM2_ARRAY_PLANE_FLAG6, 0, 0xf000);
	(void)issue(context, &machine, &store);
	TEST_CHECK(context, plane(&machine, CM2_ARRAY_PLANE_FLAG6, 0) ==
	    0x00ff, "the STORE left flag 6 0x%04x, expected 0x00ff",
	    plane(&machine, CM2_ARRAY_PLANE_FLAG6, 0));
	TEST_CHECK(context, recorded(&machine, CM2_INFERENCE_REQUEST_WRITE),
	    "request-write not recorded");
	array_gen_machine_destroy(&machine);
}

/*
 * Flag 6 reads NOT REQUEST OR granted (design-router.md 6.6): on a
 * Beta, with rows 1 and 3 the empty injector rows enabled for
 * injection, processors 0 and 1 of the requesters 0, 1 and 4 are
 * granted, in order, and processor 4 is not.
 */
static void
test_flag6_grant(test_context_t *context)
{
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA,
	    instr_put(0, INSTR_LOADA_FLAGR, 6));
	array_gen_machine_t machine;
	router_chip_t *chip;

	if (!open_machine(context, &machine, 32, CM2_CHIP_BETA))
		return;
	chip = router_chip(&machine, 0);
	chip->live.empty_p = 0x1a;	/* rows 1, 3 and 4; row 4 no injector */
	chip->live.inject_p = 0x0f;
	set_plane(&machine, CM2_ARRAY_PLANE_FLAG6, 0, 0x0013);
	(void)issue(context, &machine, &loada);
	TEST_CHECK(context, plane(&machine, CM2_ARRAY_PLANE_F, 0) == 0xffef,
	    "flag 6 read 0x%04x, expected 0xffef",
	    plane(&machine, CM2_ARRAY_PLANE_F, 0));
	TEST_CHECK(context, recorded(&machine, CM2_INFERENCE_ROUTER_GRANT),
	    "router-grant not recorded");
	array_gen_machine_destroy(&machine);
}

/*
 * RUG register 26 reads the cube-out register under Which-Dims-Send 19,
 * the router's wire outputs (design-router.md 6.8): forward, with the
 * last cycle 0 every column shifts, so a valved row's wire carries its H
 * latch; under any other WDS the read stops as unknown-rug-read.
 */
static void
test_cube_out_register(test_context_t *context)
{
	array_gen_machine_t machine;
	router_chip_t *chip;

	if (!open_machine(context, &machine, 32, CM2_CHIP_BETA))
		return;
	chip = router_chip(&machine, 0);
	for (uint32_t d = 0; d < 12; d++)
		chip->live.dimension[d] = 0x3ff;
	chip->live.dimension[2] = 0x3fe;	/* column 2, row 0 valved */
	chip->live.cell_h[2] = 0x01;
	chip->live.cell_h[5] = 0x01;		/* not valved: no wire */
	/* Every chip reads the register, so every chip takes WDS 19. */
	restore_item(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS, 0, 19);
	restore_item(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS, 1, 19);
	TEST_CHECK(context, register_read(context, &machine, 26, 0) == 0x0004,
	    "register 26 under WDS 19 read 0x%04x, expected 0x0004",
	    plane(&machine, CM2_ARRAY_PLANE_A, 0));
	TEST_CHECK(context, recorded(&machine,
	    CM2_INFERENCE_CUBE_OUT_REGISTER), "cube-out-register not "
	    "recorded");
	array_gen_machine_destroy(&machine);

	if (!open_machine(context, &machine, 32, CM2_CHIP_BETA))
		return;
	restore_item(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS, 0, 18);
	(void)register_read(context, &machine, 26, 0);
	TEST_CHECK(context, strcmp(stop_of(&machine).reason,
	    "unknown-rug-read") == 0, "register 26 under WDS 18 stopped "
	    "with %s", stop_of(&machine).reason);
	array_gen_machine_destroy(&machine);
}

/*
 * The pending field (design-router.md 6.5): a LOADA sets its bit, a STORE
 * its bit and its CUBE field, the last STORE's CUBE field winning, and a
 * router action clears it after taking the view as its state.
 */
static void
test_pending_field(test_context_t *context)
{
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0);
	cm2_bundle_t store5 = bundle_of(ARRAY_OP_STORE,
	    instr_put(0, INSTR_STORE_CUBE, 5));
	cm2_bundle_t store9 = bundle_of(ARRAY_OP_STORE,
	    instr_put(0, INSTR_STORE_CUBE, 9));
	const uint16_t zero[2] = { 0, 0 };
	array_gen_machine_t machine;
	router_chip_t *chip;
	uint8_t expected;

	if (!open_machine(context, &machine, 32, CM2_CHIP_BETA))
		return;
	chip = router_chip(&machine, 0);
	chip->live.rbp = 0x95;
	chip->live.exit[0] = 0x16;
	chip->live.parity_out = 0x03;
	chip->live.parity_in = 0x04;

	(void)issue(context, &machine, &loada);
	TEST_CHECK(context, pending(context, &machine, 0) ==
	    CM2_ARRAY_ROUTER_PENDING_LOADA, "after a LOADA: 0x%02x",
	    pending(context, &machine, 0));
	(void)issue(context, &machine, &store5);
	expected = CM2_ARRAY_ROUTER_PENDING_LOADA |
	    CM2_ARRAY_ROUTER_PENDING_STORE |
	    5 << CM2_ARRAY_ROUTER_PENDING_CUBE_SHIFT;
	TEST_CHECK(context, pending(context, &machine, 0) == expected,
	    "after a STORE: 0x%02x, expected 0x%02x",
	    pending(context, &machine, 0), expected);
	/* Register 28 reads the view's heart-out, the LOADA's exit bits. */
	TEST_CHECK(context, (register_read(context, &machine, 28, 0) &
	    0x1f) == 0x16, "register 28 read heart-out 0x%02x",
	    plane(&machine, CM2_ARRAY_PLANE_A, 0) & 0x1f);
	(void)issue(context, &machine, &store9);
	expected = CM2_ARRAY_ROUTER_PENDING_LOADA |
	    CM2_ARRAY_ROUTER_PENDING_STORE |
	    9 << CM2_ARRAY_ROUTER_PENDING_CUBE_SHIFT;
	TEST_CHECK(context, pending(context, &machine, 0) == expected,
	    "after a second STORE: 0x%02x, expected 0x%02x",
	    pending(context, &machine, 0), expected);

	(void)register_write(context, &machine, 24, zero, 2);
	TEST_CHECK(context, pending(context, &machine, 0) == 0,
	    "after a router action: 0x%02x", pending(context, &machine, 0));
	TEST_CHECK(context, chip->deferred.rbi == 0x95 &&
	    chip->deferred.heart_out == 0x16 &&
	    chip->deferred.parity_out_2 == 0x03 &&
	    chip->deferred.parity_in_2 == 0x04 &&
	    chip->deferred.parity_cmd == 9, "the router action's state: rbi "
	    "0x%02x heart-out 0x%02x parity 0x%x 0x%x command %u",
	    chip->deferred.rbi, chip->deferred.heart_out,
	    chip->deferred.parity_out_2, chip->deferred.parity_in_2,
	    chip->deferred.parity_cmd);
	TEST_CHECK(context, recorded(&machine, CM2_INFERENCE_ROUTER_TRANSFERS),
	    "router-transfers not recorded");
	array_gen_machine_destroy(&machine);
}

/* The tests' random draws, seeded by each test that draws. */
static array_gen_random_t draws;

/* A random value of the low count bits. */
static uint32_t
random_bits(uint32_t count)
{
	return ((uint32_t)array_gen_next(&draws) & low(count));
}

/* A random canonical chip of a kind. */
static void
random_chip(const kind_counts_t *n, router_chip_t *chip)
{
	bzero(chip, sizeof(*chip));
	chip->live.empty_p = (uint8_t)random_bits(n->rows);
	chip->live.eject_p = (uint8_t)random_bits(n->combining);
	chip->live.match_box = (uint16_t)random_bits(n->boxes);
	for (uint32_t d = 0; d < 12; d++) {
		chip->live.dimension[d] = (uint16_t)random_bits(2 * n->rows);
		chip->live.cell_s[d] = (uint8_t)random_bits(n->rows);
		chip->live.cell_h[d] = (uint8_t)random_bits(n->rows);
	}
	for (uint32_t k = 0; k < n->combining; k++) {
		chip->live.cell_address[k] = (uint8_t)random_bits(4);
		chip->live.add_carry[k] = (uint8_t)array_gen_below(&draws,
		    n->combining);
	}
	chip->live.fwd_msgp = (uint8_t)random_bits(n->rows);
	chip->live.bwd_msgp = (uint8_t)random_bits(n->rows);
	chip->live.fop = (uint8_t)random_bits(2);
	chip->live.backward = random_bits(1) != 0;
	chip->live.inject_p = (uint8_t)random_bits(n->injectors);
	chip->live.desperate = (uint8_t)random_bits(n->rows);
	chip->live.bad_wire = (uint16_t)random_bits(12);
	chip->live.parity_out = (uint8_t)random_bits(n->rows);
	chip->live.parity_in = (uint8_t)random_bits(n->rows);
	chip->live.deliver_p = (uint8_t)random_bits(n->combining);
	chip->live.rbp = (uint8_t)random_bits(8);
	chip->live.last_cycle = (uint8_t)random_bits(6);
	chip->live.exit[0] = (uint8_t)random_bits(n->rows);
	chip->live.exit[1] = (uint8_t)random_bits(n->rows);
	chip->live.bwd_entry = (uint8_t)random_bits(n->rows);
	chip->live.checking = (uint8_t)random_bits(n->combining);
	chip->live.matched = random_bits(1) != 0;
	chip->live.max_dropped = (uint8_t)random_bits(n->combining);
	chip->live.output = (uint8_t)random_bits(n->rows);
	for (uint32_t s = 0; s < ROUTER_EJECT_STAGES; s++)
		chip->live.eject_stage[s] = (uint8_t)random_bits(n->combining);
	chip->deferred.rbi = (uint8_t)random_bits(8);
	chip->deferred.heart_out = (uint8_t)random_bits(n->rows);
	chip->deferred.parity_out_2 = (uint8_t)random_bits(n->rows);
	chip->deferred.parity_in_2 = (uint8_t)random_bits(n->rows);
	chip->deferred.parity_cmd = (uint8_t)random_bits(4);
}

/*
 * router_view() for every pending value against the eager copies of
 * design-router.md 6.5: a LOADA or a STORE copies RBP into RBI, a LOADA
 * the last exit bits into heart-out and each parity unit's first latch
 * into its second, a STORE its CUBE field into the parity command.
 */
static void
test_view_every_pending(test_context_t *context)
{
	array_gen_seed(&draws, 1);
	for (uint32_t p = 0; p < 64; p++) {
		bool loada = (p & CM2_ARRAY_ROUTER_PENDING_LOADA) != 0;
		bool store = (p & CM2_ARRAY_ROUTER_PENDING_STORE) != 0;
		router_deferred_t eager;
		router_view_t view;
		router_chip_t chip;

		if (!store && (p & CM2_ARRAY_ROUTER_PENDING_CUBE_MASK) != 0)
			continue;
		random_chip(&kinds[1], &chip);
		eager = chip.deferred;
		if (loada) {
			eager.rbi = chip.live.rbp;
			eager.heart_out = chip.live.exit[0];
			eager.parity_out_2 = chip.live.parity_out;
			eager.parity_in_2 = chip.live.parity_in;
		}
		if (store) {
			eager.rbi = chip.live.rbp;
			eager.parity_cmd = (uint8_t)(p >>
			    CM2_ARRAY_ROUTER_PENDING_CUBE_SHIFT);
		}
		view = router_view(&chip, (uint8_t)p);
		TEST_CHECK(context, view.live == &chip.live &&
		    view.deferred.rbi == eager.rbi &&
		    view.deferred.heart_out == eager.heart_out &&
		    view.deferred.parity_out_2 == eager.parity_out_2 &&
		    view.deferred.parity_in_2 == eager.parity_in_2 &&
		    view.deferred.parity_cmd == eager.parity_cmd,
		    "pending 0x%02x: the view differs from the eager copies", p);
	}
}

/*
 * Make a random chip meet the quiet condition of design-router.md 6.17:
 * forward, parity command 0, no column valving or merging, and every
 * cell, exit bit, output bit, parity latch, zero detector, carry,
 * fwd_msgp, RBI and heart-out 0. The fields the condition leaves free
 * keep their random values.
 */
static void
make_quiet(const kind_counts_t *n, router_chip_t *chip)
{
	chip->live.backward = false;
	chip->deferred.parity_cmd = 0;
	for (uint32_t d = 0; d < 12; d++) {
		chip->live.dimension[d] = (uint16_t)low(2 * n->rows);
		chip->live.cell_s[d] = 0;
		chip->live.cell_h[d] = 0;
	}
	for (uint32_t k = 0; k < 6; k++)
		chip->live.add_carry[k] = 0;
	chip->live.exit[0] = chip->live.exit[1] = 0;
	chip->live.output = 0;
	bzero(chip->live.eject_stage, sizeof(chip->live.eject_stage));
	chip->live.parity_out = chip->live.parity_in = 0;
	chip->live.checking = chip->live.max_dropped = 0;
	chip->live.fwd_msgp = 0;
	chip->deferred.parity_out_2 = chip->deferred.parity_in_2 = 0;
	chip->deferred.rbi = 0;
	chip->deferred.heart_out = 0;
}

/*
 * Random dimension registers for a quiet chip, and a random cube-in that
 * is 0 for every column whose bottom row merges, the one way a bit from
 * outside the cells enters the heart (design-router.md 6.8, 6.17).
 */
static void
random_valves_and_merges(array_gen_machine_t *machine,
    const kind_counts_t *n, uint32_t chip)
{
	router_live_t *live = &router_chip(machine, chip)->live;
	uint16_t cube_in = (uint16_t)random_bits(16);

	for (uint32_t d = 0; d < 12; d++) {
		live->dimension[d] = (uint16_t)random_bits(2 * n->rows);
		/* NOT merge of the bottom row, rows - 1, in bit 2 rows - 1. */
		if ((live->dimension[d] >> (2 * n->rows - 1) & 1) == 0)
			cube_in = (uint16_t)(cube_in & ~(1U << d));
	}
	set_plane(machine, CM2_ARRAY_PLANE_CUBE_IN, chip, cube_in);
}

/* A random ROUTE INSTR that is quiet: no decision cycle, check 3. */
static uint16_t
quiet_route_instr(void)
{
	uint16_t cycle;
	uint16_t instr;

	do {
		cycle = (uint16_t)random_bits(6);
	} while (cycle == 61 || (cycle % 2 == 1 && cycle / 2 < 12));
	instr = instr_put(0, INSTR_ROUTE_CYCLE, cycle);
	instr = instr_put(instr, INSTR_ROUTE_CHECK, 3);
	instr = instr_put(instr, INSTR_ROUTE_XOR, (uint16_t)random_bits(4));
	instr = instr_put(instr, INSTR_ROUTE_SNARF,
	    random_bits(1) != 0 ? 5 : 0);
	return (instr_put(instr, INSTR_ROUTE_ODD, (uint16_t)random_bits(1)));
}

/*
 * The quiet ROUTE (design-router.md 6.17), on random states meeting its
 * condition on every chip of a 64-chip machine: it changes only RBP,
 * from the half of the buffer word odd names, last_cycle and, under
 * snarf 5, matched; it writes its output half with 0, its parity filler
 * included, and stops nothing.
 */
static void
test_quiet_route(test_context_t *context)
{
	enum { TRIALS = 24, CHIPS = 64 };

	array_gen_seed(&draws, 2);
	for (int trial = 0; trial < TRIALS; trial++) {
		const kind_counts_t *n = &kinds[trial % 2];
		router_chip_t *before = calloc(CHIPS, sizeof(*before));
		uint16_t instr = quiet_route_instr();
		bool odd = instr_get(instr, INSTR_ROUTE_ODD) != 0;
		cm2_bundle_t route = bundle_of(ARRAY_OP_ROUTE, instr);
		array_gen_machine_t machine;
		uint16_t words[CHIPS];

		if (!TEST_REQUIRE(context, before != NULL, "out of memory") ||
		    !open_machine(context, &machine, CHIPS * 16, n->kind)) {
			free(before);
			return;
		}
		route.section[0].fields.maddr = 5;
		route.section[0].fields.we_cntl = 2;
		/* WE LO with the odd flip-flop 1: the write of the output. */
		route.section[0].fields.odd = odd;
		for (uint32_t chip = 0; chip < CHIPS; chip++) {
			cm2_array_item_t item = {
				.kind = CM2_ARRAY_ITEM_MEMORY,
				.field = CM2_ARRAY_MEMORY_DATA,
				.chip = chip, .row = 5,
			};
			uint16_t word = (uint16_t)random_bits(16);

			/* Each half of a buffer word is even [BETA p. 21]. */
			if (__builtin_parity(word & 0xff))
				word ^= 0x80;
			if (__builtin_parity(word >> 8))
				word ^= 0x8000;
			words[chip] = word;
			(void)cm2_array_restore(machine.array, &item, word,
			    NULL);
			item.field = CM2_ARRAY_MEMORY_CHECK;
			(void)cm2_array_restore(machine.array, &item, 0, NULL);
			random_chip(n, router_chip(&machine, chip));
			make_quiet(n, router_chip(&machine, chip));
			random_valves_and_merges(&machine, n, chip);
			before[chip] = *router_chip(&machine, chip);
		}
		(void)issue(context, &machine, &route);
		TEST_CHECK(context, strcmp(stop_of(&machine).reason, "none") ==
		    0, "trial %d: the quiet ROUTE stopped with %s", trial,
		    stop_of(&machine).reason);
		for (uint32_t chip = 0; chip < CHIPS; chip++) {
			router_chip_t expected = before[chip];
			const router_chip_t *after = router_chip(&machine,
			    chip);

			expected.live.rbp = (uint8_t)(odd ? words[chip] >> 8 :
			    words[chip] & 0xff);
			expected.live.last_cycle = (uint8_t)instr_get(instr,
			    INSTR_ROUTE_CYCLE);
			if (instr_get(instr, INSTR_ROUTE_SNARF) == 5)
				expected.live.matched = true;
			TEST_CHECK(context, memcmp(&expected.live,
			    &after->live, sizeof(expected.live)) == 0 &&
			    memcmp(&expected.deferred, &after->deferred,
			    sizeof(expected.deferred)) == 0, "trial %d chip "
			    "%u: the quiet ROUTE changed more than RBP, "
			    "last_cycle and matched", trial, chip);
		}
		{
			cm2_array_item_t item = {
				.kind = CM2_ARRAY_ITEM_MEMORY,
				.field = CM2_ARRAY_MEMORY_DATA, .chip = 7,
				.row = 5,
			};
			cm2_array_view_t view;
			uint64_t word = UINT64_MAX;
			uint16_t output = odd ? 0x00ff : 0xff00;

			if (cm2_array_observe(machine.array, CM2_ARRAY_NOW,
			    &view, NULL) == CM2_OK)
				(void)cm2_array_read(&view, &item, &word,
				    NULL);
			TEST_CHECK(context, word == (words[7] &
			    (uint16_t)~output), "trial %d: the output half "
			    "0x%04llx, expected 0x%04x", trial,
			    (unsigned long long)word,
			    words[7] & (uint16_t)~output);
		}
		array_gen_machine_destroy(&machine);
		free(before);
	}
}

/*
 * A ROUTE that is not quiet runs: at power-up every row of every column
 * valves and merges, so the merging bottom row of column 1 takes chip 0's
 * cube-in bit 1 into S(2) of the bottom row, while every other cell
 * stays 0 and the exit bits take column 11's bottom row, cube-in bit 11,
 * which is 0 (design-router.md 6.8).
 */
static void
test_route_takes_cube_in(test_context_t *context)
{
	cm2_bundle_t route = bundle_of(ARRAY_OP_ROUTE,
	    instr_put(0, INSTR_ROUTE_CHECK, 3));
	array_gen_machine_t machine;
	const router_live_t *live;

	if (!open_machine(context, &machine, 32, CM2_CHIP_BETA))
		return;
	set_plane(&machine, CM2_ARRAY_PLANE_CUBE_IN, 0, 0x0002);
	(void)issue(context, &machine, &route);
	TEST_CHECK(context, strcmp(stop_of(&machine).reason, "none") == 0,
	    "the ROUTE stopped with %s", stop_of(&machine).reason);
	live = &router_chip(&machine, 0)->live;
	for (uint32_t d = 0; d < 12; d++)
		TEST_CHECK(context, live->cell_s[d] == (d == 2 ? 0x10 : 0) &&
		    live->cell_h[d] == 0, "column %u: S 0x%02x H 0x%02x, "
		    "expected S 0x%02x H 0", d, live->cell_s[d],
		    live->cell_h[d], d == 2 ? 0x10 : 0);
	TEST_CHECK(context, live->exit[0] == 0 && live->last_cycle == 0,
	    "exit 0x%02x last cycle %u", live->exit[0], live->last_cycle);
	array_gen_machine_destroy(&machine);
}

/* One way a ROUTE leaves what the model covers (design-router.md 5.6). */
typedef enum outside_case {
	OUTSIDE_SNARF_RESERVED,		/* snarf code 4 */
	OUTSIDE_BACKWARD_CHECK,		/* backward, check neither */
	OUTSIDE_COUNT
} outside_case_t;

/*
 * A ROUTE outside the model stops as part-unmodeled, naming the router
 * and the action "route outside the model", on the chip that meets the
 * case, and leaves the router as it was: snarf code 4, which is
 * reserved, and a backward ROUTE outside the limits that BWD-ROUTE keeps
 * to, here one whose check is not either.
 */
static void
test_route_outside_model(test_context_t *context)
{
	for (int c = 0; c < OUTSIDE_COUNT; c++) {
		uint16_t instr = instr_put(0, INSTR_ROUTE_CHECK, 3);
		uint32_t stopping_chip = c == OUTSIDE_SNARF_RESERVED ? 0 : 1;
		array_gen_machine_t machine;
		cm2_array_stop_info_t stop;
		cm2_bundle_t route;

		if (!open_machine(context, &machine, 32, CM2_CHIP_BETA))
			return;
		router_chip(&machine, 0)->live.rbp = 0x42;
		router_chip(&machine, 1)->live.rbp = 0x42;
		switch ((outside_case_t)c) {
		case OUTSIDE_SNARF_RESERVED:
			instr = instr_put(instr, INSTR_ROUTE_SNARF, 4);
			break;
		case OUTSIDE_BACKWARD_CHECK:
			router_chip(&machine, 1)->live.backward = true;
			instr = instr_put(instr, INSTR_ROUTE_CHECK, 0);
			break;
		case OUTSIDE_COUNT:
			break;
		}
		route = bundle_of(ARRAY_OP_ROUTE, instr);
		(void)issue(context, &machine, &route);
		stop = stop_of(&machine);
		TEST_CHECK(context, strcmp(stop.reason, "part-unmodeled") ==
		    0 && stop.part != NULL && strcmp(stop.part, "router") ==
		    0 && stop.action != NULL &&
		    strcmp(stop.action, "route outside the model") == 0 &&
		    stop.chip == stopping_chip, "case %d: the ROUTE stopped "
		    "with %s, part %s, action %s, chip %u", c, stop.reason,
		    stop.part != NULL ? stop.part : "none",
		    stop.action != NULL ? stop.action : "none", stop.chip);
		for (uint32_t chip = 0; chip < 2; chip++)
			TEST_CHECK(context, router_chip(&machine,
			    chip)->live.rbp == 0x42 && router_chip(&machine,
			    chip)->live.last_cycle == 0, "case %d chip %u: the "
			    "stopped ROUTE changed the router", c, chip);
		array_gen_machine_destroy(&machine);
	}
}

/*
 * Cold boot's ROUTE over the state step 4 leaves (design-router.md
 * 6.19): on each kind, after the RUG set-up's EMPTY-P, ROUTER-MODE and
 * BAD-WIRE-BITS and a RESET-HEART that loads dimension register 3 with
 * ones and registers 4 to 14 with zeros, so that every row of columns 1
 * to 11 valves and merges, the ROUTE 0xDFFE over a zero buffer word with
 * cube-in 0 is quiet: it changes only RBP, last_cycle, to 62, and
 * matched. With cube-in bit 11 set on chip 1, column 11's merging bottom
 * row takes it into chip 1's exit bits, its bottom row, and nothing else
 * changes (design-router.md 6.8).
 */
static void
test_cold_boot_route(test_context_t *context)
{
	enum { CHIPS = 2 };
	static const struct {
		uint32_t	reg;
		uint16_t	value;
	} setup[] = {
		{ 0, 0x1ff }, { 23, 0x878 }, { 24, 0xf00 }, { 3, 0xffff },
		{ 4, 0 }, { 5, 0 }, { 6, 0 }, { 7, 0 }, { 8, 0 }, { 9, 0 },
		{ 10, 0 }, { 11, 0 }, { 12, 0 }, { 13, 0 }, { 14, 0 },
	};

	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		for (int bit_eleven = 0; bit_eleven < 2; bit_eleven++) {
			cm2_bundle_t route = bundle_of(ARRAY_OP_ROUTE, 0xdffe);
			array_gen_machine_t machine;
			router_chip_t before[CHIPS];
			const char *reason;

			if (!open_machine(context, &machine, CHIPS * 16,
			    kinds[k].kind))
				return;
			for (size_t i = 0; i < CM2_NITEMS(setup); i++) {
				uint16_t values[CHIPS] = {
					setup[i].value, setup[i].value,
				};

				(void)register_write(context, &machine,
				    setup[i].reg, values, CHIPS);
			}
			if (bit_eleven)
				set_plane(&machine, CM2_ARRAY_PLANE_CUBE_IN, 1,
				    0x0800);
			for (uint32_t chip = 0; chip < CHIPS; chip++)
				before[chip] = *router_chip(&machine, chip);
			route.section[0].fields.we_cntl = 2;
			route.section[0].fields.odd = true;
			(void)issue(context, &machine, &route);
			reason = stop_of(&machine).reason;
			TEST_CHECK(context, strcmp(reason, "none") == 0,
			    "%s: cold boot's ROUTE stopped with %s",
			    kinds[k].name, reason);
			for (uint32_t chip = 0; chip < CHIPS; chip++) {
				router_chip_t expected = before[chip];

				expected.live.last_cycle = 62;
				expected.live.matched = true;
				if (bit_eleven && chip == 1)
					expected.live.exit[0] = (uint8_t)(1U <<
					    (kinds[k].rows - 1));
				TEST_CHECK(context, memcmp(&expected,
				    router_chip(&machine, chip),
				    sizeof(expected)) == 0, "%s chip %u, "
				    "cube-in bit 11 %d: cold boot's ROUTE "
				    "changed more than expected",
				    kinds[k].name, chip, bit_eleven);
			}
			array_gen_machine_destroy(&machine);
		}
	}
}

/*
 * The forward route bus with empty stages: a LOADA with BSEL on a chip
 * whose WDS is 19 loads 0 in every processor, whatever the router output
 * holds, and records router-eject; a chip with another WDS loads B from
 * cube-in, though its router delivers, since the bus does not reach its
 * processors.
 */
static void
test_route_bus(test_context_t *context)
{
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA,
	    instr_put(0, INSTR_LOADA_BSEL, 1));
	array_gen_machine_t machine;
	router_chip_t *chip;

	if (!open_machine(context, &machine, 32, CM2_CHIP_BETA))
		return;
	chip = router_chip(&machine, 0);
	chip->live.output = 0x05;	/* rows 0 and 2 */
	chip->live.deliver_p = 0;
	chip->live.cell_address[0] = 3;
	chip->live.cell_address[2] = 9;
	restore_item(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS, 0,
	    CUBE_ROUTER_WIRES);
	set_plane(&machine, CM2_ARRAY_PLANE_B, 0, 0xffff);
	set_plane(&machine, CM2_ARRAY_PLANE_CUBE_IN, 1, 0x1357);
	router_chip(&machine, 1)->live.deliver_p = 0x0f;
	router_chip(&machine, 1)->live.output = 0x0f;
	router_chip(&machine, 1)->live.eject_stage[ROUTER_EJECT_STAGES - 1] =
	    0x0f;
	(void)issue(context, &machine, &loada);
	TEST_CHECK(context, strcmp(stop_of(&machine).reason, "none") == 0,
	    "the LOADA stopped with %s", stop_of(&machine).reason);
	TEST_CHECK(context, plane(&machine, CM2_ARRAY_PLANE_B, 0) == 0,
	    "the route bus loaded 0x%04x, expected 0",
	    plane(&machine, CM2_ARRAY_PLANE_B, 0));
	TEST_CHECK(context, plane(&machine, CM2_ARRAY_PLANE_B, 1) == 0x1357,
	    "chip 1 loaded B 0x%04x from cube-in 0x1357",
	    plane(&machine, CM2_ARRAY_PLANE_B, 1));
	TEST_CHECK(context, recorded(&machine, CM2_INFERENCE_ROUTER_EJECT),
	    "router-eject not recorded");
	array_gen_machine_destroy(&machine);
}

/* A Beta machine of two chips, both meeting the quiet condition. */
static bool
open_quiet(test_context_t *context, array_gen_machine_t *machine)
{
	if (!open_machine(context, machine, 32, CM2_CHIP_BETA))
		return (false);
	for (uint32_t chip = 0; chip < 2; chip++) {
		bzero(router_chip(machine, chip), sizeof(router_chip_t));
		make_quiet(&kinds[0], router_chip(machine, chip));
	}
	return (true);
}

/* A quiet ROUTE INSTR: cycle 2, which no column decides at, check 3. */
static uint16_t
plain_quiet_instr(void)
{
	return (instr_put(instr_put(0, INSTR_ROUTE_CYCLE, 2),
	    INSTR_ROUTE_CHECK, 3));
}

/*
 * Quiet ROUTEs at the edges of the condition (design-router.md 6.17)
 * change only last_cycle beside RBP: the plain ROUTE, under snarf 0 and
 * 5, one whose requests find no free injector row, one in which every
 * row valves and merges with cube-in 0 below column 12, and one in which
 * a column's upper rows merge over a cube-in bit and another's bottom row
 * merges over a cube-in 0 (design-router.md 6.8: only a merging bottom
 * row takes a bit from outside the cells).
 */
static void
test_quiet_edges(test_context_t *context)
{
	array_gen_machine_t machine;

	for (int control = 0; control < 5; control++) {
		uint16_t instr = control == 1 ?
		    instr_put(plain_quiet_instr(), INSTR_ROUTE_SNARF, 5) :
		    plain_quiet_instr();
		cm2_bundle_t route = bundle_of(ARRAY_OP_ROUTE, instr);
		router_chip_t before;
		router_chip_t *chip;

		if (!open_quiet(context, &machine))
			return;
		chip = router_chip(&machine, 1);
		if (control == 2) {
			/* Every processor requests; no row is empty. */
			set_plane(&machine, CM2_ARRAY_PLANE_FLAG6, 1, 0xffff);
			chip->live.inject_p = 0x0f;
		}
		if (control == 3) {
			/* Every row valves and merges; no column's cube-in. */
			for (uint32_t d = 0; d < 12; d++)
				chip->live.dimension[d] = 0;
			set_plane(&machine, CM2_ARRAY_PLANE_CUBE_IN, 1, 0xf000);
		}
		if (control == 4) {
			/* Rows 0-3 of column 5 merge, and row 4 of 6. */
			chip->live.dimension[5] = 0x355;
			chip->live.dimension[6] = 0x1ff;
			set_plane(&machine, CM2_ARRAY_PLANE_CUBE_IN, 1,
			    (uint16_t)~(1U << 6));
		}
		before = *router_chip(&machine, 1);
		(void)issue(context, &machine, &route);
		before.live.last_cycle = 2;
		before.live.matched = control == 1;
		before.live.rbp = router_chip(&machine, 1)->live.rbp;
		TEST_CHECK(context, strcmp(stop_of(&machine).reason, "none") ==
		    0 && memcmp(&before, router_chip(&machine, 1),
		    sizeof(before)) == 0, "control %d: the quiet ROUTE stopped "
		    "with %s or changed more than last_cycle and matched",
		    control, stop_of(&machine).reason);
		array_gen_machine_destroy(&machine);
	}
}

/*
 * A ROUTE takes the view as its state (design-router.md 6.5): after a
 * LOADA and a STORE with CUBE 0 on a router whose RBP and exit bits are
 * 0, the view is quiet and the ROUTE clears the pending field; a STORE
 * with CUBE 1 makes the view's parity command 1, and a LOADA over a
 * nonzero RBP makes the view's RBI nonzero, and the ROUTE leaves each in
 * the next state.
 */
static void
test_quiet_route_pending(test_context_t *context)
{
	cm2_bundle_t route = bundle_of(ARRAY_OP_ROUTE, plain_quiet_instr());
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0);
	array_gen_machine_t machine;

	for (int c = 0; c < 3; c++) {
		cm2_bundle_t store = bundle_of(ARRAY_OP_STORE,
		    instr_put(0, INSTR_STORE_CUBE, c == 1 ? 1 : 0));
		const router_deferred_t *deferred;

		if (!open_quiet(context, &machine))
			return;
		if (c == 2)
			router_chip(&machine, 1)->live.rbp = 0x40;
		(void)issue(context, &machine, &loada);
		(void)issue(context, &machine, &store);
		(void)issue(context, &machine, &route);
		deferred = &router_chip(&machine, 1)->deferred;
		TEST_CHECK(context, strcmp(stop_of(&machine).reason, "none") ==
		    0 && pending(context, &machine, 0) == 0, "case %d: the "
		    "ROUTE after a LOADA and a STORE stopped with %s, pending "
		    "0x%02x", c, stop_of(&machine).reason,
		    pending(context, &machine, 0));
		TEST_CHECK(context, deferred->parity_cmd == (c == 1 ? 1 : 0) &&
		    deferred->rbi == (c == 2 ? 0x40 : 0), "case %d: the ROUTE "
		    "left parity command %u and RBI 0x%02x", c,
		    deferred->parity_cmd, deferred->rbi);
		array_gen_machine_destroy(&machine);
	}
}

/*
 * The ROUTE's memory check (design-router.md 6.14, inference
 * route-memory-check): the chip compares the stored check bit 0 with the
 * even parity of the resolved data lanes, and a mismatch raises code 2
 * with the syndrome the stored check bits XOR P of those lanes. Odd 0
 * puts the output, 0, in the high half, so the parity is the low half's
 * as memory holds it: odd on chip 0, which raises, even on chip 1.
 */
static void
test_route_memory_check(test_context_t *context)
{
	static const uint16_t words[2] = { 0x0001, 0x0003 };
	cm2_bundle_t route = bundle_of(ARRAY_OP_ROUTE, plain_quiet_instr());
	cm2_bundle_t nop = bundle_of(ARRAY_OP_NOP, 0);
	array_gen_machine_t machine;

	if (!open_quiet(context, &machine))
		return;
	route.section[0].fields.maddr = 3;
	for (uint32_t chip = 0; chip < 2; chip++) {
		cm2_array_item_t item = {
			.kind = CM2_ARRAY_ITEM_MEMORY,
			.field = CM2_ARRAY_MEMORY_DATA, .chip = chip, .row = 3,
		};

		(void)cm2_array_restore(machine.array, &item, words[chip],
		    NULL);
		item.field = CM2_ARRAY_MEMORY_CHECK;
		(void)cm2_array_restore(machine.array, &item, 0, NULL);
		restore_item(&machine, CM2_ARRAY_ITEM_CHIP,
		    CM2_ARRAY_CHIP_ERROR_ENABLE, chip, 1);
	}
	(void)issue(context, &machine, &route);
	TEST_CHECK(context, strcmp(stop_of(&machine).reason, "none") == 0,
	    "the ROUTE stopped with %s", stop_of(&machine).reason);
	TEST_CHECK(context, read_item(&machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_PENDING_CODES, 0) == 1U << 2 &&
	    read_item(&machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_PENDING_SYNDROME, 0) ==
	    ecc_parity_check_bits(0x0001), "chip 0: pending codes 0x%llx "
	    "syndrome 0x%llx",
	    (unsigned long long)read_item(&machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_PENDING_CODES, 0),
	    (unsigned long long)read_item(&machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_PENDING_SYNDROME, 0));
	TEST_CHECK(context, read_item(&machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_PENDING_CODES, 1) == 0, "chip 1: pending codes "
	    "0x%llx", (unsigned long long)read_item(&machine,
	    CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_PENDING_CODES, 1));
	/* The next bundle records the pending code [BETA pp. 21-22]. */
	(void)issue(context, &machine, &nop);
	TEST_CHECK(context, read_item(&machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_ERROR_CODE, 0) == 1U << 2, "chip 0: error codes "
	    "0x%llx after the next bundle", (unsigned long long)read_item(
	    &machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_ERROR_CODE, 0));
	TEST_CHECK(context, recorded(&machine,
	    CM2_INFERENCE_ROUTE_MEMORY_CHECK), "route-memory-check not "
	    "recorded");
	array_gen_machine_destroy(&machine);
}

/*
 * The 1991 defaults pin the packing of registers 23 and 0
 * (design-router.md 5.4): 0x0878 on a Beta and 0x81F8 on a Boxer is
 * every injector enabled and desperation routing on the bottom row
 * alone, forward, with fop 0; 0x1FF in register 0 of a Beta is every
 * row empty and every combining row ejectable.
 */
static void
test_pinned_registers(test_context_t *context)
{
	static const uint16_t init_code[2] = { 0x0878, 0x81f8 };
	const uint16_t empty_all[2] = { 0x01ff, 0x01ff };
	array_gen_machine_t machine;
	const router_chip_t *chip;

	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		const kind_counts_t *n = &kinds[k];
		const uint16_t words[2] = { init_code[k], init_code[k] };

		if (!open_machine(context, &machine, 32, n->kind))
			return;
		(void)register_write(context, &machine, 23, words, 2);
		chip = router_chip(&machine, 1);
		TEST_CHECK(context, chip->live.fop == 0 &&
		    !chip->live.backward &&
		    chip->live.inject_p == low(n->injectors) &&
		    chip->live.desperate == 1U << (n->rows - 1), "%s: register "
		    "23 0x%04x gave fop %u backward %d inject_p 0x%x desperate "
		    "0x%x", n->name, init_code[k], chip->live.fop,
		    chip->live.backward, chip->live.inject_p,
		    chip->live.desperate);
		array_gen_machine_destroy(&machine);
	}

	if (!open_machine(context, &machine, 32, CM2_CHIP_BETA))
		return;
	(void)register_write(context, &machine, 0, empty_all, 2);
	chip = router_chip(&machine, 0);
	TEST_CHECK(context, chip->live.empty_p == 0x1f &&
	    chip->live.eject_p == 0x0f, "register 0 0x01ff gave empty_p 0x%x "
	    "eject_p 0x%x", chip->live.empty_p, chip->live.eject_p);
	array_gen_machine_destroy(&machine);
}

/*
 * A RUG write of a router register from C under W-C (design-router.md
 * 5.4): register 24, bad_wire, takes chip 0's C, not its A.
 */
static void
test_register_write_from_c(test_context_t *context)
{
	cm2_bundle_t write = bundle_of(ARRAY_OP_RUG,
	    rug_instr(ARRAY_RUG_W_C, 24));
	array_gen_machine_t machine;

	if (!open_machine(context, &machine, 32, CM2_CHIP_BETA))
		return;
	set_plane(&machine, CM2_ARRAY_PLANE_A, 0, 0x0f0f);
	set_plane(&machine, CM2_ARRAY_PLANE_C, 0, 0xa5c3);
	(void)issue(context, &machine, &write);
	TEST_CHECK(context, router_chip(&machine, 0)->live.bad_wire == 0x05c3,
	    "register 24 from C took 0x%03x, expected 0x5c3",
	    router_chip(&machine, 0)->live.bad_wire);
	array_gen_machine_destroy(&machine);
}

/*
 * Whether a text trace attaches to the machine's array; it detaches at
 * once. A refusal must write nothing and say why: a message holding
 * reason.
 */
static bool
text_trace_attaches(test_context_t *context, array_gen_machine_t *machine,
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
		return (false);
	cm2_array_text_trace(&trace, stream, false, 0, &sink);
	status = cm2_array_trace_attach(machine->array, &sink, &error);
	if (status == CM2_OK)
		(void)cm2_array_trace_detach(machine->array, NULL);
	/* open_memstream() sets size only at a flush or the close. */
	(void)fclose(stream);
	if (status != CM2_OK)
		TEST_CHECK(context, status == CM2_ERR_UNSUPPORTED &&
		    strstr(error.message, reason) != NULL && size == 0,
		    "the refusal is status %d, \"%s\", having written %zu "
		    "bytes", (int)status, error.message, size);
	free(text);
	return (status == CM2_OK);
}

/*
 * A machine line starts the router at its power-up state, so a text
 * trace attaches to an array with the router modeled only while the
 * router holds that state (design-array.md 5.9): before register 24 is
 * written, not after.
 */
static void
test_trace_refuses_router_off_power_up(test_context_t *context)
{
	static const char reason[] = "router and cube-wires: off the "
	    "power-up state";
	cm2_bundle_t write = bundle_of(ARRAY_OP_RUG,
	    rug_instr(ARRAY_RUG_W_C, 24));
	array_gen_machine_t machine;

	if (!open_machine(context, &machine, 32, CM2_CHIP_BETA))
		return;
	TEST_CHECK(context, text_trace_attaches(context, &machine, reason),
	    "a trace does not attach at power-up");
	set_plane(&machine, CM2_ARRAY_PLANE_C, 0, 0x0001);
	(void)issue(context, &machine, &write);
	TEST_CHECK(context, !text_trace_attaches(context, &machine, reason),
	    "a trace attaches with register 24 written");
	array_gen_machine_destroy(&machine);
}

/* Read register 26, the cube-out register, of chip 0 under WDS 19. */
static uint16_t
wire_outputs(test_context_t *context, array_gen_machine_t *machine)
{
	restore_item(machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS, 0, 19);
	restore_item(machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS, 1, 19);
	return (register_read(context, machine, 26, 0));
}

/*
 * The forward wire outputs (design-router.md 6.8) with the last cycle 15,
 * row 0 valved in columns 0, 1, 2 and 6: column 0 shifts, so its wire
 * carries H; column 1 releases, so its wire carries H complemented;
 * columns 2 and 6 hold, so their wires carry S.
 */
static void
test_wire_output_forward(test_context_t *context)
{
	array_gen_machine_t machine;
	router_chip_t *chip;
	uint16_t wires;

	if (!open_machine(context, &machine, 32, CM2_CHIP_BETA))
		return;
	chip = router_chip(&machine, 0);
	for (uint32_t d = 0; d < 12; d++)
		chip->live.dimension[d] = 0x3ff;
	chip->live.dimension[0] = chip->live.dimension[1] = 0x3fe;
	chip->live.dimension[2] = chip->live.dimension[6] = 0x3fe;
	chip->live.last_cycle = 15;
	chip->live.cell_h[0] = 0x01;			/* shifts: 1 */
	chip->live.cell_h[1] = 0x00;			/* releases: 1 */
	chip->live.cell_s[1] = 0x01;
	chip->live.cell_s[2] = 0x01;			/* holds: 1 */
	chip->live.cell_s[6] = 0x00;			/* holds: 0 */
	chip->live.cell_h[6] = 0x01;
	wires = wire_outputs(context, &machine);
	TEST_CHECK(context, wires == 0x0007, "the forward wires 0x%04x, "
	    "expected 0x0007", wires);
	array_gen_machine_destroy(&machine);
}

/*
 * The backward wire outputs (design-router.md 6.9) on a Beta, bottom
 * row 4: wire 0 takes y(4) from S(2); wire 1, its bottom row valved,
 * H(2, 4); wire 2, row 3 merging, y(3); wire 3, its bottom row merging,
 * 0; wire 10 y(4) from the entry latch; wire 11 bit 4 of RBP, which the
 * llsr's LOADA copies into RBI before the next ROUTE enters it, not of
 * the RBI that ROUTE replaces, or of the output-end unit's second latch
 * under parity command 4.
 */
static void
test_wire_output_backward(test_context_t *context)
{
	array_gen_machine_t machine;
	router_chip_t *chip;
	uint16_t wires;

	if (!open_machine(context, &machine, 32, CM2_CHIP_BETA))
		return;
	chip = router_chip(&machine, 0);
	chip->live.backward = true;
	for (uint32_t d = 0; d < 12; d++)
		chip->live.dimension[d] = 0x3ff;
	chip->live.cell_s[2] = 0x10;			/* wire 0: 1 */
	chip->live.dimension[2] = 0x2ff;		/* wire 1: H(2, 4) */
	chip->live.cell_h[2] = 0x10;
	chip->live.dimension[3] = 0x37f;		/* wire 2: y(3) */
	chip->live.cell_s[4] = 0x08;
	chip->live.dimension[4] = 0x1ff;		/* wire 3: 0 */
	chip->live.cell_s[5] = 0x10;
	chip->live.bwd_entry = 0x10;			/* wire 10: 1 */
	chip->live.rbp = 0x10;				/* wire 11: 1 */
	chip->deferred.rbi = 0x0f;			/* its bit 4, 0, unused */
	wires = wire_outputs(context, &machine);
	TEST_CHECK(context, wires == 0x0c07, "the backward wires 0x%04x, "
	    "expected 0x0c07", wires);
	TEST_CHECK(context, recorded(&machine,
	    CM2_INFERENCE_ROUTER_HEART_BACKWARD), "router-heart-backward not "
	    "recorded");
	chip->deferred.parity_cmd = 4;
	chip->deferred.parity_out_2 = 0x00;
	wires = wire_outputs(context, &machine);
	TEST_CHECK(context, wires == 0x0407, "the backward wires under "
	    "parity command 4: 0x%04x, expected 0x0407", wires);
	array_gen_machine_destroy(&machine);
}

/*
 * The backward route bus (design-router.md 6.9): processor p takes the
 * S(0) bit of the injector row granted to it, every injector row taken
 * as enabled. Rows 1 and 3 are empty, row 4 has no injector; processors
 * 0, 1 and 4 request: 0 gets row 1, 1 row 3, 4 nothing. With S(0) set in
 * row 3 alone, B is 0x0002; had inject_p (row 1 alone) applied, it would
 * be 0. The ejector's stages do not enter: the last stage would give
 * the forward bus 0x000f.
 */
static void
test_route_bus_backward(test_context_t *context)
{
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA,
	    instr_put(0, INSTR_LOADA_BSEL, 1));
	array_gen_machine_t machine;
	router_chip_t *chip;

	if (!open_machine(context, &machine, 32, CM2_CHIP_BETA))
		return;
	chip = router_chip(&machine, 0);
	chip->live.backward = true;
	chip->live.empty_p = 0x1a;
	chip->live.inject_p = 0x02;
	chip->live.cell_s[0] = 0x08;
	/* Stages a forward read would deliver to processors 0 to 3. */
	chip->live.eject_stage[ROUTER_EJECT_STAGES - 1] = 0x0f;
	for (uint32_t k = 0; k < 4; k++)
		chip->live.cell_address[k] = (uint8_t)k;
	set_plane(&machine, CM2_ARRAY_PLANE_FLAG6, 0, 0x0013);
	restore_item(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS, 0, 19);
	(void)issue(context, &machine, &loada);
	TEST_CHECK(context, plane(&machine, CM2_ARRAY_PLANE_B, 0) == 0x0002,
	    "the backward route bus loaded 0x%04x, expected 0x0002",
	    plane(&machine, CM2_ARRAY_PLANE_B, 0));
	TEST_CHECK(context, recorded(&machine,
	    CM2_INFERENCE_ROUTER_HEART_BACKWARD) &&
	    recorded(&machine, CM2_INFERENCE_ROUTER_GRANT),
	    "router-heart-backward or router-grant not recorded");
	array_gen_machine_destroy(&machine);
}

typedef struct byte_buffer {
	uint8_t		*bytes;
	size_t		 length;
	size_t		 size;
} byte_buffer_t;

static void
buffer_sink(void *self, const uint8_t *bytes, size_t length)
{
	byte_buffer_t *buffer = self;

	if (buffer->length + length > buffer->size)
		return;
	memcpy(buffer->bytes + buffer->length, bytes, length);
	buffer->length += length;
}

/* A random canonical state of a kind, of the context's chips. */
static void
random_state(const kind_counts_t *n, const router_context_t *rcontext,
    router_state_t *state)
{
	router_state_reset(state, rcontext, ROUTER_STATE_RESET_POWER_UP);
	state->kind = n->kind;
	state->chips = rcontext->chips;
	for (uint32_t chip = 0; chip < rcontext->chips; chip++)
		random_chip(n, &state->chip[chip]);
}

/* Replace buffer's contents with the saved form of state. */
static void
encode_state(const router_state_t *state, const router_context_t *rcontext,
    byte_buffer_t *buffer)
{
	cm2_schema_writer_t writer = { buffer_sink, buffer };

	buffer->length = 0;
	router_state_encode(state, rcontext, &writer);
}

/*
 * The router's schema (design-router.md 5.3): a random canonical state
 * of each kind encodes and restores to an equal state; the check refuses
 * a bit beyond the kind's rows, a cell address of a row without a
 * combiner, and an ejector stage bit of a row without a combiner or
 * beyond the field's six bits.
 */
static void
test_schema(test_context_t *context)
{
	array_gen_seed(&draws, 3);
	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		const kind_counts_t *n = &kinds[k];
		router_context_t rcontext = { .chips = 64, .kind = n->kind };
		router_state_t *state = calloc(2, sizeof(*state));
		byte_buffer_t buffer = { 0 };
		cm2_schema_difference_t difference;
		cm2_error_t error;

		if (!TEST_REQUIRE(context, state != NULL, "out of memory"))
			return;
		buffer.size = router_state_max_bytes(&rcontext);
		buffer.bytes = malloc(buffer.size);
		if (!TEST_REQUIRE(context, buffer.bytes != NULL,
		    "out of memory")) {
			free(state);
			return;
		}
		random_state(n, &rcontext, &state[0]);
		TEST_CHECK_STATUS(context, router_state_check(&state[0],
		    &rcontext, &error), CM2_OK, &error);
		encode_state(&state[0], &rcontext, &buffer);
		/* A restore takes the parameters of the router it fills. */
		state[1].kind = n->kind;
		state[1].chips = rcontext.chips;
		TEST_CHECK_STATUS(context, router_state_restore(&state[1],
		    &rcontext, buffer.bytes, buffer.length, &error), CM2_OK,
		    &error);
		bzero(&difference, sizeof(difference));
		TEST_CHECK(context, !router_state_differs(&state[0], &state[1],
		    &rcontext, CM2_SCHEMA_COMPARED, &difference),
		    "%s: the restored state differs", n->name);

		state[0].chip[3].live.empty_p = (uint8_t)(1U << n->rows);
		TEST_CHECK_STATUS(context, router_state_check(&state[0],
		    &rcontext, &error), CM2_ERR_INVALID, &error);
		state[0].chip[3].live.empty_p = 0;
		if (n->combining < 6) {
			state[0].chip[3].live.cell_address[n->combining] = 1;
			TEST_CHECK_STATUS(context, router_state_check(
			    &state[0], &rcontext, &error), CM2_ERR_INVALID,
			    &error);
			state[0].chip[3].live.cell_address[n->combining] = 0;
		}
		state[0].chip[3].live.eject_stage[2] =
		    (uint8_t)(1U << n->combining);
		TEST_CHECK_STATUS(context, router_state_check(&state[0],
		    &rcontext, &error), CM2_ERR_INVALID, &error);
		state[0].chip[3].live.eject_stage[2] = 0x40;
		TEST_CHECK_STATUS(context, router_state_check(&state[0],
		    &rcontext, &error), CM2_ERR_INVALID, &error);
		free(buffer.bytes);
		free(state);
	}
}

/* A restore's destination, the copy it must still equal, and its kind. */
typedef struct restore_target {
	router_state_t		*state;
	const router_state_t	*unchanged;
	router_context_t	 rcontext;
	const char		*kind_name;
} restore_target_t;

/*
 * Restoring length bytes into the target is refused with the expected
 * status and leaves every byte of the destination as it was.
 */
static void
check_refused(test_context_t *context, const restore_target_t *target,
    const uint8_t *bytes, size_t length, cm2_status_t expected,
    const char *what)
{
	cm2_error_t error;

	TEST_CHECK_STATUS(context, router_state_restore(target->state,
	    &target->rcontext, bytes, length, &error), expected, &error);
	TEST_CHECK(context, memcmp(target->state, target->unchanged,
	    sizeof(*target->state)) == 0, "%s: %s: the refused restore "
	    "changed its destination", target->kind_name, what);
}

/*
 * The router's restore refuses, changing nothing (design-router.md 5.3;
 * design-state-schema.md 6.2, 6.3): as a mismatch, a saved form of
 * another chip kind or chip count; as invalid, a chip field beyond its
 * width, a bit beyond the kind's rows, a cell address or an ejector
 * stage bit of a row without a combiner, a stage beyond its six bits,
 * every truncation of the header and the first chips, half
 * and all but one byte of the form, and a form longer than its longest.
 * Each destination is a random state, so a partial write would show.
 */
static void
test_restore_refusals(test_context_t *context)
{
	enum { CHIPS = 64, PREFIXES = 256 };
	router_state_t *state = calloc(3, sizeof(*state));
	router_state_t *source, *destination, *unchanged;
	byte_buffer_t saved = { 0 }, altered = { 0 };

	if (!TEST_REQUIRE(context, state != NULL, "out of memory"))
		return;
	source = &state[0];
	destination = &state[1];
	unchanged = &state[2];
	array_gen_seed(&draws, 5);
	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		const kind_counts_t *n = &kinds[k];
		const kind_counts_t *other =
		    &kinds[(k + 1) % CM2_NITEMS(kinds)];
		restore_target_t same = {
			destination, unchanged,
			{ .chips = CHIPS, .kind = n->kind }, n->name,
		};
		restore_target_t other_kind = {
			destination, unchanged,
			{ .chips = CHIPS, .kind = other->kind }, n->name,
		};
		router_context_t half = { .chips = CHIPS / 2, .kind = n->kind };
		router_live_t *last = &source->chip[CHIPS - 1].live;
		size_t longest = router_state_max_bytes(&same.rcontext);

		/* Room for one byte above the longest form. */
		saved.size = altered.size = longest + 1;
		saved.bytes = malloc(saved.size);
		altered.bytes = malloc(altered.size);
		if (!TEST_REQUIRE(context, saved.bytes != NULL &&
		    altered.bytes != NULL, "out of memory")) {
			free(saved.bytes);
			free(altered.bytes);
			break;
		}
		random_state(n, &same.rcontext, source);
		encode_state(source, &same.rcontext, &saved);
		TEST_CHECK(context, saved.length == longest, "%s: a saved form "
		    "of %zu bytes, not its longest, %zu", n->name,
		    saved.length, longest);
		random_state(n, &same.rcontext, destination);
		bcopy(destination, unchanged, sizeof(*unchanged));

		for (size_t cut = 0; cut < saved.length && cut < PREFIXES;
		    cut++)
			check_refused(context, &same, saved.bytes, cut,
			    CM2_ERR_INVALID, "a truncated form");
		check_refused(context, &same, saved.bytes, saved.length / 2,
		    CM2_ERR_INVALID, "half the form");
		check_refused(context, &same, saved.bytes, saved.length - 1,
		    CM2_ERR_INVALID, "all but the last byte");
		saved.bytes[saved.length] = 0;
		check_refused(context, &same, saved.bytes, saved.length + 1,
		    CM2_ERR_INVALID, "a form above its longest");

		/* A parameter must equal the destination's. */
		random_state(other, &other_kind.rcontext, destination);
		bcopy(destination, unchanged, sizeof(*unchanged));
		check_refused(context, &other_kind, saved.bytes, saved.length,
		    CM2_ERR_MISMATCH, "another chip kind");
		random_state(n, &same.rcontext, destination);
		bcopy(destination, unchanged, sizeof(*unchanged));
		random_state(n, &half, source);
		encode_state(source, &half, &altered);
		check_refused(context, &same, altered.bytes, altered.length,
		    CM2_ERR_MISMATCH, "another chip count");

		/* Fields beyond their bounds, on the last chip. */
		random_state(n, &same.rcontext, source);
		last->empty_p = 0xff;
		encode_state(source, &same.rcontext, &altered);
		check_refused(context, &same, altered.bytes, altered.length,
		    CM2_ERR_INVALID, "empty-p beyond its width");
		last->empty_p = (uint8_t)(1U << n->rows);
		encode_state(source, &same.rcontext, &altered);
		check_refused(context, &same, altered.bytes, altered.length,
		    CM2_ERR_INVALID, "empty-p beyond the kind's rows");
		last->empty_p = 0;
		if (n->combining < 6) {
			last->cell_address[n->combining] = 1;
			encode_state(source, &same.rcontext, &altered);
			check_refused(context, &same, altered.bytes,
			    altered.length, CM2_ERR_INVALID,
			    "a cell address without a combiner");
			last->cell_address[n->combining] = 0;
		}
		last->eject_stage[2] = (uint8_t)(1U << n->combining);
		encode_state(source, &same.rcontext, &altered);
		check_refused(context, &same, altered.bytes, altered.length,
		    CM2_ERR_INVALID, "a stage bit without a combiner");
		last->eject_stage[2] = 0xff;
		encode_state(source, &same.rcontext, &altered);
		check_refused(context, &same, altered.bytes, altered.length,
		    CM2_ERR_INVALID, "a stage beyond its width");
		free(saved.bytes);
		free(altered.bytes);
		saved.bytes = altered.bytes = NULL;
	}
	free(state);
}

/* Whether two layout functions write the same text, and some. */
static bool
same_layout(void (*a)(const cm2_schema_writer_t *),
    void (*b)(const cm2_schema_writer_t *))
{
	static uint8_t text[2][8192];
	byte_buffer_t buffer[2] = {
		{ .bytes = text[0], .size = sizeof(text[0]) },
		{ .bytes = text[1], .size = sizeof(text[1]) },
	};
	cm2_schema_writer_t writer[2] = {
		{ buffer_sink, &buffer[0] }, { buffer_sink, &buffer[1] },
	};

	a(&writer[0]);
	b(&writer[1]);
	return (buffer[0].length > 0 && buffer[0].length < sizeof(text[0]) &&
	    buffer[0].length == buffer[1].length &&
	    memcmp(text[0], text[1], buffer[0].length) == 0);
}

/*
 * The router's schema hooks of the part interface (design-router.md
 * 7.1), which the snapshot's array root takes it through: encode writes
 * router_state_encode()'s form, at most max_bytes long, restore reads it
 * into another machine's router to a state differs finds equal, and
 * layout writes router_state_layout()'s lines.
 */
static void
test_part_hooks(test_context_t *context)
{
	const cm2_array_part_ops_t *ops = &router_part_ops;

	array_gen_seed(&draws, 9);
	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		const kind_counts_t *n = &kinds[k];
		array_gen_machine_t from, to;
		router_context_t rcontext = { .chips = 4, .kind = n->kind };
		byte_buffer_t form = { 0 }, direct = { 0 };
		cm2_schema_writer_t writer = { buffer_sink, &form };
		cm2_schema_difference_t difference;
		cm2_error_t error;

		if (!open_machine(context, &from, 64, n->kind))
			return;
		if (!open_machine(context, &to, 64, n->kind)) {
			array_gen_machine_destroy(&from);
			return;
		}
		random_state(n, &rcontext, router_current(from.net.router));
		form.size = ops->max_bytes(from.net.router);
		direct.size = form.size;
		form.bytes = malloc(form.size);
		direct.bytes = malloc(direct.size);
		if (!TEST_REQUIRE(context, form.bytes != NULL &&
		    direct.bytes != NULL, "out of memory"))
			goto next;
		TEST_CHECK(context, form.size ==
		    router_state_max_bytes(&rcontext), "%s: max_bytes %zu",
		    n->name, form.size);
		ops->encode(from.net.router, &writer);
		encode_state(router_current(from.net.router), &rcontext,
		    &direct);
		TEST_CHECK(context, form.length > 0 &&
		    form.length == direct.length && memcmp(form.bytes,
		    direct.bytes, form.length) == 0, "%s: encode is not "
		    "router_state_encode()'s form", n->name);
		TEST_CHECK_STATUS(context, ops->restore(to.net.router,
		    (const uint64_t[CM2_ARRAY_MAX_SECTIONS]){ 0 }, form.bytes,
		    form.length, &error), CM2_OK, &error);
		TEST_CHECK(context, !ops->differs(from.net.router,
		    to.net.router, &difference), "%s: the restored router "
		    "differs at %s", n->name, difference.path);

		TEST_CHECK(context, same_layout(ops->layout,
		    router_state_layout), "%s: layout is not "
		    "router_state_layout()'s", n->name);
next:
		free(form.bytes);
		free(direct.bytes);
		array_gen_machine_destroy(&from);
		array_gen_machine_destroy(&to);
	}
}

/*
 * The bit of match box (i, j), i < j, among K combining rows: T(K - 2 -
 * i) + (j - i - 1), T(n) = n(n + 1) / 2, the order of TMC's match-box
 * location tables (design-router.md 6.11).
 */
static uint32_t
box_bit(const kind_counts_t *n, uint32_t i, uint32_t j)
{
	uint32_t t = n->combining - 2 - i;

	return (t * (t + 1) / 2 + (j - i - 1));
}

/* A ROUTE INSTR of the given fields, odd 0. */
static uint16_t
route_instr(uint32_t cycle, uint32_t check, uint32_t snarf)
{
	uint16_t instr = 0;

	instr = instr_put(instr, INSTR_ROUTE_CYCLE, (uint16_t)cycle);
	instr = instr_put(instr, INSTR_ROUTE_CHECK, (uint16_t)check);
	return (instr_put(instr, INSTR_ROUTE_SNARF, (uint16_t)snarf));
}

/* The idle cycle field, at which no column holds or decides. */
#define IDLE_CYCLE	62

/* The check code that passes every bit. */
#define CHECK_EITHER	3

/*
 * A machine of a kind ready to route: every chip's columns neither valve
 * nor merge, its last cycle is the idle 62, under which every column
 * shifts (design-router.md 6.8), and every other router field is 0.
 */
static bool
open_routing(test_context_t *context, array_gen_machine_t *machine,
    const kind_counts_t *n, uint32_t chips)
{
	if (!open_machine(context, machine, chips * 16, n->kind))
		return (false);
	for (uint32_t chip = 0; chip < chips; chip++) {
		router_live_t *live = &router_chip(machine, chip)->live;

		for (uint32_t d = 0; d < 12; d++)
			live->dimension[d] = (uint16_t)low(2 * n->rows);
		live->last_cycle = IDLE_CYCLE;
	}
	return (true);
}

/* Issue a bundle; it must not stop. */
static bool
bundle_runs(test_context_t *context, array_gen_machine_t *machine,
    const cm2_bundle_t *bundle, const char *what)
{
	if (!issue(context, machine, bundle))
		return (false);
	return (TEST_REQUIRE(context, strcmp(stop_of(machine).reason,
	    "none") == 0, "%s: the bundle stopped with %s", what,
	    stop_of(machine).reason));
}

/* Issue a ROUTE; it must not stop. */
static bool
route_runs(test_context_t *context, array_gen_machine_t *machine,
    uint16_t instr, const char *what)
{
	cm2_bundle_t route = bundle_of(ARRAY_OP_ROUTE, instr);

	return (bundle_runs(context, machine, &route, what));
}

/*
 * The decision rule as design-router.md 6.7 states it in words, computed
 * row by row here, independently of the rule's grant and full signals:
 * at most one row valves, the first row from the top that either holds
 * a message whose address bit is 1 or has desperation routing enabled
 * with every row above it holding a message, and none when the wire is
 * bad; every row at or below the first hole merges, a hole being a row
 * with no message or the valved row.
 */
static uint16_t
decision_in_words(uint32_t rows, uint32_t address, uint32_t present,
    uint32_t desperate, bool bad_wire)
{
	uint32_t valved = rows, first_hole = rows;
	uint16_t dimension = 0;

	for (uint32_t r = 0; r < rows && !bad_wire; r++) {
		bool above_full = (present & low(r)) == low(r);

		if (((address & present) >> r & 1) != 0 ||
		    ((desperate >> r & 1) != 0 && above_full)) {
			valved = r;
			break;
		}
	}
	for (uint32_t r = 0; r < rows; r++) {
		if ((present >> r & 1) == 0 || r == valved) {
			first_hole = r;
			break;
		}
	}
	for (uint32_t r = 0; r < rows; r++) {
		if (r != valved)
			dimension = (uint16_t)(dimension | 1U << (2 * r));
		if (r < first_hole)
			dimension = (uint16_t)(dimension | 1U << (2 * r + 1));
	}
	return (dimension);
}

/*
 * The decision rule exhaustively over 5-row and 7-row columns: every
 * address, present and desperation bit of every row and both states of
 * the wire (design-router.md 6.7, 11.2; inference router-heart-decision).
 */
static void
test_decision_exhaustive(test_context_t *context)
{
	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		const kind_counts_t *n = &kinds[k];
		router_counts_t counts = router_counts_of(n->kind);
		uint32_t inputs = 3 * n->rows + 1;
		uint32_t mismatches = 0;

		for (uint32_t x = 0; x < UINT32_C(1) << inputs; x++) {
			uint32_t address = x & low(n->rows);
			uint32_t present = x >> n->rows & low(n->rows);
			uint32_t desperate = x >> (2 * n->rows) & low(n->rows);
			bool bad = (x >> (3 * n->rows) & 1) != 0;
			uint16_t got = router_column_decision(&counts, address,
			    present, desperate, bad);
			uint16_t want = decision_in_words(n->rows, address,
			    present, desperate, bad);

			if (got != want && mismatches++ < 4)
				TEST_CHECK(context, false, "%s: address 0x%x "
				    "present 0x%x desperate 0x%x bad %d: "
				    "decided 0x%04x, expected 0x%04x",
				    n->name, address, present, desperate,
				    (int)bad, got, want);
		}
		TEST_CHECK(context, mismatches == 0, "%s: %u decisions "
		    "differ", n->name, mismatches);
	}
}

/*
 * The decisions a ROUTE makes (design-router.md 6.4 step 4, 6.7): with
 * every column shifting and none valving or merging, the ROUTE moves
 * S(d) into H(d) and H(d - 1) into S(d), so a column decides from the
 * old S(d) as its present bits and the old H(d - 1) as its address bits,
 * the latches after the shift. Cycle 11 makes column 5 alone decide;
 * cycle 61 makes every column decide, column 0 from the rows' inputs,
 * here the view's RBI with every row holding a message. A ROUTE of the
 * idle cycle decides nothing and records no router-heart-decision.
 */
static void
test_decisions_in_route(test_context_t *context)
{
	array_gen_seed(&draws, 7);
	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		const kind_counts_t *n = &kinds[k];
		static const uint32_t cycles[] = { IDLE_CYCLE, 11, 61 };

		for (size_t c = 0; c < CM2_NITEMS(cycles); c++) {
			array_gen_machine_t machine;
			router_chip_t before;
			router_live_t *live;
			uint16_t want[12];

			if (!open_routing(context, &machine, n, 2))
				return;
			live = &router_chip(&machine, 0)->live;
			for (uint32_t d = 0; d < 12; d++) {
				live->cell_s[d] = (uint8_t)random_bits(n->rows);
				live->cell_h[d] = (uint8_t)random_bits(n->rows);
			}
			live->desperate = (uint8_t)random_bits(n->rows);
			live->bad_wire = (uint16_t)random_bits(12);
			router_chip(&machine, 0)->deferred.rbi =
			    (uint8_t)random_bits(n->rows);
			before = *router_chip(&machine, 0);
			for (uint32_t d = 0; d < 12; d++) {
				uint32_t address = d == 0 ?
				    before.deferred.rbi :
				    before.live.cell_h[d - 1];
				bool decides = cycles[c] == 61 ||
				    cycles[c] == 2 * d + 1;

				want[d] = decides ? decision_in_words(n->rows,
				    address, before.live.cell_s[d],
				    before.live.desperate,
				    (before.live.bad_wire >> d & 1) != 0) :
				    before.live.dimension[d];
			}
			if (!route_runs(context, &machine, route_instr(
			    cycles[c], CHECK_EITHER, 0), n->name)) {
				array_gen_machine_destroy(&machine);
				return;
			}
			for (uint32_t d = 0; d < 12; d++)
				TEST_CHECK(context, live->dimension[d] ==
				    want[d], "%s cycle %u column %u: register "
				    "0x%04x, expected 0x%04x", n->name,
				    cycles[c], d, live->dimension[d], want[d]);
			TEST_CHECK(context, recorded(&machine,
			    CM2_INFERENCE_ROUTER_HEART_DECISION) ==
			    (cycles[c] != IDLE_CYCLE), "%s cycle %u: "
			    "router-heart-decision recorded %d", n->name,
			    cycles[c], (int)recorded(&machine,
			    CM2_INFERENCE_ROUTER_HEART_DECISION));
			array_gen_machine_destroy(&machine);
		}
	}
}

/*
 * One message through a Boxer's heart under the 1991 schedule, which
 * issues cycle 0, 1, 2 and so on, so the last cycle is always one less
 * than the current (design-router.md 6.8, the worked example). Row 0
 * holds the message and feeds it from the view's RBI, one bit per ROUTE:
 * its present bit, the twelve address bits, the bank bits, the processor
 * bits and data. Every wire is bad, so no row valves and the address
 * bits may be anything; rows 1 to 6 hold nothing and merge from each
 * column's decision on, which moves nothing. The present bit leaves
 * column 11 at cycle 24, address bit a_d at 25 + d, the bank bits at 37
 * and 38 and the processor bits at 39 to 42: bit k of the message at
 * cycle 24 + k. Column 0 holds a_0 in H(0) from cycle 2 through cycle 13
 * (last cycle 2 to 12) while a_1 to a_11 pass through S(0).
 */
static void
test_message_through_heart(test_context_t *context)
{
	/* present, a_0..a_11 (0xa5d, low bit first), bank, processor, data */
	static const uint8_t message[] = {
		1, 1, 0, 1, 1, 1, 0, 1, 0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1,
		0, 1, 1, 0,
	};
	const kind_counts_t *n = &kinds[1];
	array_gen_machine_t machine;
	router_chip_t *chip;

	if (!open_routing(context, &machine, n, 2))
		return;
	chip = router_chip(&machine, 0);
	chip->live.bad_wire = 0x0fff;
	chip->live.empty_p = 0x7e;		/* row 0 holds a message */
	chip->live.last_cycle = 63;
	for (uint32_t t = 0; t < 50; t++) {
		uint32_t expected_exit = t >= 24 && t - 24 <
		    CM2_NITEMS(message) ? message[t - 24] : 0;
		char what[32];

		chip->deferred.rbi = t < CM2_NITEMS(message) ? message[t] : 0;
		(void)snprintf(what, sizeof(what), "cycle %u", t);
		if (!route_runs(context, &machine, route_instr(t, CHECK_EITHER,
		    0), what))
			break;
		TEST_CHECK(context, chip->live.exit[0] == expected_exit,
		    "cycle %u: exit bits 0x%02x, expected 0x%02x", t,
		    chip->live.exit[0], expected_exit);
		if (t >= 2 && t <= 13)
			TEST_CHECK(context, (chip->live.cell_h[0] & 1) ==
			    message[1], "cycle %u: H(0) of row 0 %u, expected "
			    "a_0 %u", t, chip->live.cell_h[0] & 1, message[1]);
	}
	array_gen_machine_destroy(&machine);
}

/*
 * The message the crossing tests inject: present, a_0..a_11 (a_0 1),
 * bank 1 0, processor 1 0 1 1, data 1 1 0, bit k in the llsr of cycle k.
 */
static const uint8_t crossing_message[] = {
	1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 0, 1, 1, 1, 1, 0,
};

/*
 * The receiver's exit bit after the ROUTE of cycle t: message bit k at
 * cycle 24 + k, with a_0, bit 1, cleared by the crossing.
 */
static uint32_t
crossing_exit(uint32_t t)
{
	if (t < 24 || t - 24 >= CM2_NITEMS(crossing_message) || t == 25)
		return (0);
	return (crossing_message[t - 24]);
}

/*
 * The llsr of design-router.md 3.3 on a machine of two chips, which are
 * each other's far chip on dimension 0: per bit, a NOP with CUBE-CNTL 2,
 * under which chip 0, the even chip, drives its pins with its wire
 * outputs (WDS 19) and chip 1 latches all twelve (WDR 18); a LOADA; a
 * NOP with CUBE-CNTL 3, chip 1 sending and chip 0 latching; and a ROUTE
 * of the schedule's next cycle. Processor 0 of chip 0 requests and is
 * granted row 0, its only free injector row, and injects a message from
 * its R, one bit per llsr, with address bit a_0 1 and the others 0.
 *
 * Chip 0's column 0 decides at cycle 1 to valve row 0, so from cycle 2
 * the message leaves on wire 0: the bits passing S(0) while the column
 * holds, then a_0 complemented at the release, since crossing dimension
 * 0 changes the relative address's bit 0 (manual 7.2), then the rest
 * from H(0). Chip 1's empty column 0 merges every row from cycle 2, so
 * its bottom row takes what arrived on wire 0 in the same llsr. Each of
 * chip 1's columns then merges every row above the message, which moves
 * it up one row per column until row 0, so it leaves chip 1's column 11
 * in row 0 at the cycles it would have left chip 0, bit k at cycle
 * 24 + k, with a_0 cleared (crossing_exit()); chip 0's exit bits stay
 * 0.
 */
static void
test_message_crosses_dimension(test_context_t *context)
{
	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		const kind_counts_t *n = &kinds[k];
		cm2_bundle_t send_even = bundle_of(ARRAY_OP_NOP, 0);
		cm2_bundle_t send_odd = bundle_of(ARRAY_OP_NOP, 0);
		cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0);
		array_gen_machine_t machine;
		router_chip_t *sender, *receiver;

		send_even.section[0].fields.cube_cntl = 2;
		send_odd.section[0].fields.cube_cntl = 3;
		if (!open_routing(context, &machine, n, 2))
			return;
		for (uint32_t chip = 0; chip < 2; chip++) {
			restore_item(&machine, CM2_ARRAY_ITEM_CHIP,
			    CM2_ARRAY_CHIP_WDS, chip, CUBE_ROUTER_WIRES);
			restore_item(&machine, CM2_ARRAY_ITEM_CHIP,
			    CM2_ARRAY_CHIP_WDR, chip, 18);
			router_chip(&machine, chip)->live.empty_p =
			    (uint8_t)low(n->rows);
			router_chip(&machine, chip)->live.last_cycle = 63;
		}
		sender = router_chip(&machine, 0);
		receiver = router_chip(&machine, 1);
		sender->live.inject_p = 0x01;
		set_plane(&machine, CM2_ARRAY_PLANE_FLAG6, 0, 0x0001);
		for (uint32_t t = 0; t < 48; t++) {
			uint32_t bit = t < CM2_NITEMS(crossing_message) ?
			    crossing_message[t] : 0;
			uint32_t want = crossing_exit(t);
			char what[48];

			set_plane(&machine, CM2_ARRAY_PLANE_R, 0,
			    (uint16_t)bit);
			(void)issue(context, &machine, &send_even);
			(void)issue(context, &machine, &loada);
			(void)issue(context, &machine, &send_odd);
			(void)snprintf(what, sizeof(what), "%s cycle %u",
			    n->name, t);
			if (!route_runs(context, &machine, route_instr(t,
			    CHECK_EITHER, 0), what))
				break;
			TEST_CHECK(context, receiver->live.exit[0] == want &&
			    sender->live.exit[0] == 0, "%s cycle %u: exit bits "
			    "0x%02x and 0x%02x, expected 0x%02x and 0", n->name,
			    t, receiver->live.exit[0], sender->live.exit[0],
			    want);
		}
		/* Row 0 valves: NOT valve, bit 0, is clear. */
		TEST_CHECK(context, (sender->live.dimension[0] & 1) == 0,
		    "%s: chip 0's column 0 does not valve row 0", n->name);
		array_gen_machine_destroy(&machine);
	}
}

/* Restore one memory word of a chip with the check bits ECC mode reads. */
static void
restore_word(array_gen_machine_t *machine, uint32_t chip, uint32_t row,
    uint16_t word)
{
	cm2_array_item_t item = {
		.kind = CM2_ARRAY_ITEM_MEMORY, .field = CM2_ARRAY_MEMORY_DATA,
		.chip = chip, .row = row,
	};

	(void)cm2_array_restore(machine->array, &item, word, NULL);
	item.field = CM2_ARRAY_MEMORY_CHECK;
	(void)cm2_array_restore(machine->array, &item, ecc_check_bits(word),
	    NULL);
}

/*
 * A send as the 1991 microcode makes its request (inference
 * request-write): test_message_crosses_dimension's message on
 * the same two chips, but REQUEST starts stale and the processor sets it
 * the way a send does, through its llsrs. Each llsr is the 1991 llsr
 * macro's four bundles with their CUBE-CNTL codes (`router-uc.lisp`, the
 * llsr and route macros):
 *
 * - a LOADB with CUBE-CNTL 2 that loads R from the llsr's memory row and
 *   COND from flag 2, the test flag, the macro's default;
 * - a LOADA with BSEL and CUBE-CNTL 1, which under WDS 19 loads B from
 *   the route bus;
 * - a STORE with CUBE-CNTL 3, whose write flag is 6 in the llsr that
 *   requests and 7, the sink, in the others;
 * - a ROUTE with CUBE-CNTL 4.
 *
 * Chip 0's processor 0 holds the message in rows 0 to 47, bit t in row t,
 * so its R carries bit t into the ROUTE of cycle t, as the injected row
 * takes it. The send's set-up clears the test flag of every processor
 * before the first petit cycle, so COND is 0 everywhere when the STORE
 * of cycle 0 writes flag 6 from the send bit, the message's present bit
 * (`router-uc.lisp`, DELIVERY-SETUP and phase 1). REQUEST must still
 * take R: processor 0, whose R is 1, requests, and processor 5, which
 * held a stale request and reads R 0, no longer does. The message then
 * crosses dimension 0 and leaves chip 1's column 11 as in
 * test_message_crosses_dimension.
 *
 * The send also writes flag 6 in the llsr of cycle 63 before; the test
 * starts at cycle 0 and leaves that llsr out, since no source settles
 * what a granted row takes in the ROUTE of cycle 63.
 */
static void
test_send_requests_in_llsr(test_context_t *context)
{
	enum { CYCLES = 48, REQUEST_FLAG = 6, SINK_FLAG = 7, TEST_FLAG = 2 };

	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		const kind_counts_t *n = &kinds[k];
		cm2_bundle_t loadb = bundle_of(ARRAY_OP_LOADB,
		    instr_put(0, INSTR_LOADB_COND, TEST_FLAG));
		cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA,
		    instr_put(0, INSTR_LOADA_BSEL, 1));
		array_gen_machine_t machine;
		router_chip_t *sender, *receiver;

		loadb.section[0].fields.cube_cntl = 2;
		loada.section[0].fields.cube_cntl = 1;
		if (!open_routing(context, &machine, n, 2))
			return;
		for (uint32_t chip = 0; chip < 2; chip++) {
			restore_item(&machine, CM2_ARRAY_ITEM_CHIP,
			    CM2_ARRAY_CHIP_WDS, chip, CUBE_ROUTER_WIRES);
			restore_item(&machine, CM2_ARRAY_ITEM_CHIP,
			    CM2_ARRAY_CHIP_WDR, chip, 18);
			router_chip(&machine, chip)->live.empty_p =
			    (uint8_t)low(n->rows);
			router_chip(&machine, chip)->live.last_cycle = 63;
			set_plane(&machine, CM2_ARRAY_PLANE_FLAG0 + TEST_FLAG,
			    chip, 0);
			for (uint32_t t = 0; t < CYCLES; t++)
				restore_word(&machine, chip, t, chip == 0 &&
				    t < CM2_NITEMS(crossing_message) ?
				    crossing_message[t] : 0);
		}
		sender = router_chip(&machine, 0);
		receiver = router_chip(&machine, 1);
		sender->live.inject_p = 0x01;
		set_plane(&machine, CM2_ARRAY_PLANE_FLAG6, 0, 0x0020);
		for (uint32_t t = 0; t < CYCLES; t++) {
			uint8_t flagw = t == 0 ? REQUEST_FLAG : SINK_FLAG;
			cm2_bundle_t store = bundle_of(ARRAY_OP_STORE,
			    instr_put(0, INSTR_STORE_FLAGW, flagw));
			cm2_bundle_t route = bundle_of(ARRAY_OP_ROUTE,
			    route_instr(t, CHECK_EITHER, 0));
			uint32_t want = crossing_exit(t);
			char what[48];

			store.section[0].fields.cube_cntl = 3;
			route.section[0].fields.cube_cntl = 4;
			loadb.section[0].fields.maddr = t;
			(void)issue(context, &machine, &loadb);
			(void)issue(context, &machine, &loada);
			(void)issue(context, &machine, &store);
			if (t == 0) {
				TEST_CHECK(context, plane(&machine,
				    CM2_ARRAY_PLANE_COND, 0) == 0,
				    "%s: COND 0x%04x, expected 0", n->name,
				    plane(&machine, CM2_ARRAY_PLANE_COND, 0));
				TEST_CHECK(context, plane(&machine,
				    CM2_ARRAY_PLANE_FLAG6, 0) == 0x0001,
				    "%s: the STORE left REQUEST 0x%04x, "
				    "expected 0x0001", n->name, plane(&machine,
				    CM2_ARRAY_PLANE_FLAG6, 0));
			}
			(void)snprintf(what, sizeof(what), "%s cycle %u",
			    n->name, t);
			if (!bundle_runs(context, &machine, &route, what))
				break;
			TEST_CHECK(context, receiver->live.exit[0] == want &&
			    sender->live.exit[0] == 0, "%s cycle %u: exit bits "
			    "0x%02x and 0x%02x, expected 0x%02x and 0", n->name,
			    t, receiver->live.exit[0], sender->live.exit[0],
			    want);
		}
		array_gen_machine_destroy(&machine);
	}
}

/* How a chip's router came to deliver before the bus is read. */
typedef enum bus_read_case {
	BUS_READ_REGISTER,	/* a RUG write of register 28 under WDS 19 */
	BUS_READ_LATCH,		/* a latch deliver under WDS 19 */
	BUS_READ_WDS_SWITCH,	/* a latch deliver under WDS 18, then WDS 19 */
	BUS_READ_COUNT
} bus_read_case_t;

/*
 * Register 28 on a Beta: heart-out in bits 0 to 4, one per row, and
 * deliver-p in the four bits above them, one per combining row.
 */
#define BETA_HEART_OUT_ROW_0		0x01
#define BETA_DELIVER_P_ROW_0		(0x01 << 5)
#define BETA_DELIVER_ALL		(0x0f << 5)

/*
 * A forward read of the route bus while a combining row delivers raises
 * no stop and records router-eject, whatever set deliver-p and whatever
 * WDS the chip had then; the ROUTEs before it, which shift the stages,
 * record nothing about the ejector. On a Beta, chip 0's row 0 delivers to
 * processor 0 and heart-out holds 1 in row 0. Either a RUG write of
 * register 28 sets heart-out and deliver-p, as TMC's ejector tester does,
 * and four forward ROUTEs follow; or the first of the four ROUTEs is a
 * latch deliver, under WDS 19 or under WDS 18 with the chip's WDS
 * becoming 19 after the four. Then a LOADA with BSEL, which under WDS 19
 * reads the bus. Heart-out's bit enters the router output in the first
 * ROUTE and the three stages in the next three, the last gated by
 * deliver-p, so the LOADA loads 1 into processor 0, four ROUTEs after the
 * write as in the ejector tester (ejector-tester.lisp,
 * SEND-SLICE-TO-COMBINER-FOR-PROCESSOR). A latch deliver loads the last
 * stage with the deliver-p before it, 0, which the later ROUTEs replace.
 */
static void
test_route_bus_read_records(test_context_t *context)
{
	for (int c = 0; c < BUS_READ_COUNT; c++) {
		cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA,
		    instr_put(0, INSTR_LOADA_BSEL, 1));
		uint32_t first_snarf = ROUTE_SNARF_NONE;
		array_gen_machine_t machine;
		cm2_array_stop_info_t stop;
		bool ran = true;

		if (!open_routing(context, &machine, &kinds[0], 2))
			return;
		if (c == BUS_READ_REGISTER) {
			const uint16_t values[2] = {
				BETA_HEART_OUT_ROW_0 | BETA_DELIVER_P_ROW_0,
				0,
			};

			restore_item(&machine, CM2_ARRAY_ITEM_CHIP,
			    CM2_ARRAY_CHIP_WDS, 0, CUBE_ROUTER_WIRES);
			ran = register_write(context, &machine, 28, values, 2);
		} else {
			router_chip(&machine, 0)->live.fwd_msgp = 0x01;
			router_chip(&machine, 0)->live.checking = 0x01;
			set_heart_out(router_chip(&machine, 0),
			    BETA_HEART_OUT_ROW_0);
			restore_item(&machine, CM2_ARRAY_ITEM_CHIP,
			    CM2_ARRAY_CHIP_WDS, 0, c == BUS_READ_LATCH ?
			    CUBE_ROUTER_WIRES : CUBE_ROUTER_WIRES - 1);
			first_snarf = ROUTE_SNARF_LATCH_DELIVER;
		}
		for (int r = 0; r < 4 && ran; r++)
			ran = route_runs(context, &machine, route_instr(
			    IDLE_CYCLE, CHECK_EITHER, r == 0 ? first_snarf :
			    ROUTE_SNARF_NONE), "a ROUTE before the read");
		TEST_CHECK(context, router_chip(&machine, 0)->live.deliver_p ==
		    0x01, "case %d: deliver-p 0x%02x before the read, "
		    "expected 0x01", c,
		    router_chip(&machine, 0)->live.deliver_p);
		if (c == BUS_READ_WDS_SWITCH)
			restore_item(&machine, CM2_ARRAY_ITEM_CHIP,
			    CM2_ARRAY_CHIP_WDS, 0, CUBE_ROUTER_WIRES);
		if (ran) {
			TEST_CHECK(context, !recorded(&machine,
			    CM2_INFERENCE_ROUTER_EJECT), "case %d: the ROUTEs "
			    "recorded router-eject before the read", c);
			(void)issue(context, &machine, &loada);
			stop = stop_of(&machine);
			TEST_CHECK(context, strcmp(stop.reason, "none") == 0,
			    "case %d: the read of the route bus stopped with "
			    "%s, part %s, chip %u", c, stop.reason,
			    stop.part != NULL ? stop.part : "none", stop.chip);
			TEST_CHECK(context, plane(&machine, CM2_ARRAY_PLANE_B,
			    0) == 0x0001, "case %d: the route bus loaded "
			    "0x%04x, expected 0x0001", c, plane(&machine,
			    CM2_ARRAY_PLANE_B, 0));
			TEST_CHECK(context, recorded(&machine,
			    CM2_INFERENCE_ROUTER_EJECT), "case %d: "
			    "router-eject not recorded", c);
		}
		array_gen_machine_destroy(&machine);
	}
}

/*
 * The 1991 llsr's four bundles on the machine's one section
 * (router-uc.lisp, the llsr macro): a LOADB, a LOADA with BSEL, which
 * under WDS 19 loads B from the route bus, a STORE whose CUBE field, 0,
 * makes the parity command nop, and a ROUTE of cycle field cycle, check
 * either and snarf code snarf. *received takes chip 0's B after the
 * LOADA, what the llsr receives. False if a bundle failed or stopped.
 */
static bool
llsr(test_context_t *context, array_gen_machine_t *machine, uint32_t cycle,
    uint32_t snarf, uint16_t *received)
{
	cm2_bundle_t loadb = bundle_of(ARRAY_OP_LOADB, 0);
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA,
	    instr_put(0, INSTR_LOADA_BSEL, 1));
	cm2_bundle_t store = bundle_of(ARRAY_OP_STORE,
	    instr_put(0, INSTR_STORE_FLAGW, 7));

	if (!bundle_runs(context, machine, &loadb, "the llsr's LOADB"))
		return (false);
	if (!bundle_runs(context, machine, &loada, "the llsr's LOADA"))
		return (false);
	*received = plane(machine, CM2_ARRAY_PLANE_B, 0);
	if (!bundle_runs(context, machine, &store, "the llsr's STORE"))
		return (false);
	return (route_runs(context, machine, route_instr(cycle, CHECK_EITHER,
	    snarf), "the llsr's ROUTE"));
}

/*
 * The rows' bits that leave the heart in a ROUTE, set as chip 0's exit
 * bits after the ROUTE runs: a stand-in for a message crossing the
 * heart, whose empty columns here pass nothing on. The next LOADA
 * latches them into heart-out, as it latches bits the heart passed on.
 */
static void
leave_heart(array_gen_machine_t *machine, uint8_t rows)
{
	router_chip(machine, 0)->live.exit[0] = rows;
}

/*
 * A single bit that leaves the heart in some ROUTE reaches B first at
 * the LOADAs after the fourth ROUTE that follows: every LOADA between
 * that ROUTE and the next loads it alike, no LOADA before them does, and
 * the next ROUTE replaces it (research survey 49, findings 1 and 2: the
 * ejector tester's four ROUTEs, and both sends receiving a bit five llsrs
 * after it leaves the heart). On each kind, chip 0's last combining row
 * delivers to processor 3. Between two ROUTEs the test issues a LOADA
 * with BSEL, a RUG write of register 24, which no stage reads, an LLS's
 * LOADB, LOADA without BSEL and STORE, and a second LOADA with BSEL: only
 * ROUTE moves the stages, so none of them changes when the bit
 * arrives.
 */
static void
test_ejector_delay(test_context_t *context)
{
	enum { ROUTES = 7, ARRIVAL = 4, PROCESSOR = 3 };

	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		const kind_counts_t *n = &kinds[k];
		const uint16_t no_bad_wires[2] = { 0, 0 };
		uint32_t row = n->combining - 1;
		cm2_bundle_t read = bundle_of(ARRAY_OP_LOADA,
		    instr_put(0, INSTR_LOADA_BSEL, 1));
		cm2_bundle_t loadb = bundle_of(ARRAY_OP_LOADB, 0);
		cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0);
		cm2_bundle_t store = bundle_of(ARRAY_OP_STORE,
		    instr_put(0, INSTR_STORE_FLAGW, 7));
		array_gen_machine_t machine;
		router_chip_t *chip;

		if (!open_routing(context, &machine, n, 2))
			return;
		chip = router_chip(&machine, 0);
		chip->live.deliver_p = (uint8_t)(1U << row);
		chip->live.cell_address[row] = PROCESSOR;
		restore_item(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS,
		    0, CUBE_ROUTER_WIRES);
		if (!route_runs(context, &machine, route_instr(IDLE_CYCLE,
		    CHECK_EITHER, ROUTE_SNARF_NONE), "the ROUTE the bit leaves "
		    "the heart in")) {
			array_gen_machine_destroy(&machine);
			return;
		}
		leave_heart(&machine, (uint8_t)(1U << row));
		for (uint32_t after = 0; after < ROUTES; after++) {
			uint16_t want = after == ARRIVAL ? 1U << PROCESSOR : 0;
			uint16_t first, second;

			if (!bundle_runs(context, &machine, &read, "a read"))
				break;
			first = plane(&machine, CM2_ARRAY_PLANE_B, 0);
			if (!register_write(context, &machine, 24,
			    no_bad_wires, 2))
				break;
			if (!bundle_runs(context, &machine, &loadb, "LOADB") ||
			    !bundle_runs(context, &machine, &loada, "LOADA") ||
			    !bundle_runs(context, &machine, &store, "STORE"))
				break;
			if (!bundle_runs(context, &machine, &read, "a read"))
				break;
			second = plane(&machine, CM2_ARRAY_PLANE_B, 0);
			TEST_CHECK(context, first == want && second == want,
			    "%s, %u ROUTEs after the bit left the heart: the "
			    "reads loaded 0x%04x and 0x%04x, expected 0x%04x",
			    n->name, after, first, second, want);
			if (!route_runs(context, &machine, route_instr(
			    IDLE_CYCLE, CHECK_EITHER, ROUTE_SNARF_NONE),
			    "a ROUTE after the bit"))
				break;
		}
		array_gen_machine_destroy(&machine);
	}
}

/* One llsr of a receive schedule: its ROUTE's fields and leaving bits. */
typedef struct llsr_step {
	uint8_t		cycle;
	uint8_t		snarf;
	uint8_t		leaving;	/* the rows' bits leaving the heart */
} llsr_step_t;

/*
 * Run a schedule's llsrs on a machine the caller set up, chip 0 under
 * WDS 19, setting the bits each llsr's ROUTE puts out of the heart after
 * it (leave_heart()); received[i] takes what llsr i received. False if a
 * bundle failed or stopped.
 */
static bool
run_schedule(test_context_t *context, array_gen_machine_t *machine,
    const llsr_step_t *steps, size_t count, uint16_t *received)
{
	restore_item(machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS, 0,
	    CUBE_ROUTER_WIRES);
	for (size_t i = 0; i < count; i++) {
		if (!llsr(context, machine, steps[i].cycle, steps[i].snarf,
		    &received[i]))
			return (false);
		leave_heart(machine, steps[i].leaving);
	}
	return (true);
}

/*
 * The 1991 send's receive (router-uc.lisp, the llsr macro, phases 3 and
 * 4; research survey 48, finding 4; 49, finding 2): llsrs 38 to 48,
 * phase 4's three repeats of cycle 48 for a 32-bit message, and the next
 * petit cycle's llsrs of cycles 63 and 0. The ROUTE of 43 matches, those
 * of 44 and 46 latch deliver. On a Beta, row 0 holds a message and
 * passes its check, so both latch delivers load D, deliver-p 1 in row 0
 * alone; row 1 holds none. The previous petit cycle left D', deliver-p 1
 * in row 1 alone. Row 0 delivers to processor 5 and carries the
 * message's bits; row 1 delivers to processor 9 and carries 1 in every
 * llsr. Each llsr receives the bits that left the heart five llsrs
 * before it, gated by the deliver-p of the ROUTE that loaded the last
 * stage, except the llsr after a latch deliver, which receives the
 * deliver-p that latch deliver replaced:
 *
 * - llsrs 43 and 44 receive row 1's bits under D', llsr 45 D' itself,
 *   which the send discards;
 * - llsr 46 receives b41 under D, which the send discards; llsr 47 D,
 *   the message-present bit; llsr 48 data bit 0, which left at 43;
 * - the three llsrs after it receive data bits 1 to 3, and the llsr of
 *   cycle 63, across phase 4's last llsr, data bit 4, which left at 47;
 *   the llsr of cycle 0 data bit 5.
 *
 * A model with a stage more or fewer shifts every value; one that
 * presented the latched deliver-p would give llsr 45 row 0's bit.
 */
static void
test_receive_1991(test_context_t *context)
{
	static const llsr_step_t steps[] = {
		{ 38, 0, 0x03 }, { 39, 0, 0x02 }, { 40, 0, 0x03 },
		{ 41, 0, 0x03 }, { 42, 0, 0x02 },
		{ 43, ROUTE_SNARF_MATCH, 0x03 },		/* data bit 0 */
		{ 44, ROUTE_SNARF_LATCH_DELIVER, 0x02 },
		{ 45, 0, 0x03 },
		{ 46, ROUTE_SNARF_LATCH_DELIVER, 0x03 },
		{ 47, 0, 0x03 },				/* data bit 4 */
		{ 48, 0, 0x02 }, { 48, 0, 0x02 }, { 48, 0, 0x03 },
		{ 48, 0, 0x03 },
		{ 63, 0, 0x02 }, { 0, 0, 0x03 },
	};
	/* Processor 5 takes row 0, processor 9 row 1. */
	static const uint16_t want[CM2_NITEMS(steps)] = {
		0, 0, 0, 0, 0,
		0x0200,		/* 43: row 1's bit of llsr 38, under D' */
		0x0200,		/* 44: row 1's bit of llsr 39, under D' */
		0x0200,		/* 45: D' */
		0x0020,		/* 46: b41 under D */
		0x0020,		/* 47: D, message-present */
		0x0020,		/* 48: data bit 0 */
		0x0000,		/* 48: data bit 1 */
		0x0020,		/* 48: data bit 2 */
		0x0020,		/* 48: data bit 3 */
		0x0020,		/* 63: data bit 4 */
		0x0000,		/* 0: data bit 5 */
	};
	uint16_t received[CM2_NITEMS(steps)];
	array_gen_machine_t machine;
	router_chip_t *chip;

	if (!open_routing(context, &machine, &kinds[0], 2))
		return;
	chip = router_chip(&machine, 0);
	chip->live.fwd_msgp = 0x01;
	chip->live.checking = 0x01;
	chip->live.deliver_p = 0x02;
	chip->live.cell_address[0] = 5;
	chip->live.cell_address[1] = 9;
	if (run_schedule(context, &machine, steps, CM2_NITEMS(steps),
	    received)) {
		for (size_t i = 0; i < CM2_NITEMS(steps); i++)
			TEST_CHECK(context, received[i] == want[i], "llsr %zu "
			    "(cycle %u) received 0x%04x, expected 0x%04x", i,
			    steps[i].cycle, received[i], want[i]);
	}
	array_gen_machine_destroy(&machine);
}

/*
 * SPRINT's send with b index bits, for b of 0, 3 and 7, one of each of
 * its phase-3 schedules (sprint-router.lisp, phase 3's zero-case,
 * small-case and large-case blocks and the common tail; research survey
 * 49, findings 2 to 4). Before the index bits reach the ejector the send
 * writes register 28 from its deliver-all slice, which sets every
 * combining row's deliver-p; it delivers to fixed processors, row k to
 * processor k. Llsr t counts from the ROUTE in which the first index bit
 * leaves the heart, after four address bits. With index bits the send
 * puts two zero bits after them, then the data; it matches at t = b and
 * latches deliver at t = b + 4 and b + 5. With none it matches at t = 0
 * and latches deliver at t = 1 and 3. On a Beta, row 0 holds a message
 * and passes its check, so the latch delivers load deliver-p 1 in row 0
 * alone; row 2 holds none and carries 1 in every llsr.
 *
 * Index bit i arrives at llsr i + 5, with row 2's bit under the slice;
 * the llsr after the first latch deliver receives the slice, which the
 * send discards; the llsr after the second receives deliver-p, the
 * message-present bit, at t = b + 6, or 4 with no index bits; data bit j
 * arrives in the llsr after that, t = b + 7 + j or 5 + j. The message's
 * index bits alternate from 1 and its data bits are 1, 0, 1, 1.
 */
static void
test_receive_sprint(test_context_t *context)
{
	enum {
		ADDRESS_BITS = 4, DATA_BITS = 4, TAIL = 8, MOST_INDEX = 7,
		ROW_0 = 0x01, ROW_2 = 0x04, SLICE = 0x0f,
	};
	static const uint32_t index_counts[] = { 0, 3, MOST_INDEX };
	static const uint8_t data[DATA_BITS] = { 1, 0, 1, 1 };

	for (size_t c = 0; c < CM2_NITEMS(index_counts); c++) {
		uint32_t b = index_counts[c];
		uint32_t first_data = b == 0 ? 0 : b + 2;
		uint32_t presented = b == 0 ? 2 : b + 5;
		uint32_t present = b == 0 ? 4 : b + 6;
		llsr_step_t steps[ADDRESS_BITS + MOST_INDEX + 2 + DATA_BITS +
		    TAIL];
		size_t count = ADDRESS_BITS + first_data + DATA_BITS + TAIL;
		uint16_t received[CM2_NITEMS(steps)];
		const uint16_t slice[2] = { BETA_DELIVER_ALL, 0 };
		array_gen_machine_t machine;
		router_chip_t *chip;

		/* The schedule, from t = -4 at steps[0]. */
		for (size_t i = 0; i < count; i++) {
			int32_t t = (int32_t)i - ADDRESS_BITS;
			uint8_t bit = 0;

			if (t < 0)
				bit = (uint8_t)(i % 2);
			else if ((uint32_t)t < b)
				bit = (uint8_t)(t % 2 == 0);
			else if ((uint32_t)t >= first_data &&
			    (uint32_t)t < first_data + DATA_BITS)
				bit = data[(uint32_t)t - first_data];
			/*
			 * Cycle fields 37 to 56, none a decision cycle (the
			 * odd cycles 1 to 23, and 61), so the heart decides
			 * nothing and only the bits the schedule sets leave
			 * it.
			 */
			steps[i].cycle = (uint8_t)(37 + i % 20);
			steps[i].leaving = (uint8_t)(bit * ROW_0 | ROW_2);
			steps[i].snarf = ROUTE_SNARF_NONE;
			if (t == (int32_t)b)
				steps[i].snarf = ROUTE_SNARF_MATCH;
			if ((b == 0 && (t == 1 || t == 3)) ||
			    (b > 0 && (t == (int32_t)b + 4 ||
			    t == (int32_t)b + 5)))
				steps[i].snarf = ROUTE_SNARF_LATCH_DELIVER;
		}

		if (!open_routing(context, &machine, &kinds[0], 2))
			return;
		chip = router_chip(&machine, 0);
		chip->live.fwd_msgp = ROW_0;
		chip->live.checking = ROW_0;
		for (uint32_t k = 0; k < 4; k++)
			chip->live.cell_address[k] = (uint8_t)k;
		if (!register_write(context, &machine, 28, slice, 2) ||
		    !run_schedule(context, &machine, steps, count, received)) {
			array_gen_machine_destroy(&machine);
			return;
		}

		for (uint32_t i = 0; i < b; i++) {
			uint16_t want = (uint16_t)((i % 2 == 0 ? ROW_0 : 0) |
			    ROW_2);

			TEST_CHECK(context, received[ADDRESS_BITS + i + 5] ==
			    want, "%u index bits: llsr %u received 0x%04x, "
			    "expected index bit %u, 0x%04x", b, i + 5,
			    received[ADDRESS_BITS + i + 5], i, want);
		}
		TEST_CHECK(context, received[ADDRESS_BITS + presented] ==
		    SLICE, "%u index bits: llsr %u received 0x%04x, expected "
		    "the slice's deliver-p 0x%04x", b, presented,
		    received[ADDRESS_BITS + presented], SLICE);
		TEST_CHECK(context, received[ADDRESS_BITS + present] == ROW_0,
		    "%u index bits: llsr %u received 0x%04x, expected the "
		    "message-present bit 0x%04x", b, present,
		    received[ADDRESS_BITS + present], ROW_0);
		for (uint32_t j = 0; j < DATA_BITS; j++) {
			uint32_t t = present + 1 + j;

			TEST_CHECK(context, received[ADDRESS_BITS + t] ==
			    data[j] * ROW_0, "%u index bits: llsr %u received "
			    "0x%04x, expected data bit %u, %u", b, t,
			    received[ADDRESS_BITS + t], j, data[j]);
		}
		array_gen_machine_destroy(&machine);
	}
}

/*
 * The rows' inputs to a forward ROUTE (design-router.md 6.6) on a Boxer:
 * rows 0, 3 and 6 hold messages and take their RBI bits; of the free
 * injector rows 1, 2 and 4 (rows 1 to 4 enabled, rows 1, 2, 4 and 5
 * empty), requesters 3, 9 and 12 are granted rows 1, 2 and 4 in order
 * and those rows take their R bits, while requester 14 finds no row;
 * row 5, empty but not enabled, takes 0. S(0) holds the inputs after the
 * ROUTE, and router-grant is recorded.
 */
static void
test_row_inputs(test_context_t *context)
{
	const kind_counts_t *n = &kinds[1];
	array_gen_machine_t machine;
	router_chip_t *chip;

	if (!open_routing(context, &machine, n, 2))
		return;
	chip = router_chip(&machine, 0);
	chip->live.empty_p = 0x36;
	chip->live.inject_p = 0x1e;
	chip->deferred.rbi = 0x7f;
	set_plane(&machine, CM2_ARRAY_PLANE_FLAG6, 0, 0x5208);
	set_plane(&machine, CM2_ARRAY_PLANE_R, 0, 0x1008);	/* 3, 12 */
	if (route_runs(context, &machine, route_instr(IDLE_CYCLE,
	    CHECK_EITHER, 0), "row inputs"))
		TEST_CHECK(context, chip->live.cell_s[0] == 0x5b, "S(0) "
		    "0x%02x, expected 0x5b", chip->live.cell_s[0]);
	TEST_CHECK(context, recorded(&machine, CM2_INFERENCE_ROUTER_GRANT),
	    "router-grant not recorded");
	array_gen_machine_destroy(&machine);
}

/*
 * A ROUTE's exit bits: with column 11 shifting and neither valving nor
 * merging, the rows column 11 passes on are its H latches.
 */
static void
set_exit_bits(router_chip_t *chip, uint8_t exit_bits)
{
	chip->live.cell_h[11] = exit_bits;
}

/*
 * The address checker's check codes on a Beta (design-router.md 6.10;
 * manual 7.2): with every combining row's zero detector set and exit bits
 * 1 in rows 0 and 2, check neither clears them all, check for 0 keeps
 * rows 1 and 3, check for 1 rows 0 and 2, and either keeps them all; row
 * 4, which has no checker, never sets. Reset the zero detectors loads
 * eject-p whatever the check left.
 */
static void
test_check_codes(test_context_t *context)
{
	static const struct {
		uint32_t	check;
		uint32_t	snarf;
		uint8_t		checking;
	} cases[] = {
		{ 0, 0, 0x00 }, { 1, 0, 0x0a }, { 2, 0, 0x05 }, { 3, 0, 0x0f },
		{ 0, 2, 0x09 }, { 2, 2, 0x09 },
	};
	const kind_counts_t *n = &kinds[0];

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		array_gen_machine_t machine;
		router_chip_t *chip;

		if (!open_routing(context, &machine, n, 2))
			return;
		chip = router_chip(&machine, 0);
		chip->live.checking = 0x0f;
		chip->live.eject_p = 0x09;
		set_exit_bits(chip, 0x15);
		if (route_runs(context, &machine, route_instr(IDLE_CYCLE,
		    cases[i].check, cases[i].snarf), "check codes"))
			TEST_CHECK(context, chip->live.checking ==
			    cases[i].checking, "check %u snarf %u: zero "
			    "detectors 0x%02x, expected 0x%02x",
			    cases[i].check, cases[i].snarf,
			    chip->live.checking, cases[i].checking);
		array_gen_machine_destroy(&machine);
	}
}

/*
 * Latch empty-p and latch deliver on the snarfifier tester's cases
 * (design-router.md 6.10; snarfifier-tester.lisp): every row holds a
 * message, a ROUTE resets the zero detectors from eject-p and the next
 * checks its exit bits. After a check that passes, latch empty-p reads 1
 * in every combining row and 0 in the rows without a checker; after one
 * that fails, 0; with row 2's eject-p clear, row 2 reads 0 too. Latch
 * deliver sets deliver-p in the rows whose message-present bit out of
 * the combiner and zero detector are set, and leaves empty-p alone; a
 * row folded into another delivers nothing and reads empty.
 */
static void
test_latch_empty_and_deliver(test_context_t *context)
{
	static const struct {
		const char	*name;
		uint32_t	check;
		uint32_t	snarf;
		uint8_t		eject_p;
		bool		folded;		/* row 1 folds into row 0 */
		uint8_t		empty_p;
		uint8_t		deliver_p;
	} cases[] = {
		{ "empty-p, passing", 1, 1, 0x3f, false, 0x3f, 0x00 },
		{ "empty-p, failing", 2, 1, 0x3f, false, 0x00, 0x00 },
		{ "empty-p, row 2 not ejecting", 1, 1, 0x3b, false, 0x3b,
		    0x00 },
		{ "empty-p, row 1 folded", 2, 1, 0x3f, true, 0x02, 0x00 },
		{ "deliver", 1, 7, 0x3f, false, 0x55, 0x3f },
		{ "deliver, row 1 folded", 1, 7, 0x3f, true, 0x55, 0x3d },
	};
	const kind_counts_t *n = &kinds[1];

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		array_gen_machine_t machine;
		router_chip_t *chip;

		if (!open_routing(context, &machine, n, 2))
			return;
		chip = router_chip(&machine, 0);
		chip->live.fwd_msgp = 0x7f;
		chip->live.eject_p = cases[i].eject_p;
		chip->live.empty_p = 0x55;
		if (cases[i].folded) {
			chip->live.matched = true;
			chip->live.match_box = (uint16_t)(1U <<
			    box_bit(n, 0, 1));
		}
		set_exit_bits(chip, 0x00);
		if (route_runs(context, &machine, route_instr(IDLE_CYCLE,
		    CHECK_EITHER, 2), cases[i].name) &&
		    route_runs(context, &machine, route_instr(IDLE_CYCLE,
		    cases[i].check, cases[i].snarf), cases[i].name))
			TEST_CHECK(context, chip->live.empty_p ==
			    cases[i].empty_p && chip->live.deliver_p ==
			    cases[i].deliver_p, "%s: empty-p 0x%02x deliver-p "
			    "0x%02x, expected 0x%02x 0x%02x", cases[i].name,
			    chip->live.empty_p, chip->live.deliver_p,
			    cases[i].empty_p, cases[i].deliver_p);
		array_gen_machine_destroy(&machine);
	}
}

/*
 * Latch cell address (design-router.md 6.10): each combining row's cell
 * address takes the processor bits, oldest in bit 0: the exit bits of
 * the last two ROUTEs, this ROUTE's, and those the next ROUTE would
 * produce. With column 11 shifting, this ROUTE's exit bits are H(11) and
 * the next ROUTE's the S(11) that moves into H(11).
 */
static void
test_latch_cell_address(test_context_t *context)
{
	const kind_counts_t *n = &kinds[1];
	array_gen_machine_t machine;
	router_chip_t *chip;

	if (!open_routing(context, &machine, n, 2))
		return;
	chip = router_chip(&machine, 0);
	chip->live.exit[1] = 0x0f;	/* bit 0 */
	chip->live.exit[0] = 0x33;	/* bit 1 */
	chip->live.cell_h[11] = 0x55;	/* bit 2 */
	chip->live.cell_s[11] = 0x3c;	/* bit 3 */
	chip->live.last_cycle = 40;
	if (route_runs(context, &machine, route_instr(41, CHECK_EITHER, 6),
	    "latch cell address")) {
		for (uint32_t k = 0; k < n->combining; k++) {
			uint32_t want = (0x0fU >> k & 1) | (0x33U >> k & 1) <<
			    1 | (0x55U >> k & 1) << 2 | (0x3cU >> k & 1) << 3;

			TEST_CHECK(context, chip->live.cell_address[k] == want,
			    "row %u: cell address %u, expected %u", k,
			    chip->live.cell_address[k], want);
		}
		TEST_CHECK(context, chip->live.exit[0] == 0x55 &&
		    chip->live.exit[1] == 0x33, "exit bits 0x%02x 0x%02x",
		    chip->live.exit[0], chip->live.exit[1]);
	}
	array_gen_machine_destroy(&machine);
}

/*
 * Latch message-present (design-router.md 6.10, 6.11) reads heart-out,
 * the exit bits a LOADA latched after the previous ROUTE, not this
 * ROUTE's exit bits: after a LOADA over exit bits 0x2d, it loads fwd_msgp
 * with 0x2d, sets every match box and clears matched. A second latch
 * message-present without a LOADA between loads 0x2d again, though the
 * first ROUTE's exit bits, 0x52, are the latest.
 */
static void
test_latch_message_present(test_context_t *context)
{
	const kind_counts_t *n = &kinds[1];
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0);
	array_gen_machine_t machine;
	router_chip_t *chip;

	if (!open_routing(context, &machine, n, 2))
		return;
	chip = router_chip(&machine, 0);
	chip->live.exit[0] = 0x2d;
	chip->live.matched = true;
	chip->live.match_box = 0x1234;
	set_exit_bits(chip, 0x52);
	(void)issue(context, &machine, &loada);
	if (route_runs(context, &machine, route_instr(24, CHECK_EITHER, 3),
	    "latch message-present"))
		TEST_CHECK(context, chip->live.fwd_msgp == 0x2d &&
		    chip->live.match_box == low(n->boxes) &&
		    !chip->live.matched, "fwd_msgp 0x%02x boxes 0x%04x "
		    "matched %d", chip->live.fwd_msgp, chip->live.match_box,
		    (int)chip->live.matched);
	if (route_runs(context, &machine, route_instr(25, CHECK_EITHER, 3),
	    "latch message-present again"))
		TEST_CHECK(context, chip->live.exit[1] == 0x52 &&
		    chip->live.fwd_msgp == 0x2d, "the first ROUTE's exit "
		    "bits 0x%02x fwd_msgp 0x%02x", chip->live.exit[1],
		    chip->live.fwd_msgp);
	array_gen_machine_destroy(&machine);
}

/*
 * The order of design-router.md 6.4's steps, on rows 0 and 1 of a Boxer,
 * which hold messages for processors 0 and 8 of one chip and bank: they
 * agree in every bit the boxes compare but processor bit 3, which
 * heart-out holds in the ROUTE of cycle 43, the match.
 *
 * - The ROUTE of cycle 24 latches message-present: its snarf action sets
 *   every box to 1 over the comparison of its own heart-out, in which
 *   rows 0 and 1 differ.
 * - From cycle 25 to 42 the rows agree. The match at cycle 43 compares
 *   its own heart-out, before it sets matched, so box (0, 1) clears and
 *   the rows never fold: the ROUTE after the match outputs both rows'
 *   bits under OR.
 * - The ROUTE that matches writes the unfolded output, since its view's
 *   matched is clear; with the rows agreeing at cycle 43 too, the next
 *   ROUTE outputs their OR in row 0 and 0 in row 1.
 */
static void
test_match_order(test_context_t *context)
{
	const kind_counts_t *n = &kinds[1];
	uint32_t box = box_bit(n, 0, 1);

	for (int agree_at_match = 0; agree_at_match < 2; agree_at_match++) {
		array_gen_machine_t machine;
		router_chip_t *chip;
		uint8_t match_bits = agree_at_match ? 0x03 : 0x02;
		uint8_t folded_output = agree_at_match ? 0x01 : 0x03;

		if (!open_routing(context, &machine, n, 2))
			return;
		chip = router_chip(&machine, 0);
		chip->live.fop = 2;			/* OR */
		set_heart_out(chip, 0x01);		/* rows differ */
		if (!route_runs(context, &machine, route_instr(24,
		    CHECK_EITHER, 3), "latch message-present"))
			break;
		TEST_CHECK(context, chip->live.match_box == low(n->boxes),
		    "after latch message-present the boxes are 0x%04x",
		    chip->live.match_box);
		chip->live.fwd_msgp = 0x03;	/* the cycle-25 copy of 28 */
		for (uint32_t t = 25; t < 43; t++) {
			set_heart_out(chip, (uint8_t)(t % 3 == 0 ? 0x03 : 0));
			if (!route_runs(context, &machine, route_instr(t,
			    CHECK_EITHER, 0), "rows agreeing"))
				break;
		}
		set_heart_out(chip, match_bits);
		chip->live.max_dropped = 0x03;
		chip->live.add_carry[0] = 1;
		if (!route_runs(context, &machine, route_instr(43,
		    CHECK_EITHER, 5), "match"))
			break;
		TEST_CHECK(context, chip->live.max_dropped == 0 &&
		    chip->live.add_carry[0] == 0, "agree %d: the match left "
		    "max_dropped 0x%02x and carry %u", agree_at_match,
		    chip->live.max_dropped, chip->live.add_carry[0]);
		TEST_CHECK(context, chip->live.matched &&
		    (chip->live.match_box >> box & 1) ==
		    (uint32_t)agree_at_match && chip->live.output ==
		    match_bits, "agree %d: after the match, matched %d box "
		    "(0, 1) %u output 0x%02x", agree_at_match,
		    (int)chip->live.matched, chip->live.match_box >> box & 1,
		    chip->live.output);
		set_heart_out(chip, 0x03);
		if (route_runs(context, &machine, route_instr(44,
		    CHECK_EITHER, 0), "after the match"))
			TEST_CHECK(context, chip->live.output == folded_output,
			    "agree %d: the ROUTE after the match output "
			    "0x%02x, expected 0x%02x", agree_at_match,
			    chip->live.output, folded_output);
		array_gen_machine_destroy(&machine);
	}
}

/*
 * The boxes stop comparing at the match (design-router.md 6.11; inference
 * router-combine): on a Beta, rows 0, 1 and 2 agree through the match
 * and then carry different data, and register 2 read after the two latch
 * delivers of cycles 44 and 46, where the 1991 forward pass saves it,
 * still shows the boxes the match saw: those of the pairs among rows 0
 * to 2, bits 3, 4 and 1, since row 3's heart-out bit differs at the
 * match. The boxes a comparison that went on would leave differ from
 * them, so this case fails that reading.
 */
static void
test_boxes_frozen(test_context_t *context)
{
	static const uint8_t data[] = { 0x01, 0x02, 0x04, 0x03, 0x06 };
	const kind_counts_t *n = &kinds[0];
	array_gen_machine_t machine;
	router_chip_t *chip;
	uint16_t frozen, compared;

	if (!open_routing(context, &machine, n, 2))
		return;
	chip = router_chip(&machine, 0);
	chip->live.fwd_msgp = 0x07;
	chip->live.match_box = (uint16_t)low(n->boxes);
	set_heart_out(chip, 0x07);
	if (!route_runs(context, &machine, route_instr(43, CHECK_EITHER, 5),
	    "match")) {
		array_gen_machine_destroy(&machine);
		return;
	}
	frozen = chip->live.match_box;
	compared = frozen;
	for (uint32_t t = 0; t < CM2_NITEMS(data); t++) {
		uint32_t snarf = t == 0 || t == 2 ? 7 : 0;

		for (uint32_t i = 0; i < 3; i++) {
			for (uint32_t j = i + 1; j < 3; j++) {
				if (((data[t] >> i ^ data[t] >> j) & 1) != 0)
					compared &= (uint16_t)~(1U <<
					    box_bit(n, i, j));
			}
		}
		set_heart_out(chip, data[t]);
		if (!route_runs(context, &machine, route_instr(44 + t,
		    CHECK_EITHER, snarf), "data"))
			break;
	}
	TEST_CHECK(context, frozen == 0x1a && compared != frozen,
	    "the match left boxes 0x%04x; a comparison that went on 0x%04x",
	    frozen, compared);
	TEST_CHECK(context, register_read(context, &machine, 2, 0) == frozen,
	    "register 2 read 0x%04x after the match's data, expected 0x%04x",
	    plane(&machine, CM2_ARRAY_PLANE_A, 0), frozen);
	array_gen_machine_destroy(&machine);
}

/* One fold case: the boxes, the rows holding messages, the expected OR. */
typedef struct fold_case {
	const char	*name;
	uint32_t	pairs[6][2];	/* boxes set, as (i, j) */
	uint32_t	npairs;
	uint8_t		fwd_msgp;
	uint8_t		heart_out;
	uint8_t		output;		/* under OR */
	uint8_t		deliver_p;	/* latch deliver, every row passing */
} fold_case_t;

/*
 * Folds from boxes a register write loads, on a Boxer under OR
 * (design-router.md 6.11): a chain of single boxes (0, 1), (1, 2) ...
 * (4, 5) folds every combining row into row 0 in K - 1 steps, so row 0
 * outputs the OR of all six and delivers alone; boxes (0, 2) and (1, 2)
 * without (0, 1), which comparisons could not load, fold row 2 into row
 * 0, its lowest box, and leave row 1 its own class; a row without a
 * message neither folds nor takes folds, so with row 1 empty the chain
 * breaks there; and rows 6, which has no combiner, outputs its own bit.
 */
static void
test_folds(test_context_t *context)
{
	static const fold_case_t cases[] = {
		{ "chain", { { 0, 1 }, { 1, 2 }, { 2, 3 }, { 3, 4 },
		    { 4, 5 } }, 5, 0x7f, 0x60, 0x41, 0x01 },
		{ "not transitive", { { 0, 2 }, { 1, 2 } }, 2, 0x07, 0x04,
		    0x01, 0x03 },
		{ "row 1 empty", { { 0, 1 }, { 1, 2 } }, 2, 0x05, 0x06, 0x06,
		    0x05 },
	};
	const kind_counts_t *n = &kinds[1];

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		const fold_case_t *fc = &cases[i];
		array_gen_machine_t machine;
		router_chip_t *chip;
		uint16_t boxes = 0;

		if (!open_routing(context, &machine, n, 2))
			return;
		chip = router_chip(&machine, 0);
		for (uint32_t p = 0; p < fc->npairs; p++)
			boxes = (uint16_t)(boxes | 1U << box_bit(n,
			    fc->pairs[p][0], fc->pairs[p][1]));
		chip->live.match_box = boxes;
		chip->live.fwd_msgp = fc->fwd_msgp;
		chip->live.matched = true;
		chip->live.fop = 2;
		chip->live.checking = 0x3f;
		set_heart_out(chip, fc->heart_out);
		set_exit_bits(chip, 0x00);
		if (route_runs(context, &machine, route_instr(IDLE_CYCLE,
		    CHECK_EITHER, 7), fc->name))
			TEST_CHECK(context, chip->live.output == fc->output &&
			    chip->live.deliver_p == (fc->deliver_p &
			    fc->fwd_msgp), "%s: output 0x%02x deliver-p "
			    "0x%02x, expected 0x%02x 0x%02x", fc->name,
			    chip->live.output, chip->live.deliver_p,
			    fc->output, fc->deliver_p & fc->fwd_msgp);
		array_gen_machine_destroy(&machine);
	}
}

/*
 * A row left alone in its class outputs its own heart-out bit, whatever
 * latches its combination left (design-router.md 6.11). On two Betas,
 * through RUG writes: rows 0 and 1 hold messages (register 20 = 3), box
 * (0, 1) is set (register 2 = 8) and heart-out is 3 (register 28), so
 * the match ROUTE keeps the box; then a ROUTE that combines. Under add,
 * with heart-out 3, the combining ROUTE leaves carry 1 in root 0; under
 * max, with heart-out 2, it drops row 0. Register 2 = 0 then splits the
 * class, register 28 sets heart-out (3 under add, 1 under max), and the
 * next ROUTE must output heart-out unchanged: 3 and 1.
 */
static void
test_singleton_after_split(test_context_t *context)
{
	static const struct {
		const char	*name;
		uint16_t	fop;
		uint16_t	combining_heart_out;
		uint16_t	split_heart_out;
	} cases[] = {
		{ "add", 1, 3, 3 },
		{ "max", 0, 2, 1 },
	};

	for (size_t c = 0; c < CM2_NITEMS(cases); c++) {
		uint16_t values[2];
		array_gen_machine_t machine;
		const router_live_t *live;
		bool ok;

		if (!open_routing(context, &machine, &kinds[0], 2))
			return;
		values[0] = values[1] = cases[c].fop;
		ok = register_write(context, &machine, 23, values, 2);
		values[0] = values[1] = 3;
		ok = ok && register_write(context, &machine, 20, values, 2);
		values[0] = values[1] = 8;
		ok = ok && register_write(context, &machine, 2, values, 2);
		values[0] = values[1] = 3;
		ok = ok && register_write(context, &machine, 28, values, 2);
		ok = ok && route_runs(context, &machine,
		    route_instr(IDLE_CYCLE, CHECK_EITHER, 5), "the match");
		values[0] = values[1] = cases[c].combining_heart_out;
		ok = ok && register_write(context, &machine, 28, values, 2);
		ok = ok && route_runs(context, &machine,
		    route_instr(IDLE_CYCLE, CHECK_EITHER, 0), "combining");
		values[0] = values[1] = 0;
		ok = ok && register_write(context, &machine, 2, values, 2);
		values[0] = values[1] = cases[c].split_heart_out;
		ok = ok && register_write(context, &machine, 28, values, 2);
		ok = ok && route_runs(context, &machine,
		    route_instr(IDLE_CYCLE, CHECK_EITHER, 0),
		    "after the split");
		live = &router_chip(&machine, 0)->live;
		if (ok)
			TEST_CHECK(context, live->output ==
			    cases[c].split_heart_out, "%s: output 0x%02x after "
			    "the split, expected heart-out 0x%02x",
			    cases[c].name, live->output,
			    cases[c].split_heart_out);
		array_gen_machine_destroy(&machine);
	}
}

/* One combining case: the class's values, the function and its result. */
typedef struct combine_case {
	const char	*name;
	uint32_t	fop;
	uint32_t	values[3];
	uint32_t	members;
	bool		msb_first;
	uint32_t	bits;
	uint32_t	result;
} combine_case_t;

/*
 * The combining functions on classes of two and three rows of a Beta,
 * one bit of every member's value per ROUTE after the match
 * (design-router.md 6.11): max follows the largest value, most
 * significant bit first; add sums, least significant bit first, with a
 * carry; OR ORs; overwrite takes the root's value. Row 0, the root,
 * outputs the result bit by bit, and the folded rows output 0.
 */
static void
test_combine_functions(test_context_t *context)
{
	static const combine_case_t cases[] = {
		{ "max of 5, 6, 3", 0, { 5, 6, 3 }, 3, true, 3, 6 },
		{ "max of 9, 12", 0, { 9, 12 }, 2, true, 4, 12 },
		{ "max of 6, 6, 1", 0, { 6, 6, 1 }, 3, true, 3, 6 },
		{ "add of 5, 6, 3", 1, { 5, 6, 3 }, 3, false, 5, 14 },
		{ "add of 9, 12", 1, { 9, 12 }, 2, false, 5, 21 },
		{ "add of 7, 7, 7", 1, { 7, 7, 7 }, 3, false, 5, 21 },
		{ "OR of 5, 6, 3", 2, { 5, 6, 3 }, 3, false, 3, 7 },
		{ "OR of 9, 12", 2, { 9, 12 }, 2, false, 4, 13 },
		{ "overwrite of 5, 6, 3", 3, { 5, 6, 3 }, 3, false, 3, 5 },
		{ "overwrite of 9, 12", 3, { 9, 12 }, 2, false, 4, 9 },
	};
	const kind_counts_t *n = &kinds[0];

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		const combine_case_t *cc = &cases[i];
		array_gen_machine_t machine;
		router_chip_t *chip;
		uint32_t result = 0;

		if (!open_routing(context, &machine, n, 2))
			return;
		chip = router_chip(&machine, 0);
		chip->live.fop = (uint8_t)cc->fop;
		chip->live.fwd_msgp = (uint8_t)low(cc->members);
		chip->live.match_box = (uint16_t)low(n->boxes);
		set_heart_out(chip, (uint8_t)low(cc->members));
		if (!route_runs(context, &machine, route_instr(43,
		    CHECK_EITHER, 5), cc->name)) {
			array_gen_machine_destroy(&machine);
			return;
		}
		for (uint32_t b = 0; b < cc->bits; b++) {
			uint32_t bit = cc->msb_first ? cc->bits - 1 - b : b;
			uint8_t heart_out = 0;

			for (uint32_t m = 0; m < cc->members; m++)
				heart_out = (uint8_t)(heart_out |
				    (cc->values[m] >> bit & 1) << m);
			set_heart_out(chip, heart_out);
			if (!route_runs(context, &machine, route_instr(44 + b,
			    CHECK_EITHER, 0), cc->name))
				break;
			TEST_CHECK(context, (chip->live.output &
			    low(cc->members) & ~1U) == 0, "%s bit %u: folded "
			    "rows output 0x%02x", cc->name, bit,
			    chip->live.output);
			result |= (uint32_t)(chip->live.output & 1) << bit;
		}
		TEST_CHECK(context, result == cc->result, "%s: combined %u, "
		    "expected %u", cc->name, result, cc->result);
		array_gen_machine_destroy(&machine);
	}
}

/*
 * A LOADA with BSEL on the machine's one section: *bus takes chip's B
 * after it, the route bus where the chip's WDS is 19. False if the
 * LOADA failed or stopped.
 */
static bool
read_route_bus(test_context_t *context, array_gen_machine_t *machine,
    uint32_t chip, uint16_t *bus)
{
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA,
	    instr_put(0, INSTR_LOADA_BSEL, 1));

	if (!bundle_runs(context, machine, &loada, "a read of the route bus"))
		return (false);
	*bus = plane(machine, CM2_ARRAY_PLANE_B, chip);
	return (true);
}

/*
 * The add combiner's sum on the route bus: with the root delivering to
 * processor 6, each bit of the sum the combiner outputs in a ROUTE
 * reaches B at the LOADA after the third ROUTE that follows, though the
 * carry has moved on. Each LOADA latches heart-out from the exit bits
 * for the next ROUTE, so the members' bits are fed there, and reads the
 * bit of the sum output four ROUTEs before.
 */
static void
test_add_across_route_bus(test_context_t *context)
{
	enum { BITS = 6, LAG = 4 };
	static const uint32_t values[] = { 11, 13, 7 };	/* sum 31 */
	const kind_counts_t *n = &kinds[0];
	array_gen_machine_t machine;
	router_chip_t *chip;
	uint32_t sum = 0;

	if (!open_routing(context, &machine, n, 2))
		return;
	chip = router_chip(&machine, 0);
	chip->live.fop = 1;
	chip->live.fwd_msgp = 0x07;
	chip->live.match_box = (uint16_t)low(n->boxes);
	chip->live.deliver_p = 0x01;
	chip->live.cell_address[0] = 6;
	set_heart_out(chip, 0x07);
	restore_item(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS, 0,
	    CUBE_ROUTER_WIRES);
	if (!route_runs(context, &machine, route_instr(43, CHECK_EITHER, 5),
	    "match")) {
		array_gen_machine_destroy(&machine);
		return;
	}
	for (uint32_t i = 0; i < BITS + LAG; i++) {
		uint8_t bits = 0;
		uint16_t bus;

		for (uint32_t m = 0; m < 3 && i < BITS; m++)
			bits = (uint8_t)(bits | (values[m] >> i & 1) << m);
		leave_heart(&machine, bits);
		if (!read_route_bus(context, &machine, 0, &bus))
			break;
		if (i >= LAG)
			sum |= (uint32_t)(bus >> 6 & 1) << (i - LAG);
		if (!route_runs(context, &machine, route_instr(44 + i,
		    CHECK_EITHER, 0), "add"))
			break;
	}
	TEST_CHECK(context, sum == 31, "the route bus carried the sum %u, "
	    "expected 31", sum);
	array_gen_machine_destroy(&machine);
}

/*
 * Two rows delivering to one processor are ORed on the route bus (manual
 * 7.2): rows 0 and 1 deliver to processor 5, and a LOADA loads 1 there
 * when either row's bit of the ejector's last stage is 1.
 */
static void
test_ejector_or(test_context_t *context)
{
	static const uint8_t last_stages[] = { 0x00, 0x01, 0x02, 0x03 };

	for (size_t i = 0; i < CM2_NITEMS(last_stages); i++) {
		array_gen_machine_t machine;
		router_chip_t *chip;
		uint16_t want = last_stages[i] != 0 ? 0x0020 : 0;
		uint16_t bus;

		if (!open_machine(context, &machine, 32, CM2_CHIP_BETA))
			return;
		chip = router_chip(&machine, 0);
		chip->live.eject_stage[ROUTER_EJECT_STAGES - 1] =
		    last_stages[i];
		chip->live.deliver_p = 0x03;
		chip->live.cell_address[0] = 5;
		chip->live.cell_address[1] = 5;
		restore_item(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS,
		    0, CUBE_ROUTER_WIRES);
		if (read_route_bus(context, &machine, 0, &bus))
			TEST_CHECK(context, bus == want, "last stage 0x%02x: "
			    "the route bus 0x%04x, expected 0x%04x",
			    last_stages[i], bus, want);
		array_gen_machine_destroy(&machine);
	}
}

/*
 * A forward read of the route bus is a function of the ejector's last
 * stage and the cell addresses alone: on each kind, 64
 * random routers, every field drawn but the direction, forward, each
 * read by a LOADA with BSEL against stages_bus(). The other stages,
 * deliver-p and the router output, which the draws vary too, do not
 * enter.
 */
static void
test_route_bus_from_stages(test_context_t *context)
{
	enum { DRAWS = 64 };

	array_gen_seed(&draws, 9);
	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		const kind_counts_t *n = &kinds[k];
		array_gen_machine_t machine;

		if (!open_machine(context, &machine, 32, n->kind))
			return;
		restore_item(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS,
		    0, CUBE_ROUTER_WIRES);
		for (int d = 0; d < DRAWS; d++) {
			router_chip_t *chip = router_chip(&machine, 0);
			uint16_t bus, want;

			random_chip(n, chip);
			chip->live.backward = false;
			want = stages_bus(n, chip);
			if (!read_route_bus(context, &machine, 0, &bus))
				break;
			TEST_CHECK(context, bus == want, "%s draw %d: the "
			    "route bus 0x%04x, expected 0x%04x from last "
			    "stage 0x%02x", n->name, d, bus, want,
			    chip->live.eject_stage[ROUTER_EJECT_STAGES - 1]);
		}
		array_gen_machine_destroy(&machine);
	}
}

/*
 * Rows K and above have no ejector [ARC61 tape 2,
 * defs/beta/f6101/constant.lisp]: a ROUTE moves only the router
 * output's combining rows into the first stage. On each kind the output
 * holds every row; after a ROUTE the first stage holds the K combining
 * rows alone.
 */
static void
test_ejector_rows_beyond_k(test_context_t *context)
{
	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		const kind_counts_t *n = &kinds[k];
		array_gen_machine_t machine;
		router_chip_t *chip;

		if (!open_routing(context, &machine, n, 2))
			return;
		chip = router_chip(&machine, 0);
		chip->live.output = (uint8_t)low(n->rows);
		if (route_runs(context, &machine, route_instr(IDLE_CYCLE,
		    CHECK_EITHER, ROUTE_SNARF_NONE), n->name))
			TEST_CHECK(context, chip->live.eject_stage[0] ==
			    low(n->combining), "%s: the first stage 0x%02x, "
			    "expected 0x%02x", n->name,
			    chip->live.eject_stage[0], low(n->combining));
		array_gen_machine_destroy(&machine);
	}
}

/*
 * A latch deliver presents the deliver-p it replaces until the next
 * ROUTE (sprint-router.lisp, the llsr macro's comment on latch deliver;
 * inference router-eject). On a Beta, row 1 delivered to processor 9
 * before the latch, and row 0, which holds a message and passes its
 * check, delivers to processor 5 after it. Row 0's bit in the second
 * stage, which a ROUTE without the latch would have gated into the last,
 * is dropped. Two LOADAs after the latch deliver load the old deliver-p
 * alike; the next ROUTE loads the last stage with the second stage,
 * which then holds the first stage's bit, gated by the new deliver-p.
 */
static void
test_latch_deliver_presents(test_context_t *context)
{
	const kind_counts_t *n = &kinds[0];
	array_gen_machine_t machine;
	router_chip_t *chip;
	uint16_t first, second, after;

	if (!open_routing(context, &machine, n, 2))
		return;
	chip = router_chip(&machine, 0);
	chip->live.fwd_msgp = 0x01;
	chip->live.checking = 0x01;
	chip->live.deliver_p = 0x02;
	chip->live.cell_address[0] = 5;
	chip->live.cell_address[1] = 9;
	chip->live.eject_stage[0] = 0x01;
	chip->live.eject_stage[1] = 0x01;
	restore_item(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS, 0,
	    CUBE_ROUTER_WIRES);
	if (!route_runs(context, &machine, route_instr(IDLE_CYCLE,
	    CHECK_EITHER, ROUTE_SNARF_LATCH_DELIVER), "the latch deliver"))
		goto out;
	if (!read_route_bus(context, &machine, 0, &first) ||
	    !read_route_bus(context, &machine, 0, &second))
		goto out;
	TEST_CHECK(context, chip->live.deliver_p == 0x01 &&
	    first == 0x0200 && second == 0x0200, "after the latch deliver: "
	    "deliver-p 0x%02x, the reads 0x%04x and 0x%04x, expected 0x01, "
	    "0x0200 and 0x0200", chip->live.deliver_p, first, second);
	if (!route_runs(context, &machine, route_instr(IDLE_CYCLE,
	    CHECK_EITHER, ROUTE_SNARF_NONE), "the ROUTE after"))
		goto out;
	if (!read_route_bus(context, &machine, 0, &after))
		goto out;
	TEST_CHECK(context, after == 0x0020, "after the next ROUTE: the read "
	    "0x%04x, expected 0x0020", after);
out:
	array_gen_machine_destroy(&machine);
}

/*
 * A backward ROUTE shifts the stages like a forward one (inference
 * router-eject): the first stage takes the router output's combining
 * rows as the ROUTE found them, the second the first, the last the
 * second gated by deliver-p. On a backward Beta: output 0x1f, stages
 * 0x05, 0x0a and 0x03, deliver-p 0x06, after which the stages are 0x0f,
 * 0x05 and 0x02.
 */
static void
test_ejector_backward(test_context_t *context)
{
	const kind_counts_t *n = &kinds[0];
	array_gen_machine_t machine;
	router_chip_t *chip;

	if (!open_routing(context, &machine, n, 2))
		return;
	chip = router_chip(&machine, 0);
	chip->live.backward = true;
	chip->live.output = 0x1f;
	chip->live.eject_stage[0] = 0x05;
	chip->live.eject_stage[1] = 0x0a;
	chip->live.eject_stage[2] = 0x03;
	chip->live.deliver_p = 0x06;
	if (route_runs(context, &machine, route_instr(0, CHECK_EITHER,
	    ROUTE_SNARF_NONE), "a backward ROUTE"))
		TEST_CHECK(context, chip->live.eject_stage[0] == 0x0f &&
		    chip->live.eject_stage[1] == 0x05 &&
		    chip->live.eject_stage[2] == 0x02, "the stages 0x%02x "
		    "0x%02x 0x%02x, expected 0x0f 0x05 0x02",
		    chip->live.eject_stage[0], chip->live.eject_stage[1],
		    chip->live.eject_stage[2]);
	array_gen_machine_destroy(&machine);
}

/* Restore an element of a generator machine's initial state. */
static void
restore_generated(void *self, const cm2_array_item_t *item, uint64_t value)
{
	array_gen_machine_t *machine = self;

	(void)cm2_array_restore(machine->array, item, value, NULL);
}

/*
 * The ejector's stages a ROUTE leaves, from the state before it. The
 * formula copies router_eject_shift()'s; the hand-tabulated tests
 * (test_receive_1991, test_receive_sprint, test_ejector_delay and the
 * ejector tester's cases) pin it independently. The property tests that
 * use it check the plumbing around it: that only a ROUTE moves the
 * stages, that it shifts them from the state before the ROUTE, and that
 * both hold in every engine and fast-path set.
 */
static void
shifted_stages(const kind_counts_t *n, const router_live_t *was,
    uint32_t snarf, uint8_t want[ROUTER_EJECT_STAGES])
{
	want[0] = (uint8_t)(was->output & low(n->combining));
	want[1] = was->eject_stage[0];
	if (snarf == ROUTE_SNARF_LATCH_DELIVER)
		want[2] = was->deliver_p;
	else
		want[2] = (uint8_t)(was->eject_stage[1] & was->deliver_p);
}

/* What a bundle does to one chip's ejector, for the property tests. */
typedef struct ejector_step {
	bool		routed;		/* a ROUTE clocked the chip's section */
	uint32_t	snarf;		/* that ROUTE's snarf code */
	bool		read_bus;	/* a LOADA with BSEL read the bus */
} ejector_step_t;

/*
 * What bundle does to the ejector of a chip of section section, whose
 * WDS was wds and whose router was as was before the bundle: a ROUTE
 * that clocks the section shifts the stages, and a LOADA with BSEL that
 * clocks it reads the forward route bus where the WDS is 19 and the
 * router forward.
 */
static ejector_step_t
ejector_step_of(const cm2_bundle_t *bundle, uint32_t section, uint32_t wds,
    const router_live_t *was)
{
	const cm2_cycle_fields_t *fields = &bundle->section[section].fields;
	bool clocked = (bundle->clocked >> section & 1) != 0;
	ejector_step_t step = { .routed = false };

	if (!clocked)
		return (step);
	if (fields->cm_op == ARRAY_OP_ROUTE) {
		step.routed = true;
		step.snarf = instr_get(fields->instr, INSTR_ROUTE_SNARF);
	}
	step.read_bus = fields->cm_op == ARRAY_OP_LOADA &&
	    instr_get(fields->instr, INSTR_LOADA_BSEL) != 0 &&
	    wds == CUBE_ROUTER_WIRES && !was->backward;
	return (step);
}

/*
 * One chip's ejector after a bundle: its stages as step says the bundle
 * leaves them, shifted from was after a ROUTE and as they were after
 * anything else; and after a read of the forward route bus, B as the OR
 * of the last stage by cell address. what names the bundle in a failure.
 */
static void
check_ejector_step(test_context_t *context, array_gen_machine_t *machine,
    const kind_counts_t *n, uint32_t chip, const router_live_t *was,
    const ejector_step_t *step, const char *what)
{
	const router_chip_t *now = router_chip(machine, chip);
	const uint8_t *stages = now->live.eject_stage;
	uint8_t want[ROUTER_EJECT_STAGES];
	uint16_t bus, want_bus;

	bcopy(was->eject_stage, want, sizeof(want));
	if (step->routed)
		shifted_stages(n, was, step->snarf, want);
	TEST_CHECK(context, bcmp(stages, want, sizeof(want)) == 0, "%s chip "
	    "%u: the stages 0x%02x 0x%02x 0x%02x, expected 0x%02x 0x%02x "
	    "0x%02x", what, chip, stages[0], stages[1], stages[2], want[0],
	    want[1], want[2]);
	if (!step->read_bus)
		return;
	bus = plane(machine, CM2_ARRAY_PLANE_B, chip);
	want_bus = stages_bus(n, now);
	TEST_CHECK(context, bus == want_bus, "%s chip %u: the route bus "
	    "0x%04x, expected 0x%04x", what, chip, bus, want_bus);
}

/* A shape the generator-stream property runs on each kind. */
typedef struct stream_shape {
	uint32_t	processors;
	uint32_t	sections;
	int		bundles;
} stream_shape_t;

#define STREAM_CHIPS_MAX	128	/* the chips of the largest shape */

/*
 * One generator stream of the ejector property, on a machine of kind n
 * and shape spec from the generator's initial state, the even chips
 * under WDS 19: every bundle runs, and then every chip's ejector is as
 * check_ejector_step() requires.
 */
static void
run_ejector_stream(test_context_t *context, const kind_counts_t *n,
    const stream_shape_t *spec, uint64_t seed)
{
	array_gen_shape_t shape = {
		.processors = spec->processors, .memory_bits = 64,
		.sections = spec->sections, .first_chip = 0,
		.chip_kind = n->kind,
	};
	uint32_t chips = shape.processors / 16;
	uint32_t per_section = chips / shape.sections;
	router_live_t before[STREAM_CHIPS_MAX];
	uint32_t wds[STREAM_CHIPS_MAX];
	uint32_t shifts = 0, reads = 0;
	array_gen_machine_t machine;
	array_gen_stream_t stream;
	cm2_error_t error;

	if (!TEST_REQUIRE(context, chips <= STREAM_CHIPS_MAX, "%u chips",
	    chips) || !TEST_REQUIRE_STATUS(context,
	    array_gen_machine_create(&machine, &shape, context->fastpaths,
	    &error), CM2_OK, &error))
		return;
	array_gen_stream_init(&stream, &shape, seed, true);
	array_gen_initial_state(&stream, restore_generated, &machine);
	for (uint32_t chip = 0; chip < chips; chip += 2)
		restore_item(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS,
		    chip, CUBE_ROUTER_WIRES);

	for (int b = 0; b < spec->bundles && context->failures == 0; b++) {
		cm2_bundle_t bundle;
		char what[64];

		array_gen_bundle(&stream, &bundle);
		for (uint32_t chip = 0; chip < chips; chip++) {
			before[chip] = router_chip(&machine, chip)->live;
			wds[chip] = (uint32_t)read_item(&machine,
			    CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS, chip);
		}
		if (!bundle_runs(context, &machine, &bundle,
		    "a bundle of a legal stream"))
			break;
		(void)snprintf(what, sizeof(what), "%s %u sections bundle %d",
		    n->name, shape.sections, b);
		for (uint32_t chip = 0; chip < chips; chip++) {
			ejector_step_t step = ejector_step_of(&bundle,
			    chip / per_section, wds[chip], &before[chip]);

			check_ejector_step(context, &machine, n, chip,
			    &before[chip], &step, what);
			shifts += step.routed ? 1 : 0;
			reads += step.read_bus ? 1 : 0;
		}
	}
	TEST_CHECK(context, shifts > 0 && reads > 0, "%s %u sections: %u "
	    "shifts and %u reads checked", n->name, shape.sections, shifts,
	    reads);
	array_gen_machine_destroy(&machine);
}

/*
 * The ejector property on the differential generator's legal streams,
 * which draw LOADAs with BSEL among every other bundle and must run
 * through: on a one-section and a two-section machine of each kind,
 * after every bundle each chip's stages changed only if its section was
 * clocked with a ROUTE, and then as the shift gives them from the state
 * before; and a LOADA with BSEL loaded into each forward chip whose WDS
 * was 19 the OR of its last stage by cell address.
 */
static void
test_ejector_property_streams(test_context_t *context)
{
	static const stream_shape_t shapes[] = {
		{ 128, 1, 2000 }, { 2048, 2, 600 },
	};

	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		for (size_t sh = 0; sh < CM2_NITEMS(shapes); sh++)
			run_ejector_stream(context, &kinds[k], &shapes[sh],
			    17 + sh);
	}
}

/* The bundles the ejector property draws. */
typedef enum ejector_draw {
	DRAW_LOADA,
	DRAW_LOADA_BSEL,
	DRAW_LOADB,
	DRAW_STORE,
	DRAW_REGISTER_WRITE,
	DRAW_ROUTE,
	DRAW_COUNT
} ejector_draw_t;

/* The registers whose writes the property draws: 15, 16, 28 and 23. */
static const uint32_t ejector_registers[] = { 15, 16, 28, 23 };

/*
 * A drawn ROUTE that keeps to the model: any snarf but 4 forward; within
 * the backward limits (no decision cycle, check either, snarf 0 or match)
 * when the routers are backward. The bundle carries the odd flip-flop
 * the instruction names.
 */
static cm2_bundle_t
ejector_route_bundle(bool backward)
{
	uint32_t snarf, cycle;
	uint16_t instr;
	cm2_bundle_t bundle;

	if (backward) {
		cycle = 2 * array_gen_below(&draws, 32);	/* even */
		instr = route_instr(cycle, CHECK_EITHER, random_bits(1) != 0 ?
		    ROUTE_SNARF_MATCH : ROUTE_SNARF_NONE);
	} else {
		snarf = random_bits(3);
		if (snarf == ROUTE_SNARF_RESERVED)
			snarf = ROUTE_SNARF_LATCH_DELIVER;
		instr = instr_put(route_instr(random_bits(6), random_bits(2),
		    snarf), INSTR_ROUTE_ODD, (uint16_t)random_bits(1));
	}
	bundle = bundle_of(ARRAY_OP_ROUTE, instr);
	bundle.section[0].fields.odd = (uint8_t)instr_get(instr,
	    INSTR_ROUTE_ODD);
	return (bundle);
}

/*
 * A drawn RUG write of one of ejector_registers on every chip, its words
 * put into A first. A write of register 23 gives every chip the same
 * word, so all the routers take one direction, kept in *backward.
 */
static cm2_bundle_t
ejector_register_write(array_gen_machine_t *machine, uint32_t chips,
    bool *backward)
{
	uint32_t reg = ejector_registers[array_gen_below(&draws,
	    CM2_NITEMS(ejector_registers))];
	uint16_t mode = reg == 23 ? (uint16_t)random_bits(16) : 0;

	if (reg == 23)
		*backward = (mode >> 2 & 1) != 0;
	for (uint32_t chip = 0; chip < chips; chip++)
		set_plane(machine, CM2_ARRAY_PLANE_A, chip, reg == 23 ? mode :
		    (uint16_t)random_bits(16));
	return (bundle_of(ARRAY_OP_RUG, rug_instr(ARRAY_RUG_W_A, reg)));
}

/*
 * One bundle of the ejector property's stream, of the kind draw, on a
 * machine of chips chips whose routers are backward when *backward is.
 */
static cm2_bundle_t
ejector_bundle(array_gen_machine_t *machine, uint32_t chips,
    ejector_draw_t draw, bool *backward)
{
	switch (draw) {
	case DRAW_LOADA:
		return (bundle_of(ARRAY_OP_LOADA, 0));
	case DRAW_LOADA_BSEL:
		return (bundle_of(ARRAY_OP_LOADA,
		    instr_put(0, INSTR_LOADA_BSEL, 1)));
	case DRAW_LOADB:
		return (bundle_of(ARRAY_OP_LOADB, 0));
	case DRAW_STORE:
		return (bundle_of(ARRAY_OP_STORE, instr_put(instr_put(0,
		    INSTR_STORE_FLAGW, 7), INSTR_STORE_CUBE,
		    (uint16_t)random_bits(3))));
	case DRAW_REGISTER_WRITE:
		return (ejector_register_write(machine, chips, backward));
	case DRAW_ROUTE:
		return (ejector_route_bundle(*backward));
	case DRAW_COUNT:
		break;
	}
	abort();
}

/*
 * The ejector property: random streams of LOADAs with and without BSEL,
 * LOADBs, STOREs, RUG writes of registers 15, 16 and 28, which hold the
 * cell addresses and deliver-p, and of register 23, which turns every
 * router forward or backward, and ROUTEs with every snarf code but 4.
 * After every bundle: a bundle other than a ROUTE left every stage as it
 * was; a ROUTE shifted each chip's stages from its state before, the
 * first stage taking the router output's combining rows, the second the
 * first, the last the second gated by deliver-p or, under latch deliver,
 * deliver-p itself; and every forward read of the route bus, on the
 * chips whose WDS is 19, loaded the OR of the last stage by cell
 * address. On each kind, four chips start from random forward routers,
 * the even two under WDS 19.
 */
static void
test_ejector_property(test_context_t *context)
{
	enum { CHIPS = 4, BUNDLES = 3000 };

	array_gen_seed(&draws, 11);
	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		const kind_counts_t *n = &kinds[k];
		router_live_t before[CHIPS];
		uint32_t wds[CHIPS];
		uint32_t shifts = 0, reads = 0;
		array_gen_machine_t machine;
		bool backward = false;

		if (!open_machine(context, &machine, CHIPS * 16, n->kind))
			return;
		for (uint32_t chip = 0; chip < CHIPS; chip++) {
			router_chip_t *router = router_chip(&machine, chip);

			random_chip(n, router);
			router->live.backward = false;
			wds[chip] = chip % 2 == 0 ? CUBE_ROUTER_WIRES :
			    CUBE_ROUTER_WIRES - 1;
			restore_item(&machine, CM2_ARRAY_ITEM_CHIP,
			    CM2_ARRAY_CHIP_WDS, chip, wds[chip]);
		}
		for (int b = 0; b < BUNDLES && context->failures == 0; b++) {
			ejector_draw_t draw = (ejector_draw_t)array_gen_below(
			    &draws, DRAW_COUNT);
			cm2_bundle_t bundle = ejector_bundle(&machine, CHIPS,
			    draw, &backward);
			char what[64];

			for (uint32_t chip = 0; chip < CHIPS; chip++)
				before[chip] =
				    router_chip(&machine, chip)->live;
			if (!bundle_runs(context, &machine, &bundle,
			    "a bundle of the stream"))
				break;
			(void)snprintf(what, sizeof(what), "%s bundle %d (draw "
			    "%d)", n->name, b, (int)draw);
			for (uint32_t chip = 0; chip < CHIPS; chip++) {
				ejector_step_t step = ejector_step_of(&bundle,
				    0, wds[chip], &before[chip]);

				check_ejector_step(context, &machine, n, chip,
				    &before[chip], &step, what);
				shifts += step.routed ? 1 : 0;
				reads += step.read_bus ? 1 : 0;
			}
		}
		TEST_CHECK(context, shifts > 0 && reads > 0, "%s: %u shifts "
		    "and %u reads checked", n->name, shifts, reads);
		array_gen_machine_destroy(&machine);
	}
}

/*
 * The eager reference. The router defers the effects a LOADA and a STORE
 * have on it: a LOADA copies RBP into RBI, the last exit bits into
 * heart-out and each parity unit's first latch into its second, and a
 * STORE copies RBP into RBI and loads the parity command from its CUBE
 * field [BETA pp. 8, 17; heart-tester.lisp, msg-parity-tester.lisp].
 * The router keeps those effects in the section's pending field and
 * applies them when a chip's view is built. The reference applies each
 * effect in its own bundle instead: a second machine runs the same
 * bundles, and after each one the test copies the effects of the
 * section's LOADA or STORE into that machine's stored latches and clears
 * its pending field, so its view is always its stored state. The two
 * machines must then agree after every bundle in every chip's view and
 * in everything else they hold. Every value a chip takes from its router
 * (flag 6, the route bus, a register, the wire output, the router output
 * and the global term) lands in the chips' state in the bundle that
 * reads it, and the streams draw the bundles that read each one, so the
 * comparison of the whole state checks every getter where it is used.
 * The stored latches and the pending fields themselves differ by design,
 * and so does the inference record in one entry, router-transfers,
 * which records that a view applied a pending effect, as only the
 * router's machine ever does.
 */
typedef struct eager_pair {
	array_gen_machine_t	lazy;	/* the router as built */
	array_gen_machine_t	eager;	/* the reference */
	uint32_t		chips;
	uint32_t		sections;
} eager_pair_t;

/*
 * The deferred latches after a section's cycle under the eager model,
 * from the latches before it and the router's other fields, which no
 * LOADA or STORE changes.
 */
static void
apply_eager_effect(const cm2_cycle_fields_t *fields, const router_live_t *live,
    router_deferred_t *deferred)
{
	if (fields->cm_op == ARRAY_OP_LOADA) {
		deferred->rbi = live->rbp;
		deferred->heart_out = live->exit[0];
		deferred->parity_out_2 = live->parity_out;
		deferred->parity_in_2 = live->parity_in;
	} else if (fields->cm_op == ARRAY_OP_STORE) {
		deferred->rbi = live->rbp;
		deferred->parity_cmd = (uint8_t)instr_get(fields->instr,
		    INSTR_STORE_CUBE);
	}
}

/* Whether reg is one of the router's RUG registers. */
static bool
is_router_register(uint32_t reg)
{
	for (size_t r = 0; r < CM2_NITEMS(router_registers); r++) {
		if (router_registers[r] == reg)
			return (true);
	}
	return (false);
}

/*
 * Whether a section's cycle builds a chip's router view, and so applies
 * the section's pending field: a ROUTE; a RUG access of a router
 * register; and a RUG read of cube-out, register 26, which reads the
 * wire output from the view on a chip under WDS 19, as every chip that
 * reads it here is. A RUG access of any other register, request
 * (register 1) among them, reads no view.
 */
static bool
cycle_uses_router_view(const cm2_cycle_fields_t *fields)
{
	uint32_t reg;
	bool read;

	if (fields->cm_op == ARRAY_OP_ROUTE)
		return (true);
	if (fields->cm_op != ARRAY_OP_RUG ||
	    instr_get(fields->instr, INSTR_RUG_NEWS) != 0)
		return (false);
	reg = instr_get(fields->instr, INSTR_RUG_REG);
	read = instr_get(fields->instr, INSTR_RUG_RW) != 0;
	return (is_router_register(reg) || (reg == 26 && read));
}

/* Open both machines of a pair of a shape, or neither. */
static bool
open_eager_pair(test_context_t *context, eager_pair_t *pair,
    const array_gen_shape_t *shape)
{
	cm2_error_t error;

	pair->chips = shape->processors / 16;
	pair->sections = shape->sections;
	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create(&pair->lazy,
	    shape, context->fastpaths, &error), CM2_OK, &error))
		return (false);
	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create(
	    &pair->eager, shape, context->fastpaths, &error), CM2_OK,
	    &error)) {
		array_gen_machine_destroy(&pair->lazy);
		return (false);
	}
	return (true);
}

static void
close_eager_pair(eager_pair_t *pair)
{
	array_gen_machine_destroy(&pair->lazy);
	array_gen_machine_destroy(&pair->eager);
}

/* Restore an element into both machines of a pair. */
static void
restore_eager_pair(void *self, const cm2_array_item_t *item, uint64_t value)
{
	eager_pair_t *pair = self;

	(void)cm2_array_restore(pair->lazy.array, item, value, NULL);
	(void)cm2_array_restore(pair->eager.array, item, value, NULL);
}

/*
 * Run a bundle on both machines, then apply the effects of each clocked
 * section's cycle to the reference's chips of that section and clear
 * the section's pending field there. *met_pending counts the cycles
 * that build a router view (cycle_uses_router_view()) while a LOADA's
 * or a STORE's effect is pending on the router's machine. False if the
 * bundle failed or stopped on either.
 */
static bool
run_eager_bundle(test_context_t *context, eager_pair_t *pair,
    const cm2_bundle_t *bundle, uint32_t *met_pending)
{
	uint32_t per_section = pair->chips / pair->sections;

	for (uint32_t s = 0; s < pair->sections; s++) {
		if ((bundle->clocked >> s & 1) == 0)
			continue;
		if (!cycle_uses_router_view(&bundle->section[s].fields))
			continue;
		if ((pending(context, &pair->lazy, s) &
		    (CM2_ARRAY_ROUTER_PENDING_LOADA |
		    CM2_ARRAY_ROUTER_PENDING_STORE)) != 0)
			(*met_pending)++;
	}
	if (!bundle_runs(context, &pair->lazy, bundle, "the router's machine"))
		return (false);
	if (!bundle_runs(context, &pair->eager, bundle, "the reference"))
		return (false);

	for (uint32_t s = 0; s < pair->sections; s++) {
		if ((bundle->clocked >> s & 1) == 0)
			continue;
		for (uint32_t chip = s * per_section;
		    chip < (s + 1) * per_section; chip++) {
			router_chip_t *reference = router_chip(&pair->eager,
			    chip);

			apply_eager_effect(&bundle->section[s].fields,
			    &reference->live, &reference->deferred);
		}
		if (!set_pending(context, &pair->eager, s, 0))
			return (false);
	}
	return (true);
}

/*
 * Whether any chip's view differs between the pair: the router's built
 * from its section's pending field, the reference's from its stored
 * latches alone. Describes the first chip that differs in what.
 */
static bool
eager_views_differ(test_context_t *context, eager_pair_t *pair, char *what,
    size_t size)
{
	uint32_t per_section = pair->chips / pair->sections;

	for (uint32_t chip = 0; chip < pair->chips; chip++) {
		uint8_t lazy_pending = pending(context, &pair->lazy,
		    chip / per_section);
		router_view_t lazy = router_view(router_chip(&pair->lazy, chip),
		    lazy_pending);
		router_view_t eager = router_view(router_chip(&pair->eager,
		    chip), 0);
		bool live_alike = bcmp(lazy.live, eager.live,
		    sizeof(*lazy.live)) == 0;

		if (live_alike && bcmp(&lazy.deferred, &eager.deferred,
		    sizeof(lazy.deferred)) == 0)
			continue;
		(void)snprintf(what, size, "chip %u's view differs: rbi 0x%02x "
		    "heart-out 0x%02x parity 0x%02x 0x%02x command %u, the "
		    "reference's 0x%02x 0x%02x 0x%02x 0x%02x %u, the live "
		    "fields %s", chip, lazy.deferred.rbi,
		    lazy.deferred.heart_out, lazy.deferred.parity_out_2,
		    lazy.deferred.parity_in_2, lazy.deferred.parity_cmd,
		    eager.deferred.rbi, eager.deferred.heart_out,
		    eager.deferred.parity_out_2, eager.deferred.parity_in_2,
		    eager.deferred.parity_cmd, live_alike ? "alike" : "differ");
		return (true);
	}
	return (false);
}

/*
 * Lend the reference what differs from the router's machine by design,
 * so that a comparison of the whole states sees only what must agree:
 * the router's machine's stored latches, saving the reference's own in
 * saved, one per chip; its pending fields; and its router-transfers
 * entry. take_back_reference_state() must follow before the reference
 * runs another bundle. False, with a check failed, if a pending field
 * cannot be written.
 */
static bool
lend_router_state(test_context_t *context, eager_pair_t *pair,
    router_deferred_t *saved)
{
	uint64_t transfers_cycle;

	for (uint32_t chip = 0; chip < pair->chips; chip++) {
		saved[chip] = router_chip(&pair->eager, chip)->deferred;
		router_chip(&pair->eager, chip)->deferred =
		    router_chip(&pair->lazy, chip)->deferred;
	}
	for (uint32_t s = 0; s < pair->sections; s++) {
		if (!set_pending(context, &pair->eager, s,
		    pending(context, &pair->lazy, s)))
			return (false);
	}
	if (array_gen_exercised(&pair->lazy, CM2_INFERENCE_ROUTER_TRANSFERS,
	    &transfers_cycle))
		(void)cm2_array_restore_inference(pair->eager.array,
		    CM2_INFERENCE_ROUTER_TRANSFERS, transfers_cycle, NULL);
	return (true);
}

/*
 * Take back what lend_router_state() lent: the reference's stored
 * latches from saved, and its pending fields, which are 0 between
 * bundles, since run_eager_bundle() clears them after each. The
 * router-transfers entry stays, as cm2_array_restore_inference() keeps
 * an entry's earliest cycle and has no way to clear one; that is
 * harmless, because the reference itself never records the entry (its
 * views never apply a pending field), so the entry stays the router's
 * machine's first cycle, which no later bundle changes.
 */
static bool
take_back_reference_state(test_context_t *context, eager_pair_t *pair,
    const router_deferred_t *saved)
{
	for (uint32_t chip = 0; chip < pair->chips; chip++)
		router_chip(&pair->eager, chip)->deferred = saved[chip];
	for (uint32_t s = 0; s < pair->sections; s++) {
		if (!set_pending(context, &pair->eager, s, 0))
			return (false);
	}
	return (true);
}

/*
 * Whether the pair differs after a bundle: in any chip's view
 * (eager_views_differ()), or in anything else either machine holds.
 * For the second comparison the reference borrows what differs by
 * design (lend_router_state()); array_gen_differ() then compares the
 * whole states, every router's included, the run states, the stops and
 * the inference records; its description names the router's machine's
 * values as those "with the fast paths" and the reference's as those
 * "without". memory_rows are the rows the bundles since the last
 * comparison addressed, or NULL for every row.
 */
static bool
eager_pair_differs(test_context_t *context, eager_pair_t *pair,
    array_gen_rows_t *memory_rows, char *what, size_t size)
{
	array_gen_rows_t every_row = { .count = 0 };
	router_deferred_t *saved;
	bool differs, lent, taken_back;

	if (eager_views_differ(context, pair, what, size))
		return (true);

	saved = calloc(pair->chips, sizeof(*saved));
	if (saved == NULL) {
		(void)snprintf(what, size, "out of memory");
		return (true);
	}
	lent = lend_router_state(context, pair, saved);
	differs = array_gen_differ(&pair->lazy, &pair->eager,
	    memory_rows == NULL, memory_rows != NULL ? memory_rows :
	    &every_row, what, size);
	taken_back = take_back_reference_state(context, pair, saved);
	free(saved);
	if (!lent || !taken_back) {
		(void)snprintf(what, size, "a pending field could not be "
		    "written");
		return (true);
	}
	return (differs);
}

/* The bundles the eager property's own streams draw. */
typedef enum eager_draw {
	EAGER_LOADA,
	EAGER_LOADB,
	EAGER_STORE,
	EAGER_REGISTER_WRITE,
	EAGER_REGISTER_READ,
	EAGER_ROUTE,
	EAGER_DRAW_COUNT
} eager_draw_t;

/*
 * The registers a RUG reads into A or C: every router register, the
 * request register 1 on the flag-6 plane, and cube-out, register 26,
 * which every chip of the property's machines can read under WDS 19.
 */
static uint32_t
eager_read_register(void)
{
	uint32_t pick = array_gen_below(&draws, CM2_NITEMS(router_registers) +
	    2);

	if (pick == CM2_NITEMS(router_registers))
		return (1);
	if (pick == CM2_NITEMS(router_registers) + 1)
		return (26);
	return (router_registers[pick]);
}

/*
 * A RUG write of a router register or of register 1 from A or C, its
 * words put into A and C of both machines first, every chip's word
 * random but for register 23's, which is the same on every
 * chip so that the routers keep one direction, kept in *backward.
 */
static cm2_bundle_t
eager_register_write(eager_pair_t *pair, bool *backward)
{
	uint32_t pick = array_gen_below(&draws, CM2_NITEMS(router_registers) +
	    1);
	uint32_t reg = pick < CM2_NITEMS(router_registers) ?
	    router_registers[pick] : 1;
	uint16_t mode = (uint16_t)random_bits(16);
	uint32_t op = random_bits(1) != 0 ? ARRAY_RUG_W_A : ARRAY_RUG_W_C;

	if (reg == 23)
		*backward = (mode >> 2 & 1) != 0;
	for (uint32_t chip = 0; chip < pair->chips; chip++) {
		uint16_t word = reg == 23 ? mode : (uint16_t)random_bits(16);
		cm2_array_item_t item = {
			.kind = CM2_ARRAY_ITEM_PLANE, .chip = chip,
		};

		item.field = CM2_ARRAY_PLANE_A;
		restore_eager_pair(pair, &item, word);
		item.field = CM2_ARRAY_PLANE_C;
		restore_eager_pair(pair, &item, word);
	}
	return (bundle_of(ARRAY_OP_RUG, rug_instr(op, reg)));
}

/* A flag a LOADA or LOADB reads: any but 4 and 5, which are reserved. */
static uint16_t
eager_flag_read(void)
{
	static const uint16_t readable[] = { 0, 1, 2, 3, 6, 7 };

	return (readable[array_gen_below(&draws, CM2_NITEMS(readable))]);
}

/*
 * One bundle of the eager property's own stream on the routers, which
 * are backward when *backward is: LOADAs, LOADBs and STOREs with random
 * fields, a random CUBE-CNTL code and a random row, so that some read
 * flag 6 or the route bus, some write flag 6, and every parity command
 * reaches the pending field; RUG writes and reads of the router's
 * registers; and ROUTEs within the model.
 */
static cm2_bundle_t
eager_bundle(eager_pair_t *pair, eager_draw_t draw, bool *backward)
{
	cm2_bundle_t bundle;
	uint16_t instr = 0;

	switch (draw) {
	case EAGER_LOADA:
		instr = instr_put(instr, INSTR_LOADA_FLAGR, eager_flag_read());
		instr = instr_put(instr, INSTR_LOADA_BSEL,
		    (uint16_t)random_bits(1));
		instr = instr_put(instr, INSTR_LOADA_ALUC,
		    (uint16_t)random_bits(8));
		bundle = bundle_of(ARRAY_OP_LOADA, instr);
		break;
	case EAGER_LOADB:
		instr = instr_put(instr, INSTR_LOADB_COND, eager_flag_read());
		instr = instr_put(instr, INSTR_LOADB_ALUS,
		    (uint16_t)random_bits(8));
		bundle = bundle_of(ARRAY_OP_LOADB, instr);
		break;
	case EAGER_STORE:
		instr = instr_put(instr, INSTR_STORE_FLAGW,
		    (uint16_t)random_bits(3));
		instr = instr_put(instr, INSTR_STORE_CUBE,
		    (uint16_t)random_bits(4));
		bundle = bundle_of(ARRAY_OP_STORE, instr);
		break;
	case EAGER_REGISTER_WRITE:
		return (eager_register_write(pair, backward));
	case EAGER_REGISTER_READ:
		return (bundle_of(ARRAY_OP_RUG, rug_instr(random_bits(1) != 0 ?
		    ARRAY_RUG_R_A : ARRAY_RUG_R_C, eager_read_register())));
	case EAGER_ROUTE:
		return (ejector_route_bundle(*backward));
	case EAGER_DRAW_COUNT:
	default:
		abort();
	}
	bundle.section[0].fields.cube_cntl = (uint8_t)random_bits(3);
	bundle.section[0].fields.maddr = random_bits(6);
	return (bundle);
}

/*
 * The starting state of the eager property's own streams, alike in both
 * machines: random forward routers, every chip under WDS 19 and WDR 31,
 * as SET-CUBE-CONTROL leaves them (heart-tester.lisp), random planes and
 * random words in the rows of memory.
 */
static void
start_eager_pair(eager_pair_t *pair, const kind_counts_t *n, uint32_t rows)
{
	for (uint32_t chip = 0; chip < pair->chips; chip++) {
		cm2_array_item_t item = { .chip = chip };
		router_chip_t router;

		random_chip(n, &router);
		router.live.backward = false;
		*router_chip(&pair->lazy, chip) = router;
		*router_chip(&pair->eager, chip) = router;

		item.kind = CM2_ARRAY_ITEM_CHIP;
		item.field = CM2_ARRAY_CHIP_WDS;
		restore_eager_pair(pair, &item, CUBE_ROUTER_WIRES);
		item.field = CM2_ARRAY_CHIP_WDR;
		restore_eager_pair(pair, &item, 31);

		item.kind = CM2_ARRAY_ITEM_PLANE;
		for (item.field = 0; item.field < CM2_ARRAY_PLANE_COUNT;
		    item.field++)
			restore_eager_pair(pair, &item, random_bits(16));

		item.kind = CM2_ARRAY_ITEM_MEMORY;
		item.field = CM2_ARRAY_MEMORY_DATA;
		for (item.row = 0; item.row < rows; item.row++)
			restore_eager_pair(pair, &item, random_bits(16));
	}
}

/*
 * The eager property on the property's own streams: on each kind, four
 * chips of one section start as start_eager_pair() leaves them, with
 * pending fields of 0; then a stream of LOADAs, LOADBs, STOREs, RUG
 * writes and reads of the router's registers and ROUTEs, forward and,
 * after a write of register 23 turns the routers, backward, the two
 * machines compared after every bundle. At least 300 cycles that build
 * a router view must meet a pending effect.
 */
static void
test_eager_reference(test_context_t *context)
{
	enum { CHIPS = 4, BUNDLES = 3000, ROWS = 64 };

	array_gen_seed(&draws, 21);
	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		const kind_counts_t *n = &kinds[k];
		array_gen_shape_t shape = {
			.processors = CHIPS * 16, .memory_bits = ROWS,
			.sections = 1, .first_chip = 0, .chip_kind = n->kind,
		};
		uint32_t met_pending = 0;
		eager_pair_t pair;
		bool backward = false;
		char what[320];

		if (!open_eager_pair(context, &pair, &shape))
			return;
		start_eager_pair(&pair, n, ROWS);
		for (int b = 0; b < BUNDLES && context->failures == 0; b++) {
			eager_draw_t draw = (eager_draw_t)array_gen_below(
			    &draws, EAGER_DRAW_COUNT);
			cm2_bundle_t bundle = eager_bundle(&pair, draw,
			    &backward);

			if (!run_eager_bundle(context, &pair, &bundle,
			    &met_pending))
				break;
			TEST_CHECK(context, !eager_pair_differs(context, &pair,
			    NULL, what, sizeof(what)), "%s bundle %d (draw "
			    "%d): %s", n->name, b, (int)draw, what);
		}
		TEST_CHECK(context, met_pending >= 300, "%s: %u cycles that "
		    "build a router view met a pending effect", n->name,
		    met_pending);
		close_eager_pair(&pair);
	}
}

/*
 * The eager property on the differential generator's legal streams,
 * which draw every opcode with the router's registers and ROUTEs among
 * them, on a one-section machine of 8 chips and a two-section machine of
 * 128, whose sections keep pending fields of their own and may run
 * different records; the even chips under WDS 19. Memory is compared on
 * the rows each bundle addressed, and on every row at the end.
 */
static void
test_eager_reference_streams(test_context_t *context)
{
	static const stream_shape_t shapes[] = {
		{ 128, 1, 1500 }, { 2048, 2, 400 },
	};

	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		for (size_t sh = 0; sh < CM2_NITEMS(shapes); sh++) {
			array_gen_shape_t shape = {
				.processors = shapes[sh].processors,
				.memory_bits = 64,
				.sections = shapes[sh].sections,
				.first_chip = 0, .chip_kind = kinds[k].kind,
			};
			array_gen_rows_t rows = { .count = 0 };
			uint32_t met_pending = 0;
			array_gen_stream_t stream;
			eager_pair_t pair;
			char what[320];
			int b;

			if (!open_eager_pair(context, &pair, &shape))
				return;
			array_gen_stream_init(&stream, &shape, 31 + sh, true);
			array_gen_initial_state(&stream, restore_eager_pair,
			    &pair);
			for (uint32_t chip = 0; chip < pair.chips; chip += 2) {
				cm2_array_item_t item = {
					.kind = CM2_ARRAY_ITEM_CHIP,
					.field = CM2_ARRAY_CHIP_WDS,
					.chip = chip,
				};

				restore_eager_pair(&pair, &item,
				    CUBE_ROUTER_WIRES);
			}
			for (b = 0; b < shapes[sh].bundles &&
			    context->failures == 0; b++) {
				cm2_bundle_t bundle;

				array_gen_bundle(&stream, &bundle);
				array_gen_rows_note(&rows, &pair.lazy.params,
				    &bundle);
				if (!run_eager_bundle(context, &pair, &bundle,
				    &met_pending))
					break;
				TEST_CHECK(context, !eager_pair_differs(context,
				    &pair, &rows, what, sizeof(what)), "%s, %u "
				    "sections, bundle %d: %s", kinds[k].name,
				    shape.sections, b, what);
			}
			TEST_CHECK(context, !eager_pair_differs(context, &pair,
			    NULL, what, sizeof(what)), "%s, %u sections, at "
			    "the end: %s", kinds[k].name, shape.sections,
			    what);
			TEST_CHECK(context, met_pending > 0, "%s, %u "
			    "sections: no cycle that builds a router view "
			    "met a pending effect", kinds[k].name,
			    shape.sections);
			close_eager_pair(&pair);
		}
	}
}

/*
 * The determinism run. TMC's router verifier expects one send to leave
 * the same router state at every petit cycle whenever it is repeated
 * (manual 7.2), and the model must give the same bundles the same state
 * whatever the drain points. The send's llsrs follow the 1991 forward
 * schedule (router-uc.lisp, the llsr macro; research survey 40, findings
 * 4 and 9): the LOADB with CUBE-CNTL 2 and COND from the test flag, the
 * LOADA with BSEL and CUBE-CNTL 1, the STORE with CUBE-CNTL 3, which
 * writes its scratch word, writes flag 6 in the llsrs of cycles 63 and
 * 0 and carries the parity command, and the ROUTE with CUBE-CNTL 4,
 * with the check and snarf codes of its cycle, which reads its buffer
 * word and writes the router output back (send_buffer_slot()).
 */
#define DETERMINISM_CYCLES	64	/* the llsrs of one petit cycle */

/*
 * The router buffers of the send, as the 1991 llsr keeps them: each
 * ROUTE addresses the buffer base plus a pointer that steps down one
 * word per llsr and, past the bottom word, returns to the top with the
 * odd flip-flop toggled. A ROUTE reads one half of its word and writes
 * the other: under WE-CNTL 2 the flip-flop picks the half written, and
 * as INSTR bit 15 the half read. So a word comes back every
 * SEND_BUFFER_WORDS llsrs with the flip-flop the other way, and its
 * ROUTE then reads the half that the word's previous ROUTE wrote, the
 * router output of SEND_BUFFER_WORDS llsrs before (router-uc.lisp, the
 * llsr and route macros; research survey 16, finding 11).
 *
 * Inference: for this run's petit cycle of 64 llsrs the loop is
 * 38 = 64 - 24 - 2 words. A bit that enters the heart in some llsr
 * leaves it 24 llsrs later (research survey 40, finding 2; survey 49,
 * finding 9), and the ROUTE one llsr after that writes it as router
 * output. The ROUTE one llsr before the bit's turn to enter again, 64
 * llsrs after it first did, must read it back, and that ROUTE is
 * 64 - 24 - 2 llsrs after the one that wrote it. The 1991 send sizes
 * its loop from the message length instead. A reading of router-uc.lisp
 * (DELIVERY-SETUP and GENERATE-DELIVERY-PHASE-1 to 4) and router.lisp
 * (DELIVERY-BUFFER-LENGTH-CONSTANT-CONSTANT) that no research record
 * holds yet gives a loop of the message length less 5 words in a petit
 * cycle of the message length plus 21 llsrs, the same difference of 26.
 */
#define SEND_BUFFER_WORDS	38

/*
 * The send's memory rows above its message rows 0 to 63: the STOREs'
 * scratch word, the cycle-25 RUG bundles' word, then the buffer words.
 */
#define SEND_STORE_ROW		DETERMINISM_CYCLES
#define SEND_RUG_ROW		(DETERMINISM_CYCLES + 1)
#define SEND_BUFFER_BASE	(DETERMINISM_CYCLES + 2)
#define SEND_MEMORY_BITS	128

_Static_assert(SEND_BUFFER_BASE + SEND_BUFFER_WORDS <= SEND_MEMORY_BITS,
    "the send's buffer words must fit its machine's memory");

/* The check code the 1991 schedule gives a cycle. */
static uint32_t
schedule_check(uint32_t cycle)
{
	if (cycle == 21)
		return (0);		/* neither: every detector set */
	if (cycle == 24)
		return (2);		/* the present bit must be 1 */
	if (cycle >= 25 && cycle <= 36)
		return (1);		/* the address bits must be 0 */
	return (CHECK_EITHER);
}

/* The snarf code the 1991 schedule gives a cycle. */
static uint32_t
schedule_snarf(uint32_t cycle)
{
	switch (cycle) {
	case 22:
		return (ROUTE_SNARF_RESET_DETECTORS);
	case 24:
		return (ROUTE_SNARF_LATCH_MESSAGE_PRESENT);
	case 41:
		return (ROUTE_SNARF_LATCH_CELL_ADDRESS);
	case 43:
		return (ROUTE_SNARF_MATCH);
	case 44:
	case 46:
		return (ROUTE_SNARF_LATCH_DELIVER);
	case 63:
		return (ROUTE_SNARF_LATCH_EMPTY);
	default:
		return (ROUTE_SNARF_NONE);
	}
}

/*
 * The parity command a cycle's STORE carries in its CUBE field, as the
 * 1991 forward schedule gives it for two bank bits (research survey 40,
 * finding 9): clear-parity-fwd (1) while the cube address enters the
 * heart, enable-parity-error-fwd (5) at cycle 24, clear-parity-bwd (2)
 * at cycle 37, where the bank bits are checked (survey 40, finding 4),
 * and select-parity-fwd (3), which enters the parity behind the data.
 * The send selects in the last llsr of its phase 4, the llsr before
 * the next petit cycle's cycle 63 (router-uc.lisp, phase 4; survey 49,
 * finding 9), here the llsr of cycle 62.
 */
static uint16_t
schedule_parity(uint32_t cycle)
{
	if (cycle >= 1 && cycle <= 12)
		return (1);
	switch (cycle) {
	case 24:
		return (5);
	case 37:
		return (2);
	case 62:
		return (3);
	default:
		return (0);
	}
}

/* Where the ROUTE of a send's llsr reads and writes its buffer word. */
typedef struct buffer_slot {
	uint32_t	row;
	/*
	 * The odd flip-flop: set, the ROUTE reads bits 15:8 of the word and
	 * writes bits 7:0; clear, the reverse.
	 */
	bool		odd;
} buffer_slot_t;

/*
 * The buffer word of the send's llsr number llsr, counted from the
 * run's first: the pointer starts at the top word with the odd
 * flip-flop clear, steps down one word per llsr, and toggles the
 * flip-flop each time it returns to the top (SEND_BUFFER_WORDS).
 */
static buffer_slot_t
send_buffer_slot(uint32_t llsr)
{
	uint32_t steps_down = llsr % SEND_BUFFER_WORDS;
	uint32_t wraps = llsr / SEND_BUFFER_WORDS;
	buffer_slot_t slot = {
		.row = SEND_BUFFER_BASE + SEND_BUFFER_WORDS - 1 - steps_down,
		.odd = wraps % 2 != 0,
	};

	return (slot);
}

/* A bundle of one cycle in every section of a machine, in one group. */
static cm2_bundle_t
bundle_in_every_section(uint32_t sections, const cm2_cycle_fields_t *fields)
{
	cm2_bundle_t bundle;

	bzero(&bundle, sizeof(bundle));
	bundle.clocked = (uint8_t)((1U << sections) - 1);
	for (uint32_t s = 0; s < sections; s++)
		bundle.section[s].fields = *fields;
	cm2_bundle_set_one_group(&bundle);
	return (bundle);
}

/*
 * The bundles of the send's llsr of a cycle, every section of the
 * machine running them in one group, into llsr; returns their count. The
 * LOADB reads the message bit of the cycle from row cycle, and the ROUTE
 * reads and writes the buffer word buffer names. After the llsr of cycle
 * 25 a RUG read of register 28 and a write of register 20 from A put the
 * present bits heart-out then holds into forward message-present, as the
 * 1991 schedule does there (research survey 40, finding 4).
 */
#define SEND_LLSR_MAX_BUNDLES	6

static uint32_t
send_llsr_bundles(uint32_t sections, uint32_t cycle, buffer_slot_t buffer,
    cm2_bundle_t llsr[SEND_LLSR_MAX_BUNDLES])
{
	enum { TEST_FLAG = 2, REQUEST_FLAG = 6, SINK_FLAG = 7 };
	uint16_t store = instr_put(0, INSTR_STORE_FLAGW, cycle == 63 ||
	    cycle == 0 ? REQUEST_FLAG : SINK_FLAG);
	uint16_t route = instr_put(route_instr(cycle, schedule_check(cycle),
	    schedule_snarf(cycle)), INSTR_ROUTE_XOR, 15);
	cm2_cycle_fields_t fields[SEND_LLSR_MAX_BUNDLES];
	uint32_t count = cycle == 25 ? 6 : 4;

	bzero(fields, sizeof(fields));
	fields[0].cm_op = ARRAY_OP_LOADB;
	fields[0].instr = instr_put(0, INSTR_LOADB_COND, TEST_FLAG);
	fields[0].cube_cntl = 2;
	fields[0].maddr = cycle;
	fields[1].cm_op = ARRAY_OP_LOADA;
	fields[1].instr = instr_put(0, INSTR_LOADA_BSEL, 1);
	fields[1].cube_cntl = 1;
	fields[2].cm_op = ARRAY_OP_STORE;
	fields[2].instr = instr_put(store, INSTR_STORE_CUBE,
	    schedule_parity(cycle));
	fields[2].cube_cntl = 3;
	fields[2].maddr = SEND_STORE_ROW;
	fields[2].we_cntl = 1;
	fields[3].cm_op = ARRAY_OP_ROUTE;
	fields[3].instr = instr_put(route, INSTR_ROUTE_ODD, buffer.odd);
	fields[3].cube_cntl = 4;
	fields[3].maddr = buffer.row;
	fields[3].we_cntl = 2;
	fields[3].odd = buffer.odd;
	fields[4].cm_op = ARRAY_OP_RUG;
	fields[4].instr = rug_instr(ARRAY_RUG_R_A, 28);
	fields[4].maddr = SEND_RUG_ROW;
	fields[5].cm_op = ARRAY_OP_RUG;
	fields[5].instr = rug_instr(ARRAY_RUG_W_A, 20);
	fields[5].maddr = SEND_RUG_ROW;
	for (uint32_t i = 0; i < count; i++)
		llsr[i] = bundle_in_every_section(sections, &fields[i]);
	return (count);
}

/*
 * The send's word in row row of a chip of a machine of chips chips, a
 * bit for each processor: the present bit in row 0 and relative address
 * bit a_d in row d + 1 (manual 7.2). An address bit is 1 one time in
 * four on the machine's dimensions, so that many messages reach their
 * destinations within a petit cycle, and 0 on the dimensions the machine
 * lacks, whose wires join no chip. The other rows are random.
 */
static uint16_t
send_word(uint32_t row, uint32_t chips)
{
	uint32_t dimensions = (uint32_t)__builtin_ctz(chips);

	if (row >= 1 && row <= 12) {
		if (row - 1 >= dimensions)
			return (0);
		return ((uint16_t)(random_bits(16) & random_bits(16)));
	}
	return ((uint16_t)random_bits(16));
}

/*
 * Write a router register of every chip of a machine of sections
 * sections and chips chips from A, which takes value on every chip; the
 * write must not stop.
 */
static bool
write_register_everywhere(test_context_t *context,
    array_gen_machine_t *machine, uint32_t sections, uint32_t chips,
    uint32_t reg, uint16_t value)
{
	cm2_cycle_fields_t fields;
	cm2_bundle_t write;

	for (uint32_t chip = 0; chip < chips; chip++)
		set_plane(machine, CM2_ARRAY_PLANE_A, chip, value);
	bzero(&fields, sizeof(fields));
	fields.cm_op = ARRAY_OP_RUG;
	fields.instr = rug_instr(ARRAY_RUG_W_A, reg);
	write = bundle_in_every_section(sections, &fields);
	return (bundle_runs(context, machine, &write, "a register write"));
}

/*
 * The router registers of the determinism run's machine as
 * open_send_machine() describes them.
 */
static bool
set_up_send_router(test_context_t *context, array_gen_machine_t *machine,
    uint32_t sections, uint32_t chips, uint16_t mode)
{
	enum { EVERY_BUFFER_EMPTY = 0x1fff, NO_SWITCH = 0x3fff };

	if (!write_register_everywhere(context, machine, sections, chips, 23,
	    mode))
		return (false);
	if (!write_register_everywhere(context, machine, sections, chips, 0,
	    EVERY_BUFFER_EMPTY))
		return (false);
	for (uint32_t d = 0; d < 12; d++) {
		if (!write_register_everywhere(context, machine, sections,
		    chips, 3 + d, NO_SWITCH))
			return (false);
	}
	return (true);
}

/*
 * One machine of the determinism run, ready to send: every chip under
 * WDS 19 and WDR 18, as the delivery set-up leaves it; its router's
 * registers as ROUTER-INIT-CODE writes them (router-uc.lisp), register
 * 23 the kind's mode, forward with every injector enabled and
 * desperation routing on the bottom row, and register 0 0x1FFF, every
 * buffer empty and every combining row ejectable; every column neither
 * valving nor merging, as RESET-HEART writes the dimension registers
 * (heart-tester.lisp); the last cycle 63, as the llsr of cycle 63 leaves
 * it; the test flag clear; and in rows 0 to 63 of every processor the
 * message bits send_word() draws.
 */
static bool
open_send_machine(test_context_t *context, array_gen_machine_t *machine,
    const kind_counts_t *n, const array_gen_shape_t *shape, uint64_t seed)
{
	uint16_t mode = n->kind == CM2_CHIP_BETA ? 0x0878 : 0x81f8;
	uint32_t chips = shape->processors / 16;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create(machine,
	    shape, context->fastpaths, &error), CM2_OK, &error))
		return (false);
	array_gen_seed(&draws, seed);
	for (uint32_t chip = 0; chip < chips; chip++) {
		restore_item(machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS,
		    chip, CUBE_ROUTER_WIRES);
		restore_item(machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDR,
		    chip, 18);
		set_plane(machine, CM2_ARRAY_PLANE_FLAG0 + 2, chip, 0);
		router_chip(machine, chip)->live.last_cycle = 63;
		for (uint32_t row = 0; row < DETERMINISM_CYCLES; row++)
			restore_word(machine, chip, row, send_word(row,
			    chips));
	}
	if (set_up_send_router(context, machine, shape->sections, chips,
	    mode))
		return (true);
	array_gen_machine_destroy(machine);
	return (false);
}

/* Whether two machines' routers differ anywhere; names the first chip. */
static bool
routers_differ(array_gen_machine_t *a, array_gen_machine_t *b,
    uint32_t chips, uint32_t *chip)
{
	for (*chip = 0; *chip < chips; (*chip)++) {
		if (bcmp(router_chip(a, *chip), router_chip(b, *chip),
		    sizeof(router_chip_t)) != 0)
			return (true);
	}
	return (false);
}

/* The two runs of the determinism case and what they share. */
typedef struct determinism_runs {
	array_gen_machine_t	stepped;	/* drained after every bundle */
	array_gen_machine_t	queued;		/* drained once a petit cycle */
	const kind_counts_t	*kind;
	uint32_t		sections;
	uint32_t		chips;
	uint32_t		delivering;	/* chips seen presenting deliver-p */
	uint32_t		llsrs;		/* llsrs issued to each run */
	/*
	 * Chips seen reading a buffer word other than 0, in the llsrs
	 * before any word comes back and in those in which each word comes
	 * back the first time (run_petit_cycle()).
	 */
	uint32_t		early_reads;
	uint32_t		first_return_reads;
} determinism_runs_t;

/*
 * The llsr of a cycle on both runs: each bundle run and drained on the
 * stepped machine, and queued on the other.
 */
static bool
issue_llsr_to_both(test_context_t *context, determinism_runs_t *runs,
    uint32_t cycle)
{
	buffer_slot_t buffer = send_buffer_slot(runs->llsrs);
	cm2_bundle_t llsr[SEND_LLSR_MAX_BUNDLES];
	uint32_t bundles = send_llsr_bundles(runs->sections, cycle, buffer,
	    llsr);
	cm2_array_issued_t issued;
	cm2_error_t error;

	runs->llsrs++;

	for (uint32_t i = 0; i < bundles; i++) {
		if (!bundle_runs(context, &runs->stepped, &llsr[i],
		    "the stepped run"))
			return (false);
		if (!TEST_REQUIRE_STATUS(context, cm2_array_issue(
		    runs->queued.array, &llsr[i], &issued, &error), CM2_OK,
		    &error))
			return (false);
	}
	return (true);
}

/* The stepped run's chips whose last ROUTE read a buffer word other than 0. */
static uint32_t
chips_reading_output(determinism_runs_t *runs)
{
	uint32_t reading = 0;

	for (uint32_t chip = 0; chip < runs->chips; chip++) {
		if (router_chip(&runs->stepped, chip)->live.rbp != 0)
			reading++;
	}
	return (reading);
}

/*
 * One petit cycle on both runs, counting the stepped run's chips that
 * read a buffer word other than 0 after each of the first two loops of
 * SEND_BUFFER_WORDS llsrs, and after each latch deliver those that
 * present a set deliver-p. The buffer words start at 0 and only the
 * ROUTEs write them, so a word other than 0 is router output that an
 * earlier ROUTE wrote, and none can come back within the first loop.
 */
static bool
run_petit_cycle(test_context_t *context, determinism_runs_t *runs)
{
	for (uint32_t cycle = 0; cycle < DETERMINISM_CYCLES; cycle++) {
		uint32_t llsr = runs->llsrs;

		if (!issue_llsr_to_both(context, runs, cycle))
			return (false);
		if (llsr < SEND_BUFFER_WORDS)
			runs->early_reads += chips_reading_output(runs);
		else if (llsr < 2 * SEND_BUFFER_WORDS)
			runs->first_return_reads += chips_reading_output(runs);
		if (schedule_snarf(cycle) != ROUTE_SNARF_LATCH_DELIVER)
			continue;
		for (uint32_t chip = 0; chip < runs->chips; chip++) {
			if (router_chip(&runs->stepped, chip)->live.deliver_p !=
			    0)
				runs->delivering++;
		}
	}
	return (true);
}

/*
 * The queued run drained, and both runs compared: their routers chip by
 * chip, then everything else. False when the drain fails or the runs
 * differ, each with a check failed.
 */
static bool
runs_agree(test_context_t *context, determinism_runs_t *runs, int petit)
{
	array_gen_rows_t no_rows = { .count = 0 };
	cm2_array_view_t view;
	cm2_error_t error;
	uint32_t chip;
	char what[256];

	if (!TEST_REQUIRE_STATUS(context, cm2_array_observe(runs->queued.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error))
		return (false);
	if (!TEST_REQUIRE(context, !routers_differ(&runs->stepped,
	    &runs->queued, runs->chips, &chip), "%s petit cycle %d: router "
	    "chip %u differs between the runs", runs->kind->name, petit,
	    chip))
		return (false);
	return (TEST_REQUIRE(context, !array_gen_differ(&runs->stepped,
	    &runs->queued, true, &no_rows, what, sizeof(what)), "%s petit "
	    "cycle %d: the runs differ: %s", runs->kind->name, petit, what));
}

/*
 * Two runs of one send of two petit cycles on a machine of 2,048
 * processors in two sections of one group: the first drains after every
 * bundle, the second queues a whole petit cycle before it drains. At the
 * end of every petit cycle the two routers must be identical on every
 * chip, and the machines identical in everything else. The send must
 * deliver: after some latch deliver some router presents a set
 * deliver-p; and its buffers must carry messages over SEND_BUFFER_WORDS
 * llsrs: no ROUTE may read router output back within the first loop of
 * the buffer words, and some ROUTE must in the second.
 */
static void
test_determinism(test_context_t *context)
{
	enum { PETIT_CYCLES = 2 };

	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		array_gen_shape_t shape = {
			.processors = 2048, .memory_bits = SEND_MEMORY_BITS,
			.sections = 2, .first_chip = 0,
			.chip_kind = kinds[k].kind,
		};
		determinism_runs_t runs = {
			.kind = &kinds[k], .sections = shape.sections,
			.chips = shape.processors / 16,
		};
		bool agreed = true;

		if (!open_send_machine(context, &runs.stepped, &kinds[k],
		    &shape, 41))
			return;
		if (!open_send_machine(context, &runs.queued, &kinds[k],
		    &shape, 41)) {
			array_gen_machine_destroy(&runs.stepped);
			return;
		}
		for (int p = 0; agreed && p < PETIT_CYCLES; p++) {
			agreed = run_petit_cycle(context, &runs);
			if (agreed)
				agreed = runs_agree(context, &runs, p);
		}
		if (agreed) {
			TEST_CHECK(context, runs.delivering > 0, "%s: no router "
			    "delivered after a latch deliver", kinds[k].name);
			TEST_CHECK(context, runs.early_reads == 0, "%s: %u "
			    "chips read router output back within the first "
			    "%u llsrs", kinds[k].name, runs.early_reads,
			    SEND_BUFFER_WORDS);
			TEST_CHECK(context, runs.first_return_reads > 0, "%s: "
			    "no ROUTE read router output back when its word "
			    "first came back", kinds[k].name);
		}
		array_gen_machine_destroy(&runs.stepped);
		array_gen_machine_destroy(&runs.queued);
	}
}

/* One case of a checking unit: its second latch, its bits and the mask. */
typedef struct check_case {
	uint8_t		second;
	uint8_t		bits;		/* the unit's bits in the ROUTE */
	uint8_t		present;	/* fwd_msgp, or bwd_msgp backward */
	bool		fails;
} check_case_t;

/*
 * A checking unit raises the message-parity error, code 0, where its
 * second latch is 1 in a row whose message-present bit is set, and its
 * bits in the checking ROUTE do not enter the check (inference
 * router-parity; research survey 49, finding 6). Forward under command 5
 * the output-end unit checks, its bits the view's heart-out, its mask
 * fwd_msgp; backward under command 6 the input-end unit checks, its bits
 * those leaving column 0, its mask bwd_msgp. The second case is the 1991
 * send's state at the check of cycle 24 from its second petit cycle on
 * (research survey 48, finding 6): heart-out holds 1, the next messages'
 * send flag, where the second latch holds 0, the right parity; a check
 * that XORed the ROUTE's bits into the second latch would raise the
 * error there and pass the third case.
 */
static void
test_parity_reads_second_latch(test_context_t *context)
{
	static const check_case_t cases[] = {
		{ 0x01, 0x00, 0x01, true },
		{ 0x00, 0x01, 0x01, false },
		{ 0x01, 0x01, 0x01, true },
		{ 0x02, 0x02, 0x01, false },
		{ 0x00, 0x00, 0x01, false },
	};

	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		const kind_counts_t *n = &kinds[k];

		for (size_t c = 0; c < CM2_NITEMS(cases); c++) {
			for (int backward = 0; backward < 2; backward++) {
				const check_case_t *cc = &cases[c];
				array_gen_machine_t machine;
				router_chip_t *chip;
				uint32_t error;

				if (!open_routing(context, &machine, n, 2))
					return;
				chip = router_chip(&machine, 0);
				chip->live.backward = backward != 0;
				if (backward) {
					chip->deferred.parity_cmd = 6;
					chip->deferred.parity_in_2 = cc->second;
					chip->live.cell_s[0] = cc->bits;
					chip->live.bwd_msgp = cc->present;
				} else {
					chip->deferred.parity_cmd = 5;
					chip->deferred.parity_out_2 =
					    cc->second;
					set_heart_out(chip, cc->bits);
					chip->live.fwd_msgp = cc->present;
				}
				restore_item(&machine, CM2_ARRAY_ITEM_CHIP,
				    CM2_ARRAY_CHIP_ERROR_ENABLE, 0, 1);
				if (route_runs(context, &machine, route_instr(
				    backward ? 0 : IDLE_CYCLE, CHECK_EITHER, 0),
				    n->name)) {
					error = (uint32_t)read_item(&machine,
					    CM2_ARRAY_ITEM_CHIP,
					    CM2_ARRAY_CHIP_PENDING_CODES, 0) &
					    1;
					TEST_CHECK(context, error ==
					    (cc->fails ? 1U : 0U), "%s %s case "
					    "%zu: error code 0 %u, expected %d",
					    n->name, backward ? "backward" :
					    "forward", c, error,
					    (int)cc->fails);
				}
				array_gen_machine_destroy(&machine);
			}
		}
	}
}

/*
 * A message's parity bit reaches the forward check through the
 * output-end unit's first latch, a LOADA and its second latch
 * (msg-parity-tester.lisp, the pump of a ROUTE and a LOADA before each
 * check). On a Beta, row 0 holds a message of one data bit, 1, and
 * then its parity bit; each llsr is a LOADA, a STORE whose CUBE field is
 * the parity command, and a ROUTE. The data bit enters the first latch in
 * the ROUTE after the LOADA that latched it into heart-out, the parity
 * bit in the next, and the LOADA after that copies the sum into the
 * second latch, which the ROUTE under command 5 checks. The bit after the
 * parity, 1, is in heart-out at the check, as the send flag of the next
 * messages is in the 1991 send's. A parity bit of 1 makes the sum 0 and
 * raises nothing; a parity bit of 0 raises the error.
 */
static void
test_parity_through_latches(test_context_t *context)
{
	enum { LLSRS = 3 };
	static const uint8_t commands[LLSRS] = { 0, 0, 5 };

	for (uint8_t parity = 0; parity < 2; parity++) {
		/* Row 0's bits leaving the heart: data, parity, send flag. */
		const uint8_t leaving[LLSRS] = { 1, parity, 1 };
		array_gen_machine_t machine;
		router_chip_t *chip;
		bool ran = true;
		uint32_t error;

		if (!open_routing(context, &machine, &kinds[0], 2))
			return;
		chip = router_chip(&machine, 0);
		chip->live.fwd_msgp = 0x01;
		restore_item(&machine, CM2_ARRAY_ITEM_CHIP,
		    CM2_ARRAY_CHIP_ERROR_ENABLE, 0, 1);
		leave_heart(&machine, leaving[0]);
		for (size_t i = 0; i < LLSRS && ran; i++) {
			cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0);
			cm2_bundle_t store = bundle_of(ARRAY_OP_STORE,
			    instr_put(instr_put(0, INSTR_STORE_FLAGW, 7),
			    INSTR_STORE_CUBE, commands[i]));

			ran = bundle_runs(context, &machine, &loada, "LOADA");
			if (ran)
				ran = bundle_runs(context, &machine, &store,
				    "STORE");
			if (ran)
				ran = route_runs(context, &machine, route_instr(
				    IDLE_CYCLE, CHECK_EITHER, 0), "ROUTE");
			if (i + 1 < LLSRS)
				leave_heart(&machine, leaving[i + 1]);
		}
		if (ran) {
			error = (uint32_t)read_item(&machine,
			    CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_PENDING_CODES,
			    0) & 1;
			TEST_CHECK(context, error == (parity == 0 ? 1U : 0U),
			    "parity bit %u: error code 0 %u, expected %u",
			    parity, error, parity == 0 ? 1U : 0U);
		}
		array_gen_machine_destroy(&machine);
	}
}

/* The latches and bits one parity case feeds a forward ROUTE. */
typedef struct parity_case {
	uint8_t		parity_in_2;
	uint8_t		parity_out_2;
	uint8_t		inputs;		/* the rows' inputs, from RBI */
	uint8_t		heart_out;
	uint8_t		fwd_msgp;
} parity_case_t;

/*
 * Every parity command in a forward ROUTE on each kind (design-router.md
 * 6.13; inference router-parity), against the table there: each unit's
 * first latch takes its second XOR its bits, the input-end unit's bits
 * being the rows' inputs and the output-end unit's the view's heart-out,
 * but 1 and 7 clear the input-end unit and 2 the output-end unit; 3
 * feeds every row the input-end unit's second latch; 5 makes the
 * output-end unit check and 6 the input-end unit, raising error code 0
 * where the checking unit's second latch is 1 in a row with fwd_msgp
 * set; 7 latches the input-end unit's bits into bwd_msgp. A second latch
 * of 1 in rows without a message raises nothing, and the unit's bits in
 * the checking ROUTE do not enter the check. A Boxer ROUTE that checks
 * records router-parity-boxer.
 */
static void
test_parity_forward(test_context_t *context)
{
	static const parity_case_t cases[] = {
		/* both second latches are 1 in rows with messages */
		{ 0x13, 0x0a, 0x06, 0x0c, 0x0f },
		/* only in rows without a message, the bits all 1 */
		{ 0x10, 0x10, 0x1f, 0x1f, 0x0f },
		/* at the input end alone */
		{ 0x11, 0x10, 0x01, 0x00, 0x0f },
		/* at the output end alone */
		{ 0x10, 0x12, 0x00, 0x02, 0x0f },
	};

	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		const kind_counts_t *n = &kinds[k];

		for (size_t c = 0; c < CM2_NITEMS(cases); c++) {
			for (uint32_t command = 0; command < 8; command++) {
				const parity_case_t *pc = &cases[c];
				array_gen_machine_t machine;
				router_chip_t *chip;
				uint8_t in_next, out_next;
				uint32_t s0, error;
				bool checks, fails;

				if (!open_routing(context, &machine, n, 2))
					return;
				chip = router_chip(&machine, 0);
				chip->deferred.parity_cmd = (uint8_t)command;
				chip->deferred.parity_in_2 = pc->parity_in_2;
				chip->deferred.parity_out_2 = pc->parity_out_2;
				chip->deferred.rbi = pc->inputs;
				chip->live.bwd_msgp = 0x11;
				set_heart_out(chip, pc->heart_out);
				chip->live.fwd_msgp = pc->fwd_msgp;
				restore_item(&machine, CM2_ARRAY_ITEM_CHIP,
				    CM2_ARRAY_CHIP_ERROR_ENABLE, 0, 1);
				if (!route_runs(context, &machine, route_instr(
				    IDLE_CYCLE, CHECK_EITHER, 0), n->name)) {
					array_gen_machine_destroy(&machine);
					return;
				}
				in_next = command == 1 || command == 7 ? 0 :
				    pc->parity_in_2 ^ pc->inputs;
				out_next = command == 2 ? 0 :
				    pc->parity_out_2 ^ pc->heart_out;
				s0 = command == 3 ? pc->parity_in_2 :
				    pc->inputs;
				checks = command == 5 || command == 6;
				fails = (command == 5 && (pc->parity_out_2 &
				    pc->fwd_msgp) != 0) || (command == 6 &&
				    (pc->parity_in_2 & pc->fwd_msgp) != 0);
				error = (uint32_t)read_item(&machine,
				    CM2_ARRAY_ITEM_CHIP,
				    CM2_ARRAY_CHIP_PENDING_CODES, 0) & 1;
				TEST_CHECK(context, chip->live.parity_in ==
				    in_next && chip->live.parity_out ==
				    out_next && chip->live.cell_s[0] == s0 &&
				    chip->live.bwd_msgp == (command == 7 ?
				    pc->inputs : 0x11), "%s case %zu command "
				    "%u: parity 0x%02x 0x%02x S(0) 0x%02x "
				    "bwd_msgp 0x%02x, expected 0x%02x 0x%02x "
				    "0x%02x", n->name, c, command,
				    chip->live.parity_in, chip->live.parity_out,
				    chip->live.cell_s[0], chip->live.bwd_msgp,
				    in_next, out_next, s0);
				TEST_CHECK(context, error == (fails ? 1U : 0U),
				    "%s case %zu command %u: error code 0 %u",
				    n->name, c, command, error);
				TEST_CHECK(context, recorded(&machine,
				    CM2_INFERENCE_ROUTER_PARITY_BOXER) ==
				    (checks && n->kind == CM2_CHIP_BOXER),
				    "%s command %u: router-parity-boxer %d",
				    n->name, command, (int)recorded(&machine,
				    CM2_INFERENCE_ROUTER_PARITY_BOXER));
				array_gen_machine_destroy(&machine);
			}
		}
	}
}

/*
 * One backward ROUTE's fields, the cycle field of the ROUTE before it,
 * and whether it runs.
 */
typedef struct backward_case {
	uint8_t		last_cycle;
	uint32_t	cycle;
	uint32_t	check;
	uint32_t	snarf;
	bool		runs;
	const char	*what;
} backward_case_t;

/* The backward limits' cases, which run and which stop. */
static const backward_case_t backward_cases[] = {
	{ 0, 0, CHECK_EITHER, 0, true, "the 1991 ROUTE" },
	{ 0, 0, CHECK_EITHER, 5, true, "the 1991 match" },
	{ 1, 0, CHECK_EITHER, 0, true, "after cycle 1" },
	{ 36, 0, CHECK_EITHER, 0, true, "after cycle 36" },
	{ 63, 0, CHECK_EITHER, 0, true, "after cycle 63" },
	{ 0, 24, CHECK_EITHER, 0, true, "cycle 24" },
	{ 0, 25, CHECK_EITHER, 0, true, "cycle 25" },
	{ 2, 0, CHECK_EITHER, 0, true, "after column 0 would hold" },
	{ 13, 0, CHECK_EITHER, 0, true, "after column 0 would release" },
	{ 29, 0, CHECK_EITHER, 5, true, "after the done-check" },
	{ 34, 0, CHECK_EITHER, 0, true, "after column 11 would hold" },
	{ 35, 0, CHECK_EITHER, 0, true, "after column 11 would release" },
	{ 0, 1, CHECK_EITHER, 0, false, "column 0 deciding" },
	{ 0, 23, CHECK_EITHER, 0, false, "column 11 deciding" },
	{ 0, 61, CHECK_EITHER, 0, false, "every column deciding" },
	{ 0, 0, 0, 0, false, "check neither" },
	{ 0, 0, 1, 0, false, "check for 0" },
	{ 0, 0, 2, 0, false, "check for 1" },
	{ 0, 0, CHECK_EITHER, 1, false, "latch empty-p" },
	{ 0, 0, CHECK_EITHER, 2, false, "reset the zero detectors" },
	{ 0, 0, CHECK_EITHER, 3, false, "latch message-present" },
	{ 0, 0, CHECK_EITHER, 4, false, "snarf 4" },
	{ 0, 0, CHECK_EITHER, 6, false, "latch cell address" },
	{ 0, 0, CHECK_EITHER, 7, false, "latch deliver" },
};

/*
 * The backward limits (design-router.md 5.6, 6.9) on two backward
 * Betas: a backward ROUTE runs only with no decision cycle, check
 * either and snarf 0 or 5, and otherwise stops as part-unmodeled on the
 * first chip, leaving the router as it was. The cycle field of the ROUTE
 * before sets no limit: a backward ROUTE shifts every column even where
 * a forward one would hold (column 0 from 2, column 11 up to 34) or
 * release (column 0 at 13, column 11 at 35). Cycle 25 decides nothing,
 * since there is no column 12. A ROUTE that runs takes E into its exit
 * bits and, under match, sets matched.
 */
static void
test_backward_limits(test_context_t *context)
{
	for (size_t c = 0; c < CM2_NITEMS(backward_cases); c++) {
		const backward_case_t *bc = &backward_cases[c];
		cm2_bundle_t route = bundle_of(ARRAY_OP_ROUTE,
		    route_instr(bc->cycle, bc->check, bc->snarf));
		array_gen_machine_t machine;
		cm2_array_stop_info_t stop;
		router_chip_t before[2];

		if (!open_routing(context, &machine, &kinds[0], 2))
			return;
		for (uint32_t chip = 0; chip < 2; chip++) {
			router_chip_t *router = router_chip(&machine, chip);

			router->live.backward = true;
			router->live.last_cycle = bc->last_cycle;
			router->live.bwd_entry = 0x0b;
			before[chip] = *router;
		}
		(void)issue(context, &machine, &route);
		stop = stop_of(&machine);
		if (bc->runs) {
			const router_live_t *live =
			    &router_chip(&machine, 0)->live;

			TEST_CHECK(context, strcmp(stop.reason, "none") == 0 &&
			    live->last_cycle == bc->cycle &&
			    live->exit[0] == 0x0b &&
			    live->matched == (bc->snarf == 5) &&
			    recorded(&machine,
			    CM2_INFERENCE_ROUTER_HEART_BACKWARD), "%s: stop "
			    "%s, last cycle %u, exit bits 0x%02x, matched %d",
			    bc->what, stop.reason, live->last_cycle,
			    live->exit[0], (int)live->matched);
		} else {
			TEST_CHECK(context, strcmp(stop.reason,
			    "part-unmodeled") == 0 && stop.action != NULL &&
			    strcmp(stop.action, "route outside the model") ==
			    0 && stop.chip == 0, "%s: the ROUTE stopped with "
			    "%s on chip %u", bc->what, stop.reason, stop.chip);
			for (uint32_t chip = 0; chip < 2; chip++)
				TEST_CHECK(context, bcmp(&before[chip],
				    router_chip(&machine, chip),
				    sizeof(before[chip])) == 0, "%s: the "
				    "stopped ROUTE changed chip %u's router",
				    bc->what, chip);
		}
		array_gen_machine_destroy(&machine);
	}
}

/*
 * Give each of a machine's first chips an ejector that any ROUTE it ran
 * would change: distinct nonzero stages, output and deliver-p, within
 * a Beta's four combining rows. A shift loads stage 0 from the output
 * and stage 1 from stage 0, which differ from the values they replace.
 */
static void
seed_ejectors(array_gen_machine_t *machine, uint32_t chips)
{
	for (uint32_t chip = 0; chip < chips; chip++) {
		router_live_t *live = &router_chip(machine, chip)->live;

		for (uint32_t s = 0; s < ROUTER_EJECT_STAGES; s++)
			live->eject_stage[s] = (uint8_t)(1 + s +
			    ROUTER_EJECT_STAGES * chip);
		live->output = (uint8_t)(0x09 + chip);
		live->deliver_p = (uint8_t)(0x0b + 2 * chip);
	}
}

/*
 * A ROUTE that a later chip refuses changes no chip's router, though
 * the chips before it would run: a stopped step commits the router's
 * action on no chip. On two Betas with seeded ejectors and a LOADA and
 * a STORE pending, chip 0 is forward and chip 1 backward, so each ROUTE
 * outside the backward limits runs on chip 0, which shifts its stages
 * in the next state, and stops on chip 1. Snarf code 4, which no chip
 * runs, forward or backward, stops on chip 0; under the defined parity
 * command the STORE leaves, it is the only refusal a forward chip makes.
 * Every ROUTE stops as part-unmodeled and leaves every byte of the
 * router's state, and the pending field, as they were.
 */
static void
test_refused_route_keeps_router(test_context_t *context)
{
	/* The STORE's CUBE field: the parity command clear-parity-bwd. */
	enum { STORE_CUBE = 2 };
	/* The pending field after the LOADA and the STORE below. */
	const uint8_t loada_store_pending = CM2_ARRAY_ROUTER_PENDING_LOADA |
	    CM2_ARRAY_ROUTER_PENDING_STORE |
	    STORE_CUBE << CM2_ARRAY_ROUTER_PENDING_CUBE_SHIFT;
	cm2_bundle_t loada = bundle_of(ARRAY_OP_LOADA, 0);
	cm2_bundle_t store = bundle_of(ARRAY_OP_STORE,
	    instr_put(0, INSTR_STORE_CUBE, STORE_CUBE));
	router_state_t *before = malloc(sizeof(*before));

	if (!TEST_REQUIRE(context, before != NULL, "out of memory"))
		return;
	for (size_t c = 0; c < CM2_NITEMS(backward_cases); c++) {
		const backward_case_t *bc = &backward_cases[c];
		cm2_bundle_t route = bundle_of(ARRAY_OP_ROUTE,
		    route_instr(bc->cycle, bc->check, bc->snarf));
		uint32_t refusing_chip =
		    bc->snarf == ROUTE_SNARF_RESERVED ? 0 : 1;
		array_gen_machine_t machine;
		cm2_array_stop_info_t stop;

		if (bc->runs)
			continue;
		if (!open_routing(context, &machine, &kinds[0], 2))
			break;
		seed_ejectors(&machine, 2);
		router_chip(&machine, 1)->live.backward = true;
		(void)issue(context, &machine, &loada);
		(void)issue(context, &machine, &store);
		TEST_CHECK(context, pending(context, &machine, 0) ==
		    loada_store_pending, "%s: pending 0x%02x before the "
		    "ROUTE, expected 0x%02x", bc->what,
		    pending(context, &machine, 0), loada_store_pending);
		bcopy(router_current(machine.net.router), before,
		    sizeof(*before));

		(void)issue(context, &machine, &route);
		stop = stop_of(&machine);
		TEST_CHECK(context, strcmp(stop.reason, "part-unmodeled") ==
		    0 && stop.chip == refusing_chip, "%s: the ROUTE stopped "
		    "with %s on chip %u, expected part-unmodeled on chip %u",
		    bc->what, stop.reason, stop.chip, refusing_chip);
		TEST_CHECK(context, bcmp(before,
		    router_current(machine.net.router), sizeof(*before)) == 0,
		    "%s: the stopped ROUTE changed the router", bc->what);
		TEST_CHECK(context, pending(context, &machine, 0) ==
		    loada_store_pending, "%s: pending 0x%02x after the "
		    "stopped ROUTE, expected 0x%02x", bc->what,
		    pending(context, &machine, 0), loada_store_pending);
		array_gen_machine_destroy(&machine);
	}
	free(before);
}

/*
 * A 1991 get turns the router backward after the forward done-check,
 * whose llsr routes at cycle 29 (generate-delivery-phase-3 in
 * router-uc.lisp, generate-sprint-delivery-phase-3 in sprint-router.lisp)
 * and is the last ROUTE before BWD-INIT's RUG writes; so the first
 * BWD-ROUTE finds columns 9 to 11 holding and column 8 releasing from
 * the last cycle, which a backward ROUTE ignores (design-router.md 6.9,
 * inference router-heart-backward). On two Betas, every S and H latch
 * and E seeded with distinct nonzero bits and column 3 valving row 4: a
 * forward ROUTE at cycle 29, register 23 written with the backward bit,
 * and BWD-ROUTE with match and cube-in 0x0808, which must run. Every
 * column then shifts: S(d) takes S(d + 1) as the forward ROUTE left it,
 * S(11) takes E, but column 3's valved row 4 takes its H bit; H(3) takes
 * cube-in bit 3 in that row and every other H clears. The seeds make
 * each column differ from the next, so a held column would keep a
 * different value.
 */
static void
test_get_after_done_check(test_context_t *context)
{
	static const uint16_t backward_mode[2] = { 0x0878 | 4, 0x0878 | 4 };
	array_gen_machine_t machine;
	router_chip_t *chip;
	uint8_t s_before[12], h3_before, e_before;
	bool distinct = true;

	if (!open_routing(context, &machine, &kinds[0], 2))
		return;
	chip = router_chip(&machine, 0);
	for (uint32_t d = 0; d < 12; d++) {
		chip->live.cell_s[d] = (uint8_t)(1 + (d * 7) % 31);
		chip->live.cell_h[d] = (uint8_t)(31 - d);
	}
	chip->live.bwd_entry = 0x0a;
	chip->live.dimension[3] = 0x2ff;	/* row 4 valves */
	set_plane(&machine, CM2_ARRAY_PLANE_CUBE_IN, 0, 0x0808);
	if (!route_runs(context, &machine, route_instr(29, CHECK_EITHER, 0),
	    "the done-check"))
		goto out;
	if (!register_write(context, &machine, 23, backward_mode, 2) ||
	    !TEST_REQUIRE(context, chip->live.backward,
	    "register 23 did not turn the router backward"))
		goto out;
	bcopy(chip->live.cell_s, s_before, sizeof(s_before));
	h3_before = chip->live.cell_h[3];
	e_before = chip->live.bwd_entry;
	for (uint32_t d = 0; d < 12; d++) {
		uint8_t next = d + 1 < 12 ? s_before[d + 1] : e_before;

		if (s_before[d] == next)
			distinct = false;
	}
	if (!TEST_REQUIRE(context, distinct, "the seeds leave two adjacent "
	    "columns equal, so a held column would pass unseen"))
		goto out;
	set_plane(&machine, CM2_ARRAY_PLANE_CUBE_IN, 0, 0x0808);
	if (!route_runs(context, &machine, route_instr(0, CHECK_EITHER, 5),
	    "BWD-ROUTE after the done-check"))
		goto out;
	for (uint32_t d = 0; d < 12; d++) {
		uint8_t want_s = d + 1 < 12 ? s_before[d + 1] : e_before;
		uint8_t want_h = d == 3 ? 0x10 : 0;

		if (d == 3)
			want_s = (uint8_t)((want_s & ~0x10) |
			    (h3_before & 0x10));

		TEST_CHECK(context, chip->live.cell_s[d] == want_s &&
		    chip->live.cell_h[d] == want_h, "column %u: S 0x%02x H "
		    "0x%02x, expected S 0x%02x H 0x%02x", d,
		    chip->live.cell_s[d], chip->live.cell_h[d], want_s, want_h);
	}
	TEST_CHECK(context, chip->live.matched &&
	    recorded(&machine, CM2_INFERENCE_ROUTER_HEART_BACKWARD),
	    "BWD-ROUTE: matched %d, router-heart-backward %d",
	    (int)chip->live.matched, (int)recorded(&machine,
	    CM2_INFERENCE_ROUTER_HEART_BACKWARD));
out:
	array_gen_machine_destroy(&machine);
}

/*
 * A reply crossing the backward heart of a Beta with no column
 * switching (design-router.md 6.9): the rows' buffer bits enter E in one
 * ROUTE, S(11) in the next and S(0) eleven ROUTEs after that. The router
 * output is the bits leaving column 0 in a ROUTE, the ones S(0) takes, so
 * it presents them in that 12th ROUTE after the one they entered in, and
 * the route bus, which shows S(0), from the LOADA after it; the 1991
 * microcode expects nothing delivered for 13 llsrs (backward.lisp,
 * DO-PETIT-CYCLE). Each ROUTE's exit bits are E as it stood.
 */
static void
test_backward_crossing(test_context_t *context)
{
	static const uint8_t reply[] = { 0x1f, 0x05, 0x0a, 0x13, 0x00, 0x1c };
	array_gen_machine_t machine;
	router_chip_t *chip;

	if (!open_routing(context, &machine, &kinds[0], 2))
		return;
	chip = router_chip(&machine, 0);
	chip->live.backward = true;
	for (uint32_t t = 0; t < 24; t++) {
		uint8_t entering = t < CM2_NITEMS(reply) ? reply[t] : 0;
		uint8_t exit_bits = t >= 1 && t - 1 < CM2_NITEMS(reply) ?
		    reply[t - 1] : 0;
		uint8_t at_s0 = t >= 12 && t - 12 < CM2_NITEMS(reply) ?
		    reply[t - 12] : 0;
		uint8_t output = at_s0;
		char what[32];

		chip->deferred.rbi = entering;
		(void)snprintf(what, sizeof(what), "ROUTE %u", t);
		if (!route_runs(context, &machine, route_instr(0,
		    CHECK_EITHER, 0), what))
			break;
		TEST_CHECK(context, chip->live.bwd_entry == entering &&
		    chip->live.exit[0] == exit_bits &&
		    chip->live.cell_s[0] == at_s0 &&
		    chip->live.output == output, "ROUTE %u: E 0x%02x exit "
		    "0x%02x S(0) 0x%02x output 0x%02x, expected 0x%02x 0x%02x "
		    "0x%02x 0x%02x", t, chip->live.bwd_entry,
		    chip->live.exit[0], chip->live.cell_s[0],
		    chip->live.output, entering, exit_bits, at_s0, output);
	}
	array_gen_machine_destroy(&machine);
}

/*
 * One backward ROUTE through switched columns of a Beta, bottom row 4
 * (design-router.md 6.9):
 *
 * - column 3 valves row 4, which takes H(3, 4), 1, while the other rows
 *   keep S(4)'s bits 0x0f, so S(3) becomes 0x1f; H(3) takes cube-in bit
 *   3 in row 4, and every other H, with no valved row, 0;
 * - columns 5 and 9 merge row 1, so row 2 takes the stream's row 1 in
 *   place of its own bit and row 1 takes 0: S(6) 0x02 becomes S(5) 0x04,
 *   and S(10) 0x0c becomes S(9) 0x08;
 * - column 11 merges its bottom row, which takes 0 in place of E 0x1b's
 *   1, so S(11) becomes 0x0b; the exit bits are E with the bottom row
 *   taking cube-in bit 11, 0, so 0x0b again;
 * - every other S takes the next column's, S(0) S(1)'s 0x01; E takes
 *   RBI; the router output is the bits leaving column 0, the 0x01 S(0)
 *   takes, not S(0)'s old 0x06; exit[1] takes the old exit[0].
 *
 * The dimension registers and the match boxes do not change.
 */
static void
test_backward_cells(test_context_t *context)
{
	static const uint8_t s_before[12] = {
		0x06, 0x01, 0x00, 0x00, 0x0f, 0x00, 0x02, 0x11,
		0x00, 0x00, 0x0c, 0x00,
	};
	static const uint8_t s_after[12] = {
		0x01, 0x00, 0x00, 0x1f, 0x00, 0x04, 0x11, 0x00,
		0x00, 0x08, 0x00, 0x0b,
	};
	array_gen_machine_t machine;
	router_chip_t *chip;
	uint16_t dimension[12];
	bool cells_ok = true;

	if (!open_routing(context, &machine, &kinds[0], 2))
		return;
	chip = router_chip(&machine, 0);
	chip->live.backward = true;
	chip->live.dimension[3] = 0x2ff;	/* row 4 valves */
	chip->live.dimension[5] = 0x3f7;	/* row 1 merges */
	chip->live.dimension[9] = 0x3f7;	/* row 1 merges */
	chip->live.dimension[11] = 0x1ff;	/* row 4 merges */
	bcopy(s_before, chip->live.cell_s, sizeof(s_before));
	chip->live.cell_h[3] = 0x10;
	chip->live.cell_h[7] = 0x04;		/* no valve: H(7) clears */
	chip->live.bwd_entry = 0x1b;
	chip->live.exit[0] = 0x05;
	chip->live.match_box = 0x2a;
	chip->deferred.rbi = 0x15;
	bcopy(chip->live.dimension, dimension, sizeof(dimension));
	set_plane(&machine, CM2_ARRAY_PLANE_CUBE_IN, 0, 0x0008);
	if (!route_runs(context, &machine, route_instr(0, CHECK_EITHER, 0),
	    "backward"))
		goto out;
	for (uint32_t d = 0; d < 12; d++) {
		uint8_t h = d == 3 ? 0x10 : 0;

		if (chip->live.cell_s[d] == s_after[d] &&
		    chip->live.cell_h[d] == h)
			continue;
		cells_ok = false;
		TEST_CHECK(context, false, "column %u: S 0x%02x H 0x%02x, "
		    "expected S 0x%02x H 0x%02x", d, chip->live.cell_s[d],
		    chip->live.cell_h[d], s_after[d], h);
	}
	TEST_CHECK(context, cells_ok && chip->live.bwd_entry == 0x15 &&
	    chip->live.exit[0] == 0x0b && chip->live.exit[1] == 0x05 &&
	    chip->live.output == 0x01 && chip->live.match_box == 0x2a &&
	    bcmp(dimension, chip->live.dimension, sizeof(dimension)) == 0,
	    "E 0x%02x exit 0x%02x 0x%02x output 0x%02x boxes 0x%04x",
	    chip->live.bwd_entry, chip->live.exit[0], chip->live.exit[1],
	    chip->live.output, chip->live.match_box);
out:
	array_gen_machine_destroy(&machine);
}

/*
 * The backward entry on a Beta (design-router.md 6.9), rows 0 to 2
 * holding messages the forward pass folded into row 0 (boxes (0, 1),
 * (0, 2) and (1, 2) set, matched set), row 3 a message of its own:
 *
 * - row 0 delivers, its cell address 9, and takes R[9], 1;
 * - rows 1 and 2 take their root's bit, row 1 although it delivers too,
 *   its cell address 4 with R[4] 0;
 * - row 3 delivers, its cell address 2, and takes R[2], 0, not its RBI
 *   bit 1;
 * - row 4 takes its RBI bit, 0.
 *
 * E becomes 0x07. With matched clear nothing folds: row 1 takes R[4],
 * row 2 its RBI bit, and E becomes 0x01.
 */
static void
test_backward_fan_out(test_context_t *context)
{
	const kind_counts_t *n = &kinds[0];

	for (int matched = 1; matched >= 0; matched--) {
		uint8_t want = matched ? 0x07 : 0x01;
		array_gen_machine_t machine;
		router_chip_t *chip;

		if (!open_routing(context, &machine, n, 2))
			return;
		chip = router_chip(&machine, 0);
		chip->live.backward = true;
		chip->live.matched = matched != 0;
		chip->live.fwd_msgp = 0x0f;
		chip->live.match_box = (uint16_t)(1U << box_bit(n, 0, 1) |
		    1U << box_bit(n, 0, 2) | 1U << box_bit(n, 1, 2));
		chip->live.deliver_p = 0x0b;
		chip->live.cell_address[0] = 9;
		chip->live.cell_address[1] = 4;
		chip->live.cell_address[3] = 2;
		chip->deferred.rbi = 0x08;
		set_plane(&machine, CM2_ARRAY_PLANE_R, 0, 1U << 9);
		if (route_runs(context, &machine, route_instr(0,
		    CHECK_EITHER, 0), "fan-out"))
			TEST_CHECK(context, chip->live.bwd_entry == want,
			    "matched %d: E 0x%02x, expected 0x%02x", matched,
			    chip->live.bwd_entry, want);
		array_gen_machine_destroy(&machine);
	}
}

/*
 * The fan-out from a root that does not deliver, on a Beta: rows 0 to
 * 2 folded into row 0 as in test_backward_fan_out, but only row 3
 * delivers (cell address 2, R[2] 0). Row 0 takes its RBI bit, 1, and
 * rows 1 and 2 take their root's bit whatever their own RBI bits, 0;
 * row 4 takes its RBI bit, 0. E becomes 0x07 (design-router.md 6.9).
 */
static void
test_backward_fan_out_from_buffer(test_context_t *context)
{
	const kind_counts_t *n = &kinds[0];
	array_gen_machine_t machine;
	router_chip_t *chip;

	if (!open_routing(context, &machine, n, 2))
		return;
	chip = router_chip(&machine, 0);
	chip->live.backward = true;
	chip->live.matched = true;
	chip->live.fwd_msgp = 0x0f;
	chip->live.match_box = (uint16_t)(1U << box_bit(n, 0, 1) |
	    1U << box_bit(n, 0, 2) | 1U << box_bit(n, 1, 2));
	chip->live.deliver_p = 0x08;
	chip->live.cell_address[3] = 2;
	chip->deferred.rbi = 0x01;
	set_plane(&machine, CM2_ARRAY_PLANE_R, 0, 1U << 9);
	if (route_runs(context, &machine, route_instr(0, CHECK_EITHER, 0),
	    "fan-out from the buffer"))
		TEST_CHECK(context, chip->live.bwd_entry == 0x07,
		    "E 0x%02x, expected 0x07", chip->live.bwd_entry);
	array_gen_machine_destroy(&machine);
}

/*
 * One llsr of a backward petit cycle as a schedule gives it: which reply
 * bit, if any, its first bundle loads into R; which bit, if any, its
 * LOADA receives from the route bus; its STORE's CUBE field, the parity
 * command from its ROUTE on; and the buffer word its ROUTE addresses,
 * with the ROUTE's odd bit, which names the half RBP reads (the half a
 * ROUTE with odd clear writes), and its snarf code.
 */
typedef struct backward_llsr {
	int8_t		fetch_bit;	/* reply bit R takes, or -1 */
	int8_t		receive_bit;	/* reply bit the LOADA receives, or -1 */
	uint8_t		parity;		/* the STORE's parity command */
	uint8_t		buffer_row;	/* the memory row the ROUTE addresses */
	bool		odd;
	uint8_t		snarf;
} backward_llsr_t;

/* The longest petit cycle a schedule below builds: 1991's for 13 bits. */
#define BACKWARD_LLSRS_MAX	28

/* Memory rows of the buffer test: replies, buffers, scratch words. */
#define REPLY_ROW		0	/* bit j of every reply in row j */
#define BUFFER_ROW		16	/* the router buffers from here */
#define TEMP_ROW		40	/* a buffer word no reply bit returns from */
#define SCRATCH_ROW		60	/* the LOADAs' and STOREs' word */

/* The STORE parity codes the tester's petit cycle issues. */
enum {
	PARITY_NOP = 0,
	PARITY_CLEAR_FWD = 1,
	PARITY_CLEAR_BWD = 2,
	PARITY_SELECT_BWD = 4,
	PARITY_ENABLE_ERROR_BWD = 6
};

/*
 * Whether a petit cycle of length + 15 llsrs fits the llsr array and its
 * buffer words, b to b + length + 1, lie below TEMP_ROW.
 */
static bool
schedule_fits(uint32_t length)
{
	return (length + 15 <= BACKWARD_LLSRS_MAX &&
	    BUFFER_ROW + length + 1 < TEMP_ROW);
}

/*
 * TMC's backward router tester's petit cycle for a reply of length bits,
 * fewer than 12 (backward-router-tester.lisp, SIMPLE-BACKWARD-PETIT-CYCLE),
 * with odd set through ROUTE 12 and clear after it:
 *
 *   ROUTE 0, after a STORE that clears the output-end parity unit, reads
 *   the first buffer word, b; the tester's comment has that word's bit
 *   line the buffer pipe up with the llsr pipe.
 *   ROUTEs 1 to length follow an llsr whose LOADB loads R with reply bit
 *   k - 1, and read b + k.
 *   ROUTEs length + 1 to 12 pump the heart and read a scratch word, the
 *   first after a STORE that selects the output-end unit's parity into
 *   the entry, ROUTE 12 after one that clears the input-end unit. R
 *   keeps the last reply bit; the tester's LOADB there reads no reply.
 *   ROUTE 13 reads b again; the comment has it bring the first reply bit
 *   to the router output for the next llsr.
 *   ROUTEs 14 to 13 + length follow an llsr whose LOADA receives reply
 *   bit k - 14, and read b + k - 13.
 *   A last ROUTE, after a STORE that makes the input-end unit check,
 *   reads the scratch word.
 *
 * A ROUTE with odd set reads the half that a ROUTE with odd clear
 * writes, so each buffer word written in one petit cycle is read in the
 * next. Word b + length would carry no reply bit, so it is TEMP_ROW here,
 * as is the pumping ROUTEs' word. The tester's ROUTE 0 and last ROUTE
 * follow a STORE alone, and the llsr here adds a LOADA, which changes
 * nothing they compute: the clear at ROUTE 0 discards the parity the
 * LOADA copies, and the last ROUTE's bits return to no processor.
 */
static size_t
tester_schedule(uint32_t length, backward_llsr_t *llsrs)
{
	const backward_llsr_t idle = { .fetch_bit = -1, .receive_bit = -1,
	    .parity = PARITY_NOP, .buffer_row = TEMP_ROW, .odd = true,
	    .snarf = ROUTE_SNARF_NONE };
	size_t count = 0;

	if (length >= 12 || !schedule_fits(length))
		return (0);
	llsrs[count] = idle;
	llsrs[count].parity = PARITY_CLEAR_BWD;
	llsrs[count].buffer_row = BUFFER_ROW;
	count++;
	for (uint32_t k = 1; k <= 12; k++) {
		llsrs[count] = idle;
		if (k <= length)
			llsrs[count].fetch_bit = (int8_t)(k - 1);
		if (k < length)
			llsrs[count].buffer_row = (uint8_t)(BUFFER_ROW + k);
		if (k == length + 1)
			llsrs[count].parity = PARITY_SELECT_BWD;
		else if (k == 12)
			llsrs[count].parity = PARITY_CLEAR_FWD;
		count++;
	}
	for (uint32_t k = 13; k <= 13 + length; k++) {
		llsrs[count] = idle;
		llsrs[count].odd = false;
		if (k >= 14)
			llsrs[count].receive_bit = (int8_t)(k - 14);
		if (k - 13 < length)
			llsrs[count].buffer_row = (uint8_t)(BUFFER_ROW + k - 13);
		count++;
	}
	llsrs[count] = idle;
	llsrs[count].parity = PARITY_ENABLE_ERROR_BWD;
	llsrs[count].odd = false;
	count++;
	return (count);
}

/*
 * The 1991 get's backward petit cycle for a reply of length bits, 13 or
 * more (backward.lisp, DO-PETIT-CYCLE and BWD-LLSR): llsrs 0 to
 * length + 14, the first ROUTE matching; llsrs 1 to length fetch reply
 * bit k - 1 into R (TA-TO-R-LATCH) and llsrs 14 to length + 13 receive
 * reply bit k - 14. Each llsr's LOADA decrements the buffer pointer, and
 * one that leaves it negative resets it to length + 1, the mod counter
 * BWD-INIT sets, and toggles the odd flip-flop; the ROUTE addresses the
 * buffers at the pointer. The pointer and the flip-flop carry from one
 * petit cycle to the next, so a word recurs every length + 2 llsrs with
 * odd toggled: a buffer bit written at llsr 13 + j is read at llsr j of
 * the next petit cycle, which is length + 15 llsrs long. The parity
 * commands are left at nop; the tester's schedule covers them.
 */
static size_t
microcode_schedule(uint32_t length, int32_t *pointer, bool *odd,
    backward_llsr_t *llsrs)
{
	size_t count = 0;

	if (!schedule_fits(length))
		return (0);
	for (uint32_t k = 0; k <= length + 14; k++) {
		*pointer -= 1;
		if (*pointer < 0) {
			*pointer = (int32_t)length + 1;
			*odd = !*odd;
		}
		llsrs[count++] = (backward_llsr_t){
		    .fetch_bit = k >= 1 && k <= length ? (int8_t)(k - 1) : -1,
		    .receive_bit = k >= 14 && k <= length + 13 ?
			(int8_t)(k - 14) : -1,
		    .parity = PARITY_NOP,
		    .buffer_row = (uint8_t)(BUFFER_ROW + *pointer),
		    .odd = *odd,
		    .snarf = k == 0 ? ROUTE_SNARF_MATCH : ROUTE_SNARF_NONE };
	}
	return (count);
}

/*
 * The machine a backward llsr runs on: its clocked sections, of chips
 * chips in all, and whether the llsr's bundles carry the 1991 llsr's
 * CUBE-CNTL codes, under which the even-parity chips send their wire
 * outputs in the llsr's first bundle and the odd ones in the STORE
 * (router-uc.lisp and backward.lisp, the llsr macros). received_chip is
 * the chip whose B the llsr's LOADA reports.
 */
typedef struct backward_machine {
	uint32_t	sections;
	uint32_t	chips;
	bool		latching;
	uint32_t	received_chip;
} backward_machine_t;

/* A bundle of one cycle in every section of the machine. */
static cm2_bundle_t
backward_bundle(const backward_machine_t *shape, uint8_t op, uint16_t instr,
    uint8_t cube_cntl, uint32_t maddr)
{
	cm2_bundle_t bundle;

	bzero(&bundle, sizeof(bundle));
	bundle.clocked = (uint8_t)((1U << shape->sections) - 1);
	cm2_bundle_set_one_group(&bundle);
	for (uint32_t s = 0; s < shape->sections; s++) {
		bundle.section[s].fields.cm_op = op;
		bundle.section[s].fields.instr = instr;
		bundle.section[s].fields.cube_cntl =
		    shape->latching ? cube_cntl : 0;
		bundle.section[s].fields.maddr = maddr;
		bundle.section[s].chip_select = (uint16_t)(s * shape->chips /
		    shape->sections);
	}
	return (bundle);
}

/*
 * Run one backward llsr: a LOADB of the reply row when the llsr fetches
 * (an llsr that does not leaves R as it was, as the 1991 pass does), a
 * LOADA with BSEL, which under WDS 19 loads B from the backward route
 * bus, a STORE to the sink with the llsr's parity command, and the
 * ROUTE, which writes the router output into the half of its buffer word
 * that odd does not read. The LOADB, with CUBE-CNTL 2, also stands in for
 * the bundle in which BWD-LLSR has the even chips send; it runs only in
 * the llsrs that fetch, which are the ones whose wire-11 bit a reply
 * needs. *received takes the received chip's B after the LOADA.
 */
static bool
backward_llsr(test_context_t *context, array_gen_machine_t *machine,
    const backward_machine_t *shape, const backward_llsr_t *step,
    uint16_t *received)
{
	uint32_t reply_row = (uint32_t)(REPLY_ROW +
	    (step->fetch_bit >= 0 ? step->fetch_bit : 0));
	cm2_bundle_t loadb = backward_bundle(shape, ARRAY_OP_LOADB, 0, 2,
	    reply_row);
	cm2_bundle_t loada = backward_bundle(shape, ARRAY_OP_LOADA,
	    instr_put(0, INSTR_LOADA_BSEL, 1), 1, SCRATCH_ROW);
	cm2_bundle_t store = backward_bundle(shape, ARRAY_OP_STORE,
	    instr_put(instr_put(0, INSTR_STORE_FLAGW, 7), INSTR_STORE_CUBE,
	    step->parity), 3, SCRATCH_ROW);
	cm2_bundle_t route = backward_bundle(shape, ARRAY_OP_ROUTE,
	    instr_put(route_instr(0, CHECK_EITHER, step->snarf),
	    INSTR_ROUTE_ODD, step->odd ? 1 : 0), 4, step->buffer_row);

	for (uint32_t s = 0; s < shape->sections; s++) {
		route.section[s].fields.we_cntl = 2;
		route.section[s].fields.odd = step->odd ? 1 : 0;
	}
	if (step->fetch_bit >= 0 &&
	    !bundle_runs(context, machine, &loadb, "the llsr's LOADB"))
		return (false);
	if (!bundle_runs(context, machine, &loada, "the llsr's LOADA"))
		return (false);
	*received = plane(machine, CM2_ARRAY_PLANE_B, shape->received_chip);
	if (!bundle_runs(context, machine, &store, "the llsr's STORE"))
		return (false);
	return (bundle_runs(context, machine, &route, "the llsr's ROUTE"));
}

/* The schedules the buffer test runs. */
typedef enum backward_schedule {
	SCHEDULE_TESTER,
	SCHEDULE_MICROCODE
} backward_schedule_t;

/*
 * A get's reply that waits in a router buffer between two backward petit
 * cycles reaches its processor intact, on the llsrs a reply fetched from
 * R reaches its own, under each schedule above on a Beta whose columns
 * switch nothing.
 *
 * The forward pass had two petit cycles. In the first, processors Q0 and
 * Q1 were granted rows 0 and 1; row 0's message reached processor P0 and
 * was delivered, row 1's waited in its buffer. In the second, row 1's
 * message reached processor P1. The backward pass replays them in
 * reverse: in the second petit cycle, row 1 delivers, its entry taking R
 * of P1, P1's reply V1, which crosses the heart and is written into row
 * 1's buffer; nothing requested, so nothing reaches a processor. In the
 * first, row 0 delivers V0 from R of P0, row 1 takes its buffer, and the
 * route bus gives Q0 row 0's reply and Q1 row 1's. The message-level
 * expectation: Q0 receives V0 and Q1 receives V1, bit j of each in the
 * llsr that receives bit j, and no other processor receives anything.
 * The replies' bit 0 is 1, so a reply one llsr late is caught at once.
 * The tester's run carries its parity commands, so the bit behind each
 * reply is its parity bit, which for V1 differs from V1's last bit: a
 * reading in which the entry takes the word its own ROUTE reads, with
 * the router output as S(0) before the ROUTE, loses that last bit to
 * the parity bit the checking ROUTE writes into the scratch word.
 */
static void
test_backward_reply_through_buffer(test_context_t *context)
{
	enum { P0 = 6, P1 = 11, Q0 = 2, Q1 = 9 };
	static const struct {
		backward_schedule_t	schedule;
		const char		*name;
		uint32_t		length;
		uint16_t		v0, v1;
	} runs[] = {
		{ SCHEDULE_TESTER, "the backward router tester", 5,
		    0x15, 0x0b },
		{ SCHEDULE_MICROCODE, "the 1991 get", 13, 0x1a5b, 0x0c37 },
	};
	const backward_machine_t shape = {
		.sections = 1, .chips = 2, .latching = false,
		.received_chip = 0,
	};
	const kind_counts_t *n = &kinds[0];

	for (size_t k = 0; k < CM2_NITEMS(runs); k++) {
		backward_llsr_t llsrs[BACKWARD_LLSRS_MAX];
		uint16_t got[2] = { 0, 0 };	/* Q0's and Q1's values */
		array_gen_machine_t machine;
		router_chip_t *chip;
		int32_t pointer = (int32_t)runs[k].length + 1;
		bool odd = false, ran = true;
		uint32_t stray = 0;

		if (!open_routing(context, &machine, n, 2))
			return;
		chip = router_chip(&machine, 0);
		chip->live.backward = true;
		restore_item(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS,
		    0, CUBE_ROUTER_WIRES);
		for (uint32_t j = 0; j < runs[k].length; j++)
			restore_word(&machine, 0, REPLY_ROW + j, (uint16_t)(
			    (runs[k].v0 >> j & 1) << P0 |
			    (runs[k].v1 >> j & 1) << P1));
		restore_word(&machine, 0, SCRATCH_ROW, 0);

		/* Petit cycle 1 first, then 0: deliver-p, request, empty-p. */
		for (int petit = 1; petit >= 0 && ran; petit--) {
			size_t count;

			chip->live.deliver_p = petit == 1 ? 0x02 : 0x01;
			chip->live.cell_address[0] = P0;
			chip->live.cell_address[1] = P1;
			chip->live.empty_p = (uint8_t)low(n->rows);
			set_plane(&machine, CM2_ARRAY_PLANE_FLAG6, 0,
			    petit == 1 ? 0 : (uint16_t)(1U << Q0 | 1U << Q1));
			count = runs[k].schedule == SCHEDULE_TESTER ?
			    tester_schedule(runs[k].length, llsrs) :
			    microcode_schedule(runs[k].length, &pointer, &odd,
			    llsrs);
			if (!TEST_REQUIRE(context, count != 0, "%s: a petit "
			    "cycle of %u bits does not fit the test",
			    runs[k].name, runs[k].length)) {
				ran = false;
				break;
			}
			for (size_t i = 0; i < count; i++) {
				uint16_t bus;
				int8_t bit = llsrs[i].receive_bit;

				if (!backward_llsr(context, &machine, &shape,
				    &llsrs[i], &bus)) {
					ran = false;
					break;
				}
				if (bit < 0)
					continue;
				got[0] = (uint16_t)(got[0] |
				    (bus >> Q0 & 1) << bit);
				got[1] = (uint16_t)(got[1] |
				    (bus >> Q1 & 1) << bit);
				stray |= bus & ~(1U << Q0 | 1U << Q1);
			}
		}
		if (ran)
			TEST_CHECK(context, got[0] == runs[k].v0 &&
			    got[1] == runs[k].v1 && stray == 0, "%s: Q0 "
			    "received 0x%04x and Q1, whose reply waited in a "
			    "buffer, 0x%04x, expected 0x%04x and 0x%04x; "
			    "other processors received 0x%04x", runs[k].name,
			    got[0], got[1], runs[k].v0, runs[k].v1, stray);
		array_gen_machine_destroy(&machine);
	}
}

/*
 * A backward column switched as the decision rule leaves it when row 0
 * is empty and row 1's message wants the dimension, on a Beta: column
 * 5's register 0x151, row 1 valving and every row merging. Backward
 * (design-router.md 6.9), with the stream y = S(6) = 0x0b and H(5) = 0:
 * row 0, merged with no merged row above it and no valve, takes 0 in
 * place of y(0), 1; row 1, valved although below a merged row, takes
 * H(5, 1), 0, in place of y(0); rows 2 to 4, each merged and below a
 * merged row, take y(1), y(2) and y(3), 1, 0 and 1. S(5) becomes 0x14.
 * H(5) takes cube-in bit 5, 1, in its valved row 1: 0x02.
 */
static void
test_backward_decided_column(test_context_t *context)
{
	const kind_counts_t *n = &kinds[0];
	array_gen_machine_t machine;
	router_chip_t *chip;

	if (!open_routing(context, &machine, n, 2))
		return;
	chip = router_chip(&machine, 0);
	chip->live.backward = true;
	chip->live.dimension[5] = 0x151;
	chip->live.cell_s[6] = 0x0b;
	set_plane(&machine, CM2_ARRAY_PLANE_CUBE_IN, 0, 1U << 5);
	if (route_runs(context, &machine, route_instr(0, CHECK_EITHER, 0),
	    "decided column"))
		TEST_CHECK(context, chip->live.cell_s[5] == 0x14 &&
		    chip->live.cell_h[5] == 0x02, "S(5) 0x%02x H(5) 0x%02x, "
		    "expected 0x14 0x02", chip->live.cell_s[5],
		    chip->live.cell_h[5]);
	array_gen_machine_destroy(&machine);
}

/*
 * One round trip through column 4 of kind n under the register the
 * decision rule gave, dimension, from a column whose present word is
 * present: each row alone and every row shifted forward and back. Counts
 * in failures every stream from which a row holding a message and not
 * valving does not return to its own row, reporting the first four.
 */
static void
round_trip(test_context_t *context, const kind_counts_t *n,
    uint16_t dimension, uint32_t present, uint32_t *failures)
{
	const uint32_t d = 4;
	router_counts_t counts = router_counts_of(n->kind);
	router_switches_t switches = router_switches(dimension, n->rows);
	uint32_t returning = present & ~switches.valves;

	for (uint32_t x_row = 0; x_row <= n->rows; x_row++) {
		uint32_t x = x_row < n->rows ? 1U << x_row : low(n->rows);
		uint32_t y = router_column_pass(&counts, d, 0, (uint8_t)x,
		    dimension, IDLE_CYCLE, 0);
		heart_cells_t cells;
		router_live_t live;

		bzero(&live, sizeof(live));
		for (uint32_t c = 0; c < 12; c++)
			live.dimension[c] = (uint16_t)low(2 * n->rows);
		live.dimension[d] = dimension;
		live.cell_s[d + 1] = (uint8_t)y;
		(void)router_heart_backward(&counts, &live, 0, &cells);
		if (((cells.s[d] ^ x) & returning) == 0)
			continue;
		if ((*failures)++ < 4)
			TEST_CHECK(context, false, "%s register 0x%03x: x "
			    "0x%02x forward 0x%02x back 0x%02x, rows 0x%02x "
			    "must return", n->name, dimension, x, y,
			    cells.s[d], returning);
	}
}

/*
 * The backward column undoes the forward one (design-router.md 6.8, 6.9):
 * for every column register the decision rule produces on each kind,
 * from every address and present word, desperation off, on the bottom
 * row and on every row, and the wire good and bad, a stream shifted
 * through a column and back returns every row that holds a message and
 * does not valve to its own row (round_trip()).
 */
static void
test_backward_round_trip(test_context_t *context)
{
	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		const kind_counts_t *n = &kinds[k];
		router_counts_t counts = router_counts_of(n->kind);
		uint32_t rows = low(n->rows);
		uint32_t desperate[3] = { 0, 1U << (n->rows - 1), rows };
		uint32_t failures = 0;

		for (uint32_t address = 0; address <= rows; address++) {
			for (uint32_t present = 0; present <= rows; present++) {
				for (uint32_t de = 0; de < 3; de++) {
					for (uint32_t bad = 0; bad < 2; bad++) {
						uint16_t dimension =
						    router_column_decision(
						    &counts, address, present,
						    desperate[de], bad != 0);

						round_trip(context, n,
						    dimension, present,
						    &failures);
					}
				}
			}
		}
		TEST_CHECK(context, failures == 0, "%s: %u round trips failed",
		    n->name, failures);
	}
}

/*
 * The worked example of design-router.md 6.9, TMC's backward switch
 * pattern 6 on a Boxer: the bottom row of columns 6 to 11 valves and
 * merges, rows 0 to 5 switch nothing, and every latch starts at 0. After
 * a ROUTE with cube-in 933 the wires read 448 (0x1c0), and after one
 * with cube-in 3226, 1,600, as the tester lists.
 */
static void
test_backward_wire_example(test_context_t *context)
{
	static const struct {
		uint16_t	cube_in;
		uint16_t	wires;
	} steps[] = {
		{ 933, 448 },
		{ 3226, 1600 },
	};
	array_gen_machine_t machine;
	router_chip_t *chip;

	if (!open_routing(context, &machine, &kinds[1], 2))
		return;
	chip = router_chip(&machine, 0);
	chip->live.backward = true;
	for (uint32_t d = 6; d < 12; d++)
		chip->live.dimension[d] = 0x0fff;
	for (size_t k = 0; k < CM2_NITEMS(steps); k++) {
		uint16_t wires;

		set_plane(&machine, CM2_ARRAY_PLANE_CUBE_IN, 0,
		    steps[k].cube_in);
		if (!route_runs(context, &machine, route_instr(0,
		    CHECK_EITHER, 0), "pattern 6"))
			break;
		wires = wire_outputs(context, &machine);
		TEST_CHECK(context, wires == steps[k].wires, "after cube-in "
		    "%u the wires read %u, expected %u", steps[k].cube_in,
		    wires, steps[k].wires);
	}
	array_gen_machine_destroy(&machine);
}

/* The latches and bits one parity case feeds a backward ROUTE. */
typedef struct backward_parity_case {
	uint8_t		parity_in_2;
	uint8_t		parity_out_2;
	uint8_t		entry;		/* the rows' entry, from RBI */
	uint8_t		leaving;	/* the bits leaving column 0 */
	uint8_t		bwd_msgp;
} backward_parity_case_t;

/*
 * Every parity command in a backward ROUTE on each kind (design-router.md
 * 6.13; inference router-parity), against the table there with the units'
 * roles swapped: the output-end unit's bits are the entry before a select
 * and the input-end unit's the bits leaving column 0, which with column 0
 * switching nothing are S(1)'s; 1 and 7 clear the input-end unit and 2
 * the output-end unit; 4 makes E take the output-end unit's second
 * latch, while 3, a forward select, does nothing; 5 makes the output-end
 * unit check and 6 the input-end unit, raising error code 0 where the
 * checking unit's second latch is 1 in a row with bwd_msgp set, whatever
 * its bits in the ROUTE; 7 latches the input-end unit's bits into
 * bwd_msgp.
 */
static void
test_parity_backward(test_context_t *context)
{
	static const backward_parity_case_t cases[] = {
		/* both second latches are 1 in rows with messages */
		{ 0x13, 0x0a, 0x06, 0x0c, 0x0f },
		/* only in rows without a message, the bits all 1 */
		{ 0x10, 0x10, 0x1f, 0x1f, 0x0f },
		/* at the input end alone */
		{ 0x11, 0x10, 0x00, 0x01, 0x0f },
		/* at the output end alone */
		{ 0x10, 0x12, 0x02, 0x00, 0x0f },
	};

	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		const kind_counts_t *n = &kinds[k];

		for (size_t c = 0; c < CM2_NITEMS(cases); c++) {
			for (uint32_t command = 0; command < 8; command++) {
				const backward_parity_case_t *pc = &cases[c];
				array_gen_machine_t machine;
				router_chip_t *chip;
				uint8_t in_next, out_next, entering, msgp;
				uint32_t error;
				bool checks, fails;

				if (!open_routing(context, &machine, n, 2))
					return;
				chip = router_chip(&machine, 0);
				chip->live.backward = true;
				chip->deferred.parity_cmd = (uint8_t)command;
				chip->deferred.parity_in_2 = pc->parity_in_2;
				chip->deferred.parity_out_2 = pc->parity_out_2;
				chip->deferred.rbi = pc->entry;
				chip->live.cell_s[1] = pc->leaving;
				chip->live.bwd_msgp = pc->bwd_msgp;
				restore_item(&machine, CM2_ARRAY_ITEM_CHIP,
				    CM2_ARRAY_CHIP_ERROR_ENABLE, 0, 1);
				if (!route_runs(context, &machine, route_instr(
				    0, CHECK_EITHER, 0), n->name)) {
					array_gen_machine_destroy(&machine);
					return;
				}
				in_next = command == 1 || command == 7 ? 0 :
				    pc->parity_in_2 ^ pc->leaving;
				out_next = command == 2 ? 0 :
				    pc->parity_out_2 ^ pc->entry;
				entering = command == 4 ? pc->parity_out_2 :
				    pc->entry;
				msgp = command == 7 ? pc->leaving :
				    pc->bwd_msgp;
				checks = command == 5 || command == 6;
				fails = (command == 5 && (pc->parity_out_2 &
				    pc->bwd_msgp) != 0) || (command == 6 &&
				    (pc->parity_in_2 & pc->bwd_msgp) != 0);
				error = (uint32_t)read_item(&machine,
				    CM2_ARRAY_ITEM_CHIP,
				    CM2_ARRAY_CHIP_PENDING_CODES, 0) & 1;
				TEST_CHECK(context, chip->live.parity_in ==
				    in_next && chip->live.parity_out ==
				    out_next && chip->live.bwd_entry ==
				    entering && chip->live.bwd_msgp == msgp,
				    "%s case %zu command %u: parity 0x%02x "
				    "0x%02x E 0x%02x bwd_msgp 0x%02x, expected "
				    "0x%02x 0x%02x 0x%02x 0x%02x", n->name, c,
				    command, chip->live.parity_in,
				    chip->live.parity_out, chip->live.bwd_entry,
				    chip->live.bwd_msgp, in_next, out_next,
				    entering, msgp);
				TEST_CHECK(context, error == (fails ? 1U : 0U),
				    "%s case %zu command %u: error code 0 %u",
				    n->name, c, command, error);
				TEST_CHECK(context, recorded(&machine,
				    CM2_INFERENCE_ROUTER_PARITY_BOXER) ==
				    (checks && n->kind == CM2_CHIP_BOXER),
				    "%s command %u: router-parity-boxer %d",
				    n->name, command, (int)recorded(&machine,
				    CM2_INFERENCE_ROUTER_PARITY_BOXER));
				array_gen_machine_destroy(&machine);
			}
		}
	}
}

/* A random ROUTE INSTR that runs on a router of the direction. */
static uint16_t
random_route_instr(bool backward)
{
	uint32_t cycle, check, snarf;
	uint16_t instr;

	if (backward) {
		/* BWD-ROUTE's limits: no decision cycle, check either. */
		do
			cycle = random_bits(6);
		while (router_decision_cycle(cycle));
		check = CHECK_EITHER;
		snarf = random_bits(1) != 0 ? ROUTE_SNARF_MATCH :
		    ROUTE_SNARF_NONE;
	} else {
		cycle = random_bits(6);
		check = random_bits(2);
		do
			snarf = random_bits(3);
		while (snarf == ROUTE_SNARF_RESERVED);
	}
	instr = route_instr(cycle, check, snarf);
	instr = instr_put(instr, INSTR_ROUTE_XOR, (uint16_t)random_bits(4));
	return (instr_put(instr, INSTR_ROUTE_ODD, (uint16_t)random_bits(1)));
}

/*
 * Open a machine of a kind whose chips' routers start as start, every
 * chip reporting errors, and run a STORE whose CUBE field is cube, then
 * the ROUTE. False, with the machine destroyed, when it cannot be made
 * or a bundle stops.
 */
static bool
route_after_store(test_context_t *context, array_gen_machine_t *machine,
    const kind_counts_t *n, const router_chip_t *start, uint32_t chips,
    uint32_t cube, uint16_t route)
{
	cm2_bundle_t store = bundle_of(ARRAY_OP_STORE,
	    instr_put(0, INSTR_STORE_CUBE, (uint16_t)cube));

	if (!open_machine(context, machine, chips * 16, n->kind))
		return (false);
	for (uint32_t chip = 0; chip < chips; chip++) {
		*router_chip(machine, chip) = start[chip];
		restore_item(machine, CM2_ARRAY_ITEM_CHIP,
		    CM2_ARRAY_CHIP_ERROR_ENABLE, chip, 1);
	}
	if (!bundle_runs(context, machine, &store, "the STORE")) {
		array_gen_machine_destroy(machine);
		return (false);
	}
	if (!route_runs(context, machine, route, "the ROUTE")) {
		array_gen_machine_destroy(machine);
		return (false);
	}
	return (true);
}

/*
 * Two machines that ran one ROUTE from the same routers, low after a
 * STORE whose CUBE field was c and high after one with c + 8, agree: in
 * every chip's router but for the parity command, which in high keeps
 * the STORE's four bits; in every chip's pending error codes; and in
 * every inference they recorded but router-parity-cube3, which high
 * alone records.
 */
static void
check_cube3_pair(test_context_t *context, const router_context_t *rcontext,
    array_gen_machine_t *low, array_gen_machine_t *high, uint32_t c,
    const char *what)
{
	for (uint32_t chip = 0; chip < rcontext->chips; chip++) {
		const router_chip_t *after_low = router_chip(low, chip);
		router_chip_t after_high = *router_chip(high, chip);
		cm2_schema_difference_t difference;
		bool same;

		TEST_CHECK(context, after_high.deferred.parity_cmd == c + 8,
		    "%s chip %u: the parity command is %u", what, chip,
		    after_high.deferred.parity_cmd);
		after_high.deferred.parity_cmd = (uint8_t)c;
		bzero(&difference, sizeof(difference));
		same = !router_live_differs(&after_low->live, &after_high.live,
		    rcontext, CM2_SCHEMA_COMPARED, &difference) &&
		    !router_deferred_differs(&after_low->deferred,
		    &after_high.deferred, rcontext, CM2_SCHEMA_COMPARED,
		    &difference);
		TEST_CHECK(context, same, "%s chip %u: the routers differ at "
		    "%s", what, chip, difference.path);
		TEST_CHECK(context, read_item(low, CM2_ARRAY_ITEM_CHIP,
		    CM2_ARRAY_CHIP_PENDING_CODES, chip) == read_item(high,
		    CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_PENDING_CODES, chip),
		    "%s chip %u: the error codes differ", what, chip);
	}
	for (int id = CM2_INFERENCE_NONE + 1; id < CM2_INFERENCE_COUNT; id++) {
		cm2_inference_t inference = (cm2_inference_t)id;
		bool in_low = recorded(low, inference);
		bool in_high = recorded(high, inference);
		bool cube3 = inference == CM2_INFERENCE_ROUTER_PARITY_CUBE3;

		TEST_CHECK(context, cube3 ? !in_low && in_high :
		    in_low == in_high, "%s: %s recorded %d after c and %d "
		    "after c + 8", what, cm2_inference_info(inference)->name,
		    (int)in_low, (int)in_high);
	}
}

/*
 * CUBE<3> does nothing to the router (inference router-parity-cube3).
 * On each kind, from random routers forward and backward and under
 * random fields the direction allows, a ROUTE after a STORE whose CUBE
 * field is c + 8 leaves the routers, the error codes and the recorded
 * inferences as a ROUTE after a STORE with CUBE c does, for each c below
 * 8, but for the differences check_cube3_pair() allows.
 */
static void
test_parity_cube3_ignored(test_context_t *context)
{
	enum { CHIPS = 4, TRIALS = 6 };

	array_gen_seed(&draws, 51);
	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		const kind_counts_t *n = &kinds[k];
		router_context_t rcontext = { .chips = CHIPS, .kind = n->kind };

		for (uint32_t c = 0; c < ROUTER_PARITY_COMMANDS; c++) {
			for (uint32_t t = 0; t < 2 * TRIALS &&
			    context->failures == 0; t++) {
				bool backward = t % 2 != 0;
				uint16_t route = random_route_instr(backward);
				array_gen_machine_t low, high;
				router_chip_t start[CHIPS];
				char what[64];

				(void)snprintf(what, sizeof(what), "%s CUBE %u "
				    "and %u, %s ROUTE 0x%04x", n->name, c,
				    c + 8, backward ? "backward" : "forward",
				    route);
				for (uint32_t chip = 0; chip < CHIPS; chip++) {
					random_chip(n, &start[chip]);
					start[chip].live.backward = backward;
				}
				if (!route_after_store(context, &low, n, start,
				    CHIPS, c, route))
					return;
				if (!route_after_store(context, &high, n,
				    start, CHIPS, c + 8, route)) {
					array_gen_machine_destroy(&low);
					return;
				}
				check_cube3_pair(context, &rcontext, &low,
				    &high, c, what);
				array_gen_machine_destroy(&low);
				array_gen_machine_destroy(&high);
			}
		}
	}
}

/*
 * The STORE and the forward ROUTE of the cycle-1 llsr of
 * SPRINT-DELIVERY-PHASE-1-PHASE-2-NO-COMBINING, SPRINT's overwrite send
 * (research survey 51, finding 1). The STORE's INSTR 0x6917 is also a
 * SPRINT operation; its CUBE field is 9, CUBE<3> being SPRINT's post-add
 * bit. The ROUTE (cycle 1, check 3, xor 15) acts under parity command
 * 1, clear-parity-fwd: it clears the input-end unit's first latch, which
 * would otherwise take its second latch, 0x05, XOR the rows' inputs, 0,
 * and the output-end unit's first latch takes its second XOR heart-out.
 */
static void
test_parity_sprint_store(test_context_t *context)
{
	cm2_bundle_t store = bundle_of(ARRAY_OP_STORE, 0x6917);
	uint16_t route = instr_put(route_instr(1, CHECK_EITHER, 0),
	    INSTR_ROUTE_XOR, 15);

	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		const kind_counts_t *n = &kinds[k];
		array_gen_machine_t machine;
		router_chip_t *chip;

		if (!open_routing(context, &machine, n, 2))
			return;
		chip = router_chip(&machine, 0);
		chip->live.parity_in = 0x05;
		chip->deferred.parity_in_2 = 0x05;
		chip->deferred.parity_out_2 = 0x03;
		set_heart_out(chip, 0x06);
		if (!bundle_runs(context, &machine, &store, n->name) ||
		    !route_runs(context, &machine, route, n->name)) {
			array_gen_machine_destroy(&machine);
			return;
		}
		TEST_CHECK(context, chip->deferred.parity_cmd == 9 &&
		    chip->live.parity_in == 0 && chip->live.parity_out == 0x05,
		    "%s: parity command %u, first latches 0x%02x 0x%02x, "
		    "expected 9, 0 and 0x05", n->name,
		    chip->deferred.parity_cmd, chip->live.parity_in,
		    chip->live.parity_out);
		array_gen_machine_destroy(&machine);
	}
}

/*
 * Strict mode stops at a ROUTE on a chip whose parity command is 8 or
 * above, naming router-parity-cube3 and that chip, ahead of the
 * inferences every ROUTE records with no chip; under a command below 8
 * the strict stop names another inference.
 */
static void
test_parity_cube3_strict(test_context_t *context)
{
	static const uint8_t commands[] = { 0, 7, 8, 9, 15 };
	array_gen_shape_t shape = {
		.processors = 32, .memory_bits = 64, .sections = 1,
		.first_chip = 0, .chip_kind = CM2_CHIP_BOXER, .strict = true,
	};
	cm2_bundle_t route = bundle_of(ARRAY_OP_ROUTE,
	    route_instr(IDLE_CYCLE, CHECK_EITHER, 0));

	for (size_t c = 0; c < CM2_NITEMS(commands); c++) {
		bool cube3 = commands[c] >= 8, names_cube3;
		array_gen_machine_t machine;
		cm2_array_stop_info_t stop;
		cm2_error_t error;

		if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create(
		    &machine, &shape, context->fastpaths, &error), CM2_OK,
		    &error))
			return;
		router_chip(&machine, 1)->deferred.parity_cmd = commands[c];
		(void)issue(context, &machine, &route);
		stop = stop_of(&machine);
		names_cube3 = stop.inference ==
		    CM2_INFERENCE_ROUTER_PARITY_CUBE3;
		TEST_CHECK(context, strcmp(stop.reason, "strict-inference") ==
		    0 && names_cube3 == cube3 && (!cube3 || stop.chip == 1),
		    "command %u: the ROUTE stopped with %s naming %s on chip "
		    "%u", commands[c], stop.reason, stop.inference ==
		    CM2_INFERENCE_NONE ? "none" :
		    cm2_inference_info(stop.inference)->name, stop.chip);
		array_gen_machine_destroy(&machine);
	}
}

/*
 * A backward chip's wire 11 carries, under a parity select, the bottom
 * bit of the output-end unit's first latch, which the next LOADA copies
 * into the second latch that the next ROUTE's entry takes: under parity
 * command 12 as under 4. The first latch's bottom bit is 1 and RBI's,
 * RBP's and the second latch's are 0, so wire 11 reads 1 only from the
 * first latch. Its read of register 26 records router-parity
 * under either command and router-parity-cube3 under 12 alone. A
 * forward chip's wires, which no parity command enters, record neither.
 */
static void
test_parity_cube3_wire_read(test_context_t *context)
{
	static const uint8_t commands[] = { 4, 12 };

	for (uint32_t backward = 0; backward < 2; backward++) {
		for (size_t c = 0; c < CM2_NITEMS(commands); c++) {
			bool expect = backward != 0 && commands[c] >= 8;
			array_gen_machine_t machine;
			router_chip_t *chip;
			uint16_t wires;

			if (!open_machine(context, &machine, 32,
			    CM2_CHIP_BETA))
				return;
			chip = router_chip(&machine, 0);
			chip->live.backward = backward != 0;
			for (uint32_t d = 0; d < 12; d++)
				chip->live.dimension[d] = 0x3ff;
			chip->deferred.rbi = 0x00;
			chip->live.rbp = 0x00;
			chip->deferred.parity_out_2 = 0x00;
			chip->live.parity_out = 0x10;
			chip->deferred.parity_cmd = commands[c];
			wires = wire_outputs(context, &machine);
			TEST_CHECK(context, backward == 0 ||
			    (wires & 0x0800) != 0, "command %u: backward wire "
			    "11 is 0, not the first latch's bottom bit, 1",
			    commands[c]);
			TEST_CHECK(context, recorded(&machine,
			    CM2_INFERENCE_ROUTER_PARITY) == (backward != 0),
			    "%s, command %u: router-parity recorded %d",
			    backward != 0 ? "backward" : "forward",
			    commands[c], (int)recorded(&machine,
			    CM2_INFERENCE_ROUTER_PARITY));
			TEST_CHECK(context, recorded(&machine,
			    CM2_INFERENCE_ROUTER_PARITY_CUBE3) == expect,
			    "%s, command %u: router-parity-cube3 recorded %d",
			    backward != 0 ? "backward" : "forward",
			    commands[c], (int)recorded(&machine,
			    CM2_INFERENCE_ROUTER_PARITY_CUBE3));
			array_gen_machine_destroy(&machine);
		}
	}
}

/*
 * A machine of 4,096 chips, the only size whose chips join wire 11, in
 * the four sections of 1,024 chips its 65,536 processors need.
 */
#define WIRE_ELEVEN_CHIPS	4096
#define WIRE_ELEVEN_SECTIONS	4

static bool
open_wire_eleven(test_context_t *context, array_gen_machine_t *machine,
    cm2_chip_kind_t kind)
{
	array_gen_shape_t shape = {
		.processors = WIRE_ELEVEN_CHIPS * 16, .memory_bits = 64,
		.sections = WIRE_ELEVEN_SECTIONS, .first_chip = 0,
		.chip_kind = kind,
	};
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, array_gen_machine_create(machine,
	    &shape, context->fastpaths, &error), CM2_OK, &error));
}

/* A bundle of one cycle, its records agreeing, in all four sections. */
static cm2_bundle_t
wire_eleven_bundle(uint8_t op, uint8_t cube_cntl)
{
	cm2_bundle_t bundle;

	bzero(&bundle, sizeof(bundle));
	bundle.clocked = (uint8_t)((1U << WIRE_ELEVEN_SECTIONS) - 1);
	cm2_bundle_set_one_group(&bundle);
	for (uint32_t s = 0; s < WIRE_ELEVEN_SECTIONS; s++) {
		bundle.section[s].fields.cm_op = op;
		bundle.section[s].fields.cube_cntl = cube_cntl;
		bundle.section[s].chip_select = (uint16_t)(s *
		    WIRE_ELEVEN_CHIPS / WIRE_ELEVEN_SECTIONS);
	}
	return (bundle);
}

static uint32_t
rbi_bottom(uint32_t chip)
{
	return ((chip >> 1 ^ chip >> 5) & 1);
}

static uint32_t
rbp_bottom(uint32_t chip)
{
	return ((chip >> 2 ^ chip >> 7 ^ 1) & 1);
}

/*
 * Wire 11 backward on a machine of 4,096 backward Betas: wire 11
 * carries bit B - 1 of what the next ROUTE's entry takes there, as the
 * llsr's LOADA will load it: RBP's bit, or under select-parity-bwd, in
 * force from an earlier STORE, the output-end unit's first latch's.
 * Through the 1991 llsr's first three bundles, the even-parity chips
 * send in the first, before the LOADA copies RBP into RBI and the first
 * latch into the second, and the odd chips in the third, after it;
 * every chip latches its partner's bit either way. In each chip, RBI's
 * bottom bit follows a pattern of its own and the second latch's its
 * complement, and of RBP and the first latch, the one wire 11 must not
 * carry holds the complement of the one it must; their other bits,
 * which wire 11 must not carry either, are set. Wire 11 does not depend on the dimension
 * registers, which keep their power-up value.
 */
static void
test_wire_eleven_backward(test_context_t *context)
{
	const kind_counts_t *n = &kinds[0];
	uint32_t bottom = n->rows - 1;
	cm2_bundle_t send_even = wire_eleven_bundle(ARRAY_OP_NOP, 2);
	cm2_bundle_t loada = wire_eleven_bundle(ARRAY_OP_LOADA, 0);
	cm2_bundle_t send_odd = wire_eleven_bundle(ARRAY_OP_NOP, 3);

	for (uint32_t select = 0; select <= 1; select++) {
		array_gen_machine_t machine;
		uint32_t mismatches = 0, first = 0;

		if (!open_wire_eleven(context, &machine, n->kind))
			return;
		for (uint32_t chip = 0; chip < WIRE_ELEVEN_CHIPS; chip++) {
			router_chip_t *router = router_chip(&machine, chip);
			uint32_t read = rbp_bottom(chip);
			uint32_t unread = read ^ 1;

			restore_item(&machine, CM2_ARRAY_ITEM_CHIP,
			    CM2_ARRAY_CHIP_WDS, chip, 19);
			restore_item(&machine, CM2_ARRAY_ITEM_CHIP,
			    CM2_ARRAY_CHIP_WDR, chip, 18);
			router->live.backward = true;
			router->deferred.parity_cmd = select != 0 ? 4 : 0;
			router->deferred.rbi = (uint8_t)(low(bottom) |
			    rbi_bottom(chip) << bottom);
			router->deferred.parity_out_2 = (uint8_t)(low(bottom) |
			    (rbi_bottom(chip) ^ 1) << bottom);
			router->live.rbp = (uint8_t)(low(bottom) |
			    (select != 0 ? unread : read) << bottom);
			router->live.parity_out = (uint8_t)(low(bottom) |
			    (select != 0 ? read : unread) << bottom);
		}
		if (issue(context, &machine, &send_even) &&
		    issue(context, &machine, &loada) &&
		    issue(context, &machine, &send_odd)) {
			for (uint32_t chip = 0; chip < WIRE_ELEVEN_CHIPS;
			    chip++) {
				uint32_t want = rbp_bottom(chip ^ 2048);
				uint32_t got = (uint32_t)plane(&machine,
				    CM2_ARRAY_PLANE_CUBE_IN, chip) >> 11 & 1;

				if (got != want && mismatches++ == 0)
					first = chip;
			}
			TEST_CHECK(context, mismatches == 0, "%s: %u chips "
			    "latched the wrong wire-11 bit, the first chip "
			    "%u", select != 0 ? "select-parity-bwd" :
			    "no select", mismatches, first);
			TEST_CHECK(context, strcmp(stop_of(&machine).reason,
			    "none") == 0, "the llsr stopped with %s",
			    stop_of(&machine).reason);
		}
		array_gen_machine_destroy(&machine);
	}
}

/* A Beta column register: no row valves or merges but those named. */
static uint16_t
column_register(uint32_t valves, uint32_t merges)
{
	uint16_t dimension = (uint16_t)low(2 * kinds[0].rows);

	for (uint32_t r = 0; r < kinds[0].rows; r++) {
		if ((valves >> r & 1) != 0)
			dimension = (uint16_t)(dimension & ~(1U << (2 * r)));
		if ((merges >> r & 1) != 0)
			dimension = (uint16_t)(dimension &
			    ~(1U << (2 * r + 1)));
	}
	return (dimension);
}

/*
 * A get's reply that waits in a buffer and then crosses dimension 11
 * reaches its requester intact on a machine of 4,096 backward Betas,
 * whichever parity the sending chip has, under the 1991 get's schedule
 * and its llsrs' CUBE-CNTL codes, the even chips sending in the LOADB
 * and the odd ones in the STORE.
 *
 * Chip X is the sender and Y = X ^ 2048 the receiver. In the forward
 * pass a request from Y's processor Q1, granted row 1, valved at column
 * 11, crossed to X's bottom row and waited in its buffer; in the next
 * petit cycle the message moved up to row 3 at column 5 and reached
 * X's processor P, which delivered it. Y's processor Q0, granted row 0,
 * reached Y's processor P0 in the first petit cycle. The backward pass
 * replays the second petit cycle first: X's row 3 takes P's reply V1
 * from R, column 5 moves it down to the bottom row, and it is written
 * into the bottom row's buffer. In the first, X's bottom row takes its
 * buffer, wire 11 carries it to Y's valved row 1, while Y's row 0 takes
 * P0's reply V0 from R, and Y's route bus gives Q0 row 0's reply and Q1
 * row 1's. Q0 must receive V0 and Q1 V1, on the same llsrs.
 */
static void
test_backward_reply_across_wire_eleven(test_context_t *context)
{
	enum { P = 5, P0 = 12, Q0 = 3, Q1 = 10, LENGTH = 13 };
	static const uint16_t v0 = 0x1b2d, v1 = 0x0a73;
	static const uint32_t senders[] = { 0, 2048 };	/* even, odd */
	const kind_counts_t *n = &kinds[0];

	for (size_t k = 0; k < CM2_NITEMS(senders); k++) {
		uint32_t x = senders[k], y = senders[k] ^ 2048;
		const backward_machine_t shape = {
			.sections = WIRE_ELEVEN_SECTIONS,
			.chips = WIRE_ELEVEN_CHIPS, .latching = true,
			.received_chip = y,
		};
		backward_llsr_t llsrs[BACKWARD_LLSRS_MAX];
		uint16_t got[2] = { 0, 0 };	/* Q0's and Q1's values */
		array_gen_machine_t machine;
		router_chip_t *sender, *receiver;
		int32_t pointer = LENGTH + 1;
		bool odd = false, ran = true;

		if (!open_wire_eleven(context, &machine, n->kind))
			return;
		for (uint32_t chip = 0; chip < WIRE_ELEVEN_CHIPS; chip++) {
			router_live_t *live = &router_chip(&machine,
			    chip)->live;

			restore_item(&machine, CM2_ARRAY_ITEM_CHIP,
			    CM2_ARRAY_CHIP_WDS, chip, CUBE_ROUTER_WIRES);
			restore_item(&machine, CM2_ARRAY_ITEM_CHIP,
			    CM2_ARRAY_CHIP_WDR, chip, 18);
			live->backward = true;
			for (uint32_t d = 0; d < 12; d++)
				live->dimension[d] = column_register(0, 0);
		}
		sender = router_chip(&machine, x);
		receiver = router_chip(&machine, y);
		for (uint32_t j = 0; j < LENGTH; j++) {
			restore_word(&machine, x, REPLY_ROW + j,
			    (uint16_t)((v1 >> j & 1) << P));
			restore_word(&machine, y, REPLY_ROW + j,
			    (uint16_t)((v0 >> j & 1) << P0));
		}
		restore_word(&machine, x, SCRATCH_ROW, 0);
		restore_word(&machine, y, SCRATCH_ROW, 0);

		/* Petit cycle 1 first, then 0, as the trace replays them. */
		for (int petit = 1; petit >= 0 && ran; petit--) {
			size_t count;

			sender->live.deliver_p = petit == 1 ? 0x08 : 0;
			sender->live.cell_address[3] = P;
			sender->live.dimension[5] = petit == 1 ?
			    column_register(0, 0x18) : column_register(0, 0);
			receiver->live.deliver_p = petit == 1 ? 0 : 0x01;
			receiver->live.cell_address[0] = P0;
			receiver->live.dimension[11] = petit == 1 ?
			    column_register(0, 0) : column_register(0x02, 0);
			receiver->live.empty_p = (uint8_t)low(n->rows);
			set_plane(&machine, CM2_ARRAY_PLANE_FLAG6, y,
			    petit == 1 ? 0 : (uint16_t)(1U << Q0 | 1U << Q1));
			count = microcode_schedule(LENGTH, &pointer, &odd,
			    llsrs);
			if (!TEST_REQUIRE(context, count != 0, "a petit cycle "
			    "of %u bits does not fit the test", (unsigned)LENGTH)) {
				ran = false;
				break;
			}
			for (size_t i = 0; i < count; i++) {
				uint16_t bus;
				int8_t bit = llsrs[i].receive_bit;

				if (!backward_llsr(context, &machine, &shape,
				    &llsrs[i], &bus)) {
					ran = false;
					break;
				}
				if (bit < 0)
					continue;
				got[0] = (uint16_t)(got[0] |
				    (bus >> Q0 & 1) << bit);
				got[1] = (uint16_t)(got[1] |
				    (bus >> Q1 & 1) << bit);
			}
		}
		if (ran)
			TEST_CHECK(context, got[0] == v0 && got[1] == v1,
			    "sender chip %u (%s parity): Q0 received 0x%04x "
			    "and Q1, whose reply crossed wire 11 from a "
			    "buffer, 0x%04x, expected 0x%04x and 0x%04x", x,
			    __builtin_popcount(x) % 2 == 0 ? "even" : "odd",
			    got[0], got[1], v0, v1);
		array_gen_machine_destroy(&machine);
	}
}

/*
 * The router output a matched ROUTE writes (design-router.md 6.4 step 5,
 * 6.11, 6.14) on a Beta: rows 0 and 1 hold messages folded into row 0
 * under OR, row 2 a message of its own, and heart-out holds rows 1, 2
 * and 4, so the output is 0x15, not heart-out's 0x16. With odd 1 and the
 * low half written, the word's bits 6:0 take the output and bit 7 their
 * parity, 1, while the high half, which RBP reads, stays; the router's
 * output latch holds the same bits; and three ROUTEs later, which
 * combine the same heart-out, the route bus, every combining row
 * delivering to the processor of its own number, carries the output's
 * combining rows, which the ejector's three stages have passed on.
 */
static void
test_output_written(test_context_t *context)
{
	const kind_counts_t *n = &kinds[0];
	cm2_bundle_t route = bundle_of(ARRAY_OP_ROUTE,
	    instr_put(route_instr(IDLE_CYCLE, CHECK_EITHER, 0),
	    INSTR_ROUTE_ODD, 1));
	cm2_array_item_t word = {
		.kind = CM2_ARRAY_ITEM_MEMORY, .field = CM2_ARRAY_MEMORY_DATA,
		.chip = 0, .row = 5,
	};
	array_gen_machine_t machine;
	cm2_array_view_t view;
	router_chip_t *chip;
	uint64_t stored;
	uint16_t bus;

	if (!open_routing(context, &machine, n, 2))
		return;
	chip = router_chip(&machine, 0);
	chip->live.matched = true;
	chip->live.fop = 2;				/* OR */
	chip->live.fwd_msgp = 0x07;
	chip->live.match_box = (uint16_t)(1U << box_bit(n, 0, 1));
	chip->live.deliver_p = 0x0f;
	for (uint32_t k = 0; k < n->combining; k++)
		chip->live.cell_address[k] = (uint8_t)k;
	set_heart_out(chip, 0x16);
	route.section[0].fields.maddr = 5;
	route.section[0].fields.we_cntl = 2;
	route.section[0].fields.odd = 1;
	(void)cm2_array_restore(machine.array, &word, 0x3300, NULL);
	restore_item(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS, 0, 19);
	if (!issue(context, &machine, &route) ||
	    !TEST_REQUIRE(context, strcmp(stop_of(&machine).reason, "none") ==
	    0, "the ROUTE stopped with %s", stop_of(&machine).reason))
		goto out;
	if (cm2_array_observe(machine.array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK || cm2_array_read(&view, &word, &stored,
	    NULL) != CM2_OK)
		stored = UINT64_MAX;
	TEST_CHECK(context, stored == 0x3395 && chip->live.output == 0x15 &&
	    chip->live.rbp == 0x33, "word 0x%04llx output 0x%02x RBP 0x%02x, "
	    "expected 0x3395, 0x15 and 0x33", (unsigned long long)stored,
	    chip->live.output, chip->live.rbp);
	for (int r = 0; r < 3; r++) {
		if (!route_runs(context, &machine, route_instr(IDLE_CYCLE,
		    CHECK_EITHER, 0), "a ROUTE through the ejector"))
			goto out;
	}
	if (!read_route_bus(context, &machine, 0, &bus))
		goto out;
	TEST_CHECK(context, bus == (0x15 & low(n->combining)), "the route bus "
	    "0x%04x, expected 0x%04x", bus, 0x15 & low(n->combining));
out:
	array_gen_machine_destroy(&machine);
}

/*
 * The router's traffic on the one pass. Three machines of one shape run
 * every bundle: the case's fast-path set, the same without
 * array-chips-alone, whose packed engine takes every bundle bus by bus,
 * and the reference engine. After each bundle the three must agree on
 * the canonical state, the router's state, Cube-In, the sense pipelines
 * and the inference record among it, and the run state and stop
 * (array_gen_differ()); the first machine's chips-alone counter shows
 * which bundles took the one pass.
 */
#define TRIO_MACHINES	3
#define TRIO_LLSRS	6

typedef struct trio {
	array_gen_machine_t	machine[TRIO_MACHINES];
	uint32_t		sections;
	uint32_t		chips;
} trio_t;

static void
trio_close(trio_t *trio)
{
	for (int m = 0; m < TRIO_MACHINES; m++)
		array_gen_machine_destroy(&trio->machine[m]);
}

/* Three machines of chips Betas or Boxers in sections, at power-up. */
static bool
trio_open(test_context_t *context, trio_t *trio, cm2_chip_kind_t kind,
    uint32_t chips, uint32_t sections)
{
	const cm2_fastpath_set_t sets[TRIO_MACHINES] = {
		context->fastpaths,
		cm2_fastpath_set_without(context->fastpaths,
		    CM2_FASTPATH_ARRAY_CHIPS_ALONE),
		cm2_fastpath_set_none(),
	};
	array_gen_shape_t shape = {
		.processors = chips * 16, .memory_bits = 64,
		.sections = sections, .chip_kind = kind,
	};
	cm2_error_t error;

	bzero(trio, sizeof(*trio));
	trio->sections = sections;
	trio->chips = chips;
	for (int m = 0; m < TRIO_MACHINES; m++) {
		if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create(
		    &trio->machine[m], &shape, sets[m], &error), CM2_OK,
		    &error)) {
			trio_close(trio);
			return (false);
		}
	}
	return (true);
}

/* A bundle of one cycle in every section of the trio, in one group. */
static cm2_bundle_t
trio_bundle(const trio_t *trio, uint8_t op, uint16_t instr,
    uint8_t we_cntl, uint8_t cube_cntl)
{
	cm2_bundle_t bundle;

	bzero(&bundle, sizeof(bundle));
	bundle.clocked = (uint8_t)((1U << trio->sections) - 1);
	cm2_bundle_set_one_group(&bundle);
	for (uint32_t s = 0; s < trio->sections; s++) {
		bundle.section[s].fields.cm_op = op;
		bundle.section[s].fields.instr = instr;
		bundle.section[s].fields.we_cntl = we_cntl;
		bundle.section[s].fields.cube_cntl = cube_cntl;
	}
	return (bundle);
}

/*
 * Issue a bundle to the three machines and compare them: they agree, and
 * the first took the one pass exactly when one_pass says, where its set
 * runs the one-pass step. False if a bundle could not be issued or the
 * machines differ.
 */
static bool
trio_run(test_context_t *context, trio_t *trio, const cm2_bundle_t *bundle,
    bool one_pass, const char *what)
{
	cm2_fastpath_set_t set = context->fastpaths;
	bool runs_one_pass = cm2_fastpath_enabled(set,
	    CM2_FASTPATH_ARRAY_PACKED) && cm2_fastpath_enabled(set,
	    CM2_FASTPATH_ARRAY_CHIPS_ALONE);
	char difference[CM2_ERROR_MESSAGE_MAX];
	array_gen_rows_t rows = { .count = 0 };
	uint64_t before, taken;

	before = read_item(&trio->machine[0], CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CHIPS_ALONE_BUNDLES, 0);
	for (int m = 0; m < TRIO_MACHINES; m++) {
		if (!issue(context, &trio->machine[m], bundle))
			return (false);
	}
	taken = read_item(&trio->machine[0], CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CHIPS_ALONE_BUNDLES, 0) - before;
	TEST_CHECK(context, taken == (runs_one_pass && one_pass ? 1 : 0),
	    "%s: %llu bundles took the one pass", what,
	    (unsigned long long)taken);
	for (int m = 0; m < TRIO_MACHINES - 1; m++) {
		if (!TEST_REQUIRE(context, !array_gen_differ(&trio->machine[m],
		    &trio->machine[TRIO_MACHINES - 1], true, &rows, difference,
		    sizeof(difference)), "%s: machine %d differs from the "
		    "reference engine: %s", what, m, difference))
			return (false);
	}
	return (true);
}

/* Every chip's WDS and WDR on the three machines. */
static void
trio_which_dims(trio_t *trio, uint8_t wds, uint8_t wdr)
{
	for (int m = 0; m < TRIO_MACHINES; m++) {
		for (uint32_t chip = 0; chip < trio->chips; chip++) {
			restore_item(&trio->machine[m], CM2_ARRAY_ITEM_CHIP,
			    CM2_ARRAY_CHIP_WDS, chip, wds);
			restore_item(&trio->machine[m], CM2_ARRAY_ITEM_CHIP,
			    CM2_ARRAY_CHIP_WDR, chip, wdr);
		}
	}
}

/*
 * The router-wires workload's state on the three machines: every chip a
 * random canonical chip of its kind (random_chip()), whose heart holds
 * messages behind open valves, from one seed so the three get the same,
 * forward or backward as asked.
 */
static void
trio_busy(trio_t *trio, const kind_counts_t *n, bool backward)
{
	for (int m = 0; m < TRIO_MACHINES; m++) {
		array_gen_seed(&draws, UINT64_C(0x11a5b05e));
		for (uint32_t chip = 0; chip < trio->chips; chip++) {
			router_chip_t *chip_state =
			    router_chip(&trio->machine[m], chip);

			random_chip(n, chip_state);
			chip_state->live.backward = backward;
		}
	}
}

/*
 * Cold boot's set-up on the three machines (test_cold_boot_route()):
 * each router register it writes, written from A after a LOADI of its
 * value, in every chip; then the routers turned backward where asked.
 */
static bool
trio_cold_boot(test_context_t *context, trio_t *trio, bool backward)
{
	static const struct {
		uint16_t	reg;
		uint16_t	value;
	} setup[] = {
		{ 0, 0x1ff }, { 23, 0x878 }, { 24, 0xf00 }, { 3, 0xffff },
		{ 4, 0 }, { 5, 0 }, { 6, 0 }, { 7, 0 }, { 8, 0 }, { 9, 0 },
		{ 10, 0 }, { 11, 0 }, { 12, 0 }, { 13, 0 }, { 14, 0 },
	};

	for (size_t i = 0; i < CM2_NITEMS(setup); i++) {
		cm2_bundle_t loadi = trio_bundle(trio, ARRAY_OP_LOADI,
		    setup[i].value, 0, 0);
		cm2_bundle_t write = trio_bundle(trio, ARRAY_OP_RUG,
		    rug_instr(ARRAY_RUG_W_A, setup[i].reg), 0, 0);

		if (!trio_run(context, trio, &loadi, true, "a set-up LOADI") ||
		    !trio_run(context, trio, &write, true, "a set-up write"))
			return (false);
	}
	for (int m = 0; m < TRIO_MACHINES; m++) {
		for (uint32_t chip = 0; chip < trio->chips; chip++)
			router_chip(&trio->machine[m], chip)->live.backward =
			    backward;
	}
	return (true);
}

/* Whether some chip of the first machine holds a nonzero Cube-In. */
static bool
trio_cube_in_set(trio_t *trio)
{
	for (uint32_t chip = 0; chip < trio->chips; chip++) {
		if (plane(&trio->machine[0], CM2_ARRAY_PLANE_CUBE_IN, chip) !=
		    0)
			return (true);
	}
	return (false);
}

/*
 * The 1991 llsr's four bundles, TRIO_LLSRS times, under WDS 19 and WDR
 * 18: the LOADB under code 2, the LOADA with BSEL under code 1, the
 * STORE under code 3, which take the one pass, and the ROUTE, which
 * keeps the step bus by bus. Llsr i's ROUTE takes cycle field i forward
 * and 2i backward, which a backward ROUTE allows. With busy set, some
 * LOADB's latch must load a nonzero Cube-In, which only a nonzero wire
 * output gives, Cube-In having been 0 before.
 */
static void
trio_llsrs(test_context_t *context, trio_t *trio, bool backward, bool busy,
    const char *what)
{
	cm2_bundle_t loadb = trio_bundle(trio, ARRAY_OP_LOADB, 0, 0, 2);
	cm2_bundle_t loada = trio_bundle(trio, ARRAY_OP_LOADA,
	    instr_put(0, INSTR_LOADA_BSEL, 1), 0, 1);
	cm2_bundle_t store = trio_bundle(trio, ARRAY_OP_STORE,
	    instr_put(0, INSTR_STORE_FLAGW, 7), 1, 3);
	bool wire_seen = false;
	char name[128];

	for (uint32_t i = 0; i < TRIO_LLSRS; i++) {
		cm2_bundle_t route = trio_bundle(trio, ARRAY_OP_ROUTE,
		    route_instr(backward ? 2 * i : i, CHECK_EITHER, 0), 0, 0);

		(void)snprintf(name, sizeof(name), "%s, llsr %u's LOADB", what,
		    i);
		if (!trio_run(context, trio, &loadb, true, name))
			return;
		wire_seen = wire_seen || trio_cube_in_set(trio);
		(void)snprintf(name, sizeof(name), "%s, llsr %u's LOADA", what,
		    i);
		if (!trio_run(context, trio, &loada, true, name))
			return;
		(void)snprintf(name, sizeof(name), "%s, llsr %u's STORE", what,
		    i);
		if (!trio_run(context, trio, &store, true, name))
			return;
		(void)snprintf(name, sizeof(name), "%s, llsr %u's ROUTE", what,
		    i);
		if (!trio_run(context, trio, &route, false, name))
			return;
	}
	TEST_CHECK(context, !busy || wire_seen, "%s: no LOADB latched a "
	    "nonzero wire output", what);
}

/*
 * The llsr on the three machines, from the router-wires workload's busy
 * heart and from cold boot's set-up, forward and backward, on a Beta
 * and a Boxer machine of 64 chips and on a 4,096-chip machine in four
 * sections, whose wire 11 is joined. The three machines already take
 * the one pass, the step bus by bus and the reference engine, so the
 * 4,096-chip machine, whose reference runs take most of the case's time,
 * runs under the default set alone.
 */
static void
test_one_pass_llsr(test_context_t *context)
{
	static const struct {
		const kind_counts_t	*kind;
		uint32_t		 chips;
		uint32_t		 sections;
	} shapes[] = {
		{ &kinds[0], 64, 1 }, { &kinds[1], 64, 1 },
		{ &kinds[0], 4096, 4 },
	};
	bool default_set = cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default());
	char what[96];

	for (size_t i = 0; i < CM2_NITEMS(shapes); i++) {
		if (shapes[i].chips == 4096 && !default_set)
			continue;
		for (int state = 0; state < 2; state++) {
			for (int backward = 0; backward < 2; backward++) {
				bool busy = state == 0;
				trio_t trio;

				(void)snprintf(what, sizeof(what), "%u %ss, %s, "
				    "%s", shapes[i].chips,
				    shapes[i].kind->name, busy ? "busy heart" :
				    "cold boot's set-up", backward ?
				    "backward" : "forward");
				if (!trio_open(context, &trio,
				    shapes[i].kind->kind, shapes[i].chips,
				    shapes[i].sections))
					return;
				if (busy)
					trio_busy(&trio, shapes[i].kind,
					    backward != 0);
				if (busy || trio_cold_boot(context, &trio,
				    backward != 0)) {
					trio_which_dims(&trio,
					    CUBE_ROUTER_WIRES, 18);
					trio_llsrs(context, &trio, backward != 0,
					    busy, what);
				}
				trio_close(&trio);
			}
		}
	}
}

/*
 * A wire with the router's drive at one end and R at the other: in two
 * sections of one group, chip 0 of section 0, of the even group, sends
 * under WDS 19 and code 5, and its far chip on wire 6, chip 64 of
 * section 1, of the odd group, sends under WDS 18 and code 6. Both latch
 * all their pins (WDR 18), so each stops on cube-wire-conflict, and the
 * stop is the same on the three machines.
 */
static void
test_one_pass_router_conflict(test_context_t *context)
{
	cm2_bundle_t nop;
	trio_t trio;

	if (!trio_open(context, &trio, CM2_CHIP_BETA, 128, 2))
		return;
	nop = trio_bundle(&trio, ARRAY_OP_NOP, 0, 0, 5);
	nop.section[1].fields.cube_cntl = 6;
	for (int m = 0; m < TRIO_MACHINES; m++) {
		restore_item(&trio.machine[m], CM2_ARRAY_ITEM_CHIP,
		    CM2_ARRAY_CHIP_WDS, 0, CUBE_ROUTER_WIRES);
		restore_item(&trio.machine[m], CM2_ARRAY_ITEM_CHIP,
		    CM2_ARRAY_CHIP_WDR, 0, 18);
		restore_item(&trio.machine[m], CM2_ARRAY_ITEM_CHIP,
		    CM2_ARRAY_CHIP_WDS, 64, 18);
		restore_item(&trio.machine[m], CM2_ARRAY_ITEM_CHIP,
		    CM2_ARRAY_CHIP_WDR, 64, 18);
	}
	if (trio_run(context, &trio, &nop, false, "the router against R"))
		TEST_CHECK(context, strcmp(stop_of(&trio.machine[0]).reason,
		    "cube-wire-conflict") == 0, "the router against R stopped "
		    "with %s", stop_of(&trio.machine[0]).reason);
	trio_close(&trio);
}

/*
 * A latching RUG write of a router register: a W-A write of register 3
 * under code 2 takes the one pass, and the router's receive changes its
 * state in it as on the step bus by bus and on the reference engine.
 */
static void
test_one_pass_router_write(test_context_t *context)
{
	cm2_bundle_t loadi, write;
	router_chip_t before;
	trio_t trio;

	if (!trio_open(context, &trio, CM2_CHIP_BETA, 64, 1))
		return;
	loadi = trio_bundle(&trio, ARRAY_OP_LOADI, 0x5a5a, 0, 0);
	write = trio_bundle(&trio, ARRAY_OP_RUG, rug_instr(ARRAY_RUG_W_A, 3), 0,
	    2);
	before = *router_chip(&trio.machine[0], 0);
	if (trio_run(context, &trio, &loadi, true, "the write's LOADI") &&
	    trio_run(context, &trio, &write, true, "the latching write"))
		TEST_CHECK(context, memcmp(&before, router_chip(
		    &trio.machine[0], 0), sizeof(before)) != 0, "the latching "
		    "write left chip 0's router as it was");
	trio_close(&trio);
}

static const test_case_t cases[] = {
	TEST_CASE(test_registers_per_kind),
	TEST_CASE(test_register_read_records),
	TEST_CASE(test_request_register),
	TEST_CASE(test_request_write),
	TEST_CASE(test_flag6_grant),
	TEST_CASE(test_cube_out_register),
	TEST_CASE(test_pending_field),
	TEST_CASE(test_view_every_pending),
	TEST_CASE(test_quiet_route),
	TEST_CASE(test_route_takes_cube_in),
	TEST_CASE(test_route_outside_model),
	TEST_CASE(test_cold_boot_route),
	TEST_CASE(test_route_bus),
	TEST_CASE(test_route_bus_read_records),
	TEST_CASE(test_ejector_delay),
	TEST_CASE(test_receive_1991),
	TEST_CASE(test_receive_sprint),
	TEST_CASE(test_quiet_edges),
	TEST_CASE(test_quiet_route_pending),
	TEST_CASE(test_route_memory_check),
	TEST_CASE(test_pinned_registers),
	TEST_CASE(test_register_write_from_c),
	TEST_CASE(test_trace_refuses_router_off_power_up),
	TEST_CASE(test_wire_output_forward),
	TEST_CASE(test_wire_output_backward),
	TEST_CASE(test_route_bus_backward),
	TEST_CASE(test_decision_exhaustive),
	TEST_CASE(test_decisions_in_route),
	TEST_CASE(test_message_through_heart),
	TEST_CASE(test_message_crosses_dimension),
	TEST_CASE(test_send_requests_in_llsr),
	TEST_CASE(test_row_inputs),
	TEST_CASE(test_check_codes),
	TEST_CASE(test_latch_empty_and_deliver),
	TEST_CASE(test_latch_cell_address),
	TEST_CASE(test_latch_message_present),
	TEST_CASE(test_match_order),
	TEST_CASE(test_boxes_frozen),
	TEST_CASE(test_folds),
	TEST_CASE(test_combine_functions),
	TEST_CASE(test_singleton_after_split),
	TEST_CASE(test_add_across_route_bus),
	TEST_CASE(test_ejector_or),
	TEST_CASE(test_route_bus_from_stages),
	TEST_CASE(test_ejector_rows_beyond_k),
	TEST_CASE(test_latch_deliver_presents),
	TEST_CASE(test_ejector_backward),
	TEST_CASE(test_ejector_property),
	TEST_CASE(test_ejector_property_streams),
	TEST_CASE(test_eager_reference),
	TEST_CASE(test_eager_reference_streams),
	TEST_CASE(test_determinism),
	TEST_CASE(test_parity_reads_second_latch),
	TEST_CASE(test_parity_through_latches),
	TEST_CASE(test_parity_forward),
	TEST_CASE(test_output_written),
	TEST_CASE(test_backward_limits),
	TEST_CASE(test_refused_route_keeps_router),
	TEST_CASE(test_get_after_done_check),
	TEST_CASE(test_backward_crossing),
	TEST_CASE(test_backward_cells),
	TEST_CASE(test_backward_fan_out),
	TEST_CASE(test_backward_fan_out_from_buffer),
	TEST_CASE(test_backward_reply_through_buffer),
	TEST_CASE(test_backward_decided_column),
	TEST_CASE(test_backward_round_trip),
	TEST_CASE(test_backward_wire_example),
	TEST_CASE(test_parity_backward),
	TEST_CASE(test_parity_cube3_ignored),
	TEST_CASE(test_parity_sprint_store),
	TEST_CASE(test_parity_cube3_strict),
	TEST_CASE(test_parity_cube3_wire_read),
	TEST_CASE(test_wire_eleven_backward),
	TEST_CASE(test_backward_reply_across_wire_eleven),
	TEST_CASE(test_schema),
	TEST_CASE(test_restore_refusals),
	TEST_CASE(test_part_hooks),
	TEST_CASE(test_one_pass_llsr),
	TEST_CASE(test_one_pass_router_conflict),
	TEST_CASE(test_one_pass_router_write),
};

int
main(void)
{
	return (test_main("router", cases, CM2_NITEMS(cases)));
}

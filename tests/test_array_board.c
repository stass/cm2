/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The matrix boards' bounded model through the array API, under each
 * fast-path set: what a stop on a board use the model does not cover
 * records, that a LOADI to the status register runs and records its
 * inference on the board's first chip, and what array_board_install()
 * makes of a machine's parameters. What a test
 * program can state, the status word, the bus-parity clear, the
 * status-register LOADI and which uses stop, is in test_array_programs.c
 * and the pinned tests/array/board-coldboot.cm2t and
 * tests/array/board-high-chip-probe.cm2t.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/inference.h>

#include "array/array_tables.h"
#include "array/array_types.h"
#include "array/board.h"
#include "array/generator.h"

#include "harness.h"

/*
 * Two sections of 64 chips whose first chip is 32: section 0 holds
 * physical chips 32-95, boards 1 and 2, and section 1 physical chips
 * 96-159, boards 3 and 4. Board b's first chip is array chip 32b - 32.
 */
static const array_gen_shape_t two_sections = {
	.processors = 2048, .memory_bits = 64, .sections = 2,
	.first_chip = 32, .chip_kind = CM2_CHIP_BETA,
};

/* The chip-select value that addresses register reg of board board. */
static uint16_t
board_select(uint32_t board, uint32_t reg)
{
	return ((uint16_t)(0x1000 | board << 5 | reg));
}

/* One bundle clocking both sections, each with its own chip select. */
static cm2_bundle_t
two_section_bundle(uint8_t op, uint16_t select0, uint16_t select1)
{
	cm2_bundle_t bundle;

	bzero(&bundle, sizeof(bundle));
	bundle.clocked = 0x3;
	bundle.section[0].fields.cm_op = op;
	bundle.section[1].fields.cm_op = op;
	bundle.section[0].chip_select = select0;
	bundle.section[1].chip_select = select1;
	return (bundle);
}

/* One bundle clocking section 1 alone, with its own group. */
static cm2_bundle_t
section_1_bundle(uint8_t op, uint16_t select1)
{
	cm2_bundle_t bundle;

	bzero(&bundle, sizeof(bundle));
	bundle.clocked = 0x2;
	cm2_bundle_set_one_group(&bundle);
	bundle.section[1].fields.cm_op = op;
	bundle.section[1].chip_select = select1;
	return (bundle);
}

/* A NOP in both sections that forces a board parity error. */
static cm2_bundle_t
parity_error_bundle(void)
{
	cm2_bundle_t bundle = two_section_bundle(ARRAY_OP_NOP, 0, 0);

	bundle.section[0].fields.enc_b = ENC_B_MATRIX_PARITY_ERROR;
	bundle.section[1].fields.enc_b = ENC_B_MATRIX_PARITY_ERROR;
	return (bundle);
}

/* What a stop on the matrix board must record. */
typedef struct board_stop_case {
	const char	*name;
	cm2_bundle_t	 bundle;
	const char	*action;
	uint32_t	 chip;		/* or CM2_ARRAY_NO_CHIP */
} board_stop_case_t;

/*
 * Create a machine of a shape, issue one bundle and observe the machine,
 * which waits for the bundle to execute or stop; issued and view are
 * what the issue and the observation return. Failures name the case. On
 * success the machine stays for the caller to inspect and destroy; on
 * failure it is destroyed.
 */
static bool
run_one_bundle(test_context_t *context, const char *name,
    const array_gen_shape_t *shape, const cm2_bundle_t *bundle,
    array_gen_machine_t *machine, cm2_array_issued_t *issued,
    cm2_array_view_t *view)
{
	cm2_error_t error;
	cm2_status_t status;

	status = array_gen_machine_create(machine, shape, context->fastpaths,
	    &error);
	if (!TEST_REQUIRE(context, status == CM2_OK, "%s: machine: %s", name,
	    error.message))
		return (false);
	status = cm2_array_issue(machine->array, bundle, issued, &error);
	if (!TEST_REQUIRE(context, status == CM2_OK, "%s: issue: %s", name,
	    error.message))
		goto fail;
	status = cm2_array_observe(machine->array, CM2_ARRAY_NOW, view,
	    &error);
	if (!TEST_REQUIRE(context, status == CM2_OK, "%s: observe: %s", name,
	    error.message))
		goto fail;
	return (true);
fail:
	array_gen_machine_destroy(machine);
	return (false);
}

/*
 * Issue one bundle on a fresh machine and check the stop it draws:
 * part-unmodeled, naming the matrix board, the action and the chip, at
 * the bundle's cycle, 0.
 */
static void
check_board_stop(test_context_t *context, const board_stop_case_t *c)
{
	array_gen_machine_t machine;
	cm2_array_issued_t issued;
	cm2_array_stop_info_t stop;
	cm2_array_view_t view;
	cm2_error_t error;
	cm2_status_t status;

	if (!run_one_bundle(context, c->name, &two_sections, &c->bundle,
	    &machine, &issued, &view))
		return;
	status = cm2_array_read_stop(&view, &stop, &error);
	if (!TEST_REQUIRE(context, status == CM2_OK, "%s: no stop: %s",
	    c->name, error.message))
		goto out;

	TEST_CHECK(context, issued.may_stop, "%s: not marked may_stop",
	    c->name);
	TEST_CHECK(context, strcmp(stop.reason, "part-unmodeled") == 0 &&
	    stop.part != NULL && strcmp(stop.part, "matrix-board") == 0 &&
	    stop.action != NULL && strcmp(stop.action, c->action) == 0 &&
	    stop.chip == c->chip && stop.cycle == 0,
	    "%s: stop %s, part %s, action %s, chip %u, cycle %llu",
	    c->name, stop.reason, stop.part != NULL ? stop.part : "-",
	    stop.action != NULL ? stop.action : "-", stop.chip,
	    (unsigned long long)stop.cycle);
out:
	array_gen_machine_destroy(&machine);
}

/*
 * A READ or LOADI of a register the model does not cover stops on the
 * first chip of the addressed board, in the section that addresses it,
 * whatever the other section does; a forced board parity error stops at
 * decode, on no chip.
 */
static void
test_board_stop_names_board(test_context_t *context)
{
	const board_stop_case_t cases[] = {
		{ "configuration EEPROM read in section 1",
		    two_section_bundle(ARRAY_OP_READ, board_select(4, 1),
		    board_select(4, 1)), "read board register", 96 },
		{ "register 31 LOADI in section 0 beside a status LOADI",
		    two_section_bundle(ARRAY_OP_LOADI, board_select(1, 31),
		    board_select(3, 0)), "loadi board register", 0 },
		{ "register 31 read in section 1 beside a status read",
		    two_section_bundle(ARRAY_OP_READ, board_select(2, 0),
		    board_select(3, 31)), "read board register", 64 },
		{ "bus-parity clear read in section 0",
		    two_section_bundle(ARRAY_OP_READ, board_select(2, 2), 0),
		    "read board register", 32 },
		{ "forced board parity error", parity_error_bundle(),
		    "matrix-parity-error", CM2_ARRAY_NO_CHIP },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++)
		check_board_stop(context, &cases[i]);
}

/*
 * A LOADI to register 0, the status register, changes nothing on the
 * board and does not stop (inference board-status-loadi): with each
 * section addressing its own board's register 0, the bundle executes
 * and the inference is recorded at its cycle, 0.
 */
static void
test_board_status_loadi_runs(test_context_t *context)
{
	const cm2_bundle_t loadi = two_section_bundle(ARRAY_OP_LOADI,
	    board_select(1, 0), board_select(3, 0));
	array_gen_machine_t machine;
	cm2_array_issued_t issued;
	cm2_array_view_t view;
	uint64_t cycle;

	if (!run_one_bundle(context, "status-register LOADI", &two_sections,
	    &loadi, &machine, &issued, &view))
		return;
	TEST_CHECK(context, cm2_array_run_state(machine.array) ==
	    CM2_ARRAY_RUNNING, "the status-register LOADI stopped");
	TEST_CHECK(context, array_gen_exercised(&machine,
	    CM2_INFERENCE_BOARD_STATUS_LOADI, &cycle) && cycle == 0,
	    "board-status-loadi was not recorded at cycle 0");
	array_gen_machine_destroy(&machine);
}

/*
 * The board records board-status-loadi on its first chip: in strict
 * mode a status-register LOADI clocked in section 1 alone, to board 3,
 * stops as strict-inference on array chip 64.
 */
static void
test_board_status_loadi_strict(test_context_t *context)
{
	const cm2_bundle_t loadi = section_1_bundle(ARRAY_OP_LOADI,
	    board_select(3, 0));
	array_gen_shape_t strict_sections = two_sections;
	array_gen_machine_t machine;
	cm2_array_issued_t issued;
	cm2_array_stop_info_t stop;
	cm2_array_view_t view;
	const char *stop_inference;
	cm2_error_t error;
	cm2_status_t status;

	strict_sections.strict = true;
	if (!run_one_bundle(context, "strict status-register LOADI",
	    &strict_sections, &loadi, &machine, &issued, &view))
		return;
	status = cm2_array_read_stop(&view, &stop, &error);
	if (!TEST_REQUIRE(context, status == CM2_OK, "no stop: %s",
	    error.message))
		goto out;

	stop_inference = "-";
	if (stop.inference != CM2_INFERENCE_NONE)
		stop_inference = cm2_inference_info(stop.inference)->name;
	TEST_CHECK(context, strcmp(stop.reason, "strict-inference") == 0 &&
	    stop.inference == CM2_INFERENCE_BOARD_STATUS_LOADI &&
	    stop.chip == 64 && stop.cycle == 0,
	    "stop %s, inference %s, chip %u, cycle %llu", stop.reason,
	    stop_inference, stop.chip, (unsigned long long)stop.cycle);
out:
	array_gen_machine_destroy(&machine);
}

/*
 * array_board_install() makes the board a modeled part with the given
 * structure as its configuration and self, and the status word's
 * memory-part code follows the memory size (manual 5.8).
 */
static void
test_board_install(test_context_t *context)
{
	static const struct {
		uint32_t	memory_bits;
		uint16_t	status;
	} sizes[] = {
		{ 64, 0x0000 }, { 65536, 0x1000 }, { 131072, 0x0000 },
		{ 262144, 0x2000 }, { 1048576, 0x4000 },
	};

	for (size_t i = 0; i < CM2_NITEMS(sizes); i++) {
		cm2_array_params_t params;
		array_board_t board = { .status = 0xffff };

		bzero(&params, sizeof(params));
		params.memory_bits = sizes[i].memory_bits;
		array_board_install(&params, &board);
		TEST_CHECK(context, board.status == sizes[i].status,
		    "%u bits: status 0x%04x", sizes[i].memory_bits,
		    board.status);
		TEST_CHECK(context, params.part_state[
		    CM2_ARRAY_PART_MATRIX_BOARD] == CM2_ARRAY_PART_MODELED &&
		    params.part_ops[CM2_ARRAY_PART_MATRIX_BOARD] != NULL &&
		    params.part_config[CM2_ARRAY_PART_MATRIX_BOARD] == &board &&
		    params.part_self[CM2_ARRAY_PART_MATRIX_BOARD] == &board,
		    "%u bits: the part is not installed", sizes[i].memory_bits);
	}
}

static const test_case_t cases[] = {
	TEST_CASE(test_board_stop_names_board),
	TEST_CASE(test_board_status_loadi_runs),
	TEST_CASE(test_board_status_loadi_strict),
	TEST_CASE(test_board_install),
};

int
main(void)
{
	return (test_main("array_board", cases, CM2_NITEMS(cases)));
}

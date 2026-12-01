/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The router model against TMC's router component testers
 * (docs/design-router.md 11.3), each run as the tester runs it on a
 * machine of two chips of each kind, its expected values read at run
 * time from the user's copy of CMSS 6.1 tape 2. CM2_CMSS61_OPTIONAL_DIR
 * names the extracted tape directory; without it every case that reads
 * a tester is skipped with a message. Nothing of the testers is written
 * here: the tests hold the bundle sequences, which this comment and each
 * case's describe in our words, and read every list the testers keep.
 *
 * The heart tester, diagnostics/router/component/f6101/heart-tester.lisp
 * on tape 2, SHA-256
 * 7e07058cd49903276970330e516ec3983af76b09460d5f6975b7dcd37d8cd623
 * (research survey 40, the input table), has four tests:
 *
 * - the forward switch test: twelve valve and merge settings, each after
 *   a flush, then 32 steps of a cube-in load on even steps, a ROUTE, a
 *   LOADA, a read of heart-out (register 28) and of cube-out (register
 *   26), against the heart-out and cube-out lists TMC recorded for each
 *   kind (HEART-SWITCH-FORWARD-TESTER);
 * - the backward switch test: the same settings running backward, 22
 *   steps of a cube-in load, a LOADB loading R, a LOADA with BSEL
 *   loading B from the route bus, a ROUTE and the register reads, against
 *   the heart-out, cube-out and delivered lists
 *   (HEART-SWITCH-BACKWARD-TESTER);
 * - the hold-merge test: per pattern, 25 ROUTEs alternating a hold word
 *   and a store word, the last at cycle 61, then the twelve dimension
 *   registers read back against the pattern's value; then the
 *   desperation patterns, then every wire bad (HEART-HOLD-TESTER);
 * - the column test: for each dimension, alternating words through the
 *   heart, every other column set to valve, then a ROUTE at cycle 2d + 1
 *   that only column d decides (HEART-COLUMN-TESTER).
 *
 * The ejector tester, diagnostics/router/component/f6101/ejector-tester.lisp
 * on tape 2, SHA-256
 * 793f1fdcac34e6a177fc38a58c759d484b5d40a2c69918341183b1a56640676c
 * (research survey 49, the input table), writes heart-out and deliver-p
 * with a RUG write of register 28, issues four ROUTEs and reads the
 * route bus through a LOADA with BSEL, in three tests: the cell
 * addresses swapped pairwise with a 1 and a 0 sent through one row
 * (TEST-EJECTOR-NON-OVERLAP), every row naming processor 0
 * (TEST-EJECTOR-OVERLAP), and deliver-p set in one row alone
 * (TEST-EJECTOR-DELIVER-P). Its patterns and expected values are
 * computed by its loops, which the cases restate, so they read nothing
 * from the file and run whether CM2_CMSS61_OPTIONAL_DIR is set or not; a
 * check it does not make, one ROUTE short of its four, completes it.
 *
 * The other testers of the component suite on tape 2
 * (router-component-tests.lisp), each case naming its file and SHA-256:
 *
 * - the grant tester: requests from processors 0 up under every inject-p
 *   value, the grant read through flag 6 and register 1 read back;
 * - the injector tester: injected bits read in the input-end parity unit;
 * - the snarfifier tester: the cell addresses latched from alternating
 *   bits, and the zero detectors under each check code with
 *   latch-deliver and latch-empty-p, and with one row's eject-p clear;
 * - the match-box tester: latch message-present setting every box, and
 *   the boxes after each heart-out word from 0 to 63 against the
 *   tester's simulation of the location tables of
 *   defs/beta/f6101/constant.lisp, read at run time;
 * - the function-box tester: two-row combinations under every function
 *   after each of the match-box tester's heart-out sequences, read at
 *   run time, and all-row combinations, the result in the buffer word of
 *   the ROUTE right after each heart-out write;
 * - the message-parity tester: backward message-present latched by code
 *   7, forward generation, the select and the check, and an induced
 *   message-parity error in each row.
 *
 * Only the match-box and function-box cases read lists, so they alone
 * need CM2_CMSS61_OPTIONAL_DIR. The backward router tester is not run:
 * its tests sit in a block comment, its trace-restoring functions are
 * not on tape 2, and the component suite does not list it.
 *
 * The testers' instruction words are issued as they give them: ROUTE's
 * fields after GENERATE-ROUTE-INSTRUCTION (cycle 62, check either, xor
 * 15, snarf 0 and odd 1 unless named), RUG's after
 * GENERATE-RUG-INSTRUCTION (paris/hardware/common/f6101/
 * common-ucode-interface.lisp). Every chip runs in parity mode, as the
 * tester writes its buffers. What lies outside the router is done
 * directly, each a stand-in named where it is used: memory words are
 * written into the machine, a register write loads A first and writes
 * from it, the logical AND that masks heart-out is its LOADB, LOADA and
 * STORE with no write, the delivered word is read from B rather than
 * from the memory its STORE writes, and a flag or register the testers
 * copy to memory to compare is read where the copy starts. Helpers whose
 * definitions are not on tape 2 (SET-MESSAGE-P, SETUP-EMPTYP-BY-CHIP-TYPE,
 * SETUP-INJECT-P-BY-CHIP-TYPE) are restated from their names and the
 * comments of their callers, each where it is used.
 *
 * A mismatch is a finding about the model's reading of the chip, which
 * design-router.md 11.3 says is resolved in the design first, never by
 * tuning the model to the list.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/assets.h>
#include <cm2/bundle.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/sha256.h>

#include "array/array_tables.h"
#include "array/array_types.h"
#include "array/generator.h"
#include "support/lisp_list.h"

#include "harness.h"

/* The heart tester below CM2_CMSS61_OPTIONAL_DIR, and its SHA-256. */
#define HEART_TESTER	"diagnostics/router/component/f6101/heart-tester.lisp"
#define HEART_TESTER_SHA256 \
	"7e07058cd49903276970330e516ec3983af76b09460d5f6975b7dcd37d8cd623"

#define DIMENSIONS		12
#define CHIPS			2
#define FORWARD_STEPS		32
#define BACKWARD_STEPS		22
#define FORWARD_CYCLE_MODULUS	38	/* the forward steps' cycle 2t mod 38 */
#define NO_SWITCH		0x3fff	/* RESET-HEART: no valve, no merge */
#define CYCLE_ALL_DECIDE	61	/* every column decides (6.7) */
#define MISMATCHES_SHOWN	4
#define CHIP_PROCESSORS		16
#define EJECTOR_ROWS		6	/* the tester's rows, a Boxer's */
#define TESTER_ROUTES		4	/* the tester's ROUTEs per send */
#define HEART_WIDTH		(2 * DIMENSIONS)	/* columns */
#define PARITY_SLICES		2	/* the message-parity tester's slices */

/* The RUG operations of GENERATE-RUG-INSTRUCTION, in INSTR<2:0>. */
#define RUG_WRITE_A		2
#define RUG_READ_A		3
#define RUG_CUBE		7

/* The router's RUG registers the testers use (design-router.md 5.4). */
#define REG_EMPTY		0
#define REG_REQUEST		1
#define REG_MATCH_BOX		2
#define REG_DIMENSION_0		3
#define REG_CELL_ADDRESS_0	15
#define REG_CELL_ADDRESS_1	16
#define REG_MESSAGE_PRESENT	20
#define REG_ROUTER_MODE		23
#define REG_BAD_WIRES		24
#define REG_PARITY_ERRORS	25
#define REG_CUBE_OUT		26
#define REG_HEART		28

/* The fields of register 23 the testers deposit (BETA p. 17). */
#define MODE_FOP_MASK		0x3	/* bits 1:0 */
#define MODE_INJECT_SHIFT	3	/* inject-p, I bits */

/*
 * The chips' error register (RUG 19): Error-Enable in bit 1, and the error
 * code one bit per code from bit 10, the router's message parity being
 * code 0 (src/array/rug.c).
 */
#define ERROR_ENABLE		0x0002
#define ERROR_CODE_SHIFT	10
#define ERROR_CODE_MASK		0x3f
#define ERROR_MESSAGE_PARITY	0x01	/* in the code field */

/*
 * The check codes and the STORE's parity commands by TMC's names
 * (router-utils.sbin4; research survey 40, findings 5 and 7).
 */
enum {
	CHECK_NEITHER = 0,
	CHECK_ZERO = 1,
	CHECK_ONE = 2,
	CHECK_EITHER = 3
};
enum {
	PARITY_NOP = 0,
	PARITY_CLEAR_FWD = 1,
	PARITY_CLEAR_BWD = 2,
	PARITY_SELECT_FWD = 3,
	PARITY_ENABLE_ERROR_FWD = 5,
	PARITY_CLEAR_FWD_LATCH_MSGP_BWD = 7
};

/*
 * The memory rows the tests use; each holds one word per chip. A ROUTE
 * takes its message bits from one half of its buffer word and writes
 * the router output into the other, under WE-CNTL 2, as EXECUTE-ROUTE
 * issues it (paris/hardware/common/f6101/execute-nano-instr.lisp): odd
 * 0 reads the bottom half and writes the top, odd 1 the reverse
 * (msg-parity-tester.lisp, the comments on its ROUTEs). Those writes
 * never reach what a later ROUTE reads, because every case routes each
 * row with one odd value only, so no ROUTE reads the half that an
 * earlier ROUTE of its case wrote.
 */
enum {
	ROW_ZERO_ROUTE = 0,	/* the flushes' buffer word, 0 */
	ROW_ZERO,		/* the LOADAs' word, 0 */
	ROW_SCRATCH,		/* the register reads' and the AND's word */
	ROW_STORE,		/* the hold-merge and column store word */
	ROW_HOLD,		/* the hold-merge and column hold word */
	ROW_ONES,		/* the snarfifier tester's word of ones */
	ROW_REQUEST,		/* the grant and injector requests */
	ROW_INJECT_TEMPORARY,	/* the injector tester's temporary word */
	ROW_INJECT,		/* the injector tester's data word */
	ROW_SPARE,		/* a buffer word of ROUTEs no case reads */
	ROW_BUFFER,		/* the forward buffer words, then */
	ROW_CUBE = ROW_BUFFER + 16,	/* the cube-in words, then */
	ROW_SOURCE = ROW_CUBE + 16,	/* the backward processor words */
	ROW_COUNT = ROW_SOURCE + 16
};

/* A chip kind and the values the testers write for it. */
typedef struct tester_kind {
	cm2_chip_kind_t	kind;
	const char	*name;		/* cm2's name for the kind */
	/* The kind as TMC's Lisp parameter names spell it. */
	const char	*list_name;
	uint32_t	rows;		/* B */
	uint32_t	combining;	/* K */
	uint32_t	injectors;	/* I */
	uint32_t	boxes;		/* M */
	uint16_t	mode;		/* ROUTER-INIT-CODE's register 23 */
	uint32_t	desperate_shift; /* register 23's desperation field */
	uint32_t	desperate_width;
	uint16_t	deliver_all;	/* register 28, every row delivering */
} tester_kind_t;

/*
 * The kinds' counts B, K, I and M (defs/beta/f6101/constant.lisp on
 * tape 2), ROUTER-INIT-CODE's register 23 and the desperation field
 * SET-DESPERATION-ROUTE deposits into it (heart-tester.lisp;
 * design-router.md 5.4), and the register 28 value the backward test
 * writes to make every combining row deliver.
 */
static const tester_kind_t kinds[] = {
	{ CM2_CHIP_BETA, "beta", "eunuch", 5, 4, 4, 6, 0x0878, 7, 5,
	    0x0f << 5 },
	{ CM2_CHIP_BOXER, "boxer", "boxer", 7, 6, 6, 15, 0x81f8, 9, 7,
	    0x3f << 7 },
};

/*
 * The lists a heart switch test needs, read with their shapes: the
 * settings, the input words and, per kind, the expected lists, which must
 * hold one list of steps per setting.
 */
typedef struct switch_lists {
	lisp_list_t	settings;	/* per pattern, 12 dimension values */
	lisp_list_t	words;		/* buffer or processor words */
	lisp_list_t	cubes;		/* cube-in words */
	lisp_list_t	want[3];	/* heart-out, cube-out, delivered */
} switch_lists_t;

/*
 * One hold-merge pattern, decoded from the tester's positional lists:
 * (store hold expected) and (desperate store hold expected).
 */
typedef struct hold_pattern {
	uint16_t	desperate;	/* register 23's desperation bits */
	uint16_t	store;		/* the store word, the address bits */
	uint16_t	hold;		/* the hold word, the present bits */
	uint16_t	want;		/* every dimension register after */
} hold_pattern_t;

/* What a switch test reads after a step, per chip. */
typedef struct step_sample {
	uint16_t	heart_out[CHIPS];	/* under the kind's row mask */
	uint16_t	cube_out[CHIPS];
} step_sample_t;

/* A tester's file, read and checked once for every case and set. */
typedef struct tester_file {
	const char	*path;		/* below CM2_CMSS61_OPTIONAL_DIR */
	const char	*sha256;
	bool		tried;
	bool		loaded;
	cm2_input_t	input;
} tester_file_t;

static tester_file_t heart = {
	.path = HEART_TESTER, .sha256 = HEART_TESTER_SHA256,
};

/*
 * The match-box tester, whose heart-out sequences the function-box tester
 * runs, and the Beta definitions, whose match-box location tables both
 * testers' simulations read (research survey 40, the input table).
 */
static tester_file_t match_box_file = {
	.path = "diagnostics/router/component/f6101/match-box-tester.lisp",
	.sha256 =
	    "346834e3a535470b900b082bf48f2bd9c67e0171771508838a64bf6fd52955ce",
};
static tester_file_t constants_file = {
	.path = "defs/beta/f6101/constant.lisp",
	.sha256 =
	    "619ac63dcf3684007014acf27bcc155143fc2eafbb06ea40d101aa1bb690ff39",
};

static uint16_t	route_word(uint32_t cycle, bool odd);
static uint16_t	rug_word(uint32_t op, uint32_t reg);
static bool	load_tester(test_context_t *context, tester_file_t *tester);
static bool	read_tester_list(test_context_t *context,
		    const tester_file_t *tester, const char *name,
		    const size_t *inner, size_t inner_levels,
		    lisp_list_t *list);
static bool	read_list(test_context_t *context, const char *name,
		    const size_t *inner, size_t inner_levels,
		    lisp_list_t *list);
static bool	open_kind(test_context_t *context,
		    array_gen_machine_t *machine, const tester_kind_t *k);
static bool	issue(test_context_t *context, array_gen_machine_t *machine,
		    uint8_t op, uint16_t instr, uint32_t row);
static void	put_word(array_gen_machine_t *machine, uint32_t row,
		    uint16_t word);
static uint16_t	plane(array_gen_machine_t *machine, cm2_array_plane_t which,
		    uint32_t chip);
static bool	write_register(test_context_t *context,
		    array_gen_machine_t *machine, uint32_t reg, uint16_t value);
static bool	read_register(test_context_t *context,
		    array_gen_machine_t *machine, uint32_t reg,
		    uint16_t value[CHIPS]);
static bool	reset_heart(test_context_t *context,
		    array_gen_machine_t *machine, const uint16_t *settings);
static uint16_t	router_mode(const tester_kind_t *k, uint32_t desperate,
		    bool backward);
static bool	logical_and(test_context_t *context,
		    array_gen_machine_t *machine);
static bool	open_switch(test_context_t *context,
		    const tester_kind_t *k, const char *words_name,
		    const char *const want_names[3], size_t steps,
		    uint32_t words_row, array_gen_machine_t *machine,
		    switch_lists_t *lists);
static bool	set_up_forward(test_context_t *context,
		    array_gen_machine_t *machine, const tester_kind_t *k);
static bool	route_and_loada(test_context_t *context,
		    array_gen_machine_t *machine, uint32_t cycle, uint32_t row);
static bool	pump(test_context_t *context, array_gen_machine_t *machine,
		    uint32_t routes, uint32_t first_row, uint32_t second_row);
static bool	sample_step(test_context_t *context,
		    array_gen_machine_t *machine, const tester_kind_t *k,
		    step_sample_t *sample);
static bool	set_up_backward(test_context_t *context,
		    array_gen_machine_t *machine, const tester_kind_t *k);
static bool	flush_backward(test_context_t *context,
		    array_gen_machine_t *machine);
static bool	backward_step(test_context_t *context,
		    array_gen_machine_t *machine, uint32_t cube_row,
		    uint32_t source_row, uint16_t delivered[CHIPS]);
static hold_pattern_t	hold_pattern_at(const lisp_list_t *list, size_t i,
			    bool desperate);
static void	compare(test_context_t *context, const char *what,
		    const tester_kind_t *k, size_t pattern, const char *unit,
		    size_t at, const uint16_t got[CHIPS], uint16_t want,
		    uint32_t *mismatches);
static void	report(test_context_t *context, const char *test,
		    const tester_kind_t *k, uint32_t checked,
		    uint32_t mismatches);
static void	free_switch_lists(switch_lists_t *lists);
static bool	read_switch_lists(test_context_t *context,
		    const tester_kind_t *k, const char *words_name,
		    const char *const want_names[3], size_t steps,
		    switch_lists_t *lists);
static void	run_forward_switch(test_context_t *context,
		    const tester_kind_t *k);
static void	run_backward_switch(test_context_t *context,
		    const tester_kind_t *k);
static bool	run_hold_pattern(test_context_t *context,
		    array_gen_machine_t *machine, const tester_kind_t *k,
		    size_t pattern, const hold_pattern_t *hp, uint32_t *checked,
		    uint32_t *mismatches);
static void	run_hold(test_context_t *context, const tester_kind_t *k,
		    const lisp_list_t *hold, const lisp_list_t *desperate,
		    const size_t runs[2]);
static void	run_column(test_context_t *context, const tester_kind_t *k);
static void	test_forward_switch(test_context_t *context);
static void	test_backward_switch(test_context_t *context);
static void	test_hold_merge(test_context_t *context);
static void	test_column(test_context_t *context);
static void	test_reader(test_context_t *context);
static void	test_reader_bound(test_context_t *context);

/* A ROUTE word of GENERATE-ROUTE-INSTRUCTION's defaults but cycle and odd. */
static uint16_t
route_word(uint32_t cycle, bool odd)
{
	uint16_t instr = 0;

	instr = instr_put(instr, INSTR_ROUTE_CYCLE, (uint16_t)cycle);
	instr = instr_put(instr, INSTR_ROUTE_CHECK, 3);
	instr = instr_put(instr, INSTR_ROUTE_XOR, 15);
	instr = instr_put(instr, INSTR_ROUTE_SNARF, 0);
	return (instr_put(instr, INSTR_ROUTE_ODD, odd ? 1 : 0));
}

/* A RUG word of GENERATE-RUG-INSTRUCTION: the register, and op in 2:0. */
static uint16_t
rug_word(uint32_t op, uint32_t reg)
{
	return ((uint16_t)(reg << 4 | op));
}

/*
 * Read a tester's file once and check its SHA-256; false, after one
 * message, when CM2_CMSS61_OPTIONAL_DIR is unset or the file cannot be
 * used.
 */
static bool
load_tester(test_context_t *context, tester_file_t *tester)
{
	cm2_input_request_t request = {
		.role = CM2_INPUT_RECORDED,
		.max_bytes = LISP_LIST_FILE_MAX_BYTES,
		.fastpaths = cm2_fastpath_set_default(),
	};
	const char *dir = getenv("CM2_CMSS61_OPTIONAL_DIR");
	char path[4096], hex[CM2_SHA256_HEX_SIZE];
	cm2_error_t error = { 0 };
	cm2_status_t status;
	int length;

	if (tester->tried)
		return (tester->loaded);
	tester->tried = true;
	if (dir == NULL || dir[0] == '\0') {
		printf("router_testers: the cases of %s skipped: "
		    "CM2_CMSS61_OPTIONAL_DIR is not set\n", tester->path);
		return (false);
	}
	length = snprintf(path, sizeof(path), "%s/%s", dir, tester->path);
	if (!TEST_REQUIRE(context, length >= 0 && length < (int)sizeof(path),
	    "CM2_CMSS61_OPTIONAL_DIR is too long"))
		return (false);
	status = cm2_input_load(path, &request, &tester->input, &error);
	if (!TEST_REQUIRE_STATUS(context, status, CM2_OK, &error))
		return (false);
	cm2_sha256_format_hex(&tester->input.identity.digest, hex);
	if (!TEST_REQUIRE(context, strcmp(hex, tester->sha256) == 0,
	    "%s has SHA-256 %s; the tests are written for %s", tester->path,
	    hex, tester->sha256)) {
		cm2_input_free(&tester->input);
		return (false);
	}
	tester->loaded = true;
	return (true);
}

/* One list of a loaded tester's file, of the shape inner gives. */
static bool
read_tester_list(test_context_t *context, const tester_file_t *tester,
    const char *name, const size_t *inner, size_t inner_levels,
    lisp_list_t *list)
{
	cm2_error_t error = { 0 };

	return (TEST_REQUIRE_STATUS(context, lisp_parameter(
	    (const char *)tester->input.bytes, tester->input.identity.size,
	    name, inner, inner_levels, list, &error), CM2_OK, &error));
}

/* One list of the heart tester, of the shape inner gives. */
static bool
read_list(test_context_t *context, const char *name, const size_t *inner,
    size_t inner_levels, lisp_list_t *list)
{
	return (read_tester_list(context, &heart, name, inner, inner_levels,
	    list));
}

/*
 * A machine of two chips of a kind, every chip in parity mode with
 * Which-Dims-Send 19 and Which-Dims-Receive 31, as SET-CUBE-CONTROL
 * leaves it, and every memory row 0.
 */
static bool
open_kind(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k)
{
	array_gen_shape_t shape = {
		.processors = CHIPS * 16, .memory_bits = 64, .sections = 1,
		.first_chip = 0, .chip_kind = k->kind,
	};
	cm2_error_t error = { 0 };

	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create(machine,
	    &shape, context->fastpaths, &error), CM2_OK, &error))
		return (false);
	for (uint32_t chip = 0; chip < CHIPS; chip++) {
		cm2_array_item_t item = { .kind = CM2_ARRAY_ITEM_CHIP,
		    .chip = chip };

		item.field = CM2_ARRAY_CHIP_PARITY_P;
		(void)cm2_array_restore(machine->array, &item, 1, NULL);
		item.field = CM2_ARRAY_CHIP_WDS;
		(void)cm2_array_restore(machine->array, &item, 19, NULL);
		item.field = CM2_ARRAY_CHIP_WDR;
		(void)cm2_array_restore(machine->array, &item, 31, NULL);
	}
	for (uint32_t row = 0; row < ROW_COUNT; row++)
		put_word(machine, row, 0);
	return (true);
}

/*
 * Issue one bundle of the machine's one section, op and instr at memory
 * row, and execute it; a stop fails the case. A ROUTE writes the router
 * output into the half of the word odd names, under WE-CNTL 2, as
 * EXECUTE-ROUTE issues it (paris/hardware/common/f6101/
 * execute-nano-instr.lisp); no other bundle writes memory.
 */
static bool
issue(test_context_t *context, array_gen_machine_t *machine, uint8_t op,
    uint16_t instr, uint32_t row)
{
	cm2_array_stop_info_t stop = { .reason = "none" };
	cm2_array_issued_t issued;
	cm2_array_view_t view;
	cm2_error_t error = { 0 };
	cm2_bundle_t bundle;

	bzero(&bundle, sizeof(bundle));
	bundle.clocked = 1;
	bundle.section[0].fields.cm_op = op;
	bundle.section[0].fields.instr = instr;
	bundle.section[0].fields.maddr = row;
	if (op == ARRAY_OP_ROUTE) {
		bundle.section[0].fields.odd =
		    (uint8_t)instr_get(instr, INSTR_ROUTE_ODD);
		bundle.section[0].fields.we_cntl = 2;
	}
	cm2_bundle_set_one_group(&bundle);
	if (!TEST_REQUIRE_STATUS(context, cm2_array_issue(machine->array,
	    &bundle, &issued, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, cm2_array_observe(machine->array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error))
		return (false);
	(void)cm2_array_read_stop(&view, &stop, NULL);
	return (TEST_REQUIRE(context, strcmp(stop.reason, "none") == 0,
	    "opcode %u, INSTR 0x%04x stopped with %s (part %s, action %s)",
	    op, instr, stop.reason, stop.part != NULL ? stop.part : "none",
	    stop.action != NULL ? stop.action : "none"));
}

/*
 * Write word into row of every chip, with the check bits parity mode
 * stores, standing in for the tester's slice writes.
 */
static void
put_word(array_gen_machine_t *machine, uint32_t row, uint16_t word)
{
	for (uint32_t chip = 0; chip < CHIPS; chip++) {
		cm2_array_item_t item = {
			.kind = CM2_ARRAY_ITEM_MEMORY,
			.field = CM2_ARRAY_MEMORY_DATA, .chip = chip,
			.row = row,
		};

		(void)cm2_array_restore(machine->array, &item, word, NULL);
		item.field = CM2_ARRAY_MEMORY_CHECK;
		(void)cm2_array_restore(machine->array, &item,
		    ecc_mode_check_bits(word, true), NULL);
	}
}

static uint16_t
plane(array_gen_machine_t *machine, cm2_array_plane_t which, uint32_t chip)
{
	cm2_array_item_t item = {
		.kind = CM2_ARRAY_ITEM_PLANE, .field = (uint32_t)which,
		.chip = chip,
	};
	cm2_array_view_t view;
	uint64_t value = UINT64_MAX;

	if (cm2_array_observe(machine->array, CM2_ARRAY_NOW, &view,
	    NULL) == CM2_OK)
		(void)cm2_array_read(&view, &item, &value, NULL);
	return ((uint16_t)value);
}

/*
 * Write a router register of every chip: A takes value, as the tester's
 * load from memory leaves it, and a RUG write from A moves it.
 */
static bool
write_register(test_context_t *context, array_gen_machine_t *machine,
    uint32_t reg, uint16_t value)
{
	for (uint32_t chip = 0; chip < CHIPS; chip++) {
		cm2_array_item_t item = {
			.kind = CM2_ARRAY_ITEM_PLANE,
			.field = CM2_ARRAY_PLANE_A, .chip = chip,
		};

		(void)cm2_array_restore(machine->array, &item, value, NULL);
	}
	return (issue(context, machine, ARRAY_OP_RUG,
	    rug_word(RUG_WRITE_A, reg), ROW_SCRATCH));
}

/* Read a register of every chip into A, as READ-RUG does. */
static bool
read_register(test_context_t *context, array_gen_machine_t *machine,
    uint32_t reg, uint16_t value[CHIPS])
{
	if (!issue(context, machine, ARRAY_OP_RUG, rug_word(RUG_READ_A, reg),
	    ROW_SCRATCH))
		return (false);
	for (uint32_t chip = 0; chip < CHIPS; chip++)
		value[chip] = plane(machine, CM2_ARRAY_PLANE_A, chip);
	return (true);
}

/* RESET-HEART: the twelve dimension registers from settings. */
static bool
reset_heart(test_context_t *context, array_gen_machine_t *machine,
    const uint16_t *settings)
{
	for (uint32_t d = 0; d < DIMENSIONS; d++) {
		if (!write_register(context, machine, REG_DIMENSION_0 + d,
		    settings != NULL ? settings[d] : NO_SWITCH))
			return (false);
	}
	return (true);
}

/*
 * Register 23 as SET-DESPERATION-ROUTE writes it: ROUTER-INIT-CODE's
 * value with the desperation field replaced and the backward bit, bit 2.
 */
static uint16_t
router_mode(const tester_kind_t *k, uint32_t desperate, bool backward)
{
	uint32_t field = ((1U << k->desperate_width) - 1) <<
	    k->desperate_shift;
	uint32_t mode = ((uint32_t)k->mode & ~field) |
	    (desperate << k->desperate_shift & field);

	return ((uint16_t)(mode | (backward ? 1U << 2 : 0)));
}

/*
 * The logical AND that masks the heart-out word in memory, as its LOADB,
 * LOADA and STORE; its STORE, with CUBE field 0, is the first STORE
 * after the step's ROUTE.
 */
static bool
logical_and(test_context_t *context, array_gen_machine_t *machine)
{
	if (!issue(context, machine, ARRAY_OP_LOADB, 0, ROW_SCRATCH))
		return (false);
	if (!issue(context, machine, ARRAY_OP_LOADA, 0, ROW_SCRATCH))
		return (false);
	return (issue(context, machine, ARRAY_OP_STORE,
	    instr_put(0, INSTR_STORE_FLAGW, 7), ROW_SCRATCH));
}

/*
 * What both switch tests start with: the lists for kind k, a machine of
 * the kind, the input words in memory from words_row and the cube-in
 * words from ROW_CUBE. On failure nothing is left to free.
 */
static bool
open_switch(test_context_t *context, const tester_kind_t *k,
    const char *words_name, const char *const want_names[3], size_t steps,
    uint32_t words_row, array_gen_machine_t *machine, switch_lists_t *lists)
{
	if (!read_switch_lists(context, k, words_name, want_names, steps,
	    lists) || !open_kind(context, machine, k)) {
		free_switch_lists(lists);
		return (false);
	}
	for (size_t i = 0; i < lists->words.outer; i++)
		put_word(machine, words_row + (uint32_t)i,
		    lisp_list_at(&lists->words, i, 0));
	for (size_t i = 0; i < lists->cubes.outer; i++)
		put_word(machine, ROW_CUBE + (uint32_t)i,
		    lisp_list_at(&lists->cubes, i, 0));
	return (true);
}

/*
 * The forward tests' set-up:
 every buffer full (register 0 empty-p 0),
 * no match box, no bad wire, and register 23 as ROUTER-INIT-CODE leaves
 * it, forward and without desperation.
 */
static bool
set_up_forward(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k)
{
	if (!write_register(context, machine, REG_EMPTY, 0))
		return (false);
	if (!write_register(context, machine, REG_MATCH_BOX, 0))
		return (false);
	if (!write_register(context, machine, REG_BAD_WIRES, 0))
		return (false);
	return (write_register(context, machine, REG_ROUTER_MODE,
	    router_mode(k, 0, false)));
}

/* A forward ROUTE at cycle on the buffer word at row, then its LOADA. */
static bool
route_and_loada(test_context_t *context, array_gen_machine_t *machine,
    uint32_t cycle, uint32_t row)
{
	if (!issue(context, machine, ARRAY_OP_ROUTE, route_word(cycle, false),
	    row))
		return (false);
	return (issue(context, machine, ARRAY_OP_LOADA, 0, ROW_ZERO));
}

/*
 * routes ROUTEs at cycle 62, each with its LOADA, reading the buffer
 * words at first_row and second_row in turn, first_row first: the
 * testers' flushes and the hold-merge and column tests' pumping.
 */
static bool
pump(test_context_t *context, array_gen_machine_t *machine, uint32_t routes,
    uint32_t first_row, uint32_t second_row)
{
	for (uint32_t i = 0; i < routes; i++) {
		if (!route_and_loada(context, machine, 62, i % 2 == 0 ?
		    first_row : second_row))
			return (false);
	}
	return (true);
}

/*
 * What a switch test reads after a step: heart-out (register 28) under
 * the kind's row mask, then the logical AND that masks it in the
 * tester's memory, then cube-out (register 26), which the AND's STORE
 * latched.
 */
static bool
sample_step(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, step_sample_t *sample)
{
	if (!read_register(context, machine, REG_HEART, sample->heart_out))
		return (false);
	for (uint32_t chip = 0; chip < CHIPS; chip++)
		sample->heart_out[chip] &= (uint16_t)((1U << k->rows) - 1);
	if (!logical_and(context, machine))
		return (false);
	return (read_register(context, machine, REG_CUBE_OUT,
	    sample->cube_out));
}

/* The backward flush: 15 times a LOADB of R 0, a LOADA with BSEL, a ROUTE. */
static bool
flush_backward(test_context_t *context, array_gen_machine_t *machine)
{
	uint16_t loada_bsel = instr_put(instr_put(0, INSTR_LOADA_FLAGR, 7),
	    INSTR_LOADA_BSEL, 1);

	for (int i = 0; i < DIMENSIONS + 3; i++) {
		if (!issue(context, machine, ARRAY_OP_LOADB, 0, ROW_ZERO))
			return (false);
		if (!issue(context, machine, ARRAY_OP_LOADA, loada_bsel,
		    ROW_ZERO))
			return (false);
		if (!issue(context, machine, ARRAY_OP_ROUTE,
		    route_word(62, false), ROW_ZERO_ROUTE))
			return (false);
	}
	return (true);
}

/*
 * One backward step up to its ROUTE: Cube-In from the word at cube_row,
 * a LOADB of R from the processor word at source_row, a LOADA with BSEL
 * loading B from the route bus, and the STORE that writes it, standing
 * in for the delivered word's store; delivered takes B. Then the ROUTE.
 */
static bool
backward_step(test_context_t *context, array_gen_machine_t *machine,
    uint32_t cube_row, uint32_t source_row, uint16_t delivered[CHIPS])
{
	uint16_t loada_bsel = instr_put(instr_put(0, INSTR_LOADA_FLAGR, 7),
	    INSTR_LOADA_BSEL, 1);

	if (!issue(context, machine, ARRAY_OP_RUG, rug_word(RUG_CUBE, 0),
	    cube_row))
		return (false);
	if (!issue(context, machine, ARRAY_OP_LOADB, 0, source_row))
		return (false);
	if (!issue(context, machine, ARRAY_OP_LOADA, loada_bsel, ROW_SCRATCH))
		return (false);
	if (!issue(context, machine, ARRAY_OP_STORE,
	    instr_put(0, INSTR_STORE_FLAGW, 7), ROW_SCRATCH))
		return (false);
	for (uint32_t chip = 0; chip < CHIPS; chip++)
		delivered[chip] = plane(machine, CM2_ARRAY_PLANE_B, chip);
	return (issue(context, machine, ARRAY_OP_ROUTE, route_word(62, false),
	    ROW_ZERO_ROUTE));
}

/*
 * Compare every chip's value with the tester's, counting mismatches; unit
 * and at name where in the pattern the value was read (a step or a
 * dimension).
 */
static void
compare(test_context_t *context, const char *what, const tester_kind_t *k,
    size_t pattern, const char *unit, size_t at, const uint16_t got[CHIPS],
    uint16_t want, uint32_t *mismatches)
{
	for (uint32_t chip = 0; chip < CHIPS; chip++) {
		if (got[chip] == want)
			continue;
		if ((*mismatches)++ < MISMATCHES_SHOWN)
			TEST_CHECK(context, false, "%s pattern %zu %s %zu "
			    "chip %u: %s 0x%04x, the tester 0x%04x", k->name,
			    pattern, unit, at, chip, what, got[chip], want);
	}
}

static void
report(test_context_t *context, const char *test, const tester_kind_t *k,
    uint32_t checked, uint32_t mismatches)
{
	TEST_CHECK(context, mismatches == 0, "%s, %s: %u of %u values "
	    "mismatched", test, k->name, mismatches, checked);
}

static void
free_switch_lists(switch_lists_t *lists)
{
	lisp_list_free(&lists->settings);
	lisp_list_free(&lists->words);
	lisp_list_free(&lists->cubes);
	for (size_t i = 0; i < CM2_NITEMS(lists->want); i++)
		lisp_list_free(&lists->want[i]);
}

/*
 * Read the switch test lists for kind k: words_name the input words,
 * want_names the expected lists by the part of their name after the
 * kind's (NULL past the last), steps per pattern.
 * The input words go into memory rows of their own, at most 16 each.
 */
static bool
read_switch_lists(test_context_t *context, const tester_kind_t *k,
    const char *words_name, const char *const want_names[3], size_t steps,
    switch_lists_t *lists)
{
	static const size_t setting_shape[] = { DIMENSIONS };
	size_t step_shape[] = { steps };
	char name[96];

	bzero(lists, sizeof(*lists));
	if (!read_list(context, "*heart-switch-test-patterns*", setting_shape,
	    1, &lists->settings) ||
	    !read_list(context, words_name, NULL, 0, &lists->words) ||
	    !read_list(context, "*heart-switch-cube-in*", NULL, 0,
	    &lists->cubes))
		return (false);
	if (!TEST_REQUIRE(context, lists->words.outer <= 16 &&
	    lists->cubes.outer <= 16, "%zu input words and %zu cube-in words; "
	    "the tests hold 16 of each", lists->words.outer,
	    lists->cubes.outer))
		return (false);
	for (size_t i = 0; i < CM2_NITEMS(lists->want) && want_names[i] !=
	    NULL; i++) {
		(void)snprintf(name, sizeof(name), "*heart-%s-switch-%s*",
		    k->list_name, want_names[i]);
		if (!read_list(context, name, step_shape, 1, &lists->want[i]) ||
		    !TEST_REQUIRE(context, lists->want[i].outer ==
		    lists->settings.outer, "%s holds %zu patterns, the "
		    "settings %zu", name, lists->want[i].outer,
		    lists->settings.outer))
			return (false);
	}
	return (true);
}

/*
 * The forward switch test on kind k (HEART-SWITCH-FORWARD-TESTER): every
 * buffer full (register 0 empty-p 0), no match box, no bad wire, no
 * desperation; per setting, the 27 flushing ROUTEs and LOADAs on the zero
 * word, the setting, and 32 steps. Heart-out is compared under the kind's
 * row mask, as the tester's AND masks it.
 */
static void
run_forward_switch(test_context_t *context, const tester_kind_t *k)
{
	static const char *const want_names[3] = {
		"expected-heart-out",
		"expected-cube-out",
		NULL,
	};
	array_gen_machine_t machine;
	switch_lists_t lists;
	uint32_t checked = 0, mismatches = 0;
	bool ok;

	if (!open_switch(context, k, "*heart-switch-buffer-in*", want_names,
	    FORWARD_STEPS, ROW_BUFFER, &machine, &lists))
		return;
	ok = set_up_forward(context, &machine, k);
	for (size_t p = 0; ok && p < lists.settings.outer; p++) {
		const uint16_t *setting =
		    &lists.settings.values[p * DIMENSIONS];

		/* The flush, then the pattern's setting. */
		ok = reset_heart(context, &machine, NULL) &&
		    pump(context, &machine, HEART_WIDTH + 3, ROW_ZERO_ROUTE,
		    ROW_ZERO_ROUTE) &&
		    reset_heart(context, &machine, setting);
		for (size_t t = 0; ok && t < FORWARD_STEPS; t++) {
			uint32_t cube_row = ROW_CUBE +
			    (uint32_t)(t / 2 % lists.cubes.outer);
			uint32_t buffer_row = ROW_BUFFER +
			    (uint32_t)(t % lists.words.outer);
			uint32_t cycle = (uint32_t)(2 * t %
			    FORWARD_CYCLE_MODULUS);
			step_sample_t sample;

			/* Cube-In loads on even steps only. */
			if (t % 2 == 0 && !issue(context, &machine,
			    ARRAY_OP_RUG, rug_word(RUG_CUBE, 0), cube_row)) {
				ok = false;
				break;
			}
			if (!route_and_loada(context, &machine, cycle,
			    buffer_row) ||
			    !sample_step(context, &machine, k, &sample)) {
				ok = false;
				break;
			}
			compare(context, "heart-out", k, p, "step", t,
			    sample.heart_out,
			    lisp_list_at(&lists.want[0], p, t),
			    &mismatches);
			compare(context, "cube-out", k, p, "step", t,
			    sample.cube_out, lisp_list_at(&lists.want[1], p, t),
			    &mismatches);
			checked += 2 * CHIPS;
		}
	}
	if (ok)
		report(context, "forward switch test", k, checked, mismatches);
	array_gen_machine_destroy(&machine);
	free_switch_lists(&lists);
}

/*
 * The backward switch test's set-up: no match box, every buffer empty,
 * every processor requesting (register 1), every combining row
 * delivering (register 28), no bad wire, the router backward without
 * desperation, and cell address r in combining row r (registers 15 and
 * 16, as BWD-INIT writes them).
 */
static bool
set_up_backward(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k)
{
	static const struct {
		uint32_t	reg;
		uint16_t	value;
	} fixed[] = {
		{ REG_MATCH_BOX, 0 },
		{ REG_REQUEST, 0xffff },
		{ REG_BAD_WIRES, 0 },
		{ REG_CELL_ADDRESS_0, 0x3210 },
		{ REG_CELL_ADDRESS_1, 0x0054 },
	};

	for (size_t i = 0; i < CM2_NITEMS(fixed); i++) {
		if (!write_register(context, machine, fixed[i].reg,
		    fixed[i].value))
			return (false);
	}
	if (!write_register(context, machine, REG_EMPTY,
	    (uint16_t)((1U << k->rows) - 1)))
		return (false);
	if (!write_register(context, machine, REG_HEART, k->deliver_all))
		return (false);
	return (write_register(context, machine, REG_ROUTER_MODE,
	    router_mode(k, 0, true)));
}

/*
 * The backward switch test on kind k (HEART-SWITCH-BACKWARD-TESTER):
 * every buffer empty, every processor requesting (register 1), every
 * combining row delivering, cell address r in combining row r, no bad
 * wire, the router backward without desperation; per setting, the 15
 * flushing LOADBs of R 0, LOADAs with BSEL and ROUTEs, the setting, and
 * 22 steps. The delivered word is B after the step's LOADA with BSEL.
 */
static void
run_backward_switch(test_context_t *context, const tester_kind_t *k)
{
	static const char *const want_names[3] = {
		"backward-expected-heart-out",
		"backward-expected-cube-out",
		"backward-expected-out",
	};
	array_gen_machine_t machine;
	switch_lists_t lists;
	uint32_t checked = 0, mismatches = 0;
	bool ok;

	if (!open_switch(context, k, "*heart-switch-backward-in*", want_names,
	    BACKWARD_STEPS, ROW_SOURCE, &machine, &lists))
		return;
	ok = set_up_backward(context, &machine, k);
	for (size_t p = 0; ok && p < lists.settings.outer; p++) {
		const uint16_t *setting =
		    &lists.settings.values[p * DIMENSIONS];

		/* The flush, then the pattern's setting. */
		ok = reset_heart(context, &machine, NULL) &&
		    flush_backward(context, &machine) &&
		    reset_heart(context, &machine, setting);
		for (size_t t = 0; ok && t < BACKWARD_STEPS; t++) {
			uint32_t cube_row = ROW_CUBE +
			    (uint32_t)(t % lists.cubes.outer);
			uint32_t source_row = ROW_SOURCE +
			    (uint32_t)(t % lists.words.outer);
			uint16_t delivered[CHIPS];
			step_sample_t sample;

			if (!backward_step(context, &machine, cube_row,
			    source_row, delivered) ||
			    !sample_step(context, &machine, k, &sample)) {
				ok = false;
				break;
			}
			compare(context, "heart-out", k, p, "step", t,
			    sample.heart_out,
			    lisp_list_at(&lists.want[0], p, t),
			    &mismatches);
			compare(context, "cube-out", k, p, "step", t,
			    sample.cube_out, lisp_list_at(&lists.want[1], p, t),
			    &mismatches);
			compare(context, "delivered", k, p, "step", t,
			    delivered, lisp_list_at(&lists.want[2], p, t),
			    &mismatches);
			checked += 3 * CHIPS;
		}
	}
	if (ok)
		report(context, "backward switch test", k, checked, mismatches);
	array_gen_machine_destroy(&machine);
	free_switch_lists(&lists);
}

static void
test_forward_switch(test_context_t *context)
{
	if (!load_tester(context, &heart))
		return;
	for (size_t i = 0; i < CM2_NITEMS(kinds); i++)
		run_forward_switch(context, &kinds[i]);
}

static void
test_backward_switch(test_context_t *context)
{
	if (!load_tester(context, &heart))
		return;
	for (size_t i = 0; i < CM2_NITEMS(kinds); i++)
		run_backward_switch(context, &kinds[i]);
}

/*
 * Hold-merge pattern i of list, (store hold expected), or with desperate
 * (desperate store hold expected).
 */
static hold_pattern_t
hold_pattern_at(const lisp_list_t *list, size_t i, bool desperate)
{
	hold_pattern_t hp = { 0 };
	size_t k = 0;

	if (desperate)
		hp.desperate = lisp_list_at(list, i, k++);
	hp.store = lisp_list_at(list, i, k++);
	hp.hold = lisp_list_at(list, i, k++);
	hp.want = lisp_list_at(list, i, k);
	return (hp);
}

/*
 * One hold-merge pattern (HEART-HOLD-TESTER): register 23 with the
 * pattern's desperation, the store and hold words in their buffers, the
 * dimension registers reset, then 25 ROUTEs reading the hold word and
 * the store word in turn, hold first, each followed by a LOADA, the last
 * at cycle 61, at which every column decides; then the twelve dimension
 * registers read back against the pattern's value.
 */
static bool
run_hold_pattern(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, size_t pattern, const hold_pattern_t *hp,
    uint32_t *checked, uint32_t *mismatches)
{
	uint16_t value[CHIPS];

	if (!write_register(context, machine, REG_ROUTER_MODE,
	    router_mode(k, hp->desperate, false)))
		return (false);
	put_word(machine, ROW_STORE, hp->store);
	put_word(machine, ROW_HOLD, hp->hold);
	if (!reset_heart(context, machine, NULL))
		return (false);
	if (!pump(context, machine, HEART_WIDTH, ROW_HOLD, ROW_STORE))
		return (false);
	if (!route_and_loada(context, machine, CYCLE_ALL_DECIDE,
	    ROW_HOLD))
		return (false);
	for (uint32_t d = 0; d < DIMENSIONS; d++) {
		if (!read_register(context, machine, REG_DIMENSION_0 + d,
		    value))
			return (false);
		compare(context, "dimension register", k, pattern,
		    "dimension", d, value, hp->want, mismatches);
		*checked += CHIPS;
	}
	return (true);
}

/*
 * The hold-merge test on kind k: the hold patterns with no bad wire and
 * no desperation, the desperation patterns, and then every wire bad,
 * under the last pattern's desperation, with store and hold words 255,
 * which must leave every register bit set. The tester steps the two
 * kinds' lists together, so it runs as many patterns of each list as the
 * shorter kind's list holds; runs gives those counts.
 */
static void
run_hold(test_context_t *context, const tester_kind_t *k,
    const lisp_list_t *hold, const lisp_list_t *desperate,
    const size_t runs[2])
{
	array_gen_machine_t machine;
	uint32_t checked = 0, mismatches = 0;
	hold_pattern_t hp = { 0 };
	size_t pattern = 0;
	bool ok;

	if (!open_kind(context, &machine, k))
		return;
	ok = set_up_forward(context, &machine, k);
	for (size_t i = 0; ok && i < runs[0]; i++, pattern++) {
		hp = hold_pattern_at(hold, i, false);
		ok = run_hold_pattern(context, &machine, k, pattern, &hp,
		    &checked, &mismatches);
	}
	for (size_t i = 0; ok && i < runs[1]; i++, pattern++) {
		hp = hold_pattern_at(desperate, i, true);
		ok = run_hold_pattern(context, &machine, k, pattern, &hp,
		    &checked, &mismatches);
	}
	if (ok) {
		hp.store = hp.hold = 255;
		hp.want = (uint16_t)((1U << (2 * k->rows)) - 1);
		ok = write_register(context, &machine, REG_BAD_WIRES, 0xffff) &&
		    run_hold_pattern(context, &machine, k, pattern, &hp,
		    &checked, &mismatches);
	}
	if (ok)
		report(context, "hold-merge test", k, checked, mismatches);
	array_gen_machine_destroy(&machine);
}

static void
test_hold_merge(test_context_t *context)
{
	static const size_t hold_shape[] = { 3 };	/* store, hold, want */
	static const size_t desperate_shape[] = { 4 };	/* and desperate */
	lisp_list_t hold[CM2_NITEMS(kinds)], desperate[CM2_NITEMS(kinds)];
	size_t runs[2] = { SIZE_MAX, SIZE_MAX };
	bool ok = true;

	bzero(hold, sizeof(hold));
	bzero(desperate, sizeof(desperate));
	if (!load_tester(context, &heart))
		return;
	for (size_t i = 0; ok && i < CM2_NITEMS(kinds); i++) {
		char name[64];

		/* TMC capitalizes these names; they match without case. */
		(void)snprintf(name, sizeof(name),
		    "*heart-%s-hold-test-patterns*", kinds[i].list_name);
		ok = read_list(context, name, hold_shape, 1, &hold[i]);
		(void)snprintf(name, sizeof(name),
		    "*heart-%s-hold-desperate-patterns*", kinds[i].list_name);
		ok = ok && read_list(context, name, desperate_shape, 1,
		    &desperate[i]);
		if (ok) {
			if (hold[i].outer < runs[0])
				runs[0] = hold[i].outer;
			if (desperate[i].outer < runs[1])
				runs[1] = desperate[i].outer;
		}
	}
	for (size_t i = 0; ok && i < CM2_NITEMS(kinds); i++)
		run_hold(context, &kinds[i], &hold[i], &desperate[i], runs);
	for (size_t i = 0; i < CM2_NITEMS(kinds); i++) {
		lisp_list_free(&hold[i]);
		lisp_list_free(&desperate[i]);
	}
}

/*
 * The column test on kind k (HEART-COLUMN-TESTER), whose expected values
 * are in its code: for each dimension d from 11 down, the registers
 * reset, 24 ROUTEs alternating the hold word 255 and the store word 0,
 * hold first, each with its LOADA; every column but d set to valve every
 * row without merging (0x2AA on a Beta, 0x2AAA on a Boxer) and column
 * d to valve and merge every row (0); one ROUTE at cycle 2d + 1 on the
 * hold word. Column d decides, from a 0 in its S latches and a 1 in its
 * H latches, to neither valve nor merge (every register bit set); the
 * others keep their value.
 */
static void
run_column(test_context_t *context, const tester_kind_t *k)
{
	uint16_t others = k->rows == 5 ? 0x02aa : 0x2aaa;
	uint16_t decided = (uint16_t)((1U << (2 * k->rows)) - 1);
	array_gen_machine_t machine;
	uint32_t checked = 0, mismatches = 0;
	uint16_t settings[DIMENSIONS], value[CHIPS];
	bool ok;

	if (!open_kind(context, &machine, k))
		return;
	put_word(&machine, ROW_STORE, 0);
	put_word(&machine, ROW_HOLD, 255);
	ok = set_up_forward(context, &machine, k);
	for (int d = DIMENSIONS - 1; ok && d >= 0; d--) {
		uint32_t deciding_cycle = (uint32_t)(2 * d + 1);

		for (int c = 0; c < DIMENSIONS; c++)
			settings[c] = c == d ? 0 : others;
		ok = reset_heart(context, &machine, NULL) &&
		    pump(context, &machine, HEART_WIDTH, ROW_HOLD,
		    ROW_STORE) &&
		    reset_heart(context, &machine, settings) &&
		    route_and_loada(context, &machine, deciding_cycle,
		    ROW_HOLD);
		for (int c = 0; ok && c < DIMENSIONS; c++) {
			ok = read_register(context, &machine,
			    REG_DIMENSION_0 + (uint32_t)c, value);
			if (!ok)
				break;
			compare(context, "dimension register", k, (size_t)d,
			    "dimension", (size_t)c, value,
			    c == d ? decided : others, &mismatches);
			checked += CHIPS;
		}
	}
	if (ok)
		report(context, "column test", k, checked, mismatches);
	array_gen_machine_destroy(&machine);
}

static void
test_column(test_context_t *context)
{
	if (!load_tester(context, &heart))
		return;
	for (size_t i = 0; i < CM2_NITEMS(kinds); i++)
		run_column(context, &kinds[i]);
}

/* Register 28 of a kind: heart-out from bit 0, deliver-p above it. */
static uint16_t
heart_register(const tester_kind_t *k, uint32_t heart_out, uint32_t deliver)
{
	uint32_t rows = (1U << k->rows) - 1;
	uint32_t combining = (1U << k->combining) - 1;

	return ((uint16_t)((heart_out & rows) |
	    (deliver & combining) << k->rows));
}

/*
 * SET-CELL-ADDRESSES: combining rows 0 to 3 in register 15 and rows 4
 * and 5 in register 16, four bits each from the row's bit 0
 * (ejector-tester.lisp); a Beta's register 16 holds nothing.
 */
static bool
set_cell_addresses(test_context_t *context, array_gen_machine_t *machine,
    const uint8_t cells[EJECTOR_ROWS])
{
	uint16_t low_rows = 0, high_rows = 0;

	for (uint32_t row = 0; row < EJECTOR_ROWS; row++) {
		if (row < 4)
			low_rows = (uint16_t)(low_rows | cells[row] << 4 * row);
		else
			high_rows = (uint16_t)(high_rows |
			    cells[row] << 4 * (row - 4));
	}
	if (!write_register(context, machine, REG_CELL_ADDRESS_0, low_rows))
		return (false);
	return (write_register(context, machine, REG_CELL_ADDRESS_1,
	    high_rows));
}

/*
 * The ejector tester's set-up for a kind: ROUTER-INIT-CODE's register
 * 23; then the state the match-box tester's sequences leave, done
 * directly as a stand-in: every row holding a message (register 20), no
 * match box set and a ROUTE that matches, so that no row combines, as
 * the tester's comment says its no-match list makes them; then the
 * combining function OR (SET-FOP :OR), which does not matter with
 * nothing combining (ejector-tester.lisp, EJECTOR-TESTER-PARALLEL).
 */
static bool
set_up_ejector(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k)
{
	uint16_t mode = router_mode(k, 0, false);

	if (!write_register(context, machine, REG_ROUTER_MODE, mode))
		return (false);
	if (!write_register(context, machine, REG_MESSAGE_PRESENT,
	    (uint16_t)((1U << k->rows) - 1)))
		return (false);
	if (!write_register(context, machine, REG_MATCH_BOX, 0))
		return (false);
	if (!issue(context, machine, ARRAY_OP_ROUTE, instr_put(route_word(62,
	    true), INSTR_ROUTE_SNARF, ROUTE_SNARF_MATCH), ROW_ZERO_ROUTE))
		return (false);
	return (write_register(context, machine, REG_ROUTER_MODE,
	    (uint16_t)((mode & ~3U) | 2)));
}

/* A ROUTE at the tester's defaults, GENERATE-ROUTE-INSTRUCTION's. */
static bool
tester_route(test_context_t *context, array_gen_machine_t *machine)
{
	return (issue(context, machine, ARRAY_OP_ROUTE, route_word(62, true),
	    ROW_ZERO_ROUTE));
}

/*
 * The tester's read of the ejector: a LOADB, a LOADA with BSEL, which
 * under WDS 19 loads B from the route bus, and a STORE, whose write of
 * B to memory is left out; got takes each chip's B.
 */
static bool
read_ejector(test_context_t *context, array_gen_machine_t *machine,
    uint16_t got[CHIPS])
{
	if (!issue(context, machine, ARRAY_OP_LOADB, 0, ROW_ZERO))
		return (false);
	if (!issue(context, machine, ARRAY_OP_LOADA,
	    instr_put(0, INSTR_LOADA_BSEL, 1), ROW_ZERO))
		return (false);
	for (uint32_t chip = 0; chip < CHIPS; chip++)
		got[chip] = plane(machine, CM2_ARRAY_PLANE_B, chip);
	return (issue(context, machine, ARRAY_OP_STORE,
	    instr_put(0, INSTR_STORE_FLAGW, 7), ROW_SCRATCH));
}

/*
 * A send to the combiner and the tester's read of the ejector after it.
 * The send is SEND-SLICE-TO-COMBINER-FOR-PROCESSOR without the
 * gate-level simulator's extra instructions: register 28 takes the
 * heart-out pattern and the deliver-p pattern by a RUG write, and
 * ROUTEs follow, TESTER_ROUTES in the tester: the one that ends
 * SEND-SLICE-TO-COMBINER (function-box-tester.lisp) and the three the
 * ejector tester adds for its dead cycles. No LOADA comes between, so
 * heart-out holds the pattern throughout.
 */
static bool
send_and_read(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, uint32_t heart_out, uint32_t deliver,
    uint32_t routes, uint16_t got[CHIPS])
{
	if (!write_register(context, machine, REG_HEART,
	    heart_register(k, heart_out, deliver)))
		return (false);
	for (uint32_t r = 0; r < routes; r++) {
		if (!tester_route(context, machine))
			return (false);
	}
	return (read_ejector(context, machine, got));
}

/* The processors a list of cell addresses names, the tester's mask. */
static uint16_t
named_processors(const uint8_t cells[EJECTOR_ROWS])
{
	uint16_t mask = 0;

	for (uint32_t row = 0; row < EJECTOR_ROWS; row++)
		mask = (uint16_t)(mask | 1U << cells[row]);
	return (mask);
}

/*
 * TEST-EJECTOR-NON-OVERLAP: every combining row delivering; for each
 * row b and each processor p, the cell addresses with b's and p's
 * swapped (row b names p, row p, if a row, names b, every other row its
 * own number); then a send of a 1 in row b alone, after which only
 * processor p loads 1, and a send of a 0 in row b and 1 in the other five
 * rows, after which the processors the six cell addresses name, but p,
 * load 1. On a Beta, whose rows 4 and 5 do not exist, the tester
 * expects only processors 0 to 3 of the second, and of those not
 * processor b when p is 4 or 5, and checks nothing for b of 4 or 5.
 */
static void
run_ejector_non_overlap(test_context_t *context, const tester_kind_t *k)
{
	bool beta = k->kind == CM2_CHIP_BETA;
	uint32_t checked = 0, mismatches = 0;
	array_gen_machine_t machine;
	uint16_t got[CHIPS];
	bool ok;

	if (!open_kind(context, &machine, k))
		return;
	ok = set_up_ejector(context, &machine, k);
	for (uint32_t b = 0; ok && b < EJECTOR_ROWS; b++) {
		uint32_t one = 1U << b;
		uint32_t zero = ~one & ((1U << EJECTOR_ROWS) - 1);
		bool checks = !(beta && b >= 4);

		for (uint32_t p = 0; ok && p < CHIP_PROCESSORS; p++) {
			uint8_t cells[EJECTOR_ROWS];
			uint16_t want_one = (uint16_t)(1U << p), want_zero;

			for (uint32_t row = 0; row < EJECTOR_ROWS; row++)
				cells[row] = (uint8_t)(row == b ? p :
				    row == p ? b : row);
			want_zero = (uint16_t)(named_processors(cells) &
			    ~want_one);
			if (beta) {
				want_zero &= 0x0f;
				if (p == 4 || p == 5)
					want_zero &= (uint16_t)zero;
			}

			ok = set_cell_addresses(context, &machine, cells);
			if (ok)
				ok = send_and_read(context, &machine, k, one,
				    UINT32_MAX, TESTER_ROUTES, got);
			if (ok && checks) {
				compare(context, "B, a 1 sent", k, b,
				    "processor", p, got, want_one,
				    &mismatches);
				checked += CHIPS;
			}
			if (ok)
				ok = send_and_read(context, &machine, k, zero,
				    UINT32_MAX, TESTER_ROUTES, got);
			if (ok && checks) {
				compare(context, "B, a 0 sent", k, b,
				    "processor", p, got, want_zero,
				    &mismatches);
				checked += CHIPS;
			}
		}
	}
	if (ok)
		report(context, "ejector non-overlap test", k, checked,
		    mismatches);
	array_gen_machine_destroy(&machine);
}

/*
 * TEST-EJECTOR-OVERLAP: every combining row naming processor 0 and
 * delivering; for each row b from 1 to 5 a send of a 1 in row b alone,
 * after which processor 0 loads 1 and the others 0. On a Beta the
 * tester expects 0 for rows 4 and 5, which do not exist.
 */
static void
run_ejector_overlap(test_context_t *context, const tester_kind_t *k)
{
	static const uint8_t cells[EJECTOR_ROWS] = { 0, 0, 0, 0, 0, 0 };
	uint32_t checked = 0, mismatches = 0;
	array_gen_machine_t machine;
	uint16_t got[CHIPS];
	bool ok;

	if (!open_kind(context, &machine, k))
		return;
	ok = set_up_ejector(context, &machine, k);
	if (ok)
		ok = set_cell_addresses(context, &machine, cells);
	for (uint32_t b = 1; ok && b < EJECTOR_ROWS; b++) {
		uint16_t want = k->kind == CM2_CHIP_BETA && b >= 4 ? 0 : 1;

		ok = send_and_read(context, &machine, k, 1U << b, UINT32_MAX,
		    TESTER_ROUTES, got);
		if (!ok)
			break;
		compare(context, "B", k, b, "row", b, got, want, &mismatches);
		checked += CHIPS;
	}
	if (ok)
		report(context, "ejector overlap test", k, checked, mismatches);
	array_gen_machine_destroy(&machine);
}

/*
 * TEST-EJECTOR-DELIVER-P: row r naming processor r; for each row b,
 * deliver-p set in row b alone and a send of a 0 in row b and 1 in the
 * other rows, after which every processor loads 0.
 */
static void
run_ejector_deliver_p(test_context_t *context, const tester_kind_t *k)
{
	static const uint8_t cells[EJECTOR_ROWS] = { 0, 1, 2, 3, 4, 5 };
	uint32_t checked = 0, mismatches = 0;
	array_gen_machine_t machine;
	uint16_t got[CHIPS];
	bool ok;

	if (!open_kind(context, &machine, k))
		return;
	ok = set_up_ejector(context, &machine, k);
	if (ok)
		ok = set_cell_addresses(context, &machine, cells);
	for (uint32_t b = 0; ok && b < EJECTOR_ROWS; b++) {
		uint32_t zero = ~(1U << b) & ((1U << EJECTOR_ROWS) - 1);

		ok = send_and_read(context, &machine, k, zero, 1U << b,
		    TESTER_ROUTES, got);
		if (!ok)
			break;
		compare(context, "B", k, b, "row", b, got, 0, &mismatches);
		checked += CHIPS;
	}
	if (ok)
		report(context, "ejector deliver-p test", k, checked,
		    mismatches);
	array_gen_machine_destroy(&machine);
}

/*
 * A check the tester does not make, which a model with a stage too few
 * would fail: for each combining row b, delivering alone to processor b,
 * a send of a 0 in row b with the tester's four ROUTEs, then a send of a
 * 1 in row b with one ROUTE fewer, after which the bus must still carry
 * the 0, and after one ROUTE more the 1. One row and one deliver-p make
 * the two sends' bus values differ, whatever an OR over rows would give.
 * The tester's own reads, after a send whose pattern differs from the
 * one before, fail a model with a stage too many.
 */
static void
run_ejector_one_route_short(test_context_t *context, const tester_kind_t *k)
{
	static const uint8_t cells[EJECTOR_ROWS] = { 0, 1, 2, 3, 4, 5 };
	uint32_t checked = 0, mismatches = 0;
	array_gen_machine_t machine;
	uint16_t got[CHIPS];
	bool ok;

	if (!open_kind(context, &machine, k))
		return;
	ok = set_up_ejector(context, &machine, k);
	if (ok)
		ok = set_cell_addresses(context, &machine, cells);
	for (uint32_t b = 0; ok && b < k->combining; b++) {
		uint32_t row = 1U << b;

		ok = send_and_read(context, &machine, k, 0, row, TESTER_ROUTES,
		    got);
		if (ok)
			ok = send_and_read(context, &machine, k, row, row,
			    TESTER_ROUTES - 1, got);
		if (!ok)
			break;
		compare(context, "B one ROUTE short", k, b, "row", b, got, 0,
		    &mismatches);
		ok = tester_route(context, &machine);
		if (ok)
			ok = read_ejector(context, &machine, got);
		if (!ok)
			break;
		compare(context, "B after the last ROUTE", k, b, "row", b, got,
		    (uint16_t)row, &mismatches);
		checked += 2 * CHIPS;
	}
	if (ok)
		report(context, "ejector one-ROUTE-short check", k, checked,
		    mismatches);
	array_gen_machine_destroy(&machine);
}

static void
test_ejector(test_context_t *context)
{
	for (size_t i = 0; i < CM2_NITEMS(kinds); i++) {
		run_ejector_non_overlap(context, &kinds[i]);
		run_ejector_overlap(context, &kinds[i]);
		run_ejector_deliver_p(context, &kinds[i]);
		run_ejector_one_route_short(context, &kinds[i]);
	}
}

/* The low count bits of a word. */
static uint32_t
low_bits(uint32_t count)
{
	return (count >= 32 ? UINT32_MAX : (UINT32_C(1) << count) - 1);
}

/* A ROUTE at GENERATE-ROUTE-INSTRUCTION's cycle 62 and xor 15. */
static uint16_t
tester_route_word(uint32_t check, uint32_t snarf, bool odd)
{
	uint16_t instr = route_word(62, odd);

	instr = instr_put(instr, INSTR_ROUTE_CHECK, (uint16_t)check);
	return (instr_put(instr, INSTR_ROUTE_SNARF, (uint16_t)snarf));
}

/*
 * A ROUTE of instr on the buffer word at row and the LOADA after it, which
 * the testers' comments say primes the heart.
 */
static bool
route_then_loada(test_context_t *context, array_gen_machine_t *machine,
    uint16_t instr, uint32_t row)
{
	if (!issue(context, machine, ARRAY_OP_ROUTE, instr, row))
		return (false);
	return (issue(context, machine, ARRAY_OP_LOADA, 0, ROW_ZERO));
}

/*
 * A STORE whose CUBE field carries the parity command code, as the
 * testers' EXECUTE-STORE of GENERATE-STORE-INSTRUCTION issues it. The
 * testers' STORE writes a sink word that nothing reads; issue() issues
 * it, as every bundle but a ROUTE, without a memory write.
 */
static bool
parity_store(test_context_t *context, array_gen_machine_t *machine,
    uint32_t code)
{
	uint16_t instr = instr_put(0, INSTR_STORE_FLAGW, 7);

	return (issue(context, machine, ARRAY_OP_STORE,
	    instr_put(instr, INSTR_STORE_CUBE, (uint16_t)code), ROW_SCRATCH));
}

/*
 * ROUTER-INIT-CODE's writes of the router's registers, as its microcode
 * makes them (paris/hardware/router/f6102/router-uc.lisp,
 * GENERATE-ROUTER-INIT-CODE): register 23 the kind's default mode,
 * message-present 0, every buffer empty and every combining row
 * ejectable (register 0 from 0x1FFF), the parity units 0, and heart-out
 * and deliver-p 0. Its clear of the buffers is the machine's zero memory.
 */
static bool
router_init_code(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k)
{
	const struct {
		uint32_t	reg;
		uint16_t	value;
	} writes[] = {
		{ REG_ROUTER_MODE, k->mode },
		{ REG_MESSAGE_PRESENT, 0 },
		{ REG_EMPTY, 0x1fff },
		{ REG_PARITY_ERRORS, 0 },
		{ REG_HEART, 0 },
	};

	for (size_t i = 0; i < CM2_NITEMS(writes); i++) {
		if (!write_register(context, machine, writes[i].reg,
		    writes[i].value))
			return (false);
	}
	return (true);
}

/*
 * SET-CUBE-CONTROL with its defaults, Which-Dims-Send and
 * Which-Dims-Receive 18 and Cube-Sel-Xor 0 (paris/hardware/common/f6101/
 * rug-code.lisp), done directly as a stand-in for its register write.
 */
static void
set_cube_control_defaults(array_gen_machine_t *machine)
{
	for (uint32_t chip = 0; chip < CHIPS; chip++) {
		cm2_array_item_t item = { .kind = CM2_ARRAY_ITEM_CHIP,
		    .chip = chip };

		item.field = CM2_ARRAY_CHIP_WDS;
		(void)cm2_array_restore(machine->array, &item, 18, NULL);
		item.field = CM2_ARRAY_CHIP_WDR;
		(void)cm2_array_restore(machine->array, &item, 18, NULL);
		item.field = CM2_ARRAY_CHIP_CUBE_SEL_XOR;
		(void)cm2_array_restore(machine->array, &item, 0, NULL);
	}
}

/*
 * Replace the bits of mask in a register with value's and keep the rest,
 * as SET-RUG-FIELD-ALWAYS does with a read, two logical operations and a
 * write (rug-code.lisp). The stand-in writes one word to every chip, so
 * the chips' registers must agree before it, as they do in every case.
 */
static bool
set_register_field(test_context_t *context, array_gen_machine_t *machine,
    uint32_t reg, uint16_t mask, uint16_t value)
{
	uint16_t now[CHIPS];

	if (!read_register(context, machine, reg, now))
		return (false);
	for (uint32_t chip = 1; chip < CHIPS; chip++) {
		if (!TEST_REQUIRE(context, now[chip] == now[0], "register %u "
		    "differs between chips 0 and %u: 0x%04x, 0x%04x", reg,
		    chip, now[0], now[chip]))
			return (false);
	}
	return (write_register(context, machine, reg,
	    (uint16_t)((now[0] & ~mask) | (value & mask))));
}

/*
 * The empty-p field of register 0, the eject-p field kept. Stand-in for
 * SETUP-EMPTYP-BY-CHIP-TYPE, whose definition is not on tape 2; it is
 * read as a write of the field alone, like SET-RUG-FIELD-ALWAYS, which
 * the snarfifier tester needs: it expects every combining row's zero
 * detector armed by a reset, which arms only where eject-p is set, as its
 * header comment says, and only ROUTER-INIT-CODE's write sets eject-p.
 */
static bool
set_empty_p(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, uint32_t empty)
{
	return (set_register_field(context, machine, REG_EMPTY,
	    (uint16_t)low_bits(k->rows), (uint16_t)empty));
}

/*
 * The inject-p field of register 23, the rest kept: SETUP-INJECT-P-BY-
 * CHIP-TYPE (grant-tester.lisp; its definition is not on tape 2, and it
 * is read as the injector tester's SET-RUG-FIELD-ALWAYS of the field).
 */
static bool
set_inject_p(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, uint32_t inject)
{
	uint32_t mask = low_bits(k->injectors) << MODE_INJECT_SHIFT;

	return (set_register_field(context, machine, REG_ROUTER_MODE,
	    (uint16_t)mask, (uint16_t)(inject << MODE_INJECT_SHIFT)));
}

/*
 * A request through flag 6, as WRITE-TO-COM-E and the grant tester issue
 * it: a load-load-store whose LOADB loads R with the request word and
 * whose STORE writes flag 6, which loads REQUEST from R.
 */
static bool
write_request(test_context_t *context, array_gen_machine_t *machine,
    uint16_t request)
{
	put_word(machine, ROW_REQUEST, request);
	if (!issue(context, machine, ARRAY_OP_LOADB, 0, ROW_REQUEST))
		return (false);
	if (!issue(context, machine, ARRAY_OP_LOADA, 0, ROW_SCRATCH))
		return (false);
	return (issue(context, machine, ARRAY_OP_STORE,
	    instr_put(0, INSTR_STORE_FLAGW, 6), ROW_SCRATCH));
}

/*
 * READ-FROM-COM-E: a load-load-store whose LOADA reads flag 6 and whose
 * ALU passes the flag to the memory word the tester reads. The F latch
 * the LOADA loads stands in for that word.
 */
static bool
read_grant(test_context_t *context, array_gen_machine_t *machine,
    uint16_t got[CHIPS])
{
	if (!issue(context, machine, ARRAY_OP_LOADA,
	    instr_put(0, INSTR_LOADA_FLAGR, 6), ROW_ZERO))
		return (false);
	for (uint32_t chip = 0; chip < CHIPS; chip++)
		got[chip] = plane(machine, CM2_ARRAY_PLANE_F, chip);
	return (true);
}

/*
 * MATCH-BOX-INIT, whose comment says it snarfs message-present with a 1
 * in every buffer and clears the boxes; SET-MESSAGE-P, which it calls,
 * is not on tape 2. Stand-in: heart-out takes a 1 in every row by a write
 * of register 28, deliver-p 0, and a ROUTE latches message-present. The
 * ROUTE writes its output into a buffer word of its own, as the testers
 * name one that their later ROUTEs read only after rewriting it.
 */
static bool
set_message_p(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k)
{
	if (!write_register(context, machine, REG_HEART,
	    (uint16_t)low_bits(k->rows)))
		return (false);
	return (issue(context, machine, ARRAY_OP_ROUTE,
	    tester_route_word(CHECK_EITHER, ROUTE_SNARF_LATCH_MESSAGE_PRESENT,
	    true), ROW_SPARE));
}

/*
 * The chips' error register as SET-ERROR-MODE with a forced reset leaves
 * it, the codes cleared: with Error-Enable under :enable-errors, without
 * it under :mask-errors (common-ucode-interface.lisp).
 */
static bool
reset_errors(test_context_t *context, array_gen_machine_t *machine,
    bool enable)
{
	return (write_register(context, machine, RUG_REG_ERROR,
	    enable ? ERROR_ENABLE : 0));
}

/* The error code field of every chip, as CHECK-RUG-VALUE reads it. */
static bool
read_error_codes(test_context_t *context, array_gen_machine_t *machine,
    uint16_t codes[CHIPS])
{
	if (!read_register(context, machine, RUG_REG_ERROR, codes))
		return (false);
	for (uint32_t chip = 0; chip < CHIPS; chip++)
		codes[chip] = (uint16_t)(codes[chip] >> ERROR_CODE_SHIFT &
		    ERROR_CODE_MASK);
	return (true);
}

/* A register read under mask, compared with want, counting the values. */
static bool
check_register(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, const char *what, size_t pattern, uint32_t reg,
    uint16_t mask, uint16_t want, uint32_t *checked, uint32_t *mismatches)
{
	uint16_t value[CHIPS];

	if (!read_register(context, machine, reg, value))
		return (false);
	for (uint32_t chip = 0; chip < CHIPS; chip++)
		value[chip] &= mask;
	compare(context, what, k, pattern, "register", reg, value,
	    (uint16_t)(want & mask), mismatches);
	*checked += CHIPS;
	return (true);
}

/*
 * The grant MAKE-GRANT-NUMBER gives (grant-tester.lisp) when processors 0
 * to first - 1 request and free injector rows are free: the first
 * min(first, free) requesters read 1, granted, the other requesters 0,
 * and every processor that does not request 1.
 */
static uint16_t
expected_grant(uint32_t first, uint32_t free_rows)
{
	uint32_t granted = first < free_rows ? first : free_rows;

	return ((uint16_t)((low_bits(granted) | ~low_bits(first)) & 0xffff));
}

/*
 * One request of GRANT-TESTER-PARALLEL under an inject-p value with
 * free_rows rows: processors 0 to first - 1 request through flag 6, a
 * ROUTE of instruction 0 follows (EXECUTE-ROUTE of *dont-care*),
 * register 1 must read the request back unchanged, and flag 6 the grant
 * expected_grant() gives.
 */
static bool
grant_request(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, uint32_t inject, uint32_t free_rows,
    uint32_t first, uint32_t *checked, uint32_t *mismatches)
{
	uint16_t request = (uint16_t)low_bits(first);
	uint16_t got[CHIPS];

	if (!write_request(context, machine, request))
		return (false);
	if (!issue(context, machine, ARRAY_OP_ROUTE, 0, ROW_ZERO_ROUTE))
		return (false);
	if (!check_register(context, machine, k, "request", inject,
	    REG_REQUEST, 0xffff, request, checked, mismatches))
		return (false);
	if (!read_grant(context, machine, got))
		return (false);
	compare(context, "flag 6", k, inject, "first", first, got,
	    expected_grant(first, free_rows), mismatches);
	*checked += CHIPS;
	return (true);
}

/*
 * GRANT-TESTER-PARALLEL's steps on a fresh machine of kind k:
 * ROUTER-INIT-CODE and every buffer empty; then for each inject-p value
 * but the last (0 to 2^I - 2), and for first from 0 to 16, the request
 * of processors 0 to first - 1 (grant_request()), with as many free
 * rows as inject-p has bits, every buffer being empty.
 */
static bool
grant_test(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, uint32_t *checked, uint32_t *mismatches)
{
	if (!router_init_code(context, machine, k))
		return (false);
	if (!set_empty_p(context, machine, k, low_bits(k->rows)))
		return (false);
	for (uint32_t inject = 0; inject < low_bits(k->injectors); inject++) {
		uint32_t free_rows = 0;

		for (uint32_t row = 0; row < k->injectors; row++)
			free_rows += inject >> row & 1;
		if (!set_inject_p(context, machine, k, inject))
			return (false);
		for (uint32_t first = 0; first <= CHIP_PROCESSORS; first++) {
			if (!grant_request(context, machine, k, inject,
			    free_rows, first, checked, mismatches))
				return (false);
		}
	}
	return (true);
}

/*
 * GRANT-TESTER-PARALLEL (grant-tester.lisp, SHA-256
 * 7ddc3b4c96cb877c2401c21eff2badb5acef724a3a65d86e277eba7cacaa7645) on
 * kind k, as grant_test() runs it.
 */
static void
run_grant(test_context_t *context, const tester_kind_t *k)
{
	uint32_t checked = 0, mismatches = 0;
	array_gen_machine_t machine;

	if (!open_kind(context, &machine, k))
		return;
	if (grant_test(context, &machine, k, &checked, &mismatches))
		report(context, "grant test", k, checked, mismatches);
	array_gen_machine_destroy(&machine);
}

static void
test_grant(test_context_t *context)
{
	for (size_t i = 0; i < CM2_NITEMS(kinds); i++)
		run_grant(context, &kinds[i]);
}

/*
 * FORWARD-INJECTOR-TESTER-SUB-PART and FORWARD-INJECTOR-TEST-INTERNAL
 * for end: inject-p holds the top end rows of the I injector rows, all
 * of them from end I on; the I processors below end that lie in 0 to 15
 * request; R takes the temporary word by a LOADB; a STORE with
 * clear-parity-fwd and a ROUTE clear the input-end unit; then R takes
 * the request word by a load-load-store with BSEL, a ROUTE injects it,
 * and register 25's upper field must hold the requesters' bits moved to
 * the granted rows.
 */
static bool
injector_round(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, uint32_t end, uint32_t *checked,
    uint32_t *mismatches)
{
	uint16_t generator_mask = (uint16_t)(low_bits(k->rows) << k->rows);
	uint16_t route = tester_route_word(CHECK_EITHER, ROUTE_SNARF_NONE,
	    true);
	uint32_t injectors = low_bits(k->injectors);
	uint32_t inject, request, want;

	/* LEFT-SHIFT and RIGHT-SHIFT by end - I, either sign. */
	if (end >= k->injectors) {
		inject = injectors;
		request = injectors << (end - k->injectors) & 0xffff;
		want = request >> (end - k->injectors);
	} else {
		inject = injectors & ~low_bits(k->injectors - end);
		request = injectors >> (k->injectors - end);
		want = request << (k->injectors - end);
	}

	/* The sub-part: the injector rows, the requests, R. */
	if (!set_inject_p(context, machine, k, inject))
		return (false);
	if (!write_request(context, machine, (uint16_t)request))
		return (false);
	if (!issue(context, machine, ARRAY_OP_LOADB, 0, ROW_INJECT_TEMPORARY))
		return (false);

	/* The internal test: the input-end unit cleared... */
	if (!parity_store(context, machine, PARITY_CLEAR_FWD))
		return (false);
	if (!issue(context, machine, ARRAY_OP_ROUTE, route, ROW_ZERO_ROUTE))
		return (false);

	/* ...the request word through the injector, and the check. */
	put_word(machine, ROW_INJECT, (uint16_t)request);
	if (!issue(context, machine, ARRAY_OP_LOADB, 0, ROW_INJECT))
		return (false);
	if (!issue(context, machine, ARRAY_OP_LOADA,
	    instr_put(0, INSTR_LOADA_BSEL, 1), ROW_INJECT))
		return (false);
	if (!parity_store(context, machine, PARITY_NOP))
		return (false);
	if (!issue(context, machine, ARRAY_OP_ROUTE, route, ROW_ZERO_ROUTE))
		return (false);
	return (check_register(context, machine, k, "Backward-Parity", end,
	    REG_PARITY_ERRORS, generator_mask, (uint16_t)(want << k->rows),
	    checked, mismatches));
}

/*
 * FORWARD-INJECTOR-TESTER's steps on a fresh machine of kind k:
 * ROUTER-INIT-CODE, every buffer empty, and the input-end unit's first
 * latch all ones (Backward-Parity, register 25's upper field), the word
 * the tester keeps in its temporary, which the rounds' LOADBs read and
 * nothing rewrites; then a round for each end from 0 to 16 + I
 * (injector_round()).
 */
static bool
injector_test(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, uint32_t *checked, uint32_t *mismatches)
{
	uint16_t generator_mask = (uint16_t)(low_bits(k->rows) << k->rows);

	put_word(machine, ROW_INJECT_TEMPORARY, generator_mask);
	if (!router_init_code(context, machine, k))
		return (false);
	if (!set_empty_p(context, machine, k, low_bits(k->rows)))
		return (false);
	if (!write_register(context, machine, REG_PARITY_ERRORS,
	    generator_mask))
		return (false);
	for (uint32_t end = 0; end <= CHIP_PROCESSORS + k->injectors; end++) {
		if (!injector_round(context, machine, k, end, checked,
		    mismatches))
			return (false);
	}
	return (true);
}

/*
 * FORWARD-INJECTOR-TESTER (injector-tester.lisp, SHA-256
 * 3f02cc5fc807da6084d2a9067f6f46615dc98d5a190b162feaf5c61f1335ab84) on
 * kind k, as injector_test() runs it. The tester's
 * BACKWARD-INJECTOR-TESTER runs the same forward sequence after a write
 * of register 25 that the clearing ROUTE overrides, so it adds nothing
 * here.
 */
static void
run_injector(test_context_t *context, const tester_kind_t *k)
{
	uint32_t checked = 0, mismatches = 0;
	array_gen_machine_t machine;

	if (!open_kind(context, &machine, k))
		return;
	if (injector_test(context, &machine, k, &checked, &mismatches))
		report(context, "injector test", k, checked, mismatches);
	array_gen_machine_destroy(&machine);
}

static void
test_injector(test_context_t *context)
{
	for (size_t i = 0; i < CM2_NITEMS(kinds); i++)
		run_injector(context, &kinds[i]);
}

/*
 * The buffer word the snarfifier tester routes next, its two words in
 * turn: GET-NEXT-BIT, the word of ones first.
 */
static uint32_t
next_bit_row(uint32_t *last)
{
	*last = *last == ROW_ZERO_ROUTE ? ROW_ONES : ROW_ZERO_ROUTE;
	return (*last);
}

/* One zero-detector test of the snarfifier tester: its two checks. */
typedef struct detector_test {
	uint32_t	deliver_check;	/* the check of the latch-deliver */
	uint32_t	empty_check;	/* the check of the latch-empty-p */
	bool		passes;		/* both checks pass the bit they see */
} detector_test_t;

/*
 * The snarfifier tester's ROUTE pairs after a reset of the zero
 * detectors: a check and latch-deliver, register 28 read, then a check
 * and latch-empty-p, register 0 read; the reset arms the combining rows'
 * detectors where eject-p is set. Where the check passes, deliver-p must
 * be set in every armed row and empty-p in every armed row, rows without
 * a checker reading 0; where it fails, both read 0
 * (Snarfifier-Tester-Parallel).
 */
static bool
detector_round(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, const detector_test_t *dt, uint32_t armed,
    size_t pattern, uint32_t *last, uint32_t *checked, uint32_t *mismatches)
{
	uint16_t deliver_mask = (uint16_t)(low_bits(k->combining) << k->rows);
	uint32_t want = dt->passes ? armed : 0;

	if (!route_then_loada(context, machine, tester_route_word(CHECK_EITHER,
	    ROUTE_SNARF_RESET_DETECTORS, false), next_bit_row(last)))
		return (false);
	if (!route_then_loada(context, machine, tester_route_word(
	    dt->deliver_check, ROUTE_SNARF_LATCH_DELIVER, false),
	    next_bit_row(last)))
		return (false);
	if (!check_register(context, machine, k, "deliver-p", pattern,
	    REG_HEART, deliver_mask, (uint16_t)(want << k->rows), checked,
	    mismatches))
		return (false);
	if (!route_then_loada(context, machine, tester_route_word(
	    dt->empty_check, ROUTE_SNARF_LATCH_EMPTY, false),
	    next_bit_row(last)))
		return (false);
	return (check_register(context, machine, k, "empty-p", pattern,
	    REG_EMPTY, (uint16_t)low_bits(k->rows), (uint16_t)want, checked,
	    mismatches));
}

/* Cell address value in each combining row of a register's four rows. */
static uint16_t
cell_addresses(uint32_t rows, uint32_t value)
{
	uint32_t word = 0;

	for (uint32_t r = 0; r < rows; r++)
		word |= value << 4 * r;
	return ((uint16_t)word);
}

/*
 * The cell addresses after a latch: every combining row's, in registers 15
 * and 16, the Beta's register 16 reading 0.
 */
static bool
check_cell_addresses(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, uint32_t value, uint32_t *checked,
    uint32_t *mismatches)
{
	uint32_t high_rows = k->combining > 4 ? k->combining - 4 : 0;

	if (!check_register(context, machine, k, "cell address", value,
	    REG_CELL_ADDRESS_0, 0xffff, cell_addresses(4, value), checked,
	    mismatches))
		return (false);
	return (check_register(context, machine, k, "cell address", value,
	    REG_CELL_ADDRESS_1, 0x00ff, cell_addresses(high_rows, value),
	    checked, mismatches));
}

/*
 * The snarfifier tester's set-up after ROUTER-INIT-CODE and
 * SET-CUBE-CONTROL: errors masked, the dimension registers reset,
 * message-present in every row (MATCH-BOX-INIT), SET-MATCH-BOX 0, which
 * writes the boxes and heart-out 0 and issues a ROUTE that matches and
 * a LOADA, request 0, every buffer full, and errors enabled; and its two
 * buffer words, 0 and all ones.
 */
static bool
snarfifier_set_up(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k)
{
	put_word(machine, ROW_ONES, 0xffff);
	set_cube_control_defaults(machine);
	if (!router_init_code(context, machine, k))
		return (false);
	if (!reset_errors(context, machine, false))
		return (false);
	if (!reset_heart(context, machine, NULL))
		return (false);
	if (!set_message_p(context, machine, k))
		return (false);
	if (!write_register(context, machine, REG_MATCH_BOX, 0))
		return (false);
	if (!write_register(context, machine, REG_HEART, 0))
		return (false);
	if (!route_then_loada(context, machine, tester_route_word(CHECK_EITHER,
	    ROUTE_SNARF_MATCH, true), ROW_SPARE))
		return (false);
	if (!write_register(context, machine, REG_REQUEST, 0))
		return (false);
	if (!set_empty_p(context, machine, k, 0))
		return (false);
	return (reset_errors(context, machine, true));
}

/*
 * The snarfifier tester's cell-address test: heart-width ROUTEs pump
 * alternating bits to the heart's far edge, and four more follow, the
 * last latching the cell addresses, which must all read 0101; one more
 * latches them again, 1010. Each ROUTE reads the next of the two buffer
 * words with odd 0 and is followed by a LOADA.
 */
static bool
snarfifier_cell_addresses(test_context_t *context,
    array_gen_machine_t *machine, const tester_kind_t *k, uint32_t *last,
    uint32_t *checked, uint32_t *mismatches)
{
	uint16_t pump = tester_route_word(CHECK_EITHER, ROUTE_SNARF_NONE,
	    false);
	uint16_t latch = tester_route_word(CHECK_EITHER,
	    ROUTE_SNARF_LATCH_CELL_ADDRESS, false);

	for (int i = 0; i < HEART_WIDTH + 3; i++) {
		if (!route_then_loada(context, machine, pump,
		    next_bit_row(last)))
			return (false);
	}
	if (!route_then_loada(context, machine, latch, next_bit_row(last)))
		return (false);
	if (!check_cell_addresses(context, machine, k, 0x5, checked,
	    mismatches))
		return (false);
	if (!route_then_loada(context, machine, latch, next_bit_row(last)))
		return (false);
	return (check_cell_addresses(context, machine, k, 0xa, checked,
	    mismatches));
}

/*
 * SNARFIFIER-TESTER-PARALLEL's steps on a fresh machine of kind k: the
 * set-up (snarfifier_set_up()) and the cell-address test
 * (snarfifier_cell_addresses()); then the six zero-detector tests, each
 * a reset, a check and latch-deliver on the bit the tester names, and a
 * check and latch-empty-p (detector_round()); then, for each combining
 * row b, the same with eject-p clear in row b alone and check either,
 * after which b alone must not deliver and only b and the rows without
 * a checker read 0 in empty-p.
 */
static bool
snarfifier_test(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, uint32_t *checked, uint32_t *mismatches)
{
	static const detector_test_t detector_tests[] = {
		{ CHECK_ZERO, CHECK_ONE, true },	/* on 0, on 1 */
		{ CHECK_ONE, CHECK_ZERO, true },	/* on 1, on 0 */
		{ CHECK_EITHER, CHECK_EITHER, true },
		{ CHECK_NEITHER, CHECK_NEITHER, false },
		{ CHECK_ONE, CHECK_ZERO, false },	/* on 0, on 1 */
		{ CHECK_ZERO, CHECK_ONE, false },	/* on 1, on 0 */
	};
	static const detector_test_t either = {
		CHECK_EITHER, CHECK_EITHER, true
	};
	uint32_t combining = low_bits(k->combining);
	uint32_t last = ROW_ZERO_ROUTE;

	if (!snarfifier_set_up(context, machine, k))
		return (false);
	if (!snarfifier_cell_addresses(context, machine, k, &last, checked,
	    mismatches))
		return (false);
	for (size_t t = 0; t < CM2_NITEMS(detector_tests); t++) {
		if (!detector_round(context, machine, k, &detector_tests[t],
		    combining, t + 1, &last, checked, mismatches))
			return (false);
	}
	for (uint32_t b = 0; b < k->combining; b++) {
		uint32_t armed = combining & ~(1U << b);
		size_t pattern = CM2_NITEMS(detector_tests) + 1 + b;

		/* Every buffer full, eject-p clear in row b alone. */
		if (!write_register(context, machine, REG_EMPTY,
		    (uint16_t)(armed << k->rows)))
			return (false);
		if (!detector_round(context, machine, k, &either, armed,
		    pattern, &last, checked, mismatches))
			return (false);
	}
	return (true);
}

/*
 * SNARFIFIER-TESTER-PARALLEL (snarfifier-tester.lisp, SHA-256
 * 420cd73453a78a2b38016fe6b52b13582c2023f80e52f83aaab7b2f6b640564a) on
 * kind k, as snarfifier_test() runs it.
 */
static void
run_snarfifier(test_context_t *context, const tester_kind_t *k)
{
	uint32_t checked = 0, mismatches = 0;
	array_gen_machine_t machine;

	if (!open_kind(context, &machine, k))
		return;
	if (snarfifier_test(context, &machine, k, &checked, &mismatches))
		report(context, "snarfifier test", k, checked, mismatches);
	array_gen_machine_destroy(&machine);
}

static void
test_snarfifier(test_context_t *context)
{
	for (size_t i = 0; i < CM2_NITEMS(kinds); i++)
		run_snarfifier(context, &kinds[i]);
}

/* One match box as a location table names it: its bit and its two rows. */
typedef struct box_location {
	uint32_t	bit;
	uint32_t	low_row;	/* K - column - 2 */
	uint32_t	high_row;	/* the table's buffer */
} box_location_t;

#define BOXES_MAX	15	/* a Boxer's */

/* A kind's match-box location table, in the file's order. */
typedef struct box_table {
	box_location_t	box[BOXES_MAX];
	uint32_t	count;
} box_table_t;

/*
 * The match-box location table of kind k from the Beta definitions,
 * entries (rug-bit column buffer): the box at rug-bit compares row buffer
 * with row K - column - 2, as SIMULATE-MATCH-CYCLE reads it
 * (match-box-tester.lisp). The file is untrusted: the table must hold M
 * entries, each bit below M once, with K - column - 2 below buffer below
 * K.
 */
static bool
read_box_table(test_context_t *context, const tester_kind_t *k,
    box_table_t *table)
{
	static const size_t entry_shape[] = { 3 };
	uint32_t seen = 0;
	lisp_list_t list;
	char name[64];
	bool ok;

	(void)snprintf(name, sizeof(name), "*%s-chip-match-box-locations*",
	    k->list_name);
	if (!read_tester_list(context, &constants_file, name, entry_shape, 1,
	    &list))
		return (false);
	ok = TEST_REQUIRE(context, list.outer == k->boxes, "%s holds %zu "
	    "boxes, the kind %u", name, list.outer, k->boxes);
	for (size_t i = 0; ok && i < list.outer; i++) {
		uint32_t bit = lisp_list_at(&list, i, 0);
		uint32_t column = lisp_list_at(&list, i, 1);
		uint32_t buffer = lisp_list_at(&list, i, 2);

		ok = TEST_REQUIRE(context, bit < k->boxes &&
		    (seen >> bit & 1) == 0 && column + 2 <= k->combining &&
		    k->combining - column - 2 < buffer &&
		    buffer < k->combining, "%s entry %zu (%u %u %u) is not a "
		    "box", name, i, bit, column, buffer);
		if (!ok)
			break;
		seen |= 1U << bit;
		table->box[i] = (box_location_t){
			.bit = bit,
			.low_row = k->combining - column - 2,
			.high_row = buffer,
		};
	}
	table->count = ok ? (uint32_t)list.outer : 0;
	lisp_list_free(&list);
	return (ok);
}

/*
 * The boxes SIMULATE-MATCH-SEQUENCE gives after a sequence of heart-out
 * words, from every box 1: a box stays 1 while its two rows' bits agree
 * in every word.
 */
static uint16_t
simulate_boxes(const box_table_t *table, const uint16_t *words,
    size_t count)
{
	uint32_t boxes = low_bits(table->count);

	for (size_t w = 0; w < count; w++) {
		for (uint32_t b = 0; b < table->count; b++) {
			const box_location_t *box = &table->box[b];

			if ((words[w] >> box->low_row & 1) !=
			    (words[w] >> box->high_row & 1))
				boxes &= ~(1U << box->bit);
		}
	}
	return ((uint16_t)boxes);
}

/*
 * EXECUTE-MATCH-SEQUENCE-BY-CHIP-TYPE (match-box-tester.lisp): boxes and
 * message-present reset (MATCH-BOX-INIT), each word written whole to
 * register 28, heart-out with deliver-p above it, a ROUTE between words,
 * a ROUTE that matches after the last, and the boxes read back. The
 * ROUTEs' buffer word, whose contents the boxes do not depend on, is one
 * no case reads.
 */
static bool
match_sequence(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, const uint16_t *words, size_t count,
    uint16_t boxes[CHIPS])
{
	uint16_t between = tester_route_word(CHECK_EITHER, ROUTE_SNARF_NONE,
	    true);

	if (!set_message_p(context, machine, k))
		return (false);
	for (size_t w = 0; w < count; w++) {
		if (w > 0) {
			if (!issue(context, machine, ARRAY_OP_ROUTE, between,
			    ROW_SPARE))
				return (false);
		}
		if (!write_register(context, machine, REG_HEART, words[w]))
			return (false);
	}
	if (!issue(context, machine, ARRAY_OP_ROUTE, tester_route_word(
	    CHECK_EITHER, ROUTE_SNARF_MATCH, true), ROW_SPARE))
		return (false);
	return (read_register(context, machine, REG_MATCH_BOX, boxes));
}

/*
 * MATCH-BOX-TESTER-PARALLEL's steps on a fresh machine of kind k:
 * ROUTER-INIT-CODE and SET-CUBE-CONTROL; the boxes written 0, then
 * MATCH-BOX-INIT, after which every box must read 1, since latching
 * message-present sets them; then each heart-out word from 0 to 63 alone
 * through EXECUTE-MATCH-SEQUENCE-BY-CHIP-TYPE, the boxes against the
 * tester's simulation of the kind's location table.
 */
static bool
match_box_test(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, const box_table_t *table, uint32_t *checked,
    uint32_t *mismatches)
{
	uint16_t got[CHIPS];

	set_cube_control_defaults(machine);
	if (!router_init_code(context, machine, k))
		return (false);
	if (!write_register(context, machine, REG_MATCH_BOX, 0))
		return (false);
	if (!set_message_p(context, machine, k))
		return (false);
	if (!check_register(context, machine, k, "boxes after latching "
	    "message-present", 0, REG_MATCH_BOX, 0xffff,
	    (uint16_t)low_bits(k->boxes), checked, mismatches))
		return (false);
	for (uint16_t word = 0; word < 64; word++) {
		if (!match_sequence(context, machine, k, &word, 1, got))
			return (false);
		compare(context, "match boxes", k, word, "heart-out", word,
		    got, simulate_boxes(table, &word, 1), mismatches);
		*checked += CHIPS;
	}
	return (true);
}

/*
 * MATCH-BOX-TESTER-PARALLEL (match-box-tester.lisp, SHA-256
 * 346834e3a535470b900b082bf48f2bd9c67e0171771508838a64bf6fd52955ce) on
 * kind k, as match_box_test() runs it.
 */
static void
run_match_box(test_context_t *context, const tester_kind_t *k,
    const box_table_t *table)
{
	uint32_t checked = 0, mismatches = 0;
	array_gen_machine_t machine;

	if (!open_kind(context, &machine, k))
		return;
	if (match_box_test(context, &machine, k, table, &checked,
	    &mismatches))
		report(context, "match-box test", k, checked, mismatches);
	array_gen_machine_destroy(&machine);
}

static void
test_match_box(test_context_t *context)
{
	if (!load_tester(context, &constants_file))
		return;
	for (size_t i = 0; i < CM2_NITEMS(kinds); i++) {
		box_table_t table;

		if (read_box_table(context, &kinds[i], &table))
			run_match_box(context, &kinds[i], &table);
	}
}

/* The combining functions by register 23's fop (BETA p. 17). */
enum { FOP_MAX, FOP_ADD, FOP_OR, FOP_OVERWRITE, FOP_COUNT };

/*
 * The value a class combines under fop, for the function-box tester's
 * oracle: max and add of the values, OR, and overwrite the root's,
 * values[0].
 */
static uint32_t
combine_values(uint32_t fop, const uint32_t *values, uint32_t count)
{
	uint32_t result = fop == FOP_ADD ? 0 : values[0];

	for (uint32_t i = fop == FOP_ADD ? 0 : 1; i < count; i++) {
		switch (fop) {
		case FOP_MAX:
			result = values[i] > result ? values[i] : result;
			break;
		case FOP_ADD:
			result += values[i];
			break;
		case FOP_OR:
			result |= values[i];
			break;
		default:
			break;
		}
	}
	return (result);
}

/*
 * The slice of value a send presents at step s of slices: max sends the
 * most significant slice first, as its drop-out needs; the others send
 * the least significant first (function-box-tester.lisp,
 * CONSTRUCT-FULL-TEST and the two-buffer tests).
 */
static uint32_t
slice_bit(uint32_t fop, uint32_t value, uint32_t s, uint32_t slices)
{
	uint32_t bit = fop == FOP_MAX ? slices - 1 - s : s;

	return (value >> bit & 1);
}

/*
 * SET-FOP: register 23 with ROUTER-INIT-CODE's mode and the function in
 * its fop field.
 */
static bool
set_fop(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, uint32_t fop)
{
	return (write_register(context, machine, REG_ROUTER_MODE,
	    (uint16_t)((k->mode & ~MODE_FOP_MASK) | fop)));
}

/*
 * SEND-SLICE-TO-COMBINER-BY-CHIP-TYPE with deliver-p 0: heart-out takes
 * word by a write of register 28 and a ROUTE with odd 1 writes the router
 * output into the low half of the buffer word at row.
 */
static bool
send_slice(test_context_t *context, array_gen_machine_t *machine,
    uint16_t word, uint32_t row)
{
	if (!write_register(context, machine, REG_HEART, word))
		return (false);
	return (issue(context, machine, ARRAY_OP_ROUTE, tester_route_word(
	    CHECK_EITHER, ROUTE_SNARF_NONE, true), row));
}

/* The low half of a buffer word on every chip, under mask. */
static void
buffer_half(array_gen_machine_t *machine, uint32_t row, uint16_t mask,
    uint16_t got[CHIPS])
{
	for (uint32_t chip = 0; chip < CHIPS; chip++) {
		cm2_array_item_t item = {
			.kind = CM2_ARRAY_ITEM_MEMORY,
			.field = CM2_ARRAY_MEMORY_DATA, .chip = chip,
			.row = row,
		};
		cm2_array_view_t view;
		uint64_t value = UINT64_MAX;

		if (cm2_array_observe(machine->array, CM2_ARRAY_NOW, &view,
		    NULL) == CM2_OK)
			(void)cm2_array_read(&view, &item, &value, NULL);
		got[chip] = (uint16_t)(value & mask);
	}
}

/*
 * The two rows a single set box joins: the lower row is the root, TMC's
 * combining buffer, into which the higher, its matching buffer, folds.
 */
typedef struct box_pair {
	uint32_t	root;
	uint32_t	folded;
} box_pair_t;

/*
 * The two-buffer tests of FUNCTION-BOX-TESTER-PARALLEL for one heart-out
 * sequence, which leaves the one box joining pair's rows set: for each
 * function, and for every two-slice message of the root and of the
 * folded row, the sequence run again and its boxes checked, SET-FOP, and
 * the two slices sent, every other combining row sending the complement
 * of the root's slices. The root's buffer bits must hold the combination,
 * every other row but the folded one its own bits
 * (EXECUTE-FUNCTION-BOX-TEST and COMPILE-TEST-PATTERN; the folded row is
 * masked). The tester's eight cases are among these.
 */
static bool
run_two_buffer_tests(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, const uint16_t words[4], uint16_t want_boxes,
    const box_pair_t *pair, size_t pattern, uint32_t *checked,
    uint32_t *mismatches)
{
	uint16_t mask = (uint16_t)(low_bits(k->combining) &
	    ~(1U << pair->folded));
	uint16_t got[CHIPS];

	for (uint32_t fop = 0; fop < FOP_COUNT; fop++) {
		for (uint32_t messages = 0; messages < 16; messages++) {
			uint32_t values[2] = { messages & 3, messages >> 2 };
			uint32_t other = ~values[0] & 3;
			uint32_t result = combine_values(fop, values, 2) & 3;

			if (!match_sequence(context, machine, k, words, 4, got))
				return (false);
			compare(context, "match boxes", k, pattern, "message",
			    messages, got, want_boxes, mismatches);
			if (!set_fop(context, machine, k, fop))
				return (false);
			for (uint32_t s = 0; s < 2; s++) {
				uint32_t word = 0;

				for (uint32_t r = 0; r < k->combining; r++) {
					uint32_t value = r == pair->root ?
					    values[0] : r == pair->folded ?
					    values[1] : other;

					word |= slice_bit(fop, value, s, 2) <<
					    r;
				}
				if (!send_slice(context, machine,
				    (uint16_t)word, ROW_BUFFER + s))
					return (false);
			}
			for (uint32_t s = 0; s < 2; s++) {
				uint32_t want = 0;

				for (uint32_t r = 0; r < k->combining; r++) {
					uint32_t value = r == pair->root ?
					    result : other;

					want |= slice_bit(fop, value, s, 2) <<
					    r;
				}
				buffer_half(machine, ROW_BUFFER + s, mask, got);
				compare(context, "combined slice", k, pattern,
				    "slice", s, got, (uint16_t)(want & mask),
				    mismatches);
			}
			*checked += 3 * CHIPS;
		}
	}
	return (true);
}

/* The number of bits value needs, HAULONG. */
static uint32_t
bit_length(uint32_t value)
{
	uint32_t n = 0;

	while (value >> n != 0)
		n++;
	return (n);
}

/* The message sets of the all-buffer tests, run_all_buffer_tests(). */
enum {
	SET_TMC_FIRST,		/* the tester's test 1: row r sends r + 1 */
	SET_TMC_SECOND,		/* the tester's test 2, tmc_second_messages() */
	SET_OURS,		/* ours: row r sends (5r + 3) mod 8 */
	SET_COUNT
};

#define COMBINING_MAX	6	/* K of a Boxer */

/*
 * The messages of the tester's second all-buffer test of function fop
 * on kind k, row r's message at index r, buffer 0 first:
 * CONSTRUCT-FULL-TEST's message lists in
 * *function-box-eunuch-full-test-patterns* and
 * *function-box-boxer-full-test-patterns* (function-box-tester.lisp,
 * SHA-256 1c243183c3b7a0e271b8a391e99ac5e2956fb2482e6cc8c0976ca4468621dadb).
 * The lists are arguments of function calls in the file, not lists the
 * reader of tests/support/lisp_list.c reads, so their values are
 * restated here.
 */
static const uint32_t *
tmc_second_messages(const tester_kind_t *k, uint32_t fop)
{
	static const uint32_t beta[FOP_COUNT][COMBINING_MAX] = {
		[FOP_MAX] = { 2, 3, 4, 3 },
		[FOP_ADD] = { 2, 3, 4, 3 },
		[FOP_OR] = { 2, 4, 2, 2 },
		[FOP_OVERWRITE] = { 2, 3, 4, 3 },
	};
	static const uint32_t boxer[FOP_COUNT][COMBINING_MAX] = {
		[FOP_MAX] = { 2, 3, 4, 3, 2, 1 },
		[FOP_ADD] = { 2, 3, 4, 3, 2, 1 },
		[FOP_OR] = { 2, 6, 4, 2, 2, 4 },
		[FOP_OVERWRITE] = { 2, 3, 4, 3, 2, 1 },
	};

	return (k->kind == CM2_CHIP_BETA ? beta[fop] : boxer[fop]);
}

/* Row r's message in message set set of function fop on kind k. */
static uint32_t
all_buffer_message(const tester_kind_t *k, uint32_t fop, uint32_t set,
    uint32_t r)
{
	switch (set) {
	case SET_TMC_FIRST:
		return (r + 1);
	case SET_TMC_SECOND:
		return (tmc_second_messages(k, fop)[r]);
	default:
		return ((5 * r + 3) % 8);
	}
}

/*
 * One all-buffer test: every box set by a heart-out word of 0, so every
 * combining row folds into row 0; SET-FOP; a message in every combining
 * row, sent in as many slices as the larger of the result and the
 * largest message needs (CONSTRUCT-FULL-TEST); row 0's buffer bit of
 * each slice must be the result's.
 */
static bool
all_buffer_test(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, uint32_t fop, uint32_t set, uint32_t *checked,
    uint32_t *mismatches)
{
	static const uint16_t match_all = 0;
	uint32_t messages[COMBINING_MAX], largest = 0, result, slices;
	size_t pattern = fop * SET_COUNT + set;
	uint16_t got[CHIPS];

	for (uint32_t r = 0; r < k->combining; r++) {
		messages[r] = all_buffer_message(k, fop, set, r);
		largest = messages[r] > largest ? messages[r] : largest;
	}
	result = combine_values(fop, messages, k->combining);
	slices = bit_length(result > largest ? result : largest);

	if (!match_sequence(context, machine, k, &match_all, 1, got))
		return (false);
	if (!set_fop(context, machine, k, fop))
		return (false);
	for (uint32_t s = 0; s < slices; s++) {
		uint32_t word = 0;

		for (uint32_t r = 0; r < k->combining; r++)
			word |= slice_bit(fop, messages[r], s, slices) << r;
		if (!send_slice(context, machine, (uint16_t)word,
		    ROW_BUFFER + s))
			return (false);
	}
	for (uint32_t s = 0; s < slices; s++) {
		buffer_half(machine, ROW_BUFFER + s, 1, got);
		compare(context, "row 0 of the result", k, pattern, "slice", s,
		    got, (uint16_t)slice_bit(fop, result, s, slices),
		    mismatches);
		*checked += CHIPS;
	}
	return (true);
}

/*
 * The all-buffer tests of FUNCTION-BOX-TESTER-PARALLEL: for each function
 * the tester's two message sets and one of ours, which gives some rows
 * the message 0 (all_buffer_test()).
 */
static bool
run_all_buffer_tests(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, uint32_t *checked, uint32_t *mismatches)
{
	for (uint32_t fop = 0; fop < FOP_COUNT; fop++) {
		for (uint32_t set = 0; set < SET_COUNT; set++) {
			if (!all_buffer_test(context, machine, k, fop, set,
			    checked, mismatches))
				return (false);
		}
	}
	return (true);
}

/*
 * The rows the first box the tester's simulation leaves set after a
 * heart-out sequence joins, in the location table's order; false when
 * boxes holds none of the table's boxes.
 */
static bool
first_set_box(const box_table_t *table, uint16_t boxes, box_pair_t *pair)
{
	for (uint32_t b = 0; b < table->count; b++) {
		if ((boxes >> table->box[b].bit & 1) == 0)
			continue;
		pair->root = table->box[b].low_row;
		pair->folded = table->box[b].high_row;
		return (true);
	}
	return (false);
}

/*
 * FUNCTION-BOX-TESTER-PARALLEL's steps on kind k, from the state the
 * match-box tester leaves (ROUTER-INIT-CODE and SET-CUBE-CONTROL):
 * message-present in every row; then for each of the kind's heart-out
 * sequences, the two rows that must combine (first_set_box()) and the
 * two-buffer tests on them (run_two_buffer_tests()); then the all-buffer
 * tests. name names the sequences' list in failures.
 */
static bool
function_box_test(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, const box_table_t *table,
    const lisp_list_t *sequences, const char *name, uint32_t *checked,
    uint32_t *mismatches)
{
	set_cube_control_defaults(machine);
	if (!router_init_code(context, machine, k))
		return (false);
	if (!set_message_p(context, machine, k))
		return (false);
	for (size_t p = 0; p < sequences->outer; p++) {
		uint16_t words[4];
		uint16_t boxes;
		box_pair_t pair;

		for (size_t w = 0; w < 4; w++)
			words[w] = lisp_list_at(sequences, p, w);
		boxes = simulate_boxes(table, words, 4);
		if (!TEST_REQUIRE(context, first_set_box(table, boxes, &pair),
		    "%s sequence %zu leaves no box set", name, p))
			return (false);
		if (!run_two_buffer_tests(context, machine, k, words, boxes,
		    &pair, p, checked, mismatches))
			return (false);
	}
	return (run_all_buffer_tests(context, machine, k, checked,
	    mismatches));
}

/*
 * FUNCTION-BOX-TESTER-PARALLEL (function-box-tester.lisp, SHA-256
 * 1c243183c3b7a0e271b8a391e99ac5e2956fb2482e6cc8c0976ca4468621dadb) on
 * kind k, as function_box_test() runs it, with the kind's heart-out
 * sequences from the match-box tester's list
 * (*eunuch-match-box-test-patterns*, *boxer-match-box-test-patterns*).
 * Each send's combined value is in the buffer word its own ROUTE writes,
 * right after the heart-out write, which places the router output
 * before the ejector.
 */
static void
run_function_box(test_context_t *context, const tester_kind_t *k,
    const box_table_t *table)
{
	static const size_t sequence_shape[] = { 4 };
	uint32_t checked = 0, mismatches = 0;
	array_gen_machine_t machine;
	lisp_list_t sequences;
	char name[64];

	(void)snprintf(name, sizeof(name), "*%s-match-box-test-patterns*",
	    k->list_name);
	if (!read_tester_list(context, &match_box_file, name, sequence_shape,
	    1, &sequences))
		return;
	if (open_kind(context, &machine, k)) {
		if (function_box_test(context, &machine, k, table, &sequences,
		    name, &checked, &mismatches))
			report(context, "function-box test", k, checked,
			    mismatches);
		array_gen_machine_destroy(&machine);
	}
	lisp_list_free(&sequences);
}

static void
test_function_box(test_context_t *context)
{
	if (!load_tester(context, &constants_file))
		return;
	if (!load_tester(context, &match_box_file))
		return;
	for (size_t i = 0; i < CM2_NITEMS(kinds); i++) {
		box_table_t table;

		if (read_box_table(context, &kinds[i], &table))
			run_function_box(context, &kinds[i], &table);
	}
}

/*
 * A parity command as the message-parity tester gives each one: a STORE
 * carrying code, the ROUTE with odd 0 that carries it out on the buffer
 * word at row, the ROUTE's LOADA when with_loada, and a STORE of the
 * no-op command.
 */
static bool
parity_command(test_context_t *context, array_gen_machine_t *machine,
    uint32_t code, uint32_t row, bool with_loada)
{
	uint16_t route = tester_route_word(CHECK_EITHER, ROUTE_SNARF_NONE,
	    false);

	if (!parity_store(context, machine, code))
		return (false);
	if (!issue(context, machine, ARRAY_OP_ROUTE, route, row))
		return (false);
	if (with_loada) {
		if (!issue(context, machine, ARRAY_OP_LOADA, 0, ROW_ZERO))
			return (false);
	}
	return (parity_store(context, machine, PARITY_NOP));
}

/* A ROUTE with odd 0 on the buffer word at row and its LOADA. */
static bool
pump_route(test_context_t *context, array_gen_machine_t *machine,
    uint32_t row)
{
	return (route_then_loada(context, machine, tester_route_word(
	    CHECK_EITHER, ROUTE_SNARF_NONE, false), row));
}

/*
 * TEST-BACKWARD-MESSAGE-P (msg-parity-tester.lisp): ROUTER-INIT-CODE,
 * message-present in every row and every buffer full; then for each row
 * i a buffer word holding a 1 in row i and the filler bit that keeps the
 * half even, a ROUTE and a LOADA that bring it into RBI, and
 * clear-parity-fwd-and-latch-message-p-bwd carried out by a ROUTE whose
 * rows take it, after which backward message-present (register 20's
 * upper field) must hold row i alone.
 */
static bool
run_backward_message_p(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, uint32_t *checked, uint32_t *mismatches)
{
	uint16_t backward_mask = (uint16_t)(low_bits(k->rows) << k->rows);

	if (!router_init_code(context, machine, k))
		return (false);
	if (!set_message_p(context, machine, k))
		return (false);
	if (!set_empty_p(context, machine, k, 0))
		return (false);
	for (uint32_t i = 0; i < k->rows; i++) {
		uint16_t present = (uint16_t)(1U << i);

		put_word(machine, ROW_BUFFER, (uint16_t)(present | 0x80));
		if (!pump_route(context, machine, ROW_BUFFER))
			return (false);
		if (!parity_command(context, machine,
		    PARITY_CLEAR_FWD_LATCH_MSGP_BWD, ROW_BUFFER, true))
			return (false);
		if (!check_register(context, machine, k, "backward "
		    "message-present", i, REG_MESSAGE_PRESENT, backward_mask,
		    (uint16_t)(present << k->rows), checked, mismatches))
			return (false);
	}
	return (true);
}

/*
 * The forward test's patterns, two buffer slices each with the filler bit
 * 7 keeping every half even, as *msg-parity-test-patterns*'s comments
 * describe them: every row 1 in both slices; 0, then every row 1; both 0;
 * then, for each row b of seven, row b's 1 and the filler, then 0.
 */
#define PARITY_PATTERNS	10

static void
parity_pattern(uint32_t p, uint16_t slices[PARITY_SLICES])
{
	switch (p) {
	case 0:
		slices[0] = slices[1] = 0xff;
		break;
	case 1:
		slices[0] = 0;
		slices[1] = 0xff;
		break;
	case 2:
		slices[0] = slices[1] = 0;
		break;
	default:
		slices[0] = (uint16_t)(0x80 | 1U << (p - 3));
		slices[1] = 0;
		break;
	}
}

/*
 * The set-up of TEST-FORWARD-MESSAGE-P (msg-parity-tester.lisp):
 * ROUTER-INIT-CODE, the dimension registers reset, errors masked,
 * SET-CUBE-CONTROL, message-present in every row, every buffer full.
 */
static bool
forward_message_p_set_up(test_context_t *context,
    array_gen_machine_t *machine, const tester_kind_t *k)
{
	if (!router_init_code(context, machine, k))
		return (false);
	if (!reset_heart(context, machine, NULL))
		return (false);
	if (!reset_errors(context, machine, false))
		return (false);
	set_cube_control_defaults(machine);
	if (!set_message_p(context, machine, k))
		return (false);
	return (set_empty_p(context, machine, k, 0));
}

/*
 * One pattern of TEST-FORWARD-MESSAGE-P, its two slices in two buffer
 * words, in the tester's three stages. The generator: clear-parity-fwd,
 * after which Backward-Parity, the input-end unit, must read 0; two
 * ROUTEs on the slices and one more; select-parity-fwd carried out by
 * the ROUTE that sends the parity, after which Backward-Parity must
 * hold each row's parity of the two slices. The heart: the tester's
 * count of ROUTEs, the heart's width less one less the slices, pumps the
 * message to the heart's far edge; clear-parity-bwd, after which
 * Forward-Parity, the output-end unit, must read 0; two ROUTEs, before each of which heart-out must hold the
 * next slice. The checker: one more ROUTE pumps the parity bit through,
 * and enable-parity-error-fwd is carried out by the checking ROUTE,
 * after which Forward-Parity must read 0 and the error code none. Every
 * ROUTE but the checking one is followed by a LOADA.
 */
static bool
forward_message_p_pattern(test_context_t *context,
    array_gen_machine_t *machine, const tester_kind_t *k, uint32_t p,
    uint32_t *checked, uint32_t *mismatches)
{
	uint16_t rows = (uint16_t)low_bits(k->rows);
	uint16_t generator_mask = (uint16_t)(rows << k->rows);
	uint16_t slices[PARITY_SLICES], codes[CHIPS];
	uint32_t parity;

	parity_pattern(p, slices);
	parity = (slices[0] ^ slices[1]) & rows;
	put_word(machine, ROW_BUFFER, slices[0]);
	put_word(machine, ROW_BUFFER + 1, slices[1]);
	if (!reset_errors(context, machine, false))
		return (false);

	/* The generator cleared, the slices in, the parity sent. */
	if (!parity_command(context, machine, PARITY_CLEAR_FWD,
	    ROW_ZERO_ROUTE, true))
		return (false);
	if (!check_register(context, machine, k, "Backward-Parity cleared",
	    p, REG_PARITY_ERRORS, generator_mask, 0, checked, mismatches))
		return (false);
	for (uint32_t s = 0; s < PARITY_SLICES; s++) {
		if (!pump_route(context, machine, ROW_BUFFER + s))
			return (false);
	}
	if (!pump_route(context, machine, ROW_ZERO_ROUTE))
		return (false);
	if (!parity_command(context, machine, PARITY_SELECT_FWD,
	    ROW_ZERO_ROUTE, true))
		return (false);
	if (!check_register(context, machine, k, "Backward-Parity generated",
	    p, REG_PARITY_ERRORS, generator_mask, (uint16_t)(parity <<
	    k->rows), checked, mismatches))
		return (false);

	/* Through the heart, the checker cleared, the slices out. */
	for (int i = 0; i < HEART_WIDTH - 1 - PARITY_SLICES; i++) {
		if (!pump_route(context, machine, ROW_ZERO_ROUTE))
			return (false);
	}
	if (!parity_command(context, machine, PARITY_CLEAR_BWD,
	    ROW_ZERO_ROUTE, true))
		return (false);
	if (!check_register(context, machine, k, "Forward-Parity cleared", p,
	    REG_PARITY_ERRORS, rows, 0, checked, mismatches))
		return (false);
	for (uint32_t s = 0; s < PARITY_SLICES; s++) {
		if (!check_register(context, machine, k, "heart-out", p,
		    REG_HEART, rows, slices[s], checked, mismatches))
			return (false);
		if (!pump_route(context, machine, ROW_ZERO_ROUTE))
			return (false);
	}

	/* The parity bit through the checker, and the check. */
	if (!pump_route(context, machine, ROW_ZERO_ROUTE))
		return (false);
	if (!parity_command(context, machine, PARITY_ENABLE_ERROR_FWD,
	    ROW_ZERO_ROUTE, false))
		return (false);
	if (!check_register(context, machine, k, "Forward-Parity checked", p,
	    REG_PARITY_ERRORS, rows, 0, checked, mismatches))
		return (false);
	if (!read_error_codes(context, machine, codes))
		return (false);
	compare(context, "error code", k, p, "pattern", p, codes, 0,
	    mismatches);
	*checked += CHIPS;
	return (true);
}

/* TEST-FORWARD-MESSAGE-P (msg-parity-tester.lisp) on kind k. */
static bool
run_forward_message_p(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, uint32_t *checked, uint32_t *mismatches)
{
	if (!forward_message_p_set_up(context, machine, k))
		return (false);
	for (uint32_t p = 0; p < PARITY_PATTERNS; p++) {
		if (!forward_message_p_pattern(context, machine, k, p, checked,
		    mismatches))
			return (false);
	}
	return (true);
}

/*
 * TEST-MSG-PARITY-ERRORS (msg-parity-tester.lisp), after the forward
 * test: message-present in every row; for each row i, errors masked, a 1
 * written to row i of Forward-Parity, the output-end unit's first latch,
 * a LOADA that, the tester's comment says, puts the bad parity in both
 * latches, and enable-parity-error-fwd carried out by the checking
 * ROUTE, after which the error code must be message parity; then the
 * same with register 25 written 0, after which it must be none.
 */
static bool
run_parity_errors(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, uint32_t *checked, uint32_t *mismatches)
{
	uint16_t codes[CHIPS];

	if (!set_message_p(context, machine, k))
		return (false);
	for (uint32_t i = 0; i <= k->rows; i++) {
		bool error_row = i < k->rows;

		if (!reset_errors(context, machine, false))
			return (false);
		if (!write_register(context, machine, REG_PARITY_ERRORS,
		    (uint16_t)(error_row ? 1U << i : 0)))
			return (false);
		if (!issue(context, machine, ARRAY_OP_LOADA, 0, ROW_ZERO))
			return (false);
		if (!parity_command(context, machine, PARITY_ENABLE_ERROR_FWD,
		    ROW_ZERO_ROUTE, false))
			return (false);
		if (!read_error_codes(context, machine, codes))
			return (false);
		compare(context, "error code", k, i, "row", i, codes,
		    error_row ? ERROR_MESSAGE_PARITY : 0, mismatches);
		*checked += CHIPS;
	}
	return (true);
}

/* MSG-PARITY-TESTER-PARALLEL's three tests in its order on one machine. */
static bool
msg_parity_test(test_context_t *context, array_gen_machine_t *machine,
    const tester_kind_t *k, uint32_t *checked, uint32_t *mismatches)
{
	if (!run_backward_message_p(context, machine, k, checked, mismatches))
		return (false);
	if (!run_forward_message_p(context, machine, k, checked, mismatches))
		return (false);
	return (run_parity_errors(context, machine, k, checked, mismatches));
}

/*
 * MSG-PARITY-TESTER-PARALLEL (msg-parity-tester.lisp, SHA-256
 * efe4a3b13e6728069e065e9d721acb0665a2fb9f353246b747b3981d2e49a61c) on
 * kind k, as msg_parity_test() runs it.
 */
static void
run_msg_parity(test_context_t *context, const tester_kind_t *k)
{
	uint32_t checked = 0, mismatches = 0;
	array_gen_machine_t machine;

	if (!open_kind(context, &machine, k))
		return;
	if (msg_parity_test(context, &machine, k, &checked, &mismatches))
		report(context, "message-parity test", k, checked, mismatches);
	array_gen_machine_destroy(&machine);
}

static void
test_msg_parity(test_context_t *context)
{
	for (size_t i = 0; i < CM2_NITEMS(kinds); i++)
		run_msg_parity(context, &kinds[i]);
}

/* One reader input and what it must give. */
typedef struct reader_case {
	const char	*what;
	const char	*text;
	size_t		 inner;		/* 0 for a flat list */
	size_t		 outer;		/* items read; 0 for a refusal */
	uint16_t	 first, last;	/* the first and last integers */
} reader_case_t;

/*
 * The reader of tests/support/lisp_list.c on good and hostile input: it
 * finds the parameter outside comments and strings and whatever its
 * indentation and case; it refuses, leaving the list empty, a truncated
 * list, an integer above 0xFFFF, a negative number, a symbol, a list of
 * the wrong count, input nested deeper than the shape, an empty list, a
 * missing parameter, an unended comment or string and a list longer than
 * its bound.
 */
static void
test_reader(test_context_t *context)
{
	static const reader_case_t inputs[] = {
		{ "flat", "(defparameter *a* '(1 #x1F 3))", 0, 3, 1, 3 },
		{ "nested and indented",
		    "(eval-when (x)\n  (defparameter *a*\n '((1 2) (3 4))))",
		    2, 2, 1, 4 },
		{ "after a commented one",
		    ";(defparameter *a* '(9))\n(defparameter *a* '(1))", 0, 1,
		    1, 1 },
		{ "after a block comment",
		    "#| #| (defparameter *a* '(9)) |# |#\n"
		    "(defparameter *a* '(2))", 0, 1, 2, 2 },
		{ "after a string",
		    "\"(defparameter *a* '(9))\" (defparameter *a* '(3))", 0, 1,
		    3, 3 },
		{ "after a quote character",
		    "#\\\" (defparameter *a* '(7)) \"", 0, 1, 7, 7 },
		{ "after a semicolon character",
		    "#\\; (defparameter *a* '(8))", 0, 1, 8, 8 },
		{ "upper case", "(DEFPARAMETER *A* '(4 ; four\n))", 0, 1, 4,
		    4 },
		{ "not a longer name",
		    "(defparameter *a-b* '(9)) (defparameter *a* '(5))", 0, 1,
		    5, 5 },
		{ "truncated", "(defparameter *a* '(1 2", 0, 0, 0, 0 },
		{ "too large", "(defparameter *a* '(65536))", 0, 0, 0, 0 },
		{ "negative", "(defparameter *a* '(-1))", 0, 0, 0, 0 },
		{ "a symbol", "(defparameter *a* '(1 foo))", 0, 0, 0, 0 },
		{ "digits then a symbol", "(defparameter *a* '(12x))", 0, 0, 0,
		    0 },
		{ "a short inner list",
		    "(defparameter *a* '((1 2) (3)))", 2, 0, 0, 0 },
		{ "deeper than the shape",
		    "(defparameter *a* '(1 ((((((2)))))))", 0, 0, 0, 0 },
		{ "empty", "(defparameter *a* '())", 0, 0, 0, 0 },
		{ "missing", "(defparameter *b* '(1))", 0, 0, 0, 0 },
		{ "an unended comment", "#| (defparameter *a* '(1))", 0, 0, 0,
		    0 },
		{ "an unended string", "\" (defparameter *a* '(1))", 0, 0, 0,
		    0 },
		{ "no quote", "(defparameter *a*", 0, 0, 0, 0 },
		{ "a quote in a comment after the name",
		    "(defparameter *a* ; '(9)\n '(1))", 0, 1, 1, 1 },
		{ "a quote in a block comment after the name",
		    "(defparameter *a* #|'(9)|# '(1))", 0, 1, 1, 1 },
		{ "a symbol for a value",
		    "(defparameter *a* nil) (defparameter *b* '(7))", 0, 0, 0,
		    0 },
		{ "a number for a value",
		    "(defparameter *a* 5) (defparameter *b* '(7))", 0, 0, 0,
		    0 },
	};

	for (size_t i = 0; i < CM2_NITEMS(inputs); i++) {
		const reader_case_t *rc = &inputs[i];
		lisp_list_t list;
		cm2_error_t error = { 0 };
		cm2_status_t status = lisp_parameter(rc->text,
		    strlen(rc->text), "*a*", &rc->inner, rc->inner != 0 ? 1 : 0,
		    &list, &error);

		if (rc->outer == 0) {
			TEST_CHECK(context, status == CM2_ERR_INVALID &&
			    list.values == NULL && list.outer == 0, "%s: "
			    "status %d, %zu items", rc->what, (int)status,
			    list.outer);
		} else if (TEST_REQUIRE(context, status == CM2_OK, "%s: %s",
		    rc->what, error.message)) {
			size_t n = list.outer * list.stride;

			TEST_CHECK(context, list.outer == rc->outer &&
			    list.values[0] == rc->first &&
			    list.values[n - 1] == rc->last, "%s: %zu items, "
			    "first %u, last %u", rc->what, list.outer,
			    list.values[0], list.values[n - 1]);
		}
		lisp_list_free(&list);
	}
}

/*
 * A list of LISP_LIST_ITEMS_MAX integers reads and one more is refused; a
 * text of LISP_LIST_FILE_MAX_BYTES reads and one byte more is refused.
 */
static void
test_reader_bound(test_context_t *context)
{
	static const char parameter[] = "(defparameter *a* '(1))";
	size_t size = LISP_LIST_FILE_MAX_BYTES + 1;
	char *text = malloc(size);
	lisp_list_t list;
	cm2_error_t error = { 0 };

	if (!TEST_REQUIRE(context, text != NULL, "out of memory"))
		return;
	for (int extra = 0; extra < 2; extra++) {
		size_t at = (size_t)snprintf(text, size,
		    "(defparameter *a* '(");

		for (int i = 0; i < LISP_LIST_ITEMS_MAX + extra; i++) {
			text[at++] = '1';
			text[at++] = ' ';
		}
		text[at++] = ')';
		TEST_CHECK(context, (lisp_parameter(text, at, "*a*", NULL, 0,
		    &list, &error) == CM2_OK) == (extra == 0) &&
		    list.outer == (extra == 0 ? LISP_LIST_ITEMS_MAX : 0),
		    "%d items over the bound: %zu read", extra, list.outer);
		lisp_list_free(&list);
	}
	for (int extra = 0; extra < 2; extra++) {
		size_t length = LISP_LIST_FILE_MAX_BYTES + (size_t)extra;

		memset(text, ' ', length);
		bcopy(parameter, text + length - strlen(parameter),
		    strlen(parameter));
		TEST_CHECK(context, (lisp_parameter(text, length, "*a*", NULL,
		    0, &list, &error) == CM2_OK) == (extra == 0) &&
		    list.outer == (extra == 0 ? 1 : 0), "a text %d bytes over "
		    "the bound: %zu read", extra, list.outer);
		lisp_list_free(&list);
	}
	free(text);
}

static const test_case_t cases[] = {
	TEST_CASE(test_reader),
	TEST_CASE(test_reader_bound),
	TEST_CASE(test_forward_switch),
	TEST_CASE(test_backward_switch),
	TEST_CASE(test_hold_merge),
	TEST_CASE(test_column),
	TEST_CASE(test_ejector),
	TEST_CASE(test_grant),
	TEST_CASE(test_injector),
	TEST_CASE(test_snarfifier),
	TEST_CASE(test_match_box),
	TEST_CASE(test_function_box),
	TEST_CASE(test_msg_parity),
};

int
main(void)
{
	int status = test_main("router_testers", cases, CM2_NITEMS(cases));

	cm2_input_free(&heart.input);
	cm2_input_free(&match_box_file.input);
	cm2_input_free(&constants_file.input);
	return (status);
}

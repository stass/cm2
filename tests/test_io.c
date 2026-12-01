/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The I/O system (src/io/), under each fast-path set: the part's decode
 * of IO-CNTL and the I/O select, the array's bus-read rule, the select,
 * register reads that no board answers, a command the board answers, the
 * part's creation and hooks, and the decode's check that only parts the
 * bundle field table lists as reading INSTR declare reads_instr. The
 * one-pass admission of I/O commands is in test_array_api.c, the ready
 * line in the sequencer's and the FEBI's suites, the io key in
 * test_config.c and the presence test in tests/array/io-presence.cm2t.
 *
 * With CM2_RUNTIME_DIR naming the cm-runtime-6104 directory of CMOST
 * 6.1.1, test_image_io_words reads microcode-cm2/paris-ucode.cs and
 * counts its I/O and READ words against research survey 70, decoding
 * each through the array; without the variable it is skipped with a
 * message. Nothing of the image is written into this file, and the test
 * prints counts only.
 */

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/assets.h>
#include <cm2/budget.h>
#include <cm2/bundle.h>
#include <cm2/config.h>
#include <cm2/inference.h>
#include <cm2/microcode.h>
#include <cm2/sha256.h>
#include <cm2/testprog.h>

#include "array/array_impl.h"
#include "array/array_tables.h"
#include "array/array_types.h"
#include "array/generator.h"
#include "array/part.h"
#include "io/io.h"
#include "io/io_impl.h"
#include "seq/microword.h"
#include "seq/microword_form_gen.h"

#include "harness.h"

#define ITEM(name)	ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_##name)

/* IO-CNTL's codes [companion 3.11]. */
#define IO_CNTL_READ_REG	1
#define IO_CNTL_WRITE_REG	2
#define IO_CNTL_RESERVED	7

static const cm2_io_config_t io_none = { .framebuffer = false };
static const cm2_io_config_t board_1_1 = {
	.framebuffer = true, .backplane = 1, .board_id = 1,
};

/* --- Programs ----------------------------------------------------------- */

typedef struct program_site {
	test_context_t	*context;
	const char	*file;
	int		 line;
} program_site_t;

static void
report_failure(void *self, uint32_t line, const char *message)
{
	program_site_t *site = self;

	test_fail(site->context, site->file, site->line, "program line %u: %s",
	    line, message);
}

/*
 * Parse and run a program that must pass, differentially, under the
 * case's fast paths; it must check something.
 */
static void
run_program(test_context_t *context, const char *file, int line,
    const char *text)
{
	program_site_t site = { context, file, line };
	cm2_testprog_options_t options;
	cm2_testprog_result_t result;
	cm2_testprog_t *program;
	cm2_error_t error;
	uint32_t error_line;

	if (!test_check_status(context, file, line,
	    cm2_testprog_parse(text, strlen(text), &program, &error_line,
	    &error), CM2_OK, &error))
		return;
	bzero(&options, sizeof(options));
	options.fastpaths = context->fastpaths;
	options.fastpath_label = context->fastpath_label;
	options.differential = true;
	options.report = report_failure;
	options.report_self = &site;
	(void)test_check_status(context, file, line,
	    cm2_testprog_run(program, &options, &result, &error), CM2_OK,
	    &error);
	cm2_testprog_free(program);
	if (result.expectations == 0)
		test_fail(context, file, line, "the program checked nothing");
}

#define RUN(context, text)	\
	run_program((context), __FILE__, __LINE__, (text))

/* --- Decode ------------------------------------------------------------- */

/*
 * The part's decode, on a machine without a board and on one with a
 * board: IO-CNTL 0 leaves the slot idle; codes 1 to 6 fill it with the
 * command, the bank, the select and, for WRITE-REG, INSTR; code 7 is a
 * decode-time stop. No action declares a memory read, rows or node-local
 * work; READ-REG alone declares reads_bus and WRITE-REG alone
 * reads_instr; WRITE-BLOCK reads the chips' global latch and
 * Global-Enable; only a machine with a board declares a stop, and only
 * its READ-REG a bus.
 */
static void
test_decode(test_context_t *context)
{
	static const struct {
		io_command_t	command;
		uint8_t		bank;
	} codes[] = {
		[1] = { IO_COMMAND_READ_REG, 0 },
		[2] = { IO_COMMAND_WRITE_REG, 0 },
		[3] = { IO_COMMAND_READ_BLOCK, 0 },
		[4] = { IO_COMMAND_WRITE_BLOCK, 0 },
		[5] = { IO_COMMAND_READ_BLOCK, 1 },
		[6] = { IO_COMMAND_WRITE_BLOCK, 1 },
	};
	const cm2_io_config_t *configs[] = { &io_none, &board_1_1 };

	for (size_t c = 0; c < CM2_NITEMS(configs); c++) {
		bool board = configs[c]->framebuffer;

		for (uint8_t code = 0; code <= IO_CNTL_RESERVED; code++) {
			cm2_cycle_fields_t fields;
			array_part_cycle_t slot;
			const array_action_t *a = &slot.action;
			io_cycle_t cycle;

			bzero(&fields, sizeof(fields));
			fields.io_cntl = code;
			fields.io_select = 0x2a5;
			fields.instr = 0xbeef;
			bzero(&slot, sizeof(slot));
			io_part_ops.decode(configs[c], &fields, &slot);
			if (code == 0) {
				TEST_CHECK(context, !slot.acts, "board %d, "
				    "code 0: the slot acts", (int)board);
				continue;
			}
			TEST_CHECK(context, slot.acts && a->part ==
			    CM2_ARRAY_PART_IO && !a->node_local &&
			    !a->node_rows && (a->reads & ITEM(MEMORY)) == 0 &&
			    a->drives == 0 && a->writes == 0,
			    "board %d, code %u: the action's frame", (int)board,
			    code);
			if (code == IO_CNTL_RESERVED) {
				TEST_CHECK(context, a->decode_stop ==
				    ARRAY_STOP_PART_UNMODELED && a->stops ==
				    ARRAY_STOP_BIT(ARRAY_STOP_PART_UNMODELED),
				    "board %d, code 7: no decode-time stop",
				    (int)board);
				continue;
			}
			TEST_CHECK(context, a->decode_stop == ARRAY_STOP_NONE &&
			    a->stops == (board ? ARRAY_STOP_BIT(
			    ARRAY_STOP_PART_UNMODELED) : 0u),
			    "board %d, code %u: stops 0x%x", (int)board, code,
			    a->stops);
			TEST_CHECK(context, a->reads_bus == (code == 1) &&
			    a->reads_instr == (code == 2) && a->may_drive ==
			    (board && code == 1 ? ARRAY_BUS_INSTR : 0),
			    "board %d, code %u: reads_bus %d, reads_instr %d, "
			    "may_drive 0x%x", (int)board, code,
			    (int)a->reads_bus, (int)a->reads_instr,
			    a->may_drive);
			TEST_CHECK(context, a->reads == (code == 4 ||
			    code == 6 ? ITEM(GLOBAL_LATCH) |
			    ITEM(GLOBAL_ENABLE) : 0u), "board %d, code %u: "
			    "reads 0x%llx", (int)board, code,
			    (unsigned long long)a->reads);
			cycle = io_cycle_unpack(&slot);
			TEST_CHECK(context, cycle.command ==
			    codes[code].command && cycle.bank ==
			    codes[code].bank && cycle.select == 0x2a5 &&
			    cycle.value == (code == 2 ? 0xbeef : 0),
			    "board %d, code %u: command %d, bank %u, select "
			    "0x%x, value 0x%x", (int)board, code,
			    (int)cycle.command, cycle.bank, cycle.select,
			    cycle.value);
		}
	}
}

/*
 * The decode's I/O table, which every machine consults: READ-BLOCK,
 * codes 3 and 5, loads the I/O lines with the I/O system's values;
 * WRITE-BLOCK, codes 4 and 6, releases them; every other code leaves
 * them and has no entry (inference io-block-lines).
 */
static void
test_line_entries(test_context_t *context)
{
	const array_gen_shape_t shape = {
		.processors = 8192, .memory_bits = 64, .sections = 1,
		.chip_kind = CM2_CHIP_BETA,
	};
	array_gen_machine_t machine;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create_io(
	    &machine, &shape, CM2_SPRINT_VERSION_2, &board_1_1,
	    context->fastpaths, &error), CM2_OK, &error))
		return;
	for (uint8_t code = 0; code <= IO_CNTL_RESERVED; code++) {
		cm2_cycle_fields_t fields;
		array_cycle_t cycle;
		array_stop_t stop = { .reason = ARRAY_STOP_NONE };
		const array_action_t *lines;
		bool read = code == 3 || code == 5;
		bool write = code == 4 || code == 6;

		bzero(&fields, sizeof(fields));
		fields.io_cntl = code;
		array_decode(&machine.params, &fields, &cycle, &stop);
		lines = cycle.actions[ARRAY_TABLE_IO];
		if (!read && !write) {
			TEST_CHECK(context, lines == NULL, "IO-CNTL %u has an "
			    "entry", code);
			continue;
		}
		if (!TEST_REQUIRE(context, lines != NULL, "IO-CNTL %u has no "
		    "entry", code))
			continue;
		TEST_CHECK(context, lines->io_load == (read ?
		    ARRAY_IO_LOAD_VALUE : ARRAY_IO_LOAD_RELEASE) &&
		    lines->value_parts == (read ? 1u << CM2_ARRAY_PART_IO :
		    0u), "IO-CNTL %u: io_load %d, value parts 0x%x", code,
		    (int)lines->io_load, (unsigned)lines->value_parts);
	}
	array_gen_machine_destroy(&machine);
}

/*
 * IO-CNTL 7 is reserved [companion 3.11]: a bundle that carries it stops
 * at decode, in every section, on a machine with or without a board.
 */
static void
test_reserved_code(test_context_t *context)
{
	RUN(context, "cm2-array-test 1\n"
	    "machine processors 2048 memory-bits 64 sections 2 chip beta "
	    "io none\n"
	    "nop io-cntl=7 clocked=2\n"
	    "expect stop part-unmodeled\n");
	RUN(context, "cm2-array-test 1\n"
	    "machine processors 8192 memory-bits 64 chip beta "
	    "io framebuffer:1:1\n"
	    "loada addr=0 io-cntl=7\n"
	    "expect stop part-unmodeled\n");
}

/* --- The bus-read rule -------------------------------------------------- */

static const char *const cm_op_names[] = {
	"nop", "loada", "loadb", "store", "read", "loadi", "route", "rug",
};

/*
 * The rule's expectation, written out apart from the declarations the
 * array reads: READ and READ-REG read the bus; every CM opcode but NOP
 * and READ reads INSTR (its INSTR table row reads a bit [BETA pp. 7-10]),
 * so do SPRINT's SOP, LBL, LBH, RUG and ISOP (each has an INSTR layout)
 * and WRITE-REG, which writes INSTR. A cycle with a bus read and a
 * second bus read or a reader of INSTR stops.
 */
static bool
conflicts(uint8_t cm_op, uint8_t sprint_op, uint8_t io_cntl)
{
	int bus_reads = (cm_op == ARRAY_OP_READ) + (io_cntl == 1);
	int instr_readers = (cm_op != ARRAY_OP_NOP && cm_op != ARRAY_OP_READ) +
	    (sprint_op != 0) + (io_cntl == 2);

	return (bus_reads >= 2 || (bus_reads == 1 && instr_readers >= 1));
}

/* The decode-time stop of one cycle of the given fields. */
static array_stop_t
decode_stop_of(const cm2_array_params_t *params, array_cycle_t *cycle,
    uint8_t cm_op, uint8_t sprint_op, uint8_t io_cntl)
{
	cm2_cycle_fields_t fields;
	array_stop_t stop;

	bzero(&fields, sizeof(fields));
	fields.cm_op = cm_op;
	fields.sprint_op = sprint_op;
	fields.io_cntl = io_cntl;
	array_decode(params, &fields, cycle, &stop);
	return (stop);
}

/*
 * One combination: bus-read-conflict exactly where conflicts() says,
 * naming the bus read of the lowest rank, READ before READ-REG, and
 * beside it another action of the cycle. An ISOP beside a CM opcode
 * stops as SPRINT's part-unmodeled, which comes first by precedence and
 * hides the rule's stop there.
 */
static void
check_rule_case(test_context_t *context, const cm2_array_params_t *params,
    array_cycle_t *cycle, uint8_t cm, uint8_t sprint, uint8_t io)
{
	array_stop_t stop = decode_stop_of(params, cycle, cm, sprint, io);
	bool expected = conflicts(cm, sprint, io);
	bool stopped = stop.reason == ARRAY_STOP_BUS_READ_CONFLICT;

	if (sprint == MICROWORD_SPRINT_OP_SF_ISOP && cm != ARRAY_OP_NOP) {
		TEST_CHECK(context, stop.reason == ARRAY_STOP_PART_UNMODELED &&
		    stop.part == CM2_ARRAY_PART_SPRINT, "%s beside an ISOP, "
		    "IO-CNTL %u: stop %s", cm_op_names[cm], io,
		    array_stop_reasons[stop.reason].name);
		return;
	}
	TEST_CHECK(context, stopped == expected, "%s, SPRINT-OP %u, IO-CNTL "
	    "%u: stop %s, expected %s", cm_op_names[cm], sprint, io,
	    array_stop_reasons[stop.reason].name, expected ?
	    "bus-read-conflict" : "no bus-read-conflict");
	if (!stopped || !expected)
		return;
	TEST_CHECK(context, stop.action_name != NULL &&
	    strcmp(stop.action_name, cm == ARRAY_OP_READ ? "read" :
	    "io-read-reg") == 0 && stop.detail != NULL &&
	    strcmp(stop.detail, stop.action_name) != 0, "%s, SPRINT-OP %u, "
	    "IO-CNTL %u: action %s beside %s", cm_op_names[cm], sprint, io,
	    stop.action_name != NULL ? stop.action_name : "-",
	    stop.detail != NULL ? stop.detail : "-");
}

/*
 * Every CM opcode, SPRINT operation and I/O command in one cycle, decoded
 * on a machine with SPRINT modeled and the I/O system (check_rule_case());
 * and a READ-REG beside a word with FPU fields only, which SPRINT's FPU
 * work takes from fp_instr, does not stop. The fast-path sets toggle
 * sprint-lazy.
 */
static void
test_bus_read_rule(test_context_t *context)
{
	const array_gen_shape_t shape = {
		.processors = 1024, .memory_bits = 65536, .sections = 1,
		.chip_kind = CM2_CHIP_BETA,
	};
	array_gen_machine_t machine;
	cm2_cycle_fields_t fpu_only;
	array_cycle_t *cycle;
	array_stop_t stop;
	cm2_error_t error;

	cycle = calloc(1, sizeof(*cycle));
	if (!TEST_REQUIRE(context, cycle != NULL, "no memory"))
		return;
	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create_io(&machine,
	    &shape, CM2_SPRINT_VERSION_2, &io_none, context->fastpaths,
	    &error), CM2_OK, &error)) {
		free(cycle);
		return;
	}
	for (uint8_t cm = 0; cm < 8; cm++) {
		for (uint8_t sprint = 0; sprint <= 5; sprint++) {
			for (uint8_t io = 0; io <= 6; io++)
				check_rule_case(context, &machine.params,
				    cycle, cm, sprint, io);
		}
	}
	bzero(&fpu_only, sizeof(fpu_only));
	fpu_only.io_cntl = IO_CNTL_READ_REG;
	fpu_only.fp_instr = 0xabcdef;
	fpu_only.fp_ld_stat = 1;
	array_decode(&machine.params, &fpu_only, cycle, &stop);
	TEST_CHECK(context, stop.reason != ARRAY_STOP_BUS_READ_CONFLICT,
	    "a READ-REG beside FPU fields alone stops");
	array_gen_machine_destroy(&machine);
	free(cycle);
}

/*
 * The rule through a program: a READ-REG beside a LOADA stops with
 * bus-read-conflict, and a READ-REG alone does not.
 */
static void
test_bus_read_rule_program(test_context_t *context)
{
	RUN(context, "cm2-array-test 1\n"
	    "machine processors 1024 memory-bits 64 chip beta io none\n"
	    "init written all\n"
	    "loada addr=0 io-cntl=1\n"
	    "expect stop bus-read-conflict\n");
	RUN(context, "cm2-array-test 1\n"
	    "machine processors 1024 memory-bits 64 chip beta io none\n"
	    "nop io-cntl=1\n"
	    "nop\n"
	    "expect sense read=0xffff\n");
}

/*
 * A stand-in part in the direct path's slot, or another part's, whose
 * every cycle's action declares reads_instr.
 */
typedef struct instr_reader {
	cm2_array_part_t	part;
} instr_reader_t;

static void
instr_reader_decode(const void *config, const cm2_cycle_fields_t *fields
    CM2_UNUSED, array_part_cycle_t *slot)
{
	const instr_reader_t *reader = config;

	slot->acts = true;
	slot->action.name = "instr-reader";
	slot->action.use = ARRAY_PART_USE_INTERNAL;
	slot->action.part = reader->part;
	slot->action.reads_instr = true;
}

static void
instr_reader_receive(void *self CM2_UNUSED, array_step_t *step CM2_UNUSED,
    array_range_t range CM2_UNUSED)
{
}

static void
instr_reader_commit(void *self CM2_UNUSED, array_range_t range CM2_UNUSED)
{
}

static void
instr_reader_discard(void *self CM2_UNUSED)
{
}

static bool
instr_reader_idle(const void *self CM2_UNUSED)
{
	return (true);
}

static const cm2_array_part_ops_t instr_reader_ops = {
	.reach = CM2_ARRAY_REACH_OWN_SECTION,
	.decode = instr_reader_decode,
	.receive = instr_reader_receive,
	.commit = instr_reader_commit,
	.discard = instr_reader_discard,
	.idle = instr_reader_idle,
};

/* Decode a NOP with the stand-in in the slot of *argument's part. */
static void
decode_with_reader(void *argument)
{
	const array_gen_shape_t shape = {
		.processors = 1024, .memory_bits = 64, .sections = 1,
		.chip_kind = CM2_CHIP_BETA,
	};
	instr_reader_t *reader = argument;
	array_gen_machine_t machine;
	cm2_cycle_fields_t fields;
	array_cycle_t *cycle;
	array_stop_t stop;

	cycle = calloc(1, sizeof(*cycle));
	if (cycle == NULL || array_gen_machine_prepare(&machine, &shape,
	    cm2_fastpath_set_default(), NULL) != CM2_OK)
		exit(1);
	machine.params.part_state[reader->part] = CM2_ARRAY_PART_MODELED;
	machine.params.part_ops[reader->part] = &instr_reader_ops;
	machine.params.part_config[reader->part] = reader;
	machine.params.part_self[reader->part] = reader;
	bzero(&fields, sizeof(fields));
	array_decode(&machine.params, &fields, cycle, &stop);
	array_gen_machine_destroy(&machine);
	free(cycle);
}

/*
 * The decode holds reads_instr to the bundle field table: a part the
 * table lists as reading INSTR, the router, may declare it, and one the
 * table does not list, the direct path, fails the process.
 */
static void
test_reads_instr_listed(test_context_t *context)
{
	instr_reader_t listed = { CM2_ARRAY_PART_ROUTER };
	instr_reader_t unlisted = { CM2_ARRAY_PART_DIRECT_PATH };

	TEST_CHECK(context, test_run_child(decode_with_reader, &listed) ==
	    TEST_CHILD_RETURNED, "a router action reading INSTR was refused");
	TEST_CHECK(context, test_child_aborts(decode_with_reader, &unlisted),
	    "a direct-path action reading INSTR decoded");
}

/* --- The select --------------------------------------------------------- */

/*
 * The select checks of one board a part was created with, on a machine
 * whose section count is sections: the select that names the board's backplane and
 * number makes it answer in its own section and in no other; so does one
 * that names its backplane, its partner's and its number. Number 0,
 * another number, another backplane's bit alone and the bits of other
 * sections' backplanes alone name nothing that answers (inference
 * io-select-decode).
 */
static void
check_board_select(test_context_t *context, const io_part_t *io,
    uint32_t processors, uint32_t sections, uint32_t b, uint8_t id)
{
	uint32_t u = (b - 1) / 2;
	uint32_t partner = b % 2 == 1 ? b + 1 : b - 1;
	uint16_t own = (uint16_t)(IO_SELECT_BACKPLANE(b) | id);
	uint16_t others = 0;
	uint16_t silent[4];

	for (uint32_t k = 1; k <= CM2_IO_BACKPLANES; k++) {
		if ((k - 1) / 2 != u)
			others |= (uint16_t)IO_SELECT_BACKPLANE(k);
	}
	silent[0] = (uint16_t)IO_SELECT_BACKPLANE(b);
	silent[1] = (uint16_t)(IO_SELECT_BACKPLANE(b) | (id % 3 + 1));
	silent[2] = (uint16_t)(IO_SELECT_BACKPLANE(partner) | id);
	silent[3] = (uint16_t)(others | id);
	for (uint32_t s = 0; s < sections; s++) {
		TEST_CHECK(context, io_board_answers(io, s, own) == (s == u) &&
		    io_board_answers(io, s, (uint16_t)(own |
		    IO_SELECT_BACKPLANE(partner))) == (s == u),
		    "%u/%u, backplane %u, board %u, section %u: the board's "
		    "select", processors, sections, b, id, s);
		for (size_t k = 0; k < CM2_NITEMS(silent); k++)
			TEST_CHECK(context, !io_board_answers(io, s, silent[k]),
			    "%u/%u, backplane %u, board %u, section %u: "
			    "select 0x%03x answers", processors, sections, b,
			    id, s, silent[k]);
	}
}

/*
 * Every board configuration on each machine size: backplanes 1 to 8 with
 * board numbers 0 to 4. A configuration is valid when the machine has
 * the backplane, as the table lists it, and the number is 1 to 3. Each
 * valid one must be created and pass the select checks, and each other
 * one must be refused as invalid. Section u holds backplane 2u + 1 and,
 * in a section of 16,384 processors, backplane 2u + 2 [manual 16.6].
 */
static void
test_select(test_context_t *context)
{
	static const struct {
		uint32_t	processors;
		uint32_t	sections;
		uint8_t		backplanes;	/* bit b - 1: backplane b */
	} machines[] = {
		{ 8192, 1, 0x01 }, { 16384, 1, 0x03 }, { 16384, 2, 0x05 },
		{ 32768, 2, 0x0f }, { 32768, 4, 0x55 }, { 65536, 4, 0xff },
	};
	/* 21 backplanes in all, each with three board numbers. */
	const uint32_t valid_configurations = 63;
	cm2_budget_limits_t limits;
	cm2_budget_t budget;
	uint32_t valid = 0, checked = 0;

	bzero(&limits, sizeof(limits));
	for (int r = 0; r < CM2_RESOURCE_COUNT; r++)
		limits.limit[r] = CM2_BUDGET_UNLIMITED;
	cm2_budget_init(&budget, &limits);
	for (size_t m = 0; m < CM2_NITEMS(machines); m++) {
		uint32_t processors = machines[m].processors;
		uint32_t sections = machines[m].sections;

		for (uint32_t b = 1; b <= CM2_IO_BACKPLANES; b++) {
			bool present =
			    ((machines[m].backplanes >> (b - 1)) & 1u) != 0;

			for (uint8_t id = 0; id <= CM2_IO_BOARD_IDS + 1; id++) {
				io_part_params_t params = {
					.io = { true, (uint8_t)b, id },
					.sections = sections,
					.section_chips = processors / 16 /
					    sections,
					.budget = &budget,
				};
				bool expected = present && id >= 1 &&
				    id <= CM2_IO_BOARD_IDS;
				cm2_error_t error;
				io_part_t *io;

				if (expected)
					valid++;
				if (!TEST_REQUIRE_STATUS(context,
				    io_part_create(&params, &io, &error),
				    expected ? CM2_OK : CM2_ERR_INVALID,
				    &error)) {
					io_part_free(io);
					continue;
				}
				if (!expected)
					continue;
				check_board_select(context, io, processors,
				    sections, b, id);
				checked++;
				io_part_free(io);
			}
		}
	}
	TEST_CHECK(context, valid == valid_configurations &&
	    checked == valid, "%u of %u valid configurations reached the "
	    "select checks; %u expected", checked, valid,
	    valid_configurations);
	TEST_CHECK(context, cm2_budget_used(&budget,
	    CM2_RESOURCE_HOST_MEMORY) == 0, "the parts left a charge");
}

/*
 * Issue one bundle on a machine of shape with the I/O system's io and
 * check the stop it draws: part-unmodeled, naming the I/O part, the
 * action and the board's first chip.
 */
static void
check_answered_stop(test_context_t *context, const char *name,
    const array_gen_shape_t *shape, const cm2_io_config_t *io,
    const cm2_bundle_t *bundle, const char *action, uint32_t chip)
{
	array_gen_machine_t machine;
	cm2_array_issued_t issued;
	cm2_array_stop_info_t stop;
	cm2_array_view_t view;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create_io(&machine,
	    shape, CM2_SPRINT_VERSION_2, io, context->fastpaths, &error),
	    CM2_OK, &error))
		return;
	if (TEST_REQUIRE_STATUS(context, cm2_array_issue(machine.array, bundle,
	    &issued, &error), CM2_OK, &error) &&
	    TEST_REQUIRE_STATUS(context, cm2_array_observe(machine.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error) &&
	    TEST_REQUIRE_STATUS(context, cm2_array_read_stop(&view, &stop,
	    &error), CM2_OK, &error))
		TEST_CHECK(context, strcmp(stop.reason, "part-unmodeled") ==
		    0 && stop.part != NULL && strcmp(stop.part, "io") == 0 &&
		    stop.action != NULL && strcmp(stop.action, action) == 0 &&
		    stop.chip == chip, "%s: stop %s, part %s, action %s, chip "
		    "%u", name, stop.reason, stop.part != NULL ? stop.part :
		    "-", stop.action != NULL ? stop.action : "-", stop.chip);
	array_gen_machine_destroy(&machine);
}

/*
 * A bundle clocking every section of shape with one I/O command, MADDR
 * naming register reg.
 */
static cm2_bundle_t
io_command(const array_gen_shape_t *shape, uint8_t code, uint16_t select,
    uint32_t reg)
{
	cm2_bundle_t bundle;

	bzero(&bundle, sizeof(bundle));
	bundle.clocked = (uint8_t)((1u << shape->sections) - 1);
	cm2_bundle_set_one_group(&bundle);
	for (uint32_t s = 0; s < shape->sections; s++) {
		bundle.section[s].fields.io_cntl = code;
		bundle.section[s].fields.io_select = select;
		bundle.section[s].fields.maddr = reg;
	}
	return (bundle);
}

/*
 * A command the board answers outside its model stops as part-unmodeled
 * on the first chip of the board's backplane: a register command at a
 * register whose table entry stops, and a block command under the
 * power-up XFERCNTL, whose serial path takes no block command (the
 * transfer cases are tests/test_fb_transfer.c's). Backplane 2,
 * behind section 0's buffer board, starts at chip 512 of a section of
 * 16,384 processors; backplane 3 is section 1's own, chip 512 of a
 * machine of two sections of 8,192. The other section of the second
 * machine, which the select names nothing in, executes the command.
 */
static void
test_answered_command_stops(test_context_t *context)
{
	const array_gen_shape_t one_16k = {
		.processors = 16384, .memory_bits = 64, .sections = 1,
		.chip_kind = CM2_CHIP_BETA,
	};
	const array_gen_shape_t two_8k = {
		.processors = 16384, .memory_bits = 64, .sections = 2,
		.chip_kind = CM2_CHIP_BETA,
	};
	const cm2_io_config_t board_2_1 = { true, 2, 1 };
	const cm2_io_config_t board_3_1 = { true, 3, 1 };
	cm2_bundle_t bundle;

	bundle = io_command(&one_16k, IO_CNTL_WRITE_REG,
	    (uint16_t)(IO_SELECT_BACKPLANE(2) | 1), 0x80);
	check_answered_stop(context, "a WRITE-REG to backplane 2", &one_16k,
	    &board_2_1, &bundle, "io-write-reg", 512);
	bundle = io_command(&two_8k, IO_CNTL_READ_REG,
	    (uint16_t)(IO_SELECT_BACKPLANE(3) | 1), 0x00);
	check_answered_stop(context, "a READ-REG to backplane 3", &two_8k,
	    &board_3_1, &bundle, "io-read-reg", 512);
	bundle = io_command(&two_8k, 6, (uint16_t)(IO_SELECT_BACKPLANE(3) | 1),
	    0x30);
	check_answered_stop(context, "a WRITE-BLOCK-B to backplane 3",
	    &two_8k, &board_3_1, &bundle, "io-write-block", 512);
}

/* --- Register reads no board answers ------------------------------------ */

/*
 * A register read that no board answers releases the bus, which reads
 * 0xFFFF: RDATA takes it two bundles later, in every section, and the
 * sample, not the read, records undriven-bus-ones (inference
 * undriven-bus-ones, decision D33). On a machine with a board, a read
 * whose select names another board, or the backplane behind a buffer
 * board a section of 8,192 processors lacks, records io-select-decode at
 * the read; a write and a block command there change nothing.
 */
static void
test_unanswered_reads(test_context_t *context)
{
	RUN(context, "cm2-array-test 1\n"
	    "machine processors 4096 memory-bits 64 sections 4 chip beta "
	    "io none\n"
	    "init pipeline section=2 rdata=0x1234 rdata-undriven=0\n"
	    "nop io-cntl=1 io-select=0x3ff\n"
	    "expect inferences none\n"
	    "nop\n"
	    "expect sense section=0 read=0xffff\n"
	    "expect sense section=2 read=0xffff\n"
	    "expect sense section=3 read=0xffff\n"
	    "expect inferences undriven-bus-ones read-data-timing\n");
	RUN(context, "cm2-array-test 1\n"
	    "machine processors 8192 memory-bits 64 chip beta "
	    "io framebuffer:1:2\n"
	    "nop io-cntl=1 io-select=0x5\n"
	    "expect inferences io-select-decode\n"
	    "nop io-cntl=1 io-select=0xa\n"
	    "nop\n"
	    "expect sense read=0xffff\n"
	    "init written all\n"
	    "raw opcode=0 instr=0x8f00 io-cntl=2 io-select=0xa addr=0\n"
	    "nop io-cntl=4 io-select=0xa\n"
	    "nop io-cntl=3 io-select=0x1\n"
	    "expect inferences io-select-decode undriven-bus-ones "
	    "read-data-timing\n");
}

/*
 * A select naming backplane 2, behind the buffer board that a section of
 * 8,192 processors lacks, reaches no board: on such a machine with board
 * number 2 in backplane 1, a register write, a register read and both
 * block commands under it complete and leave the board at power-up, as
 * does a block command whose select names no backplane.
 */
static void
test_unanswered_commands_leave_board(test_context_t *context)
{
	const array_gen_shape_t shape = {
		.processors = 8192, .memory_bits = 64, .sections = 1,
		.chip_kind = CM2_CHIP_BETA,
	};
	const cm2_io_config_t board_1_2 = { true, 1, 2 };
	const uint16_t behind = (uint16_t)(IO_SELECT_BACKPLANE(2) | 2u);
	const struct {
		uint8_t		code;
		uint16_t	select;
	} commands[] = {
		{ IO_CNTL_WRITE_REG, behind },
		{ IO_CNTL_READ_REG, behind },
		{ 4, behind },		/* WRITE-BLOCK, bank A */
		{ 5, behind },		/* READ-BLOCK, bank B */
		{ 3, 2u },		/* READ-BLOCK, no backplane */
	};
	array_gen_machine_t machine;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create_io(&machine,
	    &shape, CM2_SPRINT_VERSION_2, &board_1_2, context->fastpaths,
	    &error), CM2_OK, &error))
		return;
	for (size_t i = 0; i < CM2_NITEMS(commands); i++) {
		cm2_bundle_t bundle = io_command(&shape, commands[i].code,
		    commands[i].select, 0);
		cm2_array_issued_t issued;
		cm2_array_stop_info_t stop;
		cm2_array_view_t view;

		bundle.section[0].fields.instr = 0x8f00;
		if (!TEST_REQUIRE_STATUS(context, cm2_array_issue(machine.array,
		    &bundle, &issued, &error), CM2_OK, &error))
			break;
		if (!TEST_REQUIRE_STATUS(context, cm2_array_observe(
		    machine.array, CM2_ARRAY_NOW, &view, &error), CM2_OK,
		    &error))
			break;
		TEST_CHECK(context, cm2_array_read_stop(&view, &stop,
		    &error) != CM2_OK, "IO-CNTL %u under select 0x%03x stopped",
		    commands[i].code, commands[i].select);
		TEST_CHECK(context, io_part_at_power_up(machine.io), "IO-CNTL "
		    "%u under select 0x%03x changed the board",
		    commands[i].code, commands[i].select);
	}
	array_gen_machine_destroy(&machine);
}

/*
 * A register read the board answers at a register whose read stops,
 * SYSCNTL, leaves the section's bus and read-data pipeline as they were,
 * as every stopped step does.
 */
static void
test_answered_read_leaves_pipeline(test_context_t *context)
{
	RUN(context, "cm2-array-test 1\n"
	    "machine processors 8192 memory-bits 64 chip beta "
	    "io framebuffer:1:1\n"
	    "init pipeline section=0 rdata=0x1234 rdata-undriven=0\n"
	    "nop io-cntl=1 io-select=0x5 addr=0\n"
	    "expect stop part-unmodeled\n"
	    "expect pipeline section=0 rdata=0x1234 rdata-undriven=0\n");
}

/* --- The owner test ----------------------------------------------------- */

#define OWNER_BUNDLES	1000

/*
 * Invariant F2: with IO-CNTL 0 the I/O system changes no admission. For
 * random legal bundles of every opcode, each with IO-CNTL 0 and a random
 * I/O select, nonzero in most, array_cycle_chips_only() and
 * array_chips_alone() of every section, and the bundle's admission, are
 * the same on a machine without the I/O system, with it and no board,
 * and with a board; the select acts on nothing, since its field is an
 * operand. With codes 1 to 6 the owner test refuses the cycle on both
 * machines with the I/O system, and wherever the decode raises no stop,
 * array_chips_alone() gives the answer of IO-CNTL 0, but for a READ-REG
 * on the machine with a board, whose board may drive the instruction
 * bus, which it refuses.
 */
static void
test_owner_test(test_context_t *context)
{
	const array_gen_shape_t shape = {
		.processors = 8192, .memory_bits = 64, .sections = 1,
		.chip_kind = CM2_CHIP_BETA,
	};
	array_gen_machine_t machines[3];
	array_bundle_t *decoded[3] = { NULL, NULL, NULL };
	array_gen_stream_t stream;
	cm2_error_t error;
	size_t opened = 0;
	uint32_t differing = 0, admitted = 0;

	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create_sprint(
	    &machines[0], &shape, CM2_SPRINT_VERSION_2, context->fastpaths,
	    &error), CM2_OK, &error))
		return;
	opened = 1;
	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create_io(
	    &machines[1], &shape, CM2_SPRINT_VERSION_2, &io_none,
	    context->fastpaths, &error), CM2_OK, &error))
		goto out;
	opened = 2;
	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create_io(
	    &machines[2], &shape, CM2_SPRINT_VERSION_2, &board_1_1,
	    context->fastpaths, &error), CM2_OK, &error))
		goto out;
	opened = 3;
	{
		cm2_cycle_fields_t select_only;
		array_field_owners_t owners;

		bzero(&select_only, sizeof(select_only));
		select_only.io_select = 0x3ff;
		owners = bundle_fields_owners(&select_only);
		TEST_CHECK(context, owners.parts == 0 && !owners.others, "a "
		    "select alone owns parts 0x%x", owners.parts);
	}
	for (size_t m = 0; m < 3; m++) {
		decoded[m] = calloc(1, sizeof(array_bundle_t) +
		    CM2_ARRAY_MAX_SECTIONS * sizeof(array_cycle_t));
		if (!TEST_REQUIRE(context, decoded[m] != NULL, "out of memory"))
			goto out;
	}

	array_gen_stream_init(&stream, &shape, 0x10f2u, true);
	for (uint32_t n = 0; n < OWNER_BUNDLES; n++) {
		cm2_bundle_t bundle;
		bool only[3], alone[3], whole[3];

		array_gen_bundle(&stream, &bundle);
		bundle.section[0].fields.io_cntl = 0;
		bundle.section[0].fields.io_select = (uint16_t)(n * 0x2c5u &
		    0x3ffu);
		for (size_t m = 0; m < 3; m++) {
			const array_cycle_t *cycle;

			array_decode_bundle(machines[m].array, &bundle, 0,
			    decoded[m]);
			cycle = array_bundle_cycle(decoded[m], 0);
			only[m] = array_cycle_chips_only(cycle, 0);
			alone[m] = array_chips_alone(&machines[m].params,
			    cycle, 0);
			whole[m] = decoded[m]->chips_alone;
		}
		admitted += whole[0];
		if (only[1] != only[0] || only[2] != only[0] ||
		    alone[1] != alone[0] || alone[2] != alone[0] ||
		    whole[1] != whole[0] || whole[2] != whole[0]) {
			if (differing++ == 0)
				TEST_CHECK(context, false, "bundle %u, opcode %u, "
				    "select 0x%03x: chips only %d %d %d, alone "
				    "%d %d %d, admitted %d %d %d", n,
				    bundle.section[0].fields.cm_op,
				    bundle.section[0].fields.io_select,
				    only[0], only[1], only[2], alone[0],
				    alone[1], alone[2], whole[0], whole[1],
				    whole[2]);
		}
		for (uint8_t code = 1; code <= 6; code++) {
			bundle.section[0].fields.io_cntl = code;
			for (size_t m = 1; m < 3; m++) {
				const array_cycle_t *cycle;
				bool board_read = code == 1 && m == 2;
				bool code_alone;

				array_decode_bundle(machines[m].array, &bundle,
				    0, decoded[m]);
				cycle = array_bundle_cycle(decoded[m], 0);
				code_alone = array_chips_alone(
				    &machines[m].params, cycle, 0);
				TEST_CHECK(context, !array_cycle_chips_only(
				    cycle, 0), "IO-CNTL %u passes the owner "
				    "test on machine %zu", code, m);
				if (decoded[m]->decode_stop.reason !=
				    ARRAY_STOP_NONE)
					continue;
				if (code_alone != (board_read ? false :
				    alone[0]) && differing++ == 0)
					TEST_CHECK(context, false, "bundle %u, "
					    "opcode %u, IO-CNTL %u on machine "
					    "%zu: alone %d, with IO-CNTL 0 %d",
					    n, bundle.section[0].fields.cm_op,
					    code, m, code_alone, alone[0]);
			}
		}
	}
	TEST_CHECK(context, admitted > 0 && admitted < OWNER_BUNDLES, "%u of "
	    "%u bundles admitted: the stream does not exercise both answers",
	    admitted, OWNER_BUNDLES);
out:
	for (size_t m = 0; m < 3; m++)
		free(decoded[m]);
	for (size_t m = 0; m < opened; m++)
		array_gen_machine_destroy(&machines[m]);
}

/* --- Creation and hooks ------------------------------------------------- */

/*
 * io_part_create() refuses a board in a backplane the machine lacks or
 * with a number outside 1 to 3, a backplane or a board number without a
 * board, and a budget that cannot hold the part,
 * holding nothing after each refusal; a part made fits the budget and
 * io_part_free() releases it. The part reaches its own section, is
 * always idle, and io_part_install() makes it the modeled I/O system.
 */
static void
test_create(test_context_t *context)
{
	cm2_budget_limits_t limits;
	cm2_budget_t budget;
	cm2_array_params_t params;
	io_part_params_t io_params = {
		.io = { .framebuffer = false }, .sections = 1,
		.section_chips = 512, .budget = &budget,
	};
	static const cm2_io_config_t refused[] = {
		{ true, 2, 1 },		/* behind no buffer board */
		{ true, 0, 1 },
		{ true, 9, 1 },
		{ true, 1, 0 },
		{ true, 1, 4 },
		{ false, 1, 0 },	/* a backplane without a board */
		{ false, 0, 1 },	/* a board number without a board */
	};
	cm2_error_t error;
	io_part_t *io;

	bzero(&limits, sizeof(limits));
	for (int r = 0; r < CM2_RESOURCE_COUNT; r++)
		limits.limit[r] = CM2_BUDGET_UNLIMITED;
	cm2_budget_init(&budget, &limits);
	for (size_t i = 0; i < CM2_NITEMS(refused); i++) {
		io_params.io = refused[i];
		TEST_CHECK_STATUS(context, io_part_create(&io_params, &io,
		    &error), CM2_ERR_INVALID, &error);
		TEST_CHECK(context, io == NULL && cm2_budget_used(&budget,
		    CM2_RESOURCE_HOST_MEMORY) == 0, "refusal %zu left a part "
		    "or a charge", i);
	}

	io_params.io = io_none;
	if (TEST_REQUIRE_STATUS(context, io_part_create(&io_params, &io,
	    &error), CM2_OK, &error)) {
		TEST_CHECK(context, cm2_budget_used(&budget,
		    CM2_RESOURCE_HOST_MEMORY) != 0, "the part is not charged");
		TEST_CHECK(context, io_part_ops.reach ==
		    CM2_ARRAY_REACH_OWN_SECTION && io_part_ops.idle(io),
		    "the part's reach or idle hook");
		bzero(&params, sizeof(params));
		io_part_install(io, &params);
		TEST_CHECK(context, io_part_installed(&params) &&
		    params.part_self[CM2_ARRAY_PART_IO] == io,
		    "the part is not installed");
		io_part_free(io);
	}
	TEST_CHECK(context, cm2_budget_used(&budget,
	    CM2_RESOURCE_HOST_MEMORY) == 0, "the free left a charge");
	io_part_free(NULL);

	/* Without a board the part holds no board storage at all. */
	if (TEST_REQUIRE_STATUS(context, io_part_create(&io_params, &io,
	    &error), CM2_OK, &error)) {
		TEST_CHECK(context, io->board == NULL &&
		    cm2_budget_used(&budget, CM2_RESOURCE_HOST_MEMORY) ==
		    sizeof(*io) && io_part_at_power_up(io), "io none: board "
		    "%p, charge %llu", (void *)io->board, (unsigned long long)
		    cm2_budget_used(&budget, CM2_RESOURCE_HOST_MEMORY));
		io_part_free(io);
	}
	io_params.io = board_1_1;
	if (TEST_REQUIRE_STATUS(context, io_part_create(&io_params, &io,
	    &error), CM2_OK, &error)) {
		TEST_CHECK(context, io->board != NULL &&
		    cm2_budget_used(&budget, CM2_RESOURCE_HOST_MEMORY) ==
		    sizeof(*io) + sizeof(*io->board) &&
		    io_part_at_power_up(io) && io->state.backplane == 1 &&
		    io->state.board_id == 1, "a board: charge %llu",
		    (unsigned long long)cm2_budget_used(&budget,
		    CM2_RESOURCE_HOST_MEMORY));
		io->board->scratch[FB_SCRATCH_WORDS - 1] = 1;
		TEST_CHECK(context, !io_part_at_power_up(io), "a scratch "
		    "word written reads as power-up");
		io_part_free(io);
	}
	TEST_CHECK(context, cm2_budget_used(&budget,
	    CM2_RESOURCE_HOST_MEMORY) == 0, "the board's free left a charge");

	/* A budget that holds the part but not the board refuses both. */
	limits.limit[CM2_RESOURCE_HOST_MEMORY] = sizeof(*io) + 1;
	cm2_budget_init(&budget, &limits);
	TEST_CHECK_STATUS(context, io_part_create(&io_params, &io, &error),
	    CM2_ERR_BUDGET, &error);
	TEST_CHECK(context, io == NULL && cm2_budget_used(&budget,
	    CM2_RESOURCE_HOST_MEMORY) == 0, "the board's budget refusal left "
	    "a part or a charge");

	io_params.io = io_none;
	limits.limit[CM2_RESOURCE_HOST_MEMORY] = 1;
	cm2_budget_init(&budget, &limits);
	TEST_CHECK_STATUS(context, io_part_create(&io_params, &io, &error),
	    CM2_ERR_BUDGET, &error);
	TEST_CHECK(context, io == NULL && cm2_budget_used(&budget,
	    CM2_RESOURCE_HOST_MEMORY) == 0, "the budget refusal left a part "
	    "or a charge");
}

/* --- TMC's I/O and READ words ------------------------------------------- */

/* Research survey 70's counts, each the same in both layouts. */
#define CENSUS_IMAGE_FILE	"microcode-cm2/paris-ucode.cs"
#define CENSUS_IMAGE_SHA256	\
	"d7186c7e333c176e61382ae0431af16fef73bf252ef54a3bb4ddd92df8f2e12e"
#define CENSUS_LOAD_IO_SELECT	7	/* YBUS-DEST-SEL's I/O select */

static const uint32_t census_mapped[CM2_LAYOUT_COUNT] = { 60812, 63342 };
static const uint32_t census_io_codes[8] = { 0, 66, 49, 102, 102, 99, 102, 0 };
static const uint32_t census_block_cm[8] = {
	[ARRAY_OP_NOP] = 31, [ARRAY_OP_LOADA] = 186, [ARRAY_OP_LOADB] = 8,
	[ARRAY_OP_STORE] = 180,
};

/* What one layout's words hold. */
typedef struct census {
	uint32_t	mapped;
	uint32_t	io_codes[8];	/* by IO-CNTL */
	uint32_t	register_cm;	/* register commands with a CM op */
	uint32_t	register_sprint; /* ... and with a SPRINT op */
	uint32_t	block_cm[8];	/* block commands by CM opcode */
	uint32_t	block_sprint;
	uint32_t	select_loads;	/* YBUS-DEST-SEL 7 */
	uint32_t	select_with_io;
	uint32_t	reads;
	uint32_t	reads_sprint;
	uint32_t	reads_io;
	/* Of the I/O and READ words: stops of the rule or the I/O part. */
	uint32_t	decode_stops;
	array_stop_reason_t first_reason;	/* the first stop's */
	/* ... and stops of another part this build does not model. */
	uint32_t	other_stops;
} census_t;

/*
 * Count one word, formed with a zeroed view, and decode it through the
 * array where it carries an I/O command or issues READ.
 */
static void
census_word(census_t *census, const cm2_microword_t *raw,
    const cm2_array_params_t *params, array_cycle_t *cycle)
{
	microword_datapath_t view;
	cm2_section_record_t record;
	cm2_timing_record_t timing;
	const cm2_cycle_fields_t *f = &record.fields;
	array_stop_t stop;
	microword_t w;

	microword_decode(raw, &w);
	bzero(&view, sizeof(view));
	microword_form(&w, &view, &record, &timing);
	census->mapped++;
	census->io_codes[f->io_cntl & 7]++;
	if (f->io_cntl == 1 || f->io_cntl == 2) {
		census->register_cm += f->cm_op != ARRAY_OP_NOP;
		census->register_sprint += f->sprint_op != 0;
	} else if (f->io_cntl >= 3 && f->io_cntl <= 6) {
		census->block_cm[f->cm_op & 7]++;
		census->block_sprint += f->sprint_op != 0;
	}
	if (w.ybus_dest_sel == CENSUS_LOAD_IO_SELECT) {
		census->select_loads++;
		census->select_with_io += f->io_cntl != 0;
	}
	if (f->cm_op == ARRAY_OP_READ) {
		census->reads++;
		census->reads_sprint += f->sprint_op != 0;
		census->reads_io += f->io_cntl != 0;
	}
	if (f->io_cntl == 0 && f->cm_op != ARRAY_OP_READ)
		return;
	array_decode(params, f, cycle, &stop);
	if (stop.reason == ARRAY_STOP_NONE)
		return;
	if (stop.reason == ARRAY_STOP_PART_UNMODELED &&
	    stop.part != CM2_ARRAY_PART_IO) {
		census->other_stops++;
		return;
	}
	if (census->decode_stops++ == 0)
		census->first_reason = stop.reason;
}

static void
check_census(test_context_t *context, cm2_layout_t layout,
    const census_t *c)
{
	const char *name = cm2_layout_name(layout);

	TEST_CHECK(context, c->mapped == census_mapped[layout], "%s: %u words "
	    "mapped", name, c->mapped);
	for (int code = 0; code < 8; code++)
		TEST_CHECK(context, code == 0 ||
		    c->io_codes[code] == census_io_codes[code],
		    "%s: %u words carry IO-CNTL %d", name, c->io_codes[code],
		    code);
	TEST_CHECK(context, c->register_cm == 0 && c->register_sprint == 0,
	    "%s: register commands beside %u CM and %u SPRINT opcodes", name,
	    c->register_cm, c->register_sprint);
	for (int op = 0; op < 8; op++)
		TEST_CHECK(context, c->block_cm[op] == census_block_cm[op],
		    "%s: %u block commands beside %s", name, c->block_cm[op],
		    cm_op_names[op]);
	TEST_CHECK(context, c->block_sprint == 0, "%s: %u block commands "
	    "beside a SPRINT opcode", name, c->block_sprint);
	TEST_CHECK(context, c->select_loads == 100 && c->select_with_io == 0,
	    "%s: %u loads of the I/O select, %u with an I/O command", name,
	    c->select_loads, c->select_with_io);
	TEST_CHECK(context, c->reads == 98 && c->reads_sprint == 0 &&
	    c->reads_io == 0, "%s: %u READ words, %u with a SPRINT opcode, %u "
	    "with an I/O command", name, c->reads, c->reads_sprint,
	    c->reads_io);
	TEST_CHECK(context, c->decode_stops == 0, "%s: %u I/O and READ words "
	    "stop at decode, the first as %s", name, c->decode_stops,
	    array_stop_reasons[c->first_reason].name);
}

/*
 * Every word of the 6.1.04 CM-2 image, in both layouts, against research
 * survey 70's counts (findings 1 to 6): the words mapped, the I/O
 * commands, the opcodes beside register and block commands, the loads of
 * the I/O select and the READ words; and every word that carries an
 * IO-CNTL code or issues READ decodes through the array, with SPRINT and
 * the I/O system modeled, without a decode-time stop of the I/O part,
 * code 7's, or of the bus-read rule. A word may stop for another part
 * this build does not model, the direct path or the matrix boards'
 * forced parity error; such a stop would come first by precedence, but
 * the counts leave such a word no second reader of the bus: a READ word
 * carries no SPRINT opcode or I/O command, and a register command no CM
 * or SPRINT opcode. The default set prints how many words stop so.
 */
static void
test_image_io_words(test_context_t *context)
{
	static bool reported;
	const char *directory = getenv("CM2_RUNTIME_DIR");
	const array_gen_shape_t shape = {
		.processors = 1024, .memory_bits = 65536, .sections = 1,
		.chip_kind = CM2_CHIP_BETA,
	};
	cm2_input_request_t request = {
		.role = CM2_INPUT_CONTROL_STORE_IMAGE,
		.max_bytes = CM2_CS_IMAGE_MAX_BYTES,
		.fastpaths = context->fastpaths,
	};
	char path[PATH_MAX], hex[CM2_SHA256_HEX_SIZE];
	array_gen_machine_t machine;
	cm2_cs_image_t image;
	array_cycle_t *cycle;
	cm2_input_t input;
	cm2_error_t error;
	int length;

	if (directory == NULL || directory[0] == '\0') {
		if (!reported)
			printf("io: the image's I/O words skipped: "
			    "CM2_RUNTIME_DIR is not set\n");
		reported = true;
		return;
	}
	length = snprintf(path, sizeof(path), "%s/%s", directory,
	    CENSUS_IMAGE_FILE);
	if (!TEST_REQUIRE(context, length > 0 && (size_t)length < sizeof(path),
	    "CM2_RUNTIME_DIR: path too long"))
		return;
	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, cm2_input_load(path, &request,
	    &input, &error), CM2_OK, &error))
		return;
	cm2_sha256_format_hex(&input.identity.digest, hex);
	cycle = calloc(1, sizeof(*cycle));
	if (TEST_REQUIRE(context, strcmp(hex, CENSUS_IMAGE_SHA256) == 0,
	    "the image is not research survey 70's: %s", hex) &&
	    TEST_REQUIRE(context, cycle != NULL, "no memory") &&
	    TEST_REQUIRE_STATUS(context, cm2_cs_image_parse(input.bytes,
	    input.identity.size, &image, &error), CM2_OK, &error) &&
	    TEST_REQUIRE_STATUS(context, array_gen_machine_create_io(&machine,
	    &shape, CM2_SPRINT_VERSION_2, &io_none, context->fastpaths,
	    &error), CM2_OK, &error)) {
		for (int l = 0; l < CM2_LAYOUT_COUNT; l++) {
			census_t census;

			bzero(&census, sizeof(census));
			for (uint32_t a = 0; a < CM2_CONTROL_STORE_WORDS; a++) {
				cm2_microword_t raw;

				if (cm2_cs_image_word(&image, (cm2_layout_t)l,
				    a, &raw, NULL))
					census_word(&census, &raw,
					    &machine.params, cycle);
			}
			check_census(context, (cm2_layout_t)l, &census);
			if (cm2_fastpath_set_equal(context->fastpaths,
			    cm2_fastpath_set_default()))
				printf("io: %s layout: %u I/O and READ words "
				    "stop at decode for another part's "
				    "model\n", cm2_layout_name(
				    (cm2_layout_t)l), census.other_stops);
		}
		array_gen_machine_destroy(&machine);
	}
	free(cycle);
	cm2_input_free(&input);
}

static const test_case_t cases[] = {
	TEST_CASE(test_decode),
	TEST_CASE(test_line_entries),
	TEST_CASE(test_reserved_code),
	TEST_CASE(test_bus_read_rule),
	TEST_CASE(test_bus_read_rule_program),
	TEST_CASE(test_reads_instr_listed),
	TEST_CASE(test_select),
	TEST_CASE(test_answered_command_stops),
	TEST_CASE(test_unanswered_reads),
	TEST_CASE(test_unanswered_commands_leave_board),
	TEST_CASE(test_answered_read_leaves_pipeline),
	TEST_CASE(test_owner_test),
	TEST_CASE(test_create),
	TEST_CASE(test_image_io_words),
};

int
main(void)
{
	return (test_main("io", cases, CM2_NITEMS(cases)));
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The framebuffer's registers (src/io/fb.c) and the I/O part's snapshot
 * hooks (src/io/io_state.c), on the engine-test machines of
 * src/array/generator.h with a board, and through test programs:
 *
 *  - the register table: the library's names at the library's numbers,
 *    every other value of the twenty MADDR lines nameless, and what each
 *    row does: the stored registers, LOAD-START-POINTER, LUT-GO, the
 *    sync generator's registers, STATUS, the readback register and the
 *    scratch port, with every command outside the model stopping as
 *    part-unmodeled and leaving the board as it was;
 *  - the readback register on the instruction bus, STATUS's raster at
 *    the frame's edges, and the readings each command records;
 *  - cold boot's broadcast write, which reaches a board of number 1 and
 *    not one of number 2;
 *  - one change of the board a step, however many sections commit;
 *  - the part's saved form: io_state's two bytes, and with a board
 *    fb_board's after them, restored into a fresh part to an equal one,
 *    and each refusal of the restore.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/testprog.h>

#include "array/generator.h"
#include "array/part.h"
#include "core/schema.h"
#include "io/io.h"
#include "io/io_impl.h"
#include "io/io_state_gen.h"
#include "harness.h"

/* IO-CNTL's register codes [companion 3.11]. */
#define IO_CNTL_READ_REG	1
#define IO_CNTL_WRITE_REG	2

/* The registers the tests name [constants.lisp; research survey 58, 6]. */
#define REG_SYSCNTL		0x00u
#define REG_LOAD_START		0x06u
#define REG_LUT_GO		0x0bu
#define REG_CRTC_DATA		0x0eu
#define REG_STATUS		0x0fu
#define REG_CRTC_ADDR		0x1eu
#define REG_AUTOINC		0x20u
#define REG_READBACK		0x30u
#define REG_SCRATCH		0x60u

/* The raster's lengths, and STATUS's two values (inference fb-status). */
#define RASTER_FRAME		116666u
#define RASTER_SYNC		329u
#define STATUS_IDLE		0x003fu
#define STATUS_SYNC		0x007fu

/* MADDR's twenty lines [companion 2.8]. */
#define MADDR_VALUES		(UINT32_C(1) << 20)

/* The board, number 1 in backplane 1, of an 8,192-processor machine. */
static const array_gen_shape_t shape_8k = {
	.processors = 8192, .memory_bits = 64, .sections = 1,
	.chip_kind = CM2_CHIP_BETA,
};
static const cm2_io_config_t board_1_1 = { true, 1, 1 };
#define SELECT_1_1	(IO_SELECT_BACKPLANE(1) | 1u)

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

/* --- A machine with a board --------------------------------------------- */

static bool
open_machine(test_context_t *context, array_gen_machine_t *m,
    const array_gen_shape_t *shape, const cm2_io_config_t *io)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, array_gen_machine_create_io(m,
	    shape, CM2_SPRINT_VERSION_2, io, context->fastpaths, &error),
	    CM2_OK, &error));
}

/*
 * A bundle clocking every section of a machine of sections sections
 * with a register command at reg under select, value on INSTR.
 */
static cm2_bundle_t
register_bundle(uint32_t sections, uint8_t code, uint16_t select,
    uint32_t reg, uint16_t value)
{
	cm2_bundle_t bundle;

	bzero(&bundle, sizeof(bundle));
	bundle.clocked = (uint8_t)((1u << sections) - 1);
	cm2_bundle_set_one_group(&bundle);
	for (uint32_t s = 0; s < sections; s++) {
		bundle.section[s].fields.io_cntl = code;
		bundle.section[s].fields.io_select = select;
		bundle.section[s].fields.maddr = reg;
		bundle.section[s].fields.instr = value;
	}
	return (bundle);
}

/*
 * Issue bundle and execute it. True when the array has not stopped; with
 * stop, a stop is read into it instead, and the call is true when the
 * array has stopped.
 */
static bool
execute(test_context_t *context, array_gen_machine_t *m,
    const cm2_bundle_t *bundle, cm2_array_stop_info_t *stop)
{
	cm2_array_issued_t issued;
	cm2_array_stop_info_t read;
	cm2_array_view_t view;
	cm2_error_t error;
	bool stopped;

	if (!TEST_REQUIRE_STATUS(context, cm2_array_issue(m->array, bundle,
	    &issued, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, cm2_array_observe(m->array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error))
		return (false);
	stopped = cm2_array_read_stop(&view, &read, &error) == CM2_OK;
	if (stop != NULL)
		*stop = read;
	return (stop != NULL ? stopped : !stopped);
}

/* A register command on the 8,192-processor machine that must not stop. */
static bool
command(test_context_t *context, array_gen_machine_t *m, uint8_t code,
    uint32_t reg, uint16_t value)
{
	cm2_bundle_t bundle = register_bundle(1, code, SELECT_1_1, reg, value);

	return (TEST_REQUIRE(context, execute(context, m, &bundle, NULL),
	    "IO-CNTL %u at register 0x%x stopped", code, reg));
}

#define WRITE(context, m, reg, value)	\
	command((context), (m), IO_CNTL_WRITE_REG, (reg), (value))
#define READ(context, m, reg)	\
	command((context), (m), IO_CNTL_READ_REG, (reg), 0)

/* One register command of a sequence. */
typedef struct reg_command {
	uint8_t		code;		/* IO_CNTL_READ_REG or _WRITE_REG */
	uint32_t	reg;
	uint16_t	value;		/* a write's */
} reg_command_t;

/*
 * The commands in order, each in its own bundle; false at the first that
 * stops, which command() reports.
 */
static bool
run_commands(test_context_t *context, array_gen_machine_t *m,
    const reg_command_t *commands, size_t count)
{
	for (size_t i = 0; i < count; i++) {
		if (!command(context, m, commands[i].code, commands[i].reg,
		    commands[i].value))
			return (false);
	}
	return (true);
}

/* --- The register table ------------------------------------------------- */

/*
 * The library's registers by number, and no name at any other value of
 * the twenty MADDR lines, so every number outside the table reaches the
 * stop [constants.lisp; research survey 58, finding 6].
 */
static void
test_register_names(test_context_t *context)
{
	static const struct {
		uint32_t	 reg;
		const char	*name;
	} named[] = {
		{ 0x00, "SYSCNTL" }, { 0x01, "XFERCNTL" }, { 0x02, "OFFSET" },
		{ 0x04, "WIDTH" }, { 0x05, "START-ADDRESS" },
		{ 0x06, "LOAD-START-POINTER" }, { 0x0a, "SET-XFER-GO" },
		{ 0x0b, "LUT-GO" }, { 0x0e, "CRTC-DATA" }, { 0x0f, "STATUS" },
		{ 0x1e, "CRTC-ADDR" }, { 0x20, "AUTOINC" },
		{ 0x30, "INSTR-READBACK" }, { 0x57, "VMEM-PORT" },
		{ 0x60, "SCRATCH-PORT" },
	};
	size_t next = 0, unexpected = 0;

	for (uint32_t reg = 0; reg < MADDR_VALUES; reg++) {
		const char *name = fb_register_name(reg);

		if (next < CM2_NITEMS(named) && named[next].reg == reg) {
			TEST_CHECK(context, name != NULL &&
			    strcmp(name, named[next].name) == 0, "register "
			    "0x%x is %s, not %s", reg, name != NULL ? name :
			    "nameless", named[next].name);
			next++;
		} else if (name != NULL && unexpected++ == 0) {
			TEST_CHECK(context, false, "register 0x%x is named %s",
			    reg, name);
		}
	}
}

/*
 * A write stores its value in the register it names, and nothing else
 * changes; the readback register only at 0x30 (inference
 * fb-readback-copy).
 */
static void
test_stored_registers(test_context_t *context)
{
	static const struct {
		uint32_t	reg;
		size_t		offset;
	} stores[] = {
		{ 0x00, offsetof(fb_regs_t, syscntl) },
		{ 0x01, offsetof(fb_regs_t, xfercntl) },
		{ 0x02, offsetof(fb_regs_t, offset) },
		{ 0x04, offsetof(fb_regs_t, width) },
		{ 0x05, offsetof(fb_regs_t, start) },
		{ 0x20, offsetof(fb_regs_t, autoinc) },
		{ 0x30, offsetof(fb_regs_t, readback) },
	};
	array_gen_machine_t m;

	if (!open_machine(context, &m, &shape_8k, &board_1_1))
		return;
	for (size_t i = 0; i < CM2_NITEMS(stores); i++) {
		uint16_t value = (uint16_t)(0x1111u * (i + 1) ^ 0x8001u);
		fb_regs_t expected = m.io->board->regs;

		if (!WRITE(context, &m, stores[i].reg, value))
			break;
		bcopy(&value, (uint8_t *)&expected + stores[i].offset,
		    sizeof(value));
		TEST_CHECK(context, !fb_regs_differs(&m.io->board->regs,
		    &expected, &m.io->config, CM2_SCHEMA_COMPARED, NULL),
		    "a write of 0x%04x to register 0x%x stores otherwise",
		    value, stores[i].reg);
	}
	array_gen_machine_destroy(&m);
}

/*
 * A command the table has no model of stops as part-unmodeled, naming
 * the I/O part and the command, on the board's first chip, and the
 * stopped step leaves the board at power-up: writes to STATUS and to
 * numbers the library does not name; reads of every register but
 * STATUS, the readback register and the two ports; and a write to the
 * serial port at power-up, whose XFERCNTL of 0 names a read.
 */
static void
test_unmodeled_commands(test_context_t *context)
{
	static const struct {
		uint8_t		 code;
		uint32_t	 reg;
		const char	*action;
	} stopping[] = {
		{ IO_CNTL_WRITE_REG, 0x0f, "io-write-reg" },
		{ IO_CNTL_WRITE_REG, 0x03, "io-write-reg" },
		{ IO_CNTL_WRITE_REG, 0x7f, "io-write-reg" },
		{ IO_CNTL_WRITE_REG, 0x80, "io-write-reg" },
		{ IO_CNTL_WRITE_REG, 0xfffff, "io-write-reg" },
		{ IO_CNTL_WRITE_REG, 0x57, "io-write-reg" },
		{ IO_CNTL_READ_REG, 0x00, "io-read-reg" },
		{ IO_CNTL_READ_REG, 0x01, "io-read-reg" },
		{ IO_CNTL_READ_REG, 0x02, "io-read-reg" },
		{ IO_CNTL_READ_REG, 0x04, "io-read-reg" },
		{ IO_CNTL_READ_REG, 0x05, "io-read-reg" },
		{ IO_CNTL_READ_REG, 0x06, "io-read-reg" },
		{ IO_CNTL_READ_REG, 0x0a, "io-read-reg" },
		{ IO_CNTL_READ_REG, 0x0b, "io-read-reg" },
		{ IO_CNTL_READ_REG, 0x0e, "io-read-reg" },
		{ IO_CNTL_READ_REG, 0x1e, "io-read-reg" },
		{ IO_CNTL_READ_REG, 0x20, "io-read-reg" },
		{ IO_CNTL_READ_REG, 0x31, "io-read-reg" },
		{ IO_CNTL_READ_REG, 0x80000, "io-read-reg" },
	};

	for (size_t i = 0; i < CM2_NITEMS(stopping); i++) {
		cm2_bundle_t bundle = register_bundle(1, stopping[i].code,
		    SELECT_1_1, stopping[i].reg, 0x5a5a);
		cm2_array_stop_info_t stop;
		array_gen_machine_t m;

		if (!open_machine(context, &m, &shape_8k, &board_1_1))
			return;
		if (TEST_REQUIRE(context, execute(context, &m, &bundle, &stop),
		    "IO-CNTL %u at register 0x%x does not stop",
		    stopping[i].code, stopping[i].reg))
			TEST_CHECK(context, strcmp(stop.reason,
			    "part-unmodeled") == 0 && stop.part != NULL &&
			    strcmp(stop.part, "io") == 0 && stop.action !=
			    NULL && strcmp(stop.action, stopping[i].action) ==
			    0 && stop.chip == 0, "IO-CNTL %u at register 0x%x: "
			    "stop %s, part %s, action %s, chip %u",
			    stopping[i].code, stopping[i].reg, stop.reason,
			    stop.part != NULL ? stop.part : "-",
			    stop.action != NULL ? stop.action : "-",
			    stop.chip);
		TEST_CHECK(context, io_part_at_power_up(m.io), "IO-CNTL %u at "
		    "register 0x%x changed the part", stopping[i].code,
		    stopping[i].reg);
		array_gen_machine_destroy(&m);
	}
}

/*
 * The readback register: a write to 0x30 stores it and a read of 0x30
 * leaves it; a write elsewhere leaves it; a read of STATUS loads it with
 * the status word (inference fb-readback-copy). The writes to the sync
 * generator's registers are accepted and change nothing, and
 * LOAD-START-POINTER sets the display state's start pointer alone.
 */
static void
test_readback_and_accepted_writes(test_context_t *context)
{
	static const reg_command_t sync_writes[] = {
		{ IO_CNTL_WRITE_REG, REG_CRTC_ADDR, 5 },
		{ IO_CNTL_WRITE_REG, REG_CRTC_DATA, 0x1234 },
	};
	static const reg_command_t readback_kept[] = {
		{ IO_CNTL_WRITE_REG, REG_READBACK, 0x1234 },
		{ IO_CNTL_READ_REG, REG_READBACK, 0 },
		{ IO_CNTL_WRITE_REG, REG_SYSCNTL, 0x8f00 },
	};
	array_gen_machine_t m;
	fb_regs_t before;

	if (!open_machine(context, &m, &shape_8k, &board_1_1))
		return;
	if (run_commands(context, &m, sync_writes, CM2_NITEMS(sync_writes)))
		TEST_CHECK(context, io_part_at_power_up(m.io), "a write to the "
		    "sync generator changed the board");
	if (run_commands(context, &m, readback_kept,
	    CM2_NITEMS(readback_kept)))
		TEST_CHECK(context, m.io->board->regs.readback == 0x1234,
		    "the readback register holds 0x%04x, not 0x1234",
		    m.io->board->regs.readback);
	before = m.io->board->regs;
	if (WRITE(context, &m, REG_LOAD_START, 0x2000))
		TEST_CHECK(context, m.io->board->display_start == 0x2000 &&
		    !fb_regs_differs(&m.io->board->regs, &before,
		    &m.io->config, CM2_SCHEMA_COMPARED, NULL), "the start "
		    "pointer is 0x%04x, or a register changed",
		    m.io->board->display_start);
	if (READ(context, &m, REG_STATUS))
		TEST_CHECK(context, m.io->board->regs.readback == STATUS_IDLE ||
		    m.io->board->regs.readback == STATUS_SYNC, "a read of "
		    "STATUS loads 0x%04x", m.io->board->regs.readback);
	array_gen_machine_destroy(&m);
}

/*
 * The scratch port: a write stores scratch word AUTOINC and a read loads
 * the readback register with it, either advancing AUTOINC by 1 modulo
 * 65,536 (inference fb-scratch-size).
 */
static void
test_scratch_port(test_context_t *context)
{
	static const reg_command_t port_writes[] = {
		{ IO_CNTL_WRITE_REG, REG_AUTOINC, 0xfffe },
		{ IO_CNTL_WRITE_REG, REG_SCRATCH, 0xaaaa },
		{ IO_CNTL_WRITE_REG, REG_SCRATCH, 0xbbbb },
		{ IO_CNTL_WRITE_REG, REG_SCRATCH, 0xcccc },
	};
	static const reg_command_t port_read[] = {
		{ IO_CNTL_WRITE_REG, REG_AUTOINC, 0xffff },
		{ IO_CNTL_READ_REG, REG_SCRATCH, 0 },
	};
	const fb_board_t *board;
	array_gen_machine_t m;

	if (!open_machine(context, &m, &shape_8k, &board_1_1))
		return;
	board = m.io->board;
	if (run_commands(context, &m, port_writes, CM2_NITEMS(port_writes)))
		TEST_CHECK(context, board->scratch[0xfffe] == 0xaaaa &&
		    board->scratch[0xffff] == 0xbbbb &&
		    board->scratch[0] == 0xcccc && board->regs.autoinc == 1,
		    "the port wrote 0x%04x 0x%04x 0x%04x, AUTOINC 0x%04x",
		    board->scratch[0xfffe], board->scratch[0xffff],
		    board->scratch[0], board->regs.autoinc);
	if (run_commands(context, &m, port_read, CM2_NITEMS(port_read)))
		TEST_CHECK(context, board->regs.readback == 0xbbbb &&
		    board->regs.autoinc == 0, "the port read 0x%04x, "
		    "AUTOINC 0x%04x", board->regs.readback,
		    board->regs.autoinc);
	if (READ(context, &m, REG_SCRATCH))
		TEST_CHECK(context, board->regs.readback == 0xcccc &&
		    board->regs.autoinc == 1, "the second read 0x%04x, "
		    "AUTOINC 0x%04x", board->regs.readback,
		    board->regs.autoinc);
	array_gen_machine_destroy(&m);
}

/*
 * LUT-GO copies the low byte of each of 777 scratch words from AUTOINC
 * on, modulo 65,536, into the colour tables, and leaves AUTOINC and
 * scratch memory unchanged (reading V9, inference fb-lut-go). The test
 * fills scratch memory directly, on a machine between steps.
 */
static void
test_lut_go(test_context_t *context)
{
	const uint16_t base = 0xfe00;
	const reg_command_t lut_go[] = {
		{ IO_CNTL_WRITE_REG, REG_AUTOINC, base },
		{ IO_CNTL_WRITE_REG, REG_LUT_GO, 0xffff },
	};
	array_gen_machine_t m;
	fb_board_t *board;
	uint32_t wrong = 0;

	if (!open_machine(context, &m, &shape_8k, &board_1_1))
		return;
	board = m.io->board;
	for (uint32_t e = 0; e < FB_LUT_BYTES; e++)
		board->scratch[(base + e) % FB_SCRATCH_WORDS] =
		    (uint16_t)(0xa500u | ((e * 7u + 3u) & 0xffu));
	if (run_commands(context, &m, lut_go, CM2_NITEMS(lut_go))) {
		for (uint32_t e = 0; e < FB_LUT_BYTES; e++)
			wrong += board->lut[e] != ((e * 7u + 3u) & 0xffu);
		TEST_CHECK(context, wrong == 0 && board->regs.autoinc == base &&
		    board->scratch[base] == (0xa500u | 3u), "%u table bytes "
		    "wrong, AUTOINC 0x%04x", wrong, board->regs.autoinc);
	}
	array_gen_machine_destroy(&m);
}

/*
 * The readings each register command records: a write records the
 * select's decode, the register bus and the board's power-up; a read
 * adds the readback copy; STATUS records fb-status; LUT-GO fb-lut-go and,
 * once a word it copies is at 0x2800 or above, fb-scratch-size, which a
 * port access below 0x2800 does not record and one at 0x2800 does.
 */
static void
test_readings(test_context_t *context)
{
	RUN(context, "cm2-array-test 1\n"
	    "machine processors 8192 memory-bits 64 chip beta "
	    "io framebuffer:1:1\n"
	    "raw opcode=0 instr=0x27ff io-cntl=2 io-select=0x5 addr=0x20\n"
	    "expect inferences io-select-decode io-register-bus "
	    "fb-power-up\n"
	    "raw opcode=0 instr=0x1234 io-cntl=2 io-select=0x5 addr=0x60\n"
	    "nop io-cntl=1 io-select=0x5 addr=0x30\n"
	    "expect inferences io-select-decode io-register-bus "
	    "fb-power-up fb-readback-copy\n"
	    "nop io-cntl=1 io-select=0x5 addr=0xf\n"
	    "expect inferences io-select-decode io-register-bus "
	    "fb-power-up fb-readback-copy fb-status\n"
	    "raw opcode=0 instr=0x24f7 io-cntl=2 io-select=0x5 addr=0x20\n"
	    "raw opcode=0 instr=0 io-cntl=2 io-select=0x5 addr=0xb\n"
	    "expect inferences io-select-decode io-register-bus "
	    "fb-power-up fb-readback-copy fb-status fb-lut-go\n"
	    "raw opcode=0 instr=0x24f8 io-cntl=2 io-select=0x5 addr=0x20\n"
	    "raw opcode=0 instr=0 io-cntl=2 io-select=0x5 addr=0xb\n"
	    "expect inferences io-select-decode io-register-bus "
	    "fb-power-up fb-readback-copy fb-status fb-lut-go "
	    "fb-scratch-size\n");
	RUN(context, "cm2-array-test 1\n"
	    "machine processors 8192 memory-bits 64 chip beta "
	    "io framebuffer:1:1\n"
	    "raw opcode=0 instr=0x2800 io-cntl=2 io-select=0x5 addr=0x20\n"
	    "nop io-cntl=1 io-select=0x5 addr=0x60\n"
	    "expect inferences io-select-decode io-register-bus "
	    "fb-power-up fb-readback-copy fb-scratch-size\n");
}

/*
 * A READ-REG drives the readback register as it stands before the step
 * and RDATA takes the word two bundles later: the read of STATUS drives
 * the 0x30 written before it, and the read of 0x30 after it drives the
 * status word, in sync in the raster's first bundles (inferences
 * io-register-bus, fb-readback-copy, fb-status).
 */
static void
test_readback_on_the_bus(test_context_t *context)
{
	RUN(context, "cm2-array-test 1\n"
	    "machine processors 8192 memory-bits 64 chip beta "
	    "io framebuffer:1:1\n"
	    "raw opcode=0 instr=0x0042 io-cntl=2 io-select=0x5 addr=0x30\n"
	    "nop io-cntl=1 io-select=0x5 addr=0xf\n"
	    "nop io-cntl=1 io-select=0x5 addr=0x30\n"
	    "expect sense read=0x0042\n"
	    "nop\n"
	    "expect sense read=0x007f\n");
}

/*
 * Set the cycle counter and the board's section's clocked count of the
 * 8,192-processor machine m to clock, as after clock bundles.
 */
static bool
set_section_clock(test_context_t *context, array_gen_machine_t *m,
    uint64_t clock)
{
	const cm2_array_item_t cycle = {
		.kind = CM2_ARRAY_ITEM_COUNTER,
		.field = CM2_ARRAY_COUNTER_CYCLE,
	};
	const cm2_array_item_t clocked = {
		.kind = CM2_ARRAY_ITEM_PIPELINE,
		.field = CM2_ARRAY_PIPELINE_CLOCKED,
		.entry = CM2_ARRAY_PIPELINE_CLOCKED_ENTRY,
	};
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, cm2_array_restore(m->array, &cycle,
	    clock, &error), CM2_OK, &error))
		return (false);
	return (TEST_REQUIRE_STATUS(context, cm2_array_restore(m->array,
	    &clocked, clock, &error), CM2_OK, &error));
}

/*
 * STATUS reads 0x007F during the first 329 bundles of every frame of
 * 116,666 bundles of the board's section, counted from the bundles that
 * clocked the section before the read, and 0x003F otherwise (inference
 * fb-status): at the edges S - 1, S, F - 1, F and F + S - 1, and a
 * thousand frames on.
 */
static void
test_status_raster(test_context_t *context)
{
	static const struct {
		uint64_t	clock;
		uint16_t	status;
	} edges[] = {
		{ 0, STATUS_SYNC },
		{ RASTER_SYNC - 1, STATUS_SYNC },
		{ RASTER_SYNC, STATUS_IDLE },
		{ RASTER_FRAME - 1, STATUS_IDLE },
		{ RASTER_FRAME, STATUS_SYNC },
		{ RASTER_FRAME + RASTER_SYNC - 1, STATUS_SYNC },
		{ 1000ull * RASTER_FRAME + RASTER_SYNC, STATUS_IDLE },
	};

	for (size_t i = 0; i < CM2_NITEMS(edges); i++) {
		array_gen_machine_t m;

		if (!open_machine(context, &m, &shape_8k, &board_1_1))
			return;
		if (set_section_clock(context, &m, edges[i].clock)) {
			if (READ(context, &m, REG_STATUS))
				TEST_CHECK(context, m.io->board->regs.readback ==
				    edges[i].status, "at clock %llu STATUS "
				    "reads 0x%04x, not 0x%04x",
				    (unsigned long long)edges[i].clock,
				    m.io->board->regs.readback,
				    edges[i].status);
		}
		array_gen_machine_destroy(&m);
	}
}

/*
 * Cold boot's broadcast write, WRITE-REG at register 0 with 0x8F00
 * under backplane mask 0xFF and board number 1, stores 0x8F00 in a
 * board of number 1's SYSCNTL and does not reach a board of number 2
 * (manual 16.4; research survey 58, finding 24).
 */
static void
test_cold_boot_broadcast(test_context_t *context)
{
	static const cm2_io_config_t board_1_2 = { true, 1, 2 };
	const cm2_io_config_t *boards[] = { &board_1_1, &board_1_2 };
	cm2_bundle_t bundle = register_bundle(1, IO_CNTL_WRITE_REG,
	    (uint16_t)(0xffu << 2 | 1u), REG_SYSCNTL, 0x8f00);

	for (size_t b = 0; b < CM2_NITEMS(boards); b++) {
		uint16_t expected = boards[b]->board_id == 1 ? 0x8f00 : 0;
		array_gen_machine_t m;

		if (!open_machine(context, &m, &shape_8k, boards[b]))
			return;
		if (TEST_REQUIRE(context, execute(context, &m, &bundle, NULL),
		    "the broadcast stopped"))
			TEST_CHECK(context, m.io->board->regs.syscntl ==
			    expected, "board number %u: SYSCNTL 0x%04x, not "
			    "0x%04x", boards[b]->board_id,
			    m.io->board->regs.syscntl, expected);
		array_gen_machine_destroy(&m);
	}
}

/*
 * The array commits once for each clocked section, and only the board's
 * section computes the pending command: on a machine of two sections
 * with the board in section 1's backplane, a scratch-port write in a
 * bundle that clocks both writes one word and advances AUTOINC by 1. The
 * pending command is a whole next state, so a second commit of it leaves
 * the same board and the test cannot see one; it catches a second
 * command computed from a board an earlier commit already changed.
 */
static void
test_one_change_a_step(test_context_t *context)
{
	const array_gen_shape_t two_8k = {
		.processors = 16384, .memory_bits = 64, .sections = 2,
		.chip_kind = CM2_CHIP_BETA,
	};
	const cm2_io_config_t board_3_1 = { true, 3, 1 };
	cm2_bundle_t bundle = register_bundle(2, IO_CNTL_WRITE_REG,
	    (uint16_t)(IO_SELECT_BACKPLANE(3) | 1u), REG_SCRATCH, 0x7777);
	array_gen_machine_t m;

	if (!open_machine(context, &m, &two_8k, &board_3_1))
		return;
	if (TEST_REQUIRE(context, execute(context, &m, &bundle, NULL), "the "
	    "write stopped"))
		TEST_CHECK(context, m.io->board->scratch[0] == 0x7777 &&
		    m.io->board->scratch[1] == 0 &&
		    m.io->board->regs.autoinc == 1, "scratch 0x%04x 0x%04x, "
		    "AUTOINC %u", m.io->board->scratch[0],
		    m.io->board->scratch[1], m.io->board->regs.autoinc);
	array_gen_machine_destroy(&m);
}

/*
 * A stopped step drops a valid pending command. In strict mode a
 * scratch-port write the board answers stops as strict-inference on
 * io-select-decode, which the receive records before the register
 * table computes the write; the table still computes it, so the pending
 * command is valid when the step stops. The discard must drop it: the
 * board stays at power-up, with no pending command, and the next
 * bundle's commit has nothing to apply.
 */
static void
test_stopped_command_dropped(test_context_t *context)
{
	array_gen_shape_t strict = shape_8k;
	cm2_bundle_t bundle;
	cm2_array_stop_info_t stop;
	array_gen_machine_t m;

	strict.strict = true;
	bundle = register_bundle(1, IO_CNTL_WRITE_REG, SELECT_1_1, REG_SCRATCH,
	    0x7777);
	if (!open_machine(context, &m, &strict, &board_1_1))
		return;
	if (TEST_REQUIRE(context, execute(context, &m, &bundle, &stop), "the "
	    "strict write does not stop"))
		TEST_CHECK(context, strcmp(stop.reason, "strict-inference") ==
		    0 && stop.inference == CM2_INFERENCE_IO_SELECT_DECODE,
		    "the strict write stops as %s", stop.reason);
	TEST_CHECK(context, io_part_at_power_up(m.io), "the stopped write "
	    "changed the board or left its command pending: scratch 0x%04x, "
	    "AUTOINC %u", m.io->board->scratch[0], m.io->board->regs.autoinc);
	array_gen_machine_destroy(&m);
}

/* --- The saved form ----------------------------------------------------- */

/* A growing byte buffer, a schema writer's sink. */
typedef struct bytes {
	uint8_t	*data;
	size_t	 length;
	size_t	 size;
	bool	 failed;
} bytes_t;

static void
bytes_sink(void *self, const uint8_t *data, size_t length)
{
	bytes_t *b = self;
	uint8_t *grown;
	size_t size;

	if (b->failed)
		return;
	if (length > b->size - b->length) {
		size = b->size == 0 ? 4096 : b->size;
		while (length > size - b->length)
			size *= 2;
		grown = realloc(b->data, size);
		if (grown == NULL) {
			b->failed = true;
			return;
		}
		b->data = grown;
		b->size = size;
	}
	bcopy(data, b->data + b->length, length);
	b->length += length;
}

/* The part's saved form, through its encode hook. */
static bool
encode_part(test_context_t *context, const io_part_t *io, bytes_t *form)
{
	cm2_schema_writer_t writer = { bytes_sink, form };

	bzero(form, sizeof(*form));
	io_part_ops.encode(io, &writer);
	return (TEST_REQUIRE(context, !form->failed, "out of memory"));
}

/*
 * A fresh part with io of a machine of one section: of 8,192 processors,
 * or of 16,384 where the board is in backplane 2.
 */
static io_part_t *
fresh_part(test_context_t *context, const cm2_io_config_t *io,
    cm2_budget_t *budget)
{
	io_part_params_t params = {
		.io = *io, .sections = 1,
		.section_chips = io->backplane == 2 ? 1024 : 512,
		.budget = budget,
	};
	cm2_error_t error;
	io_part_t *part;

	if (!TEST_REQUIRE_STATUS(context, io_part_create(&params, &part,
	    &error), CM2_OK, &error))
		return (NULL);
	return (part);
}

/* Restore form into a fresh part of io; the restore's status. */
static cm2_status_t
restore_into(test_context_t *context, const cm2_io_config_t *io,
    cm2_budget_t *budget, const uint8_t *bytes, size_t length,
    io_part_t **restored, cm2_error_t *error)
{
	static const uint64_t clocks[CM2_ARRAY_MAX_SECTIONS];
	io_part_t *part = fresh_part(context, io, budget);
	cm2_status_t status;

	*restored = NULL;
	if (part == NULL)
		return (CM2_ERR_INTERNAL);
	status = io_part_ops.restore(part, clocks, bytes, length, error);
	if (status == CM2_OK)
		*restored = part;
	else
		io_part_free(part);
	return (status);
}

/*
 * A board driven through register commands saves io_state's two bytes,
 * its backplane and number, then fb_board's 8,520,511; a fresh part of
 * the same machine restored from them compares equal and saves the same
 * bytes. The bound is the form's length, and the layout names both
 * owners.
 */
static void
test_saved_form_round_trip(test_context_t *context)
{
	static const reg_command_t driven[] = {
		{ IO_CNTL_WRITE_REG, REG_SYSCNTL, 0x8f18 },
		{ IO_CNTL_WRITE_REG, REG_AUTOINC, 0x0400 },
		{ IO_CNTL_WRITE_REG, REG_SCRATCH, 0x00ff },
		{ IO_CNTL_WRITE_REG, REG_AUTOINC, 0x0400 },
		{ IO_CNTL_WRITE_REG, REG_LUT_GO, 0 },
		{ IO_CNTL_WRITE_REG, REG_LOAD_START, 0x1000 },
		{ IO_CNTL_WRITE_REG, REG_READBACK, 0xbeef },
	};
	bytes_t form, again, layout = { 0 };
	cm2_schema_writer_t layout_writer = { bytes_sink, &layout };
	cm2_schema_difference_t difference;
	io_part_t *restored = NULL;
	array_gen_machine_t m;
	cm2_budget_limits_t limits;
	cm2_budget_t budget;
	cm2_error_t error;

	bzero(&limits, sizeof(limits));
	for (int r = 0; r < CM2_RESOURCE_COUNT; r++)
		limits.limit[r] = CM2_BUDGET_UNLIMITED;
	cm2_budget_init(&budget, &limits);
	if (!open_machine(context, &m, &shape_8k, &board_1_1))
		return;
	if (!run_commands(context, &m, driven, CM2_NITEMS(driven))) {
		array_gen_machine_destroy(&m);
		return;
	}
	if (!encode_part(context, m.io, &form)) {
		array_gen_machine_destroy(&m);
		return;
	}
	TEST_CHECK(context, form.length == 2 + 8520511 && form.data[0] == 1 &&
	    form.data[1] == 1 && form.length ==
	    io_part_ops.max_bytes(m.io), "the form holds %zu bytes, "
	    "beginning %u %u", form.length, form.data[0], form.data[1]);
	TEST_CHECK_STATUS(context, restore_into(context, &board_1_1, &budget,
	    form.data, form.length, &restored, &error), CM2_OK, &error);
	if (restored != NULL) {
		TEST_CHECK(context, !io_part_ops.differs(m.io, restored,
		    &difference), "the restored part differs at %s",
		    difference.path);
		if (encode_part(context, restored, &again))
			TEST_CHECK(context, again.length == form.length &&
			    memcmp(again.data, form.data, form.length) == 0,
			    "the restored part saves other bytes");
		free(again.data);
		io_part_free(restored);
	}
	io_part_ops.layout(&layout_writer);
	bytes_sink(&layout, (const uint8_t *)"", 1);
	TEST_CHECK(context, !layout.failed && strncmp((char *)layout.data,
	    "owner io_state\n", 15) == 0 && strstr((char *)layout.data,
	    "\nowner fb_board\n") != NULL, "the layout: %.80s",
	    layout.failed ? "-" : (char *)layout.data);
	free(layout.data);
	free(form.data);
	array_gen_machine_destroy(&m);
	TEST_CHECK(context, cm2_budget_used(&budget,
	    CM2_RESOURCE_HOST_MEMORY) == 0, "the parts left a charge");
}

/*
 * A machine without a board saves two zero bytes and restores them; the
 * restore refuses a byte after them, a board's form, a form of a board
 * at another backplane or of another number, a form cut short, bytes
 * after the board's form, an overlay pixel wider than its four bits and
 * a budget without room for the restore's copy of the board, each
 * refusal leaving the part to be discarded.
 */
static void
test_saved_form_refusals(test_context_t *context)
{
	static const cm2_io_config_t io_none = { false, 0, 0 };
	static const cm2_io_config_t board_1_2 = { true, 1, 2 };
	static const cm2_io_config_t board_2_1 = { true, 2, 1 };
	const size_t overlay = 2 + 52 + 2 * (size_t)FB_SCRATCH_WORDS +
	    3 * (size_t)FB_PIXELS;
	cm2_budget_limits_t limits;
	cm2_budget_t budget, tight;
	io_part_t *none, *board, *restored;
	bytes_t none_form, board_form;
	uint8_t longer[3] = { 0, 0, 0 };
	cm2_error_t error;

	bzero(&limits, sizeof(limits));
	for (int r = 0; r < CM2_RESOURCE_COUNT; r++)
		limits.limit[r] = CM2_BUDGET_UNLIMITED;
	cm2_budget_init(&budget, &limits);
	none = fresh_part(context, &io_none, &budget);
	board = fresh_part(context, &board_1_1, &budget);
	if (none == NULL || board == NULL ||
	    !encode_part(context, none, &none_form)) {
		io_part_free(none);
		io_part_free(board);
		return;
	}
	if (!encode_part(context, board, &board_form)) {
		free(none_form.data);
		io_part_free(none);
		io_part_free(board);
		return;
	}
	TEST_CHECK(context, none_form.length == 2 && none_form.data[0] == 0 &&
	    none_form.data[1] == 0 && io_part_ops.max_bytes(none) == 2,
	    "without a board the form holds %zu bytes", none_form.length);
	TEST_CHECK_STATUS(context, restore_into(context, &io_none, &budget,
	    none_form.data, none_form.length, &restored, &error), CM2_OK,
	    &error);
	io_part_free(restored);

	TEST_CHECK_STATUS(context, restore_into(context, &io_none, &budget,
	    longer, sizeof(longer), &restored, &error), CM2_ERR_INVALID,
	    &error);
	TEST_CHECK_STATUS(context, restore_into(context, &io_none, &budget,
	    board_form.data, board_form.length, &restored, &error),
	    CM2_ERR_MISMATCH, &error);
	TEST_CHECK_STATUS(context, restore_into(context, &board_1_1, &budget,
	    none_form.data, none_form.length, &restored, &error),
	    CM2_ERR_MISMATCH, &error);
	TEST_CHECK_STATUS(context, restore_into(context, &board_1_2, &budget,
	    board_form.data, board_form.length, &restored, &error),
	    CM2_ERR_MISMATCH, &error);
	TEST_CHECK_STATUS(context, restore_into(context, &board_2_1, &budget,
	    board_form.data, board_form.length, &restored, &error),
	    CM2_ERR_MISMATCH, &error);
	TEST_CHECK_STATUS(context, restore_into(context, &board_1_1, &budget,
	    board_form.data, 1, &restored, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, restore_into(context, &board_1_1, &budget,
	    board_form.data, board_form.length - 1, &restored, &error),
	    CM2_ERR_INVALID, &error);
	bytes_sink(&board_form, longer, 1);
	TEST_CHECK_STATUS(context, restore_into(context, &board_1_1, &budget,
	    board_form.data, board_form.length, &restored, &error),
	    CM2_ERR_INVALID, &error);
	board_form.length--;
	board_form.data[overlay] = 16;
	TEST_CHECK_STATUS(context, restore_into(context, &board_1_1, &budget,
	    board_form.data, board_form.length, &restored, &error),
	    CM2_ERR_INVALID, &error);
	board_form.data[overlay] = 15;
	TEST_CHECK_STATUS(context, restore_into(context, &board_1_1, &budget,
	    board_form.data, board_form.length, &restored, &error), CM2_OK,
	    &error);
	if (restored != NULL)
		TEST_CHECK(context, restored->board->overlay[0] == 15,
		    "the overlay's first pixel restored as %u",
		    restored->board->overlay[0]);
	io_part_free(restored);

	/*
	 * The restore's copy of the board is charged while it exists: a
	 * budget that holds the part and its board alone refuses it.
	 */
	limits.limit[CM2_RESOURCE_HOST_MEMORY] = sizeof(io_part_t) +
	    sizeof(fb_board_t);
	cm2_budget_init(&tight, &limits);
	TEST_CHECK_STATUS(context, restore_into(context, &board_1_1, &tight,
	    board_form.data, board_form.length, &restored, &error),
	    CM2_ERR_BUDGET, &error);
	TEST_CHECK(context, cm2_budget_used(&tight,
	    CM2_RESOURCE_HOST_MEMORY) == 0, "the refused restore left a "
	    "charge");

	free(none_form.data);
	free(board_form.data);
	io_part_free(none);
	io_part_free(board);
	TEST_CHECK(context, cm2_budget_used(&budget,
	    CM2_RESOURCE_HOST_MEMORY) == 0, "the parts left a charge");
}

static const test_case_t cases[] = {
	TEST_CASE(test_register_names),
	TEST_CASE(test_stored_registers),
	TEST_CASE(test_unmodeled_commands),
	TEST_CASE(test_readback_and_accepted_writes),
	TEST_CASE(test_scratch_port),
	TEST_CASE(test_lut_go),
	TEST_CASE(test_readings),
	TEST_CASE(test_readback_on_the_bus),
	TEST_CASE(test_status_raster),
	TEST_CASE(test_cold_boot_broadcast),
	TEST_CASE(test_one_change_a_step),
	TEST_CASE(test_stopped_command_dropped),
	TEST_CASE(test_saved_form_round_trip),
	TEST_CASE(test_saved_form_refusals),
};

int
main(void)
{
	return (test_main("fb", cases, CM2_NITEMS(cases)));
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The audit, the row match and the quiet repeat:
 * - a window of a LOADB, a LOADA and a STORE that reload what the
 *   latches, flags and rows hold, with idle bundles around them, is
 *   quiet; idle windows of any length over equal idle outputs are quiet;
 * - each condition broken alone names its refusal: each kind the audit
 *   compares at commit, the pipeline's form at the end, the owner test,
 *   a stop, a trace sink, a window too long and an end with no window;
 *   an at-commit refusal is named once its bundle has executed;
 * - the written bit a window notes: the first, in item order, of those
 *   its step covers first, and none when they are all written already;
 * - the plane a window notes when a commit changes several: the lowest,
 *   in whichever section;
 * - the token: what keeps it valid and what does not;
 * - the row match: equal rows match, each difference alone refuses, and
 *   so do aliased lines, a slot past the window and an unclocked section;
 * - the quiet repeat equals issuing its copies, with the fast path on and
 *   off, and refuses what its contract refuses.
 * The harness runs every case on both engines, with array-packed on and
 * off, and with array-quiet-repeat on and off.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/budget.h>
#include <cm2/fastpath.h>
#include <cm2/inference.h>
#include <cm2/testprog.h>

#include "array/array_impl.h"
#include "array/testprog_impl.h"

#include "harness.h"

/* The enc_a code that strobes the lights (test_lights.c). */
#define ENC_A_LATCH_LED		2

typedef struct machine {
	cm2_budget_t		 budget;
	cm2_chip_kind_t		*kinds;
	cm2_array_params_t	 params;
	cm2_array_t		*array;
} machine_t;

/* A machine of beta chips, the engine-test machine of test programs. */
static bool
machine_open_with(test_context_t *context, machine_t *machine,
    uint32_t processors, uint32_t sections, cm2_fastpath_set_t fastpaths,
    bool strict)
{
	cm2_budget_limits_t limits;
	uint32_t chips = processors / 16;
	cm2_error_t error;

	bzero(machine, sizeof(*machine));
	bzero(&limits, sizeof(limits));
	limits.limit[CM2_RESOURCE_HOST_MEMORY] = CM2_BUDGET_UNLIMITED;
	cm2_budget_init(&machine->budget, &limits);
	machine->kinds = calloc(chips, sizeof(cm2_chip_kind_t));
	if (!TEST_REQUIRE(context, machine->kinds != NULL, "out of memory"))
		return (false);
	for (uint32_t c = 0; c < chips; c++)
		machine->kinds[c] = CM2_CHIP_BETA;
	machine->params.processors = processors;
	machine->params.memory_bits = 64;
	machine->params.sections = sections;
	machine->params.chip_kinds = machine->kinds;
	machine->params.fastpaths = fastpaths;
	machine->params.strict = strict;
	machine->params.budget = &machine->budget;
	machine->params.part_state[CM2_ARRAY_PART_ROUTER] =
	    CM2_ARRAY_PART_UNMODELED;
	machine->params.part_state[CM2_ARRAY_PART_CUBE_WIRES] =
	    CM2_ARRAY_PART_UNMODELED;
	machine->params.part_state[CM2_ARRAY_PART_MATRIX_BOARD] =
	    CM2_ARRAY_PART_UNMODELED;
	machine->params.part_state[CM2_ARRAY_PART_DIRECT_PATH] =
	    CM2_ARRAY_PART_UNMODELED;
	return (TEST_REQUIRE_STATUS(context, cm2_array_create(&machine->params,
	    &machine->array, &error), CM2_OK, &error));
}

/* The usual test machine: 32 processors, 64 bits each, one section. */
static bool
machine_open(test_context_t *context, machine_t *machine)
{
	return (machine_open_with(context, machine, 32, 1, context->fastpaths,
	    false));
}

static void
machine_close(machine_t *machine)
{
	cm2_array_destroy(machine->array);
	free(machine->kinds);
	bzero(machine, sizeof(*machine));
}

/*
 * The records of one bundle line, through the test-program parser, for
 * the machine's shape; the bundle clocks section 0.
 */
static bool
records_of(test_context_t *context, const machine_t *machine,
    const char *line, cm2_bundle_t *records)
{
	char text[512];
	cm2_testprog_t *program = NULL;
	uint32_t error_line;
	cm2_error_t error;
	bool ok;

	(void)snprintf(text, sizeof(text), "cm2-array-test 1\nmachine "
	    "processors %u memory-bits 64 sections %u chip beta\n%s\n",
	    machine->params.processors, machine->params.sections, line);
	if (!TEST_REQUIRE_STATUS(context, cm2_testprog_parse(text,
	    strlen(text), &program, &error_line, &error), CM2_OK, &error))
		return (false);
	ok = program->statement_count == 1 &&
	    program->statements[0].kind == TESTPROG_BUNDLE;
	if (ok)
		*records = *testprog_statement_records(program,
		    &program->statements[0]);
	cm2_testprog_free(program);
	if (ok)
		records->clocked = 1;
	return (TEST_REQUIRE(context, ok, "\"%s\" is not one bundle", line));
}

/* Issue each line in turn; whether every issue succeeded. */
static bool
issue_lines(test_context_t *context, machine_t *machine,
    const char *const *lines, size_t count)
{
	for (size_t i = 0; i < count; i++) {
		cm2_array_issued_t issued;
		cm2_bundle_t records;
		cm2_error_t error;

		if (!records_of(context, machine, lines[i], &records) ||
		    !TEST_REQUIRE_STATUS(context, cm2_array_issue(
		    machine->array, &records, &issued, &error), CM2_OK, &error))
			return (false);
	}
	return (true);
}

/* Audit one window of lines; whether the calls succeeded. */
static bool
audit_lines(test_context_t *context, machine_t *machine,
    const char *const *lines, size_t count, cm2_array_audit_t *audit)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, cm2_array_audit_begin(
	    machine->array, &error), CM2_OK, &error) &&
	    issue_lines(context, machine, lines, count) &&
	    TEST_REQUIRE_STATUS(context, cm2_array_audit_end(machine->array,
	    audit, &error), CM2_OK, &error));
}

static void
restore(test_context_t *context, machine_t *machine,
    cm2_array_item_kind_t kind, uint32_t field, uint32_t chip, uint32_t row,
    uint64_t value)
{
	cm2_array_item_t item = {
		.kind = kind, .field = field, .chip = chip, .row = row,
	};
	cm2_error_t error;

	TEST_CHECK_STATUS(context, cm2_array_restore(machine->array, &item,
	    value, &error), CM2_OK, &error);
}

/*
 * A clean word: its data, then its ECC-mode check bits. The first of the
 * two restores leaves a deviating word for a moment, so the row's
 * may-deviate bit is set, as after any restore of new data.
 */
static void
restore_memory(test_context_t *context, machine_t *machine, uint32_t chip,
    uint32_t row, uint16_t data)
{
	restore(context, machine, CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA,
	    chip, row, data);
	restore(context, machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_CHECK, chip, row, ecc_check_bits(data));
}

static void
restore_pipeline(test_context_t *context, machine_t *machine, uint32_t field,
    uint32_t entry, uint64_t value)
{
	cm2_array_item_t item = {
		.kind = CM2_ARRAY_ITEM_PIPELINE, .field = field, .entry = entry,
	};
	cm2_error_t error;

	TEST_CHECK_STATUS(context, cm2_array_restore(machine->array, &item,
	    value, &error), CM2_OK, &error);
}

/* Whether a refusal is the expected one; NULL matches only NULL. */
static bool
refusal_is(const char *refusal, const char *expected)
{
	if (refusal == NULL || expected == NULL)
		return (refusal == expected);
	return (strcmp(refusal, expected) == 0);
}

static const char *
refusal_text(const char *refusal)
{
	return (refusal != NULL ? refusal : "(none)");
}

/* The element whose change the audit noted, for a failure's message. */
static const char *
changed_text(const machine_t *machine, char *text, size_t size)
{
	const array_audit_t *audit = &machine->array->audit;
	const cm2_array_field_info_t *info;

	if (!audit->change_noted)
		return ("no element");
	info = cm2_array_field_info(audit->changed.kind, audit->changed.field);
	(void)snprintf(text, size, "%s %s chip %u row %u section %u: "
	    "0x%llx to 0x%llx", cm2_array_item_kind_name(audit->changed.kind),
	    info != NULL ? info->name : "?", audit->changed.chip,
	    audit->changed.row, audit->changed.section,
	    (unsigned long long)audit->before,
	    (unsigned long long)audit->after);
	return (text);
}

/*
 * The scan's window in miniature: a LOADB and a LOADA of row 1, which
 * holds zero, with the sum and carry tables, and a STORE of row 5 and the
 * carry flag, all of whose values the first pass has already put in
 * place; idle bundles before and after leave three idle outputs.
 */
static const char *const quiet_window[] = {
	"nop",
	"loadb addr=1 alus=0x96",
	"loada addr=1 flagr=carry aluc=0xe8",
	"store addr=5 flagw=carry we-cntl=hi-lo",
	"nop",
	"nop",
	"nop",
};

/* A machine on which one pass of quiet_window has run. */
static bool
open_warmed(test_context_t *context, machine_t *machine)
{
	return (machine_open(context, machine) &&
	    issue_lines(context, machine, quiet_window,
	    CM2_NITEMS(quiet_window)));
}

static void
test_quiet_window(test_context_t *context)
{
	cm2_array_audit_t audit;
	machine_t machine;

	if (!open_warmed(context, &machine))
		return;
	if (audit_lines(context, &machine, quiet_window,
	    CM2_NITEMS(quiet_window), &audit)) {
		TEST_CHECK(context, audit.quiet && audit.refusal == NULL,
		    "the reloading window is not quiet: %s",
		    refusal_text(audit.refusal));
		TEST_CHECK(context, audit.first_cycle ==
		    CM2_NITEMS(quiet_window) && audit.bundles ==
		    CM2_NITEMS(quiet_window), "window at cycle %llu of %u "
		    "bundles", (unsigned long long)audit.first_cycle,
		    audit.bundles);
		TEST_CHECK(context, audit.token.end_cycle ==
		    2 * CM2_NITEMS(quiet_window) &&
		    cm2_array_quiet_valid(machine.array, &audit.token),
		    "the quiet window's token is not valid at its end");
	}
	machine_close(&machine);
}

/* Idle windows of 1 to 6 bundles over three equal idle outputs. */
static void
test_idle_windows(test_context_t *context)
{
	static const char *const nops[6] = {
		"nop", "nop", "nop", "nop", "nop", "nop",
	};

	for (size_t length = 1; length <= CM2_NITEMS(nops); length++) {
		cm2_array_audit_t audit;
		machine_t machine;

		if (!machine_open(context, &machine))
			return;
		if (audit_lines(context, &machine, nops, length, &audit))
			TEST_CHECK(context, audit.quiet, "%zu idle bundles: %s",
			    length, refusal_text(audit.refusal));
		machine_close(&machine);
	}
}

/* One at-commit refusal: what the case sets up and the window it audits. */
typedef struct refusal_case {
	const char		*name;
	const char		*expected;
	bool			 warm;		/* run quiet_window first */
	struct {
		uint32_t	 row;
		uint16_t	 data;
	}			 memory;	/* chip 0, when data != 0 */
	const char *const	*window;
	size_t			 lines;
} refusal_case_t;

static const char *const store_other[] = {
	"store addr=5 flagw=carry we-cntl=hi-lo",
};
static const char *const loada_other[] = {
	"loada addr=1 flagr=carry aluc=0xe8",
};
static const char *const loadb_and_back[] = {
	"loadb addr=1 alus=0x69",
	"loadb addr=1 alus=0x96",
};
static const char *const first_store[] = {
	"store addr=7 flagw=carry we-cntl=hi-lo",
};

static const refusal_case_t refusal_cases[] = {
	{ "a STORE of another value", "changed: memory", true,
	    { 5, 0x00ff }, store_other, CM2_NITEMS(store_other) },
	{ "a LOADA of another value", "changed: plane", true,
	    { 1, 0xffff }, loada_other, CM2_NITEMS(loada_other) },
	{ "a LOADB that changes ALU-SUM and one that changes it back",
	    "changed: section", true, { 0, 0 }, loadb_and_back,
	    CM2_NITEMS(loadb_and_back) },
	{ "the first STORE that covers a row", "changed: written", true,
	    { 0, 0 }, first_store, CM2_NITEMS(first_store) },
};

static void
test_changed_refusals(test_context_t *context)
{
	for (size_t c = 0; c < CM2_NITEMS(refusal_cases); c++) {
		const refusal_case_t *rc = &refusal_cases[c];
		cm2_array_audit_t audit;
		char text[160];
		machine_t machine;

		if (!(rc->warm ? open_warmed(context, &machine) :
		    machine_open(context, &machine)))
			return;
		if (rc->memory.data != 0)
			restore_memory(context, &machine, 0, rc->memory.row,
			    rc->memory.data);
		if (audit_lines(context, &machine, rc->window, rc->lines,
		    &audit))
			TEST_CHECK(context, !audit.quiet &&
			    refusal_is(audit.refusal, rc->expected),
			    "%s: refusal %s (%s), expected %s", rc->name,
			    refusal_text(audit.refusal),
			    changed_text(&machine, text, sizeof(text)),
			    rc->expected);
		machine_close(&machine);
	}
}

/*
 * A written-bit case: a window of one bundle whose step changes no value
 * but first covers one or more items, so that the change the audit notes
 * is the first of their written bits in item order, then idle bundles
 * that return the pipelines to the idle outputs before it.
 */
typedef struct written_case {
	const char		*name;
	bool			 warm;		/* run written_warm first */
	uint64_t		 written;	/* items restored as written */
	const char		*line;
	cm2_array_written_t	 item;		/* the bit noted */
	uint32_t		 row;		/* memory's */
} written_case_t;

/*
 * quiet_window with COND set in every processor by its LOADB, so that a
 * STORE's flag write covers every processor; among what it leaves
 * written are COND, the carry flag and row 5.
 */
static const char *const written_warm[] = {
	"nop",
	"loadb addr=1 cond=zero inv=1 alus=0x96",
	"loada addr=1 flagr=carry aluc=0xe8",
	"store addr=5 flagw=carry we-cntl=hi-lo",
	"nop",
	"nop",
	"nop",
};

static const written_case_t written_cases[] = {
	{ "a STORE that first covers the test flag at a written row", true, 0,
	    "store addr=5 flagw=test we-cntl=hi-lo",
	    CM2_ARRAY_WRITTEN_FLAG2, 0 },
	{ "a STORE that first covers row 7 and the test flag", true, 0,
	    "store addr=7 flagw=test we-cntl=hi-lo",
	    CM2_ARRAY_WRITTEN_MEMORY, 7 },
	{ "a LOADB that first covers B, COND, R and ALU-SUM", false, 0,
	    "loadb addr=1", CM2_ARRAY_WRITTEN_B, 0 },
	{ "a LOADB that first covers ALU-SUM, a section-wide latch", false,
	    ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_B) |
	    ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_COND) |
	    ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_R),
	    "loadb addr=1", CM2_ARRAY_WRITTEN_ALU_SUM, 0 },
};

/*
 * The written bits a window notes: each case's first-covered item; then
 * the same window again, its items already written, is quiet.
 */
static void
test_written_refusals(test_context_t *context)
{
	for (size_t c = 0; c < CM2_NITEMS(written_cases); c++) {
		const written_case_t *wc = &written_cases[c];
		const char *const window[] = { wc->line, "nop", "nop", "nop" };
		const array_audit_t *noted;
		cm2_array_audit_t audit;
		char text[160];
		machine_t machine;

		if (!machine_open(context, &machine))
			return;
		if (wc->warm && !issue_lines(context, &machine, written_warm,
		    CM2_NITEMS(written_warm))) {
			machine_close(&machine);
			return;
		}
		for (uint64_t left = wc->written; left != 0; left &= left - 1)
			restore(context, &machine, CM2_ARRAY_ITEM_WRITTEN,
			    (uint32_t)__builtin_ctzll(left), 0, 0, 1);
		noted = &machine.array->audit;
		if (audit_lines(context, &machine, window, CM2_NITEMS(window),
		    &audit))
			TEST_CHECK(context, refusal_is(audit.refusal,
			    "changed: written") && noted->change_noted &&
			    noted->changed.kind == CM2_ARRAY_ITEM_WRITTEN &&
			    noted->changed.field == (uint32_t)wc->item &&
			    noted->changed.row == wc->row,
			    "%s: refusal %s (%s), expected written bit %s "
			    "row %u", wc->name, refusal_text(audit.refusal),
			    changed_text(&machine, text, sizeof(text)),
			    cm2_array_field_info(CM2_ARRAY_ITEM_WRITTEN,
			    (uint32_t)wc->item)->name, wc->row);
		if (audit_lines(context, &machine, window, CM2_NITEMS(window),
		    &audit))
			TEST_CHECK(context, audit.quiet, "%s again: refusal "
			    "%s (%s)", wc->name, refusal_text(audit.refusal),
			    changed_text(&machine, text, sizeof(text)));
		machine_close(&machine);
	}
}

/* Audit one window of lines, each bundle clocking the sections of clocked. */
static bool
audit_clocked(test_context_t *context, machine_t *machine,
    const char *const *lines, size_t count, uint8_t clocked,
    cm2_array_audit_t *audit)
{
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, cm2_array_audit_begin(
	    machine->array, &error), CM2_OK, &error))
		return (false);
	for (size_t i = 0; i < count; i++) {
		cm2_array_issued_t issued;
		cm2_bundle_t records;

		if (!records_of(context, machine, lines[i], &records))
			return (false);
		records.clocked = clocked;
		if (!TEST_REQUIRE_STATUS(context, cm2_array_issue(
		    machine->array, &records, &issued, &error), CM2_OK, &error))
			return (false);
	}
	return (TEST_REQUIRE_STATUS(context, cm2_array_audit_end(
	    machine->array, audit, &error), CM2_OK, &error));
}

/* Whether the change the audit noted is the plane of a chip. */
static bool
noted_plane(const machine_t *machine, cm2_array_plane_t plane,
    uint32_t chip)
{
	const array_audit_t *noted = &machine->array->audit;

	return (noted->change_noted &&
	    noted->changed.kind == CM2_ARRAY_ITEM_PLANE &&
	    noted->changed.field == (uint32_t)plane &&
	    noted->changed.chip == chip);
}

/*
 * The plane a window notes when one commit changes several: an audit
 * notes only the first change, and the engine commits the elements in
 * ascending order, so the lowest changed plane is noted, in whichever
 * section it changed. The window's LOADB loads B from row 1 and COND
 * from the inverted zero flag, all ones:
 * - one section, row 1 all ones: B, COND and R change, and B of chip 0
 *   is noted;
 * - two sections, row 1 all ones and COND already set in section 1
 *   only: section 0 changes COND, section 1 changes B and R, and B of
 *   section 1's first chip, 64, is noted before section 0's COND.
 */
static void
test_commit_order(test_context_t *context)
{
	static const char *const window[] = {
		"loadb addr=1 cond=zero inv=1", "nop", "nop", "nop",
	};
	cm2_array_audit_t audit;
	machine_t machine;
	char text[160];

	if (!machine_open(context, &machine))
		return;
	for (uint32_t chip = 0; chip < 2; chip++)
		restore_memory(context, &machine, chip, 1, 0xffff);
	if (audit_clocked(context, &machine, window, CM2_NITEMS(window), 1,
	    &audit))
		TEST_CHECK(context, refusal_is(audit.refusal,
		    "changed: plane") && noted_plane(&machine,
		    CM2_ARRAY_PLANE_B, 0), "one section: refusal %s (%s), "
		    "expected plane b of chip 0", refusal_text(audit.refusal),
		    changed_text(&machine, text, sizeof(text)));
	machine_close(&machine);

	if (!machine_open_with(context, &machine, 2048, 2, context->fastpaths,
	    false))
		return;
	for (uint32_t chip = 64; chip < 128; chip++) {
		restore_memory(context, &machine, chip, 1, 0xffff);
		restore(context, &machine, CM2_ARRAY_ITEM_PLANE,
		    CM2_ARRAY_PLANE_COND, chip, 0, 0xffff);
	}
	if (audit_clocked(context, &machine, window, CM2_NITEMS(window), 3,
	    &audit))
		TEST_CHECK(context, refusal_is(audit.refusal,
		    "changed: plane") && noted_plane(&machine,
		    CM2_ARRAY_PLANE_B, 64), "two sections: refusal %s (%s), "
		    "expected plane b of chip 64", refusal_text(audit.refusal),
		    changed_text(&machine, text, sizeof(text)));
	machine_close(&machine);
}

/*
 * A RUG write of another value: a first pass loads C from row 2 and
 * writes A into Flip0; with A then changed by a restore, the second pass
 * reloads C with what it holds and writes Flip0 with another value.
 */
static void
test_chip_refusal(test_context_t *context)
{
	static const char *const rug[] = { "rug-w-a reg=flip0 addr=2" };
	cm2_array_audit_t audit;
	machine_t machine;
	char text[160];

	if (!machine_open(context, &machine))
		return;
	restore_memory(context, &machine, 0, 2, 0x1234);
	if (issue_lines(context, &machine, rug, 1)) {
		restore(context, &machine, CM2_ARRAY_ITEM_PLANE,
		    CM2_ARRAY_PLANE_A, 0, 0, 0x0001);
		if (audit_lines(context, &machine, rug, 1, &audit))
			TEST_CHECK(context, refusal_is(audit.refusal,
			    "changed: chip"), "a RUG write of another value: "
			    "%s (%s)", refusal_text(audit.refusal),
			    changed_text(&machine, text, sizeof(text)));
	}
	machine_close(&machine);
}

/*
 * An at-commit refusal is named once the bundle that caused it has
 * executed, and not before: with run-ahead the bundle waits in the queue
 * until an observe executes it.
 */
static void
test_refusal_timing(test_context_t *context)
{
	cm2_array_view_t view;
	cm2_error_t error;
	machine_t machine;

	if (!open_warmed(context, &machine))
		return;
	restore_memory(context, &machine, 0, 5, 0x00ff);
	if (TEST_REQUIRE_STATUS(context, cm2_array_audit_begin(machine.array,
	    &error), CM2_OK, &error)) {
		TEST_CHECK(context, cm2_array_audit_refusal(machine.array) ==
		    NULL, "a window with no bundle has a refusal");
		(void)issue_lines(context, &machine, store_other,
		    CM2_NITEMS(store_other));
		TEST_CHECK_STATUS(context, cm2_array_observe(machine.array,
		    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error);
		TEST_CHECK(context, refusal_is(cm2_array_audit_refusal(
		    machine.array), "changed: memory"), "after the STORE: %s",
		    refusal_text(cm2_array_audit_refusal(machine.array)));
	}
	machine_close(&machine);
}

/* An output with the given global lines, in a cycle that drives them. */
static uint64_t
global_output(uint8_t lines)
{
	array_bundle_outputs_t outputs = {
		.global_lines = lines,
		.global_cycle = lines != 0,
		.read = CM2_ARRAY_READ_NONE,
	};

	return (array_outputs_pack(&outputs));
}

/*
 * The pipeline's form at the end: a READ among the window's last three
 * bundles whose word differs from the one before; a READ that moves into
 * the read-data register with the same word but an undriven bus where the
 * earlier READ's was driven; and a NOP from a count of 0 mod 3 over
 * entries holding idle, idle and global outputs, which leaves every entry
 * as it was but moves the global output from newest to middle.
 */
static void
test_pipeline_refusals(test_context_t *context)
{
	static const char *const read_before[] = {
		"read addr=2 chip-select=0", "nop", "nop", "nop",
	};
	static const char *const read_late[] = {
		"nop", "read addr=3 chip-select=0", "nop",
	};
	static const char *const read_driven[] = {
		"read addr=4 chip-select=0",
		"rug-w-a reg=sink addr=4 chip-select=9",
		"nop", "nop", "nop",
	};
	static const char *const read_undriven[] = {
		"read addr=4 chip-select=9", "nop", "nop", "nop",
	};
	static const char *const one_nop[] = { "nop" };
	cm2_array_audit_t audit;
	char text[160];
	machine_t machine;

	if (machine_open(context, &machine)) {
		restore_memory(context, &machine, 0, 3, 0x1111);
		if (issue_lines(context, &machine, read_before,
		    CM2_NITEMS(read_before)) && audit_lines(context, &machine,
		    read_late,
		    CM2_NITEMS(read_late), &audit))
			TEST_CHECK(context, refusal_is(audit.refusal,
			    "pipeline"), "a late READ of another word: %s (%s)",
			    refusal_text(audit.refusal),
			    changed_text(&machine, text, sizeof(text)));
		machine_close(&machine);
	}

	if (machine_open(context, &machine)) {
		restore_memory(context, &machine, 0, 4, 0xffff);
		restore_memory(context, &machine, 1, 4, 0xffff);
		if (issue_lines(context, &machine, read_driven,
		    CM2_NITEMS(read_driven)) && audit_lines(context, &machine,
		    read_undriven, CM2_NITEMS(read_undriven), &audit))
			TEST_CHECK(context, refusal_is(audit.refusal,
			    "pipeline"), "an undriven READ of the same word: "
			    "%s (%s)", refusal_text(audit.refusal),
			    changed_text(&machine, text, sizeof(text)));
		machine_close(&machine);
	}

	if (machine_open(context, &machine)) {
		restore(context, &machine, CM2_ARRAY_ITEM_COUNTER,
		    CM2_ARRAY_COUNTER_CYCLE, 0, 0, 3);
		restore_pipeline(context, &machine, CM2_ARRAY_PIPELINE_CLOCKED,
		    CM2_ARRAY_PIPELINE_CLOCKED_ENTRY, 3);
		restore_pipeline(context, &machine, CM2_ARRAY_PIPELINE_OUTPUTS,
		    2, global_output(1));
		if (audit_lines(context, &machine, one_nop, 1, &audit))
			TEST_CHECK(context, refusal_is(audit.refusal,
			    "pipeline"), "a NOP that moves a global output: %s",
			    refusal_text(audit.refusal));
		machine_close(&machine);
	}
}

/* A sink that wants nothing but must have its begin hook. */
static void
sink_begin(void *self CM2_UNUSED, const cm2_array_t *array CM2_UNUSED)
{
}

/* A strobe, a stop, a sink, a window too long, an end with no window. */
static void
test_other_refusals(test_context_t *context)
{
	static const char *const alias[] = { "loada addr=64" };
	const char *nops[CM2_ARRAY_PERIOD_MAX + 1];
	cm2_array_trace_sink_t sink;
	cm2_array_audit_t audit;
	cm2_array_issued_t issued;
	cm2_bundle_t strobe;
	cm2_error_t error;
	machine_t machine;

	for (size_t i = 0; i < CM2_NITEMS(nops); i++)
		nops[i] = "nop";
	if (machine_open(context, &machine)) {
		if (records_of(context, &machine, "nop", &strobe)) {
			strobe.section[0].fields.enc_a = ENC_A_LATCH_LED;
			if (TEST_REQUIRE_STATUS(context, cm2_array_audit_begin(
			    machine.array, &error), CM2_OK, &error)) {
				TEST_CHECK_STATUS(context, cm2_array_issue(
				    machine.array, &strobe, &issued, &error),
				    CM2_OK, &error);
				TEST_CHECK_STATUS(context, cm2_array_audit_end(
				    machine.array, &audit, &error), CM2_OK,
				    &error);
				TEST_CHECK(context, refusal_is(audit.refusal,
				    "owner"), "a strobe: %s",
				    refusal_text(audit.refusal));
			}
		}
		machine_close(&machine);
	}

	if (machine_open_with(context, &machine, 32, 1, context->fastpaths,
	    true)) {
		if (audit_lines(context, &machine, alias, 1, &audit))
			TEST_CHECK(context, refusal_is(audit.refusal,
			    "stopped"), "a strict stop: %s",
			    refusal_text(audit.refusal));
		machine_close(&machine);
	}

	if (machine_open(context, &machine)) {
		bzero(&sink, sizeof(sink));
		sink.begin = sink_begin;
		if (TEST_REQUIRE_STATUS(context, cm2_array_trace_attach(
		    machine.array, &sink, &error), CM2_OK, &error) &&
		    audit_lines(context, &machine, nops, 1, &audit))
			TEST_CHECK(context, refusal_is(audit.refusal,
			    "trace-sink"), "a window under a sink: %s",
			    refusal_text(audit.refusal));
		machine_close(&machine);
	}

	if (machine_open(context, &machine)) {
		if (audit_lines(context, &machine, nops, CM2_NITEMS(nops),
		    &audit))
			TEST_CHECK(context, refusal_is(audit.refusal,
			    "too-long") && audit.bundles ==
			    CM2_ARRAY_PERIOD_MAX + 1, "%u bundles: %s",
			    audit.bundles, refusal_text(audit.refusal));
		TEST_CHECK_STATUS(context, cm2_array_audit_end(machine.array,
		    &audit, &error), CM2_OK, &error);
		TEST_CHECK(context, refusal_is(audit.refusal, "no-window"),
		    "an end with no window: %s", refusal_text(audit.refusal));
		if (TEST_REQUIRE_STATUS(context, cm2_array_audit_begin(
		    machine.array, &error), CM2_OK, &error)) {
			restore_memory(context, &machine, 0, 9, 1);
			TEST_CHECK(context, refusal_is(cm2_array_audit_refusal(
			    machine.array), "no-window"),
			    "a restore left the window open");
			TEST_CHECK_STATUS(context, cm2_array_audit_end(
			    machine.array, &audit, &error), CM2_OK, &error);
			TEST_CHECK(context, refusal_is(audit.refusal,
			    "no-window"), "an end after a restore: %s",
			    refusal_text(audit.refusal));
		}
		machine_close(&machine);
	}
}

/*
 * A restore closes the window before it writes, so that no installer
 * reports the restore's change as a bundle's: a written bit restored in
 * a window that holds no bundle yet notes no change.
 */
static void
test_restore_closes_first(test_context_t *context)
{
	cm2_array_item_t written = {
		.kind = CM2_ARRAY_ITEM_WRITTEN,
		.field = CM2_ARRAY_WRITTEN_MEMORY, .section = 0, .row = 9,
	};
	cm2_error_t error;
	machine_t machine;

	if (!machine_open(context, &machine))
		return;
	if (TEST_REQUIRE_STATUS(context, cm2_array_audit_begin(machine.array,
	    &error), CM2_OK, &error)) {
		TEST_CHECK_STATUS(context, cm2_array_restore(machine.array,
		    &written, 1, &error), CM2_OK, &error);
		TEST_CHECK(context, !machine.array->audit.change_noted &&
		    refusal_is(cm2_array_audit_refusal(machine.array),
		    "no-window"), "a written-bit restore in an empty window: "
		    "change noted %d, refusal %s",
		    (int)machine.array->audit.change_noted,
		    refusal_text(cm2_array_audit_refusal(machine.array)));
	}
	machine_close(&machine);
}

/* The window's token: what keeps it valid and what does not. */
static void
test_token(test_context_t *context)
{
	static const char *const nop[] = { "nop" };
	static const char *const alias[] = { "loada addr=64" };
	static const uint32_t no_lines[1][CM2_ARRAY_PERIOD_MAX]
	    [CM2_ARRAY_MAX_SECTIONS];
	cm2_array_trace_sink_t sink;
	cm2_array_audit_t audit;
	cm2_array_issued_t issued;
	cm2_array_view_t view;
	cm2_error_t error;
	machine_t machine;

	if (!open_warmed(context, &machine))
		return;
	if (audit_lines(context, &machine, quiet_window,
	    CM2_NITEMS(quiet_window), &audit) &&
	    TEST_REQUIRE(context, audit.quiet, "not quiet: %s",
	    refusal_text(audit.refusal))) {
		TEST_CHECK_STATUS(context, cm2_array_observe(machine.array,
		    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error);
		TEST_CHECK(context, cm2_array_quiet_valid(machine.array,
		    &audit.token), "an observe ended the token");
		TEST_CHECK_STATUS(context, cm2_array_record_inference(
		    machine.array, CM2_INFERENCE_POWER_UP_ZERO, &error), CM2_OK,
		    &error);
		TEST_CHECK(context, cm2_array_quiet_valid(machine.array,
		    &audit.token), "a recorded inference ended the token");
		bzero(&sink, sizeof(sink));
		sink.begin = sink_begin;
		TEST_CHECK_STATUS(context, cm2_array_trace_attach(machine.array,
		    &sink, &error), CM2_OK, &error);
		TEST_CHECK(context, !cm2_array_quiet_valid(machine.array,
		    &audit.token), "the token is valid under a sink");
		TEST_CHECK_STATUS(context, cm2_array_trace_detach(machine.array,
		    &error), CM2_OK, &error);
		TEST_CHECK(context, cm2_array_quiet_valid(machine.array,
		    &audit.token), "the token did not return with the detach");
		TEST_CHECK_STATUS(context, cm2_array_quiet_repeat(machine.array,
		    &audit.token, 0, no_lines, &issued, &error),
		    CM2_ERR_INTERNAL, &error);
		(void)issue_lines(context, &machine, nop, 1);
		TEST_CHECK(context, !cm2_array_quiet_valid(machine.array,
		    &audit.token) && !cm2_array_quiet_row_matches(machine.array,
		    &audit.token, 1, 0, 1), "an issue left the token valid");
		TEST_CHECK_STATUS(context, cm2_array_quiet_repeat(machine.array,
		    &audit.token, 1, no_lines, &issued, &error),
		    CM2_ERR_INTERNAL, &error);
	}
	machine_close(&machine);

	if (!open_warmed(context, &machine))
		return;
	if (audit_lines(context, &machine, quiet_window,
	    CM2_NITEMS(quiet_window), &audit) && audit.quiet) {
		restore_memory(context, &machine, 0, 9, 1);
		TEST_CHECK(context, !cm2_array_quiet_valid(machine.array,
		    &audit.token) && !cm2_array_quiet_row_matches(machine.array,
		    &audit.token, 1, 0, 1), "a restore left the token valid");
		TEST_CHECK_STATUS(context, cm2_array_quiet_repeat(machine.array,
		    &audit.token, 1, no_lines, &issued, &error),
		    CM2_ERR_INTERNAL, &error);
	}
	machine_close(&machine);

	/*
	 * A later audit names another window, even one of no bundles that
	 * ends where the first did: the first window's token stays dead.
	 */
	if (!open_warmed(context, &machine))
		return;
	if (audit_lines(context, &machine, quiet_window,
	    CM2_NITEMS(quiet_window), &audit) && audit.quiet) {
		cm2_array_audit_t empty;

		if (TEST_REQUIRE_STATUS(context, cm2_array_audit_begin(
		    machine.array, &error), CM2_OK, &error) &&
		    TEST_REQUIRE_STATUS(context, cm2_array_audit_end(
		    machine.array, &empty, &error), CM2_OK, &error)) {
			TEST_CHECK(context, empty.quiet &&
			    cm2_array_quiet_valid(machine.array, &empty.token),
			    "an empty window is not quiet or its token not "
			    "valid");
			TEST_CHECK(context, !cm2_array_quiet_valid(
			    machine.array, &audit.token), "an empty audit "
			    "revived the earlier window's token");
			TEST_CHECK_STATUS(context, cm2_array_quiet_repeat(
			    machine.array, &audit.token, 1, no_lines, &issued,
			    &error), CM2_ERR_INTERNAL, &error);
		}
	}
	machine_close(&machine);

	/* A stop returns the next cycle to the token's end, stopped. */
	if (!machine_open_with(context, &machine, 32, 1, context->fastpaths,
	    true))
		return;
	if (audit_lines(context, &machine, nop, 1, &audit) &&
	    TEST_REQUIRE(context, audit.quiet, "strict: not quiet: %s",
	    refusal_text(audit.refusal))) {
		(void)issue_lines(context, &machine, alias, 1);
		TEST_CHECK_STATUS(context, cm2_array_observe(machine.array,
		    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error);
		TEST_CHECK(context, cm2_array_next_cycle(machine.array) ==
		    audit.token.end_cycle && !cm2_array_quiet_valid(
		    machine.array, &audit.token), "a stopped array keeps the "
		    "token valid, or its next cycle moved");
	}
	machine_close(&machine);
}

/*
 * Row match on a machine of two sections, the window clocking section 0:
 * a copy of the window's LOADB of row 1, which holds zero, at another row.
 */
static void
test_row_match(test_context_t *context)
{
	const uint8_t clean = ecc_check_bits(0);
	const uint8_t deviating = (uint8_t)(clean ^ 1);
	static const struct {
		const char	*what;
		uint32_t	 lines;
		bool		 matches;
	} copies[] = {
		{ "a row that holds the same", 2, true },
		{ "one processor's bit", 3, false },
		{ "one stored check bit", 4, false },
		{ "a may-deviate bit, the word rewritten clean", 6, false },
		{ "the written bit", 7, false },
		{ "a difference in the other section only", 8, true },
		{ "lines memory_row_index() reduces", 64 + 1, false },
	};
	static const char *const store_row_3[] = {
		"store addr=3 we-cntl=hi-lo",
	};
	cm2_array_item_t written = {
		.kind = CM2_ARRAY_ITEM_WRITTEN,
		.field = CM2_ARRAY_WRITTEN_MEMORY,
	};
	cm2_array_audit_t audit;
	cm2_error_t error;
	machine_t machine;

	if (!machine_open_with(context, &machine, 2048, 2, context->fastpaths,
	    false))
		return;
	/*
	 * Row 3 differs from row 1 in one processor alone: a STORE writes
	 * C, zero but in chip 7, through the funnel with its check bits,
	 * and its written bit is cleared again.
	 */
	restore(context, &machine, CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_C, 7,
	    0, 0x0010);
	(void)issue_lines(context, &machine, store_row_3, 1);
	written.row = 3;
	TEST_CHECK_STATUS(context, cm2_array_restore(machine.array, &written,
	    0, &error), CM2_OK, &error);
	/* Row 4's check bits deviate, which sets its may-deviate bit too. */
	restore(context, &machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_CHECK, 0, 4, deviating);
	restore(context, &machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_CHECK, 0, 6, deviating);
	restore(context, &machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_CHECK, 0, 6, clean);
	written.row = 7;
	TEST_CHECK_STATUS(context, cm2_array_restore(machine.array, &written,
	    1, &error), CM2_OK, &error);
	written.row = 8;
	written.section = 1;
	TEST_CHECK_STATUS(context, cm2_array_restore(machine.array, &written,
	    1, &error), CM2_OK, &error);
	if (!issue_lines(context, &machine, quiet_window,
	    CM2_NITEMS(quiet_window)) || !audit_lines(context, &machine,
	    quiet_window, CM2_NITEMS(quiet_window), &audit) ||
	    !TEST_REQUIRE(context, audit.quiet, "not quiet: %s",
	    refusal_text(audit.refusal))) {
		machine_close(&machine);
		return;
	}
	for (size_t c = 0; c < CM2_NITEMS(copies); c++)
		TEST_CHECK(context, cm2_array_quiet_row_matches(machine.array,
		    &audit.token, 1, 0, copies[c].lines) == copies[c].matches,
		    "%s: the row match says %s", copies[c].what,
		    copies[c].matches ? "no" : "yes");
	TEST_CHECK(context, cm2_array_quiet_row_matches(machine.array,
	    &audit.token, 0, 0, 3), "a NOP does not match any lines");
	TEST_CHECK(context, !cm2_array_quiet_row_matches(machine.array,
	    &audit.token, 3, 0, 2), "a STORE of row 5, whose written bit is "
	    "set, matches row 2");
	TEST_CHECK(context, !cm2_array_quiet_row_matches(machine.array,
	    &audit.token, CM2_NITEMS(quiet_window), 0, 1),
	    "a slot past the window matches");
	TEST_CHECK(context, !cm2_array_quiet_row_matches(machine.array,
	    &audit.token, 1, 1, 1), "an unclocked section matches");
	machine_close(&machine);
}

/*
 * The row comparison over a section of 64 chips, whose rows span words
 * of several chips each in the packed engine: rows 20 and 21 hold the
 * same data but at one chip, the range's first, one in the middle or its
 * last, and compare unequal; rows 22 and 23 hold the same data and
 * compare equal.
 */
static void
rows_equal_wide(test_context_t *context)
{
	static const uint32_t differing[] = { 0, 30, 63 };
	const array_engine_ops_t *ops;
	array_range_t range;
	machine_t machine;

	for (size_t d = 0; d < CM2_NITEMS(differing); d++) {
		if (!machine_open_with(context, &machine, 1024, 1,
		    context->fastpaths, false))
			return;
		for (uint32_t chip = 0; chip < 64; chip++) {
			uint16_t data = (uint16_t)(0x1111u * (chip % 15 + 1));

			restore_memory(context, &machine, chip, 20, data);
			restore_memory(context, &machine, chip, 21,
			    chip == differing[d] ? (uint16_t)~data : data);
			restore_memory(context, &machine, chip, 22, data);
			restore_memory(context, &machine, chip, 23, data);
		}
		ops = machine.array->engine_ops;
		range = array_section_range(machine.array, 0);
		TEST_CHECK(context, !ops->rows_equal(machine.array->engine,
		    machine.array, range, 20, 21), "rows that differ at chip "
		    "%u compare equal", (unsigned int)differing[d]);
		TEST_CHECK(context, ops->rows_equal(machine.array->engine,
		    machine.array, range, 22, 23), "equal rows of 64 chips "
		    "compare unequal");
		machine_close(&machine);
	}
}

/*
 * The engines' row comparison alone: two deviating rows whose check bits
 * differ, the may-deviate bits equal, and two that agree; then rows
 * wider than one word (rows_equal_wide()).
 */
static void
test_rows_equal(test_context_t *context)
{
	const uint8_t clean = ecc_check_bits(0);
	const array_engine_ops_t *ops;
	array_range_t range;
	machine_t machine;

	if (!machine_open(context, &machine))
		return;
	restore(context, &machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_CHECK, 1, 10, (uint8_t)(clean ^ 1));
	restore(context, &machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_CHECK, 1, 11, (uint8_t)(clean ^ 2));
	restore(context, &machine, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_CHECK, 1, 12, (uint8_t)(clean ^ 1));
	ops = machine.array->engine_ops;
	range = array_section_range(machine.array, 0);
	TEST_CHECK(context, !ops->rows_equal(machine.array->engine,
	    machine.array, range, 10, 11),
	    "rows whose check bits differ compare equal");
	TEST_CHECK(context, ops->rows_equal(machine.array->engine,
	    machine.array, range, 10, 12),
	    "equal deviating rows compare unequal");
	TEST_CHECK(context, ops->rows_equal(machine.array->engine,
	    machine.array, range, 13, 14),
	    "two rows never written compare unequal");
	machine_close(&machine);
	rows_equal_wide(context);
}

/* The window's MADDR lines in every copy, row 1 moved to moved_row. */
static void
copy_lines(const cm2_bundle_t *window, size_t bundles, uint32_t moved_row,
    uint64_t count,
    uint32_t (*lines)[CM2_ARRAY_PERIOD_MAX][CM2_ARRAY_MAX_SECTIONS])
{
	for (uint64_t i = 0; i < count; i++) {
		for (size_t j = 0; j < bundles; j++) {
			for (int s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++) {
				uint32_t maddr =
				    window[j].section[s].fields.maddr;

				lines[i][j][s] = maddr == 1 ? moved_row : maddr;
			}
		}
	}
}

/*
 * The path counter skipped-cycles holds expected: the cycles a quiet
 * repeat advanced past without stepping them, none when it stepped
 * every copy.
 */
static void
check_skipped_cycles(test_context_t *context, const char *what,
    machine_t *machine, uint64_t expected)
{
	cm2_array_item_t item = { .kind = CM2_ARRAY_ITEM_COUNTER,
	    .field = CM2_ARRAY_COUNTER_SKIPPED_CYCLES };
	cm2_array_view_t view;
	cm2_error_t error;
	uint64_t skipped = 0;

	if (!TEST_REQUIRE_STATUS(context, cm2_array_observe(machine->array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error))
		return;
	if (!TEST_REQUIRE_STATUS(context, cm2_array_read(&view, &item,
	    &skipped, &error), CM2_OK, &error))
		return;
	TEST_CHECK(context, skipped == expected, "%s: %llu cycles skipped, "
	    "not %llu", what, (unsigned long long)skipped,
	    (unsigned long long)expected);
}

/*
 * A quiet repeat of count copies against issuing them on a second
 * machine: the same state, memory included, and the same next cycle.
 * passes of the window run first on both, the last one audited on the
 * first machine. The harness runs it with array-quiet-repeat on and off.
 */
static void
repeat_against_issue(test_context_t *context, const char *what,
    const char *const *window_lines, size_t bundles, int passes,
    uint64_t count, uint32_t moved_row)
{
	static uint32_t lines[8][CM2_ARRAY_PERIOD_MAX][CM2_ARRAY_MAX_SECTIONS];
	cm2_bundle_t window[CM2_ARRAY_PERIOD_MAX];
	uint64_t digests[2] = { 0, 1 };
	cm2_array_audit_t audit;
	cm2_array_issued_t issued;
	cm2_error_t error;
	machine_t machines[2];

	if (!TEST_REQUIRE(context, count <= CM2_NITEMS(lines) &&
	    bundles <= CM2_ARRAY_PERIOD_MAX, "%s: too large a case", what))
		return;
	for (int m = 0; m < 2; m++) {
		if (!machine_open(context, &machines[m]))
			return;
		restore_memory(context, &machines[m], 0, 3, 0x1111);
		restore_memory(context, &machines[m], 0, 4, 0x2222);
		for (int p = 0; p < passes - 1; p++)
			(void)issue_lines(context, &machines[m], window_lines,
			    bundles);
	}
	for (size_t j = 0; j < bundles; j++)
		(void)records_of(context, &machines[0], window_lines[j],
		    &window[j]);
	copy_lines(window, bundles, moved_row, count, lines);

	if (audit_lines(context, &machines[0], window_lines, bundles,
	    &audit) && TEST_REQUIRE(context, audit.quiet, "%s: not quiet: %s",
	    what, refusal_text(audit.refusal))) {
		for (size_t j = 0; j < bundles; j++)
			TEST_CHECK(context, cm2_array_quiet_row_matches(
			    machines[0].array, &audit.token, (uint32_t)j, 0,
			    lines[0][j][0]), "%s: bundle %zu's copy does not "
			    "match", what, j);
		TEST_CHECK_STATUS(context, cm2_array_quiet_repeat(
		    machines[0].array, &audit.token, count,
		    (const uint32_t (*)[CM2_ARRAY_PERIOD_MAX]
		    [CM2_ARRAY_MAX_SECTIONS])lines, &issued, &error), CM2_OK,
		    &error);
		TEST_CHECK(context, issued.run == CM2_ARRAY_RUNNING &&
		    !cm2_array_quiet_valid(machines[0].array, &audit.token),
		    "%s: the repeat did not consume its window", what);
		check_skipped_cycles(context, what, &machines[0],
		    cm2_fastpath_enabled(context->fastpaths,
		    CM2_FASTPATH_ARRAY_QUIET_REPEAT) ? count * bundles : 0);
	}
	(void)issue_lines(context, &machines[1], window_lines, bundles);
	for (uint64_t i = 0; i < count; i++) {
		for (size_t j = 0; j < bundles; j++) {
			cm2_bundle_t copy = window[j];

			copy.section[0].fields.maddr = lines[i][j][0];
			TEST_CHECK_STATUS(context, cm2_array_issue(
			    machines[1].array, &copy, &issued, &error), CM2_OK,
			    &error);
		}
	}
	for (int m = 0; m < 2; m++)
		TEST_CHECK_STATUS(context, cm2_array_state_digest(
		    machines[m].array, true, &digests[m], &error), CM2_OK,
		    &error);
	TEST_CHECK(context, digests[0] == digests[1] &&
	    cm2_array_next_cycle(machines[0].array) ==
	    cm2_array_next_cycle(machines[1].array),
	    "%s: a quiet repeat of %llu copies differs from issuing them",
	    what, (unsigned long long)count);
	machine_close(&machines[0]);
	machine_close(&machines[1]);
}

static void
test_quiet_repeat(test_context_t *context)
{
	static const char *const reads[] = {
		"read addr=3 chip-select=0", "read addr=4 chip-select=0",
		"nop", "nop",
	};

	repeat_against_issue(context, "the reloading window", quiet_window,
	    CM2_NITEMS(quiet_window), 2, 5, 1);
	repeat_against_issue(context, "the reloading window at row 2",
	    quiet_window, CM2_NITEMS(quiet_window), 2, 5, 2);
	/* 4 bundles a copy, 5 copies: each output moves 20 mod 3 entries. */
	repeat_against_issue(context, "two READs of distinct words", reads,
	    CM2_NITEMS(reads), 4, 5, 1);
}

/*
 * With array-quiet-repeat off, a copy whose row does not hold what the
 * window's row held is not quiet: the call fails, naming the copy, and
 * the array has failed.
 */
static void
test_quiet_repeat_refuses(test_context_t *context)
{
	static uint32_t lines[2][CM2_ARRAY_PERIOD_MAX][CM2_ARRAY_MAX_SECTIONS];
	cm2_bundle_t window[CM2_NITEMS(quiet_window)];
	cm2_array_audit_t audit;
	cm2_array_issued_t issued;
	cm2_error_t error;
	machine_t machine;

	if (!machine_open_with(context, &machine, 32, 1,
	    cm2_fastpath_set_without(context->fastpaths,
	    CM2_FASTPATH_ARRAY_QUIET_REPEAT), false))
		return;
	restore_memory(context, &machine, 0, 3, 0x1111);
	for (size_t j = 0; j < CM2_NITEMS(quiet_window); j++)
		(void)records_of(context, &machine, quiet_window[j],
		    &window[j]);
	copy_lines(window, CM2_NITEMS(quiet_window), 3, 2, lines);
	if (issue_lines(context, &machine, quiet_window,
	    CM2_NITEMS(quiet_window)) && audit_lines(context, &machine,
	    quiet_window, CM2_NITEMS(quiet_window), &audit) &&
	    TEST_REQUIRE(context, audit.quiet, "not quiet: %s",
	    refusal_text(audit.refusal))) {
		TEST_CHECK_STATUS(context, cm2_array_quiet_repeat(machine.array,
		    &audit.token, 2, (const uint32_t (*)[CM2_ARRAY_PERIOD_MAX]
		    [CM2_ARRAY_MAX_SECTIONS])lines, &issued, &error),
		    CM2_ERR_INTERNAL, &error);
		TEST_CHECK(context, strstr(error.message, "copy 0") != NULL,
		    "the failure does not name the copy: %s", error.message);
		TEST_CHECK(context, issued.run == CM2_ARRAY_FAILED,
		    "the array runs after a copy that was not quiet");
	}
	machine_close(&machine);
}

/*
 * With array-quiet-repeat off, a copy that is quiet but whose outputs
 * differ from the window's fails too: the copy's first READ moves to row
 * 6, which holds zero, not row 3's 0x1111, and changes no element, and
 * its second READ and the idle bundles after it leave the read data and
 * the outputs the window's end held, so only the comparison of each
 * bundle's pipeline form finds the copy.
 */
static void
test_quiet_repeat_outputs(test_context_t *context)
{
	static const char *const reads[] = {
		"read addr=3 chip-select=0", "read addr=4 chip-select=0",
		"nop", "nop", "nop", "nop",
	};
	static uint32_t lines[1][CM2_ARRAY_PERIOD_MAX][CM2_ARRAY_MAX_SECTIONS];
	cm2_bundle_t window[CM2_NITEMS(reads)];
	cm2_array_audit_t audit;
	cm2_array_issued_t issued;
	cm2_error_t error;
	machine_t machine;

	if (!machine_open_with(context, &machine, 32, 1,
	    cm2_fastpath_set_without(context->fastpaths,
	    CM2_FASTPATH_ARRAY_QUIET_REPEAT), false))
		return;
	restore_memory(context, &machine, 0, 3, 0x1111);
	restore_memory(context, &machine, 0, 4, 0x2222);
	for (size_t j = 0; j < CM2_NITEMS(reads); j++) {
		(void)records_of(context, &machine, reads[j], &window[j]);
		lines[0][j][0] = window[j].section[0].fields.maddr;
	}
	lines[0][0][0] = 6;
	if (issue_lines(context, &machine, reads, CM2_NITEMS(reads)) &&
	    audit_lines(context, &machine, reads, CM2_NITEMS(reads), &audit) &&
	    TEST_REQUIRE(context, audit.quiet, "not quiet: %s",
	    refusal_text(audit.refusal))) {
		TEST_CHECK_STATUS(context, cm2_array_quiet_repeat(machine.array,
		    &audit.token, 1, (const uint32_t (*)[CM2_ARRAY_PERIOD_MAX]
		    [CM2_ARRAY_MAX_SECTIONS])lines, &issued, &error),
		    CM2_ERR_INTERNAL, &error);
		TEST_CHECK(context, strstr(error.message, "the outputs differ") !=
		    NULL, "the failure does not name the outputs: %s",
		    error.message);
		TEST_CHECK(context, issued.run == CM2_ARRAY_FAILED,
		    "the array runs after a copy whose outputs differ");
	}
	machine_close(&machine);
}

static const test_case_t cases[] = {
	TEST_CASE(test_quiet_window),
	TEST_CASE(test_idle_windows),
	TEST_CASE(test_changed_refusals),
	TEST_CASE(test_written_refusals),
	TEST_CASE(test_commit_order),
	TEST_CASE(test_chip_refusal),
	TEST_CASE(test_refusal_timing),
	TEST_CASE(test_pipeline_refusals),
	TEST_CASE(test_other_refusals),
	TEST_CASE(test_token),
	TEST_CASE(test_row_match),
	TEST_CASE(test_rows_equal),
	TEST_CASE(test_quiet_repeat),
	TEST_CASE(test_quiet_repeat_refuses),
	TEST_CASE(test_quiet_repeat_outputs),
	TEST_CASE(test_restore_closes_first),
};

int
main(void)
{
	return (test_main("array_audit", cases, CM2_NITEMS(cases)));
}

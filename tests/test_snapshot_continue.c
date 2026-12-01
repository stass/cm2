/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The snapshot-continue harnesses of design-snapshot.md 11.3, through
 * the snapshot pairs of tests/support/machine_pairs.h: a run saved at a
 * rest point the test draws at random, restored into a fresh machine
 * and continued with the rest of its script, must agree with the run
 * that was saved in every reply and in its saved state after every
 * step, and end with an equal snapshot; the saved run must agree with
 * one never saved (save against no save, SN5). Every case runs under
 * each fast-path set, the restored machine in the same set.
 *
 * The cases: each workload of tests/support/machine_scripts.h; a
 * machine booted from CMOST 6.1.1's CM-2 image that runs Paris
 * macroinstructions, saved inside one and between two, which reads the
 * image and its symbol file from CM2_RUNTIME_DIR and is skipped, with a
 * message, without it; a microcycle limit and a trace allowance that
 * run out after the save, which must stop the restored run where they
 * stop the saved one; an EEPROM write accepted before the save and
 * committed after it; a posting stream, restored with fe-posting off,
 * which keeps posting, records from the restore and replays from the
 * snapshot; and the same on a full-system stream, with a quantum and a
 * bus timeout, saved and restored as a full-system snapshot. The
 * cold-boot replay's case is tests/test_coldboot_replay.c's, which owns
 * the host's side of cold boot.
 *
 * A save writes and a restore reads the whole array, about 35 MB at the
 * test machine's 8,192 processors of 65,536 bits, in about half a second
 * and a second on the primary host, so each case saves a handful of
 * times; the scripts are shorter where the packed engine is off.
 */

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/budget.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/machine.h>

#include "core/machine_impl.h"
#include "support/machine_drive.h"
#include "support/machine_pairs.h"
#include "support/machine_scripts.h"
#include "support/paris_machine.h"
#include "support/seq_fixture.h"
#include "harness.h"

/* A microcycle limit no script reaches. */
#define MICROCYCLES		UINT64_C(50000000)

/* The FEBI's CSR bit that enables EEPROM writes (design-febi.md 5.2). */
#define CSR_EEPROM_WRITE	0x00400000u
/* An EEPROM byte's register and its write time (design-febi.md 5.4). */
#define EEPROM_BYTE		0x8004u
#define EEPROM_WRITE_NS		1000000u

/* How much a case runs in one fast-path set. */
typedef struct extent {
	size_t			steps;
	machine_script_extent_t	runs;
} extent_t;

static extent_t
extent_for(const test_context_t *context)
{
	static const extent_t packed = { .steps = 40, .runs = {
	    .run_ns = 50000, .long_run_ns = 500000 } };
	static const extent_t reference = { .steps = 24, .runs = {
	    .run_ns = 10000, .long_run_ns = 10000 } };

	if (cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_ARRAY_PACKED))
		return (packed);
	return (reference);
}

/*
 * A workload's script may end its run early: the copy loop's pushes into
 * a core held in reset stop it. Up to this many scripts are drawn until
 * one is saved.
 */
#define SCRIPTS_MAX	8

/* The snapshot pairs of machine_pairs.h a case runs. */
typedef enum pair_kind {
	PAIR_NATIVE,		/* machine_snapshot_pair_run() */
	PAIR_POSTING,		/* machine_snapshot_posting_run() */
	PAIR_FULL_SYSTEM	/* the same, on a full-system stream */
} pair_kind_t;

static machine_script_t *
new_script(test_context_t *context)
{
	machine_script_t *script = calloc(1, sizeof(*script));

	TEST_REQUIRE(context, script != NULL, "no memory for a script");
	return (script);
}

/*
 * Run a snapshot pair of kind on random scripts of workload saved after
 * a random step in their first half, until one is saved; every run must
 * agree. Adds the saved run's posts and timeouts to *totals.
 */
static void
saved_pair(test_context_t *context, uint64_t *rng, machine_script_t *script,
    machine_script_workload_t workload, pair_kind_t kind,
    machine_pair_tally_t *totals)
{
	extent_t extent = extent_for(context);
	machine_pair_tally_t tally;
	const char *difference;
	char why[512];
	size_t save_at;

	for (int trial = 0; trial < SCRIPTS_MAX; trial++) {
		machine_script_build(rng, script, &extent.runs, workload, NULL,
		    extent.steps, MICROCYCLES, false);
		if (!TEST_REQUIRE(context, script->pair.count >= 2, "a script "
		    "of %zu steps, too short to save inside",
		    script->pair.count))
			return;
		save_at = 1 + (size_t)(seq_fixture_random(rng) %
		    (script->pair.count / 2));
		if (kind == PAIR_NATIVE)
			difference = machine_snapshot_pair_run(&script->pair,
			    context->fastpaths, save_at, &tally, why,
			    sizeof(why));
		else
			difference = machine_snapshot_posting_run(
			    &script->pair, context->fastpaths,
			    kind == PAIR_FULL_SYSTEM, save_at, &tally, NULL,
			    why, sizeof(why));
		if (!TEST_REQUIRE(context, difference == NULL, "workload %d, "
		    "pair %d, trial %d, saved after step %zu: %s",
		    (int)workload, (int)kind, trial, save_at,
		    difference != NULL ? difference : ""))
			return;
		if (tally.saved) {
			TEST_CHECK(context, kind != PAIR_NATIVE ?
			    tally.saved_after >= save_at :
			    tally.saved_after == save_at, "saved "
			    "after step %zu, not %zu", tally.saved_after,
			    save_at);
			totals->posts += tally.posts;
			totals->timeouts += tally.timeouts;
			return;
		}
	}
	test_fail(context, __FILE__, __LINE__, "workload %d, pair %d: no "
	    "script of %d was saved", (int)workload, (int)kind, SCRIPTS_MAX);
}

/* Each workload through the native API. */
static void
test_continue_workloads(test_context_t *context)
{
	static const machine_script_workload_t workloads[] = {
	    MACHINE_SCRIPT_COPY, MACHINE_SCRIPT_POP_NOTHING,
	    MACHINE_SCRIPT_LOOPS
	};
	machine_pair_tally_t totals = { 0 };
	uint64_t rng = 0x5eed5a7e01u;
	machine_script_t *script;

	if ((script = new_script(context)) == NULL)
		return;
	for (size_t w = 0; w < CM2_NITEMS(workloads); w++)
		saved_pair(context, &rng, script, workloads[w], PAIR_NATIVE,
		    &totals);
	free(script);
}

/*
 * How much of resource a script has drawn after its first steps steps,
 * run through the native API on a fresh machine without limits.
 */
static uint64_t
used_after(test_context_t *context, const machine_script_t *script,
    size_t steps, cm2_resource_t resource)
{
	cm2_machine_params_t params;
	cm2_config_t config;
	cm2_machine_t *m;
	cm2_error_t error;
	uint64_t used;

	machine_drive_config(&config);
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	if (cm2_machine_create(&config, &params, &m, &error) != CM2_OK)
		m = NULL;
	if (m == NULL || machine_drive_load(m, script->pair.program,
	    &error) != CM2_OK) {
		test_fail(context, __FILE__, __LINE__, "the measuring run: %s",
		    error.message);
		cm2_machine_destroy(m);
		return (0);
	}
	for (size_t i = 0; i < steps; i++)
		machine_pair_step(m, &script->steps[i]);
	used = machine_budget_used(m, resource);
	cm2_machine_destroy(m);
	return (used);
}

/*
 * A limit on resource halfway between what the script draws before
 * save_at and in all, which runs out after the save; the pair must find
 * the restored run stopped where the saved one stops.
 */
static void
stop_after_save(test_context_t *context, machine_script_t *script,
    size_t save_at, cm2_resource_t resource)
{
	machine_pair_tally_t tally;
	uint64_t at_save, at_end, limit;
	const char *difference;
	char why[512];

	at_save = used_after(context, script, save_at, resource);
	at_end = used_after(context, script, script->pair.count, resource);
	if (!TEST_REQUIRE(context, at_end > at_save + 1, "%s: the script "
	    "draws %llu before the save and %llu in all",
	    cm2_resource_name(resource), (unsigned long long)at_save,
	    (unsigned long long)at_end))
		return;
	limit = at_save + (at_end - at_save) / 2;
	script->pair.microcycles = resource == CM2_RESOURCE_MICROCYCLES ?
	    limit : MICROCYCLES;
	script->pair.trace_bytes = resource == CM2_RESOURCE_TRACE_BYTES ?
	    limit : 0;
	difference = machine_snapshot_pair_run(&script->pair,
	    context->fastpaths, save_at, &tally, why, sizeof(why));
	TEST_CHECK(context, difference == NULL, "%s limit %llu: %s",
	    cm2_resource_name(resource), (unsigned long long)limit,
	    difference != NULL ? difference : "");
	TEST_CHECK(context, tally.saved && tally.stopped, "%s limit %llu: "
	    "saved %d, stopped %d", cm2_resource_name(resource),
	    (unsigned long long)limit, (int)tally.saved, (int)tally.stopped);
}

/*
 * Budget stops after the save: a microcycle limit and a trace allowance
 * that run out between the save and the end of a random loop program's
 * script. Each must stop the restored run at the same slot and record
 * as the saved one, which the pair compares after every step.
 */
static void
test_continue_budget_stops(test_context_t *context)
{
	extent_t extent = extent_for(context);
	uint64_t rng = 0x5eed5a7e02u;
	machine_script_t *script;

	if ((script = new_script(context)) == NULL)
		return;
	machine_script_build(&rng, script, &extent.runs, MACHINE_SCRIPT_LOOPS,
	    NULL, extent.steps, MICROCYCLES, false);
	stop_after_save(context, script, script->pair.count / 2,
	    CM2_RESOURCE_MICROCYCLES);
	stop_after_save(context, script, script->pair.count / 2,
	    CM2_RESOURCE_TRACE_BYTES);
	free(script);
}

/*
 * An EEPROM write accepted before the save and committed after it: the
 * write's commit, which the FEBI root holds pending, lands at the same
 * time in both runs, and both read the new byte after it.
 */
static void
test_continue_pending_eeprom(test_context_t *context)
{
	machine_pair_tally_t tally;
	machine_script_t *script;
	const char *difference;
	char why[512];

	if ((script = new_script(context)) == NULL)
		return;
	bzero(&script->program, sizeof(script->program));
	SEQ_LOOPS_PUT(&script->program, 0, 0, SEQ_LOOPS_JUMP(0));
	script->pair.program = &script->program;
	script->pair.steps = script->steps;
	script->pair.microcycles = MICROCYCLES;
	machine_script_append(script, MACHINE_PAIR_WRITE, MACHINE_DRIVE_CSR,
	    MACHINE_DRIVE_CSR_SETUP | CSR_EEPROM_WRITE, 0);
	machine_script_append(script, MACHINE_PAIR_WRITE, EEPROM_BYTE, 0x5a,
	    0);
	/* Saved here, with the write pending. */
	machine_script_append(script, MACHINE_PAIR_READ, EEPROM_BYTE, 0, 0);
	machine_script_append(script, MACHINE_PAIR_RUN, 0, 0,
	    EEPROM_WRITE_NS / 2);
	machine_script_append(script, MACHINE_PAIR_READ, MACHINE_DRIVE_CSR, 0,
	    0);
	machine_script_append(script, MACHINE_PAIR_RUN, 0, 0, EEPROM_WRITE_NS);
	machine_script_append(script, MACHINE_PAIR_READ, EEPROM_BYTE, 0, 0);
	machine_script_append(script, MACHINE_PAIR_READ, MACHINE_DRIVE_CSR, 0,
	    0);
	difference = machine_snapshot_pair_run(&script->pair,
	    context->fastpaths, 2, &tally, why, sizeof(why));
	TEST_CHECK(context, difference == NULL, "%s",
	    difference != NULL ? difference : "");
	TEST_CHECK(context, tally.saved, "not saved");
	free(script);
}

/*
 * A posting stream: the copy loop's and the pop-nothing core's traffic
 * on a stream with posting on, saved at a rest point, restored with
 * fe-posting off. The restored run posts as the saved one does, and its
 * recording, which names the snapshot, replays from it synchronously.
 */
static void
test_continue_posting(test_context_t *context)
{
	static const machine_script_workload_t workloads[] = {
	    MACHINE_SCRIPT_COPY, MACHINE_SCRIPT_POP_NOTHING
	};
	machine_pair_tally_t totals = { 0 };
	uint64_t rng = 0x5eed5a7e03u;
	machine_script_t *script;

	if ((script = new_script(context)) == NULL)
		return;
	for (size_t w = 0; w < CM2_NITEMS(workloads); w++)
		saved_pair(context, &rng, script, workloads[w], PAIR_POSTING,
		    &totals);
	TEST_CHECK(context, totals.posts > 0, "no write was posted");
	free(script);
}

/*
 * The posting pair on a full-system stream: a core that never pops, so
 * that pushes fill its input FIFO and meet the bus timeout, saved as a
 * full-system snapshot at a rest point. The restored run must agree in
 * every reply, modeled time, inference record, budget use and stop
 * record after each step, and its recording replay from the snapshot.
 */
static void
test_continue_full_system(test_context_t *context)
{
	machine_pair_tally_t totals = { 0 };
	uint64_t rng = 0x5eed5a7e05u;
	machine_script_t *script;

	if ((script = new_script(context)) == NULL)
		return;
	saved_pair(context, &rng, script, MACHINE_SCRIPT_POP_NOTHING,
	    PAIR_FULL_SYSTEM, &totals);
	TEST_CHECK(context, totals.posts > 0, "no write was posted");
	TEST_CHECK(context, totals.timeouts > 0, "no access met the bus "
	    "timeout");
	free(script);
}

/*
 * The booted script's times, after the run of PARIS_SETTLE_NS that
 * takes the started core into the dispatch cycle's wait: the time a
 * macroinstruction is given to complete, and a run short enough that
 * the core is still inside the routine it began, which the case checks.
 */
#define MACRO_NS		UINT64_C(2000000)
#define MACRO_INSIDE_NS		UINT64_C(2000)

/* The fields the booted program adds, in the VP memory above 0x600. */
#define FIELD_A			UINT32_C(0x1000)
#define FIELD_B			UINT32_C(0x1020)
#define FIELD_SUM		UINT32_C(0x1040)
#define FIELD_LENGTH		UINT32_C(24)

/*
 * One macroinstruction of the booted program after the cold-boot
 * set-up, and the answer words it leaves in the output FIFO.
 */
typedef struct booted_step {
	paris_step_t	step;
	size_t		answers;
} booted_step_t;

/*
 * The booted program after the basic cold-boot set-up of
 * support/paris_machine.h: two constants moved into every processor,
 * their sum, and the sum's logior and maximum, whose answers the host
 * reads, as tests/test_paris_smoke.c issues them. The sum is the
 * macroinstruction saved inside.
 */
static const booted_step_t booted_program[] = {
	/* destination; length; the constant. */
	{ PARIS_STEP("MOVE-CONSTANT-INTERNAL-ALWAYS", FIELD_A, FIELD_LENGTH,
	    0x1234), 0 },
	{ PARIS_STEP("MOVE-CONSTANT-INTERNAL-ALWAYS", FIELD_B, FIELD_LENGTH,
	    0xabcd), 0 },
	/* destination; length : source 1; 0 : source 2. */
	{ PARIS_STEP("U-ADD-3", FIELD_SUM,
	    PARIS_WORD_12_20(FIELD_LENGTH, FIELD_A),
	    PARIS_WORD_12_20(0, FIELD_B)), 0 },
	/* source; one answer word. */
	{ PARIS_STEP("OCMI::GLOBAL-LOGIOR-1", FIELD_SUM), 1 },
	/* source; 0 : length; a selected flag and two halves. */
	{ PARIS_STEP("OCM:GLOBAL-UNSIGNED-MAX", FIELD_SUM,
	    PARIS_WORD_12_20(0, FIELD_LENGTH)), 3 },
};
#define SAVED_INSIDE		"U-ADD-3"

/* The rest points the booted case saves at, by steps taken before. */
typedef struct booted_saves {
	size_t	inside;		/* the core inside SAVED_INSIDE */
	size_t	between;	/* the core waiting after SAVED_INSIDE */
} booted_saves_t;

/*
 * Append to script the host's issue of step: its words pushed, the
 * first with the routine's dispatch code in bits 31:20, the words
 * cm2_machine_issue() forms. False, with a check failed, when the
 * symbol file gives the routine no code.
 */
static bool
append_issue(test_context_t *context, const cm2_symbols_t *symbols,
    const paris_step_t *step, machine_script_t *script)
{
	uint32_t word;

	if (!paris_first_word(context, symbols, step->name, step->words[0],
	    &word))
		return (false);
	machine_script_append(script, MACHINE_PAIR_PUSH, 0, word, 0);
	for (size_t w = 1; w < step->count; w++)
		machine_script_append(script, MACHINE_PAIR_PUSH, 0,
		    step->words[w], 0);
	return (true);
}

/*
 * The booted script: the boot of image, a run into the dispatch cycle's
 * wait, the basic cold-boot set-up's steps and then booted_program's,
 * each issued (append_issue()) and followed by a run in which it
 * completes and by a read of each answer word. SAVED_INSIDE's run is
 * split, so a rest point lies inside it; *saves names that point and the
 * one after its run. False, with a check failed, when the symbol file
 * lacks a routine.
 */
static bool
build_booted_script(test_context_t *context, const cm2_symbols_t *symbols,
    const char *image, machine_script_t *script, booted_saves_t *saves)
{
	const booted_step_t *booted;

	bzero(script, sizeof(*script));
	script->pair.steps = script->steps;
	script->pair.microcycles = MICROCYCLES;
	script->pair.bring_up = MACHINE_PAIR_BOOT;
	script->pair.boot_image = image;
	machine_script_append(script, MACHINE_PAIR_RUN, 0, 0, PARIS_SETTLE_NS);
	for (size_t i = 0; i < paris_cold_boot_count; i++) {
		if (paris_cold_boot[i].set_up != PARIS_SET_UP_BASIC)
			continue;
		if (!append_issue(context, symbols, &paris_cold_boot[i].step,
		    script))
			return (false);
		machine_script_append(script, MACHINE_PAIR_RUN, 0, 0, MACRO_NS);
	}
	for (size_t i = 0; i < CM2_NITEMS(booted_program); i++) {
		booted = &booted_program[i];
		if (!append_issue(context, symbols, &booted->step, script))
			return (false);
		if (strcmp(booted->step.name, SAVED_INSIDE) == 0) {
			machine_script_append(script, MACHINE_PAIR_RUN, 0, 0,
			    MACRO_INSIDE_NS);
			saves->inside = script->pair.count;
		}
		machine_script_append(script, MACHINE_PAIR_RUN, 0, 0, MACRO_NS);
		if (strcmp(booted->step.name, SAVED_INSIDE) == 0)
			saves->between = script->pair.count;
		for (size_t a = 0; a < booted->answers; a++)
			machine_script_append(script, MACHINE_PAIR_READ,
			    MACHINE_DRIVE_FIFO, 0, 0);
	}
	return (true);
}

/*
 * The saves lie where the case says: run the script on a booted machine
 * of its own, whose start is the script's boot and first run, of
 * PARIS_SETTLE_NS, and require the core, read without failure,
 * outside that wait's routine at saves->inside, and back in it with
 * every input word taken at saves->between.
 */
static void
check_booted_saves(test_context_t *context, const machine_script_t *script,
    const booted_saves_t *saves)
{
	const cm2_routine_t *routine;
	paris_machine_t pm;

	if (!paris_start_machine(context, CM2_CHIP_BETA, MICROCYCLES, &pm))
		return;
	for (size_t i = 1; i < saves->between; i++) {
		machine_pair_step(pm.m, &script->steps[i]);
		if (i + 1 != saves->inside)
			continue;
		routine = paris_current_routine(context, &pm);
		TEST_CHECK(context, routine != NULL &&
		    routine != pm.wait_routine, "after %zu steps the core is "
		    "not inside %s but in %s", saves->inside, SAVED_INSIDE,
		    routine != NULL ? routine->name : "no routine");
	}
	TEST_CHECK(context, paris_core_waits(context, &pm), "after %zu steps "
	    "the core does not wait after %s", saves->between, SAVED_INSIDE);
	paris_stop_machine(&pm);
}

/*
 * A booted machine saved inside a macroinstruction and between two: the
 * booted script through the snapshot pair, once saved while the core
 * runs SAVED_INSIDE and once saved in the wait after it. Each restored
 * run must agree with the saved one after every step, the third,
 * unsaved run with the saved one, and the two must end in equal
 * snapshots.
 */
static void
test_continue_booted(test_context_t *context)
{
	char image[PATH_MAX], why[512];
	machine_pair_tally_t tally;
	cm2_symbols_t *symbols;
	machine_script_t *script;
	const char *difference, *where;
	booted_saves_t saves;
	size_t save_at;

	if (!paris_runtime_path(context, PARIS_IMAGE_FILE, image))
		return;
	symbols = paris_load_symbols(context);
	if (symbols == NULL)
		return;
	script = new_script(context);
	if (script == NULL)
		goto out;
	if (!build_booted_script(context, symbols, image, script, &saves))
		goto out;
	check_booted_saves(context, script, &saves);

	for (int point = 0; point < 2; point++) {
		save_at = point == 0 ? saves.inside : saves.between;
		where = point == 0 ? "inside" : "after";
		difference = machine_snapshot_pair_run(&script->pair,
		    context->fastpaths, save_at, &tally, why, sizeof(why));
		TEST_CHECK(context, difference == NULL, "saved %s %s: %s",
		    where, SAVED_INSIDE, difference != NULL ? difference : "");
		TEST_CHECK(context, tally.saved && !tally.stopped, "saved %s "
		    "%s: saved %d, stopped %d", where, SAVED_INSIDE,
		    (int)tally.saved, (int)tally.stopped);
	}
out:
	cm2_symbols_free(symbols);
	free(script);
}

static const test_case_t cases[] = {
	TEST_CASE(test_continue_workloads),
	TEST_CASE(test_continue_booted),
	TEST_CASE(test_continue_budget_stops),
	TEST_CASE(test_continue_pending_eeprom),
	TEST_CASE(test_continue_posting),
	TEST_CASE(test_continue_full_system),
};

int
main(void)
{
	return (test_main("snapshot_continue", cases, CM2_NITEMS(cases)));
}

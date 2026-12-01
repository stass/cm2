/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * A booted Paris machine for test cases (see paris_machine.h).
 */

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/assets.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/machine.h>
#include <cm2/microcode.h>

#include "core/machine_impl.h"
#include "febi/febi.h"
#include "support/machine_drive.h"
#include "support/machine_inspect.h"
#include "support/paris_machine.h"
#include "harness.h"

/*
 * A macroinstruction runs in chunks of RUN_CHUNK_NS of modeled time
 * until the core waits for the next, at most RUN_LIMIT_NS: well past a
 * send's petit cycles and the scratch RAM's clearing.
 */
#define RUN_CHUNK_NS		UINT64_C(2000000)
#define RUN_LIMIT_NS		UINT64_C(400000000)

/*
 * Cold boot's set-up, in cold boot's order, by its own calls with its
 * values, each step citing its fixture records (manual 16.4, and
 * Appendix E for the words). The basic set-up: the bound windows; the
 * router dimensions and chip offset; the VP ratio, the flag bases and
 * the VP increments, without which a VP loop counts down from a ratio
 * of 0; the chips' RUG error register, without which no chip drives the
 * global line; and the context flag set in every processor. The router
 * adds the scratch RAM cleared and its delivery flags written, the bad
 * wires and ROUTER-INIT-CODE.
 */
const paris_cold_boot_step_t paris_cold_boot[] = {
	/* 80, 81: 0; lower bound; upper bound. */
	{ PARIS_STEP("SET-UC-MADDR-BOUNDS", 0, PARIS_USER_LOWER,
	    PARIS_USER_UPPER), PARIS_SET_UP_BASIC },
	{ PARIS_STEP("SET-UC-SCRATCH-BOUNDS", 0, PARIS_SCRATCH_LOWER,
	    PARIS_SCRATCH_UPPER), PARIS_SET_UP_BASIC },
	/* 87: router dimensions; 0 : chip offset. */
	{ PARIS_STEP("SET-PHYSICAL-REGISTERS", PARIS_ROUTER_DIMENSIONS,
	    PARIS_WORD_12_20(0, PARIS_CHIP_OFFSET)), PARIS_SET_UP_BASIC },
	/* 84: the VP ratio. */
	{ PARIS_STEP("LOAD-VP-RATIO", PARIS_VP_RATIO), PARIS_SET_UP_BASIC },
	/*
	 * 85: context base; 0 : context increment; 0 : overflow base; 0 :
	 * test base; 0 : carry base; 0 : other increment.
	 */
	{ PARIS_STEP("LOAD-VP-FLAG-REGISTERS", PARIS_CONTEXT_FLAG,
	    PARIS_WORD_12_20(0, PARIS_VPS),
	    PARIS_WORD_12_20(0, PARIS_OVERFLOW_FLAG),
	    PARIS_WORD_12_20(0, PARIS_TEST_FLAG),
	    PARIS_WORD_12_20(0, PARIS_CARRY_FLAG),
	    PARIS_WORD_12_20(0, PARIS_VPS)), PARIS_SET_UP_BASIC },
	/*
	 * 86: destination increment; source 2 : source 1 increments; 0 :
	 * source 3 increment.
	 */
	{ PARIS_STEP("LOAD-FOUR-VP-REGISTERS", PARIS_VPS,
	    PARIS_WORD_16_16(PARIS_VPS, PARIS_VPS),
	    PARIS_WORD_16_16(0, PARIS_VPS)), PARIS_SET_UP_BASIC },
	/* 194: no argument. */
	{ PARIS_STEP("CLEAR-UC-SCRATCH-RAM", 0), PARIS_SET_UP_ROUTER },
	/* 206, 207: location; high : low. */
	{ PARIS_STEP("WRITE-TO-UC-SCRATCH-RAM-INTERNAL",
	    PARIS_SCRATCH_RETURNS_TIME, PARIS_WORD_16_16(0, 0)),
	    PARIS_SET_UP_ROUTER },
	{ PARIS_STEP("WRITE-TO-UC-SCRATCH-RAM-INTERNAL",
	    PARIS_SCRATCH_TIMEOUT_ERROR, PARIS_WORD_16_16(0, 1)),
	    PARIS_SET_UP_ROUTER },
	/* 212: address; zero-first flag : data. */
	{ PARIS_STEP("WRITE-SLICE-16-ALWAYS", PARIS_RUG_SOURCE,
	    PARIS_WORD_16_16(1, 0)), PARIS_SET_UP_BASIC },
	/* 213: source; register number x 16 : data. */
	{ PARIS_STEP("WRITE-RUG-IMMEDIATE", PARIS_RUG_SOURCE,
	    PARIS_WORD_16_16(PARIS_RUG_ERROR_ADDRESS, PARIS_RUG_ERROR_VALUE)),
	    PARIS_SET_UP_BASIC },
	/* 219, 220: no argument. */
	{ PARIS_STEP("PHYSICAL-SET-CONTEXT", 0), PARIS_SET_UP_BASIC },
	{ PARIS_STEP("OCMI::SET-CONTEXT", 0), PARIS_SET_UP_BASIC },
	/* 221: source 0; register number x 16 : data. */
	{ PARIS_STEP("WRITE-RUG-IMMEDIATE", 0,
	    PARIS_WORD_16_16(PARIS_RUG_BAD_WIRE_ADDRESS,
	    PARIS_RUG_BAD_WIRE_VALUE)), PARIS_SET_UP_ROUTER },
	/* 222: no argument. */
	{ PARIS_STEP("ROUTER-INIT-CODE", 0), PARIS_SET_UP_ROUTER },
};
const size_t paris_cold_boot_count = CM2_NITEMS(paris_cold_boot);

bool
paris_runtime_path(test_context_t *context, const char *file,
    char path[PATH_MAX])
{
	static bool reported;
	const char *directory = getenv(PARIS_RUNTIME_VARIABLE);
	int length;

	if (directory == NULL || directory[0] == '\0') {
		if (!reported)
			printf("%s: the checks that need %s are skipped: it "
			    "is not set\n", context->suite_name,
			    PARIS_RUNTIME_VARIABLE);
		reported = true;
		return (false);
	}
	length = snprintf(path, PATH_MAX, "%s/%s", directory, file);
	return (TEST_REQUIRE(context, length > 0 && length < PATH_MAX,
	    "%s: path too long", PARIS_RUNTIME_VARIABLE));
}

cm2_symbols_t *
paris_load_symbols(test_context_t *context)
{
	cm2_input_request_t request = {
		.role = CM2_INPUT_SYMBOL_FILE,
		.max_bytes = CM2_SYMBOLS_MAX_BYTES,
		.fastpaths = context->fastpaths,
	};
	cm2_symbols_t *symbols = NULL;
	char path[PATH_MAX];
	cm2_error_t error;
	cm2_input_t input;

	if (!paris_runtime_path(context, PARIS_SYMBOL_FILE, path))
		return (NULL);
	if (!TEST_REQUIRE_STATUS(context, cm2_input_load(path, &request,
	    &input, &error), CM2_OK, &error))
		return (NULL);
	TEST_CHECK_STATUS(context, cm2_symbols_parse(input.bytes,
	    input.identity.size, &symbols, &error), CM2_OK, &error);
	cm2_input_free(&input);
	return (symbols);
}

/*
 * The machine created and booted into pm->m, which the caller destroys
 * on failure, and run into the dispatch cycle's wait.
 */
static bool
boot_into_wait(test_context_t *context, cm2_chip_kind_t kind,
    uint64_t microcycles, const char *image_path, paris_machine_t *pm)
{
	cm2_boot_options_t options = { .image_path = image_path };
	cm2_seq_identity_t identity;
	cm2_machine_params_t params;
	cm2_machine_run_t run;
	cm2_config_t config;
	cm2_error_t error;

	machine_drive_config(&config);
	config.chip = kind;
	machine_drive_params(&params, context->fastpaths, microcycles);
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_create(&config, &params,
	    &pm->m, &error), CM2_OK, &error))
		return (false);
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_boot(pm->m, &options,
	    &identity, &error), CM2_OK, &error))
		return (false);
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_run(pm->m, PARIS_SETTLE_NS,
	    &run, &error), CM2_OK, &error))
		return (false);
	return (TEST_REQUIRE(context, run == CM2_MACHINE_REACHED,
	    "the boot's run stopped"));
}

bool
paris_start_machine(test_context_t *context, cm2_chip_kind_t kind,
    uint64_t microcycles, paris_machine_t *pm)
{
	char path[PATH_MAX];

	pm->m = NULL;
	pm->symbols = NULL;
	pm->wait_routine = NULL;
	if (!paris_runtime_path(context, PARIS_IMAGE_FILE, path))
		return (false);
	pm->symbols = paris_load_symbols(context);
	if (pm->symbols == NULL)
		return (false);

	if (boot_into_wait(context, kind, microcycles, path, pm)) {
		pm->wait_routine = paris_current_routine(context, pm);
		if (TEST_REQUIRE(context, pm->wait_routine != NULL,
		    "the started core waits in no routine"))
			return (true);
	}
	paris_stop_machine(pm);
	return (false);
}

void
paris_stop_machine(paris_machine_t *pm)
{
	cm2_machine_destroy(pm->m);
	cm2_symbols_free(pm->symbols);
	pm->m = NULL;
	pm->symbols = NULL;
}

const cm2_routine_t *
paris_current_routine(test_context_t *context, const paris_machine_t *pm)
{
	uint64_t address = machine_inspect_register(context, pm->m, 0,
	    "micro-address", 0);

	if (address == UINT64_MAX)
		return (NULL);
	return (cm2_symbols_containing(pm->symbols, CM2_LAYOUT_PRIMARY,
	    (uint32_t)address));
}

bool
paris_core_waits(test_context_t *context, const paris_machine_t *pm)
{
	const cm2_routine_t *routine = paris_current_routine(context, pm);

	if (routine == NULL || routine != pm->wait_routine)
		return (false);
	return (machine_inspect_register(context, pm->m, 0, "ififo-count",
	    0) == 0);
}

bool
paris_first_word(test_context_t *context, const cm2_symbols_t *symbols,
    const char *name, uint32_t argument, uint32_t *word)
{
	const cm2_routine_t *routine = cm2_symbols_find(symbols, name);

	if (!TEST_REQUIRE(context, routine != NULL, "the symbol file names "
	    "no routine %s", name))
		return (false);
	if (!TEST_REQUIRE(context, routine->dispatch != 0 &&
	    routine->dispatch <= PARIS_DISPATCH_MAX, "the symbol file gives "
	    "%s no 12-bit dispatch code", name))
		return (false);
	if (!TEST_REQUIRE(context, argument <= PARIS_ARGUMENT_MAX, "%s: the "
	    "first argument 0x%x is wider than 20 bits", name, argument))
		return (false);
	*word = routine->dispatch << 20 | argument;
	return (true);
}

/* Fail the check with the run's stop record, which names what stopped. */
static void
report_stop(test_context_t *context, const paris_machine_t *pm,
    const char *name)
{
	cm2_machine_stop_t stop;
	cm2_error_t error;

	if (TEST_REQUIRE_STATUS(context, cm2_machine_stop(pm->m, &stop,
	    &error), CM2_OK, &error))
		test_fail(context, __FILE__, __LINE__, "%s stopped the run: "
		    "0x%08x, %s", name, cm2_machine_stop_code(&stop),
		    stop.explanation.message);
}

bool
paris_issue_watched(test_context_t *context, const paris_machine_t *pm,
    const char *name, const uint32_t *args, size_t nargs,
    const paris_watch_t *watch)
{
	uint64_t chunk_ns = watch != NULL ? watch->chunk_ns : RUN_CHUNK_NS;
	uint64_t limit_ns = watch != NULL ? watch->limit_ns : RUN_LIMIT_NS;
	const cm2_routine_t *routine = NULL;
	cm2_machine_reply_t reply;
	cm2_machine_run_t run;
	cm2_error_t error;
	size_t pushed;
	bool dropped, waiting = false;

	if (!TEST_REQUIRE_STATUS(context, cm2_machine_issue(pm->m, 0,
	    pm->symbols, name, args, nargs, &pushed, &dropped, &reply,
	    &error), CM2_OK, &error))
		return (false);
	if (!TEST_REQUIRE(context, pushed == nargs && !dropped, "%s: %zu of "
	    "%zu words delivered", name, pushed, nargs))
		return (false);

	for (uint64_t spent = 0; !waiting && spent < limit_ns;
	    spent += chunk_ns) {
		if (!TEST_REQUIRE_STATUS(context, cm2_machine_run(pm->m,
		    chunk_ns, &run, &error), CM2_OK, &error))
			return (false);
		if (run == CM2_MACHINE_STOPPED) {
			report_stop(context, pm, name);
			return (false);
		}
		if (watch != NULL && !watch->look(context, pm, watch->self))
			return (false);
		waiting = paris_core_waits(context, pm);
	}
	if (waiting)
		return (true);
	routine = paris_current_routine(context, pm);
	test_fail(context, __FILE__, __LINE__, "%s did not return to the "
	    "wait: the core is in %s at 0x%05llx with %llu input words", name,
	    routine != NULL ? routine->name : "no routine",
	    (unsigned long long)machine_inspect_register(context, pm->m, 0,
	    "micro-address", 0),
	    (unsigned long long)machine_inspect_register(context, pm->m, 0,
	    "ififo-count", 0));
	return (false);
}

bool
paris_issue(test_context_t *context, const paris_machine_t *pm,
    const char *name, const uint32_t *args, size_t nargs)
{
	return (paris_issue_watched(context, pm, name, args, nargs, NULL));
}

bool
paris_issue_steps(test_context_t *context, const paris_machine_t *pm,
    const paris_step_t *steps, size_t count)
{
	for (size_t i = 0; i < count; i++) {
		if (!paris_issue(context, pm, steps[i].name, steps[i].words,
		    steps[i].count))
			return (false);
	}
	return (true);
}

bool
paris_set_up_as_cold_boot(test_context_t *context, const paris_machine_t *pm,
    paris_set_up_t set_up)
{
	const paris_step_t *step;

	for (size_t i = 0; i < paris_cold_boot_count; i++) {
		if (paris_cold_boot[i].set_up > set_up)
			continue;
		step = &paris_cold_boot[i].step;
		if (!paris_issue(context, pm, step->name, step->words,
		    step->count))
			return (false);
	}
	return (true);
}

bool
paris_read_answers(test_context_t *context, const paris_machine_t *pm,
    const char *name, uint32_t *words, size_t count)
{
	uint64_t waiting = machine_inspect_register(context, pm->m, 0,
	    "ofifo-count", 0);
	cm2_machine_reply_t reply;
	cm2_error_t error;

	if (!TEST_REQUIRE(context, waiting == count, "%s answered %llu "
	    "words, expected %zu", name, (unsigned long long)waiting, count))
		return (false);
	for (size_t i = 0; i < count; i++) {
		if (!TEST_REQUIRE_STATUS(context, cm2_machine_read(pm->m, 0,
		    FEBI_UCFIFO, &reply, &error), CM2_OK, &error))
			return (false);
		if (!TEST_REQUIRE(context, reply.bus == CM2_MACHINE_BUS_OK,
		    "%s: the read of answer %zu ended with bus %u", name, i,
		    reply.bus))
			return (false);
		words[i] = reply.value;
	}
	return (true);
}

bool
paris_read_field(test_context_t *context, const paris_machine_t *pm,
    uint32_t address, uint32_t length, uint32_t values[PARIS_PROCESSORS])
{
	cm2_array_item_t item = {
		.kind = CM2_ARRAY_ITEM_MEMORY,
		.field = CM2_ARRAY_MEMORY_DATA,
	};
	cm2_array_view_t view;
	cm2_error_t error;
	uint64_t word;

	if (!TEST_REQUIRE_STATUS(context, machine_array_view(pm->m, &view,
	    &error), CM2_OK, &error))
		return (false);
	bzero(values, PARIS_PROCESSORS * sizeof(values[0]));
	for (uint32_t chip = 0; chip < PARIS_CHIPS; chip++) {
		item.chip = chip;
		for (uint32_t bit = 0; bit < length; bit++) {
			item.row = address + bit;
			if (!TEST_REQUIRE_STATUS(context, cm2_array_read(&view,
			    &item, &word, &error), CM2_OK, &error))
				return (false);
			for (uint32_t pin = 0; pin < PARIS_CHIP_PROCESSORS;
			    pin++)
				values[chip * PARIS_CHIP_PROCESSORS + pin] |=
				    (uint32_t)((word >> pin) & 1u) << bit;
		}
	}
	return (true);
}

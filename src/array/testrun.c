/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The test-program runner. It builds the program's machine, the engine-
 * test machine: the router, the cube wires, the matrix boards, the
 * direct path, SPRINT and the I/O system in the states the machine line
 * gives them, each modeled part by the runner's own model (part_keys[],
 * part_models[]; design-array.md 5.8, 7.2), SPRINT created
 * with the program's init sprint lines applied (design-sprint-fpu.md
 * 7.5). Then it executes the statements in order: a bundle is issued (a
 * repeat, of one bundle or of a period, through cm2_array_repeat()), an
 * init restores elements, and an expect observes the array and compares. A
 * failed expectation is reported with its line, the expected and
 * observed values, the cycle, the engine and the fast-path set, and the
 * run goes on.
 *
 * Each bundle statement keeps the cycles it issued, [first, end), empty
 * when the array had stopped before it. A stop belongs to the statement
 * that caused it: the expect sense whose sample stopped the array in
 * strict mode, or else the latest bundle statement whose cycles hold the
 * stop's cycle. Those ranges place an unexpected stop at its line, count
 * the bundles that executed, and let expect stop accept only a stop of the
 * last bundle statement or of a sample after it.
 *
 * In differential mode a second machine, with no fast paths, runs the same
 * statements, and after every bundle statement the two are compared: every
 * element of the canonical state but memory, the rows the statement's
 * bundles addressed, the run state and stop, and the inference record;
 * at the end, the whole canonical state.
 */

#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/budget.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/inference.h>
#include <cm2/testprog.h>

#include "array/array_impl.h"
#include "array/array_tables.h"
#include "array/board.h"
#include "array/program_syntax.h"
#include "array/testprog_impl.h"
#include "core/config_keys.h"
#include "core/digest.h"
#include "core/internal.h"
#include "io/io.h"
#include "net/net.h"
#include "sprint/sprint.h"

/* No statement: a stop no statement caused, or no bundle statement yet. */
#define NO_STATEMENT	SIZE_MAX

/* One machine the program runs on, with what it owns. */
typedef struct run_machine {
	cm2_budget_t		 budget;
	cm2_chip_kind_t		*chip_kinds;
	array_board_t		 board;
	net_parts_t		 net;		/* when the router is modeled */
	sprint_t		*sprint;	/* when SPRINT is modeled */
	io_part_t		*io;		/* when the I/O system is */
	/* Why SPRINT was created without the init sprint lines, if it was. */
	bool			 sprint_init_refused;
	cm2_error_t		 sprint_init_refusal;
	cm2_array_t		*array;
	cm2_array_text_trace_t	 trace;
} run_machine_t;

/*
 * A model the runner installs (part_models[]): install makes the parts of
 * its mask modeled parts of the params, of the variant the program's
 * machine line gives, keeping what it allocates in the machine, and
 * release frees that, whether or not install ran or finished; installed
 * says whether params hold exactly the hooks it installs, and
 * at_power_up, asked only when installed holds, whether those parts hold
 * their power-up state, the only state a machine line starts them from.
 */
typedef struct part_model {
	const char	*name;		/* its parts, for messages */
	uint32_t	 parts;		/* bit p: part p */
	cm2_status_t	(*install)(run_machine_t *machine,
			    const cm2_testprog_t *program,
			    cm2_array_params_t *params, cm2_error_t *error);
	void		(*release)(run_machine_t *machine);
	bool		(*installed)(const cm2_array_params_t *params);
	bool		(*at_power_up)(const cm2_array_params_t *params);
} part_model_t;

#define PART_BIT(part)	(UINT32_C(1) << (part))

_Static_assert(CM2_ARRAY_PART_COUNT <= 32, "a model's mask holds every part");

/* The cycles a bundle statement issued on the main machine. */
typedef struct statement_cycles {
	uint64_t	first;
	uint64_t	end;		/* first when it issued nothing */
} statement_cycles_t;

typedef struct runner {
	const cm2_testprog_t	*program;
	const cm2_testprog_options_t *options;
	cm2_testprog_result_t	*result;
	run_machine_t		 main;
	run_machine_t		 reference;	/* differential mode */
	statement_cycles_t	*cycles;	/* per statement */
	uint64_t		 issued;	/* their cycles, summed */
	size_t			 current;	/* the running statement */
	size_t			 sample_stop;	/* whose sample stopped */
	bool			 stop_expected;
	bool			 diverged;
} runner_t;

/* The first element two machines' canonical states disagree on. */
typedef struct compare_context {
	const cm2_array_t	*other;
	bool			 differs;
	cm2_array_item_t	 item;
	uint64_t		 value;
	uint64_t		 other_value;
} compare_context_t;

static bool	board_at_power_up(const cm2_array_params_t *params);
static void	compare_machines(runner_t *runner, uint32_t line,
		    const testprog_statement_t *statement, bool whole);
static void	compare_row(compare_context_t *context,
		    const cm2_array_t *array, uint32_t row);
static bool	compare_visit(void *self, const cm2_array_item_t *item,
		    uint64_t value);
static void	describe_item(const cm2_array_item_t *item, char *text,
		    size_t size);
static void	describe_run(const cm2_array_stop_info_t *stop, char *text,
		    size_t size);
static bool	read_stop(cm2_array_t *array, cm2_array_stop_info_t *stop);
static uint64_t	executed_bundles(const runner_t *runner);
static void	expect_inference(runner_t *runner,
		    const testprog_statement_t *statement);
static cm2_status_t	expect_items(runner_t *runner,
			    const testprog_statement_t *statement,
			    const cm2_array_view_t *view, cm2_error_t *error);
static void	expect_inference_set(runner_t *runner,
		    const testprog_statement_t *statement);
static void	expect_rug(runner_t *runner,
		    const testprog_statement_t *statement);
static cm2_status_t	expect_sense(runner_t *runner,
			    const testprog_statement_t *statement,
			    cm2_error_t *error);
static void	expect_stop(runner_t *runner,
		    const testprog_statement_t *statement,
		    const cm2_array_view_t *view);
static bool	inference_difference(const runner_t *runner, char *text,
		    size_t size);
static void	describe_sprint(const cm2_testprog_t *program,
		    const sprint_assignment_t *assignment, char *text,
		    size_t size);
static cm2_status_t	expect_sprint(runner_t *runner,
			    const testprog_statement_t *statement,
			    const cm2_array_view_t *view, cm2_error_t *error);
static cm2_status_t	install_board(run_machine_t *machine,
			    const cm2_testprog_t *program,
			    cm2_array_params_t *params, cm2_error_t *error);
static cm2_status_t	install_net(run_machine_t *machine,
			    const cm2_testprog_t *program,
			    cm2_array_params_t *params, cm2_error_t *error);
static cm2_status_t	install_parts(run_machine_t *machine,
			    const cm2_testprog_t *program,
			    cm2_array_params_t *params, cm2_error_t *error);
static cm2_status_t	install_sprint(run_machine_t *machine,
			    const cm2_testprog_t *program,
			    cm2_array_params_t *params, cm2_error_t *error);
static size_t	last_bundle_before(const runner_t *runner, size_t statement);
static cm2_status_t	machine_create(runner_t *runner,
			    run_machine_t *machine,
			    cm2_fastpath_set_t fastpaths, cm2_error_t *error);
static void	machine_destroy(run_machine_t *machine);
static bool	model_wanted(const part_model_t *model,
		    const cm2_array_part_state_t states[CM2_ARRAY_PART_COUNT]);
static const part_model_t *part_model(cm2_array_part_t part);
static void	release_board(run_machine_t *machine);
static void	release_net(run_machine_t *machine);
static void	release_sprint(run_machine_t *machine);
static cm2_status_t	attach_trace(runner_t *runner, cm2_error_t *error);
static cm2_status_t	end_trace(runner_t *runner, cm2_status_t run_status,
			    cm2_error_t *error);
static void	render_bundle(const runner_t *runner,
		    const testprog_statement_t *statement, char *text,
		    size_t size);
static void	report(runner_t *runner, uint32_t line, const char *format,
		    ...) CM2_PRINTFLIKE(3, 4);
static void	report_stop(runner_t *runner,
		    const cm2_array_stop_info_t *stop);
static bool	run_difference(runner_t *runner, char *text, size_t size);
static cm2_status_t	issue_periods(cm2_array_t *array,
			    const cm2_bundle_t *records, uint32_t period,
			    uint64_t bundles, cm2_error_t *error);
static cm2_status_t	run_bundle(runner_t *runner, size_t index,
			    cm2_error_t *error);
static cm2_status_t	run_expect(runner_t *runner,
			    const testprog_statement_t *statement,
			    cm2_error_t *error);
static void	run_init(runner_t *runner, run_machine_t *machine,
		    const testprog_statement_t *statement, bool reported);
static void	run_init_inference(runner_t *runner, run_machine_t *machine,
		    const testprog_statement_t *statement, bool reported);
static void	run_init_written_all(runner_t *runner,
		    run_machine_t *machine,
		    const testprog_statement_t *statement, bool reported);
static cm2_status_t	sample_output(runner_t *runner,
			    const testprog_statement_t *statement,
			    cm2_array_output_t output, uint16_t *sample,
			    cm2_error_t *error);
static bool	state_difference(runner_t *runner,
		    const testprog_statement_t *statement, bool whole,
		    char *text, size_t size);
static size_t	stop_statement(const runner_t *runner,
		    const cm2_array_stop_info_t *stop);

cm2_status_t
cm2_testprog_run(const cm2_testprog_t *program,
    const cm2_testprog_options_t *options, cm2_testprog_result_t *result,
    cm2_error_t *error)
{
	runner_t runner;
	cm2_status_t status;
	cm2_array_view_t view;
	cm2_array_stop_info_t stop;

	bzero(result, sizeof(*result));
	bzero(&runner, sizeof(runner));
	runner.program = program;
	runner.options = options;
	runner.result = result;
	runner.sample_stop = NO_STATEMENT;
	runner.cycles = calloc(program->statement_count + 1,
	    sizeof(*runner.cycles));
	if (runner.cycles == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "out of memory for the run"));

	status = machine_create(&runner, &runner.main, options->fastpaths,
	    error);
	if (status == CM2_OK && options->differential)
		status = machine_create(&runner, &runner.reference,
		    cm2_fastpath_set_none(), error);
	if (status == CM2_OK && options->trace != NULL)
		status = attach_trace(&runner, error);

	for (size_t i = 0; i < program->statement_count && status == CM2_OK;
	    i++) {
		const testprog_statement_t *statement =
		    &program->statements[i];

		runner.current = i;
		switch (statement->kind) {
		case TESTPROG_BUNDLE:
			status = run_bundle(&runner, i, error);
			break;
		case TESTPROG_INIT:
			run_init(&runner, &runner.main, statement, true);
			if (options->differential)
				run_init(&runner, &runner.reference, statement,
				    false);
			break;
		case TESTPROG_INIT_INFERENCE:
			run_init_inference(&runner, &runner.main, statement,
			    true);
			if (options->differential)
				run_init_inference(&runner, &runner.reference,
				    statement, false);
			break;
		case TESTPROG_INIT_WRITTEN_ALL:
			run_init_written_all(&runner, &runner.main, statement,
			    true);
			if (options->differential)
				run_init_written_all(&runner,
				    &runner.reference, statement, false);
			break;
		case TESTPROG_EXPECT_ITEM:
		case TESTPROG_EXPECT_SPRINT:
		case TESTPROG_EXPECT_RUG:
		case TESTPROG_EXPECT_SENSE:
		case TESTPROG_EXPECT_STOP:
		case TESTPROG_EXPECT_INFERENCE:
		case TESTPROG_EXPECT_INFERENCE_SET:
			status = run_expect(&runner, statement, error);
			break;
		}
	}

	/* A stop no expect stop named is a failure of the program. */
	if (status == CM2_OK)
		status = cm2_array_observe(runner.main.array, CM2_ARRAY_NOW,
		    &view, error);
	if (status == CM2_OK && !runner.stop_expected &&
	    cm2_array_run_state(runner.main.array) == CM2_ARRAY_STOPPED &&
	    cm2_array_read_stop(&view, &stop, NULL) == CM2_OK)
		report_stop(&runner, &stop);
	if (status == CM2_OK && options->differential)
		compare_machines(&runner, program->statement_count == 0 ? 0 :
		    program->statements[program->statement_count - 1].line,
		    NULL, true);
	if (runner.main.array != NULL)
		result->bundles = executed_bundles(&runner);
	if (status == CM2_OK)
		status = cm2_array_state_digest(runner.main.array, true,
		    &result->state_digest, error);
	if (status == CM2_OK) {
		cm2_inference_record_t record;

		cm2_array_inferences(runner.main.array, &record);
		result->inference_digest = testrun_inference_digest(&record);
	}

	if (options->trace != NULL && runner.main.array != NULL)
		status = end_trace(&runner, status, error);
	result->trace_cut = runner.main.trace.cut;
	machine_destroy(&runner.main);
	machine_destroy(&runner.reference);
	free(runner.cycles);
	return (status);
}

/*
 * The parts of an engine-test machine (design-array.md 5.8): how the
 * machine line names a part, and the state the part has when the line
 * does not. SPRINT and the I/O system, each named with its variant, are
 * modeled; not named, each is absent.
 */
typedef struct part_key {
	testprog_part_key_t	key;
	cm2_array_part_state_t	fallback;
} part_key_t;

static const part_key_t part_keys[] = {
	[CM2_ARRAY_PART_ROUTER] = { TESTPROG_PART_STATE,
	    CM2_ARRAY_PART_UNMODELED },
	[CM2_ARRAY_PART_CUBE_WIRES] = { TESTPROG_PART_STATE,
	    CM2_ARRAY_PART_UNMODELED },
	[CM2_ARRAY_PART_SPRINT] = { TESTPROG_PART_VARIANT,
	    CM2_ARRAY_PART_ABSENT },
	[CM2_ARRAY_PART_MATRIX_BOARD] = { TESTPROG_PART_STATE,
	    CM2_ARRAY_PART_MODELED },
	[CM2_ARRAY_PART_DIRECT_PATH] = { TESTPROG_PART_STATE,
	    CM2_ARRAY_PART_UNMODELED },
	[CM2_ARRAY_PART_IO] = { TESTPROG_PART_VARIANT,
	    CM2_ARRAY_PART_ABSENT },
};

_Static_assert(CM2_NITEMS(part_keys) == CM2_ARRAY_PART_COUNT,
    "every part has a row");

static cm2_status_t
install_board(run_machine_t *machine, const cm2_testprog_t *program CM2_UNUSED,
    cm2_array_params_t *params, cm2_error_t *error CM2_UNUSED)
{
	array_board_install(params, &machine->board);
	return (CM2_OK);
}

/* The board model lives in the machine and allocates nothing. */
static void
release_board(run_machine_t *machine CM2_UNUSED)
{
}

/* The matrix board's model keeps no state but its configuration. */
static bool
board_at_power_up(const cm2_array_params_t *params CM2_UNUSED)
{
	return (true);
}

static cm2_status_t
install_net(run_machine_t *machine, const cm2_testprog_t *program CM2_UNUSED,
    cm2_array_params_t *params, cm2_error_t *error)
{
	return (net_install(params, &machine->net, error));
}

/* net_release() takes net parts never installed, or half installed. */
static void
release_net(run_machine_t *machine)
{
	net_release(&machine->net);
}

/*
 * SPRINT of the machine line's version and FPUs, built for the machine
 * params describe, which the parser has found this build models, and
 * created with the program's init sprint lines applied, before it is in
 * the array (design-sprint-fpu.md 7.5). Lines the part refuses
 * (CM2_ERR_INVALID) leave a part created at power-up, with the refusal
 * kept for machine_create() to report; any other failure, the budget or
 * memory for the lines' saved form among them, fails the run. The
 * configuration comes from sprint_config_of(), which refuses what
 * sprint_create() would, so CM2_ERR_INVALID here is the lines' refusal.
 */
static cm2_status_t
install_sprint(run_machine_t *machine, const cm2_testprog_t *program,
    cm2_array_params_t *params, cm2_error_t *error)
{
	const sprint_init_t init = {
		.assignments = program->sprint_assignments,
		.count = program->sprint_init_count,
	};
	sprint_config_t config;
	cm2_error_t init_error;
	cm2_status_t status;

	status = sprint_config_of(params, program->sprint, program->fpu,
	    &config, error);
	if (status != CM2_OK)
		return (status);
	if (init.count != 0) {
		status = sprint_create_initialized(&config, &machine->budget,
		    &init, &machine->sprint, &init_error);
		if (status == CM2_OK) {
			sprint_install(machine->sprint, params);
			return (CM2_OK);
		}
		if (status != CM2_ERR_INVALID) {
			if (error != NULL)
				*error = init_error;
			return (status);
		}
		machine->sprint_init_refused = true;
		machine->sprint_init_refusal = init_error;
	}
	status = sprint_create(&config, &machine->budget, &machine->sprint,
	    error);
	if (status != CM2_OK)
		return (status);
	sprint_install(machine->sprint, params);
	return (CM2_OK);
}

/* sprint_destroy() takes NULL, a part never created. */
static void
release_sprint(run_machine_t *machine)
{
	sprint_destroy(machine->sprint);
	machine->sprint = NULL;
}

/*
 * The I/O system with the machine line's board or none, for the machine
 * params describe, which the parser has found has the board's backplane.
 */
static cm2_status_t
install_io(run_machine_t *machine, const cm2_testprog_t *program,
    cm2_array_params_t *params, cm2_error_t *error)
{
	io_part_params_t io_params;
	cm2_status_t status;

	bzero(&io_params, sizeof(io_params));
	io_params.io = program->io;
	io_params.sections = params->sections;
	io_params.section_chips = params->processors / 16 / params->sections;
	io_params.budget = &machine->budget;
	status = io_part_create(&io_params, &machine->io, error);
	if (status != CM2_OK)
		return (status);
	io_part_install(machine->io, params);
	return (CM2_OK);
}

/* io_part_free() takes NULL, a part never created. */
static void
release_io(run_machine_t *machine)
{
	io_part_free(machine->io);
	machine->io = NULL;
}

static bool
io_at_power_up(const cm2_array_params_t *params)
{
	return (io_part_at_power_up(params->part_self[CM2_ARRAY_PART_IO]));
}

/*
 * Every model the runner has. A part no row names cannot be modeled on an
 * engine-test machine; a row's parts are modeled together or not at all.
 */
static const part_model_t part_models[] = {
	{ "matrix-board", PART_BIT(CM2_ARRAY_PART_MATRIX_BOARD),
	    install_board, release_board, array_board_installed,
	    board_at_power_up },
	{ "router and cube-wires", PART_BIT(CM2_ARRAY_PART_ROUTER) |
	    PART_BIT(CM2_ARRAY_PART_CUBE_WIRES), install_net, release_net,
	    net_installed, net_at_power_up },
	{ "sprint", PART_BIT(CM2_ARRAY_PART_SPRINT), install_sprint,
	    release_sprint, sprint_installed, sprint_at_power_up },
	{ "io", PART_BIT(CM2_ARRAY_PART_IO), install_io, release_io,
	    io_part_installed, io_at_power_up },
};

/* The model that makes part, or NULL when the runner has none. */
static const part_model_t *
part_model(cm2_array_part_t part)
{
	for (size_t m = 0; m < CM2_NITEMS(part_models); m++) {
		if ((part_models[m].parts & PART_BIT(part)) != 0)
			return (&part_models[m]);
	}
	return (NULL);
}

/* Whether states model any of model's parts. */
static bool
model_wanted(const part_model_t *model,
    const cm2_array_part_state_t states[CM2_ARRAY_PART_COUNT])
{
	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		if ((model->parts & PART_BIT(p)) != 0 &&
		    states[p] == CM2_ARRAY_PART_MODELED)
			return (true);
	}
	return (false);
}

testprog_part_key_t
testprog_part_key(cm2_array_part_t part)
{
	return (part_keys[part].key);
}

cm2_array_part_state_t
testprog_part_fallback(cm2_array_part_t part)
{
	return (part_keys[part].fallback);
}

cm2_status_t
testprog_check_part_states(
    const cm2_array_part_state_t states[CM2_ARRAY_PART_COUNT],
    cm2_error_t *error)
{
	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		cm2_array_part_t part = (cm2_array_part_t)p;
		const char *name = cm2_array_part_name(part);
		cm2_error_t array_error;

		if (array_check_part_state(part, states[p], &array_error) !=
		    CM2_OK)
			return (cm2_error_set(error, CM2_ERR_INVALID, "%s",
			    array_error.message));
		if (part_keys[p].key == TESTPROG_PART_UNKEYED &&
		    states[p] != part_keys[p].fallback)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "part %s: a machine line names no state for it, "
			    "and an engine-test machine has it %s", name,
			    syntax_name(&syntax_part_states,
			    (uint32_t)part_keys[p].fallback)));
		if (part_keys[p].key == TESTPROG_PART_VARIANT &&
		    states[p] != part_keys[p].fallback &&
		    states[p] != CM2_ARRAY_PART_MODELED)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "part %s: a machine line names it with its "
			    "variant, which makes it modeled, or leaves it "
			    "%s", name, syntax_name(&syntax_part_states,
			    (uint32_t)part_keys[p].fallback)));
		if (states[p] == CM2_ARRAY_PART_MODELED &&
		    part_model(part) == NULL)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "part %s: the test runner has no model of it",
			    name));
	}
	for (size_t m = 0; m < CM2_NITEMS(part_models); m++) {
		const part_model_t *model = &part_models[m];

		if (!model_wanted(model, states))
			continue;
		for (int q = 0; q < CM2_ARRAY_PART_COUNT; q++) {
			if ((model->parts & PART_BIT(q)) != 0 &&
			    states[q] != CM2_ARRAY_PART_MODELED)
				return (cm2_error_set(error, CM2_ERR_INVALID,
				    "part %s: %s are modeled together, by one "
				    "model", cm2_array_part_name(
				    (cm2_array_part_t)q), model->name));
		}
	}
	return (CM2_OK);
}

/*
 * The checks of testprog_check_parts(), except the power-up check for a
 * model whose parts are all in past_power_up (bit p: part p): the
 * runner's own machine holds a SPRINT its init sprint lines changed.
 */
static cm2_status_t
check_parts(const cm2_array_params_t *params, uint32_t past_power_up,
    cm2_error_t *error)
{
	cm2_error_t states_error;

	if (testprog_check_part_states(params->part_state, &states_error) !=
	    CM2_OK)
		return (cm2_error_set(error, CM2_ERR_UNSUPPORTED, "%s",
		    states_error.message));
	for (size_t m = 0; m < CM2_NITEMS(part_models); m++) {
		const part_model_t *model = &part_models[m];

		if (!model_wanted(model, params->part_state))
			continue;
		if (!model->installed(params))
			return (cm2_error_set(error, CM2_ERR_UNSUPPORTED,
			    "%s: modeled by another model than the test "
			    "runner's", model->name));
		if ((model->parts & ~past_power_up) != 0 &&
		    !model->at_power_up(params))
			return (cm2_error_set(error, CM2_ERR_UNSUPPORTED,
			    "%s: off the power-up state, the only state a "
			    "machine line starts a part in", model->name));
	}
	return (CM2_OK);
}

cm2_status_t
testprog_check_parts(const cm2_array_params_t *params, cm2_error_t *error)
{
	return (check_parts(params, 0, error));
}

/*
 * The I/O system's key with its board, when the part is modeled: the
 * configuration's own getter turns the board into the value.
 */
static void
write_io_key(FILE *stream, const cm2_array_params_t *params)
{
	const cm2_config_key_spec_t *io_key =
	    cm2_config_key_spec(CM2_CONFIG_KEY_IO);
	const cm2_config_value_t *value;
	cm2_config_t encoded;

	if (!io_part_installed(params))
		return;
	bzero(&encoded, sizeof(encoded));
	encoded.io = *(const cm2_io_config_t *)
	    params->part_config[CM2_ARRAY_PART_IO];
	value = cm2_config_value_by_number(io_key,
	    cm2_config_get(&encoded, CM2_CONFIG_KEY_IO));
	(void)fprintf(stream, " %s %s",
	    cm2_array_part_name(CM2_ARRAY_PART_IO),
	    value != NULL ? value->name : "unknown");
}

void
testprog_write_part_keys(FILE *stream, const cm2_array_params_t *params)
{
	const cm2_config_key_spec_t *version_key =
	    cm2_config_key_spec(CM2_CONFIG_KEY_SPRINT);
	const cm2_config_key_spec_t *fpu_key =
	    cm2_config_key_spec(CM2_CONFIG_KEY_FPU);
	const cm2_config_value_t *version, *fpu;
	const sprint_config_t *sprint;

	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		cm2_array_part_t part = (cm2_array_part_t)p;
		const char *state = syntax_name(&syntax_part_states,
		    (uint32_t)params->part_state[p]);

		if (part_keys[p].key == TESTPROG_PART_STATE)
			(void)fprintf(stream, " %s %s",
			    cm2_array_part_name(part), state != NULL ? state :
			    "unknown");
	}
	write_io_key(stream, params);
	if (!sprint_installed(params))
		return;
	sprint = params->part_config[CM2_ARRAY_PART_SPRINT];
	version = cm2_config_value_by_number(version_key,
	    (uint32_t)sprint->version);
	fpu = cm2_config_value_by_number(fpu_key, (uint32_t)sprint->fpu);
	(void)fprintf(stream, " %s %s %s %s",
	    cm2_array_part_name(CM2_ARRAY_PART_SPRINT),
	    version != NULL ? version->name : "unknown", fpu_key->name,
	    fpu != NULL ? fpu->name : "unknown");
}

/*
 * Give params the parts the program's machine line asks for, which the
 * parser has checked:
 * each part in its state, and each wanted model installed by its own
 * installer, which makes its parts modeled. Then check that params hold
 * exactly those parts, each at power-up but a SPRINT the program's init
 * sprint lines changed; a difference is the runner's own error. On
 * failure, what the installers allocated stays in *machine, and
 * machine_destroy() releases it.
 */
static cm2_status_t
install_parts(run_machine_t *machine, const cm2_testprog_t *program,
    cm2_array_params_t *params, cm2_error_t *error)
{
	const cm2_array_part_state_t *states = program->parts;
	uint32_t past_power_up = 0;
	cm2_error_t parts_error;
	cm2_status_t status;

	/*
	 * A modeled part starts unmodeled: only its installer makes it
	 * modeled, together with its hooks, and an installer may validate
	 * params first (net_install() does), which refuses a modeled part
	 * without hooks.
	 */
	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++)
		params->part_state[p] = states[p] == CM2_ARRAY_PART_MODELED ?
		    CM2_ARRAY_PART_UNMODELED : states[p];
	for (size_t m = 0; m < CM2_NITEMS(part_models); m++) {
		if (!model_wanted(&part_models[m], states))
			continue;
		status = part_models[m].install(machine, program, params,
		    error);
		if (status != CM2_OK)
			return (status);
	}
	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		if (params->part_state[p] != states[p])
			return (cm2_error_set(error, CM2_ERR_INTERNAL,
			    "part %s: installed in state %d, not the %d asked "
			    "for", cm2_array_part_name((cm2_array_part_t)p),
			    (int)params->part_state[p], (int)states[p]));
	}
	/* Applied init sprint lines are the one way a part leaves power-up. */
	if (program->sprint_init_count != 0 && !machine->sprint_init_refused)
		past_power_up = PART_BIT(CM2_ARRAY_PART_SPRINT);
	if (check_parts(params, past_power_up, &parts_error) != CM2_OK)
		return (cm2_error_set(error, CM2_ERR_INTERNAL, "%s",
		    parts_error.message));
	return (CM2_OK);
}

/*
 * The engine-test machine of the program's machine line, with each part
 * in the state the line gives it (part_keys[]) and each modeled part made
 * by its model in part_models[] (install_parts()), SPRINT created with
 * the program's init sprint lines applied (install_sprint()).
 */
static cm2_status_t
machine_create(runner_t *runner, run_machine_t *machine,
    cm2_fastpath_set_t fastpaths, cm2_error_t *error)
{
	const cm2_testprog_t *program = runner->program;
	const cm2_testprog_options_t *options = runner->options;
	cm2_budget_limits_t limits;
	cm2_array_params_t params;
	cm2_status_t status;
	uint32_t chips = program->processors / 16;

	bzero(&limits, sizeof(limits));
	limits.limit[CM2_RESOURCE_HOST_MEMORY] = options->budget_bytes != 0 ?
	    options->budget_bytes : CM2_BUDGET_UNLIMITED;
	cm2_budget_init(&machine->budget, &limits);
	machine->chip_kinds = calloc(chips, sizeof(cm2_chip_kind_t));
	if (machine->chip_kinds == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "out of memory for the machine"));
	for (uint32_t chip = 0; chip < chips; chip++)
		machine->chip_kinds[chip] = program->chip;

	bzero(&params, sizeof(params));
	params.processors = program->processors;
	params.memory_bits = program->memory_bits;
	params.sections = program->sections;
	params.first_chip = program->first_chip;
	params.chip_kinds = machine->chip_kinds;
	params.fastpaths = fastpaths;
	params.shards = options->shards;
	params.strict = program->strict || options->strict;
	params.budget = &machine->budget;
	status = install_parts(machine, program, &params, error);
	if (status != CM2_OK)
		return (status);
	status = cm2_array_create(&params, &machine->array, error);
	if (status != CM2_OK)
		return (status);
	/* The same refusal on both machines, reported once. */
	if (machine->sprint_init_refused && machine == &runner->main)
		report(runner, program->sprint_init_line, "init sprint "
		    "refused: %s", machine->sprint_init_refusal.message);
	return (CM2_OK);
}

/*
 * Attach the text trace the options ask for to the main machine. The
 * runner builds only machines a trace's machine line describes, with
 * every part at its power-up state, but for the state init sprint lines
 * may give SPRINT, which no machine line starts the part in: that is the
 * run's one CM2_ERR_UNSUPPORTED, and the sink refusing the machine for
 * any other reason is the runner's own error.
 */
static cm2_status_t
attach_trace(runner_t *runner, cm2_error_t *error)
{
	const cm2_testprog_options_t *options = runner->options;
	const cm2_array_params_t *params =
	    cm2_array_parameters(runner->main.array);
	cm2_array_trace_sink_t sink;
	cm2_error_t attach_error;
	cm2_status_t status;

	if (runner->program->sprint_init_count != 0 &&
	    !sprint_at_power_up(params))
		return (cm2_error_set(error, CM2_ERR_UNSUPPORTED,
		    "a text trace starts SPRINT at its power-up state, and "
		    "the init sprint lines leave it off that state"));
	cm2_array_text_trace(&runner->main.trace, options->trace,
	    options->trace_sense, options->trace_max_bytes, &sink);
	status = cm2_array_trace_attach(runner->main.array, &sink,
	    &attach_error);
	if (status == CM2_ERR_UNSUPPORTED)
		return (cm2_error_set(error, CM2_ERR_INTERNAL, "the text trace "
		    "refuses the runner's machine: %s", attach_error.message));
	if (status != CM2_OK && error != NULL)
		*error = attach_error;
	return (status);
}

/*
 * Detach the text trace, which executes anything still queued through it
 * first; after the run's final observe nothing is. The detach's status
 * becomes the run's only when the run's was CM2_OK, so an earlier failure
 * keeps its own status and message.
 */
static cm2_status_t
end_trace(runner_t *runner, cm2_status_t run_status, cm2_error_t *error)
{
	if (run_status != CM2_OK) {
		(void)cm2_array_trace_detach(runner->main.array, NULL);
		return (run_status);
	}
	return (cm2_array_trace_detach(runner->main.array, error));
}

static void
machine_destroy(run_machine_t *machine)
{
	cm2_array_destroy(machine->array);
	machine->array = NULL;
	for (size_t m = 0; m < CM2_NITEMS(part_models); m++)
		part_models[m].release(machine);
	free(machine->chip_kinds);
	machine->chip_kinds = NULL;
}

/*
 * Issue a bundle statement on every machine, its bundles cut to what is
 * left of max_bundles, and keep the cycles it issued on the main machine.
 * A stop is no failure of the call: the array discards what follows, and
 * the stop is checked by an expect stop or at the end.
 */
static cm2_status_t
run_bundle(runner_t *runner, size_t index, cm2_error_t *error)
{
	const testprog_statement_t *statement =
	    &runner->program->statements[index];
	const cm2_bundle_t *records = testprog_statement_records(
	    runner->program, statement);
	const cm2_testprog_options_t *options = runner->options;
	statement_cycles_t *cycles = &runner->cycles[index];
	run_machine_t *machines[2] = { &runner->main, &runner->reference };
	int machine_count = options->differential ? 2 : 1;
	uint32_t period = statement->u.bundle.period;
	uint64_t bundles = (uint64_t)statement->u.bundle.count * period;
	cm2_status_t status = CM2_OK;

	if (options->max_bundles != 0 &&
	    bundles > options->max_bundles - runner->issued)
		bundles = options->max_bundles - runner->issued;

	/*
	 * A stop has been observed only once it happened, and then the next
	 * cycle to issue is the stop's own: a statement issued after it gets
	 * no cycles, so it cannot claim the stop.
	 */
	cycles->first = runner->main.array->next_issue;
	cycles->end = cycles->first;
	if (bundles == 0 ||
	    cm2_array_run_state(runner->main.array) != CM2_ARRAY_RUNNING)
		return (CM2_OK);
	cycles->end = cycles->first + bundles;
	runner->issued += bundles;

	for (int m = 0; m < machine_count && status == CM2_OK; m++)
		status = issue_periods(machines[m]->array, records, period,
		    bundles, error);
	if (status == CM2_OK && options->differential)
		compare_machines(runner, statement->line, statement, false);
	return (status);
}

/*
 * Issue the first `bundles` bundles of copies of a period: whole copies
 * through one repeat, then the bundles of a copy max_bundles cut short
 * one by one. A statement that issues one bundle once goes through
 * cm2_array_issue(), the path a microword's bundle takes, so programs of
 * single bundles exercise that path rather than repeat's.
 */
static cm2_status_t
issue_periods(cm2_array_t *array, const cm2_bundle_t *records,
    uint32_t period, uint64_t bundles, cm2_error_t *error)
{
	uint64_t whole_copies = bundles / period;
	uint64_t cut_short = bundles % period;
	cm2_array_issued_t issued;
	cm2_status_t status = CM2_OK;

	if (whole_copies == 1 && period == 1)
		status = cm2_array_issue(array, &records[0], &issued, error);
	else if (whole_copies != 0)
		status = cm2_array_repeat(array, records, period, whole_copies,
		    &issued, error);
	for (uint64_t b = 0; b < cut_short && status == CM2_OK; b++)
		status = cm2_array_issue(array, &records[b], &issued, error);
	return (status);
}

/*
 * Restore every element of an init line; a refusal is a failure. A stopped
 * array takes no restores, and its stop is reported on its own.
 */
static void
run_init(runner_t *runner, run_machine_t *machine,
    const testprog_statement_t *statement, bool reported)
{
	const testprog_assignment_t *assignments =
	    &runner->program->assignments[statement->u.assignments.first];
	cm2_array_view_t view;
	cm2_error_t error;

	if (cm2_array_observe(machine->array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK ||
	    cm2_array_run_state(machine->array) != CM2_ARRAY_RUNNING)
		return;
	for (size_t i = 0; i < statement->u.assignments.count; i++) {
		if (cm2_array_restore(machine->array, &assignments[i].item,
		    assignments[i].value, &error) != CM2_OK && reported)
			report(runner, statement->line, "init refused: %s",
			    error.message);
	}
}

/*
 * An inference record entry. Unlike the state, the record takes entries
 * on a stopped machine, which is how a trace replays an entry its run
 * recorded after the stop.
 */
static void
run_init_inference(runner_t *runner, run_machine_t *machine,
    const testprog_statement_t *statement, bool reported)
{
	cm2_array_view_t view;
	cm2_error_t error;

	if (cm2_array_observe(machine->array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK)
		return;
	if (cm2_array_restore_inference(machine->array,
	    statement->u.restored.inference, statement->u.restored.cycle,
	    &error) != CM2_OK && reported)
		report(runner, statement->line, "init refused: %s",
		    error.message);
}

/*
 * init written all: every written bit of every section set, one restore
 * each, memory's once per row. The written items are those of the item
 * table, so a written bit added there is covered here without an edit.
 */
static void
run_init_written_all(runner_t *runner, run_machine_t *machine,
    const testprog_statement_t *statement, bool reported)
{
	const cm2_testprog_t *program = runner->program;
	cm2_array_view_t view;
	cm2_error_t error;

	if (cm2_array_observe(machine->array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK ||
	    cm2_array_run_state(machine->array) != CM2_ARRAY_RUNNING)
		return;
	for (uint32_t s = 0; s < program->sections; s++) {
		for (int w = 0; w < CM2_ARRAY_WRITTEN_COUNT; w++) {
			uint32_t rows = w == CM2_ARRAY_WRITTEN_MEMORY ?
			    program->memory_bits : 1;

			for (uint32_t row = 0; row < rows; row++) {
				cm2_array_item_t item;

				bzero(&item, sizeof(item));
				item.kind = CM2_ARRAY_ITEM_WRITTEN;
				item.field = (uint32_t)w;
				item.section = s;
				item.row = row;
				if (cm2_array_restore(machine->array, &item, 1,
				    &error) == CM2_OK || !reported)
					continue;
				report(runner, statement->line, "init "
				    "refused: %s", error.message);
				return;
			}
		}
	}
}

/* One expectation, on the main machine drained to the current cycle. */
static cm2_status_t
run_expect(runner_t *runner, const testprog_statement_t *statement,
    cm2_error_t *error)
{
	cm2_array_view_t view;
	cm2_status_t status;

	status = cm2_array_observe(runner->main.array, CM2_ARRAY_NOW, &view,
	    error);
	if (status != CM2_OK)
		return (status);

	switch (statement->kind) {
	case TESTPROG_EXPECT_ITEM:
		return (expect_items(runner, statement, &view, error));
	case TESTPROG_EXPECT_SPRINT:
		return (expect_sprint(runner, statement, &view, error));
	case TESTPROG_EXPECT_RUG:
		expect_rug(runner, statement);
		break;
	case TESTPROG_EXPECT_SENSE:
		return (expect_sense(runner, statement, error));
	case TESTPROG_EXPECT_STOP:
		expect_stop(runner, statement, &view);
		break;
	case TESTPROG_EXPECT_INFERENCE:
		expect_inference(runner, statement);
		break;
	case TESTPROG_EXPECT_INFERENCE_SET:
		expect_inference_set(runner, statement);
		break;
	case TESTPROG_BUNDLE:
	case TESTPROG_INIT:
	case TESTPROG_INIT_INFERENCE:
	case TESTPROG_INIT_WRITTEN_ALL:
		break;
	}
	return (CM2_OK);
}

/* Each element of the line through the view, under its mask. */
static cm2_status_t
expect_items(runner_t *runner, const testprog_statement_t *statement,
    const cm2_array_view_t *view, cm2_error_t *error)
{
	const testprog_assignment_t *assignments =
	    &runner->program->assignments[statement->u.assignments.first];
	char description[96];
	cm2_status_t status;
	uint64_t observed;

	for (size_t i = 0; i < statement->u.assignments.count; i++) {
		const testprog_assignment_t *expected = &assignments[i];

		runner->result->expectations++;
		/* Expectations may name the lights' observation-only items. */
		status = cm2_array_read_observation(view, &expected->item,
		    &observed, error);
		if (status != CM2_OK)
			return (status);
		if ((observed & expected->mask) ==
		    (expected->value & expected->mask))
			continue;
		describe_item(&expected->item, description,
		    sizeof(description));
		report(runner, statement->line, "expect %s: expected 0x%"
		    PRIx64 ", observed 0x%" PRIx64, description,
		    expected->value & expected->mask,
		    observed & expected->mask);
	}
	return (CM2_OK);
}

/*
 * An element of SPRINT's state, read as the saved form holds it. The
 * parser has checked the path and its indices against the machine, so a
 * read that fails is the run's failure, not the program's.
 */
static cm2_status_t
expect_sprint(runner_t *runner, const testprog_statement_t *statement,
    const cm2_array_view_t *view, cm2_error_t *error)
{
	const sprint_assignment_t *expected =
	    &runner->program->sprint_assignments[statement->u.sprint];
	char description[CM2_ERROR_MESSAGE_MAX];
	cm2_status_t status;
	uint64_t observed;

	runner->result->expectations++;
	status = sprint_read(view, expected->path, expected->indices,
	    &observed, error);
	if (status != CM2_OK)
		return (status);
	if (observed != expected->value) {
		describe_sprint(runner->program, expected, description,
		    sizeof(description));
		report(runner, statement->line, "expect %s: expected 0x%"
		    PRIx64 ", observed 0x%" PRIx64, description,
		    expected->value, observed);
	}
	return (CM2_OK);
}

/*
 * What a RUG read of the register would return from the committed state,
 * with the chip selected as its CS latch says.
 */
static void
expect_rug(runner_t *runner, const testprog_statement_t *statement)
{
	cm2_array_t *array = runner->main.array;
	cm2_array_item_t cs_latch = {
		.kind = CM2_ARRAY_ITEM_CHIP,
		.field = CM2_ARRAY_CHIP_CS_LATCH,
		.chip = statement->u.rug.chip,
	};
	bool selected = array_read_item(array, &cs_latch) != 0;
	uint16_t value;

	runner->result->expectations++;
	if (!array->engine_ops->rug_value(array->engine,
	    statement->u.rug.chip, statement->u.rug.reg, selected, &value)) {
		report(runner, statement->line, "expect rug: no RUG read "
		    "returns register %u", statement->u.rug.reg);
		return;
	}
	if (value != statement->u.rug.value)
		report(runner, statement->line, "expect rug chip=%u reg=%u: "
		    "expected 0x%04x, observed 0x%04x", statement->u.rug.chip,
		    statement->u.rug.reg, statement->u.rug.value, value);
}

/* The sense outputs the line names, each sampled as a microword does. */
static cm2_status_t
expect_sense(runner_t *runner, const testprog_statement_t *statement,
    cm2_error_t *error)
{
	cm2_status_t status;
	uint16_t sample;

	for (int o = 0; o < TESTPROG_SENSE_OUTPUTS; o++) {
		if (!statement->u.sense.given[o])
			continue;
		runner->result->expectations++;
		status = sample_output(runner, statement,
		    (cm2_array_output_t)o, &sample, error);
		if (status != CM2_OK)
			return (status);
		if (sample != statement->u.sense.value[o])
			report(runner, statement->line, "expect sense "
			    "section=%u %s: expected 0x%x, observed 0x%x",
			    statement->u.sense.section, syntax_output_names[o],
			    statement->u.sense.value[o], sample);
	}
	return (CM2_OK);
}

/*
 * The array stopped with the reason, in a bundle of the last bundle
 * statement or at a sample taken after it, and not earlier; for a
 * strict-inference stop whose expectation names an inference, the stop
 * names that inference.
 */
static void
expect_stop(runner_t *runner, const testprog_statement_t *statement,
    const cm2_array_view_t *view)
{
	const char *expected =
	    array_stop_reasons[statement->u.stop.reason].name;
	cm2_inference_t expected_inference = statement->u.stop.inference;
	size_t last_bundle = last_bundle_before(runner, runner->current);
	bool sample_after_bundles;
	cm2_array_stop_info_t stop;
	size_t source;

	runner->result->expectations++;
	runner->stop_expected = true;
	if (cm2_array_run_state(runner->main.array) != CM2_ARRAY_STOPPED ||
	    cm2_array_read_stop(view, &stop, NULL) != CM2_OK) {
		report(runner, statement->line, "expect stop %s: the array has "
		    "not stopped", expected);
		return;
	}
	if (strcmp(stop.reason, expected) != 0) {
		report(runner, statement->line, "expect stop %s: observed %s "
		    "at cycle %" PRIu64 " (action %s)", expected, stop.reason,
		    stop.cycle, stop.action != NULL ? stop.action : "none");
		return;
	}
	if (expected_inference != CM2_INFERENCE_NONE &&
	    stop.inference != expected_inference) {
		report(runner, statement->line, "expect stop %s inference %s: "
		    "the stop at cycle %" PRIu64 " names %s", expected,
		    cm2_inference_info(expected_inference)->name, stop.cycle,
		    stop.inference > CM2_INFERENCE_NONE &&
		    stop.inference < CM2_INFERENCE_COUNT ?
		    cm2_inference_info(stop.inference)->name : "none");
		return;
	}
	source = stop_statement(runner, &stop);
	sample_after_bundles = source != NO_STATEMENT &&
	    source == runner->sample_stop &&
	    (last_bundle == NO_STATEMENT || source > last_bundle);
	if (source == last_bundle || sample_after_bundles)
		return;
	report(runner, statement->line, "expect stop %s: the array stopped "
	    "at cycle %" PRIu64 " in line %u, before the last bundle "
	    "statement", expected, stop.cycle, source == NO_STATEMENT ? 0 :
	    runner->program->statements[source].line);
}

static void
expect_inference(runner_t *runner, const testprog_statement_t *statement)
{
	cm2_inference_record_t record;

	runner->result->expectations++;
	cm2_array_inferences(runner->main.array, &record);
	if (!cm2_inference_exercised(&record, statement->u.inference, NULL))
		report(runner, statement->line, "expect inference %s: not "
		    "recorded",
		    cm2_inference_info(statement->u.inference)->name);
}

/*
 * The record holds exactly the expected set: the first inference recorded
 * but not expected, or expected but not recorded, is reported.
 */
static void
expect_inference_set(runner_t *runner, const testprog_statement_t *statement)
{
	const testprog_inference_set_t *expected =
	    &statement->u.inference_set;
	cm2_inference_record_t record;
	uint64_t cycle;

	runner->result->expectations++;
	cm2_array_inferences(runner->main.array, &record);
	for (int i = CM2_INFERENCE_NONE + 1; i < CM2_INFERENCE_COUNT; i++) {
		const char *name = cm2_inference_info((cm2_inference_t)i)->name;
		bool wanted = expected->member[i];
		bool held = cm2_inference_exercised(&record,
		    (cm2_inference_t)i, &cycle);

		if (held && !wanted) {
			report(runner, statement->line, "expect inferences: %s "
			    "recorded at cycle %" PRIu64 ", not expected",
			    name, cycle);
			return;
		}
		if (wanted && !held) {
			report(runner, statement->line, "expect inferences: %s "
			    "expected, not recorded", name);
			return;
		}
	}
}

/*
 * Sample one sense output of the statement's section. A sample that stops
 * the array in strict mode makes the statement the stop's cause. In a
 * differential run the reference machine takes the same sample, so both
 * record the same inferences, and a different value is a divergence.
 */
static cm2_status_t
sample_output(runner_t *runner, const testprog_statement_t *statement,
    cm2_array_output_t output, uint16_t *sample, cm2_error_t *error)
{
	uint32_t section = statement->u.sense.section;
	cm2_array_view_t view;
	cm2_status_t status;
	uint16_t reference_sample;
	bool was_running;

	status = cm2_array_observe(runner->main.array, CM2_ARRAY_NOW, &view,
	    error);
	if (status != CM2_OK)
		return (status);
	was_running = cm2_array_run_state(runner->main.array) ==
	    CM2_ARRAY_RUNNING;
	status = cm2_array_sample(runner->main.array, &view, output, section,
	    sample, error);
	if (status != CM2_OK)
		return (status);
	if (was_running &&
	    cm2_array_run_state(runner->main.array) == CM2_ARRAY_STOPPED)
		runner->sample_stop = runner->current;
	if (!runner->options->differential)
		return (CM2_OK);

	status = cm2_array_observe(runner->reference.array, CM2_ARRAY_NOW,
	    &view, error);
	if (status == CM2_OK)
		status = cm2_array_sample(runner->reference.array, &view,
		    output, section, &reference_sample, error);
	if (status == CM2_OK && reference_sample != *sample &&
	    !runner->diverged) {
		report(runner, statement->line, "differential: sense output "
		    "%d of section %u is 0x%x with the fast paths and 0x%x "
		    "without", (int)output, section, *sample,
		    reference_sample);
		runner->diverged = true;
	}
	return (status);
}

/*
 * A stop no expect stop named, at the line of the statement that caused
 * it: its reason, cycle and description, and the chip, action, part and
 * inference where the stop has them.
 */
static void
report_stop(runner_t *runner, const cm2_array_stop_info_t *stop)
{
	size_t source = stop_statement(runner, stop);
	char chip[24];

	if (stop->chip == CM2_ARRAY_NO_CHIP)
		(void)snprintf(chip, sizeof(chip), "no chip");
	else
		(void)snprintf(chip, sizeof(chip), "chip %" PRIu32,
		    stop->chip);
	report(runner, source == NO_STATEMENT ? 0 :
	    runner->program->statements[source].line, "unexpected stop %s "
	    "at cycle %" PRIu64 " (%s; %s, action %s%s%s%s%s%s%s)",
	    stop->reason, stop->cycle, stop->description, chip,
	    stop->action != NULL ? stop->action : "none",
	    stop->detail != NULL ? ", beside " : "",
	    stop->detail != NULL ? stop->detail : "",
	    stop->part != NULL ? ", part " : "",
	    stop->part != NULL ? stop->part : "",
	    stop->inference != CM2_INFERENCE_NONE ? ", inference " : "",
	    stop->inference != CM2_INFERENCE_NONE ?
	    cm2_inference_info(stop->inference)->name : "");
}

/*
 * The statement that caused a stop: the expect sense whose sample stopped
 * the array, or else the latest bundle statement whose cycles hold the
 * stop's cycle. A statement issued after the stop has no cycles, and one
 * whose queued bundles the stop discarded holds only later cycles, so the
 * latest match is the cause even where an init of the cycle count made
 * two statements' cycles overlap.
 */
static size_t
stop_statement(const runner_t *runner, const cm2_array_stop_info_t *stop)
{
	if (runner->sample_stop != NO_STATEMENT)
		return (runner->sample_stop);
	for (size_t i = runner->program->statement_count; i-- > 0;) {
		const statement_cycles_t *cycles = &runner->cycles[i];

		if (runner->program->statements[i].kind == TESTPROG_BUNDLE &&
		    cycles->first <= stop->cycle && stop->cycle < cycles->end)
			return (i);
	}
	return (NO_STATEMENT);
}

/* The last bundle statement before a statement, or NO_STATEMENT. */
static size_t
last_bundle_before(const runner_t *runner, size_t statement)
{
	for (size_t i = statement; i-- > 0;) {
		if (runner->program->statements[i].kind == TESTPROG_BUNDLE)
			return (i);
	}
	return (NO_STATEMENT);
}

/* Hash each exercised inference with its first cycle. */
uint64_t
testrun_inference_digest(const cm2_inference_record_t *record)
{
	uint64_t digest = CM2_DIGEST_BASIS;
	uint64_t cycle;

	for (int i = CM2_INFERENCE_NONE + 1; i < CM2_INFERENCE_COUNT; i++) {
		if (!cm2_inference_exercised(record, (cm2_inference_t)i,
		    &cycle))
			continue;
		digest = cm2_digest_word(digest, (uint64_t)i);
		digest = cm2_digest_word(digest, cycle);
	}
	return (digest);
}

/*
 * The bundles that executed: the cycles every bundle statement issued, up
 * to the stop. A bundle stop ends its statement at the stopping bundle,
 * which executes nothing; a sample stop comes after every bundle before
 * its statement.
 */
static uint64_t
executed_bundles(const runner_t *runner)
{
	cm2_array_t *array = runner->main.array;
	cm2_array_stop_info_t stop;
	cm2_array_view_t view;
	size_t source = NO_STATEMENT;
	uint64_t bundles = 0;

	if (cm2_array_run_state(array) == CM2_ARRAY_STOPPED &&
	    cm2_array_observe(array, CM2_ARRAY_NOW, &view, NULL) == CM2_OK &&
	    cm2_array_read_stop(&view, &stop, NULL) == CM2_OK)
		source = stop_statement(runner, &stop);
	for (size_t i = 0; i < runner->program->statement_count; i++) {
		const statement_cycles_t *cycles = &runner->cycles[i];

		if (source != NO_STATEMENT && i > source)
			break;
		if (i == source && source != runner->sample_stop)
			bundles += stop.cycle - cycles->first;
		else
			bundles += cycles->end - cycles->first;
	}
	return (bundles);
}

/*
 * Compare the two machines of a differential run after a bundle statement
 * (or, with whole and no statement, at the end): the canonical state, the
 * run states and stops, and the inference records. The first divergence
 * is reported once, with the statement's bundle.
 */
static void
compare_machines(runner_t *runner, uint32_t line,
    const testprog_statement_t *statement, bool whole)
{
	char difference[CM2_ERROR_MESSAGE_MAX];
	char bundle[CM2_TESTPROG_MAX_LINE + 1];
	cm2_array_view_t view;

	if (runner->diverged ||
	    cm2_array_observe(runner->main.array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK ||
	    cm2_array_observe(runner->reference.array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK)
		return;
	if (!state_difference(runner, statement, whole, difference,
	    sizeof(difference)) &&
	    !run_difference(runner, difference, sizeof(difference)) &&
	    !inference_difference(runner, difference, sizeof(difference)))
		return;
	runner->diverged = true;
	if (statement == NULL) {
		report(runner, line, "differential: %s", difference);
		return;
	}
	render_bundle(runner, statement, bundle, sizeof(bundle));
	report(runner, line, "differential: %s, after \"%s\"", difference,
	    bundle);
}

/*
 * The canonical state without memory, then the rows the statement's
 * bundles addressed in each section; with whole, all of it.
 */
static bool
state_difference(runner_t *runner, const testprog_statement_t *statement,
    bool whole, char *text, size_t size)
{
	cm2_array_t *main_array = runner->main.array;
	compare_context_t context = { .other = runner->reference.array };
	char description[96];

	(void)array_canonical_state(main_array, compare_visit, &context,
	    whole ? 0 : ARRAY_STATE_NO_MEMORY);
	for (uint32_t b = 0; statement != NULL && !context.differs &&
	    b < statement->u.bundle.period; b++) {
		const cm2_bundle_t *records = &testprog_statement_records(
		    runner->program, statement)[b];

		ARRAY_FOREACH_CLOCKED(s, records->clocked) {
			bool aliased;
			uint32_t row;

			row = memory_row_index(runner->program->memory_bits,
			    records->section[s].fields.maddr, &aliased);
			compare_row(&context, main_array, row);
		}
	}
	if (!context.differs)
		return (array_parts_differ(main_array, runner->reference.array,
		    text, size));
	describe_item(&context.item, description, sizeof(description));
	(void)snprintf(text, size, "%s is 0x%" PRIx64 " with the fast paths "
	    "and 0x%" PRIx64 " without (cycle %" PRIu64 ")", description,
	    context.value, context.other_value, main_array->next_execute);
	return (true);
}

/* Every chip's word at one row, against the other machine's. */
static void
compare_row(compare_context_t *context, const cm2_array_t *array,
    uint32_t row)
{
	cm2_array_item_t item = { .kind = CM2_ARRAY_ITEM_MEMORY, .row = row };

	for (item.chip = 0; !context->differs && item.chip < array->chips;
	    item.chip++) {
		for (item.field = 0; !context->differs &&
		    item.field < CM2_ARRAY_MEMORY_FIELD_COUNT; item.field++)
			(void)compare_visit(context, &item,
			    array_read_item(array, &item));
	}
}

static bool
compare_visit(void *self, const cm2_array_item_t *item, uint64_t value)
{
	compare_context_t *context = self;
	uint64_t other_value;

	other_value = array_read_item(context->other, item);
	if (other_value == value)
		return (true);
	context->differs = true;
	context->item = *item;
	context->value = value;
	context->other_value = other_value;
	return (false);
}

/*
 * The run states, and for two stopped machines every field of the stop,
 * compared as records; the text describes them afterwards.
 */
static bool
run_difference(runner_t *runner, char *text, size_t size)
{
	cm2_array_stop_info_t main_stop, reference_stop;
	bool main_stopped = read_stop(runner->main.array, &main_stop);
	bool reference_stopped = read_stop(runner->reference.array,
	    &reference_stop);
	char main_run[256], reference_run[256];

	if (main_stopped == reference_stopped && (!main_stopped ||
	    testrun_stops_equal(&main_stop, &reference_stop)))
		return (false);
	describe_run(main_stopped ? &main_stop : NULL, main_run,
	    sizeof(main_run));
	describe_run(reference_stopped ? &reference_stop : NULL,
	    reference_run, sizeof(reference_run));
	(void)snprintf(text, size, "the array is %s with the fast paths and "
	    "%s without", main_run, reference_run);
	return (true);
}

/* Whether the array stopped, and if so its stop record. */
static bool
read_stop(cm2_array_t *array, cm2_array_stop_info_t *stop)
{
	cm2_array_view_t view;

	return (cm2_array_run_state(array) == CM2_ARRAY_STOPPED &&
	    cm2_array_observe(array, CM2_ARRAY_NOW, &view, NULL) == CM2_OK &&
	    cm2_array_read_stop(&view, stop, NULL) == CM2_OK);
}

/* A run state: running, or the stop with every field but the description. */
static void
describe_run(const cm2_array_stop_info_t *stop, char *text, size_t size)
{
	char chip[24];

	if (stop == NULL) {
		(void)snprintf(text, size, "running");
		return;
	}
	if (stop->chip == CM2_ARRAY_NO_CHIP)
		(void)snprintf(chip, sizeof(chip), "no chip");
	else
		(void)snprintf(chip, sizeof(chip), "chip %" PRIu32, stop->chip);
	(void)snprintf(text, size, "stopped at cycle %" PRIu64 " with %s (%s, "
	    "action %s, beside %s, part %s, inference %s)", stop->cycle,
	    stop->reason, chip, stop->action != NULL ? stop->action : "none",
	    stop->detail != NULL ? stop->detail : "none",
	    stop->part != NULL ? stop->part : "none",
	    stop->inference == CM2_INFERENCE_NONE ? "none" :
	    cm2_inference_info(stop->inference)->name);
}

bool
testrun_stops_equal(const cm2_array_stop_info_t *a,
    const cm2_array_stop_info_t *b)
{
	array_stop_fields_t a_fields = array_stop_fields(a);
	array_stop_fields_t b_fields = array_stop_fields(b);

	for (int i = 0; i < ARRAY_STOP_WORDS; i++) {
		if (a_fields.word[i] != b_fields.word[i])
			return (false);
	}
	for (int i = 0; i < ARRAY_STOP_TEXTS; i++) {
		const char *a_text = a_fields.text[i];
		const char *b_text = b_fields.text[i];

		if ((a_text == NULL) != (b_text == NULL) ||
		    (a_text != NULL && strcmp(a_text, b_text) != 0))
			return (false);
	}
	return (true);
}

/*
 * The first inference the two machines' records hold differently. The
 * caller has observed both machines, so nothing is queued.
 */
static bool
inference_difference(const runner_t *runner, char *text, size_t size)
{
	cm2_inference_record_t main_record, reference_record;

	cm2_array_inferences(runner->main.array, &main_record);
	cm2_array_inferences(runner->reference.array, &reference_record);
	for (int i = 1; i < CM2_INFERENCE_COUNT; i++) {
		cm2_inference_t inference = (cm2_inference_t)i;
		uint64_t main_cycle = 0, reference_cycle = 0;
		bool in_main = cm2_inference_exercised(&main_record, inference,
		    &main_cycle);
		bool in_reference = cm2_inference_exercised(&reference_record,
		    inference, &reference_cycle);
		char main_text[48], reference_text[48];

		if (in_main == in_reference && main_cycle == reference_cycle)
			continue;
		if (in_main)
			(void)snprintf(main_text, sizeof(main_text),
			    "recorded at cycle %" PRIu64, main_cycle);
		else
			(void)snprintf(main_text, sizeof(main_text),
			    "not recorded");
		if (in_reference)
			(void)snprintf(reference_text, sizeof(reference_text),
			    "recorded at cycle %" PRIu64, reference_cycle);
		else
			(void)snprintf(reference_text, sizeof(reference_text),
			    "not recorded");
		(void)snprintf(text, size, "inference %s is %s with the fast "
		    "paths and %s without", cm2_inference_info(inference)->name,
		    main_text, reference_text);
		return (true);
	}
	return (false);
}

/*
 * A bundle statement's first bundle as its bundle line, cut to fit text;
 * the report names the statement's line, where the rest of a period is.
 */
static void
render_bundle(const runner_t *runner, const testprog_statement_t *statement,
    char *text, size_t size)
{
	FILE *stream = fmemopen(text, size, "w");

	text[0] = '\0';
	if (stream == NULL)
		return;
	syntax_render_bundle(stream, testprog_statement_records(
	    runner->program, statement), runner->program->sections);
	(void)fclose(stream);
	text[size - 1] = '\0';
}

/*
 * A SPRINT element as a report names it, as its expect line does: the
 * path, the root element's key and the index of an array of several
 * elements. The path parsed, so its shape is known.
 */
static void
describe_sprint(const cm2_testprog_t *program,
    const sprint_assignment_t *assignment, char *text, size_t size)
{
	sprint_path_shape_t shape;
	int length;

	length = snprintf(text, size, "sprint %s", assignment->path);
	if (length < 0 || (size_t)length >= size ||
	    sprint_path_shape(assignment->path, strlen(assignment->path),
	    program->processors, program->sections, program->fpu, &shape,
	    NULL) != CM2_OK)
		return;
	length += snprintf(text + length, size - (size_t)length, " %s=%u",
	    shape.root_key, assignment->indices[0]);
	for (uint32_t a = 0; a < shape.arrays &&
	    (size_t)length < size; a++) {
		if (shape.count[a] > 1)
			length += snprintf(text + length, size - (size_t)length,
			    " " SYNTAX_SPRINT_INDEX_KEY "=%u",
			    assignment->indices[1 + a]);
	}
}

/* An element as a report names it, by the item table's names. */
static void
describe_item(const cm2_array_item_t *item, char *text, size_t size)
{
	const cm2_array_field_info_t *info =
	    cm2_array_field_info(item->kind, item->field);
	const char *kind = cm2_array_item_kind_name(item->kind);
	int length;

	length = snprintf(text, size, "%s %s", kind, info->name);
	if (length < 0 || (size_t)length >= size)
		return;
	if ((info->uses & CM2_ARRAY_USES_CHIP) != 0)
		length += snprintf(text + length, size - (size_t)length,
		    " chip=%u", item->chip);
	if ((size_t)length < size && (info->uses & CM2_ARRAY_USES_ROW) != 0)
		length += snprintf(text + length, size - (size_t)length,
		    " row=%u", item->row);
	if ((size_t)length < size &&
	    (info->uses & CM2_ARRAY_USES_SECTION) != 0)
		length += snprintf(text + length, size - (size_t)length,
		    " section=%u", item->section);
	if ((size_t)length < size && (info->uses & CM2_ARRAY_USES_ENTRY) != 0)
		(void)snprintf(text + length, size - (size_t)length,
		    " entry=%u", item->entry);
}

/*
 * Report a failure through the caller's callback, naming the cycle, the
 * engine and the fast-path set.
 */
static void
report(runner_t *runner, uint32_t line, const char *format, ...)
{
	char message[CM2_ERROR_MESSAGE_MAX * 2];
	va_list arguments;
	int length;

	runner->result->failures++;
	if (runner->options->report == NULL)
		return;
	va_start(arguments, format);
	length = vsnprintf(message, sizeof(message), format, arguments);
	va_end(arguments);
	if (length >= 0 && (size_t)length < sizeof(message))
		(void)snprintf(message + length,
		    sizeof(message) - (size_t)length,
		    " [cycle %" PRIu64 ", %s engine, fast paths %s]",
		    runner->main.array->next_execute,
		    runner->main.array->engine_ops->name,
		    runner->options->fastpath_label != NULL ?
		    runner->options->fastpath_label : "default");
	runner->options->report(runner->options->report_self, line, message);
}

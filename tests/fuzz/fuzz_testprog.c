/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Fuzz target for the test-program parser, the runner and the text trace.
 *
 * Arbitrary bytes go to cm2_testprog_parse(). A program that parses runs
 * on its machine under a small host-memory budget, differentially, in
 * strict mode on every other input, so the whole array runs on hostile
 * programs. The run stops issuing after 2^22 processor-bundles (at least
 * one bundle), which keeps every input to about the same work whatever
 * its machine. The run writes a text trace to memory, with the sense
 * outputs in it on half the inputs of each mode, which must parse and
 * replay on its own machine with no failure, the same number of bundles,
 * the same final state and the same inference record, so the trace
 * writer and the parser are checked against each other on every input.
 *
 * Besides "no crash, no sanitizer report", every input must end in a
 * well-formed outcome:
 * - the parser fails with CM2_ERR_INVALID and a printable message, or
 *   with CM2_ERR_NOMEM when the host refuses memory (make check-asan
 *   lets allocations return NULL), or succeeds;
 * - the run succeeds, or fails with a printable message and
 *   CM2_ERR_BUDGET for a machine larger than the budget, or
 *   CM2_ERR_NOMEM when the host refuses memory the budget allowed;
 * - the traced run of a program with init sprint lines may also fail
 *   with CM2_ERR_UNSUPPORTED and a printable message, before it issues
 *   anything. cm2_testprog_run() returns that status for one reason
 *   only: the lines left SPRINT off its power-up state, which no text
 *   trace starts from (design-sprint-fpu.md 7.6); any other refusal of
 *   its trace is CM2_ERR_INTERNAL. The program then runs again without a
 *   trace, and that run must meet the contract;
 * - the run's reports are printable, none reports a divergence between
 *   the machine with the default fast paths (the packed engine) and the
 *   reference machine, and the bundle count is bounded;
 * - the trace of a run that succeeded, unless cut at its bound, parses
 *   and replays as described above, unless the host refuses memory for
 *   the replay.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cm2/cdefs.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/testprog.h>

#include "array/testprog_impl.h"
#include "fuzz.h"

#define FUZZ_BUDGET_BYTES		(UINT64_C(64) << 20)
#define FUZZ_PROCESSOR_BUNDLES		(UINT64_C(1) << 22)

static void	check_replay(const char *trace, size_t trace_size,
		    const cm2_testprog_options_t *options,
		    const cm2_testprog_result_t *original);
static void	check_report(void *self, uint32_t line, const char *message);
static void	fail_input(const char *what, const char *message)
		    CM2_NORETURN;
static bool	text_is_printable(const char *text, size_t limit);

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	cm2_testprog_options_t options;
	cm2_testprog_result_t result;
	cm2_testprog_t *program;
	cm2_error_t error;
	cm2_status_t status;
	char *trace;
	size_t trace_size;
	uint64_t max_bundles;
	uint32_t line;
	bool has_init_sprint, traced;

	cm2_error_clear(&error);
	status = cm2_testprog_parse(data, size, &program, &line, &error);
	if (status != CM2_OK) {
		if ((status != CM2_ERR_INVALID && status != CM2_ERR_NOMEM) ||
		    program != NULL ||
		    !text_is_printable(error.message, sizeof(error.message)))
			abort();
		return (0);
	}

	max_bundles = FUZZ_PROCESSOR_BUNDLES / program->processors;
	memset(&options, 0, sizeof(options));
	options.fastpaths = cm2_fastpath_set_default();
	options.strict = size % 2 == 1;
	options.trace_sense = size % 4 >= 2;
	options.differential = true;
	options.budget_bytes = FUZZ_BUDGET_BYTES;
	options.max_bundles = max_bundles > 0 ? max_bundles : 1;
	options.report = check_report;
	options.trace_max_bytes = CM2_TESTPROG_MAX_BYTES;
	trace = NULL;
	trace_size = 0;
	options.trace = open_memstream(&trace, &trace_size);
	if (options.trace == NULL)
		abort();

	has_init_sprint = program->sprint_init_count > 0;
	status = cm2_testprog_run(program, &options, &result, &error);
	if (fclose(options.trace) != 0)
		abort();
	traced = true;
	if (status == CM2_ERR_UNSUPPORTED) {
		if (!has_init_sprint || result.bundles != 0 ||
		    !text_is_printable(error.message, sizeof(error.message)))
			abort();
		options.trace = NULL;
		traced = false;
		status = cm2_testprog_run(program, &options, &result, &error);
	}
	cm2_testprog_free(program);
	if (status != CM2_OK && ((status != CM2_ERR_BUDGET &&
	    status != CM2_ERR_NOMEM) ||
	    !text_is_printable(error.message, sizeof(error.message))))
		abort();
	if (result.bundles > options.max_bundles)
		abort();
	if (status == CM2_OK && traced && !result.trace_cut)
		check_replay(trace, trace_size, &options, &result);
	free(trace);
	return (0);
}

/*
 * The trace parses and, run with the original's options but no trace of
 * its own, executes the same bundles, meets every expectation it wrote
 * and ends in the same state with the same inference record. Its machine
 * line and "strict on" carry the machine and the mode. A parse or run
 * the host refuses memory for (CM2_ERR_NOMEM) proves nothing either way
 * and ends the check.
 */
static void
check_replay(const char *trace, size_t trace_size,
    const cm2_testprog_options_t *options,
    const cm2_testprog_result_t *original)
{
	cm2_testprog_options_t replay_options = *options;
	cm2_testprog_result_t replay;
	cm2_testprog_t *program;
	cm2_error_t error;
	cm2_status_t status;
	uint32_t line;

	cm2_error_clear(&error);
	status = cm2_testprog_parse(trace, trace_size, &program, &line,
	    &error);
	if (status == CM2_ERR_NOMEM)
		return;
	if (status != CM2_OK)
		fail_input("the trace does not parse", error.message);
	replay_options.trace = NULL;
	replay_options.report = NULL;
	status = cm2_testprog_run(program, &replay_options, &replay, &error);
	cm2_testprog_free(program);
	if (status == CM2_ERR_NOMEM)
		return;
	if (status != CM2_OK)
		fail_input("the trace does not run", error.message);
	if (replay.failures != 0)
		fail_input("the trace fails its own expectations", "");
	if (replay.bundles != original->bundles)
		fail_input("the trace executes another number of bundles", "");
	if (replay.state_digest != original->state_digest)
		fail_input("the trace ends in another state", "");
	if (replay.inference_digest != original->inference_digest)
		fail_input("the trace ends with another inference record", "");
}

/*
 * A report is one printable line, so no program can reach a terminal. A
 * failed expectation is the program's own business, but a differential
 * report is a divergence of the engines, which no input may cause.
 */
static void
check_report(void *self CM2_UNUSED, uint32_t line CM2_UNUSED,
    const char *message)
{
	static const char differential[] = "differential:";

	if (!text_is_printable(message, 1024))
		abort();
	if (strncmp(message, differential, sizeof(differential) - 1) == 0)
		fail_input("the engines diverge", message);
}

/* Say why the input fails, for the one who reproduces it, and abort. */
static void
fail_input(const char *what, const char *message)
{
	(void)fprintf(stderr, "fuzz_testprog: %s: %s\n", what, message);
	abort();
}

static bool
text_is_printable(const char *text, size_t limit)
{
	size_t length = strnlen(text, limit);

	if (length == 0 || length == limit)
		return (false);
	for (size_t i = 0; i < length; i++) {
		unsigned char byte = (unsigned char)text[i];

		if (byte < 0x20 || byte > 0x7e)
			return (false);
	}
	return (true);
}

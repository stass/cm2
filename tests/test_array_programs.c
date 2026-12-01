/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The array's behavior, case by case, as small test programs run through
 * cm2_testprog_run(): errors and their recording, the RUG map, chip
 * selection in machines of one and four sections, records that differ
 * between sections, source fields, the sense pipelines, written bits,
 * unmodeled parts, the cube controls, stops and their precedence. Each
 * program runs on the reference engine and differentially, under the
 * harness's fast-path set; a failed expectation is reported with the
 * program's line. Facts taken from a historical source are cited at the
 * program; the pinned tests of tests/array/ carry the rest.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/testprog.h>

#include "array/testprog_impl.h"

#include "harness.h"

/* Where a program came from, for its failure reports. */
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
 * Replay a run's trace with the run's options but no trace: it must
 * parse, meet every expectation it wrote, execute the same bundles and end
 * in the same state with the same inference record.
 */
static void
check_replay(test_context_t *context, const char *file, int line,
    const char *trace, size_t trace_size,
    const cm2_testprog_options_t *run_options,
    const cm2_testprog_result_t *original)
{
	cm2_testprog_options_t options = *run_options;
	cm2_testprog_result_t replay;
	cm2_testprog_t *program;
	cm2_error_t error;
	uint32_t error_line;

	options.trace = NULL;
	if (cm2_testprog_parse(trace, trace_size, &program, &error_line,
	    &error) != CM2_OK) {
		test_fail(context, file, line, "trace line %u does not parse "
		    "(%s):\n%s", error_line, error.message, trace);
		return;
	}
	(void)test_check_status(context, file, line,
	    cm2_testprog_run(program, &options, &replay, &error), CM2_OK,
	    &error);
	cm2_testprog_free(program);
	if (replay.failures != 0 || replay.bundles != original->bundles)
		test_fail(context, file, line, "the replay failed %u "
		    "expectations and executed %llu of %llu bundles:\n%s",
		    replay.failures, (unsigned long long)replay.bundles,
		    (unsigned long long)original->bundles, trace);
	if (replay.state_digest != original->state_digest ||
	    replay.inference_digest != original->inference_digest)
		test_fail(context, file, line, "the replay ends in another %s"
		    ":\n%s", replay.state_digest != original->state_digest ?
		    "state" : "inference record", trace);
}

/*
 * Run a parsed program with a text trace, sense outputs in it or not,
 * into a memory buffer the caller frees; the run's status.
 */
static cm2_status_t
run_traced(test_context_t *context, program_site_t *site,
    const cm2_testprog_t *program, bool strict, bool trace_sense,
    cm2_testprog_options_t *options, cm2_testprog_result_t *result,
    char **trace, size_t *trace_size, cm2_error_t *error)
{
	cm2_status_t status;

	memset(options, 0, sizeof(*options));
	options->fastpaths = context->fastpaths;
	options->fastpath_label = context->fastpath_label;
	options->strict = strict;
	options->differential = true;
	options->report = report_failure;
	options->report_self = site;
	options->trace_sense = trace_sense;
	options->trace_max_bytes = CM2_TESTPROG_MAX_BYTES;
	*trace = NULL;
	*trace_size = 0;
	options->trace = open_memstream(trace, trace_size);
	if (options->trace == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "no memory stream"));
	status = cm2_testprog_run(program, options, result, error);
	(void)fclose(options->trace);
	return (status);
}

/*
 * Parse and run a program that must pass, strict mode as it says, with a
 * text trace, and replay the trace. Then run it again with the sense
 * outputs in the trace: tracing them must change neither the run nor
 * what its trace replays.
 */
static void
run_program(test_context_t *context, const char *file, int line,
    const char *text, bool strict)
{
	program_site_t site = { context, file, line };
	cm2_testprog_options_t options;
	cm2_testprog_result_t result, sensed;
	cm2_testprog_t *program;
	cm2_error_t error;
	uint32_t error_line;
	char *trace = NULL;
	size_t trace_size = 0;
	cm2_status_t status;

	if (!test_check_status(context, file, line,
	    cm2_testprog_parse(text, strlen(text), &program, &error_line,
	    &error), CM2_OK, &error))
		return;
	status = run_traced(context, &site, program, strict, false, &options,
	    &result, &trace, &trace_size, &error);
	if (test_check_status(context, file, line, status, CM2_OK, &error) &&
	    result.failures == 0 && !result.trace_cut)
		check_replay(context, file, line, trace, trace_size, &options,
		    &result);
	if (result.expectations == 0)
		test_fail(context, file, line, "the program checked nothing");
	free(trace);

	status = run_traced(context, &site, program, strict, true, &options,
	    &sensed, &trace, &trace_size, &error);
	cm2_testprog_free(program);
	if (test_check_status(context, file, line, status, CM2_OK, &error) &&
	    sensed.failures == 0 && !sensed.trace_cut) {
		if (sensed.state_digest != result.state_digest ||
		    sensed.inference_digest != result.inference_digest)
			test_fail(context, file, line, "tracing the sense "
			    "outputs changed the run");
		check_replay(context, file, line, trace, trace_size, &options,
		    &sensed);
	}
	free(trace);
}

#define RUN(context, text)						\
	run_program((context), __FILE__, __LINE__, (text), false)

/*
 * A program the parser refuses at a line (0: the whole text), with a
 * message containing text.
 */
static void
check_refused(test_context_t *context, const char *file, int line,
    const char *program_text, size_t length, uint32_t expected_line,
    const char *message)
{
	cm2_testprog_t *program = NULL;
	uint32_t error_line;
	cm2_error_t error;

	if (!test_check_status(context, file, line,
	    cm2_testprog_parse(program_text, length, &program, &error_line,
	    &error), CM2_ERR_INVALID, &error)) {
		cm2_testprog_free(program);
		return;
	}
	if (error_line != expected_line || strstr(error.message, message) ==
	    NULL)
		test_fail(context, file, line, "line %u, message \"%s\"; "
		    "expected line %u and \"%s\"", error_line, error.message,
		    expected_line, message);
}

#define REFUSED(context, text, line, message)				\
	check_refused((context), __FILE__, __LINE__, (text),		\
	    strlen(text), (line), (message))

/* A program the parser accepts. */
static void
check_accepted(test_context_t *context, const char *file, int line,
    const char *program_text, size_t length)
{
	cm2_testprog_t *program = NULL;
	uint32_t error_line;
	cm2_error_t error;

	(void)test_check_status(context, file, line,
	    cm2_testprog_parse(program_text, length, &program, &error_line,
	    &error), CM2_OK, &error);
	cm2_testprog_free(program);
}

#define ACCEPTED(context, text)						\
	check_accepted((context), __FILE__, __LINE__, (text), strlen(text))

/* What a run reported: how often, and the first report's line and text. */
typedef struct run_reports {
	uint32_t	count;
	uint32_t	line;
	char		first[512];
} run_reports_t;

static void
collect_report(void *self, uint32_t line, const char *message)
{
	run_reports_t *reports = self;

	if (reports->count++ == 0) {
		reports->line = line;
		(void)snprintf(reports->first, sizeof(reports->first), "%s",
		    message);
	}
}

/* Parse and run a program whose reports the caller checks. */
static bool
run_reporting(test_context_t *context, const char *text,
    run_reports_t *reports, cm2_testprog_result_t *result)
{
	cm2_testprog_options_t options;
	cm2_testprog_t *program;
	uint32_t error_line;
	cm2_error_t error;
	bool ran;

	memset(reports, 0, sizeof(*reports));
	if (!TEST_REQUIRE_STATUS(context, cm2_testprog_parse(text,
	    strlen(text), &program, &error_line, &error), CM2_OK, &error))
		return (false);
	memset(&options, 0, sizeof(options));
	options.fastpaths = context->fastpaths;
	options.differential = true;
	options.report = collect_report;
	options.report_self = reports;
	ran = TEST_REQUIRE_STATUS(context, cm2_testprog_run(program, &options,
	    result, &error), CM2_OK, &error);
	cm2_testprog_free(program);
	return (ran);
}

#define HEADER		"cm2-array-test 1\n"
#define MACHINE_32	HEADER \
	"machine processors 32 memory-bits 64 chip beta\n"

/*
 * A word with an uncorrectable syndrome: the zero word with check bits
 * E(0) XOR 0x03, an even syndrome [BETA pp. 21-22].
 */
#define BAD_WORD_0	"init memory chip=0 row=0 data=0x0000 check=0x0c\n"

/*
 * Error timing: the step of bundle k raises code 4, bundle k+1 records it
 * with its syndrome, and the error line is sampled in cycle k+3 [BETA
 * pp. 14, 21-22, 29; SEQSCH sheet 34].
 */
static void
test_error_timing(test_context_t *context)
{
	RUN(context, MACHINE_32
	    BAD_WORD_0
	    "init chip chip=0 error-enable=1\n"
	    "loada addr=0\n"
	    "expect chip chip=0 pending-codes=0x10 pending-syndrome=0x03 "
	    "error-code=0\n"
	    "nop\n"
	    "expect chip chip=0 error-code=0x10 syndrome=0x03 "
	    "pending-codes=0\n"
	    "expect chip chip=1 error-code=0 syndrome=0\n"
	    "expect sense error=0\n"
	    "nop\n"
	    "expect sense error=1\n"
	    "nop\n"
	    "expect sense error=0\n"
	    "expect inference uncorrectable-syndrome\n"
	    "expect inference pending-error-any-opcode\n"
	    "expect inference error-sense-path\n");
}

/*
 * The halt sample (design-array.md 6.10): bit h when one of the section's
 * last three bundles asserted CM ERR of half h. Chip 0's write of the
 * illegal register raises code 5 with Error-Enable set, which asserts
 * its line in that bundle (the error timing above); a halt sample reads
 * it after the write and one and two bundles later, and reads 0 after
 * three. A nonzero halt sample records halted-section-unclocked and not
 * error-sense-path; one reading 0 records nothing. The NOP after the
 * write records the error's code (error-register-contents,
 * pending-error-any-opcode).
 */
static void
test_halt_sample(test_context_t *context)
{
	RUN(context, MACHINE_32
	    "init written all\n"
	    "init chip chip=0 error-enable=1\n"
	    "repeat 3 nop\n"
	    "expect sense halt=0\n"
	    "expect inferences none\n");
	RUN(context, MACHINE_32
	    "init written all\n"
	    "init chip chip=0 error-enable=1\n"
	    "rug-w-a reg=illegal-30\n"
	    "expect sense halt=1\n"
	    "expect inferences halted-section-unclocked\n");
	RUN(context, MACHINE_32
	    "init written all\n"
	    "init chip chip=0 error-enable=1\n"
	    "rug-w-a reg=illegal-30\n"
	    "nop\n"
	    "expect sense halt=1\n"
	    "expect inferences error-register-contents "
	    "pending-error-any-opcode halted-section-unclocked\n");
	RUN(context, MACHINE_32
	    "init written all\n"
	    "init chip chip=0 error-enable=1\n"
	    "rug-w-a reg=illegal-30\n"
	    "repeat 2 nop\n"
	    "expect sense halt=1\n"
	    "expect inferences error-register-contents "
	    "pending-error-any-opcode halted-section-unclocked\n");
	RUN(context, MACHINE_32
	    "init written all\n"
	    "init chip chip=0 error-enable=1\n"
	    "rug-w-a reg=illegal-30\n"
	    "repeat 3 nop\n"
	    "expect sense halt=0\n"
	    "expect inferences error-register-contents "
	    "pending-error-any-opcode\n");
	/* Strict mode stops at the halt sample, naming the inference. */
	run_program(context, __FILE__, __LINE__, MACHINE_32
	    "init written all\n"
	    "init chip chip=0 error-enable=1\n"
	    "rug-w-a reg=illegal-30\n"
	    "expect sense halt=1\n"
	    "expect stop strict-inference inference "
	    "halted-section-unclocked\n", true);
}

/*
 * An error is not recorded when bundle k or k+1 reads or writes register
 * 19 [BETA pp. 14, 21]; the pin still follows the enables after bundle k
 * (inference error-pin-enables).
 */
static void
test_error_suppression(test_context_t *context)
{
	RUN(context, MACHINE_32
	    BAD_WORD_0
	    "init chip chip=0 error-enable=1\n"
	    "loada addr=0\n"
	    "rug-w-a reg=error addr=1\n"
	    "nop\n"
	    "expect chip chip=0 error-code=0 syndrome=0 error-enable=0\n"
	    "expect sense error=1\n"
	    "expect inference error-pin-enables\n");
	RUN(context, MACHINE_32
	    BAD_WORD_0
	    "init chip chip=0 error-enable=1\n"
	    "loada addr=0\n"
	    "rug-r-a reg=error addr=1\n"
	    "nop\n"
	    "expect chip chip=0 error-code=0 error-enable=1\n");
	/* RUG-W-C writes register 19 from C while A loads the bad word. */
	RUN(context, MACHINE_32
	    BAD_WORD_0
	    "init plane c chip=0 value=0x0002\n"
	    "rug-w-c reg=error addr=0\n"
	    "nop\n"
	    "expect chip chip=0 error-code=0 error-enable=1 "
	    "pending-codes=0\n");
}

/*
 * Several codes in one cycle set several bits [1991 error finder, ARC61
 * tape 2, cm-optional hardware/error/f6101/find-cm-error.lisp]; a forced
 * parity error raises code 1 on every chip [BETA pp. 7, 21].
 */
static void
test_error_several_codes(test_context_t *context)
{
	RUN(context, MACHINE_32
	    BAD_WORD_0
	    "loada addr=0 enc=cm-parity-error\n"
	    "nop\n"
	    "expect chip chip=0 error-code=0x12 syndrome=0x03\n"
	    "expect chip chip=1 error-code=0x02 syndrome=0\n"
	    "expect inference error-register-contents\n");
	/* A READ with a forced parity error raises nothing [BETA p. 7]. */
	RUN(context, MACHINE_32
	    "read chip-select=0 enc=cm-parity-error\n"
	    "nop\n"
	    "expect chip chip=0 error-code=0\n"
	    "expect chip chip=1 error-code=0\n");
}

/*
 * The error pin: Error-Enable for every code but 3, and code 3 only with
 * Signal-All-Errors as well [BETA pp. 14, 22].
 */
static void
test_error_pin(test_context_t *context)
{
	/* Data bit 0 flipped: corrected, code 3, no pin without Signal-All. */
	RUN(context, MACHINE_32
	    "init memory chip=0 row=0 data=0x0001 check=0x0f\n"
	    "init chip chip=0 error-enable=1\n"
	    "loada addr=0\n"
	    "nop\n"
	    "nop\n"
	    "expect sense error=0\n"
	    "expect chip chip=0 error-code=0x08 syndrome=0x31\n"
	    "expect plane a chip=0 value=0x0000\n");
	RUN(context, MACHINE_32
	    "init memory chip=1 row=0 data=0x0001 check=0x0f\n"
	    "init chip chip=1 error-enable=1 signal-all-errors=1\n"
	    "loada addr=0\n"
	    "nop\n"
	    "nop\n"
	    "expect sense error=1\n");
	/* Code 4 without Error-Enable asserts nothing. */
	RUN(context, MACHINE_32
	    BAD_WORD_0
	    "loada addr=0\n"
	    "nop\n"
	    "nop\n"
	    "expect sense error=0\n"
	    "expect chip chip=0 error-code=0x10\n");
}

/* Errors are recorded whatever bundle k+1 is [BETA pp. 7, 29]. */
static void
test_error_any_opcode(test_context_t *context)
{
	RUN(context, MACHINE_32
	    BAD_WORD_0
	    "loada addr=0\n"
	    "read chip-select=0xfff\n"
	    "expect chip chip=0 error-code=0x10\n"
	    "expect inference pending-error-any-opcode\n");
}

/*
 * An error raised in parity mode is recorded by the next bundle and its
 * line is sampled three bundles after the raising one, when the bundles
 * after it are a repeat of NOPs as when they are single NOPs. Chip 0
 * reads in parity mode because Parity-p is set [BETA pp. 7-9, 16, 21]; the
 * word 0x0001 with check bits 0 has bad parity and raises code 2.
 */
static void
test_parity_error_pending(test_context_t *context)
{
	RUN(context, MACHINE_32
	    "init chip chip=0 parity-p=1 error-enable=1\n"
	    "init memory chip=0 row=0 data=0x0001 check=0x00\n"
	    "loada addr=0\n"
	    "expect chip chip=0 pending-codes=0x04 error-code=0\n"
	    "repeat 2 nop\n"
	    "expect chip chip=0 error-code=0x04 pending-codes=0\n"
	    "expect sense error=1\n"
	    "repeat 100 nop\n"
	    "expect sense error=0\n"
	    "expect chip chip=0 error-code=0x04\n");
}

/*
 * Register 30 raises code 5 on a write, and on a read returns 0 with the
 * same code (inference illegal-rug-read) [BETA pp. 14, 17-18].
 */
static void
test_rug_illegal_register(test_context_t *context)
{
	RUN(context, MACHINE_32
	    "rug-w-a reg=illegal-30\n"
	    "nop\n"
	    "expect chip chip=0 error-code=0x20\n"
	    "expect chip chip=1 error-code=0x20\n");
	RUN(context, MACHINE_32
	    "init plane c chip=0 value=0xffff\n"
	    "rug-r-c reg=illegal-30\n"
	    "nop\n"
	    "expect plane c chip=0 value=0x0000\n"
	    "expect chip chip=0 error-code=0x20\n"
	    "expect inference illegal-rug-read\n");
}

/*
 * The chip registers' packing, reads and writes [BETA pp. 14-18; ARC61
 * tape 2, cm-optional defs/beta/f6101/chip-specification.sbin4]. Bit i of
 * a register moves to or from processor i [BETA p. 9].
 */
static void
test_rug_map(test_context_t *context)
{
	RUN(context, MACHINE_32
	    "init plane a chip=0 value=0x1234\n"
	    "init plane a chip=1 value=0xfedc\n"
	    "rug-w-a reg=flip0\n"
	    "expect chip chip=0 flip0=0x1234\n"
	    "expect chip chip=1 flip0=0xfedc\n"
	    "expect rug chip=0 reg=flip0 value=0x1234\n"
	    "init plane c chip=0 value=0x00ff\n"
	    "rug-w-c reg=flip1\n"
	    "expect chip chip=0 flip1=0x00ff\n"
	    "rug-r-a reg=flip0\n"
	    "expect plane a chip=0 value=0x1234\n"
	    "expect plane a chip=1 value=0xfedc\n");
	/* Register 19: the enables, then the syndrome, then the codes. */
	RUN(context, MACHINE_32
	    "init chip chip=0 signal-all-errors=1 led-enable=1 syndrome=0x15 "
	    "error-code=0x21\n"
	    "expect rug chip=0 reg=error value=0x8559\n"
	    "init plane a chip=0 value=0x0006\n"
	    "rug-w-a reg=error\n"
	    "expect chip chip=0 signal-all-errors=0 error-enable=1 "
	    "global-enable=1 led-enable=0 syndrome=0 error-code=0\n");
	/*
	 * Register 21: parity-p, pin-test-p, the latches, cs and the serial
	 * number, 1 for the Beta [BETA p. 16; ARC61 tape 2, cm-optional
	 * defs/beta/f6101/router-memory.lisp]; bits 9-15 read 0.
	 */
	RUN(context, MACHINE_32
	    "init chip chip=0 parity-p=1 global-latch=1\n"
	    "expect rug chip=0 reg=status value=0x0029\n"
	    "rug-r-a reg=status chip-select=0xfff\n"
	    "expect plane a chip=0 value=0x0029\n"
	    "expect plane a chip=1 value=0x0020\n"
	    "expect inference rug-unused-bits\n");
	/*
	 * The cs bit reads the selection of the reading cycle (inference
	 * status-cs-sense), here chip 0 by physical address 0.
	 */
	RUN(context, MACHINE_32
	    "rug-r-a reg=status chip-select=0\n"
	    "expect plane a chip=0 value=0x0030\n"
	    "expect plane a chip=1 value=0x0020\n"
	    "expect chip chip=0 cs-latch=1\n"
	    "expect inference status-cs-sense\n");
	/* Register 22: WDR, WDS, cube-sel-xor; bits 14-15 read 0. */
	RUN(context, MACHINE_32
	    "init plane a chip=0 value=0xd553\n"
	    "rug-w-a reg=cube-control\n"
	    "expect chip chip=0 wdr=0x13 wds=0x0a cube-sel-xor=0x5\n"
	    "expect rug chip=0 reg=cube-control value=0x1553\n");
	/* A write of the status register's latches (rug-spy-writable). */
	RUN(context, MACHINE_32
	    "init plane a chip=0 value=0x000d\n"
	    "rug-w-a reg=status\n"
	    "expect chip chip=0 parity-p=1 io-latch=1 global-latch=1\n"
	    "expect chip chip=1 parity-p=0\n"
	    "expect inference rug-spy-writable\n");
}

/* The sink takes a write and changes nothing [BETA pp. 11, 18]. */
static void
test_rug_sink(test_context_t *context)
{
	RUN(context, MACHINE_32
	    "init memory chip=0 row=3 data=0xabcd\n"
	    "rug-w-a reg=sink addr=3\n"
	    "expect plane c chip=0 value=0xabcd\n"
	    "expect chip chip=0 flip0=0 flip1=0 error-code=0\n");
}

/*
 * Stops of undefined field values (section 9.2's decode-time stops). A
 * read of flag 4 or 5 is one; a write is not (test_reserved_flag_write).
 */
static void
test_reserved_values_stop(test_context_t *context)
{
	RUN(context, MACHINE_32
	    "loada flagr=flag4\n"
	    "expect stop reserved-flag\n");
	RUN(context, MACHINE_32
	    "loada flagr=flag5\n"
	    "expect stop reserved-flag\n");
	RUN(context, MACHINE_32
	    "loadb cond=flag4\n"
	    "expect stop reserved-flag\n");
	RUN(context, MACHINE_32
	    "loadb cond=flag5\n"
	    "expect stop reserved-flag\n");
	RUN(context, MACHINE_32
	    "rug rw=0 ac=0 news=1\n"
	    "expect stop reserved-rug-op\n");
	RUN(context, MACHINE_32
	    "rug-r-a reg=cube-out\n"
	    "expect stop unknown-rug-read\n");
	RUN(context, MACHINE_32
	    "store we-cntl=3\n"
	    "expect stop reserved-write-enable\n");
	/* Expectations after a stop see the state before the bundle. */
	RUN(context, MACHINE_32
	    "init plane a chip=0 value=0x0002\n"
	    "rug-w-a reg=status\n"
	    "expect stop pin-test\n"
	    "expect chip chip=0 pin-test-p=0\n"
	    "expect counter cycle=0\n");
}

/* RUG op 6 latches CS and does nothing else (rug-reserved-no-op). */
static void
test_rug_op_6(test_context_t *context)
{
	RUN(context, MACHINE_32
	    "init plane a chip=0 value=0x1111\n"
	    "init plane c chip=0 value=0x2222\n"
	    "rug rw=0 ac=1 news=1 reg=flip0\n"
	    "expect plane a chip=0 value=0x1111\n"
	    "expect plane c chip=0 value=0x2222\n"
	    "expect chip chip=0 flip0=0\n"
	    "expect inference rug-reserved-no-op\n");
}

/*
 * Chip selection in a machine of four sections whose first chip is 64:
 * section s holds physical chips 64 + 64s to 127 + 64s. A READ in which
 * each section names its own chip gives every section its word; one
 * value is answered by the section that holds the chip, and the others
 * read 0xFFFF (inferences chip-select-decode, chip-select-unmatched,
 * undriven-bus-ones) [ARC61 tape 2, cm-optional
 * cmis/uc/f6101/mi-read-write.lisp, defs/beta/f6101/scratch-ram-defs.lisp].
 */
#define MACHINE_4X1024	HEADER						\
	"machine processors 4096 memory-bits 64 sections 4 "		\
	"first-chip 64 chip beta\n"

static void
test_chip_select_sections(test_context_t *context)
{
	RUN(context, MACHINE_4X1024
	    "init memory chip=3 row=5 data=0x1003\n"
	    "init memory chip=67 row=5 data=0x1067\n"
	    "init memory chip=131 row=5 data=0x1131\n"
	    "init memory chip=195 row=5 data=0x1195\n"
	    "read addr=5 chip-select.0=67 chip-select.1=131 "
	    "chip-select.2=195 chip-select.3=259\n"
	    "nop\n"
	    "nop\n"
	    "expect sense section=0 read=0x1003\n"
	    "expect sense section=1 read=0x1067\n"
	    "expect sense section=2 read=0x1131\n"
	    "expect sense section=3 read=0x1195\n"
	    "expect inference chip-select-decode\n");
	RUN(context, MACHINE_4X1024
	    "init memory chip=67 row=5 data=0x5a5a\n"
	    "read addr=5 chip-select=131\n"
	    "nop\n"
	    "nop\n"
	    "expect sense section=0 read=0xffff\n"
	    "expect sense section=1 read=0x5a5a\n"
	    "expect sense section=2 read=0xffff\n"
	    "expect sense section=3 read=0xffff\n"
	    "expect inference chip-select-unmatched\n"
	    "expect inference undriven-bus-ones\n");
	/* Values outside the partition and of no machine select nothing. */
	RUN(context, MACHINE_4X1024
	    "init memory chip=0 row=0 data=0x0000\n"
	    "read chip-select=10\n"
	    "read chip-select=4000\n"
	    "nop\n"
	    "nop\n"
	    "expect sense section=0 read=0xffff\n"
	    "expect sense section=3 read=0xffff\n");
	/* A LOADI's COND follows each section's own selection. */
	RUN(context, MACHINE_4X1024
	    "loadi data=0x00ff chip-select=70\n"
	    "expect plane cond chip=6 value=0xffff\n"
	    "expect plane cond chip=5 value=0x0000\n"
	    "expect plane cond chip=70 value=0x0000\n"
	    "expect plane a chip=70 value=0x00ff\n");
}

/*
 * The matrix boards' bounded model (design-array 7.2) in the machine of
 * four sections above, whose section s holds boards 2 + 2s and 3 + 2s.
 * A READ of register 0 drives the section's bus with the status word,
 * 0x0000 for a memory of 64 bits, which has no memory-part code; each
 * section reads its own board in the same word, and a section whose
 * value names another section's board reads the undriven bus.
 */
static void
test_board_status_read(test_context_t *context)
{
	RUN(context, MACHINE_4X1024
	    "read chip-select.0=0x1040 chip-select.1=0x10a0 "
	    "chip-select.2=0x10c0 chip-select.3=0x1040\n"
	    "nop\n"
	    "nop\n"
	    "expect sense section=0 read=0x0000\n"
	    "expect sense section=1 read=0x0000\n"
	    "expect sense section=2 read=0x0000\n"
	    "expect sense section=3 read=0xffff\n"
	    "expect inference board-status\n"
	    "expect inference chip-select-decode\n"
	    "expect inference chip-select-unmatched\n"
	    "expect inference undriven-bus-ones\n");
}

/*
 * The status word's memory-part code, bits 14:12: 1, 2 or 4 for 65,536,
 * 262,144 or 1,048,576 bits per processor, and 0 for a size only a test
 * machine has (manual 5.8; inference board-status). A one-section
 * machine of 32 processors holds part of board 0.
 */
static void
test_board_status_memory_code(test_context_t *context)
{
	static const char *const programs[] = {
		HEADER "machine processors 32 memory-bits 65536 chip beta\n"
		    "read chip-select=0x1000\nnop\nnop\n"
		    "expect sense section=0 read=0x1000\n",
		HEADER "machine processors 32 memory-bits 262144 chip beta\n"
		    "read chip-select=0x1000\nnop\nnop\n"
		    "expect sense section=0 read=0x2000\n",
		HEADER "machine processors 32 memory-bits 1048576 chip beta\n"
		    "read chip-select=0x1000\nnop\nnop\n"
		    "expect sense section=0 read=0x4000\n",
		HEADER "machine processors 32 memory-bits 4096 chip beta\n"
		    "read chip-select=0x1000\nnop\nnop\n"
		    "expect sense section=0 read=0x0000\n",
	};

	for (size_t i = 0; i < CM2_NITEMS(programs); i++)
		RUN(context, programs[i]);
}

/*
 * A LOADI to register 2, the bus-parity clear, changes no board, and the
 * chips take it with no chip selected: A takes the data and COND clears
 * on every chip [BETA pp. 8-9].
 */
static void
test_board_parity_clear(test_context_t *context)
{
	RUN(context, MACHINE_4X1024
	    "init plane cond chip=0 value=0xffff\n"
	    "init plane cond chip=63 value=0xffff\n"
	    "loadi data=0x00ff chip-select=0x1042\n"
	    "expect plane a chip=0 value=0x00ff\n"
	    "expect plane cond chip=0 value=0x0000\n"
	    "expect plane cond chip=63 value=0x0000\n"
	    "expect counter cycle=1\n");
}

/*
 * A LOADI to register 0, the status register, changes no board either
 * and records board-status-loadi; the chips take it as they take the
 * bus-parity clear.
 */
static void
test_board_status_loadi(test_context_t *context)
{
	RUN(context, MACHINE_4X1024
	    "init plane cond chip=0 value=0xffff\n"
	    "init plane cond chip=63 value=0xffff\n"
	    "loadi data=0x00ff chip-select=0x1040\n"
	    "expect plane a chip=0 value=0x00ff\n"
	    "expect plane cond chip=0 value=0x0000\n"
	    "expect plane cond chip=63 value=0x0000\n"
	    "expect counter cycle=1\n"
	    "expect inference board-status-loadi\n");
}

/*
 * Every other READ or LOADI of a board's block stops as part-unmodeled,
 * register 1, the configuration EEPROM, among them, before the chips
 * take the cycle; so does a bundle that forces a board parity error,
 * whatever its opcode.
 */
static void
test_board_unmodeled_uses(test_context_t *context)
{
	/*
	 * A board's chip-select value is 0x1000 | board << 5 | register;
	 * section 0 holds boards 2 and 3, physical chips 64-127.
	 */
	static const char *const programs[] = {
		/* READ of board 2's register 1, the configuration EEPROM. */
		MACHINE_4X1024 "read chip-select=0x1041\n"
		    "expect stop part-unmodeled\n",
		/* READ of board 3's register 2, the bus-parity clear. */
		MACHINE_4X1024 "read chip-select=0x1062\n"
		    "expect stop part-unmodeled\n",
		/* LOADI to board 2's register 31. */
		MACHINE_4X1024 "loadi chip-select=0x105f\n"
		    "expect stop part-unmodeled\n",
		/* LOADI to board 2's register 1 while the others name chips. */
		MACHINE_4X1024 "loadi chip-select.0=0x1041 chip-select.1=131 "
		    "chip-select.2=195 chip-select.3=259\n"
		    "expect stop part-unmodeled\n",
		/* The same LOADI leaves the chips' A as it was. */
		MACHINE_4X1024 "init plane a chip=0 value=0x1234\n"
		    "loadi data=0 chip-select=0x1041\n"
		    "expect stop part-unmodeled\n"
		    "expect plane a chip=0 value=0x1234\n"
		    "expect counter cycle=0\n",
		/* A forced board parity error, in a NOP. */
		MACHINE_4X1024 "nop enc=matrix-parity-error\n"
		    "expect stop part-unmodeled\n",
		/* A forced board parity error, in a status read of board 2. */
		MACHINE_4X1024 "read chip-select=0x1040 "
		    "enc=matrix-parity-error\n"
		    "expect stop part-unmodeled\n",
	};

	for (size_t i = 0; i < CM2_NITEMS(programs); i++)
		RUN(context, programs[i]);
}

/* Opcodes other than READ and LOADI address no board register. */
static void
test_board_other_opcodes(test_context_t *context)
{
	RUN(context, MACHINE_4X1024
	    "rug-r-a reg=status chip-select=0x1062\n"
	    "expect plane a chip=0 value=0x0020\n");
	RUN(context, MACHINE_4X1024
	    "init memory chip=0 row=0 data=0x8001\n"
	    "loada chip-select=0x1041\n"
	    "store flagw=zero we-cntl=hi-lo addr=1 chip-select=0x1041\n"
	    "nop chip-select=0x1041\n"
	    "expect memory chip=0 row=1 data=0x8001\n"
	    "expect counter cycle=3\n");
}

/* The parser refuses machines creation would refuse. */
static void
test_machine_refused(test_context_t *context)
{
	REFUSED(context, HEADER
	    "machine processors 4096 memory-bits 64 sections 4 first-chip 16 "
	    "chip beta\n", 2, "first-chip");
	REFUSED(context, HEADER
	    "machine processors 2048 memory-bits 64 sections 4 chip beta\n",
	    2, "1024-processor blocks");
	REFUSED(context, HEADER
	    "machine processors 32 memory-bits 64\n", 2, "chip");
	REFUSED(context, HEADER
	    "machine processors 48 memory-bits 64 chip beta\n", 2,
	    "multiple of 32");
	REFUSED(context, HEADER
	    "machine processors 32 memory-bits 96 chip beta\n", 2,
	    "power of two");
}

/*
 * Records that differ between sections: each section's chips execute
 * their own record, and the section-wide latches diverge and agree again
 * as the records do. The time-sharing copy's LOADI and STORE pair stores
 * each section's word into its own chip [ARC61 tape 2, cm-optional
 * paris/hardware/common/f6101/time-sharing-uc.lisp].
 */
static void
test_sections_differ(test_context_t *context)
{
	RUN(context, MACHINE_4X1024
	    "loadi addr=7 data.0=0x1111 data.1=0x2222 data.2=0x3333 "
	    "data.3=0x4444 chip-select.0=64 chip-select.1=129 "
	    "chip-select.2=194 chip-select.3=259\n"
	    "store addr=7 flagw=zero we-cntl=hi-lo chip-select.0=64 "
	    "chip-select.1=129 chip-select.2=194 chip-select.3=259\n"
	    "expect memory chip=0 row=7 data=0x1111\n"
	    "expect memory chip=65 row=7 data=0x2222\n"
	    "expect memory chip=130 row=7 data=0x3333\n"
	    "expect memory chip=195 row=7 data=0x4444\n"
	    "expect memory chip=1 row=7 data=0x0000\n"
	    "expect memory chip=64 row=7 data=0x0000\n"
	    "expect inference loadi-bit-order\n");
	RUN(context, MACHINE_4X1024
	    "loada aluc=0x11 aluc.2=0x22\n"
	    "expect machine section=0 alu-carry=0x11\n"
	    "expect machine section=2 alu-carry=0x22\n"
	    "expect machine section=3 alu-carry=0x11\n"
	    "loada aluc=0x33\n"
	    "expect machine alu-carry=0x33\n");
	/* Records that differ in the opcode. */
	RUN(context, MACHINE_4X1024
	    "init memory chip=64 row=2 data=0x0f0f\n"
	    "init memory chip=0 row=2 data=0xf0f0\n"
	    "raw opcode=0 opcode.1=1 addr=2\n"
	    "expect plane a chip=64 value=0x0f0f\n"
	    "expect plane a chip=0 value=0x0000\n");
}

/*
 * Source fields: a STORE that uses a LOADI's COND records the LOADI's
 * selection inference at the STORE; a STORE that uses a RUG read's
 * ALU-SUM or COND records rug-read-side-effects [BETA p. 9].
 */
static void
test_source_fields(test_context_t *context)
{
	RUN(context, MACHINE_32
	    "loadi data=0xffff chip-select=1\n"
	    "expect machine cond-source=loadi-selected alu-sum=0xf0\n"
	    "store flagw=zero we-cntl=hi-lo chip-select=1\n"
	    "expect memory chip=1 row=0 data=0xffff\n"
	    "expect memory chip=0 row=0 data=0x0000\n"
	    "expect inference chip-select-decode\n");
	RUN(context, MACHINE_32
	    "init plane c chip=0 value=0x00ff\n"
	    "rug-r-a reg=flip0\n"
	    "expect machine alu-sum-source=rug-read cond-source=rug-read\n"
	    "store flagw=zero we-cntl=hi-lo addr=4\n"
	    "expect inference rug-read-side-effects\n");
}

/*
 * The global line: a STORE asserts it where Global-Enable is set and
 * some processor has COND and carry, and a sample two words later sees it
 * [BETA pp. 8, 16, 29; ARC61 tape 2, cm-optional
 * paris/hardware/common/f6101/execute-nano-instr.lisp].
 */
static void
test_global_line(test_context_t *context)
{
	RUN(context, MACHINE_32
	    "init chip chip=1 global-enable=1\n"
	    "loadb cond=zero inv=1\n"
	    "loada aluc=0xff\n"
	    "store flagw=zero\n"
	    "expect sense global=0\n"
	    "expect inference global-line-timing\n"
	    "nop\n"
	    "expect sense global=1\n"
	    "expect chip chip=1 global-latch=0\n");
	/* COND clear everywhere: no line, whatever the carry. */
	RUN(context, MACHINE_32
	    "init chip chip=0 global-enable=1\n"
	    "loadb cond=zero\n"
	    "loada aluc=0xff\n"
	    "store flagw=zero\n"
	    "nop\n"
	    "expect sense global=0\n"
	    "expect chip chip=0 global-latch=1\n");
}

/*
 * A clean write in a section of 16,384 processors, whose halves meet at
 * chip 512, word 128: the STORE's one pass in a step alone splits its
 * runs there, and where the drives' flips change. Chip 508, in block 7
 * (chips 448-511), chip 520, in block 8 (512-575), and chip 650, in block
 * 10 (640-703), swap the nibbles of each byte (flip1 = 0x00ff runs stage
 * 2's exchangers [BETA pp. 19-20, Table I]); every other chip passes its
 * sums. So blocks 7 and 8, either side of the halves' boundary, flip
 * alike, block 9 does not flip, and block 10 does. With ALU-sum 0xf0 and
 * COND 1 the row takes A, through each chip's flipper, and the global
 * line of a half is pulled only by a chip of that half that Global-Enable
 * lets drive it: chip 520, the first time, and chip 500 the second.
 */
static void
test_store_halves_alone(test_context_t *context)
{
	RUN(context, HEADER
	    "machine processors 16384 memory-bits 64 chip beta\n"
	    "init written all\n"
	    "init written memory row=7 value=0\n"
	    "init chip chip=508 flip1=0x00ff\n"
	    "init chip chip=520 flip1=0x00ff global-enable=1\n"
	    "init chip chip=650 flip1=0x00ff\n"
	    "loada aluc=0xff\n"
	    "init plane a chip=508 value=0x1234\n"
	    "init plane a chip=511 value=0x0f00\n"
	    "init plane a chip=512 value=0x5678\n"
	    "init plane a chip=520 value=0x9abc\n"
	    "init plane a chip=600 value=0x00f0\n"
	    "init plane a chip=650 value=0x0102\n"
	    "init plane a chip=1023 value=0x8001\n"
	    "loadb cond=zero inv=1 alus=0xf0\n"
	    "store flagw=zero we-cntl=hi-lo addr=7\n"
	    "expect written memory row=7 value=1\n"
	    "expect memory chip=508 row=7 data=0x2143\n"
	    "expect memory chip=511 row=7 data=0x0f00\n"
	    "expect memory chip=512 row=7 data=0x5678\n"
	    "expect memory chip=520 row=7 data=0xa9cb\n"
	    "expect memory chip=600 row=7 data=0x00f0\n"
	    "expect memory chip=650 row=7 data=0x1020\n"
	    "expect memory chip=1023 row=7 data=0x8001\n"
	    "nop\n"
	    "expect sense global=2\n"
	    "init chip chip=520 global-enable=0\n"
	    "init chip chip=500 global-enable=1\n"
	    "store flagw=zero we-cntl=hi-lo addr=8\n"
	    "nop\n"
	    "expect sense global=1\n");
}

/*
 * Read data at two and three words after a READ, with the word held
 * between READs (inference read-data-timing) [ARC61 tape 2, cm-optional
 * cmis/uc/f6101/mi-read-write.lisp].
 */
static void
test_read_data_latency(test_context_t *context)
{
	RUN(context, MACHINE_32
	    "init memory chip=1 row=5 data=0xbeef\n"
	    "init memory chip=0 row=6 data=0x1234\n"
	    "expect sense read=0\n"
	    "read addr=5 chip-select=1\n"
	    "expect sense read=0\n"
	    "nop\n"
	    "expect sense read=0xbeef\n"
	    "nop\n"
	    "expect sense read=0xbeef\n"
	    "read addr=6 chip-select=0\n"
	    "expect sense read=0xbeef\n"
	    "nop\n"
	    "expect sense read=0x1234\n"
	    "repeat 5 nop\n"
	    "expect sense read=0x1234\n"
	    "expect inference read-data-timing\n");
	/*
	 * READ drives the corrected word (read-data-corrected): 0x0101
	 * stored with E(0x0100) = 0x01 has data bit 0 wrong.
	 */
	RUN(context, MACHINE_32
	    "init memory chip=0 row=1 data=0x0101 check=0x01\n"
	    "read addr=1 chip-select=0\n"
	    "nop\n"
	    "nop\n"
	    "expect sense read=0x0100\n"
	    "expect inference read-data-corrected\n");
}

/*
 * With the router unmodeled, LOADA and STORE run with their router
 * actions skipped, while a flag 6 read, a RUG access of a router register
 * and ROUTE stop. The STORE, with COND clear, writes back the C latch the
 * LOADA loaded [BETA p. 8].
 */
static void
test_router_unmodeled(test_context_t *context)
{
	RUN(context, MACHINE_32
	    "init memory chip=0 row=0 data=0x8001\n"
	    "loada\n"
	    "store flagw=zero we-cntl=hi-lo addr=1\n"
	    "expect plane a chip=0 value=0x8001\n"
	    "expect memory chip=0 row=1 data=0x8001\n");
	RUN(context, MACHINE_32
	    "loada flagr=6\n"
	    "expect stop part-unmodeled\n");
	RUN(context, MACHINE_32
	    "rug-r-a reg=empty-p\n"
	    "expect stop part-unmodeled\n");
	RUN(context, MACHINE_32
	    "route cycle=1\n"
	    "expect stop part-unmodeled\n");
	RUN(context, MACHINE_32
	    "init chip chip=1 wds=19\n"
	    "loada bsel=1\n"
	    "expect stop part-unmodeled\n");
}

/*
 * The machine line's part keys build the parts they name
 * (design-array.md 5.8): with the router and the cube wires modeled, a
 * RUG read of a router register and a quiet ROUTE run, and a code 2
 * transfer moves chip 0's R[0] into chip 1's cube-in; with the matrix
 * board unmodeled, a LOADI to board 0's bus-parity clear stops where
 * the default, modeled board takes it. RUN replays each run's text
 * trace, so these also check that the trace's machine line carries the
 * parts: a trace without matrix-board unmodeled replays without the stop.
 */
static void
test_machine_part_keys(test_context_t *context)
{
	RUN(context, HEADER "machine processors 32 memory-bits 64 chip beta "
	    "router modeled cube-wires modeled\n"
	    "rug-r-a reg=empty-p\n"
	    "route cycle=2 check=3\n"
	    "init chip chip=0 wds=18 wdr=18\n"
	    "init chip chip=1 wds=18 wdr=18\n"
	    "init plane r chip=0 value=0x0001\n"
	    "nop cube-cntl=2\n"
	    "expect plane a chip=0 value=0x0000\n"
	    "expect plane cube-in chip=1 value=0x0001\n");
	RUN(context, MACHINE_32
	    "loadi chip-select=0x1002\n"
	    "expect counter cycle=1\n");
	RUN(context, HEADER "machine processors 32 memory-bits 64 chip beta "
	    "matrix-board unmodeled\n"
	    "loadi chip-select=0x1002\n"
	    "expect stop part-unmodeled\n");
}

/*
 * The cube controls with the cube wires unmodeled (design-array 6.9).
 * Codes in which chips only send, with no chip latching, drive nothing
 * and record only the cube decoder's cube-cntl-pins (design-router.md
 * 6.2); in particular no cube-chip-parity, which only a drive records.
 * Codes in which some chips latch stop as part-unmodeled. They stop so even in
 * a RUG-CUBE, whose own latch conflict (latchr-conflict, BETA p. 7)
 * would also stop it: the part-unmodeled stop comes first.
 */
static void
test_cube_controls_unmodeled(test_context_t *context)
{
	RUN(context, MACHINE_32
	    "nop cube-cntl=1\n"
	    "nop cube-cntl=4\n"
	    "expect counter cycle=2\n"
	    "expect inferences cube-cntl-pins\n");
	for (int code = 2; code <= 7; code++) {
		static const char *const programs[] = {
			MACHINE_32 "nop cube-cntl=2\n"
			    "expect stop part-unmodeled\n",
			MACHINE_32 "nop cube-cntl=3\n"
			    "expect stop part-unmodeled\n",
			NULL,
			MACHINE_32 "nop cube-cntl=5\n"
			    "expect stop part-unmodeled\n",
			MACHINE_32 "nop cube-cntl=6\n"
			    "expect stop part-unmodeled\n",
			MACHINE_32 "nop cube-cntl=7\n"
			    "expect stop part-unmodeled\n",
		};

		if (programs[code - 2] != NULL)
			RUN(context, programs[code - 2]);
	}
	RUN(context, MACHINE_32
	    "rug-cube cube-cntl=2\n"
	    "expect stop part-unmodeled\n");
}

/*
 * memory-address-alias is recorded only by a cycle that touches memory
 * at an address above the size (section 5.5).
 */
static void
test_address_alias(test_context_t *context)
{
	RUN(context, MACHINE_32
	    "init written memory row=0 value=1\n"
	    "repeat 2 nop addr=64\n"
	    "expect inferences none\n"
	    "init memory chip=0 row=0 data=0x4321\n"
	    "loada addr=64\n"
	    "expect plane a chip=0 value=0x4321\n"
	    "expect inference memory-address-alias\n");
}

/*
 * Written bits: a restore of one chip's flag leaves the plane unwritten,
 * and a LOADA reading it records power-up-zero; init written clears the
 * record. A STORE with COND set everywhere writes the plane.
 */
#define WRITTEN_FOR_LOADA						\
	"init written memory row=0 value=1\n"				\
	"init written chip parity-p value=1\n"				\
	"init written chip error-enable value=1\n"			\
	"init written chip signal-all-errors value=1\n"

static void
test_written_bits(test_context_t *context)
{
	run_program(context, __FILE__, __LINE__, MACHINE_32
	    WRITTEN_FOR_LOADA
	    "init plane flag0 chip=0 value=0xffff\n"
	    "loada flagr=carry\n"
	    "expect stop strict-inference\n", true);
	run_program(context, __FILE__, __LINE__, MACHINE_32
	    WRITTEN_FOR_LOADA
	    "init plane flag0 chip=0 value=0xffff\n"
	    "init written plane flag0 value=1\n"
	    "loada flagr=carry\n"
	    "expect plane f chip=0 value=0xffff\n"
	    "expect inferences none\n", true);
	RUN(context, MACHINE_32
	    "expect written plane flag0 value=0\n"
	    "loadb cond=zero inv=1\n"
	    "store flagw=carry\n"
	    "expect written plane flag0 value=1\n"
	    "expect written plane cond value=1\n"
	    "expect written memory row=0 value=0\n");
	/* COND clear in one processor: the plane stays unwritten. */
	RUN(context, MACHINE_32
	    "init plane flag1 chip=1 value=0x7fff\n"
	    "init plane flag1 chip=0 value=0xffff\n"
	    "loadb cond=context\n"
	    "store flagw=carry\n"
	    "expect written plane flag0 value=0\n"
	    "store flagw=carry we-cntl=hi-lo addr=9\n"
	    "expect written memory row=9 value=1\n");
	/* A write of one half leaves the row unwritten (partial-write). */
	RUN(context, MACHINE_32
	    "store we-cntl=lo-on-odd addr=3 odd=1\n"
	    "expect written memory row=3 value=0\n"
	    "expect inference partial-write\n");
}

/*
 * Written bits at 96 processors, whose second and last word holds only
 * 32 processors: a STORE to flag 0 covers the plane only when COND is 1
 * in every processor of the section, and a LOADA of flag 0 then records
 * power-up-zero exactly when the STORE left the plane unwritten. COND is
 * cleared in one processor at a time: the section's first, its last, at
 * the top of the partial last word, and processor 63, the top bit of the
 * full word before it, which a reduction that masked every word as it
 * masks the last would miss.
 *
 * Each case runs a STORE that writes no memory, and one that writes both
 * halves of a row, which a step alone stages in the STORE's own pass. The
 * row takes what the chips drive [BETA pp. 8, 19]: with ALU-sum 0xf0 the
 * sum is A, which the flippers at the identity pass, where COND is 1, and
 * C where COND is 0, so each cleared processor shows in the row as its C
 * bit.
 */
static void
test_written_bits_partial_word(test_context_t *context)
{
	static const struct {
		const char	*name;
		int		 cleared;	/* processor with COND 0; -1 */
	} cases[] = {
		{ "COND 1 everywhere", -1 },
		{ "COND 0 in the first processor", 0 },
		{ "COND 0 in processor 63", 63 },
		{ "COND 0 in the last processor", 95 },
	};
	static const char *const stores[] = {
		"no memory write",
		"a write of both halves",
	};
	static const uint16_t a[96 / 16] = { 0, 0x8421, 0, 0, 0, 0 };
	static const uint16_t c[96 / 16] = {
		0x00ff, 0, 0, 0x8000, 0, 0xffff
	};
	test_context_t labelled;
	char name[160];

	for (size_t i = 0; i < CM2_NITEMS(cases) * CM2_NITEMS(stores); i++) {
		int cleared = cases[i / CM2_NITEMS(stores)].cleared;
		bool writes = i % CM2_NITEMS(stores) == 1;
		bool covered = cleared < 0;
		uint16_t cond[96 / 16];
		char text[2048];
		size_t length;

		length = (size_t)snprintf(text, sizeof(text), "%s",
		    HEADER "machine processors 96 memory-bits 64 chip beta\n"
		    "init written all\n"
		    "init written plane flag0 value=0\n"
		    "init written memory row=5 value=0\n");
		for (uint32_t chip = 0; chip < CM2_NITEMS(cond); chip++) {
			cond[chip] = 0xffff;
			if (!covered && (uint32_t)cleared / 16 == chip)
				cond[chip] = (uint16_t)(cond[chip] &
				    ~(1U << (cleared % 16)));
			length += (size_t)snprintf(text + length,
			    sizeof(text) - length,
			    "init plane flag1 chip=%u value=0x%04x\n"
			    "init plane a chip=%u value=0x%04x\n"
			    "init plane c chip=%u value=0x%04x\n",
			    chip, cond[chip], chip, a[chip], chip, c[chip]);
		}
		length += (size_t)snprintf(text + length,
		    sizeof(text) - length,
		    "loadb cond=context alus=0xf0\n"
		    "store flagw=carry%s\n"
		    "expect written plane flag0 value=%d\n",
		    writes ? " we-cntl=hi-lo addr=5" : "", covered ? 1 : 0);
		for (uint32_t chip = 0; writes && chip < CM2_NITEMS(cond);
		    chip++) {
			length += (size_t)snprintf(text + length,
			    sizeof(text) - length,
			    "expect memory chip=%u row=5 data=0x%04x\n", chip,
			    (cond[chip] & a[chip]) | (~cond[chip] & c[chip]));
		}
		(void)snprintf(text + length, sizeof(text) - length,
		    "expect written memory row=5 value=%d\n"
		    "expect inferences none\n"
		    "loada flagr=carry\n"
		    "expect inferences %s\n", writes ? 1 : 0,
		    covered ? "none" : "power-up-zero");
		/* A failure names its case. */
		labelled = *context;
		(void)snprintf(name, sizeof(name), "%s, %s, %s",
		    context->case_name, cases[i / CM2_NITEMS(stores)].name,
		    stores[i % CM2_NITEMS(stores)]);
		labelled.case_name = name;
		RUN(&labelled, text);
		context->failures = labelled.failures;
	}
}

/*
 * A STORE that writes flag 4 or 5 changes no flag and records
 * reserved-flag-write. BETA marks the two flags not writable and leaves
 * the effect of a write undefined [BETA p. 5]. TMC's 1991 chip test
 * writes all ones, then all zeros, into flags 4 to 7 with a load, load,
 * store whose COND is 1 everywhere, and after each write requires flags
 * 0 to 3 to hold what they held, giving flags 4 to 7 no expected value
 * and never reading them [ARC61 tape 2, cm-optional
 * diagnostics/chip/f6102/contract-flagtest.sbin4, CONTRACT-FLAGTEST-PARALLEL
 * and CHECK-FLAGS-PARALLEL; paris/hardware/common/f6101/
 * common-ucode-interface.lisp, TEST-LOAD-LOAD-STORE]. The 6.1.04
 * microcode's PHYSICAL-OFFCHIP-SWAP-ALWAYS writes them the same way
 * (research survey 61). The program follows the chip test: the carry
 * table 0xFF, then 0x00, with each flag 0-3 holding a distinct pattern.
 */
static void
test_reserved_flag_write(test_context_t *context)
{
	RUN(context, MACHINE_32
	    "init plane flag0 chip=0 value=0x00ff\n"
	    "init plane flag1 chip=0 value=0x0f0f\n"
	    "init plane flag2 chip=0 value=0x3333\n"
	    "init plane flag3 chip=0 value=0x5555\n"
	    "init plane flag0 chip=1 value=0xff00\n"
	    "init plane flag3 chip=1 value=0xaaaa\n"
	    "loadb cond=zero inv=1 alus=0xaa\n"
	    "loada flagr=zero aluc=0xff\n"
	    "store flagw=flag4\n"
	    "expect plane flag0 chip=0 value=0x00ff\n"
	    "expect plane flag1 chip=0 value=0x0f0f\n"
	    "expect plane flag2 chip=0 value=0x3333\n"
	    "expect plane flag3 chip=0 value=0x5555\n"
	    "expect plane flag0 chip=1 value=0xff00\n"
	    "expect plane flag3 chip=1 value=0xaaaa\n"
	    "store flagw=flag5\n"
	    "loada flagr=zero aluc=0x00\n"
	    "store flagw=flag4\n"
	    "store flagw=flag5\n"
	    "expect plane flag0 chip=0 value=0x00ff\n"
	    "expect plane flag1 chip=0 value=0x0f0f\n"
	    "expect plane flag2 chip=0 value=0x3333\n"
	    "expect plane flag3 chip=0 value=0x5555\n"
	    "expect plane flag0 chip=1 value=0xff00\n"
	    "expect plane flag3 chip=1 value=0xaaaa\n");
	/*
	 * Otherwise the write is one of flag 7: REQUEST (flag 6) keeps its
	 * value, and the global latch, the global line and cube-select take
	 * what a flag-7 STORE gives them. The two runs share every line but
	 * the STORE's flag.
	 */
#define AS_FLAG_7_SETUP							\
	"init plane flag6 chip=0 value=0x1234\n"			\
	"init plane flag6 chip=1 value=0xfedc\n"			\
	"init chip chip=1 global-enable=1 cube-sel-xor=5\n"		\
	"loadb cond=zero inv=1 alus=0xaa\n"				\
	"loada flagr=zero aluc=0xff\n"
#define AS_FLAG_7_EXPECT						\
	"expect plane flag6 chip=0 value=0x1234\n"			\
	"expect plane flag6 chip=1 value=0xfedc\n"			\
	"expect chip chip=0 global-latch=0 cube-select=3\n"		\
	"expect chip chip=1 global-latch=0 cube-select=6\n"		\
	"nop\n"								\
	"expect sense global=1\n"
	RUN(context, MACHINE_32 AS_FLAG_7_SETUP
	    "store flagw=flag4 cube=3\n"
	    AS_FLAG_7_EXPECT);
	RUN(context, MACHINE_32 AS_FLAG_7_SETUP
	    "store flagw=zero cube=3\n"
	    AS_FLAG_7_EXPECT);
#undef AS_FLAG_7_SETUP
#undef AS_FLAG_7_EXPECT
	/* The write records the inference; the same write of flag 7 not. */
	RUN(context, MACHINE_32
	    "init written all\n"
	    "loadb cond=zero inv=1 alus=0xaa\n"
	    "loada flagr=zero aluc=0xff\n"
	    "store flagw=flag5\n"
	    "expect inferences reserved-flag-write\n");
	RUN(context, MACHINE_32
	    "init written all\n"
	    "loadb cond=zero inv=1 alus=0xaa\n"
	    "loada flagr=zero aluc=0xff\n"
	    "store flagw=zero\n"
	    "expect inferences none\n");
}

/* A bundle stopped at decode in one section stops the whole bundle. */
static void
test_section_decode_stop(test_context_t *context)
{
	RUN(context, MACHINE_4X1024
	    "loada flagr.2=flag4\n"
	    "expect stop reserved-flag\n"
	    "expect counter cycle=0\n");
}

/* The header, the bytes, and the order of the opening lines. */
static void
test_parser_refusals_framing(test_context_t *context)
{
	REFUSED(context, "", 1, "the program is empty");
	REFUSED(context, "cm2-array-test 2\n", 1, "cm2-array-test 1");
	REFUSED(context, "cm2-array-test\t1\n", 1, "cm2-array-test 1");
	REFUSED(context, "cm2-array-test 1 # a comment\n", 1,
	    "cm2-array-test 1");
	REFUSED(context, " cm2-array-test 1\n", 1, "cm2-array-test 1");
	REFUSED(context, MACHINE_32 "nop\r\n", 3, "byte 0x0d");
	REFUSED(context, MACHINE_32 "nop # caf\xc3\xa9\n", 3, "byte 0xc3");
	REFUSED(context, MACHINE_32 "nop\x01\n", 3, "byte 0x01");
	REFUSED(context, MACHINE_32 "nop", 3, "no line end");
	REFUSED(context, HEADER "nop\n", 2, "machine line");
	REFUSED(context, HEADER "cite BETA p. 5\n"
	    "machine processors 32 memory-bits 64 chip beta\n", 2,
	    "machine line");
	REFUSED(context, MACHINE_32
	    "machine processors 32 memory-bits 64 chip beta\n", 3,
	    "second machine");
	REFUSED(context, MACHINE_32 "cite\n", 3, "cite takes");
	REFUSED(context, MACHINE_32 "cite # BETA p. 5\n", 3, "cite takes");
	REFUSED(context, MACHINE_32 "strict on\nstrict off\n", 4,
	    "strict given twice");
	REFUSED(context, MACHINE_32 "nop\nstrict on\n", 4,
	    "strict comes before");
	REFUSED(context, HEADER "machine processors 32 memory-bits 2097152 "
	    "chip beta\n", 2, "power of two from 64 to 1048576");
	REFUSED(context, HEADER "machine foo bar\n", 2,
	    "unknown machine key 'foo'");
	REFUSED(context, HEADER "machine processors\n", 2,
	    "key and value pairs");
	/* The chip kind is part of the machine's identity: no default. */
	REFUSED(context, HEADER "machine processors 32 memory-bits 64\n", 2,
	    "machine needs processors, memory-bits and chip");
	/* TMC's name for the Beta is refused; cm2 has no alias. */
	REFUSED(context, HEADER "machine processors 32 memory-bits 64 "
	    "chip eunuch\n", 2, "unknown chip kind 'eunuch'");
	/* The part keys name only parts the runner can build. */
	REFUSED(context, HEADER "machine processors 32 memory-bits 64 "
	    "chip beta router modeled\n", 2, "part cube-wires: router and "
	    "cube-wires are modeled together, by one model");
	REFUSED(context, HEADER "machine processors 32 memory-bits 64 "
	    "chip beta cube-wires modeled\n", 2, "part router: router and "
	    "cube-wires are modeled together, by one model");
	REFUSED(context, HEADER "machine processors 32 memory-bits 64 "
	    "chip beta direct-path modeled\n", 2,
	    "part direct-path: the test runner has no model of it");
	/* Every machine has these parts, as the array requires. */
	REFUSED(context, HEADER "machine processors 32 memory-bits 64 "
	    "chip beta router absent\n", 2, "part router: every machine has "
	    "one");
	REFUSED(context, HEADER "machine processors 32 memory-bits 64 "
	    "chip beta cube-wires absent\n", 2, "part cube-wires: every "
	    "machine has one");
	REFUSED(context, HEADER "machine processors 32 memory-bits 64 "
	    "chip beta matrix-board absent\n", 2, "part matrix-board: every "
	    "machine has one");
	REFUSED(context, HEADER "machine processors 32 memory-bits 64 "
	    "chip beta direct-path absent\n", 2, "part direct-path: every "
	    "machine has one");
	REFUSED(context, HEADER "machine processors 32 memory-bits 64 "
	    "chip beta router sometimes\n", 2,
	    "router takes absent, unmodeled or modeled, not 'sometimes'");
	REFUSED(context, HEADER "machine processors 32 memory-bits 64 "
	    "chip beta router unmodeled router absent\n", 2,
	    "router given twice");
	/* SPRINT's key takes its variant, not a state. */
	REFUSED(context, HEADER "machine processors 32 memory-bits 64 "
	    "chip beta sprint modeled\n", 2, "sprint takes no value "
	    "'modeled'");
	ACCEPTED(context, MACHINE_32 "cite BETA p. 5 # a comment\n");
	ACCEPTED(context, MACHINE_32 "strict off\nnop\n");
}

/* Names, values, widths and the order of statements. */
static void
test_parser_refusals_statements(test_context_t *context)
{
	REFUSED(context, MACHINE_32 "loada aluc=0x100\n", 3,
	    "not a number of 8 bits");
	REFUSED(context, MACHINE_32 "loada bogus=1\n", 3, "takes no field");
	REFUSED(context, MACHINE_32 "frobnicate\n", 3,
	    "unknown statement or opcode");
	REFUSED(context, MACHINE_32 "loada addr=1 addr=2\n", 3,
	    "given twice");
	REFUSED(context, MACHINE_32 "loada flagr.1=carry\n", 3,
	    "section 1 is beyond");
	REFUSED(context, MACHINE_4X1024 "loada flagr.1=carry flagr=test\n",
	    3, "'flagr' without a section suffix follows");
	REFUSED(context, MACHINE_32 "nop enc=cm-parity-error enc=latch-led\n",
	    3, "two ENC-FLD-A codes");
	REFUSED(context, MACHINE_32 "nop enc=no-such-code\n", 3,
	    "unknown enc code");
	REFUSED(context, MACHINE_32 "init memory chip=2 row=0 data=0\n", 3,
	    "chip 2");
	REFUSED(context, MACHINE_32 "init memory chip=0 row=64 data=0\n", 3,
	    "row 64");
	REFUSED(context, MACHINE_32 "init chip chip=0 serial-number=1\n", 3,
	    "read-only");
	REFUSED(context, MACHINE_32
	    "init counter cycle=18446744073709551616\n", 3,
	    "not a number of 64 bits");
	REFUSED(context, MACHINE_32 "init counter cycle=0x7ffffffffc000000\n",
	    3, "counter cycle");
	ACCEPTED(context, MACHINE_32 "init counter cycle=0x7ffffffffbffffff\n");
	REFUSED(context, MACHINE_32 "repeat 0 nop\n", 3, "repeat takes");
	REFUSED(context, MACHINE_32 "repeat 1048577 nop\n", 3, "repeat takes");
	REFUSED(context, MACHINE_32 "expect stop no-such-stop\n", 3,
	    "unknown stop reason");
	REFUSED(context, MACHINE_32 "expect inference nonsense\n", 3,
	    "unknown inference");
	REFUSED(context, MACHINE_32 "expect sense section=0\n", 3,
	    "names no output");
	REFUSED(context, MACHINE_32 "expect sense global=2\n", 3,
	    "not a number of 1 bits");
	REFUSED(context, MACHINE_32 "expect sense error=2\n", 3,
	    "not a number of 1 bits");
	REFUSED(context, MACHINE_32 "expect sense halt=2\n", 3,
	    "not a number of 1 bits");
	ACCEPTED(context, HEADER "machine processors 32768 memory-bits 64 "
	    "sections 2 chip beta\nexpect sense section=1 global=3 "
	    "error=3\n");
	REFUSED(context, MACHINE_32 "expect pipeline entry=0 global=1\n", 3,
	    "section= is required");
	REFUSED(context, MACHINE_4X1024 "expect sense global=0\n", 3,
	    "section= is required");
	ACCEPTED(context, MACHINE_32 "expect sense global=0\n");
	REFUSED(context, MACHINE_4X1024 "init pipeline section=0 entry=0 "
	    "global=2\n", 3, "not a number of 1 bits");
	ACCEPTED(context, HEADER "machine processors 32768 memory-bits 64 "
	    "sections 2 chip beta\ninit pipeline section=1 entry=0 "
	    "global=3 error=3\n");
	REFUSED(context, MACHINE_32 "expect stop reserved-flag\nnop\n", 4,
	    "only expect and init inference statements");
	REFUSED(context, MACHINE_32 "expect stop reserved-flag\n"
	    "init memory chip=0 row=0 data=1\n", 4,
	    "only expect and init inference statements");
	/* A run's entries recorded after its stop follow the stop. */
	ACCEPTED(context, MACHINE_32 "loada flagr=flag4\n"
	    "expect stop reserved-flag\n"
	    "init inference partial-write cycle=0\n"
	    "expect inference partial-write\n");
}

/*
 * A bundle line's clocked= (design-array.md 5.8): a mask of one to all of
 * the machine's sections, without a suffix and at most once; a section
 * suffix must name a clocked section, and every bundle of a period
 * clocks the same sections. Each named bit of the inference masks has a
 * name of one bit.
 */
static void
test_parser_clocked(test_context_t *context)
{
	ACCEPTED(context, MACHINE_4X1024
	    "loada clocked=5 aluc=0x11 aluc.2=0x22\n");
	REFUSED(context, MACHINE_4X1024 "nop clocked=0\n", 3,
	    "clocked is a mask of 1 to all of the machine's 4 sections");
	REFUSED(context, MACHINE_4X1024 "nop clocked=16\n", 3,
	    "clocked is a mask of 1 to all of the machine's 4 sections");
	REFUSED(context, MACHINE_32 "nop clocked=2\n", 3,
	    "clocked is a mask of 1 to all of the machine's 1 sections");
	REFUSED(context, MACHINE_4X1024 "nop clocked.1=1\n", 3,
	    "clocked takes no section suffix");
	REFUSED(context, MACHINE_4X1024 "nop clocked=1 clocked=1\n", 3,
	    "clocked given twice");
	REFUSED(context, MACHINE_4X1024 "loada clocked=5 aluc.1=0x22\n", 3,
	    "section 1 is outside the bundle's clocked mask 5");
	ACCEPTED(context, MACHINE_4X1024 "repeat 2 period=2\n"
	    "nop clocked=3\nnop clocked=3\n");
	REFUSED(context, MACHINE_4X1024 "repeat 2 period=2\n"
	    "nop clocked=3\nnop\n", 5,
	    "every bundle of a period has the same clocked mask");
	ACCEPTED(context, MACHINE_32 "nop provenance-maddr=1 "
	    "inferred-instr-route-odd=1 seq-marks-seq-start-at-zero=1 "
	    "seq-marks-halted-section-unclocked=1\n");
	REFUSED(context, MACHINE_32 "nop provenance-alu-byte=2\n", 3,
	    "'provenance-alu-byte': '2' is not a number of 1 bits");
}

/*
 * A halt sample holds one bit per sense line: in a section of 16,384
 * processors, chip 512 of half 1 sets bit 1 alone. In a machine of four
 * sections, the line stays pending in a section the later bundles do not
 * clock, and ages out of one they do.
 */
static void
test_halt_sample_sections(test_context_t *context)
{
	RUN(context, HEADER
	    "machine processors 16384 memory-bits 64 chip beta\n"
	    "init written all\n"
	    "init chip chip=512 error-enable=1\n"
	    "rug-w-a reg=illegal-30\n"
	    "expect sense halt=0x2\n"
	    "expect inferences halted-section-unclocked\n");
	RUN(context, MACHINE_4X1024
	    "init written all\n"
	    "init chip chip=0 error-enable=1\n"
	    "init chip chip=64 error-enable=1\n"
	    "rug-w-a reg=illegal-30\n"
	    "repeat 3 nop clocked=1\n"
	    "expect sense section=0 halt=0\n"
	    "expect sense section=1 halt=1\n"
	    "nop clocked=2\n"
	    "nop clocked=2\n"
	    "expect sense section=1 halt=1\n"
	    "nop clocked=2\n"
	    "expect sense section=1 halt=0\n");
}

/*
 * A bundle steps only the sections it clocks: the others keep their
 * latches and their count of clocked bundles, by repeats too; a clocked
 * record's mark bit records its inference.
 */
static void
test_run_clocked(test_context_t *context)
{
	RUN(context, MACHINE_4X1024
	    "loada clocked=5 aluc=0x11 aluc.2=0x22\n"
	    "expect machine section=0 alu-carry=0x11\n"
	    "expect machine section=1 alu-carry=0x00\n"
	    "expect machine section=2 alu-carry=0x22\n"
	    "expect machine section=3 alu-carry=0x00\n"
	    "expect pipeline section=1 clocked=0\n"
	    "expect pipeline section=2 clocked=1\n"
	    "repeat 3 period=2\n"
	    "nop clocked=2\n"
	    "nop clocked=2\n"
	    "expect pipeline section=1 clocked=6\n"
	    "expect pipeline section=2 clocked=1\n"
	    "expect counter cycle=7\n"
	    "nop clocked=8 seq-marks-seq-start-at-zero=1\n"
	    "expect inference seq-start-at-zero\n");
}

/*
 * A sample sees the section's own last three clocked bundles
 * (design-array.md 5.6, 6.10): section 1's READ stays its bundle M-2
 * while bundles clocking section 0 alone pass, and section 0's read
 * sample never sees it. An error chip 64 raises in section 1 stays
 * pending until section 1's next clocked bundle records it, and its
 * line reaches the error sample at section 1's own latency of 3.
 */
static void
test_sense_own_bundles(test_context_t *context)
{
	RUN(context, MACHINE_4X1024
	    "init memory chip=67 row=5 data=0x1067\n"
	    "read clocked=2 addr=5 chip-select=131\n"
	    "nop clocked=2\n"
	    "repeat 5 nop clocked=1\n"
	    "expect sense section=1 read=0x1067\n"
	    "expect sense section=0 read=0\n"
	    "nop clocked=2\n"
	    "expect sense section=1 read=0x1067\n"
	    "nop clocked=2\n"
	    "expect pipeline section=1 rdata=0x1067\n");
	RUN(context, MACHINE_4X1024
	    "init chip chip=64 error-enable=1\n"
	    "rug-w-a clocked=2 reg=illegal-30\n"
	    "repeat 3 nop clocked=1\n"
	    "expect chip chip=64 pending-codes=0x20 error-code=0\n"
	    "expect sense section=1 error=0\n"
	    "nop clocked=2\n"
	    "expect chip chip=64 pending-codes=0 error-code=0x20\n"
	    "expect sense section=1 error=0\n"
	    "nop clocked=2\n"
	    "expect sense section=1 error=1\n"
	    "repeat 4 nop clocked=1\n"
	    "expect sense section=1 error=1\n"
	    "nop clocked=2\n"
	    "expect sense section=1 error=0\n");
}

/*
 * repeat N period=P takes P from 2 to 32 and nothing after it, then
 * exactly P bundle lines: any other statement, an empty line or a line
 * holding only a comment refuses the program at that line, and so does
 * the end of the text before the period is complete. A period's bundles
 * count against the program's 2^26.
 */
static void
test_parser_periods(test_context_t *context)
{
	static char text[4096];
	size_t length;

	ACCEPTED(context, MACHINE_32 "repeat 3 period=2\n"
	    "nop addr=1\n"
	    "loada addr=2\t# the second bundle\n"
	    "nop\n");
	ACCEPTED(context, MACHINE_32 "repeat 1 period=32\n"
	    "nop\nnop\nnop\nnop\nnop\nnop\nnop\nnop\n"
	    "nop\nnop\nnop\nnop\nnop\nnop\nnop\nnop\n"
	    "nop\nnop\nnop\nnop\nnop\nnop\nnop\nnop\n"
	    "nop\nnop\nnop\nnop\nnop\nnop\nnop\nnop\n");
	REFUSED(context, MACHINE_32 "repeat 3 period=1\nnop\n", 3,
	    "period is a number of bundles from 2 to 32");
	REFUSED(context, MACHINE_32 "repeat 3 period=33\nnop\n", 3,
	    "period is a number of bundles from 2 to 32");
	REFUSED(context, MACHINE_32 "repeat 3 period=two\nnop\n", 3,
	    "period is a number of bundles from 2 to 32");
	REFUSED(context, MACHINE_32 "repeat 3 perod=2\nnop\nnop\n", 3,
	    "repeat takes a bundle or period=, not 'perod'");
	REFUSED(context, MACHINE_32 "repeat 3 period=2 nop\nnop\nnop\n", 3,
	    "takes nothing more");
	REFUSED(context, MACHINE_32 "repeat 0 period=2\nnop\nnop\n", 3,
	    "count from 1 to 1048576");
	REFUSED(context, MACHINE_32 "repeat 3 period=2\nnop\n\nnop\n", 5,
	    "needs 1 more of its 2 bundle lines");
	REFUSED(context, MACHINE_32 "repeat 3 period=2\n# a comment\nnop\n"
	    "nop\n", 4, "needs 2 more of its 2 bundle lines");
	REFUSED(context, MACHINE_32 "repeat 3 period=2\nnop\n"
	    "expect counter cycle=0\n", 5, "not a bundle line");
	REFUSED(context, MACHINE_32 "repeat 3 period=2\nnop\nrepeat 2 nop\n",
	    5, "not a bundle line");
	REFUSED(context, MACHINE_32 "repeat 3 period=3\nnop\nnop\n", 5,
	    "ends before the period of the repeat on line 3 has its 3 "
	    "bundle lines");
	REFUSED(context, MACHINE_32 "repeat 3 period=2\nnop\nnop flagr=1\n",
	    5, "nop takes no field 'flagr'");

	/* 2 x 2^20 copies of 32 bundles are 2^26; one more is too many. */
	length = (size_t)snprintf(text, sizeof(text), MACHINE_32);
	for (int r = 0; r < 2; r++) {
		length += (size_t)snprintf(text + length,
		    sizeof(text) - length, "repeat 1048576 period=32\n");
		for (int b = 0; b < 32; b++)
			length += (size_t)snprintf(text + length,
			    sizeof(text) - length, "nop\n");
	}
	ACCEPTED(context, text);
	(void)snprintf(text + length, sizeof(text) - length, "nop\n");
	REFUSED(context, text, 69, "more than 2^26 bundles");
}

/*
 * A repeat of a period runs its bundles in order, count times: two
 * LOADI and RUG-R-C pairs write two rows, and an idle period of three
 * NOPs advances the cycle count by 3000 and records nothing. A NOP at an
 * address above a 64-bit memory records nothing either, since it touches
 * no memory; a LOADA there records memory-address-alias.
 */
static void
test_run_periods(test_context_t *context)
{
	RUN(context, MACHINE_32
	    "repeat 2 period=4\n"
	    "loadi addr=3 data=0x00f0\n"
	    "rug-r-c reg=flip0 addr=3 we-cntl=hi-lo\n"
	    "loadi addr=4 data=0x0f00\n"
	    "rug-r-c reg=flip0 addr=4 we-cntl=hi-lo\n"
	    "expect memory chip=0 row=3 data=0x00f0\n"
	    "expect memory chip=1 row=4 data=0x0f00\n"
	    "expect counter cycle=8\n");
	RUN(context, MACHINE_32
	    "repeat 1000 period=3\n"
	    "nop\n"
	    "nop addr=5\n"
	    "raw opcode=0 instr=0xffff\n"
	    "expect counter cycle=3000\n"
	    "expect inferences none\n");
	RUN(context, MACHINE_32
	    "repeat 2 nop addr=64\n"
	    "expect inferences none\n"
	    "loada addr=64\n"
	    "expect inference memory-address-alias\n");
}

/*
 * The limits, each at its edge: a line of CM2_TESTPROG_MAX_LINE bytes and
 * one more, CM2_TESTPROG_MAX_TOKENS tokens and one more, 2^26 and
 * 2^26 + 1 bundles, and a text over 1 MiB.
 */
static void
test_parser_limits(test_context_t *context)
{
	static char text[CM2_TESTPROG_MAX_BYTES + 2];
	char message[64];
	size_t length;

	length = (size_t)snprintf(text, sizeof(text), MACHINE_32 "cite ");
	memset(text + length, 'x', CM2_TESTPROG_MAX_LINE - 5);
	length += CM2_TESTPROG_MAX_LINE - 5;
	text[length] = '\n';
	text[length + 1] = '\0';
	ACCEPTED(context, text);
	memmove(text + length + 1, text + length, 2);
	text[length] = 'x';
	(void)snprintf(message, sizeof(message), "longer than %u bytes",
	    CM2_TESTPROG_MAX_LINE);
	REFUSED(context, text, 3, message);

	length = (size_t)snprintf(text, sizeof(text), MACHINE_32 "cite");
	for (int t = 1; t < CM2_TESTPROG_MAX_TOKENS; t++)
		length += (size_t)snprintf(text + length,
		    sizeof(text) - length, " a");
	(void)snprintf(text + length, sizeof(text) - length, "\n");
	ACCEPTED(context, text);
	(void)snprintf(text + length, sizeof(text) - length, " a\n");
	(void)snprintf(message, sizeof(message), "more than %u tokens",
	    CM2_TESTPROG_MAX_TOKENS);
	REFUSED(context, text, 3, message);

	length = (size_t)snprintf(text, sizeof(text), MACHINE_32);
	for (int r = 0; r < 64; r++)
		length += (size_t)snprintf(text + length,
		    sizeof(text) - length, "repeat 1048576 nop\n");
	ACCEPTED(context, text);
	(void)snprintf(text + length, sizeof(text) - length, "nop\n");
	REFUSED(context, text, 67, "more than 2^26 bundles");

	length = (size_t)snprintf(text, sizeof(text), MACHINE_32);
	while (length < CM2_TESTPROG_MAX_BYTES + 1)
		text[length++] = '\n';
	check_refused(context, __FILE__, __LINE__, text, length, 0,
	    "more than the 1048576-byte limit");
}

/*
 * The largest cycle count a program may set leaves room for every bundle
 * a program can issue, so its bundles never reach 2^63.
 */
static void
test_counter_limit(test_context_t *context)
{
	RUN(context, MACHINE_32
	    "init counter cycle=0x7ffffffffbffffff\n"
	    "repeat 2 nop\n"
	    "loada addr=1\n"
	    "expect counter cycle=0x7ffffffffc000002\n");
}

/* Run a program differentially with max_bundles; it must execute that many. */
static void
run_bounded(test_context_t *context, int line, const char *text,
    uint64_t max_bundles)
{
	program_site_t site = { context, __FILE__, line };
	cm2_testprog_options_t options;
	cm2_testprog_result_t result;
	cm2_testprog_t *program;
	uint32_t error_line;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, cm2_testprog_parse(text,
	    strlen(text), &program, &error_line, &error), CM2_OK, &error))
		return;
	bzero(&options, sizeof(options));
	options.fastpaths = context->fastpaths;
	options.differential = true;
	options.max_bundles = max_bundles;
	options.report = report_failure;
	options.report_self = &site;
	TEST_CHECK_STATUS(context, cm2_testprog_run(program, &options,
	    &result, &error), CM2_OK, &error);
	TEST_CHECK(context, result.bundles == max_bundles &&
	    result.failures == 0, "line %d: %llu bundles executed, %u "
	    "failures; expected %llu and none", line,
	    (unsigned long long)result.bundles, result.failures,
	    (unsigned long long)max_bundles);
	cm2_testprog_free(program);
}

/*
 * max_bundles counts across statements: with 4, the first program issues
 * the three copies of its first repeat and one of its second, and nothing
 * of its last line, so the cycle counter reads 4. A period is cut within
 * a copy: with 5, the second program issues two copies of its period of
 * two LOADIs and the first bundle of the third, so the counter reads 5
 * and A holds the first LOADI's word, not the second's.
 */
static void
test_max_bundles(test_context_t *context)
{
	run_bounded(context, __LINE__, MACHINE_32
	    "repeat 3 nop\n"
	    "repeat 3 nop\n"
	    "nop\n"
	    "expect counter cycle=4\n", 4);
	run_bounded(context, __LINE__, MACHINE_32
	    "repeat 3 period=2\n"
	    "loadi addr=1 data=0x1111\n"
	    "loadi addr=1 data=0x2222\n"
	    "expect counter cycle=5\n"
	    "expect plane a chip=0 value=0x1111\n", 5);
}

/*
 * A stop no expect stop names is reported at the line of the bundle
 * that stopped, even after an expectation drained the array and later
 * statements were issued to the stopped array; the bundle count leaves
 * out the stopping bundle and those the stop discarded.
 */
static void
test_unexpected_stop_line(test_context_t *context)
{
	cm2_testprog_result_t result;
	run_reports_t reports;

	if (!run_reporting(context, MACHINE_32
	    "nop\n"
	    "loada flagr=flag4\n"
	    "expect counter cycle=1\n"
	    "repeat 3 nop\n", &reports, &result))
		return;
	TEST_CHECK(context, reports.count == 1 && reports.line == 4 &&
	    strstr(reports.first, "unexpected stop reserved-flag") != NULL,
	    "%u reports, the first at line %u: %s", reports.count,
	    reports.line, reports.first);
	TEST_CHECK(context, result.bundles == 1, "%llu bundles executed",
	    (unsigned long long)result.bundles);
}

/*
 * Expect stop names a stop of the last bundle statement, or of a sample
 * taken after it; a stop of an earlier statement fails it.
 */
static void
test_expect_stop_place(test_context_t *context)
{
	cm2_testprog_result_t result;
	run_reports_t reports;

	if (!run_reporting(context, MACHINE_32
	    "loada flagr=flag4\n"
	    "nop\n"
	    "expect stop reserved-flag\n", &reports, &result))
		return;
	TEST_CHECK(context, reports.count == 1 && reports.line == 5 &&
	    strstr(reports.first, "before the last bundle statement") != NULL,
	    "%u reports, the first at line %u: %s", reports.count,
	    reports.line, reports.first);

	/* A global sample after NOPs rests on global-line-timing. */
	run_program(context, __FILE__, __LINE__, MACHINE_32
	    "nop\n"
	    "nop\n"
	    "expect sense global=0\n"
	    "expect stop strict-inference\n", true);
}

/*
 * expect stop strict-inference inference NAME passes only when the stop
 * names that inference; the parser takes the name only after
 * strict-inference.
 */
static void
test_expect_stop_inference(test_context_t *context)
{
	cm2_testprog_result_t result;
	run_reports_t reports;

	run_program(context, __FILE__, __LINE__, MACHINE_32
	    "init written all\n"
	    "loadi addr=0 data=0x0001\n"
	    "expect stop strict-inference inference loadi-bit-order\n", true);
	if (!run_reporting(context, MACHINE_32 "strict on\n"
	    "init written all\n"
	    "loadi addr=0 data=0x0001\n"
	    "expect stop strict-inference inference partial-write\n",
	    &reports, &result))
		return;
	TEST_CHECK(context, reports.count == 1 && reports.line == 6 &&
	    strstr(reports.first, "names loadi-bit-order") != NULL,
	    "%u reports, the first at line %u: %s", reports.count,
	    reports.line, reports.first);

	REFUSED(context, MACHINE_32 "loada flagr=flag4\n"
	    "expect stop reserved-flag inference power-up-zero\n", 4,
	    "only after strict-inference");
	REFUSED(context, MACHINE_32 "nop\n"
	    "expect stop strict-inference inference no-such-thing\n", 4,
	    "unknown inference");
	REFUSED(context, MACHINE_32 "nop\n"
	    "expect stop strict-inference loadi-bit-order\n", 4,
	    "expect stop takes a reason");
}

/*
 * The registry's last entry, whichever it is, which lies past bit 63 of a
 * 64-bit word once the registry has more than 64 entries: a set holds
 * every entry, one named but not recorded fails it, and one named twice
 * is refused.
 */
static void
check_last_inference(test_context_t *context)
{
	cm2_inference_t last = (cm2_inference_t)(CM2_INFERENCE_COUNT - 1);
	const char *name = cm2_inference_info(last)->name;
	char program[256], expected[128];
	cm2_testprog_result_t result;
	run_reports_t reports;

	(void)snprintf(program, sizeof(program), MACHINE_32
	    "expect inferences %s\n", name);
	(void)snprintf(expected, sizeof(expected), "%s expected", name);
	if (!run_reporting(context, program, &reports, &result))
		return;
	TEST_CHECK(context, reports.count == 1 && reports.line == 3 &&
	    strstr(reports.first, expected) != NULL, "%s: %u reports, the "
	    "first at line %u: %s", name, reports.count, reports.line,
	    reports.first);

	(void)snprintf(program, sizeof(program), MACHINE_32
	    "expect inferences %s %s\n", name, name);
	REFUSED(context, program, 3, "named twice");
}

/*
 * expect inferences NAME ... holds when the record is exactly the set:
 * an inference recorded and not named fails it, and so does one named and
 * not recorded. A name given twice and an unknown name are refused.
 */
static void
test_expect_inference_set(test_context_t *context)
{
	cm2_testprog_result_t result;
	run_reports_t reports;

	RUN(context, MACHINE_32
	    "loadi addr=0 data=0x0001\n"
	    "loada addr=64\n"
	    "expect inferences memory-address-alias loadi-bit-order "
	    "power-up-zero\n");
	if (!run_reporting(context, MACHINE_32 "init written all\n"
	    "loadi addr=0 data=0x0001\n"
	    "expect inferences none\n"
	    "expect inferences loadi-bit-order partial-write\n",
	    &reports, &result))
		return;
	TEST_CHECK(context, reports.count == 2 && reports.line == 5 &&
	    strstr(reports.first, "loadi-bit-order recorded") != NULL,
	    "%u reports, the first at line %u: %s", reports.count,
	    reports.line, reports.first);

	check_last_inference(context);

	REFUSED(context, MACHINE_32 "expect inferences\n", 3,
	    "expect inferences takes none or");
	REFUSED(context, MACHINE_32 "expect inferences none partial-write\n",
	    3, "nothing after none");
	REFUSED(context, MACHINE_32
	    "expect inferences partial-write partial-write\n", 3,
	    "named twice");
	REFUSED(context, MACHINE_32 "expect inferences no-such-thing\n", 3,
	    "unknown inference");
}

/*
 * init written all marks every item written, each memory row included,
 * in every section: afterwards no read records power-up-zero, whatever
 * the row or the flag.
 */
static void
test_init_written_all(test_context_t *context)
{
	RUN(context, MACHINE_4X1024
	    "init written all\n"
	    "loada addr=63 flagr=overflow addr.2=17\n"
	    "loadb addr=5 cond=context\n"
	    "store addr=9 flagw=carry\n"
	    "expect written memory row=63 value=1\n"
	    "expect written plane cube-in section=3 value=1\n"
	    "expect inferences none\n");
	REFUSED(context, MACHINE_32 "init written all value=1\n", 3,
	    "nothing after all");
}

/*
 * A bundle whose records differ in many fields across four sections
 * renders as a long trace line, which must still parse and replay.
 */
static void
test_long_trace_line(test_context_t *context)
{
	RUN(context, HEADER
	    "machine processors 4096 memory-bits 64 sections 4 chip beta\n"
	    "init counter cycle=1000000000000\n"
	    "loadb addr=9 addr.1=8 addr.2=7 addr.3=6 alus=9 alus.1=8 "
	    "alus.2=7 alus.3=6 cond=1 cond.1=2 cond.2=3 cond.3=7 "
	    "chip-select=9 chip-select.1=8 chip-select.2=7 chip-select.3=6 "
	    "inv=1 pmode.1=1 odd.2=1\n"
	    "expect counter cycle=1000000000001\n");
}

/*
 * A differential run compares stops field by field: two stops that differ
 * in any one field, the action and the part among them, are different
 * stops, and equal texts at different addresses are the same.
 */
static void
test_stops_equal(test_context_t *context)
{
	char reason[] = "part-unmodeled", action[] = "route";
	const cm2_array_stop_info_t base = {
		.cycle = 7, .reason_value = 1, .reason = "part-unmodeled",
		.description = "a bundle needs a part that has no model",
		.chip = CM2_ARRAY_NO_CHIP, .action = "route", .part = "router",
		.inference = CM2_INFERENCE_NONE,
	};
	cm2_array_stop_info_t other;

	other = base;
	other.reason = reason;
	other.action = action;
	TEST_CHECK(context, testrun_stops_equal(&base, &other),
	    "equal stops at other addresses differ");
	for (int field = 0; field < CM2_ARRAY_STOP_INFO_FIELDS; field++) {
		other = base;
		switch (field) {
		case 0:
			other.cycle = 8;
			break;
		case 1:
			other.reason_value = 11;
			break;
		case 2:
			other.reason = "latchr-conflict";
			break;
		case 3:
			other.description = "another description";
			break;
		case 4:
			other.chip = 0;
			break;
		case 5:
			other.action = "sendr even latchr odd";
			break;
		case 6:
			other.part = "cube-wires";
			break;
		default:
			other.inference = CM2_INFERENCE_POWER_UP_ZERO;
			break;
		}
		TEST_CHECK(context, !testrun_stops_equal(&base, &other),
		    "stops differing in field %d compare equal", field);
	}
	other = base;
	other.part = NULL;
	TEST_CHECK(context, !testrun_stops_equal(&base, &other) &&
	    !testrun_stops_equal(&other, &base),
	    "a stop without a part equals one with a part");
}

/*
 * A trace that shows the sense outputs after every bundle replays as the
 * run it came from, in strict mode too: what the trace shows of the
 * outputs is inspection, which records nothing and cannot stop a replay.
 */
static void
test_trace_sense_replay(test_context_t *context)
{
	static const char program[] =
	    "cm2-array-test 1\n"
	    "machine processors 32 memory-bits 64 chip beta\n"
	    "repeat 10 nop\n"
	    "expect counter cycle=10\n";

	run_program(context, __FILE__, __LINE__, program, false);
	run_program(context, __FILE__, __LINE__, program, true);
}

/*
 * init inference restores an entry of the inference record, which expect
 * inference sees before and after a later use, and which the run's trace
 * carries into its replay; the parser refuses every malformed form.
 */
static void
test_init_inference(test_context_t *context)
{
	RUN(context, MACHINE_32
	    "init inference power-up-zero cycle=0x10\n"
	    "expect inference power-up-zero\n"
	    "loada addr=0\n"
	    "expect inference power-up-zero\n");
	ACCEPTED(context, MACHINE_32
	    "init inference memory-address-alias cycle=0x7fffffffffffffff\n");
	REFUSED(context, MACHINE_32 "init inference no-such cycle=0\n", 3,
	    "unknown inference");
	REFUSED(context, MACHINE_32 "init inference power-up-zero\n", 3,
	    "takes a name and cycle=");
	REFUSED(context, MACHINE_32
	    "init inference power-up-zero cycle=0 cycle=1\n", 3,
	    "takes a name and cycle=");
	REFUSED(context, MACHINE_32 "init inference power-up-zero row=0\n", 3,
	    "takes cycle=");
	REFUSED(context, MACHINE_32
	    "init inference power-up-zero cycle.1=0\n", 3, "suffix");
	REFUSED(context, MACHINE_32
	    "init inference power-up-zero cycle=0x8000000000000000\n", 3,
	    "below 2^63");
	REFUSED(context, MACHINE_32
	    "init inference power-up-zero cycle=0x10000000000000000\n", 3,
	    "below 2^63");
	REFUSED(context, MACHINE_32 "init inference power-up-zero cycle=\n",
	    3, "name=value");
}

static const test_case_t cases[] = {
	TEST_CASE(test_error_timing),
	TEST_CASE(test_halt_sample),
	TEST_CASE(test_halt_sample_sections),
	TEST_CASE(test_error_suppression),
	TEST_CASE(test_error_several_codes),
	TEST_CASE(test_error_pin),
	TEST_CASE(test_error_any_opcode),
	TEST_CASE(test_parity_error_pending),
	TEST_CASE(test_rug_illegal_register),
	TEST_CASE(test_rug_map),
	TEST_CASE(test_rug_sink),
	TEST_CASE(test_reserved_values_stop),
	TEST_CASE(test_reserved_flag_write),
	TEST_CASE(test_rug_op_6),
	TEST_CASE(test_chip_select_sections),
	TEST_CASE(test_board_status_read),
	TEST_CASE(test_board_status_memory_code),
	TEST_CASE(test_board_parity_clear),
	TEST_CASE(test_board_status_loadi),
	TEST_CASE(test_board_unmodeled_uses),
	TEST_CASE(test_board_other_opcodes),
	TEST_CASE(test_machine_refused),
	TEST_CASE(test_sections_differ),
	TEST_CASE(test_source_fields),
	TEST_CASE(test_global_line),
	TEST_CASE(test_store_halves_alone),
	TEST_CASE(test_read_data_latency),
	TEST_CASE(test_router_unmodeled),
	TEST_CASE(test_machine_part_keys),
	TEST_CASE(test_cube_controls_unmodeled),
	TEST_CASE(test_address_alias),
	TEST_CASE(test_written_bits),
	TEST_CASE(test_written_bits_partial_word),
	TEST_CASE(test_section_decode_stop),
	TEST_CASE(test_parser_refusals_framing),
	TEST_CASE(test_parser_refusals_statements),
	TEST_CASE(test_parser_periods),
	TEST_CASE(test_parser_clocked),
	TEST_CASE(test_run_clocked),
	TEST_CASE(test_sense_own_bundles),
	TEST_CASE(test_run_periods),
	TEST_CASE(test_parser_limits),
	TEST_CASE(test_counter_limit),
	TEST_CASE(test_max_bundles),
	TEST_CASE(test_unexpected_stop_line),
	TEST_CASE(test_expect_stop_place),
	TEST_CASE(test_expect_stop_inference),
	TEST_CASE(test_expect_inference_set),
	TEST_CASE(test_init_written_all),
	TEST_CASE(test_long_trace_line),
	TEST_CASE(test_stops_equal),
	TEST_CASE(test_trace_sense_replay),
	TEST_CASE(test_init_inference),
};

int
main(void)
{
	return (test_main("array_programs", cases, CM2_NITEMS(cases)));
}

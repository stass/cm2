/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The unit-test harness.
 *
 * Each tests/test_*.c file is one suite and one program: it lists its cases
 * in a table and passes the table to test_main(). The harness runs every
 * case once per fast-path set: all fast paths on, all off, and each
 * available fast path off in turn (sets that coincide run once). A case
 * reads its set from the context and passes it to the code under test, so
 * every fast path registered in <cm2/fastpath.h> is toggled under every
 * test without any test naming it.
 *
 * Two environment variables let make check run a long suite once per set,
 * each set in a process of its own (check-run in the Makefile).
 * CM2_TEST_LIST_FASTPATH_SETS, set to anything but the empty string,
 * prints the label of each set the suite would run, one per line, and
 * runs no case. CM2_TEST_FASTPATH_SET runs the cases under the one set
 * with that label and fails when no set has it; empty, it is unset. A
 * case that compares its result under one set with its result under
 * another must then compute the other itself. Every label is distinct
 * and whole, or the suite fails before it runs, so no set can drop out
 * of a run made one set at a time. make keeps both variables out of its
 * recipes (Makefile), so a stray one cannot shrink make check.
 *
 * A failed check records the case, the fast-path set, the source line and
 * a message, and the case continues, so one run reports every failure.
 */

#ifndef CM2_TESTS_HARNESS_H
#define CM2_TESTS_HARNESS_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>

#include <cm2/cdefs.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>

typedef struct test_context {
	const char		*suite_name;
	const char		*case_name;
	const char		*fastpath_label;	/* describes fastpaths */
	unsigned int		 failures;		/* in the current case */
	cm2_fastpath_set_t	 fastpaths;
} test_context_t;

typedef void	test_function_t(test_context_t *context);

typedef struct test_case {
	const char	*name;
	test_function_t	*run;
} test_case_t;

#define TEST_CASE(function)	{ #function, function }

/* Run a suite; returns the process exit status (0 when every check held). */
int	test_main(const char *suite_name, const test_case_t *cases,
	    size_t case_count);

/* Record a failed check. Use the macros below rather than calling this. */
void	test_fail(test_context_t *context, const char *file, int line,
	    const char *format, ...) CM2_PRINTFLIKE(4, 5);

/* Check a status, recording a failure; returns whether it matched. */
bool	test_check_status(test_context_t *context, const char *file,
	    int line, cm2_status_t actual, cm2_status_t expected,
	    const cm2_error_t *error);

/*
 * TEST_CHECK and TEST_CHECK_STATUS record a failure and let the case go
 * on, for checks nothing later depends on. The printf-style message is
 * required: it says what was expected. The condition is evaluated first
 * and the message arguments only when it is false, so they may assume the
 * failure (for example, print a value the condition found wrong).
 */
#define TEST_CHECK(context, condition, ...)				\
	((void)TEST_REQUIRE((context), (condition), __VA_ARGS__))
#define TEST_CHECK_STATUS(context, actual, expected, error)		\
	((void)test_check_status((context), __FILE__, __LINE__,	\
	    (actual), (expected), (error)))

/*
 * TEST_REQUIRE and TEST_REQUIRE_STATUS are the same checks for a
 * precondition of what follows: they return whether the check held, and
 * the case stops when it did not, as in
 *
 *	if (!TEST_REQUIRE_STATUS(context, cm2_vm_reserve(...), CM2_OK,
 *	    &error))
 *		return;
 */
#define TEST_REQUIRE(context, condition, ...)				\
	((condition) ? true :						\
	    (test_fail((context), __FILE__, __LINE__, __VA_ARGS__), false))
#define TEST_REQUIRE_STATUS(context, actual, expected, error)		\
	test_check_status((context), __FILE__, __LINE__, (actual),	\
	    (expected), (error))

/*
 * Write length bytes to a new temporary file and store its path in path.
 * Returns false (after recording a failure) if the file cannot be made.
 * The caller removes the file.
 */
bool	test_write_temp_file(test_context_t *context, const void *contents,
	    size_t length, char path[PATH_MAX]);

/* Make a new empty temporary directory; same contract as above. */
bool	test_make_temp_dir(test_context_t *context, char path[PATH_MAX]);

/* How a call run in a child process by test_run_child() ended. */
typedef enum test_child_end {
	TEST_CHILD_RETURNED,	/* the call returned */
	TEST_CHILD_ABORTED,	/* it called abort(), as cm2_fatal() does */
	TEST_CHILD_OTHER	/* the fork or wait failed, or another end */
} test_child_end_t;

/*
 * Run call(argument) in a forked child, for a test that expects the call
 * to stop the process. The child's stderr goes to /dev/null, it may write
 * no core file, and its SIGABRT handler exits at once, so the system
 * writes no crash report for an abort the test expects. The handler also
 * tells the parent through a pipe, so a call that exits with the abort's
 * status itself is not taken for an abort. stdio is flushed before the
 * fork, so the child repeats no buffered output.
 */
test_child_end_t	test_run_child(void (*call)(void *argument),
			    void *argument);

/* Whether test_run_child(call, argument) ended in an abort. */
bool	test_child_aborts(void (*call)(void *argument), void *argument);

#endif /* CM2_TESTS_HARNESS_H */

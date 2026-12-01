/* SPDX-License-Identifier: BSD-2-Clause */

#include <sys/types.h>
#include <sys/resource.h>
#include <sys/wait.h>

#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "harness.h"

/* All on, all off, and one per fast path with that one off. */
#define MAX_FASTPATH_SETS	(CM2_FASTPATH_COUNT + 2)

/* A child's exit status when the call returned, and when it aborted. */
#define CHILD_RETURNED_STATUS	0
#define CHILD_ABORTED_STATUS	(128 + SIGABRT)

/* The variables that list the planned sets and select one (harness.h). */
#define LIST_SETS_VARIABLE	"CM2_TEST_LIST_FASTPATH_SETS"
#define ONE_SET_VARIABLE	"CM2_TEST_FASTPATH_SET"

/* In a child of test_run_child(), the pipe its SIGABRT handler writes. */
static int	abort_notice_fd = -1;

typedef struct fastpath_run {
	char			label[64];
	cm2_fastpath_set_t	set;
} fastpath_run_t;

static size_t	plan_fastpath_runs(fastpath_run_t runs[MAX_FASTPATH_SETS],
		    const char **unlabelled);
static const char *doubled_label(const fastpath_run_t *runs,
		    size_t run_count);
static bool	run_planned(const fastpath_run_t *runs, size_t run_count,
		    cm2_fastpath_set_t set);
static bool	select_run(fastpath_run_t *runs, size_t *run_count,
		    const char *label);
static void	report_failure(test_context_t *context, const char *file,
		    int line, const char *format, va_list arguments)
		    CM2_PRINTFLIKE(4, 0);
static const char *temp_dir(void);
static void	exit_aborted(int signal_number);

int
test_main(const char *suite_name, const test_case_t *cases,
    size_t case_count)
{
	fastpath_run_t runs[MAX_FASTPATH_SETS];
	test_context_t context;
	unsigned int failed_cases;
	const char *selected_label, *list_text;
	const char *unlabelled, *doubled;
	size_t run_count;
	bool one_set;

	/*
	 * Each set is known by its label, to the listing and the selection
	 * alike, so a label that does not fit or names two sets would drop a
	 * set from a run made one set at a time: it stops the suite instead.
	 */
	run_count = plan_fastpath_runs(runs, &unlabelled);
	if (unlabelled != NULL) {
		printf("%s: the label of the set without %s does not fit "
		    "FAILED\n", suite_name, unlabelled);
		return (1);
	}
	doubled = doubled_label(runs, run_count);
	if (doubled != NULL) {
		printf("%s: two fast-path sets have the label \"%s\" FAILED\n",
		    suite_name, doubled);
		return (1);
	}

	list_text = getenv(LIST_SETS_VARIABLE);
	if (list_text != NULL && list_text[0] != '\0') {
		for (size_t run = 0; run < run_count; run++)
			printf("%s\n", runs[run].label);
		return (0);
	}

	selected_label = getenv(ONE_SET_VARIABLE);
	one_set = selected_label != NULL && selected_label[0] != '\0';
	if (one_set && !select_run(runs, &run_count, selected_label)) {
		printf("%s: no fast-path set \"%s\" FAILED\n", suite_name,
		    selected_label);
		return (1);
	}

	failed_cases = 0;
	for (size_t run = 0; run < run_count; run++) {
		for (size_t i = 0; i < case_count; i++) {
			context.suite_name = suite_name;
			context.case_name = cases[i].name;
			context.fastpath_label = runs[run].label;
			context.fastpaths = runs[run].set;
			context.failures = 0;

			cases[i].run(&context);
			if (context.failures > 0)
				failed_cases++;
		}
	}

	if (failed_cases > 0 && one_set) {
		printf("%s: %u of %zu cases under %s FAILED\n", suite_name,
		    failed_cases, case_count, runs[0].label);
		return (1);
	}
	if (failed_cases > 0) {
		printf("%s: %u of %zu case runs FAILED\n", suite_name,
		    failed_cases, case_count * run_count);
		return (1);
	}
	if (one_set)
		printf("%s: %zu cases under %s: ok\n", suite_name, case_count,
		    runs[0].label);
	else
		printf("%s: %zu cases x %zu fast-path sets: ok\n", suite_name,
		    case_count, run_count);
	return (0);
}

/*
 * Keep only the planned set whose label is label, as the first and only
 * run; false, leaving the plan as it was, when no planned set has it.
 */
static bool
select_run(fastpath_run_t *runs, size_t *run_count, const char *label)
{
	for (size_t i = 0; i < *run_count; i++) {
		if (strcmp(runs[i].label, label) != 0)
			continue;
		runs[0] = runs[i];
		*run_count = 1;
		return (true);
	}
	return (false);
}

/*
 * The fast-path sets every case runs under. Sets that coincide (for
 * example "all on" and "all off" on a host with no fast path available)
 * are planned once. *unlabelled is NULL, or the name of a fast path whose
 * set's label does not fit.
 */
static size_t
plan_fastpath_runs(fastpath_run_t runs[MAX_FASTPATH_SETS],
    const char **unlabelled)
{
	cm2_fastpath_set_t all, without;
	const char *name;
	size_t count;
	int length;

	all = cm2_fastpath_set_default();
	count = 0;
	*unlabelled = NULL;

	(void)snprintf(runs[count].label, sizeof(runs[count].label),
	    "all fast paths");
	runs[count++].set = all;

	if (!run_planned(runs, count, cm2_fastpath_set_none())) {
		(void)snprintf(runs[count].label, sizeof(runs[count].label),
		    "no fast paths");
		runs[count++].set = cm2_fastpath_set_none();
	}

	for (int id = 0; id < CM2_FASTPATH_COUNT; id++) {
		without = cm2_fastpath_set_without(all, (cm2_fastpath_t)id);
		if (run_planned(runs, count, without))
			continue;
		name = cm2_fastpath_info((cm2_fastpath_t)id)->name;
		length = snprintf(runs[count].label, sizeof(runs[count].label),
		    "without %s", name);
		if (length < 0 || (size_t)length >= sizeof(runs[count].label))
			*unlabelled = name;
		runs[count++].set = without;
	}
	return (count);
}

/* A label two planned sets share, or NULL when every label is distinct. */
static const char *
doubled_label(const fastpath_run_t *runs, size_t run_count)
{
	for (size_t i = 0; i < run_count; i++) {
		for (size_t j = i + 1; j < run_count; j++) {
			if (strcmp(runs[i].label, runs[j].label) == 0)
				return (runs[i].label);
		}
	}
	return (NULL);
}

static bool
run_planned(const fastpath_run_t *runs, size_t run_count,
    cm2_fastpath_set_t set)
{
	for (size_t i = 0; i < run_count; i++) {
		if (cm2_fastpath_set_equal(runs[i].set, set))
			return (true);
	}
	return (false);
}

void
test_fail(test_context_t *context, const char *file, int line,
    const char *format, ...)
{
	va_list arguments;

	va_start(arguments, format);
	report_failure(context, file, line, format, arguments);
	va_end(arguments);
}

bool
test_check_status(test_context_t *context, const char *file, int line,
    cm2_status_t actual, cm2_status_t expected, const cm2_error_t *error)
{
	if (actual == expected)
		return (true);
	test_fail(context, file, line, "status %s, expected %s (message: %s)",
	    cm2_status_name(actual), cm2_status_name(expected),
	    error->message);
	return (false);
}

bool
test_write_temp_file(test_context_t *context, const void *contents,
    size_t length, char path[PATH_MAX])
{
	const char *bytes = contents;
	size_t written;
	ssize_t result;
	int fd;

	(void)snprintf(path, PATH_MAX, "%s/cm2-test.XXXXXX", temp_dir());
	fd = mkstemp(path);
	if (fd < 0) {
		test_fail(context, __FILE__, __LINE__, "mkstemp: %s",
		    strerror(errno));
		return (false);
	}

	written = 0;
	while (written < length) {
		result = write(fd, bytes + written, length - written);
		if (result < 0 && errno == EINTR)
			continue;
		if (result <= 0) {
			test_fail(context, __FILE__, __LINE__, "write: %s",
			    strerror(errno));
			(void)close(fd);
			(void)unlink(path);
			return (false);
		}
		written += (size_t)result;
	}
	if (close(fd) != 0) {
		test_fail(context, __FILE__, __LINE__, "close: %s",
		    strerror(errno));
		(void)unlink(path);
		return (false);
	}
	return (true);
}

bool
test_make_temp_dir(test_context_t *context, char path[PATH_MAX])
{
	(void)snprintf(path, PATH_MAX, "%s/cm2-test.XXXXXX", temp_dir());
	if (mkdtemp(path) == NULL) {
		test_fail(context, __FILE__, __LINE__, "mkdtemp: %s",
		    strerror(errno));
		return (false);
	}
	return (true);
}

/* One failure line: case, fast-path set, source position, message. */
static void
report_failure(test_context_t *context, const char *file, int line,
    const char *format, va_list arguments)
{
	context->failures++;
	printf("FAIL %s/%s [%s] %s:%d: ", context->suite_name,
	    context->case_name, context->fastpath_label, file, line);
	(void)vprintf(format, arguments);
	(void)putchar('\n');
	(void)fflush(stdout);
}

static const char *
temp_dir(void)
{
	const char *dir;

	dir = getenv("TMPDIR");
	if (dir == NULL || dir[0] == '\0')
		return ("/tmp");
	return (dir);
}

/*
 * The child's SIGABRT handler writes one byte to a pipe before it exits,
 * so the parent tells an abort from a call that exits with the same
 * status itself: it reports an abort only when the byte arrived.
 */
test_child_end_t
test_run_child(void (*call)(void *argument), void *argument)
{
	pid_t child, waited;
	int status, notice[2];
	ssize_t got;
	char byte;

	if (pipe(notice) != 0)
		return (TEST_CHILD_OTHER);
	(void)fflush(NULL);
	child = fork();
	if (child < 0) {
		(void)close(notice[0]);
		(void)close(notice[1]);
		return (TEST_CHILD_OTHER);
	}
	if (child == 0) {
		struct rlimit no_core = { 0, 0 };
		struct sigaction action;

		(void)close(notice[0]);
		abort_notice_fd = notice[1];
		bzero(&action, sizeof(action));
		action.sa_handler = exit_aborted;
		(void)sigemptyset(&action.sa_mask);
		(void)sigaction(SIGABRT, &action, NULL);
		(void)setrlimit(RLIMIT_CORE, &no_core);
		(void)freopen("/dev/null", "w", stderr);
		call(argument);
		_exit(CHILD_RETURNED_STATUS);
	}
	(void)close(notice[1]);
	do
		waited = waitpid(child, &status, 0);
	while (waited < 0 && errno == EINTR);
	/* The child has ended, so the read finds the byte or the end. */
	do
		got = read(notice[0], &byte, 1);
	while (got < 0 && errno == EINTR);
	(void)close(notice[0]);
	if (waited != child || !WIFEXITED(status))
		return (TEST_CHILD_OTHER);
	if (WEXITSTATUS(status) == CHILD_RETURNED_STATUS && got == 0)
		return (TEST_CHILD_RETURNED);
	if (WEXITSTATUS(status) == CHILD_ABORTED_STATUS && got == 1)
		return (TEST_CHILD_ABORTED);
	return (TEST_CHILD_OTHER);
}

bool
test_child_aborts(void (*call)(void *argument), void *argument)
{
	return (test_run_child(call, argument) == TEST_CHILD_ABORTED);
}

/*
 * The child's SIGABRT handler: tell the parent the abort happened, then
 * end the process as the abort would. write(2) and _exit(2) are
 * async-signal-safe.
 */
static void
exit_aborted(int signal_number CM2_UNUSED)
{
	static const char notice = 'A';
	ssize_t written;

	written = write(abort_notice_fd, &notice, 1);
	(void)written;
	_exit(CHILD_ABORTED_STATUS);
}

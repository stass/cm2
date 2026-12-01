/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * cm2-nano: run array test programs.
 *
 * Each program is read (at most the test-program size limit, regular
 * files only), parsed and run on a fresh machine. A summary line follows
 * each program.
 *
 * -F runs with no fast paths, -n removes one fast path by name, -I makes
 * every exercised inference stop, -d also runs each program with no fast
 * paths and compares the two after every bundle, -j sets the shard count,
 * which the machine checks against its blocks. -F and -d exclude each
 * other, since -d would compare the reference engine with itself.
 *
 * -T writes a trace of the one program to a file that must not exist
 * yet. The trace is written only once the program has parsed, and it is
 * bounded by the test-program size limit, so that it replays; a trace cut
 * at the bound fails the run. It is written in a private staging
 * directory beside its name and takes the name only when it is whole, so
 * a trace file that exists replays. A trace that is not written whole (a
 * write error, a cut, or a run that could not go on) is not kept, with a
 * warning saying so and a summary that does not say ok. -v writes each
 * bundle with its cycle and sense outputs to standard output. Both use
 * the array's text trace, which takes one sink at a time, so they exclude
 * each other.
 *
 * Diagnostics about a program read "path:N: message", or "path: message"
 * when no line applies, the form editors' error matchers take. A path is
 * printed as it is unless it holds a byte that could break that form or
 * the terminal (a control character, a byte above 0x7e, a quote, a
 * backslash or a colon); such a path is printed quoted by
 * cm2_quote_print(). The library never sees a path.
 *
 * Exit status: 0 if every program parsed and passed and the output was
 * written, 1 otherwise.
 */

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cm2/assets.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/testprog.h>

#include "platform/platform.h"

#define MAX_SHARDS	64

/* "default less " and every fast-path name, comma-separated. */
#define FASTPATH_LABEL_MAX	256

/* What one run of a program writes besides its report. */
typedef struct run_output {
	const char	*trace_path;	/* -T, or NULL */
} run_output_t;

/*
 * The trace being written. directory is the trace path's directory, held
 * open so that every step names the same one. staging is a private
 * directory created in it with mode 0700, which only this process writes;
 * the trace is written there as STAGED_NAME and takes its name in
 * directory only when it is whole, through linkat(), which fails if the
 * name exists. So nothing stands under the name but a whole trace, and
 * nothing under the name is ever removed.
 */
#define STAGED_NAME		"trace.cm2t"
#define STAGING_ATTEMPTS	64

typedef struct trace_file {
	FILE		*stream;
	int		 directory;
	const char	*name;		/* in directory; part of the path */
	int		 staging;
	char		 staging_name[48];	/* in directory */
} trace_file_t;

static bool		run_file(const char *path,
			    const cm2_testprog_options_t *options,
			    const run_output_t *output);
static void		report_line(void *self, uint32_t line,
			    const char *message);
static void		print_path(FILE *stream, const char *path);
static void		warn_file(const char *path, uint32_t line,
			    const char *message);
static bool		open_trace(const char *path, trace_file_t *trace);
static bool		make_staging(const char *path, trace_file_t *trace);
static bool		close_trace(const char *path, trace_file_t *trace);
static bool		publish_trace(const char *path, trace_file_t *trace);
static void		discard_staging(trace_file_t *trace);
static const char	*removed_label(const bool *removed, char *label,
			    size_t size);
static cm2_fastpath_t	parse_fastpath(const char *name);
static uint32_t		parse_shards(const char *text);
static bool		finish_output(void);
static void		usage(void) CM2_NORETURN;

int
main(int argc, char *argv[])
{
	char label[FASTPATH_LABEL_MAX];
	cm2_testprog_options_t options;
	bool removed[CM2_FASTPATH_COUNT];
	run_output_t output;
	bool all_passed, verbose, no_fastpaths;
	int option;

	bzero(&options, sizeof(options));
	bzero(&output, sizeof(output));
	bzero(removed, sizeof(removed));
	verbose = false;
	no_fastpaths = false;

	while ((option = getopt(argc, argv, "FIT:dj:n:v")) != -1) {
		switch (option) {
		case 'F':
			no_fastpaths = true;
			break;
		case 'I':
			options.strict = true;
			break;
		case 'T':
			output.trace_path = optarg;
			break;
		case 'd':
			options.differential = true;
			break;
		case 'j':
			options.shards = parse_shards(optarg);
			break;
		case 'n':
			removed[parse_fastpath(optarg)] = true;
			break;
		case 'v':
			verbose = true;
			break;
		default:
			usage();
		}
	}
	argc -= optind;
	argv += optind;
	if (argc == 0 || (verbose && output.trace_path != NULL) ||
	    (output.trace_path != NULL && argc != 1) ||
	    (no_fastpaths && options.differential))
		usage();

	if (no_fastpaths) {
		options.fastpaths = cm2_fastpath_set_none();
		options.fastpath_label = "none";
	} else {
		options.fastpaths = cm2_fastpath_set_default();
		for (int i = 0; i < CM2_FASTPATH_COUNT; i++) {
			if (removed[i])
				options.fastpaths = cm2_fastpath_set_without(
				    options.fastpaths, (cm2_fastpath_t)i);
		}
		options.fastpath_label = removed_label(removed, label,
		    sizeof(label));
	}
	if (verbose) {
		options.trace = stdout;
		options.trace_sense = true;
	}

	all_passed = true;
	for (int i = 0; i < argc; i++) {
		if (!run_file(argv[i], &options, &output))
			all_passed = false;
	}
	if (!finish_output())
		return (1);
	return (all_passed ? 0 : 1);
}

/*
 * Parse and run one program, with its trace file when -T asks for one;
 * false if it did not parse, failed, or its trace was not written whole.
 */
static bool
run_file(const char *path, const cm2_testprog_options_t *options,
    const run_output_t *output)
{
	cm2_input_request_t request;
	cm2_testprog_options_t run_options = *options;
	cm2_testprog_result_t result;
	cm2_testprog_t *program;
	cm2_input_t input;
	cm2_error_t error;
	trace_file_t trace;
	cm2_status_t status;
	bool trace_written;
	uint32_t line;

	bzero(&request, sizeof(request));
	request.role = CM2_INPUT_RECORDED;
	request.max_bytes = CM2_TESTPROG_MAX_BYTES;
	request.fastpaths = options->fastpaths;
	cm2_error_clear(&error);
	if (cm2_input_load(path, &request, &input, &error) != CM2_OK) {
		warn_file(path, 0, error.message);
		return (false);
	}
	status = cm2_testprog_parse(input.bytes, input.identity.size,
	    &program, &line, &error);
	cm2_input_free(&input);
	if (status != CM2_OK) {
		warn_file(path, line, error.message);
		return (false);
	}

	if (output->trace_path != NULL) {
		if (!open_trace(output->trace_path, &trace)) {
			cm2_testprog_free(program);
			return (false);
		}
		run_options.trace = trace.stream;
		run_options.trace_max_bytes = CM2_TESTPROG_MAX_BYTES;
	}
	run_options.report = report_line;
	run_options.report_self = (void *)(uintptr_t)path;
	status = cm2_testprog_run(program, &run_options, &result, &error);
	cm2_testprog_free(program);

	trace_written = true;
	if (output->trace_path != NULL) {
		trace_written = close_trace(output->trace_path, &trace);
		if (status == CM2_OK && result.trace_cut) {
			warn_file(output->trace_path, 0, "the trace reached "
			    "the test-program size limit and was cut");
			trace_written = false;
		}
		if (trace_written && status == CM2_OK) {
			trace_written = publish_trace(output->trace_path,
			    &trace);
		} else {
			warn_file(output->trace_path, 0, "the trace was not "
			    "written whole and was not kept");
			trace_written = false;
		}
		discard_staging(&trace);
	}
	if (status != CM2_OK) {
		warn_file(path, 0, error.message);
		return (false);
	}

	print_path(stdout, path);
	printf(": %s, %" PRIu32 " expectations, %" PRIu32 " failed, %" PRIu64
	    " bundles\n", result.failures != 0 ? "FAILED" : !trace_written ?
	    "trace not written" : "ok", result.expectations, result.failures,
	    result.bundles);
	return (result.failures == 0 && trace_written);
}

/* A failed expectation: "path:N: message" on standard output. */
static void
report_line(void *self, uint32_t line, const char *message)
{
	const char *path = self;

	print_path(stdout, path);
	printf(":%" PRIu32 ": %s\n", line, message);
}

/*
 * A path as it is when every byte is printable and none is a quote or a
 * backslash, so that the printed form cannot be mistaken for a quoted
 * one, or a colon, so that it cannot be mistaken for "path:N"; otherwise
 * quoted.
 */
static void
print_path(FILE *stream, const char *path)
{
	size_t length = strlen(path);

	for (size_t i = 0; i < length; i++) {
		unsigned char byte = (unsigned char)path[i];

		if (byte < 0x20 || byte > 0x7e || byte == '\'' ||
		    byte == '\\' || byte == ':') {
			cm2_quote_print(stream, path, length);
			return;
		}
	}
	(void)fputs(path, stream);
}

/* "path:N: message", or "path: message" for line 0, on standard error. */
static void
warn_file(const char *path, uint32_t line, const char *message)
{
	(void)fflush(stdout);
	print_path(stderr, path);
	if (line != 0)
		(void)fprintf(stderr, ":%" PRIu32, line);
	(void)fprintf(stderr, ": %s\n", message);
}

/*
 * Open the trace path's directory, refuse a name that exists, and create
 * the staging directory and the staged trace in it. On failure nothing
 * stays open or created.
 */
static bool
open_trace(const char *path, trace_file_t *trace)
{
	const char *slash = strrchr(path, '/');
	struct stat status;
	char *directory;
	int fd;

	trace->stream = NULL;
	trace->staging = -1;
	trace->name = slash != NULL ? slash + 1 : path;
	if (*trace->name == '\0') {
		warn_file(path, 0, "the trace path names no file");
		return (false);
	}
	if (slash == NULL)
		directory = strdup(".");
	else if (slash == path)
		directory = strdup("/");
	else
		directory = strndup(path, (size_t)(slash - path));
	if (directory == NULL) {
		warn_file(path, 0, strerror(errno));
		return (false);
	}
	trace->directory = open(directory, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	free(directory);
	if (trace->directory == -1) {
		warn_file(path, 0, strerror(errno));
		return (false);
	}
	/* Refused now as well as at publication, before the run is spent. */
	if (fstatat(trace->directory, trace->name, &status,
	    AT_SYMLINK_NOFOLLOW) == 0)
		errno = EEXIST;
	if (errno != ENOENT) {
		warn_file(path, 0, strerror(errno));
		(void)close(trace->directory);
		return (false);
	}
	if (!make_staging(path, trace)) {
		(void)close(trace->directory);
		return (false);
	}
	fd = openat(trace->staging, STAGED_NAME,
	    O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0666);
	if (fd != -1) {
		trace->stream = fdopen(fd, "w");
		if (trace->stream == NULL)
			(void)close(fd);
	}
	if (trace->stream == NULL) {
		warn_file(path, 0, strerror(errno));
		discard_staging(trace);
		return (false);
	}
	return (true);
}

/*
 * Create the staging directory in the trace's directory, mode 0700, and
 * open it. Its name is random, so another writer of the directory cannot
 * claim it in advance, and mkdirat() never takes a name that exists,
 * whatever stands there, so a name already taken is skipped, not used.
 * The opened directory must be a directory of this user with permissions
 * 0700: that refuses one swapped in for it between mkdirat() and
 * openat(), and one a umask left writable by others or not writable by
 * its owner. The set-group-ID bit a Linux directory inherits from a
 * set-group-ID parent is allowed.
 */
static bool
make_staging(const char *path, trace_file_t *trace)
{
	struct stat status;
	cm2_error_t error;
	uint64_t name_bits;

	for (int attempt = 0; attempt < STAGING_ATTEMPTS; attempt++) {
		if (cm2_host_random(&name_bits, sizeof(name_bits), &error) !=
		    CM2_OK) {
			warn_file(path, 0, error.message);
			return (false);
		}
		(void)snprintf(trace->staging_name,
		    sizeof(trace->staging_name), ".cm2-nano-%016" PRIx64,
		    name_bits);
		if (mkdirat(trace->directory, trace->staging_name, 0700) == 0)
			break;
		if (errno != EEXIST || attempt == STAGING_ATTEMPTS - 1) {
			warn_file(path, 0, strerror(errno));
			return (false);
		}
	}
	trace->staging = openat(trace->directory, trace->staging_name,
	    O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (trace->staging == -1) {
		warn_file(path, 0, strerror(errno));
		(void)unlinkat(trace->directory, trace->staging_name,
		    AT_REMOVEDIR);
		return (false);
	}
	if (fstat(trace->staging, &status) == -1)
		warn_file(path, 0, strerror(errno));
	else if (!S_ISDIR(status.st_mode) || status.st_uid != geteuid() ||
	    (status.st_mode & 0777) != 0700)
		warn_file(path, 0, "the trace's staging directory is not a "
		    "private directory (permissions 0700, owned by this user)");
	else
		return (true);
	(void)close(trace->staging);
	trace->staging = -1;
	(void)unlinkat(trace->directory, trace->staging_name, AT_REMOVEDIR);
	return (false);
}

/*
 * Close the trace; false if any write failed. The stream's error flag is
 * read before fclose(), which may succeed after an earlier write failed.
 */
static bool
close_trace(const char *path, trace_file_t *trace)
{
	bool failed = ferror(trace->stream) != 0;

	if (fclose(trace->stream) != 0)
		failed = true;
	trace->stream = NULL;
	if (failed)
		warn_file(path, 0, "cannot write the trace");
	return (!failed);
}

/* Give the whole trace its name; false, with why, if the name exists. */
static bool
publish_trace(const char *path, trace_file_t *trace)
{
	if (linkat(trace->staging, STAGED_NAME, trace->directory, trace->name,
	    0) == -1) {
		warn_file(path, 0, strerror(errno));
		return (false);
	}
	return (true);
}

/*
 * Remove the staged trace and the staging directory, and close both
 * directories. Only names this process created in its own staging
 * directory are removed; the trace's name is never touched.
 */
static void
discard_staging(trace_file_t *trace)
{
	if (trace->stream != NULL) {
		(void)fclose(trace->stream);
		trace->stream = NULL;
	}
	(void)unlinkat(trace->staging, STAGED_NAME, 0);
	(void)close(trace->staging);
	trace->staging = -1;
	(void)unlinkat(trace->directory, trace->staging_name, AT_REMOVEDIR);
	(void)close(trace->directory);
	trace->directory = -1;
}

/* "default", or "default less" and the removed fast paths' names. */
static const char *
removed_label(const bool *removed, char *label, size_t size)
{
	const char *separator = " less ";
	size_t used;

	used = (size_t)snprintf(label, size, "default");
	for (int i = 0; i < CM2_FASTPATH_COUNT; i++) {
		if (!removed[i])
			continue;
		used += (size_t)snprintf(label + used, size - used, "%s%s",
		    separator, cm2_fastpath_info((cm2_fastpath_t)i)->name);
		separator = ",";
		if (used >= size)
			errx(1, "the fast-path names do not fit the label");
	}
	return (label);
}

static cm2_fastpath_t
parse_fastpath(const char *name)
{
	cm2_quoted_t quoted;

	for (int i = 0; i < CM2_FASTPATH_COUNT; i++) {
		if (strcmp(cm2_fastpath_info((cm2_fastpath_t)i)->name,
		    name) == 0)
			return ((cm2_fastpath_t)i);
	}
	warnx("unknown fast path %s", cm2_quote(&quoted, name, strlen(name)));
	usage();
}

static uint32_t
parse_shards(const char *text)
{
	cm2_quoted_t quoted;
	unsigned long value;
	char *end;

	errno = 0;
	value = strtoul(text, &end, 10);
	if (text[0] < '1' || text[0] > '9' || *end != '\0' || errno != 0 ||
	    value > MAX_SHARDS) {
		warnx("shard count %s is not 1 to %d",
		    cm2_quote(&quoted, text, strlen(text)), MAX_SHARDS);
		usage();
	}
	return ((uint32_t)value);
}

/*
 * Whether everything printed reached standard output. A full disk or a
 * closed pipe must not look like success.
 */
static bool
finish_output(void)
{
	if (fflush(stdout) != 0 || ferror(stdout)) {
		warnx("cannot write standard output");
		return (false);
	}
	return (true);
}

static void
usage(void)
{
	(void)fprintf(stderr,
	    "usage: cm2-nano [-FIdv] [-T trace] [-j shards] [-n fastpath] "
	    "program ...\n"
	    "       -F and -d exclude each other, as do -T and -v; -T takes "
	    "one program\n");
	exit(1);
}

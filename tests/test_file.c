/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Input-file reading tests (src/load/file.c): whole files within a limit,
 * and every failure path. A pipe stands in for a file whose size changed
 * after it was taken, since it can deliver more or fewer bytes than
 * announced; a closed or write-only descriptor makes fstat(2) and read(2)
 * fail.
 */

#include <sys/stat.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "harness.h"
#include "load/file.h"

static const char sample_contents[] = "key value\n";
#define SAMPLE_LENGTH	(sizeof(sample_contents) - 1)

/*
 * A pipe holding length bytes of sample_contents, with its write end
 * closed, so a reader sees those bytes and then end of file. length must
 * be at most SAMPLE_LENGTH. Returns the read end, or -1 after recording a
 * failure.
 */
static int
pipe_holding(test_context_t *context, size_t length)
{
	int ends[2];
	ssize_t written;

	if (!TEST_REQUIRE(context, pipe(ends) == 0, "pipe: %s",
	    strerror(errno)))
		return (-1);
	written = write(ends[1], sample_contents, length);
	(void)close(ends[1]);
	if (!TEST_REQUIRE(context, written >= 0 && (size_t)written == length,
	    "wrote %zd of %zu bytes into the pipe", written, length)) {
		(void)close(ends[0]);
		return (-1);
	}
	return (ends[0]);
}

static void
test_reads_whole_file(test_context_t *context)
{
	char path[PATH_MAX];
	cm2_error_t error;
	size_t length;
	void *contents;

	if (!test_write_temp_file(context, sample_contents, SAMPLE_LENGTH,
	    path))
		return;
	cm2_error_clear(&error);
	if (TEST_REQUIRE_STATUS(context, cm2_read_input(path, SAMPLE_LENGTH,
	    &contents, &length, &error), CM2_OK, &error)) {
		TEST_CHECK(context, length == SAMPLE_LENGTH &&
		    bcmp(contents, sample_contents, SAMPLE_LENGTH) == 0,
		    "read %zu bytes that differ from the file", length);
		free(contents);
	}

	/* One byte over the limit is rejected before anything is read. */
	TEST_CHECK_STATUS(context, cm2_read_input(path, SAMPLE_LENGTH - 1,
	    &contents, &length, &error), CM2_ERR_INVALID, &error);
	(void)unlink(path);
}

/* An empty file reads as zero bytes in a buffer that still exists. */
static void
test_reads_empty_file(test_context_t *context)
{
	char path[PATH_MAX];
	cm2_error_t error;
	size_t length;
	void *contents;

	if (!test_write_temp_file(context, "", 0, path))
		return;
	cm2_error_clear(&error);
	if (TEST_REQUIRE_STATUS(context, cm2_read_input(path, 0, &contents,
	    &length, &error), CM2_OK, &error)) {
		TEST_CHECK(context, length == 0 && contents != NULL,
		    "empty file: length %zu, buffer %p", length, contents);
		free(contents);
	}
	(void)unlink(path);
}

static void
test_rejects_what_is_not_a_file(test_context_t *context)
{
	char dir[PATH_MAX];
	cm2_error_t error;
	size_t length, size;
	void *contents;
	int fd;

	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, cm2_read_input("/nonexistent/file", 100,
	    &contents, &length, &error), CM2_ERR_IO, &error);
	TEST_CHECK(context, error.host_errno == ENOENT,
	    "host_errno %d, expected ENOENT", error.host_errno);

	if (test_make_temp_dir(context, dir)) {
		TEST_CHECK_STATUS(context, cm2_read_input(dir, 100, &contents,
		    &length, &error), CM2_ERR_INVALID, &error);
		(void)rmdir(dir);
	}

	fd = pipe_holding(context, 0);
	if (fd >= 0) {
		TEST_CHECK_STATUS(context, cm2_input_file_size(fd, 100, &size,
		    &error), CM2_ERR_INVALID, &error);
		(void)close(fd);
	}
}

/*
 * fstat(2) on a descriptor that is not open fails with EBADF. -1 is never
 * a descriptor, unlike a just-closed number another thread may reuse.
 */
static void
test_stat_failure(test_context_t *context)
{
	cm2_error_t error;
	size_t size;

	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, cm2_input_file_size(-1, 100, &size, &error),
	    CM2_ERR_IO, &error);
	TEST_CHECK(context, error.host_errno == EBADF,
	    "host_errno %d, expected EBADF", error.host_errno);
}

/* read(2) on a descriptor opened for writing only fails with EBADF. */
static void
test_read_failure(test_context_t *context)
{
	char path[PATH_MAX];
	cm2_error_t error;
	void *contents;
	int fd;

	if (!test_write_temp_file(context, sample_contents, SAMPLE_LENGTH,
	    path))
		return;
	fd = open(path, O_WRONLY | O_CLOEXEC);
	(void)unlink(path);
	if (!TEST_REQUIRE(context, fd >= 0, "open: %s", strerror(errno)))
		return;

	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, cm2_read_exactly(fd, SAMPLE_LENGTH,
	    &contents, &error), CM2_ERR_IO, &error);
	TEST_CHECK(context, error.host_errno == EBADF,
	    "host_errno %d, expected EBADF", error.host_errno);
	(void)close(fd);
}

static void
test_reads_exactly_the_expected_bytes(test_context_t *context)
{
	cm2_error_t error;
	void *contents;
	int fd;

	fd = pipe_holding(context, SAMPLE_LENGTH);
	if (fd < 0)
		return;
	cm2_error_clear(&error);
	if (TEST_REQUIRE_STATUS(context, cm2_read_exactly(fd, SAMPLE_LENGTH,
	    &contents, &error), CM2_OK, &error)) {
		TEST_CHECK(context, bcmp(contents, sample_contents,
		    SAMPLE_LENGTH) == 0, "the bytes differ from the input");
		free(contents);
	}
	(void)close(fd);
}

/* More bytes than the size taken: the file grew while being read. */
static void
test_rejects_growth(test_context_t *context)
{
	cm2_error_t error;
	void *contents;
	int fd;

	fd = pipe_holding(context, SAMPLE_LENGTH);
	if (fd < 0)
		return;
	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, cm2_read_exactly(fd, SAMPLE_LENGTH - 1,
	    &contents, &error), CM2_ERR_IO, &error);
	TEST_CHECK(context, strstr(error.message, "changed size") != NULL &&
	    strstr(error.message, "more") != NULL,
	    "message: %s", error.message);
	(void)close(fd);
}

/* Fewer bytes than the size taken: the file shrank while being read. */
static void
test_rejects_shrinking(test_context_t *context)
{
	cm2_error_t error;
	void *contents;
	int fd;

	fd = pipe_holding(context, SAMPLE_LENGTH - 3);
	if (fd < 0)
		return;
	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, cm2_read_exactly(fd, SAMPLE_LENGTH,
	    &contents, &error), CM2_ERR_IO, &error);
	TEST_CHECK(context, strstr(error.message, "changed size") != NULL &&
	    strstr(error.message, "fewer") != NULL,
	    "message: %s", error.message);
	(void)close(fd);
}

/*
 * Bytes where the size said there were none: the size was never true (a
 * procfs file reports 0 and has data), which is not a file that changed.
 */
static void
test_rejects_untrusted_zero_size(test_context_t *context)
{
	cm2_error_t error;
	void *contents;
	int fd;

	fd = pipe_holding(context, SAMPLE_LENGTH);
	if (fd < 0)
		return;
	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, cm2_read_exactly(fd, 0, &contents, &error),
	    CM2_ERR_INVALID, &error);
	TEST_CHECK(context, strstr(error.message, "cannot be trusted") !=
	    NULL && strstr(error.message, "changed size") == NULL,
	    "message: %s", error.message);
	(void)close(fd);
}

/* Where the host has procfs, a real such file is rejected the same way. */
static void
test_rejects_procfs_file(test_context_t *context)
{
	static const char procfs_file[] = "/proc/self/status";
	cm2_error_t error;
	size_t length;
	void *contents;

	if (access(procfs_file, R_OK) != 0)
		return;
	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, cm2_read_input(procfs_file, 1 << 20,
	    &contents, &length, &error), CM2_ERR_INVALID, &error);
}

/*
 * A buffer the host cannot provide is CM2_ERR_NOMEM, with nothing read.
 * The sanitizer runs set allocator_may_return_null, so malloc(3) returns
 * NULL there too instead of stopping the program.
 */
static void
test_out_of_memory(test_context_t *context)
{
	cm2_error_t error;
	void *contents;
	int fd;

	fd = pipe_holding(context, SAMPLE_LENGTH);
	if (fd < 0)
		return;
	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, cm2_read_exactly(fd, SIZE_MAX / 2,
	    &contents, &error), CM2_ERR_NOMEM, &error);
	(void)close(fd);
}

static const test_case_t cases[] = {
	TEST_CASE(test_reads_whole_file),
	TEST_CASE(test_reads_empty_file),
	TEST_CASE(test_rejects_what_is_not_a_file),
	TEST_CASE(test_stat_failure),
	TEST_CASE(test_read_failure),
	TEST_CASE(test_reads_exactly_the_expected_bytes),
	TEST_CASE(test_rejects_growth),
	TEST_CASE(test_rejects_shrinking),
	TEST_CASE(test_rejects_untrusted_zero_size),
	TEST_CASE(test_rejects_procfs_file),
	TEST_CASE(test_out_of_memory),
};

int
main(void)
{
	return (test_main("file", cases, CM2_NITEMS(cases)));
}

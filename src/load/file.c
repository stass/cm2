/* SPDX-License-Identifier: BSD-2-Clause */

#include <sys/types.h>
#include <sys/stat.h>

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>

#include "core/internal.h"
#include "load/file.h"

/*
 * The most one read(2) call asks for. macOS fails reads of more than
 * INT_MAX bytes with EINVAL, so a large file is read in pieces.
 */
#define MAX_READ_BYTES		((size_t)1 << 30)

static cm2_status_t	read_up_to(int fd, char *buffer, size_t capacity,
			    size_t *filled, cm2_error_t *error);

cm2_status_t
cm2_read_input(const char *path, size_t max_bytes, void **contents,
    size_t *length, cm2_error_t *error)
{
	cm2_status_t status;
	size_t size;
	int fd;

	if (max_bytes >= SIZE_MAX)
		cm2_fatal("cm2_read_input limit %zu leaves no room", max_bytes);

	/*
	 * O_NONBLOCK keeps open(2) from waiting for a writer when path is a
	 * FIFO; cm2_input_file_size() rejects it before any read. For a
	 * regular file the flag has no effect on reads.
	 */
	fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return (cm2_error_set_errno(error, errno, "cannot open"));

	status = cm2_input_file_size(fd, max_bytes, &size, error);
	if (status == CM2_OK)
		status = cm2_read_exactly(fd, size, contents, error);
	(void)close(fd);
	if (status != CM2_OK)
		return (status);

	*length = size;
	return (CM2_OK);
}

cm2_status_t
cm2_input_file_size(int fd, size_t max_bytes, size_t *size,
    cm2_error_t *error)
{
	struct stat file_info;

	if (fstat(fd, &file_info) != 0)
		return (cm2_error_set_errno(error, errno, "cannot stat"));
	if (!S_ISREG(file_info.st_mode))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "not a regular file"));
	if (file_info.st_size < 0 ||
	    (uintmax_t)file_info.st_size > max_bytes)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "file is %jd bytes, more than the %zu-byte limit",
		    (intmax_t)file_info.st_size, max_bytes));

	*size = (size_t)file_info.st_size;
	return (CM2_OK);
}

cm2_status_t
cm2_read_exactly(int fd, size_t expected, void **contents,
    cm2_error_t *error)
{
	cm2_status_t status;
	size_t filled;
	char *buffer;

	if (expected >= SIZE_MAX)
		cm2_fatal("cm2_read_exactly size %zu leaves no room", expected);

	/*
	 * One byte past the expected size: reading into it is how a file
	 * that grew is noticed, and it keeps the buffer from being empty.
	 */
	buffer = malloc(expected + 1);
	if (buffer == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "cannot allocate %zu bytes to read the file",
		    expected + 1));

	status = read_up_to(fd, buffer, expected + 1, &filled, error);
	if (status == CM2_OK && filled > 0 && expected == 0)
		/* Files of procfs and the like report size 0 and have data. */
		status = cm2_error_set(error, CM2_ERR_INVALID,
		    "file reports a size of 0 but has contents; its size "
		    "cannot be trusted");
	else if (status == CM2_OK && filled != expected)
		status = cm2_error_set(error, CM2_ERR_IO,
		    "file changed size while being read: %s than %zu bytes",
		    filled > expected ? "more" : "fewer", expected);
	if (status != CM2_OK) {
		free(buffer);
		return (status);
	}

	*contents = buffer;
	return (CM2_OK);
}

/* Read until end of file or until capacity bytes are in the buffer. */
static cm2_status_t
read_up_to(int fd, char *buffer, size_t capacity, size_t *filled,
    cm2_error_t *error)
{
	size_t total, request;
	ssize_t result;

	total = 0;
	while (total < capacity) {
		request = capacity - total;
		if (request > MAX_READ_BYTES)
			request = MAX_READ_BYTES;
		result = read(fd, buffer + total, request);
		if (result < 0) {
			if (errno == EINTR)
				continue;
			return (cm2_error_set_errno(error, errno,
			    "cannot read"));
		}
		if (result == 0)
			break;
		total += (size_t)result;
	}
	*filled = total;
	return (CM2_OK);
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Reading input files. Every file cm2 reads by path goes through
 * cm2_read_input(), which reads the whole file into memory once, within a
 * size limit the caller sets; everything cm2 does with the file (hashing,
 * parsing) then works on those bytes. Only regular files are accepted: a
 * FIFO or a device could block the reader or never end, and a directory is
 * never an input. Diagnostics do not include the path; the caller adds it.
 *
 * The two steps cm2_read_input() is built from are declared too, so the
 * tests can drive them with descriptors a path cannot produce (a closed
 * descriptor, a pipe that delivers more or fewer bytes than announced).
 */

#ifndef CM2_LOAD_FILE_H
#define CM2_LOAD_FILE_H

#include <stddef.h>

#include <cm2/error.h>

/*
 * Read all of the regular file at path, of at most max_bytes bytes, into a
 * buffer allocated with malloc(3), which the caller frees. The buffer has
 * one byte more than *length, so it is never empty; that byte is
 * unspecified.
 *
 * Fails with CM2_ERR_INVALID for a file that is not regular, is larger
 * than max_bytes or reports a size of 0 but has contents (as files of
 * procfs do), CM2_ERR_IO for a host failure or a file that changed size
 * while it was read, and CM2_ERR_NOMEM when the buffer cannot be
 * allocated. max_bytes must be less than SIZE_MAX.
 */
cm2_status_t	cm2_read_input(const char *path, size_t max_bytes,
		    void **contents, size_t *length, cm2_error_t *error);

/*
 * The size of the regular file open on fd, which must be at most
 * max_bytes. Fails as cm2_read_input() does.
 */
cm2_status_t	cm2_input_file_size(int fd, size_t max_bytes, size_t *size,
		    cm2_error_t *error);

/*
 * Read exactly expected bytes from fd, then check that the input ends
 * there, into a malloc(3)ed buffer of expected + 1 bytes. Fewer bytes, or
 * more, fail with CM2_ERR_IO: the file changed size after its size was
 * taken. Bytes where 0 were expected fail with CM2_ERR_INVALID instead:
 * the size was never trustworthy. expected must be less than SIZE_MAX.
 */
cm2_status_t	cm2_read_exactly(int fd, size_t expected, void **contents,
		    cm2_error_t *error);

#endif /* CM2_LOAD_FILE_H */

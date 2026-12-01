/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Platform-layer tests of platform/socket.h: the adoption of an inherited
 * descriptor as a stream socket.
 */

#include <sys/types.h>
#include <sys/socket.h>

#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "harness.h"
#include "platform/socket.h"

/*
 * Only an open stream socket is adopted, each other descriptor refused
 * by its number: a closed one, a pipe and a datagram socket. An adopted
 * socket whose peer has gone fails a send with EPIPE and raises no
 * SIGPIPE, which would end this test.
 */
static void
test_socket_adopt(test_context_t *context)
{
	char expected[64];
	cm2_error_t error;
	int fds[2];

	if (!TEST_REQUIRE(context, pipe(fds) == 0, "no pipe"))
		return;
	(void)close(fds[1]);
	cm2_error_clear(&error);
	(void)snprintf(expected, sizeof(expected), "descriptor %d is not open",
	    fds[1]);
	TEST_CHECK(context, cm2_socket_adopt(fds[1], &error) ==
	    CM2_ERR_INVALID && strcmp(error.message, expected) == 0,
	    "a closed descriptor: \"%s\"", error.message);
	(void)snprintf(expected, sizeof(expected),
	    "descriptor %d is not a stream socket", fds[0]);
	TEST_CHECK(context, cm2_socket_adopt(fds[0], &error) ==
	    CM2_ERR_INVALID && strcmp(error.message, expected) == 0,
	    "a pipe: \"%s\"", error.message);
	(void)close(fds[0]);

	if (!TEST_REQUIRE(context, socketpair(AF_UNIX, SOCK_DGRAM, 0, fds) ==
	    0, "no datagram socket pair"))
		return;
	TEST_CHECK(context, cm2_socket_adopt(fds[0], &error) ==
	    CM2_ERR_INVALID && strstr(error.message, "not a stream socket") !=
	    NULL, "a datagram socket: \"%s\"", error.message);
	(void)close(fds[0]);
	(void)close(fds[1]);

	if (!TEST_REQUIRE(context, socketpair(AF_UNIX, SOCK_STREAM, 0, fds) ==
	    0, "no stream socket pair"))
		return;
	TEST_CHECK_STATUS(context, cm2_socket_adopt(fds[0], &error), CM2_OK,
	    &error);
	(void)close(fds[1]);
	errno = 0;
	TEST_CHECK(context, cm2_socket_send(fds[0], "x", 1) < 0 &&
	    errno == EPIPE, "a send to a gone peer: errno %d", errno);
	(void)close(fds[0]);
}

static const test_case_t cases[] = {
	TEST_CASE(test_socket_adopt),
};

int
main(void)
{
	return (test_main("platform_socket", cases, CM2_NITEMS(cases)));
}

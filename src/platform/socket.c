/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The socket pair and the SIGPIPE-free send of platform/socket.h. macOS
 * has neither SOCK_CLOEXEC nor MSG_NOSIGNAL, so close-on-exec is set with
 * fcntl() right after the pair is made and SIGPIPE is switched off per
 * socket; Linux takes both as flags.
 */

#include <sys/types.h>
#include <sys/socket.h>
#include <sys/stat.h>

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stddef.h>
#include <unistd.h>

#include <cm2/error.h>

#include "platform/socket.h"

#if defined(__APPLE__)
#define SOCKETPAIR_FLAGS	0
#define SEND_FLAGS		0
#define HAVE_SO_NOSIGPIPE	1
#else
#define SOCKETPAIR_FLAGS	SOCK_CLOEXEC
#define SEND_FLAGS		MSG_NOSIGNAL
#define HAVE_SO_NOSIGPIPE	0
#endif

static int	configure_end(int fd);
static bool	suppress_sigpipe(int fd);

cm2_status_t
cm2_socketpair_stream(int fds[2], cm2_error_t *error)
{
	int saved_errno;

	if (socketpair(AF_UNIX, SOCK_STREAM | SOCKETPAIR_FLAGS, 0, fds) != 0)
		return (cm2_error_set_errno(error, errno,
		    "cannot create a socket pair"));
	if (configure_end(fds[0]) != 0 || configure_end(fds[1]) != 0) {
		saved_errno = errno;
		(void)close(fds[0]);
		(void)close(fds[1]);
		fds[0] = -1;
		fds[1] = -1;
		return (cm2_error_set_errno(error, saved_errno,
		    "cannot configure a socket pair"));
	}
	return (CM2_OK);
}

cm2_status_t
cm2_socket_adopt(int fd, cm2_error_t *error)
{
	struct stat status;
	socklen_t length;
	int type;

	if (fstat(fd, &status) != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "descriptor %d is not open", fd));
	type = -1;
	length = sizeof(type);
	if (!S_ISSOCK(status.st_mode) ||
	    getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &length) != 0 ||
	    type != SOCK_STREAM)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "descriptor %d is not a stream socket", fd));
	if (!suppress_sigpipe(fd))
		return (cm2_error_set_errno(error, errno,
		    "cannot configure descriptor %d", fd));
	return (CM2_OK);
}

ssize_t
cm2_socket_send(int fd, const void *bytes, size_t length)
{
	return (send(fd, bytes, length, SEND_FLAGS));
}

cm2_status_t
cm2_socket_nonblocking(int fd, cm2_error_t *error)
{
	int flags;

	flags = fcntl(fd, F_GETFL);
	if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0)
		return (cm2_error_set_errno(error, errno,
		    "cannot make the socket non-blocking"));
	return (CM2_OK);
}

/* Close-on-exec and no SIGPIPE, where the flags at creation do not. */
static int
configure_end(int fd)
{
#if HAVE_SO_NOSIGPIPE
	if (fcntl(fd, F_SETFD, FD_CLOEXEC) != 0)
		return (-1);
#endif
	return (suppress_sigpipe(fd) ? 0 : -1);
}

/*
 * No SIGPIPE from a send on fd: the socket's option on macOS; on Linux
 * cm2_socket_send() passes MSG_NOSIGNAL with every send instead.
 */
static bool
suppress_sigpipe(int fd)
{
#if HAVE_SO_NOSIGPIPE
	int on = 1;

	return (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on)) ==
	    0);
#else
	return (fd >= 0);
#endif
}

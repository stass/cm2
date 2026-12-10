/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Sockets in the platform layer: the stream socket pair that carries
 * felink, the check that takes an inherited descriptor as such a socket,
 * and a send that never raises SIGPIPE.
 *
 * A peer that closes its end makes the next send on the other end fail.
 * POSIX raises SIGPIPE then, which would kill cm2; macOS suppresses it per
 * socket (SO_NOSIGPIPE), Linux per call (MSG_NOSIGNAL). Both are hidden
 * here, so a send through cm2_socket_send() on a socket from
 * cm2_socketpair_stream() or cm2_socket_adopt() fails with EPIPE instead
 * on either host.
 */

#ifndef CM2_PLATFORM_SOCKET_H
#define CM2_PLATFORM_SOCKET_H

#include <sys/types.h>

#include <stddef.h>

#include <cm2/error.h>

/*
 * Create a connected AF_UNIX stream socket pair in fds, both ends
 * close-on-exec and both without SIGPIPE. A caller that hands one end to a
 * child maps it onto the child's descriptor explicitly, which clears
 * close-on-exec in the child only. CM2_ERR_IO on failure, with nothing
 * left open.
 */
cm2_status_t	cm2_socketpair_stream(int fds[2], cm2_error_t *error);

/*
 * Take descriptor fd, which the process inherited, as one end of a stream
 * socket: refuse it, with CM2_ERR_INVALID naming the descriptor, when it
 * is not open or is not a stream socket (a file, a pipe, a datagram
 * socket), and switch SIGPIPE off on it where the host does that per
 * socket, so that cm2_socket_send() on it fails with EPIPE once the peer
 * has gone. CM2_ERR_IO when the socket cannot be configured.
 */
cm2_status_t	cm2_socket_adopt(int fd, cm2_error_t *error);

/*
 * send(2) on a socket without SIGPIPE: returns what send() returns, with
 * errno EPIPE where the peer has closed its end.
 */
ssize_t		cm2_socket_send(int fd, const void *bytes, size_t length);

/*
 * Make fd non-blocking: a send with no room, or a read with nothing to
 * read, fails with EAGAIN instead of waiting. The descriptor's flag is
 * used rather than MSG_DONTWAIT, which the primary host ignores on
 * AF_UNIX stream sockets (a send with it still blocks; measured on macOS
 * 27, Apple M3 Max). CM2_ERR_IO on failure.
 */
cm2_status_t	cm2_socket_nonblocking(int fd, cm2_error_t *error);

#endif /* CM2_PLATFORM_SOCKET_H */

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The calls the felink session and the control channel make on their
 * sockets, as one table: read, send and wait. Everything but the tests
 * uses felink_system_io, the system's own calls; a test puts its own
 * table in their place to stand between them and the kernel, making a
 * send short or failed, a wait failed, or a move of the program's at an
 * exact point of the session's progress, which no timing can give.
 *
 * Each entry behaves as the system call it stands for, errno included:
 * recv as read(2), send as cm2_socket_send() (send(2) without SIGPIPE),
 * poll as poll(2).
 */

#ifndef CM2_FELINK_IO_H
#define CM2_FELINK_IO_H

#include <sys/types.h>

#include <poll.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct felink_io {
	ssize_t	(*recv)(void *context, int fd, void *bytes, size_t length);
	ssize_t	(*send)(void *context, int fd, const void *bytes,
		    size_t length);
	int	(*poll)(void *context, struct pollfd *fds, nfds_t count,
		    int timeout_ms);
	void	*context;
} felink_io_t;

/* The system's calls. */
extern const felink_io_t felink_system_io;

/*
 * Whether error, an errno of a call on a non-blocking socket, says only
 * that the call would have blocked (EAGAIN, or EWOULDBLOCK where it
 * differs): wait, and call again.
 */
bool	felink_io_would_block(int error);

#endif /* CM2_FELINK_IO_H */

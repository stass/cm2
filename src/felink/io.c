/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The system's socket calls for felink and the control channel
 * (felink/io.h).
 */

#include <sys/types.h>

#include <errno.h>
#include <poll.h>
#include <stdbool.h>
#include <stddef.h>
#include <unistd.h>

#include <cm2/cdefs.h>

#include "felink/io.h"
#include "platform/socket.h"

static ssize_t
system_recv(void *context CM2_UNUSED, int fd, void *bytes, size_t length)
{
	return (read(fd, bytes, length));
}

static ssize_t
system_send(void *context CM2_UNUSED, int fd, const void *bytes,
    size_t length)
{
	return (cm2_socket_send(fd, bytes, length));
}

static int
system_poll(void *context CM2_UNUSED, struct pollfd *fds, nfds_t count,
    int timeout_ms)
{
	return (poll(fds, count, timeout_ms));
}

const felink_io_t felink_system_io = {
	.recv = system_recv,
	.send = system_send,
	.poll = system_poll,
	.context = NULL,
};

bool
felink_io_would_block(int error)
{
	return (error == EAGAIN || error == EWOULDBLOCK);
}

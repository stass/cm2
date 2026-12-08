/*-
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * febi-echo: the cheapest possible peer for the FEBI channel of the
 * socket-channel build of the archived cm2-qemu-patches repository
 * (commit a69cf87),
 * for measuring the host cost of one forwarded access (research-methods
 * section 6.3).
 *
 *   febi-echo SOCKET LOG
 *
 * It does what febi-responder.rb does (connect to the Unix socket QEMU
 * listens on, answer every read with 0 and accept every write) and writes
 * the same log format, but it replies before it formats the log line, and
 * the log stays in a large stdio buffer until QEMU closes the channel. The
 * spacing of the time stamps of a guest loop of loads therefore measures
 * the round trip itself: QEMU's MMIO exit, the socket request and the
 * reply. SIGTERM or SIGINT ends it with the log written, so a run that is
 * stopped keeps its record. Build with
 *
 *   clang -std=c17 -O2 -Wall -Wextra -o febi-echo febi-echo.c
 *
 * Messages, all fields big-endian: a request is 20 bytes, u8 op ('R' or
 * 'W'), u8 size, u16 zero, u32 offset within the FEBI window, u32 data,
 * u64 guest virtual time in ns; a reply is 8 bytes, u8 status (0 = done),
 * three zero bytes, u32 data. Requests are not validated: every one gets a
 * "done" reply, and the log shows what arrived.
 */

#define	_POSIX_C_SOURCE	200809L

#include <sys/socket.h>
#include <sys/un.h>

#include <err.h>
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* The request's fields, by byte offset. */
#define	REQ_OP		0
#define	REQ_SIZE	1
#define	REQ_OFFSET	4
#define	REQ_DATA	8
#define	REQ_TIME	12
#define	REQUEST_SIZE	20
#define	REPLY_SIZE	8

#define	UNIT_SIZE	0x10000u
#define	LOG_BUFFER_SIZE	(1u << 22)
#define	CONNECT_ATTEMPTS	50
#define	CONNECT_RETRY_NSEC	100000000L	/* 0.1 s */

static volatile sig_atomic_t stop_requested;

static void
request_stop(int sig)
{
	(void)sig;
	stop_requested = 1;
}

/*
 * Install the stop handler without SA_RESTART, so a blocked read returns
 * EINTR and the main loop can finish the log.
 */
static void
catch_stop_signals(void)
{
	struct sigaction sa;

	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = request_stop;
	sigemptyset(&sa.sa_mask);
	if (sigaction(SIGTERM, &sa, NULL) != 0 ||
	    sigaction(SIGINT, &sa, NULL) != 0)
		err(1, "sigaction");
}

enum read_result { READ_OK, READ_END, READ_STOPPED };

/* Read exactly n bytes, or report the end of the stream or a stop. */
static enum read_result
read_exactly(int fd, uint8_t *buf, size_t n)
{
	size_t got;
	ssize_t r;

	for (got = 0; got < n; got += (size_t)r) {
		r = read(fd, buf + got, n - got);
		if (r == 0)
			return (READ_END);
		if (r < 0 && errno == EINTR && stop_requested)
			return (READ_STOPPED);
		if (r < 0 && errno == EINTR) {
			r = 0;
			continue;
		}
		if (r < 0)
			err(1, "read");
	}
	return (READ_OK);
}

static uint32_t
load_be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 |
	    (uint32_t)p[2] << 8 | (uint32_t)p[3]);
}

static int
connect_unix(const char *path)
{
	const struct timespec retry_wait = { 0, CONNECT_RETRY_NSEC };
	struct sockaddr_un addr;
	int attempt, fd;

	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	if (strlen(path) >= sizeof(addr.sun_path))
		errx(1, "%s: socket path too long", path);
	strcpy(addr.sun_path, path);

	/*
	 * QEMU creates the socket file when it binds and accepts connections
	 * only after it listens, so an early attempt is refused; retry.
	 */
	for (attempt = 1;; attempt++) {
		fd = socket(AF_UNIX, SOCK_STREAM, 0);
		if (fd < 0)
			err(1, "socket");
		if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0)
			return (fd);
		if ((errno != ECONNREFUSED && errno != ENOENT) ||
		    attempt == CONNECT_ATTEMPTS)
			err(1, "%s", path);
		close(fd);
		nanosleep(&retry_wait, NULL);
	}
}

static void
log_request(FILE *log, unsigned long seq, const uint8_t *req)
{
	uint64_t vtime;
	uint32_t offset, data;
	char op;

	op = (char)req[REQ_OP];
	offset = load_be32(req + REQ_OFFSET);
	data = op == 'W' ? load_be32(req + REQ_DATA) : 0;
	vtime = (uint64_t)load_be32(req + REQ_TIME) << 32 |
	    load_be32(req + REQ_TIME + 4);
	fprintf(log, "%lu %llu %c unit %u offset 0x%04x size %u data 0x%08x\n",
	    seq, (unsigned long long)vtime, op == 'R' || op == 'W' ? op : '?',
	    offset / UNIT_SIZE, offset % UNIT_SIZE, (unsigned)req[REQ_SIZE],
	    data);
}

int
main(int argc, char **argv)
{
	static char log_buffer[LOG_BUFFER_SIZE];
	const uint8_t reply[REPLY_SIZE] = { 0 };
	uint8_t req[REQUEST_SIZE];
	unsigned long seq;
	FILE *log;
	int fd;

	if (argc != 3) {
		fprintf(stderr, "usage: febi-echo SOCKET LOG\n");
		return (2);
	}
	log = fopen(argv[2], "w");
	if (log == NULL)
		err(1, "%s", argv[2]);
	setvbuf(log, log_buffer, _IOFBF, sizeof(log_buffer));
	catch_stop_signals();
	fd = connect_unix(argv[1]);

	/* Reply first, so formatting the log line stays out of the round trip. */
	for (seq = 0; read_exactly(fd, req, sizeof(req)) == READ_OK; seq++) {
		if (write(fd, reply, sizeof(reply)) != (ssize_t)sizeof(reply))
			err(1, "%s: reply", argv[1]);
		log_request(log, seq, req);
	}

	close(fd);
	if (fclose(log) != 0)
		err(1, "%s", argv[2]);
	return (0);
}

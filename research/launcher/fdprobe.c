/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * fdprobe.c: the child that the launcher's probes spawn. It reports what
 * it inherited from Ruby's Process.spawn, holds what it inherited for a
 * while, prints its argument vector, or starts another program with
 * SIGCHLD ignored or with SIGTERM blocked. Scratch measurement for
 * docs/host-measurements.md
 * section 10: the helper of spawnprobe.rb, chldprobe.rb, pipeprobe.rb,
 * lockprobe.rb and spawnformprobe.rb, for docs/design-frontend.md 6.8,
 * 10.5 and 13; outside the build and make check. Build it as that
 * section's Run block does, into a scratch directory outside the tree:
 *
 *	cc -std=c17 -O2 -Wall -o "$OUT/fdprobe" research/launcher/fdprobe.c
 *
 *	fdprobe report LABEL
 *		print the open descriptors 0-255 with their close-on-exec
 *		flag, whether the process leads its own process group, the
 *		blocked signals, every signal whose disposition is not the
 *		default, and the environment.
 *	fdprobe hold LABEL
 *		print the same report, then sleep for 60 s holding every
 *		descriptor it inherited. The bound means a probe that dies
 *		leaves no child behind for long.
 *	fdprobe ignore-chld PROGRAM [ARG ...]
 *		set SIGCHLD to SIG_IGN and exec PROGRAM, so that PROGRAM
 *		starts with an ignored SIGCHLD.
 *	fdprobe block-term PROGRAM [ARG ...]
 *		add SIGTERM to the blocked signals and exec PROGRAM, so
 *		that PROGRAM starts with SIGTERM blocked: execve(2) keeps
 *		the signal mask.
 *	FDPROBE_ARGS=1 fdprobe [ARG ...]
 *		print the argument count and every argument, argv[0]
 *		included, each between braces. The environment selects this
 *		mode, before any other, so that the arguments under test are
 *		the whole argument vector; the other modes must run without
 *		FDPROBE_ARGS.
 */

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern char **environ;

static void
report(const char *label)
{
	struct sigaction action;
	sigset_t blocked;
	int flags;

	printf("[%s] pid %d pgrp %d leader %s\n", label, (int)getpid(),
	    (int)getpgrp(), getpgrp() == getpid() ? "yes" : "no");
	printf("[%s] open fds:", label);
	for (int fd = 0; fd < 256; fd++) {
		flags = fcntl(fd, F_GETFD);
		if (flags == -1)
			continue;
		printf(" %d%s", fd, (flags & FD_CLOEXEC) != 0 ? "(cloexec)" :
		    "");
	}
	printf("\n");
	sigemptyset(&blocked);
	sigprocmask(SIG_BLOCK, NULL, &blocked);
	printf("[%s] blocked:", label);
	for (int sig = 1; sig < NSIG; sig++)
		if (sigismember(&blocked, sig))
			printf(" %d(%s)", sig, strsignal(sig));
	printf("\n[%s] not default:", label);
	for (int sig = 1; sig < NSIG; sig++) {
		if (sigaction(sig, NULL, &action) != 0)
			continue;
		if (action.sa_handler == SIG_IGN)
			printf(" %d(%s)=ignore", sig, strsignal(sig));
		else if (action.sa_handler != SIG_DFL)
			printf(" %d(%s)=handler", sig, strsignal(sig));
	}
	printf("\n[%s] environment:", label);
	for (char **entry = environ; *entry != NULL; entry++)
		printf(" {%s}", *entry);
	printf("\n");
	fflush(stdout);
}

static void
print_arguments(int argc, char *argv[])
{
	printf("argc %d:", argc);
	for (int i = 0; i < argc; i++)
		printf(" {%s}", argv[i]);
	printf("\n");
	fflush(stdout);
}

static void
usage(void)
{
	fprintf(stderr, "usage: fdprobe report LABEL\n"
	    "       fdprobe hold LABEL\n"
	    "       fdprobe ignore-chld PROGRAM [ARG ...]\n"
	    "       fdprobe block-term PROGRAM [ARG ...]\n"
	    "       FDPROBE_ARGS=1 fdprobe [ARG ...]\n");
}

int
main(int argc, char *argv[])
{
	if (getenv("FDPROBE_ARGS") != NULL) {
		print_arguments(argc, argv);
		return (0);
	}
	if (argc == 3 && strcmp(argv[1], "report") == 0) {
		report(argv[2]);
		return (0);
	}
	if (argc == 3 && strcmp(argv[1], "hold") == 0) {
		report(argv[2]);
		sleep(60);
		return (0);
	}
	if (argc >= 3 && strcmp(argv[1], "ignore-chld") == 0) {
		signal(SIGCHLD, SIG_IGN);
		execv(argv[2], argv + 2);
		fprintf(stderr, "fdprobe: exec %s: %s\n", argv[2],
		    strerror(errno));
		return (1);
	}
	if (argc >= 3 && strcmp(argv[1], "block-term") == 0) {
		sigset_t term;

		sigemptyset(&term);
		sigaddset(&term, SIGTERM);
		if (sigprocmask(SIG_BLOCK, &term, NULL) != 0) {
			fprintf(stderr, "fdprobe: sigprocmask: %s\n",
			    strerror(errno));
			return (1);
		}
		execv(argv[2], argv + 2);
		fprintf(stderr, "fdprobe: exec %s: %s\n", argv[2],
		    strerror(errno));
		return (1);
	}
	usage();
	return (1);
}

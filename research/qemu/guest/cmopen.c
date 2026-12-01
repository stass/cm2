/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * cmopen: the guest side of the FEBI round-trip test. Runs inside SunOS
 * 4.1.4 on QEMU's SPARCserver 600MP model with the CM driver in the kernel,
 * and is built there with SunOS's own compiler, which accepts only
 * pre-ANSI C:
 *
 *   cc -o cmopen cmopen.c
 *   cmopen [COUNT]
 *
 * It opens the generic device /dev/cm read-write and leaves it open, which
 * shows that a program can open the device a CM program uses; then it
 * opens unit 0's diagnostic device /dev/cmx0 (minor 64), whose mmap the
 * driver allows, maps unit 0's FEBI registers into its address space
 * through that device, and loads the control register COUNT times
 * (default 1000). Every load is a VME access that the patched QEMU
 * forwards to the FEBI peer, so the peer's log shows a run of COUNT
 * identical reads whose time stamps measure one forwarded access. Built
 * without -O, so the compiler keeps every load in the loop. With no FEBI
 * attached, unit 0 does not attach and the mmap panics the kernel
 * (research survey section 10).
 */
#include <stdio.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/types.h>
#include <sys/mman.h>
#include <sys/time.h>

#define	REGS_MAP_SIZE	4096	/* one page holds the control register */

main(argc, argv)
int argc;
char **argv;
{
	int cm_fd, diag_fd, i, n;
	long *regs, v;
	struct timeval t0, t1;
	double us;

	n = argc > 1 ? atoi(argv[1]) : 1000;
	cm_fd = open("/dev/cm", O_RDWR);
	printf("open /dev/cm: fd %d errno %d\n", cm_fd, cm_fd < 0 ? errno : 0);
	diag_fd = open("/dev/cmx0", O_RDWR);
	printf("open /dev/cmx0: fd %d errno %d\n", diag_fd,
	    diag_fd < 0 ? errno : 0);
	if (diag_fd < 0)
		exit(1);
	regs = (long *)mmap((caddr_t)0, REGS_MAP_SIZE, PROT_READ | PROT_WRITE,
	    MAP_SHARED, diag_fd, (off_t)0);
	if ((long)regs == -1) {
		perror("mmap");
		exit(1);
	}

	/* The guest's clock is coarse; the peer's time stamps are the measure. */
	v = 0;
	gettimeofday(&t0, (struct timezone *)0);
	for (i = 0; i < n; i++)
		v = regs[0];
	gettimeofday(&t1, (struct timezone *)0);
	us = (t1.tv_sec - t0.tv_sec) * 1e6 + (t1.tv_usec - t0.tv_usec);
	printf("%d CSR reads: %.0f us, %.2f us each, last 0x%lx\n",
	    n, us, us / n, v);
	exit(0);
}

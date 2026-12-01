/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * router-narrow-rt: a Paris program that checks the router's simplest
 * sends on the cold-booted machine. Runs inside SunOS 4.1.4 on QEMU's
 * SPARCserver 600MP model with the CM software installed, attached to
 * cm2-emu's CM-2, and is built there with SunOS's own compiler, which
 * accepts only pre-ANSI C, against the installed Paris library:
 *
 *   cc -Bstatic -o rts router-narrow-rt.c -lparis -lm
 *   cmattach rts
 *
 * It prints the machine's processor count and cube address length, then
 * reads back, at processors 0, 1, 2, 37 and the last of an 8K machine:
 *
 * - "self", each processor's own send address (CM_my_send_address),
 *   which needs no router: it reads p at processor p;
 * - "val", the value each processor sends, 0x10000 plus its address;
 * - "got" after a 32-bit CM_send_with_overwrite_1L of val to the
 *   processor's own address, into a destination filled with 0xdead
 *   first: a send that delivers reads 0x10000 + p at processor p;
 * - "addr", each processor's address plus 1, modulo the machine size;
 * - "got" after the same send to addr: processor p reads 0x10000 +
 *   p - 1, and processor 0 reads 0x10000 plus the last address.
 *
 * A destination still reading dead is a send that delivered nothing.
 * setbuf makes every line reach the console before the next CM call, so
 * a stop or a hang shows how far the program got.
 */
#include <stdio.h>
#include <cm/paris.h>

int probe[5] = { 0, 1, 2, 37, 8191 };

show(name, f, len)
char *name;
CM_field_id_t f;
unsigned len;
{
	int i;

	printf("%s:", name);
	for (i = 0; i < 5; i++)
		printf(" %d=%x", probe[i],
		    CM_u_read_from_processor_1L(probe[i], f, len));
	printf("\n");
}

main()
{
	CM_field_id_t self, addr, val, dst;
	unsigned n;

	setbuf(stdout, NULL);
	CM_init();
	n = CM_cube_address_length;
	printf("procs %d cube-address-length %u\n",
	    CM_physical_processors_limit, n);
	self = CM_allocate_heap_field(n);
	addr = CM_allocate_heap_field(n);
	val = CM_allocate_heap_field(32);
	dst = CM_allocate_heap_field(32);

	CM_my_send_address(self);
	show("self", self, n);
	CM_u_move_constant_1L(val, 0, 32);
	CM_u_move_1L(val, self, n);
	CM_u_add_constant_2_1L(val, 0x10000, 32);
	show("val", val, 32);

	CM_u_move_constant_1L(dst, 0xdead, 32);
	printf("send to self\n");
	CM_send_with_overwrite_1L(dst, self, val, 32, CM_no_field);
	show("got", dst, 32);

	CM_u_move_constant_1L(dst, 0xdead, 32);
	CM_u_move_1L(addr, self, n);
	CM_u_add_constant_2_1L(addr, 1, n);
	show("addr", addr, n);
	printf("send to self+1\n");
	CM_send_with_overwrite_1L(dst, addr, val, 32, CM_no_field);
	show("got", dst, 32);
	printf("done\n");
	exit(0);
}

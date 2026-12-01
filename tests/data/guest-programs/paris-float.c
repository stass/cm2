/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * paris-float: Paris floating point on every processor of the attached
 * CM-2, for the WTL3132 cold-boot test
 * (tests/frontend-tools/test-launcher-coldboot-wtl3132.rb). The test
 * types this file into the SunOS guest, compiles it there against the
 * Paris library,
 *
 *     cc -o paris-float paris-float.c -L/usr/local/lib -lparis -lm
 *
 * runs it under cmattach and compares every word it prints with values
 * the test computes on the host.
 *
 * It is a guest program, built in the guest only, never on the host. It
 * is K&R C, functions defined without prototypes, the dialect in which
 * the guest's cc compiled the Paris programs of the FPU run
 * (historical/qemu/runs/fpu-1, scripts/fpt*.c).
 *
 * Every processor computes, from its own send address id:
 *
 *   single precision      a = id + 1, b = 3, q = a / b, s = sqrt(a),
 *                         s1 = sqrt(a) in place, m = q * s, c = m + q,
 *                         t = c - a, d = b / a, sq = a * a,
 *                         r = sqrt(sq), and ctx, which holds 7 and takes
 *                         its square root in place on processor 2 alone;
 *   double precision      the same a, b, q, s, m, c, t and d.
 *
 * Why each is there. The single add, subtract, multiply and divide run
 * on the WTL3132 and must give the IEEE results. The single square
 * roots, out of place, in place and under a context, take TMC's
 * WTL3132 routine, whose words lie below the IEEE root at most
 * operands, and sq gives r roots of exact squares; the global sum of d
 * takes the WTL3132's reduction. Those words tell the FPU path from
 * the bit-serial one: on the machine without an FPU the same program
 * gives the IEEE roots and the sum 41e61dd7, where the WTL3132 machine
 * gives 41e61dd6 (historical/qemu/runs/fpu-1, README, "Paris floating
 * point against IEEE single and double"). The WTL3132 is a
 * single-precision part (manual section 6.3), so the double fields
 * check the path Paris takes without it on the same machine.
 *
 * Then it prints, one line each, the processors it samples, in decimal,
 * each field's words at those processors, and the global sum of the
 * single d over every processor. Each of those lines is a name and
 * words of lowercase hex: one of 8 digits for a single, one of 16, most
 * significant first, for a double. The test parses this output and
 * expects exactly these lines in this order, so a change to the format
 * or the order is a change to the test.
 */

#include <stdio.h>
#include <cm/paris.h>

/* Paris names a float format by its significand and exponent lengths. */
#define SINGLE_SIGNIFICAND	23
#define SINGLE_EXPONENT		8
#define DOUBLE_SIGNIFICAND	52
#define DOUBLE_EXPONENT		11

/*
 * The processors whose words are printed: the first three, one past the
 * middle and the last of an 8,192-processor machine.
 */
#define SAMPLE_COUNT	5
static int sample_processors[SAMPLE_COUNT] = { 0, 1, 2, 4097, 8191 };

static void
print_samples()
{
	int i;

	printf("procs");
	for (i = 0; i < SAMPLE_COUNT; i++)
		printf(" %d", sample_processors[i]);
	printf("\n");
}

static void
print_single(name, field)
char *name;
CM_field_id_t field;
{
	unsigned word;
	int i;

	printf("%s", name);
	for (i = 0; i < SAMPLE_COUNT; i++) {
		word = CM_u_read_from_processor_1L(sample_processors[i],
		    field, 32);
		printf(" %08x", word);
	}
	printf("\n");
}

/*
 * A double field holds its low word at bit 0 and its high word at bit
 * 32; the line gives the high word first.
 */
static void
print_double(name, field)
char *name;
CM_field_id_t field;
{
	unsigned high_word, low_word;
	CM_field_id_t high_half;
	int i;

	high_half = CM_add_offset_to_field_id(field, 32);
	printf("%s", name);
	for (i = 0; i < SAMPLE_COUNT; i++) {
		low_word = CM_u_read_from_processor_1L(sample_processors[i],
		    field, 32);
		high_word = CM_u_read_from_processor_1L(sample_processors[i],
		    high_half, 32);
		printf(" %08x%08x", high_word, low_word);
	}
	printf("\n");
}

int
main()
{
	CM_field_id_t id, a, b, q, s, s1, m, c, t, d, sq, r, ctx;
	CM_field_id_t da, db, dq, ds, dm, dc, dt, dd;
	union {
		float value;
		unsigned bits;
	} sum_d;

	CM_init();
	id = CM_allocate_heap_field(32);
	a = CM_allocate_heap_field(32);
	b = CM_allocate_heap_field(32);
	q = CM_allocate_heap_field(32);
	s = CM_allocate_heap_field(32);
	s1 = CM_allocate_heap_field(32);
	m = CM_allocate_heap_field(32);
	c = CM_allocate_heap_field(32);
	t = CM_allocate_heap_field(32);
	d = CM_allocate_heap_field(32);
	sq = CM_allocate_heap_field(32);
	r = CM_allocate_heap_field(32);
	ctx = CM_allocate_heap_field(32);
	da = CM_allocate_heap_field(64);
	db = CM_allocate_heap_field(64);
	dq = CM_allocate_heap_field(64);
	ds = CM_allocate_heap_field(64);
	dm = CM_allocate_heap_field(64);
	dc = CM_allocate_heap_field(64);
	dt = CM_allocate_heap_field(64);
	dd = CM_allocate_heap_field(64);

	CM_set_context();
	CM_u_move_zero_1L(id, 32);
	CM_my_send_address(id);

	CM_f_u_float_2_2L(a, id, 32, SINGLE_SIGNIFICAND, SINGLE_EXPONENT);
	CM_f_add_constant_2_1L(a, 1.0, SINGLE_SIGNIFICAND, SINGLE_EXPONENT);
	CM_f_move_constant_1L(b, 3.0, SINGLE_SIGNIFICAND, SINGLE_EXPONENT);
	CM_f_divide_3_1L(q, a, b, SINGLE_SIGNIFICAND, SINGLE_EXPONENT);
	CM_f_sqrt_2_1L(s, a, SINGLE_SIGNIFICAND, SINGLE_EXPONENT);
	CM_f_move_1L(s1, a, SINGLE_SIGNIFICAND, SINGLE_EXPONENT);
	CM_f_sqrt_1_1L(s1, SINGLE_SIGNIFICAND, SINGLE_EXPONENT);
	CM_f_multiply_3_1L(m, q, s, SINGLE_SIGNIFICAND, SINGLE_EXPONENT);
	CM_f_add_3_1L(c, m, q, SINGLE_SIGNIFICAND, SINGLE_EXPONENT);
	CM_f_subtract_3_1L(t, c, a, SINGLE_SIGNIFICAND, SINGLE_EXPONENT);
	CM_f_divide_3_1L(d, b, a, SINGLE_SIGNIFICAND, SINGLE_EXPONENT);
	CM_f_multiply_3_1L(sq, a, a, SINGLE_SIGNIFICAND, SINGLE_EXPONENT);
	CM_f_sqrt_2_1L(r, sq, SINGLE_SIGNIFICAND, SINGLE_EXPONENT);

	/*
	 * The context limits the in-place square root to processor 2; the
	 * other processors keep 7.
	 */
	CM_f_move_constant_1L(ctx, 7.0, SINGLE_SIGNIFICAND, SINGLE_EXPONENT);
	CM_u_eq_constant_1L(id, 2, 32);
	CM_logand_context_with_test();
	CM_f_sqrt_1_1L(ctx, SINGLE_SIGNIFICAND, SINGLE_EXPONENT);
	CM_set_context();

	CM_f_u_float_2_2L(da, id, 32, DOUBLE_SIGNIFICAND, DOUBLE_EXPONENT);
	CM_f_add_constant_2_1L(da, 1.0, DOUBLE_SIGNIFICAND, DOUBLE_EXPONENT);
	CM_f_move_constant_1L(db, 3.0, DOUBLE_SIGNIFICAND, DOUBLE_EXPONENT);
	CM_f_divide_3_1L(dq, da, db, DOUBLE_SIGNIFICAND, DOUBLE_EXPONENT);
	CM_f_sqrt_2_1L(ds, da, DOUBLE_SIGNIFICAND, DOUBLE_EXPONENT);
	CM_f_multiply_3_1L(dm, dq, ds, DOUBLE_SIGNIFICAND, DOUBLE_EXPONENT);
	CM_f_add_3_1L(dc, dm, dq, DOUBLE_SIGNIFICAND, DOUBLE_EXPONENT);
	CM_f_subtract_3_1L(dt, dc, da, DOUBLE_SIGNIFICAND, DOUBLE_EXPONENT);
	CM_f_divide_3_1L(dd, db, da, DOUBLE_SIGNIFICAND, DOUBLE_EXPONENT);

	/*
	 * The global sum of singles is a single returned as a double, so
	 * the conversion back to float is exact.
	 */
	sum_d.value = CM_global_f_add_1L(d, SINGLE_SIGNIFICAND,
	    SINGLE_EXPONENT);

	print_samples();
	print_single("f_a", a);
	print_single("f_b", b);
	print_single("f_q", q);
	print_single("f_s", s);
	print_single("f_s1", s1);
	print_single("f_m", m);
	print_single("f_c", c);
	print_single("f_t", t);
	print_single("f_d", d);
	print_single("f_sq", sq);
	print_single("f_r", r);
	print_single("f_ctx", ctx);
	printf("f_sum_d %08x\n", sum_d.bits);
	print_double("d_a", da);
	print_double("d_b", db);
	print_double("d_q", dq);
	print_double("d_s", ds);
	print_double("d_m", dm);
	print_double("d_c", dc);
	print_double("d_t", dt);
	print_double("d_d", dd);
	exit(0);
}

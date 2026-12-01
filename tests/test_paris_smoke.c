/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * A small Paris program driven through the native API, with no front
 * end: constants moved into fields of every processor, a value written
 * into one processor, an unsigned add and multiply, two global
 * reductions and a read of one processor, each as the macroinstruction
 * the Paris library issues for it, on the 8,192-processor CM-2 of
 * tests/data/cm2-8k.conf (machine_drive_config()) booted with
 * cm2_machine_boot() from CMOST 6.1.1's CM-2 image (research survey
 * section 34). With the variable set the cases take about 40 s of a
 * suite run on the primary host.
 *
 * CM2_RUNTIME_DIR names the cm-runtime-6104 directory, whose
 * microcode-cm2/ holds the image and its symbol file; the cases are
 * skipped, with a message, when it is unset. Every routine's dispatch
 * code comes from the user's symbol file at run time, through
 * cm2_machine_issue(); this file names routines only.
 *
 * Paris operations and routines. TMC's Lisp Paris of CMSS 6.1 (tape 2,
 * cm-optional paris/hardware/) implements each operation used here by
 * one macroinstruction, whose words its generated host stub writes
 * (integer/f6101/integer-entrypoints.lisp; the word formats of manual
 * Appendix E, the first operand in bits 19:0 of the first word):
 *
 * - CM:u-move-const-always-1L with a length below 32 issues
 *   MOVE-CONSTANT-INTERNAL-ALWAYS, the destination and the length, and
 *   then writes the constant as one raw word (integer/f6101/
 *   paris-move-constants.lisp, initial-paris-functions.lisp);
 * - CM:u-write-to-processor-1L issues PHYSICAL-WRITE-PROCESSOR-N, the
 *   processor, the destination and the length, then the value as one raw
 *   word; at a VP ratio of 1 the send address is the physical processor
 *   and the location the field's own (paris-transfer-functions.lisp);
 * - CM:u-add-3-1L issues U-ADD-3 (add-subtract.lisp);
 * - CM:u-multiply-3-3L issues OCM:UNSIGNED-MULTIPLY (mult-divide.lisp);
 * - CM:global-logior-1L of a one-bit field issues OCMI::GLOBAL-LOGIOR-1,
 *   whose answer is bit 0 of one word (global-ops.lisp);
 * - CM:global-u-max-1L issues OCM:GLOBAL-UNSIGNED-MAX, whose answer is a
 *   word that is 0 when no processor is selected, then the maximum,
 *   16 bits per word in bits 15:0, the most significant word first
 *   (paris-globals.lisp, global-ops.lisp).
 *
 * The routines take field addresses where Paris takes field IDs: the
 * library turns an ID into the field's location before it issues the
 * routine (the with-vp-fields-in-cm forms of the files above).
 *
 * The machine's state. A fresh boot is not cold boot (manual 16.4), and
 * these routines rest on some of what cold boot sets up: the machine and
 * its basic cold-boot set-up are tests/support/paris_machine.h's, which
 * issues a subset of cold boot's own macroinstructions with the values
 * the cold-boot fixture records. Nothing is written through any other
 * path.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/config.h>
#include <cm2/machine.h>

#include "support/paris_machine.h"
#include "harness.h"

/* A microcycle limit no case reaches unless a routine runs away. */
#define MICROCYCLES		UINT64_C(100000000)

/*
 * The program's fields, in the VP memory above 0x600: two 24-bit
 * sources, their 24-bit sum and their 32-bit product.
 */
#define FIELD_A			UINT32_C(0x1000)
#define FIELD_B			UINT32_C(0x1020)
#define FIELD_SUM		UINT32_C(0x1040)
#define FIELD_PRODUCT		UINT32_C(0x1060)
#define SOURCE_LENGTH		UINT32_C(24)
#define PRODUCT_LENGTH		UINT32_C(32)

/*
 * The values: A and B everywhere; B replaced in one processor by a value
 * whose sum with A carries out of 24 bits and whose product overflows 32
 * bits; and one processor taken out of the context.
 */
#define VALUE_A			UINT32_C(0x001234)
#define VALUE_B			UINT32_C(0x00abcd)
#define TARGET_PROCESSOR	UINT32_C(37)
#define TARGET_B		UINT32_C(0xffffff)
#define UNSELECTED_PROCESSOR	UINT32_C(100)

/* A 32-bit constant with equal halves (see test_sprint_routines). */
#define CONSTANT_32		UINT32_C(0xa5a5a5a5)
#define FIELD_CONSTANT		UINT32_C(0x1080)

/* What one field must hold in each kind of processor after a step. */
typedef struct field_expectation {
	const char	*name;
	uint32_t	 address;
	uint32_t	 length;
	uint32_t	 others;	/* every other processor */
	uint32_t	 target;	/* TARGET_PROCESSOR */
	uint32_t	 unselected;	/* UNSELECTED_PROCESSOR */
} field_expectation_t;

/* Check a field in every processor against its expectation. */
static bool
check_field(test_context_t *context, const paris_machine_t *pm,
    const field_expectation_t *expected)
{
	uint32_t values[PARIS_PROCESSORS], wanted;

	if (!paris_read_field(context, pm, expected->address,
	    expected->length, values))
		return (false);
	for (uint32_t p = 0; p < PARIS_PROCESSORS; p++) {
		if (p == TARGET_PROCESSOR)
			wanted = expected->target;
		else if (p == UNSELECTED_PROCESSOR)
			wanted = expected->unselected;
		else
			wanted = expected->others;
		if (!TEST_REQUIRE(context, values[p] == wanted, "%s in "
		    "processor %u is 0x%x, expected 0x%x", expected->name,
		    (unsigned int)p, values[p], wanted))
			return (false);
	}
	return (true);
}

/*
 * The operands: the two source fields everywhere, the target's B and the
 * unselected processor's context flag, each checked [PARIS60 pp.
 * 374-375, 687]. A constant moved "always" ignores the context, and a
 * write to one processor is unconditional.
 */
static bool
store_operands(test_context_t *context, const paris_machine_t *pm)
{
	const paris_step_t steps[] = {
		/* destination; length; the constant. */
		PARIS_STEP("MOVE-CONSTANT-INTERNAL-ALWAYS", FIELD_A,
		    SOURCE_LENGTH, VALUE_A),
		PARIS_STEP("MOVE-CONSTANT-INTERNAL-ALWAYS", FIELD_B,
		    SOURCE_LENGTH, VALUE_B),
		/* processor; 0 : destination; 0 : length; the value. */
		PARIS_STEP("PHYSICAL-WRITE-PROCESSOR-N", TARGET_PROCESSOR,
		    PARIS_WORD_12_20(0, FIELD_B),
		    PARIS_WORD_12_20(0, SOURCE_LENGTH), TARGET_B),
		PARIS_STEP("PHYSICAL-WRITE-PROCESSOR-N", UNSELECTED_PROCESSOR,
		    PARIS_WORD_12_20(0, PARIS_CONTEXT_FLAG),
		    PARIS_WORD_12_20(0, 1), 0),
	};
	const field_expectation_t a = { .name = "A", .address = FIELD_A,
	    .length = SOURCE_LENGTH, .others = VALUE_A, .target = VALUE_A,
	    .unselected = VALUE_A };
	const field_expectation_t b = { .name = "B", .address = FIELD_B,
	    .length = SOURCE_LENGTH, .others = VALUE_B, .target = TARGET_B,
	    .unselected = VALUE_B };
	const field_expectation_t context_flag = {
	    .name = "the context flag", .address = PARIS_CONTEXT_FLAG,
	    .length = 1, .others = 1, .target = 1, .unselected = 0 };

	return (paris_issue_steps(context, pm, steps, CM2_NITEMS(steps)) &&
	    check_field(context, pm, &a) &&
	    check_field(context, pm, &b) &&
	    check_field(context, pm, &context_flag));
}

/*
 * The arithmetic, conditional on the context, so the unselected
 * processor keeps the fresh machine's zeros in its result fields and
 * flags [PARIS60 pp. 107-108, 390].
 *
 * Sum = A + B in 24 bits: 0x00be01, with no carry and no overflow; in
 * the target 0x001234 + 0xffffff = 0x1001233, so 0x001233 with the carry
 * out of the high bit and the overflow set.
 *
 * Product = A * B, sources of 24 bits into 32: 0x0c374fa4 fits, so the
 * overflow is clear; in the target 0x001234 * 0xffffff = 0x1233ffedcc
 * does not, so the field holds the low 32 bits, 0x33ffedcc, and the
 * overflow is set. The multiply computes no carry, so the carry flag
 * keeps the add's.
 */
static bool
compute(test_context_t *context, const paris_machine_t *pm)
{
	/* destination; length : source 1; 0 : source 2. */
	const uint32_t add[] = { FIELD_SUM,
	    PARIS_WORD_12_20(SOURCE_LENGTH, FIELD_A),
	    PARIS_WORD_12_20(0, FIELD_B) };
	/*
	 * destination; destination length : source 1; source 1 length :
	 * source 2; source 2 length : 0.
	 */
	const uint32_t multiply[] = { FIELD_PRODUCT,
	    PARIS_WORD_12_20(PRODUCT_LENGTH, FIELD_A),
	    PARIS_WORD_12_20(SOURCE_LENGTH, FIELD_B),
	    PARIS_WORD_12_20(SOURCE_LENGTH, 0) };
	const field_expectation_t sum = { .name = "the sum",
	    .address = FIELD_SUM, .length = SOURCE_LENGTH, .others = 0x00be01,
	    .target = 0x001233, .unselected = 0 };
	const field_expectation_t carry = { .name = "the carry flag",
	    .address = PARIS_CARRY_FLAG, .length = 1, .others = 0, .target = 1,
	    .unselected = 0 };
	const field_expectation_t overflow = { .name = "the overflow flag",
	    .address = PARIS_OVERFLOW_FLAG, .length = 1, .others = 0,
	    .target = 1, .unselected = 0 };
	const field_expectation_t product = { .name = "the product",
	    .address = FIELD_PRODUCT, .length = PRODUCT_LENGTH,
	    .others = 0x0c374fa4, .target = 0x33ffedcc, .unselected = 0 };

	if (!paris_issue(context, pm, "U-ADD-3", add, CM2_NITEMS(add)) ||
	    !check_field(context, pm, &sum) ||
	    !check_field(context, pm, &carry) ||
	    !check_field(context, pm, &overflow))
		return (false);

	return (paris_issue(context, pm, "OCM:UNSIGNED-MULTIPLY", multiply,
	    CM2_NITEMS(multiply)) &&
	    check_field(context, pm, &product) &&
	    check_field(context, pm, &overflow) &&
	    check_field(context, pm, &carry));
}

/*
 * The reductions over the selected processors, the unselected one left
 * out [PARIS60 pp. 262, 270]: the logior of the carry flag is 1, set in
 * the target only; the logior of the sum's bit 23 is 0, clear in every
 * sum; and the unsigned maximum of the sum is 0x00be01, which sets the
 * test flag where the sum equals it, clears it in the target and leaves
 * the unselected processor's alone.
 */
static void
reduce(test_context_t *context, const paris_machine_t *pm)
{
	const uint32_t carry_or[] = { PARIS_CARRY_FLAG };
	const uint32_t high_bit_or[] = { FIELD_SUM + SOURCE_LENGTH - 1 };
	const uint32_t maximum[] = { FIELD_SUM,
	    PARIS_WORD_12_20(0, SOURCE_LENGTH) };
	const field_expectation_t test_flag = { .name = "the test flag",
	    .address = PARIS_TEST_FLAG, .length = 1, .others = 1, .target = 0,
	    .unselected = 0 };
	uint32_t answers[3];

	if (paris_issue(context, pm, "OCMI::GLOBAL-LOGIOR-1", carry_or,
	    CM2_NITEMS(carry_or)) &&
	    paris_read_answers(context, pm, "the carry's logior", answers, 1))
		TEST_CHECK(context, (answers[0] & 1u) == 1, "the logior of "
		    "the carry flag answered 0x%08x", answers[0]);
	if (paris_issue(context, pm, "OCMI::GLOBAL-LOGIOR-1", high_bit_or,
	    CM2_NITEMS(high_bit_or)) &&
	    paris_read_answers(context, pm, "bit 23's logior", answers, 1))
		TEST_CHECK(context, (answers[0] & 1u) == 0, "the logior of "
		    "the sum's bit 23 answered 0x%08x", answers[0]);

	/* A processor was selected; then bits 23:16; then bits 15:0. */
	if (!paris_issue(context, pm, "OCM:GLOBAL-UNSIGNED-MAX", maximum,
	    CM2_NITEMS(maximum)) ||
	    !paris_read_answers(context, pm, "the maximum", answers, 3))
		return;
	TEST_CHECK(context, (answers[0] & 0xffffu) == 1 &&
	    ((answers[1] & 0xffffu) << 16 | (answers[2] & 0xffffu)) ==
	    0x00be01, "the maximum answered 0x%08x 0x%08x 0x%08x", answers[0],
	    answers[1], answers[2]);
	check_field(context, pm, &test_flag);
}

/*
 * The program up to its reductions: the set-up cold boot would have
 * done, the operands and the arithmetic, each checked.
 */
static bool
run_arithmetic(test_context_t *context, const paris_machine_t *pm)
{
	return (paris_set_up_as_cold_boot(context, pm, PARIS_SET_UP_BASIC) &&
	    store_operands(context, pm) &&
	    compute(context, pm));
}

/*
 * The program (header comment), each result checked in processor
 * memory or in the answer on the output FIFO.
 */
static void
test_paris_program(test_context_t *context)
{
	paris_machine_t pm;

	if (!paris_start_machine(context, CM2_CHIP_BETA, MICROCYCLES, &pm))
		return;
	if (run_arithmetic(context, &pm))
		reduce(context, &pm);
	paris_stop_machine(&pm);
}

/*
 * One processor's field read back [PARIS60 p. 482] by the routine whose
 * name says it avoids SPRINT, PHYSICAL-NON-SPRINT-READ-PROCESSOR-N: the
 * processor, then the source with a signed flag of 0 in bits 31:20, then
 * the length (integer-entrypoints.lisp). *Unknown:* when the C library's
 * CM_u_read_from_processor_1L issues it rather than
 * PHYSICAL-UNSIGNED-READ-PROCESSOR-N (test_sprint_routines); both have
 * functions in libparis2-6104.a. *Inference:* the answer is one word
 * holding the field, zero-extended; the stub ends without reading it,
 * and the C reader was not analysed.
 */
static void
test_read_without_sprint(test_context_t *context)
{
	/* processor; signed flag : source; 0 : length. */
	const uint32_t read_sum[] = { TARGET_PROCESSOR,
	    PARIS_WORD_12_20(0, FIELD_SUM),
	    PARIS_WORD_12_20(0, SOURCE_LENGTH) };
	paris_machine_t pm;
	uint32_t answer;

	if (!paris_start_machine(context, CM2_CHIP_BETA, MICROCYCLES, &pm))
		return;
	if (run_arithmetic(context, &pm) &&
	    paris_issue(context, &pm, "PHYSICAL-NON-SPRINT-READ-PROCESSOR-N",
	    read_sum, CM2_NITEMS(read_sum)) &&
	    paris_read_answers(context, &pm, "the read", &answer, 1))
		TEST_CHECK(context, answer == 0x001233, "processor %u's sum "
		    "read back as 0x%08x, expected 0x001233",
		    (unsigned int)TARGET_PROCESSOR, answer);
	paris_stop_machine(&pm);
}

/*
 * The routines that use SPRINT (design-sprint-fpu.md 6.13), each on a
 * fresh machine. PHYSICAL-UNSIGNED-READ-PROCESSOR-N reads one processor's
 * field back as one answer word (the inference of
 * test_read_without_sprint). CM:u-move-const-always-1L with a length of
 * 32 issues MOVE-CONSTANT-ALWAYS with the constant's halves in one word,
 * its high half in bits 15:0 (initial-paris-functions.lisp, and the stub
 * in paris/hardware/sprint/f6100/sprint-entrypoints.lisp); a constant
 * with equal halves keeps the check off the open question of which half
 * the microcode takes as high (manual Appendix E,
 * PHYSICAL-MOVE-CONSTANT-ALWAYS).
 */
static void
test_sprint_routines(test_context_t *context)
{
	/* processor; 0 : source; 0 : length. */
	const uint32_t read_sum[] = { TARGET_PROCESSOR,
	    PARIS_WORD_12_20(0, FIELD_SUM),
	    PARIS_WORD_12_20(0, SOURCE_LENGTH) };
	/* destination; the constant's low half : its high half. */
	const uint32_t move_32[] = { FIELD_CONSTANT,
	    PARIS_WORD_16_16(CONSTANT_32 & 0xffff, CONSTANT_32 >> 16) };
	const field_expectation_t constant = { .name = "the 32-bit constant",
	    .address = FIELD_CONSTANT, .length = 32, .others = CONSTANT_32,
	    .target = CONSTANT_32, .unselected = CONSTANT_32 };
	paris_machine_t pm;
	uint32_t answer;

	if (!paris_start_machine(context, CM2_CHIP_BETA, MICROCYCLES, &pm))
		return;
	if (run_arithmetic(context, &pm) &&
	    paris_issue(context, &pm, "PHYSICAL-UNSIGNED-READ-PROCESSOR-N",
	    read_sum, CM2_NITEMS(read_sum)) &&
	    paris_read_answers(context, &pm, "the read", &answer, 1))
		TEST_CHECK(context, answer == 0x001233, "processor %u's sum "
		    "read back as 0x%08x, expected 0x001233",
		    (unsigned int)TARGET_PROCESSOR, answer);
	paris_stop_machine(&pm);

	if (!paris_start_machine(context, CM2_CHIP_BETA, MICROCYCLES, &pm))
		return;
	if (paris_set_up_as_cold_boot(context, &pm, PARIS_SET_UP_BASIC) &&
	    paris_issue(context, &pm, "MOVE-CONSTANT-ALWAYS", move_32,
	    CM2_NITEMS(move_32)))
		check_field(context, &pm, &constant);
	paris_stop_machine(&pm);
}

static const test_case_t cases[] = {
	TEST_CASE(test_paris_program),
	TEST_CASE(test_read_without_sprint),
	TEST_CASE(test_sprint_routines),
};

int
main(void)
{
	return (test_main("paris_smoke", cases, CM2_NITEMS(cases)));
}

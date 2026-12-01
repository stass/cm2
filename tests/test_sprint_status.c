/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * SPRINT's checks and outputs through the array
 * (docs/design-sprint-fpu.md 6.7, 6.11), on a 64-processor machine of
 * two nodes under each fast-path set:
 * - every syndrome in each half of a loaded word: zero, each data-bit
 *   column, each single check bit, the unmatched odd weights and the
 *   even weights, against the chips' ECC code;
 * - TMC's ECC tests [ARC61 tape 2, cm-optional
 *   diagnostics/sprint/f6100/ecc-tests.sbin4]: a word with one bad bit
 *   in each half loads corrected and leaves register 3 at 3 | s << 6 |
 *   s << 12, a double-bit word 0xF and both syndromes;
 * - sticky flags, a replaced syndrome and independent halves
 *   (sprint-load-check);
 * - the error output once per detection under every combination of the
 *   enables a load can meet, and the global output in SOPs only;
 * - the part error mark under sprint-narrow-marks, which follows the
 *   enables of every node.
 * The expected values come from the design and the chips' code, not from
 * the part's.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <cm2/array.h>
#include <cm2/fastpath.h>
#include <cm2/inference.h>

#include "array/array_tables.h"
#include "sprint/sprint_impl.h"
#include "support/sprint_rig.h"

#include "harness.h"

#define NODES		2
#define WE_BOTH		1

/* Register 3 and 4 bits (6.7, 6.11). */
#define STATUS_SBE(h)		(UINT32_C(1) << (h))
#define STATUS_DBE(h)		(UINT32_C(4) << (h))
#define STATUS_VP		UINT32_C(0x20)
#define SYNDROME(h, s)		((uint32_t)(s) << (6 + 6 * (h)))
#define CONFIG_ERROR_EN		UINT32_C(0x01)
#define CONFIG_GLOBAL_EN	UINT32_C(0x02)
#define CONFIG_ERR_SBE		UINT32_C(0x04)
#define CONFIG_ERR_DBE		UINT32_C(0x08)

static bool
open_rig(test_context_t *context, sprint_rig_t *rig)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_open(rig, 64, 64, 1,
	    CM2_SPRINT_VERSION_2, context->fastpaths, &error), CM2_OK,
	    &error));
}

static bool
word(test_context_t *context, sprint_rig_t *rig, uint32_t op, uint32_t instr,
    uint32_t maddr, uint8_t we_cntl)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_word(rig, op, instr,
	    maddr, we_cntl, &error), CM2_OK, &error));
}

/* Store a node's word at a row, as sprint_rig_store() does; reported. */
static bool
store(test_context_t *context, sprint_rig_t *rig, uint32_t node,
    uint32_t row, uint32_t word, uint8_t flips_lo, uint8_t flips_hi)
{
	return (TEST_REQUIRE(context, sprint_rig_store(rig, node, row, word,
	    flips_lo, flips_hi), "store node %u row %u", node, row));
}

static bool
read_register(test_context_t *context, sprint_rig_t *rig, uint32_t reg)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_read_register(rig, reg,
	    &error), CM2_OK, &error));
}

static bool
write_register(test_context_t *context, sprint_rig_t *rig, uint32_t reg,
    uint32_t value)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_write_register(rig, reg,
	    value, &error), CM2_OK, &error));
}

static sprint_node_t
node_of(sprint_rig_t *rig, uint32_t n)
{
	sprint_node_t node;

	(void)sprint_rig_node(rig, n, &node);
	return (node);
}

/* The MB write of the bypass from a memory row. */
static bool
load_bypass_from(test_context_t *context, sprint_rig_t *rig, uint32_t row)
{
	return (word(context, rig, SPRINT_RIG_SOP,
	    SPRINT_RIG_SOP_FIELDS(.mb_device = SPRINT_RIG_BYPASS), row, 0));
}

static bool
nop(test_context_t *context, sprint_rig_t *rig)
{
	return (word(context, rig, SPRINT_RIG_NOP, 0, 0, 0));
}

/*
 * The column of data bit i: the check bits it changes. E is affine, so
 * the column is E of the bit alone XOR E of zero.
 */
static uint8_t
column_of(uint32_t i)
{
	return ((uint8_t)(ecc_check_bits((uint16_t)(1U << i)) ^
	    ecc_check_bits(0)));
}

/* What the chips' code makes of a syndrome (BETA pp. 21-22). */
typedef enum meaning {
	CLEAN, DATA_BIT, CHECK_BIT, UNCORRECTABLE
} meaning_t;

static meaning_t
meaning_of(uint8_t s, uint32_t *bit)
{
	if (s == 0)
		return (CLEAN);
	for (uint32_t i = 0; i < 16; i++) {
		if (column_of(i) == s) {
			*bit = i;
			return (DATA_BIT);
		}
	}
	if ((s & (s - 1)) == 0)
		return (CHECK_BIT);
	return (UNCORRECTABLE);
}

/*
 * Every syndrome in each half: a word stored with its check bits XOR s
 * in one half loads with the data bit the column names inverted, and
 * register 3 takes SBE of the half, DBE too where no column or check bit
 * matches, and the syndrome. Every class occurs, ten odd weights among
 * the uncorrectable ones.
 */
static void
test_syndromes(test_context_t *context)
{
	const uint32_t data = 0x5a3c96e1;
	uint32_t counts[4] = { 0, 0, 0, 0 }, odd_unmatched = 0;
	sprint_rig_t rig;

	if (!open_rig(context, &rig))
		return;
	for (uint32_t half = 0; half < 2; half++) {
		for (uint32_t s = 0; s < 64; s++) {
			uint32_t bit = 0, expected_data = data, expected = 0;
			meaning_t meaning = meaning_of((uint8_t)s, &bit);
			sprint_node_t node;

			if (half == 0)
				counts[meaning]++;
			if (half == 0 && meaning == UNCORRECTABLE &&
			    __builtin_popcount(s) % 2 == 1)
				odd_unmatched++;
			switch (meaning) {
			case CLEAN:
				break;
			case DATA_BIT:
				expected_data ^= UINT32_C(1) << (16 * half +
				    bit);
				expected = STATUS_SBE(half) | SYNDROME(half, s);
				break;
			case CHECK_BIT:
				expected = STATUS_SBE(half) | SYNDROME(half, s);
				break;
			case UNCORRECTABLE:
				expected = STATUS_SBE(half) | STATUS_DBE(half) |
				    SYNDROME(half, s);
				break;
			}
			if (!write_register(context, &rig, 3, 0) ||
			    !TEST_REQUIRE(context, sprint_rig_store(&rig, 1, 4,
			    data, half == 0 ? (uint8_t)s : 0,
			    half == 1 ? (uint8_t)s : 0) &&
			    sprint_rig_store(&rig, 0, 4, data, 0, 0),
			    "store") ||
			    !load_bypass_from(context, &rig, 4))
				goto out;
			node = node_of(&rig, 1);
			TEST_CHECK(context, node.bypass == expected_data &&
			    node.status == expected, "half %u syndrome 0x%02x: "
			    "loaded 0x%08x, status 0x%05x; expected 0x%08x, "
			    "0x%05x", half, s, node.bypass, node.status,
			    expected_data, expected);
			node = node_of(&rig, 0);
			TEST_CHECK(context, node.bypass == data &&
			    node.status == 0, "half %u syndrome 0x%02x: the "
			    "clean node took status 0x%05x", half, s,
			    node.status);
		}
	}
	TEST_CHECK(context, counts[CLEAN] == 1 && counts[DATA_BIT] == 16 &&
	    counts[CHECK_BIT] == 6 && odd_unmatched == 10, "the syndromes "
	    "were classed %u %u %u %u, %u odd unmatched", counts[0],
	    counts[1], counts[2], counts[3], odd_unmatched);
	TEST_CHECK(context, strcmp(sprint_rig_stop(&rig), "none") == 0,
	    "stopped with %s", sprint_rig_stop(&rig));
out:
	sprint_rig_close(&rig);
}

/*
 * TMC's ECC tests: bit 5 of each half bad loads corrected with register
 * 3 at 3 | s << 6 | s << 12; bits 5 and 6 of each half bad leave 0xF
 * and both halves' syndromes.
 */
static void
test_ecc_diagnostics(test_context_t *context)
{
	const uint32_t data = 0x13572468;
	uint8_t s1 = column_of(5);
	uint8_t s2 = (uint8_t)(column_of(5) ^ column_of(6));
	sprint_rig_t rig;
	sprint_node_t node;

	if (!open_rig(context, &rig))
		return;
	/* The stored data is bad; its check bits are the good word's. */
	(void)store(context, &rig, 0, 2, data ^ 0x00200020, s1, s1);
	(void)load_bypass_from(context, &rig, 2);
	node = node_of(&rig, 0);
	TEST_CHECK(context, node.bypass == data && node.status == (3 |
	    SYNDROME(0, s1) | SYNDROME(1, s1)), "one bad bit a half: loaded "
	    "0x%08x, status 0x%05x", node.bypass, node.status);
	(void)write_register(context, &rig, 3, 0);
	(void)store(context, &rig, 0, 2, data ^ 0x00600060, s2, s2);
	(void)load_bypass_from(context, &rig, 2);
	node = node_of(&rig, 0);
	TEST_CHECK(context, node.status == (0xf | SYNDROME(0, s2) |
	    SYNDROME(1, s2)), "two bad bits a half: status 0x%05x",
	    node.status);
	sprint_rig_close(&rig);
}

/*
 * Sticky flags (sprint-load-check): an error in both halves over a clear
 * status sets both halves' flags and syndromes and rests on no reading;
 * a clean load keeps them; a later error in both halves replaces both
 * syndromes, which rests on the entry and records it; an error in one
 * half replaces that half's syndrome alone.
 */
static void
test_sticky(test_context_t *context)
{
	uint8_t s1 = column_of(2), s2 = 0x01, s3 = 0x02;
	uint32_t both = STATUS_SBE(0) | STATUS_SBE(1);
	sprint_rig_t rig;
	uint32_t status;

	if (!open_rig(context, &rig))
		return;
	(void)store(context, &rig, 0, 1, 0x4, s1, s1);
	(void)load_bypass_from(context, &rig, 1);
	status = node_of(&rig, 0).status;
	TEST_CHECK(context, status == (both | SYNDROME(0, s1) |
	    SYNDROME(1, s1)) && !sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_LOAD_CHECK), "the first error: 0x%05x, "
	    "recorded %d", status, (int)sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_LOAD_CHECK));
	(void)store(context, &rig, 0, 1, 0x4, 0, 0);
	(void)load_bypass_from(context, &rig, 1);
	TEST_CHECK(context, node_of(&rig, 0).status == status &&
	    !sprint_rig_recorded(&rig, CM2_INFERENCE_SPRINT_LOAD_CHECK),
	    "a clean load changed the status to 0x%05x",
	    node_of(&rig, 0).status);
	(void)store(context, &rig, 0, 1, 0x4, s2, s2);
	(void)load_bypass_from(context, &rig, 1);
	status = node_of(&rig, 0).status;
	TEST_CHECK(context, status == (both | SYNDROME(0, s2) |
	    SYNDROME(1, s2)) && sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_LOAD_CHECK), "the replaced syndromes: "
	    "0x%05x", status);
	(void)store(context, &rig, 0, 1, 0x4, 0, s3);
	(void)load_bypass_from(context, &rig, 1);
	TEST_CHECK(context, node_of(&rig, 0).status == (both |
	    SYNDROME(0, s2) | SYNDROME(1, s3)), "the high half alone: 0x%05x",
	    node_of(&rig, 0).status);
	sprint_rig_close(&rig);
}

/*
 * Give each node its own configuration (6.11): the memory word into the
 * bypass by a SPRINT-RUG write with MB-ENABLE, then register 4 from it.
 */
static bool
configure_nodes(test_context_t *context, sprint_rig_t *rig,
    const uint32_t config[NODES])
{
	for (uint32_t n = 0; n < NODES; n++) {
		if (!TEST_REQUIRE(context, sprint_rig_store(rig, n, 30,
		    config[n], 0, 0), "store"))
			return (false);
	}
	return (word(context, rig, SPRINT_RIG_RUG, sprint_rig_rug(false, 1,
	    true), 30, 0) && word(context, rig, SPRINT_RIG_RUG,
	    sprint_rig_rug(false, 4, false), 0, 0));
}

/*
 * The error output (6.7), sampled three cycles after the load: asserted
 * where ERROR-EN and the enable of a condition the word detected are set
 * in the node, once per detection; a clean load after an asserted error
 * asserts nothing, though the flags stay set. Each combination of
 * ERROR-EN, ERR-ON-SBE and ERR-ON-DBE meets a clean word, a single-bit
 * word and a double-bit word.
 */
static void
test_error_output(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint8_t		 flips;
		bool		 sbe, dbe;
	} words[] = {
		{ "a clean word", 0x00, false, false },
		{ "a single-bit word", 0x01, true, false },
		{ "a double-bit word", 0x03, true, true },
	};

	for (uint32_t enables = 0; enables < 8; enables++) {
		uint32_t value = ((enables & 1) != 0 ? CONFIG_ERROR_EN : 0) |
		    ((enables & 2) != 0 ? CONFIG_ERR_SBE : 0) |
		    ((enables & 4) != 0 ? CONFIG_ERR_DBE : 0);

		for (size_t w = 0; w < CM2_NITEMS(words); w++) {
			const uint32_t config[NODES] = { value, value };
			bool asserted = (value & CONFIG_ERROR_EN) != 0 &&
			    ((words[w].sbe && (value & CONFIG_ERR_SBE) != 0) ||
			    (words[w].dbe && (value & CONFIG_ERR_DBE) != 0));
			sprint_rig_t rig;
			uint16_t first, second;

			if (!open_rig(context, &rig))
				return;
			if (!configure_nodes(context, &rig, config) ||
			    !TEST_REQUIRE(context, sprint_rig_store(&rig, 0, 3,
			    0x77, words[w].flips, 0) && sprint_rig_store(&rig,
			    1, 3, 0x77, words[w].flips, 0), "store") ||
			    !load_bypass_from(context, &rig, 3) ||
			    !nop(context, &rig) || !nop(context, &rig)) {
				sprint_rig_close(&rig);
				return;
			}
			first = sprint_rig_sample(&rig, CM2_ARRAY_OUTPUT_ERROR,
			    0);
			(void)store(context, &rig, 0, 5, 0x88, 0, 0);
			(void)store(context, &rig, 1, 5, 0x88, 0, 0);
			(void)load_bypass_from(context, &rig, 5);
			(void)nop(context, &rig);
			(void)nop(context, &rig);
			second = sprint_rig_sample(&rig, CM2_ARRAY_OUTPUT_ERROR,
			    0);
			TEST_CHECK(context, (first != 0) == asserted &&
			    second == 0 && strcmp(sprint_rig_stop(&rig),
			    "none") == 0 && sprint_rig_recorded(&rig,
			    CM2_INFERENCE_SPRINT_OUTPUTS) == asserted,
			    "enables 0x%02x, %s: error 0x%x then 0x%x, stop "
			    "%s; expected %sasserted once", value,
			    words[w].what, first, second,
			    sprint_rig_stop(&rig), asserted ? "" : "not ");
			sprint_rig_close(&rig);
		}
	}
}

/*
 * The global output (6.7): an SOP in a node with GLOBAL-EN and a sticky
 * VP-ERROR asserts the late global, which the sample of cycle M takes
 * from bundle M - 3; a SPRINT-RUG read in the same state, or an SOP
 * without GLOBAL-EN, asserts nothing.
 */
static void
test_global_output(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint32_t	 config;
		bool		 sop;
		bool		 asserted;
	} cases[] = {
		{ "an SOP with GLOBAL-EN", CONFIG_GLOBAL_EN, true, true },
		{ "an SOP without it", 0, true, false },
		{ "a SPRINT-RUG read with it", CONFIG_GLOBAL_EN, false, false },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		sprint_rig_t rig;
		uint16_t early, late;

		if (!open_rig(context, &rig))
			return;
		(void)write_register(context, &rig, 3, STATUS_VP);
		(void)write_register(context, &rig, 4, cases[i].config);
		if (cases[i].sop)
			(void)word(context, &rig, SPRINT_RIG_SOP,
			    SPRINT_RIG_SOP_FIELDS(.mb_read = 1,
			    .mb_device = SPRINT_RIG_BYPASS), 0, 0);
		else
			(void)read_register(context, &rig, 0);
		(void)nop(context, &rig);
		early = sprint_rig_sample(&rig, CM2_ARRAY_OUTPUT_GLOBAL, 0);
		(void)nop(context, &rig);
		late = sprint_rig_sample(&rig, CM2_ARRAY_OUTPUT_GLOBAL, 0);
		TEST_CHECK(context, early == 0 && (late != 0) ==
		    cases[i].asserted && sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_STATUS_WRITE), "%s: global 0x%x at "
		    "M - 2, 0x%x at M - 3", cases[i].what, early, late);
		sprint_rig_close(&rig);
	}
}

/*
 * The part error mark (6.11): a load whose lanes may fail their check
 * keeps the part code when some node of the section arms a memory
 * condition, and, with sprint-narrow-marks, loses it when none does; a
 * load from a row whose lanes cannot fail, all clean, loses it whatever
 * the enables. A
 * register-4 write keeps it whatever the enables, since it arms. A load
 * into the bypass with every node clear of enables is unmarked and
 * raises nothing.
 */
static void
test_marks(test_context_t *context)
{
	bool narrow = cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_SPRINT_NARROW_MARKS);
	static const struct {
		const char	*what;
		uint32_t	 config[NODES];
		bool		 marked;	/* under narrowing */
	} cases[] = {
		{ "no node arms", { 0, 0 }, false },
		{ "node 1 arms SBE", { 0, CONFIG_ERROR_EN | CONFIG_ERR_SBE },
		    true },
		{ "node 0 arms DBE", { CONFIG_ERROR_EN | CONFIG_ERR_DBE, 0 },
		    true },
		{ "enables without ERROR-EN", { CONFIG_ERR_SBE, CONFIG_ERR_DBE },
		    false },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		sprint_rig_t rig;
		cm2_array_issued_t issued;
		cm2_bundle_t load, config4;
		cm2_error_t error;

		if (!open_rig(context, &rig))
			return;
		if (!configure_nodes(context, &rig, cases[i].config)) {
			sprint_rig_close(&rig);
			return;
		}
		/* A word with a bad check bit makes the row suspect. */
		(void)store(context, &rig, 0, 9, 0x99, 0x10, 0);
		(void)store(context, &rig, 1, 9, 0x99, 0, 0);
		load = sprint_rig_bundle(&rig, SPRINT_RIG_SOP,
		    SPRINT_RIG_SOP_FIELDS(.mb_device = SPRINT_RIG_BYPASS), 9,
		    0);
		TEST_CHECK_STATUS(context, sprint_rig_run_marked(&rig, &load,
		    &issued, &error), CM2_OK, &error);
		TEST_CHECK(context, issued.may_raise_error == (!narrow ||
		    cases[i].marked), "%s: the load is %smarked", cases[i].what,
		    issued.may_raise_error ? "" : "not ");
		/* A clean row's lanes cannot fail their check. */
		load = sprint_rig_bundle(&rig, SPRINT_RIG_SOP,
		    SPRINT_RIG_SOP_FIELDS(.mb_device = SPRINT_RIG_BYPASS), 10,
		    0);
		TEST_CHECK_STATUS(context, sprint_rig_run_marked(&rig, &load,
		    &issued, &error), CM2_OK, &error);
		TEST_CHECK(context, issued.may_raise_error == !narrow,
		    "%s: a load from a clean row is %smarked", cases[i].what,
		    issued.may_raise_error ? "" : "not ");
		config4 = sprint_rig_bundle(&rig, SPRINT_RIG_RUG,
		    sprint_rig_rug(false, 4, true), 9, 0);
		TEST_CHECK_STATUS(context, sprint_rig_run_marked(&rig, &config4,
		    &issued, &error), CM2_OK, &error);
		TEST_CHECK(context, issued.may_raise_error, "%s: a register-4 "
		    "write with MB-ENABLE is not marked", cases[i].what);
		sprint_rig_close(&rig);
	}
}

/*
 * A capture under SIGNAL-FLOAT-EXCEPTION on a machine without FPUs
 * (6.7): line 0 reads 0, so FLOAT-EXCEPTION stays clear, which rests on
 * that reading (fpu-absent-inputs), recorded by the capture word with no
 * read of a slice.
 */
static void
test_fe_capture_without_fpu(test_context_t *context)
{
	sprint_rig_t rig;
	uint32_t status;

	if (!open_rig(context, &rig))
		return;
	if (!write_register(context, &rig, 4, SPRINT_CONFIG_SIGNAL_FE))
		goto out;
	TEST_CHECK(context, !sprint_rig_recorded(&rig,
	    CM2_INFERENCE_FPU_ABSENT_INPUTS), "the configuration's write "
	    "recorded fpu-absent-inputs");
	if (!word(context, &rig, SPRINT_RIG_SOP,
	    SPRINT_RIG_SOP_FIELDS(.sb_write = 1), 0, 0))
		goto out;
	status = node_of(&rig, 0).status;
	TEST_CHECK(context, (status & SPRINT_STATUS_FLOAT_EXCEPTION) == 0,
	    "the capture set FLOAT-EXCEPTION: status 0x%05x", status);
	TEST_CHECK(context, sprint_rig_recorded(&rig,
	    CM2_INFERENCE_FPU_ABSENT_INPUTS), "a capture under "
	    "SIGNAL-FLOAT-EXCEPTION did not record fpu-absent-inputs");
out:
	sprint_rig_close(&rig);
}

static const test_case_t cases[] = {
	TEST_CASE(test_syndromes),
	TEST_CASE(test_ecc_diagnostics),
	TEST_CASE(test_sticky),
	TEST_CASE(test_error_output),
	TEST_CASE(test_global_output),
	TEST_CASE(test_fe_capture_without_fpu),
	TEST_CASE(test_marks),
};

int
main(void)
{
	return (test_main("sprint_status", cases, CM2_NITEMS(cases)));
}

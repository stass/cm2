/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * FEBI register fixtures (design-febi.md 11.1) for a CM-2 with a Sun VME
 * FEBI rev 2 and a rev 3 Nexus, against the rig's minimal sequencer.
 *
 * Offsets and field values are literals taken from the register map of
 * manual 10.2 (through ARC611 sys/cmreg.h), not from the model's
 * descriptor table or its named constants, so a wrong table fails here.
 * Each case says which inference its expectation rests on where the
 * manual does not settle it.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <cm2/error.h>
#include <cm2/inference.h>

#include "febi/febi.h"
#include "frontend/frontend.h"
#include "support/febi_rig.h"
#include "harness.h"

/* Register offsets (manual 10.2). */
#define CSR		0x0000u
#define VECTOR		0x0400u
#define LAST_DATA	0x0800u
#define HSTAT		0x0c00u
#define NEXUS_R0	0x1000u
#define NEXUS_SHADOW	0x1400u
#define UCSR0		0x1800u
#define UCSR1		0x1c00u
#define UCSR2		0x2000u
#define UCCSA		0x2400u
#define UCCSD		0x2800u
#define NOOP		0x2c00u
#define UCFIFO		0x4000u
#define EEPROM		0x8000u

/* CSR bits (manual 10.2). */
#define CSR_LEVEL_3		0x00000030u
#define CSR_MASTER_ENABLE	0x00000080u
#define CSR_ENABLE_INPUT_EMPTY	0x00000100u
#define CSR_ENABLE_ACCESS	0x00001000u
#define CSR_ENABLE_EXCEPTION	0x00008000u
#define CSR_BERR_ON_TIMEOUT	0x00010000u
#define CSR_DISABLE_ON_ERROR	0x00040000u
#define CSR_HBUS_ENABLE		0x00100000u
#define CSR_EEPROM_NOT_BUSY	0x00200000u
#define CSR_SOFT_RESET		0x00800000u
#define CSR_INPUT_EMPTY		0x01000000u
#define CSR_INPUT_READY		0x02000000u
#define CSR_OUTPUT_READY	0x04000000u
#define CSR_HBUS_DIRTY		0x08000000u
#define CSR_ACCESS_ERROR	0x10000000u
#define CSR_TIMEOUT		0x20000000u
#define CSR_CM_EXCEPTION	0x80000000u

/* HSTAT bits (manual 10.2). */
#define HSTAT_INPUT_READY	0x0001u
#define HSTAT_INPUT_EMPTY	0x0002u
#define HSTAT_ERROR_PENDING	0x0004u
#define HSTAT_OUTPUT_READY	0x0008u
#define HSTAT_DISABLED_ERROR	0x0010u
#define HSTAT_CM_EXCEPTION	0x0020u
#define HSTAT_INPUT_READY_OK	0x0080u
#define HSTAT_OUTPUT_READY_OK	0x8000u

/* The HBUS waiting limit of CSR code 0 in cost model 1: 12,800 ns. */
#define LIMIT_CODE_0_NS		12800u

static bool
setup(test_context_t *context, febi_rig_t *rig,
    const febi_rig_params_t *params)
{
	febi_rig_params_t defaults;
	cm2_error_t error;

	if (params == NULL) {
		febi_rig_default_params(&defaults, context->fastpaths);
		params = &defaults;
	}
	return (TEST_REQUIRE_STATUS(context, febi_rig_init(rig, params,
	    &error), CM2_OK, &error));
}

/* A cycle expected to complete OK at its stamp; returns its data. */
static uint32_t
access_ok(test_context_t *context, febi_rig_t *rig, uint64_t stamp,
    uint32_t offset, uint8_t width, bool write, uint32_t data)
{
	fe_cycle_result_t result;
	febi_stop_t stop;

	if (!febi_rig_cycle(rig, stamp, offset, width, write, data, NULL,
	    &result, &stop)) {
		TEST_CHECK(context, false, "offset 0x%04x stopped: %s",
		    offset, stop.error.message);
		return (0);
	}
	TEST_CHECK(context, result.status == FE_OK &&
	    result.completion_ns == stamp, "offset 0x%04x %s: status %d at "
	    "%llu, expected OK at %llu", offset, write ? "write" : "read",
	    (int)result.status, (unsigned long long)result.completion_ns,
	    (unsigned long long)stamp);
	return (result.data);
}

static uint32_t
read32(test_context_t *context, febi_rig_t *rig, uint64_t stamp,
    uint32_t offset)
{
	return (access_ok(context, rig, stamp, offset, 4, false, 0));
}

static void
write32(test_context_t *context, febi_rig_t *rig, uint64_t stamp,
    uint32_t offset, uint32_t data)
{
	(void)access_ok(context, rig, stamp, offset, 4, true, data);
}

/*
 * A cycle expected to end with a stop the FEBI raises, with the stop code
 * code (source << 24 | reason, design D26).
 */
static void
expect_stop(test_context_t *context, febi_rig_t *rig, uint64_t stamp,
    uint32_t offset, uint8_t width, bool write, uint32_t data,
    uint32_t code)
{
	fe_cycle_result_t result;
	febi_stop_t stop;

	if (febi_rig_cycle(rig, stamp, offset, width, write, data, NULL,
	    &result, &stop)) {
		TEST_CHECK(context, false, "offset 0x%04x completed; expected "
		    "stop 0x%08x", offset, code);
		return;
	}
	TEST_CHECK(context, stop.raised && stop.code == code &&
	    stop.error.status != CM2_OK, "offset 0x%04x stopped with code "
	    "0x%08x (%s); expected 0x%08x", offset, stop.code,
	    stop.error.message, code);
}

/*
 * Every register below 0x8000 repeats at every aligned word of its 1 KB
 * window: a value written at one word reads back at the window's first,
 * and a value stored at the first reads back at every word. The local
 * registers, the Nexus R0 and shadow registers, the four sequencer
 * registers, the FIFO (a push at every word joins the input FIFO, a pop
 * at every word takes the output's head) and the no-op (unacknowledged
 * at every word) all repeat; UCSR2 reads stop, and reserved windows stop
 * at both ends.
 */
static void
test_every_aligned_alias(test_context_t *context)
{
	static const uint32_t written_windows[] = { VECTOR, LAST_DATA,
	    UCSR0, UCCSA, UCCSD };
	static const uint32_t reserved[] = { 0x3000u, 0x3400u, 0x3800u,
	    0x3c00u, 0x4400u, 0x4800u, 0x4c00u, 0x5000u, 0x5400u, 0x5800u,
	    0x5c00u, 0x6000u, 0x6400u, 0x6800u, 0x6c00u, 0x7000u, 0x7400u,
	    0x7800u, 0x7c00u };
	fe_cycle_result_t result;
	febi_stop_t stop;
	febi_rig_t rig;
	uint64_t stamp = 100;

	if (!setup(context, &rig, NULL))
		return;
	write32(context, &rig, stamp++, CSR, CSR_HBUS_ENABLE);
	for (size_t i = 0; i < CM2_NITEMS(written_windows); i++) {
		uint32_t window = written_windows[i];

		for (uint32_t word = 0; word < 0x400u; word += 4) {
			/* Bit 0 clear: the rig's UCSR0 reset stays off. */
			uint32_t value = 0x5a000000u | window | word;

			write32(context, &rig, stamp++, window + word, value);
			TEST_CHECK(context, read32(context, &rig, stamp++,
			    window) == value, "window 0x%04x alias +0x%03x",
			    window, word);
		}
	}
	for (uint32_t word = 0; word < 0x400u; word += 4) {
		/* The limit code and interrupt level: no request, no wait. */
		uint32_t value = CSR_HBUS_ENABLE | (word >> 2 & 0x3fu);

		write32(context, &rig, stamp++, CSR + word, value);
		TEST_CHECK(context, (read32(context, &rig, stamp++, CSR) &
		    0x0010003fu) == value, "CSR alias +0x%03x", word);
	}
	write32(context, &rig, stamp++, CSR, CSR_HBUS_ENABLE);
	for (uint32_t word = 0; word < 0x400u; word += 4) {
		uint32_t alias = read32(context, &rig, stamp++, HSTAT + word);
		uint32_t base = read32(context, &rig, stamp++, HSTAT);

		TEST_CHECK(context, alias == base, "HSTAT alias +0x%03x",
		    word);
	}
	rig.registers[1] = 0x00c0ffeeu;
	for (uint32_t word = 0; word < 0x400u; word += 4)
		TEST_CHECK(context, read32(context, &rig, stamp++,
		    UCSR1 + word) == 0x00c0ffeeu, "UCSR1 alias +0x%03x", word);

	/* R0's access field, claimed by host 0, in turn at every word. */
	for (uint32_t word = 0; word < 0x400u; word += 4) {
		uint32_t value = (word >> 2 & 3u) << 26;

		write32(context, &rig, stamp++, NEXUS_R0 + word, value);
		TEST_CHECK(context, read32(context, &rig, stamp++, NEXUS_R0) ==
		    value, "R0 alias +0x%03x", word);
	}
	write32(context, &rig, stamp++, NEXUS_R0, 1u << 26);	/* R1 */
	for (uint32_t word = 0; word < 0x400u; word += 4) {
		write32(context, &rig, stamp++, NEXUS_SHADOW + word, word);
		TEST_CHECK(context, read32(context, &rig, stamp++,
		    NEXUS_SHADOW) == word, "shadow alias +0x%03x", word);
	}

	for (uint32_t word = 0; word < 0x400u; word += 4) {
		uint32_t value = 0xf1f00000u | word;

		write32(context, &rig, stamp++, UCFIFO + word, value);
		TEST_CHECK(context, rig.input[(rig.input_first +
		    rig.input_count - 1) % FEBI_RIG_FIFO_WORDS].data == value,
		    "FIFO push alias +0x%03x", word);
		febi_rig_fill_output(&rig, value, true);
		TEST_CHECK(context, read32(context, &rig, stamp++,
		    UCFIFO + word) == value && rig.output_count == 0,
		    "FIFO pop alias +0x%03x", word);
	}
	for (uint32_t word = 0; word < 0x400u; word += 4) {
		if (!febi_rig_cycle(&rig, stamp, NOOP + word, 4, false, 0, NULL,
		    &result, &stop)) {
			TEST_CHECK(context, false, "no-op alias +0x%03x "
			    "stopped: %s", word, stop.error.message);
			break;
		}
		TEST_CHECK(context, result.status == FE_OK &&
		    result.data == 0xffffffffu &&
		    result.completion_ns == stamp + LIMIT_CODE_0_NS,
		    "no-op alias +0x%03x unacknowledged", word);
		stamp = result.completion_ns + 1;
	}
	febi_rig_fini(&rig);

	for (uint32_t word = 0; word < 0x400u; word += 0x3fcu) {
		if (!setup(context, &rig, NULL))
			return;
		expect_stop(context, &rig, 100, UCSR2 + word, 4, false, 0,
		    0x03000002u);	/* FEBI, ucsr2-read */
		febi_rig_fini(&rig);
		for (size_t i = 0; i < CM2_NITEMS(reserved); i++) {
			if (!setup(context, &rig, NULL))
				return;
			expect_stop(context, &rig, 100, reserved[i] + word, 4,
			    false, 0, 0x03000001u); /* reserved-offset */
			febi_rig_fini(&rig);
		}
	}
}

/* The EEPROM's first and last documented words (manual 10.2). */
static void
test_eeprom_first_and_last_word(test_context_t *context)
{
	febi_rig_t rig;

	if (!setup(context, &rig, NULL))
		return;
	write32(context, &rig, 100, CSR, 0x00400000u);	/* write enable */
	write32(context, &rig, 200, EEPROM, 0x000000a1u);
	write32(context, &rig, 1000300, EEPROM + 0x1ffcu, 0x000000b2u);
	TEST_CHECK(context, read32(context, &rig, 2000400, EEPROM) == 0xa1u,
	    "first EEPROM word");
	TEST_CHECK(context, read32(context, &rig, 2000500, EEPROM + 0x1ffc) ==
	    0xb2u, "last EEPROM word");
	febi_rig_fini(&rig);
}

/*
 * febi-vme-lanes: a D8 write to offset 3 changes CSR bits 7:0 only, a D16
 * write to offset 2 bits 15:0; a narrow read returns its lanes; bit 21 is
 * live and bit 23 reads zero; every narrow local access records the
 * inference. A misaligned cycle never reaches the FEBI, since the funnel
 * refuses one as a protocol error: one that does is the caller's bug, a
 * failure with CM2_ERR_INVALID that records nothing.
 */
static void
test_csr_lanes(test_context_t *context)
{
	fe_cycle_result_t result;
	febi_stop_t stop;
	febi_rig_t rig;

	if (!setup(context, &rig, NULL))
		return;
	write32(context, &rig, 100, CSR, CSR_HBUS_ENABLE | CSR_ENABLE_ACCESS);
	febi_rig_clear_record(&rig);
	(void)access_ok(context, &rig, 200, CSR + 3, 1, true, 0xb0u);
	TEST_CHECK(context, febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_VME_LANES), "D8 write records febi-vme-lanes");
	TEST_CHECK(context, (read32(context, &rig, 300, CSR) & 0x00ffffffu) ==
	    (CSR_EEPROM_NOT_BUSY | CSR_HBUS_ENABLE | CSR_ENABLE_ACCESS |
	    0xb0u), "D8 write changed only bits 7:0");
	(void)access_ok(context, &rig, 400, CSR + 2, 2, true, 0x0000u);
	TEST_CHECK(context, (read32(context, &rig, 500, CSR) & 0x00ffffffu) ==
	    (CSR_EEPROM_NOT_BUSY | CSR_HBUS_ENABLE), "D16 write changed "
	    "bits 15:0 only");
	TEST_CHECK(context, access_ok(context, &rig, 600, CSR + 1, 1, false,
	    0) == 0x30u, "D8 read of bits 23:16 is 0x30");
	TEST_CHECK(context, access_ok(context, &rig, 700, CSR + 2, 2, false,
	    0) == 0x0000u, "D16 read of bits 15:0");

	/* Writing zero to bits 23:16 leaves live bit 21 set. */
	(void)access_ok(context, &rig, 800, CSR + 1, 1, true, 0x00u);
	TEST_CHECK(context, (read32(context, &rig, 900, CSR) & 0x00f00000u) ==
	    CSR_EEPROM_NOT_BUSY, "bit 21 stayed live and bit 20 cleared");

	febi_rig_clear_record(&rig);
	TEST_CHECK(context, !febi_rig_cycle(&rig, 1000, CSR + 1, 2, false, 0,
	    NULL, &result, &stop) && stop.error.status == CM2_ERR_INVALID,
	    "a misaligned D16 is a caller's bug, got %s",
	    stop.error.message);
	TEST_CHECK(context, rig.log_count == 0, "the misaligned cycle "
	    "recorded nothing");
	febi_rig_fini(&rig);
}

/*
 * febi-csr-write-one-clear and febi-condition-level: writing zero keeps a
 * latch, writing one clears it, a partial write clears only its lanes, and
 * a FIFO latch whose live condition still holds sets again after the same
 * access clears it.
 */
static void
test_csr_clear_and_set(test_context_t *context)
{
	febi_rig_t rig;
	uint32_t csr;

	if (!setup(context, &rig, NULL))
		return;
	write32(context, &rig, 100, HSTAT, 0);	/* access error */
	csr = read32(context, &rig, 200, CSR);
	TEST_CHECK(context, (csr & (CSR_ACCESS_ERROR | CSR_INPUT_EMPTY)) ==
	    (CSR_ACCESS_ERROR | CSR_INPUT_EMPTY), "access error and input "
	    "empty latched: 0x%08x", csr);

	write32(context, &rig, 300, CSR, 0);
	TEST_CHECK(context, (read32(context, &rig, 400, CSR) &
	    CSR_ACCESS_ERROR) != 0, "writing zero kept the latch");
	(void)access_ok(context, &rig, 500, CSR + 2, 2, true, 0xffffu);
	TEST_CHECK(context, (read32(context, &rig, 600, CSR) &
	    CSR_ACCESS_ERROR) != 0, "a write of bits 15:0 kept the latch");

	febi_rig_clear_record(&rig);
	write32(context, &rig, 700, CSR, CSR_ACCESS_ERROR | CSR_INPUT_EMPTY);
	TEST_CHECK(context, febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_CSR_WRITE_ONE_CLEAR), "the clear records "
	    "febi-csr-write-one-clear");
	csr = read32(context, &rig, 800, CSR);
	TEST_CHECK(context, (csr & CSR_ACCESS_ERROR) == 0, "access error "
	    "cleared");
	TEST_CHECK(context, (csr & CSR_INPUT_EMPTY) != 0, "input empty set "
	    "again: the FIFO is still empty");
	TEST_CHECK(context, febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_CONDITION_LEVEL), "reading the re-set latch "
	    "records febi-condition-level");
	febi_rig_fini(&rig);
}

/*
 * Live FIFO status in HSTAT against the retained CSR latch: a push makes
 * HSTAT's input-empty bit clear at once, while CSR bit 24 stays latched
 * until written as one (manual 10.2).
 */
static void
test_live_status_against_latches(test_context_t *context)
{
	febi_rig_t rig;

	if (!setup(context, &rig, NULL))
		return;
	write32(context, &rig, 100, CSR, CSR_HBUS_ENABLE);
	TEST_CHECK(context, (read32(context, &rig, 200, HSTAT) &
	    (HSTAT_INPUT_EMPTY | HSTAT_INPUT_READY)) ==
	    (HSTAT_INPUT_EMPTY | HSTAT_INPUT_READY), "empty and ready live");
	write32(context, &rig, 300, UCFIFO, 0x12345678u);
	TEST_CHECK(context, (read32(context, &rig, 400, HSTAT) &
	    HSTAT_INPUT_EMPTY) == 0, "HSTAT input empty follows the FIFO");
	TEST_CHECK(context, (read32(context, &rig, 500, CSR) &
	    CSR_INPUT_EMPTY) != 0, "CSR input empty stays latched");
	write32(context, &rig, 600, CSR, CSR_HBUS_ENABLE | CSR_INPUT_EMPTY);
	TEST_CHECK(context, (read32(context, &rig, 700, CSR) &
	    CSR_INPUT_EMPTY) == 0, "cleared latch stays clear while the FIFO "
	    "holds a word");
	TEST_CHECK(context, (read32(context, &rig, 800, CSR) &
	    CSR_HBUS_DIRTY) != 0, "the FIFO write set HBUS dirty");
	febi_rig_fini(&rig);
}

/*
 * HSTAT bit 15 is output ready with no error pending and ignores the CM
 * exception, which software reads from bit 5; bit 7 excludes it
 * (manual 10.2, febi-hstat-errors).
 */
static void
test_hstat_output_ready_with_exception(test_context_t *context)
{
	febi_rig_t rig;
	uint32_t hstat;

	if (!setup(context, &rig, NULL))
		return;
	febi_rig_produce_at(&rig, 10, 0xabcdu, true);
	febi_rig_exception_at(&rig, 11, true);
	hstat = read32(context, &rig, 1000, HSTAT);
	TEST_CHECK(context, (hstat & 0xffffu) == (HSTAT_OUTPUT_READY_OK |
	    HSTAT_CM_EXCEPTION | HSTAT_OUTPUT_READY | HSTAT_INPUT_EMPTY |
	    HSTAT_INPUT_READY), "HSTAT 0x%04x", hstat);
	write32(context, &rig, 1100, HSTAT, 0);	/* access error */
	hstat = read32(context, &rig, 1200, HSTAT);
	TEST_CHECK(context, (hstat & (HSTAT_OUTPUT_READY_OK |
	    HSTAT_ERROR_PENDING)) == HSTAT_ERROR_PENDING, "a pending error "
	    "clears bit 15: 0x%04x", hstat);
	febi_rig_fini(&rig);
}

/*
 * Writes to HSTAT, UCSR1 and UCSR2 set the access error locally (manual
 * 10.2) and complete at the stamp, OK with CSR bit 16 clear and BERR with
 * it set (febi-error-response); a D16 write is refused for its
 * permission before its width.
 */
static void
test_read_only_writes(test_context_t *context)
{
	static const uint32_t read_only[] = { HSTAT, UCSR1, UCSR2 };
	fe_cycle_result_t result;
	febi_stop_t stop;
	febi_rig_t rig;

	for (size_t i = 0; i < CM2_NITEMS(read_only); i++) {
		if (!setup(context, &rig, NULL))
			return;
		write32(context, &rig, 100, read_only[i], 0xffffffffu);
		TEST_CHECK(context, (read32(context, &rig, 200, CSR) &
		    CSR_ACCESS_ERROR) != 0, "0x%04x write sets access error",
		    read_only[i]);
		write32(context, &rig, 300, CSR, CSR_BERR_ON_TIMEOUT |
		    CSR_ACCESS_ERROR);
		TEST_CHECK(context, febi_rig_cycle(&rig, 400, read_only[i] + 2,
		    2, true, 0x1234u, NULL, &result, &stop) &&
		    result.status == FE_BERR && result.completion_ns == 400,
		    "0x%04x D16 write: BERR at its stamp", read_only[i]);
		febi_rig_fini(&rig);
	}
}

/*
 * The no-op and a disabled HBUS: nothing acknowledges them, so they end
 * at the HBUS limit with the timeout latched (manual 10.2,
 * febi-missing-target), reading all ones as OK with bit 16 clear and
 * BERR with it set; a disabled attempt sets HSTAT's disabled indication.
 */
static void
test_noop_and_disabled_hbus(test_context_t *context)
{
	fe_cycle_result_t result;
	febi_stop_t stop;
	febi_rig_t rig;

	if (!setup(context, &rig, NULL))
		return;
	write32(context, &rig, 100, CSR, CSR_HBUS_ENABLE);
	TEST_CHECK(context, febi_rig_cycle(&rig, 1000, NOOP, 4, false, 0,
	    NULL, &result, &stop) && result.status == FE_OK &&
	    result.data == 0xffffffffu &&
	    result.completion_ns == 1000 + LIMIT_CODE_0_NS, "no-op read: OK "
	    "all ones at the limit, got status %d data 0x%08x at %llu",
	    (int)result.status, result.data,
	    (unsigned long long)result.completion_ns);
	TEST_CHECK(context, febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_MISSING_TARGET), "records febi-missing-target");
	TEST_CHECK(context, (read32(context, &rig, 20000, CSR) &
	    CSR_TIMEOUT) != 0, "timeout latched");

	write32(context, &rig, 20100, CSR, CSR_BERR_ON_TIMEOUT | CSR_TIMEOUT);
	TEST_CHECK(context, febi_rig_cycle(&rig, 30000, UCSR0, 4, false, 0,
	    NULL, &result, &stop) && result.status == FE_BERR &&
	    result.completion_ns == 30000 + LIMIT_CODE_0_NS, "disabled UCSR0 "
	    "read: BERR at the limit");
	TEST_CHECK(context, (read32(context, &rig, 50000, HSTAT) &
	    (HSTAT_DISABLED_ERROR | HSTAT_ERROR_PENDING)) ==
	    (HSTAT_DISABLED_ERROR | HSTAT_ERROR_PENDING), "disabled "
	    "indication and pending error");
	write32(context, &rig, 50100, CSR, CSR_TIMEOUT);
	TEST_CHECK(context, (read32(context, &rig, 50200, HSTAT) &
	    HSTAT_DISABLED_ERROR) == 0, "clearing the timeout ends the "
	    "disabled indication");
	febi_rig_fini(&rig);
}

/*
 * The vector stores all 32 bits (vbutil _WalkOnesVEC walks every bit
 * with no ignore mask); IACK returns its low byte, at the requested level
 * only, without clearing the condition, and a level change moves the
 * request at once (febi-irq-latched).
 */
static void
test_vector_and_iack(test_context_t *context)
{
	fe_iack_result_t iack;
	febi_stop_t stop;
	febi_rig_t rig;
	uint64_t stamp = 100;

	if (!setup(context, &rig, NULL))
		return;
	for (uint32_t bit = 0; bit < 32; bit++) {
		write32(context, &rig, stamp++, VECTOR, UINT32_C(1) << bit);
		TEST_CHECK(context, read32(context, &rig, stamp++, VECTOR) ==
		    UINT32_C(1) << bit, "vector bit %u", bit);
	}
	write32(context, &rig, stamp++, VECTOR, 0xa5c3e1f7u);
	TEST_CHECK(context, febi_irq_levels(rig.febi) == 0, "no request");

	write32(context, &rig, stamp++, HSTAT, 0);	/* access error */
	write32(context, &rig, stamp++, CSR, CSR_LEVEL_3 | CSR_MASTER_ENABLE |
	    CSR_ENABLE_ACCESS);
	TEST_CHECK(context, febi_irq_levels(rig.febi) == 0x04u, "level 3 "
	    "requested as bit 2");
	TEST_CHECK(context, febi_acknowledge(rig.febi, 3, stamp++, &iack,
	    &stop) && iack.claimed && iack.vector == 0xf7u, "IACK 3 claims "
	    "with the vector's low byte");
	TEST_CHECK(context, febi_acknowledge(rig.febi, 2, stamp++, &iack,
	    &stop) && !iack.claimed, "IACK 2 passes");
	TEST_CHECK(context, febi_irq_levels(rig.febi) == 0x04u, "IACK left "
	    "the condition");
	(void)access_ok(context, &rig, stamp++, CSR + 3, 1, true,
	    0x50u | CSR_MASTER_ENABLE);
	TEST_CHECK(context, febi_irq_levels(rig.febi) == 0x10u, "level 5 "
	    "moved the request");
	TEST_CHECK(context, febi_acknowledge(rig.febi, 3, stamp++, &iack,
	    &stop) && !iack.claimed, "IACK 3 now passes");
	febi_rig_fini(&rig);
}

/*
 * The three reset domains (febi-local-reset): the soft reset clears the
 * latches and transaction state and keeps the controls it writes and the
 * vector; the bus reset zeroes controls and vector too; the sequencer's
 * reset, a UCSR0 write, empties its FIFOs and leaves the FEBI's controls.
 */
static void
test_reset_domains(test_context_t *context)
{
	febi_stop_t stop;
	febi_rig_t rig;
	uint32_t csr, hstat;

	if (!setup(context, &rig, NULL))
		return;
	write32(context, &rig, 100, VECTOR, 0x11223344u);
	write32(context, &rig, 200, CSR, CSR_HBUS_ENABLE);
	write32(context, &rig, 300, UCFIFO, 0xcafef00du);
	write32(context, &rig, 400, HSTAT, 0);
	febi_rig_clear_record(&rig);
	write32(context, &rig, 500, CSR, CSR_SOFT_RESET | CSR_HBUS_ENABLE |
	    CSR_LEVEL_3);
	TEST_CHECK(context, febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_LOCAL_RESET), "soft reset records "
	    "febi-local-reset");
	/*
	 * The FIFO holds one word: not empty, still ready, so sampling after
	 * the reset sets only the input-ready latch again.
	 */
	csr = read32(context, &rig, 600, CSR);
	TEST_CHECK(context, csr == (CSR_INPUT_READY | CSR_EEPROM_NOT_BUSY |
	    CSR_HBUS_ENABLE | CSR_LEVEL_3), "soft reset: latches clear but "
	    "input ready, written controls kept (0x%08x)", csr);
	hstat = read32(context, &rig, 700, HSTAT);
	TEST_CHECK(context, (hstat & 0x3f00u) == 0, "soft reset clears the "
	    "retained select and parity: 0x%04x", hstat);
	TEST_CHECK(context, read32(context, &rig, 800, VECTOR) == 0x11223344u,
	    "soft reset keeps the vector");
	TEST_CHECK(context, read32(context, &rig, 900, LAST_DATA) == 0,
	    "soft reset clears the last data");
	TEST_CHECK(context, rig.input_count == 1, "soft reset leaves the "
	    "sequencer's FIFO");

	write32(context, &rig, 1000, UCSR0, 0x00000001u);
	TEST_CHECK(context, rig.input_count == 0, "UCSR0 reset empties the "
	    "FIFO (the sequencer's effect)");
	TEST_CHECK(context, (read32(context, &rig, 1100, CSR) &
	    0x00ffffffu) == (CSR_EEPROM_NOT_BUSY | CSR_HBUS_ENABLE |
	    CSR_LEVEL_3), "UCSR0 reset leaves the FEBI controls");

	TEST_CHECK(context, febi_bus_reset(rig.febi, 1200, &stop), "bus "
	    "reset");
	csr = read32(context, &rig, 1300, CSR);
	TEST_CHECK(context, (csr & 0x00ffffffu) == CSR_EEPROM_NOT_BUSY,
	    "bus reset zeroes the controls: 0x%08x", csr);
	TEST_CHECK(context, read32(context, &rig, 1400, VECTOR) == 0,
	    "bus reset zeroes the vector");
	febi_rig_fini(&rig);
}

/*
 * febi-disconnected-image: the literal table of design-febi.md 10.2, and
 * its reads in every unit's block and through narrow lanes.
 */
static void
test_disconnected_image(test_context_t *context)
{
	fe_image_t image;

	febi_disconnected_image(&image);
	TEST_CHECK(context, image.count == 2 && image.default_value == 0,
	    "two entries over a zero default");
	TEST_CHECK(context, image.entries[0].mask == 0x0000fc00u &&
	    image.entries[0].match == 0x00000000u &&
	    image.entries[0].value == 0xf0200000u, "CSR entry");
	TEST_CHECK(context, image.entries[1].mask == 0x0000fc00u &&
	    image.entries[1].match == 0x00000c00u &&
	    image.entries[1].value == 0x00000034u, "HSTAT entry");

	TEST_CHECK(context, febi_image_read(&image, 0x0000, 4) ==
	    0xf0200000u && febi_image_read(&image, 0x03fc, 4) == 0xf0200000u &&
	    febi_image_read(&image, 0x30000, 4) == 0xf0200000u, "CSR in "
	    "unit 0, its alias, and unit 3");
	TEST_CHECK(context, febi_image_read(&image, 0x0000, 1) == 0xf0u &&
	    febi_image_read(&image, 0x0001, 1) == 0x20u &&
	    febi_image_read(&image, 0x0000, 2) == 0xf020u &&
	    febi_image_read(&image, 0x0002, 2) == 0x0000u, "CSR lanes");
	TEST_CHECK(context, febi_image_read(&image, 0x0c00, 4) == 0x34u &&
	    febi_image_read(&image, 0x0c03, 1) == 0x34u &&
	    febi_image_read(&image, 0x10c00, 4) == 0x34u, "HSTAT");
	TEST_CHECK(context, febi_image_read(&image, 0x1000, 4) == 0 &&
	    febi_image_read(&image, 0x8000, 4) == 0 &&
	    febi_image_read(&image, 0x4000, 4) == 0, "R0, EEPROM and FIFO "
	    "read zero");
	TEST_CHECK(context, febi_image_read(&image, 0x0003, 2) == 0 &&
	    febi_image_read(&image, 0x0001, 2) == 0 &&
	    febi_image_read(&image, 0x0002, 4) == 0 &&
	    febi_image_read(&image, 0x0000, 3) == 0, "misaligned cycles and "
	    "a bad width read zero");
}

/*
 * The constructed unit: CSR zero but the live not-busy bit and the input
 * empty latch its first sampling sets; the Nexus as cmpowerup leaves it
 * (nexus-power-up), R3 reading 0x80000924, not the electrical-startup
 * values the diagnostic expects (R2 bits 31:8 and R3 bits 30:0 zero).
 */
static void
test_constructed_state(test_context_t *context)
{
	febi_registers_t registers;
	febi_rig_t rig;

	if (!setup(context, &rig, NULL))
		return;
	febi_inspect(rig.febi, &registers);
	TEST_CHECK(context, registers.csr == (CSR_INPUT_EMPTY |
	    CSR_INPUT_READY | CSR_EEPROM_NOT_BUSY), "CSR 0x%08x",
	    registers.csr);
	TEST_CHECK(context, registers.vector == 0 &&
	    registers.last_data == 0, "vector and last data zero");
	TEST_CHECK(context, registers.nexus[0] == 0 &&
	    registers.nexus[1] == 0 && registers.nexus[2] == 0xc0000000u &&
	    registers.nexus[3] == 0x80000924u, "Nexus R0-R3 0x%08x 0x%08x "
	    "0x%08x 0x%08x", registers.nexus[0], registers.nexus[1],
	    registers.nexus[2], registers.nexus[3]);
	TEST_CHECK(context, (registers.nexus[2] & 0xffffff00u) != 0 &&
	    (registers.nexus[3] & 0x7fffffffu) != 0, "not the electrical "
	    "startup the diagnostic expects");
	TEST_CHECK(context, cm2_inference_record_empty(&rig.record),
	    "construction records nothing");
	febi_rig_fini(&rig);
}

/*
 * febi-hbus-select: HSTAT bits 11:8 retain the Lisp register number of
 * the last HBUS transaction (manual 10.1): 1 a FIFO write, 2 a UCSR0
 * write, 4 a FIFO read, 5 and 6 UCSR0 and UCSR1 reads, 8 and 9 R0, 10
 * and 11 the shadow register, 12 and 13 UCCSA, 14 and 15 UCCSD, each a
 * read and a write. The no-op establishes no select and keeps the last.
 */
static void
test_hbus_selects(test_context_t *context)
{
	static const struct {
		uint32_t	offset;
		bool		write;
		uint32_t	select;
	} transactions[] = {
		{ UCFIFO, true, 1 },
		{ UCSR0, true, 2 },
		{ UCFIFO, false, 4 },
		{ UCSR0, false, 5 },
		{ UCSR1, false, 6 },
		{ NEXUS_R0, true, 9 },		/* selects R1, claimed by 0 */
		{ NEXUS_R0, false, 8 },
		{ NEXUS_SHADOW, false, 10 },
		{ NEXUS_SHADOW, true, 11 },
		{ UCCSA, false, 12 },
		{ UCCSA, true, 13 },
		{ UCCSD, false, 14 },
		{ UCCSD, true, 15 },
	};
	fe_cycle_result_t result;
	febi_stop_t stop;
	febi_rig_t rig;
	uint64_t stamp = 1000;
	uint32_t hstat;

	if (!setup(context, &rig, NULL))
		return;
	write32(context, &rig, 100, CSR, CSR_HBUS_ENABLE);
	for (size_t i = 0; i < CM2_NITEMS(transactions); i++) {
		uint32_t data = transactions[i].offset == NEXUS_R0 ?
		    1u << 26 : 0x40u;

		if (transactions[i].offset == UCFIFO &&
		    !transactions[i].write)
			febi_rig_fill_output(&rig, 0x1u, true);
		(void)access_ok(context, &rig, stamp++,
		    transactions[i].offset, 4, transactions[i].write, data);
		hstat = read32(context, &rig, stamp++, HSTAT);
		TEST_CHECK(context, (hstat >> 8 & 0xfu) ==
		    transactions[i].select, "0x%04x %s: select %u, expected "
		    "%u", transactions[i].offset, transactions[i].write ?
		    "write" : "read", hstat >> 8 & 0xfu,
		    transactions[i].select);
	}
	for (size_t write = 0; write < 2; write++) {
		if (!febi_rig_cycle(&rig, stamp, NOOP, 4, write != 0, 0, NULL,
		    &result, &stop)) {
			TEST_CHECK(context, false, "no-op stopped: %s",
			    stop.error.message);
			break;
		}
		stamp = result.completion_ns + 1;
		hstat = read32(context, &rig, stamp++, HSTAT);
		TEST_CHECK(context, (hstat >> 8 & 0xfu) == 15, "the no-op %s "
		    "kept select 15: %u", write != 0 ? "write" : "read",
		    hstat >> 8 & 0xfu);
	}
	febi_rig_fini(&rig);
}

/*
 * febi-csr-write-one-clear is recorded only when a write's result rests
 * on it: when a covered latch is set, or is written one. A write of zero
 * over clear latches leaves the same CSR under either reading and records
 * nothing; so does a write that covers no latch. The rig's input FIFO
 * holds a word and its ready threshold is out of reach, so no latch is
 * level-held.
 */
static void
test_csr_write_one_clear_recording(test_context_t *context)
{
	febi_rig_params_t params;
	febi_rig_t rig;

	febi_rig_default_params(&params, context->fastpaths);
	params.ready_room = params.input_capacity + 1;
	if (!setup(context, &rig, &params))
		return;
	febi_rig_fill_input(&rig, 1);
	write32(context, &rig, 100, CSR, 0xff000000u);
	TEST_CHECK(context, (read32(context, &rig, 200, CSR) & 0xff000000u) ==
	    0, "every latch clear");

	febi_rig_clear_record(&rig);
	write32(context, &rig, 300, CSR, 0);
	(void)access_ok(context, &rig, 400, CSR + 2, 2, true, 0xffffu);
	TEST_CHECK(context, !febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_CSR_WRITE_ONE_CLEAR), "zero over clear "
	    "latches records nothing");

	write32(context, &rig, 500, CSR, CSR_TIMEOUT);
	TEST_CHECK(context, febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_CSR_WRITE_ONE_CLEAR), "a one over a clear "
	    "latch records it");

	write32(context, &rig, 600, HSTAT, 0);	/* access error */
	febi_rig_clear_record(&rig);
	write32(context, &rig, 700, CSR, 0);
	TEST_CHECK(context, febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_CSR_WRITE_ONE_CLEAR), "zero over a set latch "
	    "records it");
	febi_rig_fini(&rig);
}

/*
 * A D8 or D16 access that would launch an HBUS transfer stops with
 * narrow-hbus (code 0x03000003, U13) before anything happens: a D16 read
 * of UCSR0 and a D8 write to the FIFO leave the unit as it was.
 */
static void
test_narrow_hbus_stops(test_context_t *context)
{
	febi_state_t before, after;
	febi_rig_t rig;

	if (!setup(context, &rig, NULL))
		return;
	febi_state(rig.febi, &before);
	expect_stop(context, &rig, 200, UCSR0 + 2, 2, false, 0, 0x03000003u);
	expect_stop(context, &rig, 300, UCFIFO + 1, 1, true, 0x5a,
	    0x03000003u);
	febi_state(rig.febi, &after);
	TEST_CHECK(context, febi_rig_state_equal(&rig, &before, &after) &&
	    rig.pushes == 0 && rig.samples == 0, "a narrow HBUS access "
	    "changed something");
	febi_rig_fini(&rig);
}

/*
 * The FEBI's own stop reasons and their names (design-febi.md 10.4): the
 * values are persistent, carried by a recording's END, so each is pinned
 * here as a literal and a renumbering fails.
 */
static void
test_stop_reason_values(test_context_t *context)
{
	static const struct {
		febi_stop_reason_t	reason;
		int			value;
		const char		*name;
	} reasons[] = {
		{ FEBI_STOP_STRICT_INFERENCE, 0, "strict-inference" },
		{ FEBI_STOP_RESERVED_OFFSET, 1, "reserved-offset" },
		{ FEBI_STOP_UCSR2_READ, 2, "ucsr2-read" },
		{ FEBI_STOP_NARROW_HBUS, 3, "narrow-hbus" },
		{ FEBI_STOP_SHADOW_NO_SELECTION, 4, "shadow-no-selection" },
		{ FEBI_STOP_LOOPBACK, 5, "loopback" },
		{ FEBI_STOP_NVRAM, 6, "nvram" },
		{ FEBI_STOP_CLOCK_CHANGE, 7, "clock-change" },
	};

	TEST_CHECK(context, FEBI_STOP_REASON_COUNT == CM2_NITEMS(reasons),
	    "%d reasons, expected %zu", (int)FEBI_STOP_REASON_COUNT,
	    CM2_NITEMS(reasons));
	for (size_t i = 0; i < CM2_NITEMS(reasons); i++)
		TEST_CHECK(context, (int)reasons[i].reason ==
		    reasons[i].value && strcmp(febi_stop_reason_name(
		    reasons[i].reason), reasons[i].name) == 0, "reason %d: "
		    "%s, expected %d %s", (int)reasons[i].reason,
		    febi_stop_reason_name(reasons[i].reason), reasons[i].value,
		    reasons[i].name);
}

/*
 * The sequencer's stop values (seq/seq_port.h), which the FEBI places in
 * the stop code of a gang-skew it raises, pinned to their literals with
 * each name: recordings carry the codes, so a value never changes.
 */
static void
test_sequencer_stop_values(test_context_t *context)
{
	static const struct {
		cm2_seq_stop_reason_t	reason;
		int			value;
		const char		*name;
	} reasons[] = {
		{ CM2_SEQ_STOP_UNDEFINED_MICROWORD, 0, "undefined-microword" },
		{ CM2_SEQ_STOP_DIAGNOSTICS_REGISTER, 1,
		    "diagnostics-register" },
		{ CM2_SEQ_STOP_MADDR_CODE_3, 2, "maddr-code-3" },
		{ CM2_SEQ_STOP_STACK_EMPTY, 3, "stack-empty" },
		{ CM2_SEQ_STOP_RAM_END_UNDEFINED, 4, "ram-end-undefined" },
		{ CM2_SEQ_STOP_IO_ABSENT, 5, "io-absent" },
		{ CM2_SEQ_STOP_COUNTER_CONFLICT, 6, "counter-conflict" },
		{ CM2_SEQ_STOP_SHIFT_CONFLICT, 7, "shift-conflict" },
		{ CM2_SEQ_STOP_MONITOR_CONFLICT, 8, "monitor-conflict" },
		{ CM2_SEQ_STOP_DIAGNOSTIC_MODE, 9, "diagnostic-mode" },
		{ CM2_SEQ_STOP_REGISTER_MODE_3, 10, "register-mode-3" },
		{ CM2_SEQ_STOP_CONTROL_STORE_BUSY, 11, "control-store-busy" },
		{ CM2_SEQ_STOP_GANG_SKEW, 12, "gang-skew" },
		{ CM2_SEQ_STOP_UNKNOWN_CONTROL_STORE, 13,
		    "unknown-control-store" },
		{ CM2_SEQ_STOP_BUDGET, 14, "budget" },
		{ CM2_SEQ_STOP_OFIFO_OVERRUN, 15, "ofifo-overrun" },
		{ CM2_SEQ_STOP_PUSH_IN_RESET, 16, "push-in-reset" },
		{ CM2_SEQ_STOP_NVM_ACCESS, 17, "nvm-access" },
	};

	TEST_CHECK(context, CM2_SEQ_STOP_COUNT == CM2_NITEMS(reasons),
	    "%d reasons, expected %zu", (int)CM2_SEQ_STOP_COUNT,
	    CM2_NITEMS(reasons));
	for (size_t i = 0; i < CM2_NITEMS(reasons); i++)
		TEST_CHECK(context, (int)reasons[i].reason ==
		    reasons[i].value && strcmp(cm2_seq_stop_name(
		    reasons[i].reason), reasons[i].name) == 0, "reason %d: "
		    "%s, expected %d %s", (int)reasons[i].reason,
		    cm2_seq_stop_name(reasons[i].reason), reasons[i].value,
		    reasons[i].name);
	TEST_CHECK(context, CM2_SEQ_ACCEPTED == 0 && CM2_SEQ_DROPPED == 1 &&
	    CM2_SEQ_WAIT == 2 && CM2_SEQ_STOP == 3 &&
	    CM2_SEQ_NO_TARGET == 4, "the outcomes in the sequencer's order");
}

/*
 * A stop of an operation that is no register cycle names the operation
 * and its stamp, not an offset it does not have: an acknowledge at a
 * level the funnel never sends, and a bus reset past the latest time,
 * both the caller's bugs.
 */
static void
test_operation_stops_name_the_operation(test_context_t *context)
{
	febi_rig_params_t params;
	fe_iack_result_t iack;
	febi_stop_t stop;
	febi_rig_t rig;
	uint8_t levels;

	if (!setup(context, &rig, NULL))
		return;
	TEST_CHECK(context, !febi_acknowledge(rig.febi, 9, 4321, &iack,
	    &stop) && stop.stamp_ns == 4321 &&
	    strstr(stop.error.message, "offset") == NULL &&
	    strstr(stop.error.message, "interrupt acknowledge") != NULL &&
	    strstr(stop.error.message, "4321 ns") != NULL, "an acknowledge "
	    "at level 9: %s", stop.error.message);
	TEST_CHECK(context, !febi_bus_reset(rig.febi, UINT64_MAX, &stop) &&
	    stop.stamp_ns == UINT64_MAX &&
	    strstr(stop.error.message, "offset") == NULL &&
	    strstr(stop.error.message, "bus reset") != NULL, "a bus reset "
	    "past the latest time: %s", stop.error.message);
	febi_rig_fini(&rig);

	/*
	 * A strict unit whose enabled input-empty latch, set by sampling,
	 * rests on febi-condition-level stops collecting the levels, with
	 * the stamp of the reply that collects them (design-febi.md 9.1).
	 */
	febi_rig_default_params(&params, context->fastpaths);
	params.strict = true;
	if (!setup(context, &rig, &params))
		return;
	(void)access_ok(context, &rig, 100, CSR, 4, true, CSR_LEVEL_3 |
	    CSR_MASTER_ENABLE | CSR_ENABLE_INPUT_EMPTY);
	TEST_CHECK(context, !febi_collect_irq(rig.febi, 12345, &levels,
	    &stop) && stop.code == FEBI_OWN_STOP_CODE(
	    FEBI_STOP_STRICT_INFERENCE) &&
	    stop.inference == CM2_INFERENCE_FEBI_CONDITION_LEVEL &&
	    stop.stamp_ns == 12345 &&
	    strstr(stop.error.message, "offset") == NULL &&
	    strstr(stop.error.message, "interrupt levels") != NULL &&
	    strstr(stop.error.message, "12345 ns") != NULL, "the levels of "
	    "a strict unit: %s", stop.error.message);
	febi_rig_fini(&rig);
}

static const test_case_t cases[] = {
	TEST_CASE(test_sequencer_stop_values),
	TEST_CASE(test_operation_stops_name_the_operation),
	TEST_CASE(test_stop_reason_values),
	TEST_CASE(test_narrow_hbus_stops),
	TEST_CASE(test_every_aligned_alias),
	TEST_CASE(test_hbus_selects),
	TEST_CASE(test_csr_write_one_clear_recording),
	TEST_CASE(test_eeprom_first_and_last_word),
	TEST_CASE(test_csr_lanes),
	TEST_CASE(test_csr_clear_and_set),
	TEST_CASE(test_live_status_against_latches),
	TEST_CASE(test_hstat_output_ready_with_exception),
	TEST_CASE(test_read_only_writes),
	TEST_CASE(test_noop_and_disabled_hbus),
	TEST_CASE(test_vector_and_iack),
	TEST_CASE(test_reset_domains),
	TEST_CASE(test_disconnected_image),
	TEST_CASE(test_constructed_state),
};

int
main(void)
{
	return (test_main("febi_registers", cases, CM2_NITEMS(cases)));
}

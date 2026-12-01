/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Rev 3 Nexus fixtures (design-febi.md 8, 11.1) through one FEBI unit:
 * host discovery, the access field and its claims, the routes, R1 to R3
 * storage, NVRAM controls, clocks, loopback and HBUS parity events.
 *
 * Register fields are literals from manual 3.3 (through ARC611
 * sys/nexus-code.h and the rev 3 Nexus diagnostic): R0 bits 30:29 the
 * host port, 28 loopback, 27:26 the shadow selection, 25:24 the claimant,
 * 12 + 3n host n's read port, 3x sequencer x's write port; R3 bit 3n host
 * n's parity error, 3n + 1 its reset, 3n + 2 its exception disable, 16:15
 * the clock code, 31 NVRAM not-busy.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/inference.h>

#include "febi/febi.h"
#include "frontend/frontend.h"
#include "support/febi_rig.h"
#include "harness.h"

#define CSR		0x0000u
#define HSTAT		0x0c00u
#define NEXUS_R0	0x1000u
#define NEXUS_SHADOW	0x1400u
#define UCSR0		0x1800u
#define NOOP		0x2c00u
#define UCFIFO		0x4000u

#define CSR_FORCE_PARITY	0x00000800u
#define CSR_CHECK_PARITY	0x00020000u
#define CSR_HBUS_ENABLE		0x00100000u
#define CSR_TIMEOUT		0x20000000u
#define HSTAT_CM_EXCEPTION	0x0020u

/* R0 values: select register n claimed by host h, and port fields. */
#define R0_ACCESS(n, h)		(((uint32_t)(n) << 26) | ((uint32_t)(h) << 24))
#define R0_BREAK_CLAIM		0x40000000u
#define R0_LOOPBACK		0x10000000u
#define R0_WRITE_PORT_0_DISABLED 0x00000004u
#define R0_HOST_0_DIRECT_SEQ_1	0x00005000u	/* read port 0: direct, 1 */

#define LIMIT_CODE_0_NS		12800u

static bool
setup(test_context_t *context, febi_rig_t *rig, const febi_rig_params_t *params)
{
	febi_rig_params_t defaults;
	fe_cycle_result_t result;
	febi_stop_t stop;
	cm2_error_t error;

	if (params == NULL) {
		febi_rig_default_params(&defaults, context->fastpaths);
		params = &defaults;
	}
	if (!TEST_REQUIRE_STATUS(context, febi_rig_init(rig, params, &error),
	    CM2_OK, &error))
		return (false);
	if (!TEST_REQUIRE(context, febi_rig_cycle(rig, 100, CSR, 4, true,
	    CSR_HBUS_ENABLE, NULL, &result, &stop), "setup stopped")) {
		febi_rig_fini(rig);
		return (false);
	}
	return (true);
}

/* A cycle that must complete OK at its stamp; returns the data. */
static uint32_t
access_ok(test_context_t *context, febi_rig_t *rig, uint64_t stamp,
    uint32_t offset, bool write, uint32_t data)
{
	fe_cycle_result_t result;
	febi_stop_t stop;

	if (!febi_rig_cycle(rig, stamp, offset, 4, write, data, NULL, &result,
	    &stop)) {
		TEST_CHECK(context, false, "0x%04x at %llu stopped: %s", offset,
		    (unsigned long long)stamp, stop.error.message);
		return (0);
	}
	TEST_CHECK(context, result.status == FE_OK &&
	    result.completion_ns == stamp, "0x%04x at %llu: status %d at "
	    "%llu", offset, (unsigned long long)stamp, (int)result.status,
	    (unsigned long long)result.completion_ns);
	return (result.data);
}

/* A cycle no target acknowledges: OK reading all ones at the limit. */
static void
expect_unacknowledged(test_context_t *context, febi_rig_t *rig,
    uint64_t stamp, uint32_t offset, bool write)
{
	fe_cycle_result_t result;
	febi_stop_t stop;

	if (!febi_rig_cycle(rig, stamp, offset, 4, write, 0x12345678u, NULL,
	    &result, &stop)) {
		TEST_CHECK(context, false, "0x%04x stopped: %s", offset,
		    stop.error.message);
		return;
	}
	TEST_CHECK(context, result.status == FE_OK &&
	    result.completion_ns == stamp + LIMIT_CODE_0_NS &&
	    result.data == (write ? 0 : 0xffffffffu), "0x%04x unacknowledged: "
	    "status %d data 0x%08x at %llu", offset, (int)result.status,
	    result.data, (unsigned long long)result.completion_ns);
}

/*
 * A cycle expected to end with a stop the FEBI raises, with the stop code
 * code (source << 24 | reason, design D26; the FEBI's source is 0x03).
 */
static void
expect_stop(test_context_t *context, febi_rig_t *rig, uint64_t stamp,
    uint32_t offset, bool write, uint32_t data, uint32_t code)
{
	fe_cycle_result_t result;
	febi_stop_t stop;

	TEST_CHECK(context, !febi_rig_cycle(rig, stamp, offset, 4, write, data,
	    NULL, &result, &stop) && stop.raised && stop.code == code,
	    "0x%04x <- 0x%08x: expected stop 0x%08x, got 0x%08x: %s",
	    offset, data, code, stop.code, stop.error.message);
}

/*
 * R0 reads its host port in bits 30:29 whatever the routes, so the
 * driver finds its port before any download (manual 16.2).
 */
static void
test_host_discovery(test_context_t *context)
{
	febi_params_t params;
	febi_rig_t rig;
	febi_t *host_2;
	cm2_error_t error;

	if (!setup(context, &rig, NULL))
		return;
	TEST_CHECK(context, access_ok(context, &rig, 200, NEXUS_R0, false,
	    0) == 0, "host 0 reads port 0");

	bzero(&params, sizeof(params));
	params.seq_ops = &febi_rig_seq_ops;
	params.seq = &rig;
	params.machine_ops = &febi_rig_machine_ops;
	params.machine = &rig;
	params.profile = cm2_timing_profile_lookup(1);
	params.fastpaths = context->fastpaths;
	params.clock_hz = FEBI_RIG_CLOCK_HZ;
	params.sequencers = 1;
	params.host = 2;
	if (TEST_REQUIRE_STATUS(context, febi_create(&params, &host_2,
	    &error), CM2_OK, &error)) {
		febi_registers_t registers;

		febi_inspect(host_2, &registers);
		TEST_CHECK(context, registers.nexus[0] == 0x40000000u,
		    "host 2 reads port 2 in bits 30:29: 0x%08x",
		    registers.nexus[0]);
		febi_free(host_2);
	}
	params.host = 4;
	TEST_CHECK_STATUS(context, febi_create(&params, &host_2, &error),
	    CM2_ERR_INVALID, &error);
	febi_rig_fini(&rig);
}

/*
 * The access field selects R1, R2 or R3 for its claimant; selection 0
 * reaches no register and stops (U14).
 */
static void
test_shadow_selection(test_context_t *context)
{
	febi_rig_t rig;

	if (!setup(context, &rig, NULL))
		return;
	expect_stop(context, &rig, 200, NEXUS_SHADOW, false, 0,
	    0x03000004u);	/* shadow-no-selection */
	febi_rig_fini(&rig);

	if (!setup(context, &rig, NULL))
		return;
	access_ok(context, &rig, 200, NEXUS_R0, true, R0_ACCESS(1, 0));
	access_ok(context, &rig, 300, NEXUS_SHADOW, true, 0x00000001u);
	TEST_CHECK(context, access_ok(context, &rig, 400, NEXUS_SHADOW, false,
	    0) == 0x00000001u, "R1 holds the lock word");
	access_ok(context, &rig, 500, NEXUS_R0, true, R0_ACCESS(2, 0));
	TEST_CHECK(context, access_ok(context, &rig, 600, NEXUS_SHADOW, false,
	    0) == 0xc0000000u, "R2 powered down");
	access_ok(context, &rig, 700, NEXUS_R0, true, R0_ACCESS(3, 0));
	TEST_CHECK(context, access_ok(context, &rig, 800, NEXUS_SHADOW, false,
	    0) == 0x80000924u, "R3 initialized");
	TEST_CHECK(context, febi_rig_recorded(&rig,
	    CM2_INFERENCE_NEXUS_R3_STORAGE), "an R3 read records "
	    "nexus-r3-storage");
	febi_rig_fini(&rig);
}

/*
 * Another host's claim (here written by host 0 itself, naming host 2):
 * shadow accesses go unacknowledged and normal R0 writes are ignored
 * (manual 3.3); bit 30 breaks the claim and installs the write's own
 * fields, a foreign claim it carries included (nexus-access-control).
 */
static void
test_claims(test_context_t *context)
{
	febi_rig_t rig;

	if (!setup(context, &rig, NULL))
		return;
	access_ok(context, &rig, 200, NEXUS_R0, true, R0_ACCESS(1, 2));
	TEST_CHECK(context, access_ok(context, &rig, 300, NEXUS_R0, false, 0) ==
	    R0_ACCESS(1, 2), "the claim is installed");
	febi_rig_clear_record(&rig);
	expect_unacknowledged(context, &rig, 400, NEXUS_SHADOW, false);
	TEST_CHECK(context, febi_rig_recorded(&rig,
	    CM2_INFERENCE_NEXUS_ACCESS_CONTROL), "the refused shadow access "
	    "records nexus-access-control");
	access_ok(context, &rig, 20000, CSR, true, CSR_HBUS_ENABLE |
	    CSR_TIMEOUT);
	access_ok(context, &rig, 20100, NEXUS_R0, true, R0_ACCESS(1, 0));
	TEST_CHECK(context, access_ok(context, &rig, 20200, NEXUS_R0, false,
	    0) == R0_ACCESS(1, 2), "a normal write is ignored");

	access_ok(context, &rig, 20300, NEXUS_R0, true, R0_BREAK_CLAIM |
	    R0_ACCESS(1, 2));
	TEST_CHECK(context, access_ok(context, &rig, 20400, NEXUS_R0, false,
	    0) == R0_ACCESS(1, 2), "bit 30 with the foreign claim installs "
	    "it again");
	access_ok(context, &rig, 20500, NEXUS_R0, true, R0_BREAK_CLAIM |
	    R0_ACCESS(2, 0));
	TEST_CHECK(context, access_ok(context, &rig, 20600, NEXUS_R0, false,
	    0) == R0_ACCESS(2, 0), "bit 30 installs the replacement claim");
	TEST_CHECK(context, access_ok(context, &rig, 20700, NEXUS_SHADOW,
	    false, 0) == 0xc0000000u, "and its shadow access succeeds");
	febi_rig_fini(&rig);
}

/*
 * Routes: write port 0 disabled leaves host 0 no write target, so a FIFO
 * write goes unacknowledged; a direct read naming the absent sequencer 1
 * gives no read target. Neither reaches the sequencer.
 */
static void
test_routes_and_absent_ports(test_context_t *context)
{
	febi_rig_t rig;

	if (!setup(context, &rig, NULL))
		return;
	access_ok(context, &rig, 200, NEXUS_R0, true,
	    R0_WRITE_PORT_0_DISABLED);
	febi_rig_clear_record(&rig);
	expect_unacknowledged(context, &rig, 300, UCFIFO, true);
	TEST_CHECK(context, rig.pushes == 0, "no push reached the sequencer");
	TEST_CHECK(context, febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_MISSING_TARGET), "records "
	    "febi-missing-target");
	febi_rig_fini(&rig);

	if (!setup(context, &rig, NULL))
		return;
	febi_rig_fill_output(&rig, 0x1234u, true);
	access_ok(context, &rig, 200, NEXUS_R0, true, R0_HOST_0_DIRECT_SEQ_1);
	expect_unacknowledged(context, &rig, 300, UCFIFO, false);
	TEST_CHECK(context, rig.pops == 0 && rig.output_count == 1,
	    "the word stays");
	expect_unacknowledged(context, &rig, 20000, UCSR0, false);
	febi_rig_fini(&rig);
}

/*
 * Every R0 commit tells the sequencer the route changed, which advances
 * its host generation and so ends any loop summary and makes every
 * preparation stale, whether or not the commit changes the route: a
 * write of the power-up value, one that only selects a register, and
 * one that disables a write port each advance the rig's generation by
 * one.
 */
static void
test_every_r0_commit_changes_route(test_context_t *context)
{
	static const uint32_t values[] = { 0, R0_ACCESS(2, 0),
	    R0_WRITE_PORT_0_DISABLED, 0 };
	febi_rig_t rig;
	uint64_t before;

	if (!setup(context, &rig, NULL))
		return;
	for (size_t i = 0; i < CM2_NITEMS(values); i++) {
		before = rig.generation;
		access_ok(context, &rig, 200 + 100 * i, NEXUS_R0, true,
		    values[i]);
		TEST_CHECK(context, rig.generation == before + 1, "the R0 "
		    "write of 0x%08x advances the generation by one, not "
		    "%llu", values[i],
		    (unsigned long long)(rig.generation - before));
	}
	febi_rig_fini(&rig);
}

/*
 * R2 stores every bit, 15:9 included (test-rev-3-nexus.lisp walks them);
 * selecting the chip with its output enabled would read the NVRAM, and a
 * write pulse with the chip selected and its write enable set would
 * write it: both stop (U4). A pulse with the chip deselected does
 * nothing.
 */
static void
test_r2_and_nvram(test_context_t *context)
{
	febi_rig_t rig;

	if (!setup(context, &rig, NULL))
		return;
	access_ok(context, &rig, 200, NEXUS_R0, true, R0_ACCESS(2, 0));
	access_ok(context, &rig, 300, NEXUS_SHADOW, true, 0xc000fe5au);
	TEST_CHECK(context, access_ok(context, &rig, 400, NEXUS_SHADOW, false,
	    0) == 0xc000fe5au, "R2 bits 15:9 store");
	TEST_CHECK(context, febi_rig_recorded(&rig,
	    CM2_INFERENCE_NEXUS_NVRAM_ENABLE), "records nexus-nvram-enable");
	access_ok(context, &rig, 500, NEXUS_R0, true, R0_ACCESS(3, 0));
	access_ok(context, &rig, 600, NEXUS_SHADOW, true, 0x80000924u);
	TEST_CHECK(context, access_ok(context, &rig, 700, NEXUS_SHADOW, false,
	    0) == 0x80000924u, "a pulse with the chip deselected does "
	    "nothing");
	access_ok(context, &rig, 800, NEXUS_R0, true, R0_ACCESS(2, 0));
	expect_stop(context, &rig, 900, NEXUS_SHADOW, true, 0x00000000u,
	    0x03000006u);	/* nvram */
	febi_rig_fini(&rig);

	if (!setup(context, &rig, NULL))
		return;
	access_ok(context, &rig, 200, NEXUS_R0, true, R0_ACCESS(2, 0));
	access_ok(context, &rig, 300, NEXUS_SHADOW, true, 0x80000100u);
	access_ok(context, &rig, 400, NEXUS_R0, true, R0_ACCESS(3, 0));
	expect_stop(context, &rig, 500, NEXUS_SHADOW, true, 0x80000924u,
	    0x03000006u);	/* nvram */
	febi_rig_fini(&rig);
}

/*
 * R3 under nexus-r3-storage: the software's 0x7FFF reset-and-disable
 * write reads back as 0x80000924 (resets read zero, thermal warnings
 * zero, bit 31 idle); bits 30:17 store; a clock code the machine lacks
 * stops before R3 changes.
 */
static void
test_r3_storage_and_clocks(test_context_t *context)
{
	febi_rig_t rig;

	if (!setup(context, &rig, NULL))
		return;
	access_ok(context, &rig, 200, NEXUS_R0, true, R0_ACCESS(3, 0));
	access_ok(context, &rig, 300, NEXUS_SHADOW, true, 0x00007fffu);
	TEST_CHECK(context, access_ok(context, &rig, 400, NEXUS_SHADOW, false,
	    0) == 0x80000924u, "0x7FFF reads 0x80000924");
	access_ok(context, &rig, 500, NEXUS_SHADOW, true, 0x7ffe0000u);
	TEST_CHECK(context, access_ok(context, &rig, 600, NEXUS_SHADOW, false,
	    0) == 0xfffe0000u, "bits 30:17 store, bit 31 reads idle");
	expect_stop(context, &rig, 700, NEXUS_SHADOW, true, 0x00008924u,
	    0x03000007u);	/* clock-change */
	febi_rig_fini(&rig);
}

/*
 * Loopback (U8): GBUS register and FIFO accesses stop, while R0, the
 * shadow register and the no-op keep their behavior, so software can
 * clear the bit.
 */
static void
test_loopback(test_context_t *context)
{
	febi_rig_t rig;

	if (!setup(context, &rig, NULL))
		return;
	access_ok(context, &rig, 200, NEXUS_R0, true, R0_LOOPBACK |
	    R0_ACCESS(1, 0));
	TEST_CHECK(context, access_ok(context, &rig, 300, NEXUS_SHADOW, false,
	    0) == 0, "the shadow register still answers");
	expect_unacknowledged(context, &rig, 400, NOOP, false);
	expect_stop(context, &rig, 20000, UCSR0, false, 0,
	    0x03000005u);	/* loopback */
	febi_rig_fini(&rig);

	if (!setup(context, &rig, NULL))
		return;
	access_ok(context, &rig, 200, NEXUS_R0, true, R0_LOOPBACK);
	access_ok(context, &rig, 300, NEXUS_R0, true, 0);
	(void)access_ok(context, &rig, 400, UCFIFO, true, 1);
	TEST_CHECK(context, rig.pushes == 1, "cleared loopback lets the FIFO "
	    "through");
	febi_rig_fini(&rig);
}

/*
 * An HBUS parity event (a forced-parity write the Nexus receives) sets
 * the host's channel error in R0 bit 31 and R3 bit 0. Power-up R3
 * disables host 0's Nexus exception, so HSTAT shows none; enabling it
 * makes the channel error an exception; resetting the error clears both
 * bits, unless the resetting write itself carries a parity event.
 */
static void
test_parity_events(test_context_t *context)
{
	febi_rig_t rig;

	if (!setup(context, &rig, NULL))
		return;
	access_ok(context, &rig, 200, NEXUS_R0, true, R0_ACCESS(1, 0));
	access_ok(context, &rig, 300, CSR, true, CSR_HBUS_ENABLE |
	    CSR_FORCE_PARITY);
	access_ok(context, &rig, 400, NEXUS_SHADOW, true, 0x00000002u);
	access_ok(context, &rig, 500, CSR, true, CSR_HBUS_ENABLE);
	TEST_CHECK(context, access_ok(context, &rig, 600, NEXUS_SHADOW, false,
	    0) == 0x00000002u, "unchecked forced write stored");
	TEST_CHECK(context, access_ok(context, &rig, 700, NEXUS_R0, false,
	    0) == (0x80000000u | R0_ACCESS(1, 0)), "R0 channel error");
	TEST_CHECK(context, (access_ok(context, &rig, 800, HSTAT, false, 0) &
	    HSTAT_CM_EXCEPTION) == 0, "disabled exception");

	access_ok(context, &rig, 900, NEXUS_R0, true, R0_ACCESS(3, 0));
	TEST_CHECK(context, access_ok(context, &rig, 1000, NEXUS_SHADOW,
	    false, 0) == 0x80000925u, "R3 bit 0 set");
	access_ok(context, &rig, 1100, NEXUS_SHADOW, true, 0x00000920u);
	TEST_CHECK(context, (access_ok(context, &rig, 1200, HSTAT, false, 0) &
	    HSTAT_CM_EXCEPTION) != 0, "an enabled channel error is an "
	    "exception");

	access_ok(context, &rig, 1300, CSR, true, CSR_HBUS_ENABLE |
	    CSR_FORCE_PARITY);
	access_ok(context, &rig, 1400, NEXUS_SHADOW, true, 0x00000922u);
	access_ok(context, &rig, 1500, CSR, true, CSR_HBUS_ENABLE);
	TEST_CHECK(context, (access_ok(context, &rig, 1600, NEXUS_SHADOW,
	    false, 0) & 1u) != 0, "a reset carrying its own event leaves it");
	access_ok(context, &rig, 1700, NEXUS_SHADOW, true, 0x00000922u);
	TEST_CHECK(context, access_ok(context, &rig, 1800, NEXUS_SHADOW,
	    false, 0) == 0x80000920u, "reset clears R3 bit 0");
	TEST_CHECK(context, (access_ok(context, &rig, 1900, NEXUS_R0, false,
	    0) & 0x80000000u) == 0, "and R0 bit 31");
	febi_rig_fini(&rig);
}

/*
 * An R0 write whose route would join sequencers with unequal FIFO lines
 * stops with gang-skew, carrying the sequencer's skew, and R0 keeps its
 * value.
 */
static void
test_gang_skew(test_context_t *context)
{
	febi_rig_params_t params;
	fe_cycle_result_t result;
	febi_registers_t registers;
	febi_stop_t stop;
	febi_rig_t rig;

	febi_rig_default_params(&params, context->fastpaths);
	params.skew = true;
	if (!setup(context, &rig, &params))
		return;
	TEST_CHECK(context, !febi_rig_cycle(&rig, 200, NEXUS_R0, 4, true,
	    0x00000001u, NULL, &result, &stop) &&
	    stop.raised && stop.code == 0x0100000cu && stop.host == 0 &&
	    stop.skew.line != NULL, "the sequencer's gang-skew (source 1, "
	    "reason 12) with the writing host and its skew: %s",
	    stop.error.message);
	febi_inspect(rig.febi, &registers);
	TEST_CHECK(context, registers.nexus[0] == 0, "R0 unchanged");
	febi_rig_fini(&rig);
}

/*
 * Restore derives the route from the restored R0 and asks the sequencer
 * whether its groups are in step: a form whose groups are not is
 * refused with CM2_ERR_INVALID naming R0, the group and the line that
 * differs, and the unit keeps its state (design-partitions.md 5.6).
 */
static void
test_restore_refuses_route_out_of_step(test_context_t *context)
{
	uint8_t saved[FEBI_RIG_SAVED_BYTES];
	febi_rig_params_t params;
	febi_rig_t rig, other;
	cm2_error_t error;
	uint64_t before;
	size_t length;

	febi_rig_default_params(&params, context->fastpaths);
	if (!setup(context, &rig, &params))
		return;
	(void)access_ok(context, &rig, 200, NEXUS_R0, true,
	    R0_WRITE_PORT_0_DISABLED);
	length = febi_save(rig.febi, saved, sizeof(saved));

	params.skew = true;
	if (!setup(context, &other, &params))
		goto out;
	before = febi_digest(other.febi);
	TEST_CHECK_STATUS(context, febi_restore(other.febi, saved, length,
	    rig.now_ns, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK(context, strstr(error.message, "R0") != NULL &&
	    strstr(error.message, "not in step") != NULL &&
	    strstr(error.message, "ififo_empty") != NULL &&
	    febi_digest(other.febi) == before, "the refusal names R0, "
	    "the skew and its line, and changes nothing: %s", error.message);
	febi_rig_fini(&other);

	params.skew = false;
	if (!setup(context, &other, &params))
		goto out;
	TEST_CHECK_STATUS(context, febi_restore(other.febi, saved, length,
	    rig.now_ns, &error), CM2_OK, &error);
	TEST_CHECK(context, febi_digest(other.febi) ==
	    febi_digest(rig.febi), "a form whose groups are in step "
	    "restores");
	febi_rig_fini(&other);
out:
	febi_rig_fini(&rig);
}

/*
 * Only a forced transfer the FEBI puts on the HBUS raises the Nexus
 * parity event: one acknowledged and not suppressed by the FEBI's own
 * check (febi-parity-policy). A checked forced write to R0 or to the
 * shadow register is suppressed and raises none, nor does a forced no-op
 * nobody acknowledges; a forced push into a full input FIFO is
 * acknowledged and dropped, and raises it, as an accepted one does.
 */
static void
test_parity_events_only_from_the_bus(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint32_t	offset;
		uint32_t	csr;
		bool		full;
		bool		event;
	} writes[] = {
		{ "a checked R0 write", NEXUS_R0, CSR_CHECK_PARITY, false,
		    false },
		{ "a checked shadow write", NEXUS_SHADOW, CSR_CHECK_PARITY,
		    false, false },
		{ "a no-op write", NOOP, 0, false, false },
		{ "an unchecked shadow write", NEXUS_SHADOW, 0, false, true },
		{ "a checked push", UCFIFO, CSR_CHECK_PARITY, false, true },
		{ "a dropped push", UCFIFO, 0, true, true },
	};
	febi_rig_params_t params;

	febi_rig_default_params(&params, context->fastpaths);
	params.input_capacity = 4;
	for (size_t i = 0; i < CM2_NITEMS(writes); i++) {
		fe_cycle_result_t result;
		febi_stop_t stop;
		febi_rig_t rig;
		uint32_t r0;

		if (!setup(context, &rig, &params))
			return;
		access_ok(context, &rig, 200, NEXUS_R0, true, R0_ACCESS(1, 0));
		if (writes[i].full)
			febi_rig_fill_input(&rig, 4);
		access_ok(context, &rig, 300, CSR, true, CSR_HBUS_ENABLE |
		    CSR_FORCE_PARITY | writes[i].csr);
		TEST_CHECK(context, febi_rig_cycle(&rig, 400, writes[i].offset,
		    4, true, R0_ACCESS(1, 0), NULL, &result, &stop),
		    "%s stopped: %s", writes[i].what, stop.error.message);
		access_ok(context, &rig, 20000, CSR, true, CSR_HBUS_ENABLE);
		r0 = access_ok(context, &rig, 20100, NEXUS_R0, false, 0);
		TEST_CHECK(context, ((r0 & 0x80000000u) != 0) ==
		    writes[i].event, "%s: R0 0x%08x, %s", writes[i].what, r0,
		    writes[i].event ? "expected the event" : "expected none");
		TEST_CHECK(context, (r0 & 0x7fffffffu) == R0_ACCESS(1, 0),
		    "%s: R0's fields kept", writes[i].what);
		febi_rig_fini(&rig);
	}
}

/*
 * An R3 write's bit-31 pulse is ignored while R2 leaves the NVRAM
 * disabled; the write's result then rests on nexus-nvram-enable and on
 * what R2's value rests on (nexus-power-up at construction). A write
 * without the pulse rests on neither.
 */
static void
test_r3_pulse_rests_on_r2(test_context_t *context)
{
	static const bool pulses[] = { true, false };

	for (size_t i = 0; i < CM2_NITEMS(pulses); i++) {
		febi_rig_t rig;
		uint32_t data = 0x00000924u | (pulses[i] ? 0x80000000u : 0);

		if (!setup(context, &rig, NULL))
			return;
		access_ok(context, &rig, 200, NEXUS_R0, true, R0_ACCESS(3, 0));
		febi_rig_clear_record(&rig);
		access_ok(context, &rig, 300, NEXUS_SHADOW, true, data);
		TEST_CHECK(context, febi_rig_recorded(&rig,
		    CM2_INFERENCE_NEXUS_NVRAM_ENABLE) == pulses[i] &&
		    febi_rig_recorded(&rig, CM2_INFERENCE_NEXUS_POWER_UP) ==
		    pulses[i], "pulse %d: nexus-nvram-enable and R2's "
		    "nexus-power-up %s", pulses[i], pulses[i] ? "recorded" :
		    "not recorded");
		TEST_CHECK(context, access_ok(context, &rig, 400, NEXUS_SHADOW,
		    false, 0) == 0x80000924u, "pulse %d: R3 stored, bit 31 "
		    "idle", pulses[i]);
		febi_rig_fini(&rig);
	}
}

/*
 * R0's provenance (design-febi.md 8.2): a write whose outcome
 * nexus-access-control decided, one that sets bit 30, leaves R0 resting
 * on that entry, so the next operation prepared under the route records
 * it again; a write without bit 30 leaves R0 resting on nothing.
 */
static void
test_claim_break_leaves_r0_resting_on_it(test_context_t *context)
{
	febi_state_t state;
	febi_rig_t rig;

	if (!setup(context, &rig, NULL))
		return;
	access_ok(context, &rig, 200, NEXUS_R0, true, R0_BREAK_CLAIM |
	    R0_ACCESS(1, 0));
	febi_state(rig.febi, &state);
	TEST_CHECK(context, febi_prov_has(state.nexus.r0_prov,
	    CM2_INFERENCE_NEXUS_ACCESS_CONTROL), "R0 rests on "
	    "nexus-access-control");
	febi_rig_clear_record(&rig);
	(void)access_ok(context, &rig, 300, UCSR0, false, 0);
	TEST_CHECK(context, febi_rig_recorded(&rig,
	    CM2_INFERENCE_NEXUS_ACCESS_CONTROL), "a read under the route "
	    "records it");

	access_ok(context, &rig, 400, NEXUS_R0, true, R0_ACCESS(1, 0));
	febi_state(rig.febi, &state);
	TEST_CHECK(context, febi_prov_empty(state.nexus.r0_prov), "a write "
	    "without bit 30 leaves R0 resting on nothing");
	febi_rig_fini(&rig);
}

static const test_case_t cases[] = {
	TEST_CASE(test_claim_break_leaves_r0_resting_on_it),
	TEST_CASE(test_host_discovery),
	TEST_CASE(test_shadow_selection),
	TEST_CASE(test_claims),
	TEST_CASE(test_routes_and_absent_ports),
	TEST_CASE(test_every_r0_commit_changes_route),
	TEST_CASE(test_r2_and_nvram),
	TEST_CASE(test_r3_storage_and_clocks),
	TEST_CASE(test_loopback),
	TEST_CASE(test_parity_events),
	TEST_CASE(test_gang_skew),
	TEST_CASE(test_restore_refuses_route_out_of_step),
	TEST_CASE(test_parity_events_only_from_the_bus),
	TEST_CASE(test_r3_pulse_rests_on_r2),
};

int
main(void)
{
	return (test_main("febi_nexus", cases, CM2_NITEMS(cases)));
}

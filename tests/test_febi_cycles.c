/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * FEBI completion and abort fixtures (design-febi.md 11.2), against the
 * rig's minimal sequencer, whose output words and input room appear only
 * in slots the test scripts.
 *
 * Times are at 7 MHz, where tick t begins at t * 250 / 7 ns: tick 7k is
 * the whole nanosecond 250k, and every other tick falls between two. A
 * slot's effects are first visible at the first whole nanosecond after
 * its start; an access at T runs the slots that start before T's first
 * tick. The HBUS limit of CSR code c is (c + 1) * 12,800 ns under cost
 * model 1. Expected stamps below are worked out from those rules by hand,
 * not by the conversions the model uses.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include <cm2/error.h>
#include <cm2/inference.h>

#include "febi/febi.h"
#include "frontend/frontend.h"
#include "support/febi_rig.h"
#include "harness.h"

#define CSR		0x0000u
#define VECTOR		0x0400u
#define LAST_DATA	0x0800u
#define HSTAT		0x0c00u
#define NEXUS_R0	0x1000u
#define UCSR0		0x1800u
#define UCSR1		0x1c00u
#define UCCSA		0x2400u
#define UCCSD		0x2800u
#define NOOP		0x2c00u
#define UCFIFO		0x4000u
#define EEPROM		0x8000u

/* R0 bit 2: write port 0 disabled, so host 0 has no write target. */
#define R0_WRITE_PORT_0_OFF	0x00000004u

/* R0 bit 30: the write breaks any claim (nexus-access-control). */
#define R0_BREAK_CLAIM		0x40000000u

#define CSR_CODE_15		0x0000000fu
#define CSR_LEVEL_3		0x00000030u
#define CSR_MASTER_ENABLE	0x00000080u
#define CSR_FORCE_PARITY	0x00000800u
#define CSR_ENABLE_TIMEOUT	0x00002000u
#define CSR_ENABLE_EXCEPTION	0x00008000u
#define CSR_BERR_ON_TIMEOUT	0x00010000u
#define CSR_CHECK_PARITY	0x00020000u
#define CSR_DISABLE_ON_ERROR	0x00040000u
#define CSR_HBUS_ENABLE		0x00100000u
#define CSR_EEPROM_NOT_BUSY	0x00200000u
#define CSR_EEPROM_WRITE	0x00400000u
#define CSR_INPUT_EMPTY		0x01000000u
#define CSR_HBUS_DIRTY		0x08000000u
#define CSR_TIMEOUT		0x20000000u
#define CSR_PARITY_ERROR	0x40000000u
#define CSR_CM_EXCEPTION	0x80000000u

#define HSTAT_DISABLED_ERROR	0x0010u
#define HSTAT_SELECT(hstat)	(((hstat) >> 8) & 0xfu)
#define HSTAT_PARITY		0x1000u
#define HSTAT_PARITY_VALID	0x2000u

/* A stamp on a whole tick: tick 56,000 is exactly 2,000,000 ns. */
#define T0		2000000u
#define T0_TICK		56000u

static bool
setup(test_context_t *context, febi_rig_t *rig,
    const febi_rig_params_t *params, uint32_t csr)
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
	    csr, NULL, &result, &stop), "CSR setup stopped: %s",
	    stop.error.message)) {
		febi_rig_fini(rig);
		return (false);
	}
	return (true);
}

/* One cycle that must complete; *result says how. */
static bool
cycle(test_context_t *context, febi_rig_t *rig, uint64_t stamp,
    uint32_t offset, bool write, uint32_t data, const uint64_t *deadline,
    fe_cycle_result_t *result)
{
	febi_stop_t stop;

	return (TEST_REQUIRE(context, febi_rig_cycle(rig, stamp, offset, 4,
	    write, data, deadline, result, &stop), "cycle at %llu to 0x%04x "
	    "stopped: %s", (unsigned long long)stamp, offset,
	    stop.error.message));
}

static void
expect_reply(test_context_t *context, const char *what,
    const fe_cycle_result_t *result, fe_status_t status, uint32_t data,
    uint64_t completion)
{
	TEST_CHECK(context, result->status == status &&
	    result->data == data && result->completion_ns == completion,
	    "%s: status %d data 0x%08x at %llu; expected %d 0x%08x at %llu",
	    what, (int)result->status, result->data,
	    (unsigned long long)result->completion_ns, (int)status, data,
	    (unsigned long long)completion);
}

static uint32_t
inspect_csr(const febi_rig_t *rig)
{
	febi_registers_t registers;

	febi_inspect(rig->febi, &registers);
	return (registers.csr);
}

static uint32_t
inspect_hstat(const febi_rig_t *rig)
{
	febi_registers_t registers;

	febi_inspect(rig->febi, &registers);
	return (registers.hstat);
}

/*
 * A waiting read against fresh reads. The producer's slot at tick 70
 * starts on the whole nanosecond 2,500, so it follows an access at 2,500
 * and the waiting read completes at 2,501; a fresh read at 2,501 gives the
 * same reply. At tick 71, which starts at 2,535.7 ns, the first stamp to
 * see the word is 2,536, which also lies inside that slot.
 */
static void
test_wait_matches_fresh_read(test_context_t *context)
{
	static const struct {
		uint64_t	slot_tick;
		uint64_t	visible_ns;
	} cases[] = {
		{ .slot_tick = 70, .visible_ns = 2501 },
		{ .slot_tick = 71, .visible_ns = 2536 },
	};
	fe_cycle_result_t waited, fresh, early;
	febi_rig_t rig;

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE))
			return;
		febi_rig_produce_at(&rig, cases[i].slot_tick, 0x600dcafeu,
		    true);
		if (cycle(context, &rig, 1000, UCFIFO, false, 0, NULL, &waited))
			expect_reply(context, "waiting read", &waited, FE_OK,
			    0x600dcafeu, cases[i].visible_ns);
		TEST_CHECK(context, febi_rig_recorded(&rig,
		    CM2_INFERENCE_FEBI_FIFO_WAIT), "the wait records "
		    "febi-fifo-wait");
		febi_rig_fini(&rig);

		if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE))
			return;
		febi_rig_produce_at(&rig, cases[i].slot_tick, 0x600dcafeu,
		    true);
		if (cycle(context, &rig, cases[i].visible_ns, UCFIFO, false, 0,
		    NULL, &fresh))
			expect_reply(context, "fresh read", &fresh, FE_OK,
			    0x600dcafeu, cases[i].visible_ns);
		TEST_CHECK(context, !febi_rig_recorded(&rig,
		    CM2_INFERENCE_FEBI_FIFO_WAIT),
		    "a fresh read does not wait");
		febi_rig_fini(&rig);

		/* One nanosecond earlier the slot has not run: it waits. */
		if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE))
			return;
		febi_rig_produce_at(&rig, cases[i].slot_tick, 0x600dcafeu,
		    true);
		if (cycle(context, &rig, cases[i].visible_ns - 1, UCFIFO, false,
		    0, NULL, &early))
			expect_reply(context, "read a nanosecond early", &early,
			    FE_OK, 0x600dcafeu, cases[i].visible_ns);
		febi_rig_fini(&rig);
	}
}

/*
 * The FEBI owns the wait and steps it slot by slot (design-febi.md 6.1):
 * a read waiting from 1,000 ns over five slots that change nothing it
 * waits for (ticks 40 to 44) and the producer at tick 70 advances once
 * per slot, preparing again after each, and completes at 2,501 as in the
 * case above.
 */
static void
test_wait_steps_one_slot_per_advance(test_context_t *context)
{
	fe_cycle_result_t result;
	febi_rig_t rig;

	if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE))
		return;
	for (uint64_t tick = 40; tick < 45; tick++)
		febi_rig_consume_at(&rig, tick, 0);
	febi_rig_produce_at(&rig, 70, 0x600dcafeu, true);
	rig.most_slots_per_advance = 0;
	rig.samples = 0;
	if (cycle(context, &rig, 1000, UCFIFO, false, 0, NULL, &result))
		expect_reply(context, "waiting read", &result, FE_OK,
		    0x600dcafeu, 2501);
	TEST_CHECK(context, rig.most_slots_per_advance == 1, "an advance ran "
	    "%u slots", rig.most_slots_per_advance);
	TEST_CHECK(context, rig.samples == 7, "a preparation at the stamp and "
	    "after each of six slots, not %llu",
	    (unsigned long long)rig.samples);
	febi_rig_fini(&rig);
}

/*
 * A wait over a halted sequencer has no next change, so it advances
 * straight to its expiry: the read from 1,000 ns runs the halting slot at
 * tick 40, prepares once more, and expires at H (13,800 ns, code 0) with
 * the all-ones reply of bit 16 clear; the producer after the halt never
 * runs.
 */
static void
test_halted_wait_goes_to_expiry(test_context_t *context)
{
	fe_cycle_result_t result;
	febi_rig_t rig;

	if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE))
		return;
	febi_rig_halt_at(&rig, 40);
	febi_rig_produce_at(&rig, 70, 0x600dcafeu, true);
	rig.most_slots_per_advance = 0;
	rig.samples = 0;
	if (cycle(context, &rig, 1000, UCFIFO, false, 0, NULL, &result))
		expect_reply(context, "read over a halted core", &result,
		    FE_OK, 0xffffffffu, 13800);
	TEST_CHECK(context, rig.most_slots_per_advance == 1 &&
	    rig.samples == 2 && rig.output_count == 0, "one slot, two "
	    "preparations, no word: %u slots, %llu preparations",
	    rig.most_slots_per_advance, (unsigned long long)rig.samples);
	TEST_CHECK(context, (inspect_csr(&rig) & CSR_TIMEOUT) != 0,
	    "the timeout latched");
	febi_rig_fini(&rig);
}

/*
 * Acceptance against the HBUS limit, code 0: T = 1,000 gives H = 13,800,
 * whose first tick is 387 (13,800 * 7 / 250 = 386.4). A word from the slot
 * at tick 385 (13,750 ns exactly) is seen at 13,751, first tick 386:
 * accepted. One from tick 386 is seen at 13,786, first tick 387, H's own:
 * readiness at the boundary loses, the read expires at H and the word
 * stays. A word ready at the stamp completes at the stamp.
 */
static void
test_acceptance_at_the_hbus_limit(test_context_t *context)
{
	fe_cycle_result_t result;
	febi_rig_t rig;

	if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE))
		return;
	febi_rig_fill_output(&rig, 0x11u, true);
	if (cycle(context, &rig, 1000, UCFIFO, false, 0, NULL, &result))
		expect_reply(context, "word at the stamp", &result, FE_OK,
		    0x11u, 1000);
	febi_rig_fini(&rig);

	if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE))
		return;
	febi_rig_produce_at(&rig, 385, 0x22u, true);
	if (cycle(context, &rig, 1000, UCFIFO, false, 0, NULL, &result))
		expect_reply(context, "word just before the limit", &result,
		    FE_OK, 0x22u, 13751);
	febi_rig_fini(&rig);

	if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE))
		return;
	febi_rig_produce_at(&rig, 386, 0x33u, true);
	if (cycle(context, &rig, 1000, UCFIFO, false, 0, NULL, &result))
		expect_reply(context, "word at the limit", &result, FE_OK,
		    0xffffffffu, 13800);
	TEST_CHECK(context, rig.output_count == 1 && rig.pops == 0,
	    "the expired read removed nothing");
	TEST_CHECK(context, (inspect_csr(&rig) & CSR_TIMEOUT) != 0,
	    "timeout latched");
	febi_rig_fini(&rig);

	/* After the limit, with bit 16 set: BERR at H. */
	if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE | CSR_BERR_ON_TIMEOUT))
		return;
	febi_rig_produce_at(&rig, 400, 0x44u, true);
	if (cycle(context, &rig, 1000, UCFIFO, false, 0, NULL, &result))
		expect_reply(context, "word after the limit", &result, FE_BERR,
		    0, 13800);
	if (cycle(context, &rig, 20000, VECTOR, false, 0, NULL, &result))
		TEST_CHECK(context, rig.output_count == 1 && rig.pops == 0,
		    "the word that came later stays in the FIFO");
	febi_rig_fini(&rig);
}

/*
 * The master deadline against the HBUS expiry, code 15 at T0: H is
 * 2,204,800 ns, first tick 61,735 (61,734.4). Bit 16 never changes a
 * master expiry's TIMEOUT.
 *  - D == H: D wins the tie; a word seen at 2,204,786 (slot at tick
 *    61,734) is at the boundary tick and loses.
 *  - H < D within that tick (D = H + 10): D still wins; the target is
 *    canceled and the reply is TIMEOUT at D.
 *  - D < H within that tick (D = H - 10): TIMEOUT at D.
 *  - D a tick earlier: TIMEOUT at D.
 *  - H earlier (code 0, D at H + 192,000): the HBUS reply at H.
 */
static void
test_master_deadline_against_hbus_expiry(test_context_t *context)
{
	static const struct {
		const char	*name;
		uint32_t	csr;
		uint64_t	deadline;
		fe_status_t	status;
		uint32_t	data;
		uint64_t	completion;
	} cases[] = {
		{ "H == D", CSR_CODE_15, T0 + 204800, FE_TIMEOUT, 0,
		    T0 + 204800 },
		{ "H == D, bit 16", CSR_CODE_15 | CSR_BERR_ON_TIMEOUT,
		    T0 + 204800, FE_TIMEOUT, 0, T0 + 204800 },
		{ "H < D, one tick", CSR_CODE_15, T0 + 204810, FE_TIMEOUT, 0,
		    T0 + 204810 },
		{ "D < H, one tick", CSR_CODE_15, T0 + 204790, FE_TIMEOUT, 0,
		    T0 + 204790 },
		{ "D a tick earlier", CSR_CODE_15 | CSR_BERR_ON_TIMEOUT,
		    T0 + 100000, FE_TIMEOUT, 0, T0 + 100000 },
		{ "H earlier, bit 16 clear", 0, T0 + 204800, FE_OK,
		    0xffffffffu, T0 + 12800 },
		{ "H earlier, bit 16 set", CSR_BERR_ON_TIMEOUT, T0 + 204800,
		    FE_BERR, 0, T0 + 12800 },
	};
	fe_cycle_result_t result;
	febi_rig_t rig;

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE |
		    cases[i].csr))
			return;
		febi_rig_produce_at(&rig, 61734, 0x55u, true);
		febi_rig_clear_record(&rig);
		if (cycle(context, &rig, T0, UCFIFO, false, 0,
		    &cases[i].deadline, &result))
			expect_reply(context, cases[i].name, &result,
			    cases[i].status, cases[i].data,
			    cases[i].completion);
		TEST_CHECK(context, rig.pops == 0, "%s: nothing popped",
		    cases[i].name);
		TEST_CHECK(context, (inspect_csr(&rig) & CSR_TIMEOUT) != 0,
		    "%s: timeout latched", cases[i].name);
		if (cases[i].status == FE_TIMEOUT)
			TEST_CHECK(context, febi_rig_recorded(&rig,
			    CM2_INFERENCE_FEBI_DEADLINE_ABORT), "%s: records "
			    "febi-deadline-abort", cases[i].name);
		febi_rig_fini(&rig);
	}

	/* The word of tick 61,733 is seen at 2,204,751: accepted. */
	if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE | CSR_CODE_15))
		return;
	febi_rig_produce_at(&rig, 61733, 0x66u, true);
	if (cycle(context, &rig, T0, UCFIFO, false, 0,
	    &(uint64_t){ T0 + 204800 }, &result))
		expect_reply(context, "word before the shared boundary",
		    &result, FE_OK, 0x66u, 2204751);
	febi_rig_fini(&rig);
}

/*
 * H < D within one tick: the target is canceled at H and the machine runs
 * on to D for the reply. The slot at tick 61,734 runs and its word stays,
 * since the canceled pop is not retried; an EEPROM commit at E = D - 5
 * runs before the reply, one at E = D + 5 does not, although its first
 * tick is D's.
 */
static void
test_cancel_at_h_reply_at_d(test_context_t *context)
{
	static const struct {
		uint64_t	commit_ns;
		bool		committed;
	} events[] = {
		{ .commit_ns = T0 + 204805, .committed = true },
		{ .commit_ns = T0 + 204815, .committed = false },
	};
	const uint64_t deadline = T0 + 204810;
	fe_cycle_result_t result;
	febi_rig_t rig;

	for (size_t i = 0; i < CM2_NITEMS(events); i++) {
		if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE | CSR_CODE_15 |
		    CSR_EEPROM_WRITE))
			return;
		febi_rig_produce_at(&rig, 61734, 0x77u, true);
		if (!cycle(context, &rig, events[i].commit_ns - 1000000,
		    EEPROM, true, 0x5au, NULL, &result))
			break;
		if (cycle(context, &rig, T0, UCFIFO, false, 0, &deadline,
		    &result))
			expect_reply(context, "pop canceled at H", &result,
			    FE_TIMEOUT, 0, deadline);
		TEST_CHECK(context, rig.output_count == 1 && rig.pops == 0,
		    "the slot ran and its word stays");
		TEST_CHECK(context, ((inspect_csr(&rig) &
		    CSR_EEPROM_NOT_BUSY) != 0) == events[i].committed,
		    "EEPROM commit at %llu %s before the reply at %llu",
		    (unsigned long long)events[i].commit_ns,
		    events[i].committed ? "runs" : "does not run",
		    (unsigned long long)deadline);
		febi_rig_fini(&rig);
	}
}

/*
 * febi-ififo-full: a write to a full input FIFO completes at its stamp
 * like an accepted one and enqueues nothing, even when room comes at
 * once; it keeps the bookkeeping (data and select 1 retained, HBUS dirty)
 * and latches no condition, so no error, no disable-on-error and no
 * interrupt. It is not an immediate push: the credit is zero. The FEBI
 * completes it without committing the sequencer's DROPPED preparation,
 * which the rig refuses as an internal error (seq_port.h).
 */
static void
test_full_input_write_is_dropped(test_context_t *context)
{
	febi_rig_params_t params;
	fe_cycle_result_t result;
	febi_rig_t rig;
	uint32_t csr, hstat;

	febi_rig_default_params(&params, context->fastpaths);
	params.input_capacity = 4;
	if (!setup(context, &rig, &params, CSR_HBUS_ENABLE |
	    CSR_DISABLE_ON_ERROR | CSR_LEVEL_3 | CSR_MASTER_ENABLE |
	    CSR_ENABLE_TIMEOUT))
		return;
	febi_rig_fill_input(&rig, 4);
	febi_rig_consume_at(&rig, T0_TICK, 1);
	TEST_CHECK(context, febi_rig_credit(&rig) == 0, "no credit when full");
	febi_rig_clear_record(&rig);
	if (cycle(context, &rig, T0, UCFIFO, true, 0x0badf00du, NULL,
	    &result))
		expect_reply(context, "full-input write", &result, FE_OK, 0,
		    T0);
	TEST_CHECK(context, febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_IFIFO_FULL) && !febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_FIFO_WAIT), "records febi-ififo-full only");
	TEST_CHECK(context, rig.pushes == 0 && rig.input_count == 4,
	    "the word was dropped");
	if (cycle(context, &rig, T0 + 100, VECTOR, false, 0, NULL, &result))
		TEST_CHECK(context, rig.input_count == 3, "the slot after it "
		    "consumed one word, and nothing joined: %u words",
		    rig.input_count);
	csr = inspect_csr(&rig);
	hstat = inspect_hstat(&rig);
	TEST_CHECK(context, (csr & (CSR_TIMEOUT | CSR_HBUS_DIRTY |
	    CSR_HBUS_ENABLE)) == (CSR_HBUS_DIRTY | CSR_HBUS_ENABLE),
	    "dirty, no timeout, still enabled: 0x%08x", csr);
	TEST_CHECK(context, HSTAT_SELECT(hstat) == 1, "select 1 retained: "
	    "0x%04x", hstat);
	TEST_CHECK(context, febi_irq_levels(rig.febi) == 0, "no interrupt");
	if (cycle(context, &rig, T0 + 200, LAST_DATA, false, 0, NULL,
	    &result))
		TEST_CHECK(context, result.data == 0x0badf00du, "write data "
		    "retained");
	febi_rig_fini(&rig);
}

/*
 * Only a pop may wait and only a push may be dropped (design-febi.md
 * 7.2): a sequencer that answers otherwise fails the run with an internal
 * error before anything is launched, and before what its answer rests on
 * (seq-uccsd-word-order here, standing for any entry) is recorded. The credit and
 * a posted write, which prepare the same push, report the same internal
 * error rather than a credit of zero or a refused post (design-febi.md
 * 11.2), and the credit's failure names the credit, which is no cycle.
 */
static void
test_impossible_outcomes_fail(test_context_t *context)
{
	static const bool writes[] = { true, false };
	febi_rig_params_t params;
	fe_cycle_result_t result;
	fe_cycle_t posted;
	febi_stop_t stop;
	febi_rig_t rig;
	uint32_t credit;
	bool accepted = true;

	febi_rig_default_params(&params, context->fastpaths);
	params.wrong_outcomes = true;
	params.reply_prov = CM2_SEQ_PROV_UCCSD_ORDER;
	for (size_t i = 0; i < CM2_NITEMS(writes); i++) {
		if (!setup(context, &rig, &params, CSR_HBUS_ENABLE))
			return;
		febi_rig_clear_record(&rig);
		TEST_CHECK(context, !febi_rig_cycle(&rig, 1000, UCFIFO, 4,
		    writes[i], 1, NULL, &result, &stop) && stop.raised &&
		    stop.code == 0x01ffffffu &&
		    stop.error.status == CM2_ERR_INTERNAL, "%s: the "
		    "sequencer's internal failure", writes[i] ?
		    "a waiting push" : "a dropped pop");
		TEST_CHECK(context, !febi_rig_recorded(&rig,
		    CM2_INFERENCE_SEQ_UCCSD_WORD_ORDER) &&
		    (inspect_csr(&rig) & CSR_HBUS_DIRTY) == 0, "%s: nothing "
		    "recorded or launched", writes[i] ? "push" : "pop");
		febi_rig_fini(&rig);
	}

	if (!setup(context, &rig, &params, CSR_HBUS_ENABLE))
		return;
	credit = 1;
	TEST_CHECK(context, !febi_credit(rig.febi, &credit, &stop) &&
	    credit == 0 && stop.raised && stop.code == 0x01ffffffu &&
	    stop.error.status == CM2_ERR_INTERNAL, "the credit reports the "
	    "sequencer's internal failure, got %s", stop.error.message);
	TEST_CHECK(context, stop.operation == FEBI_OPERATION_CREDIT &&
	    strstr(stop.error.message, "the posting credit") != NULL &&
	    strstr(stop.error.message, "offset") == NULL, "the credit's "
	    "failure names the credit, not a cycle: %s", stop.error.message);
	febi_rig_fini(&rig);

	if (!setup(context, &rig, &params, CSR_HBUS_ENABLE))
		return;
	febi_rig_clear_record(&rig);
	bzero(&posted, sizeof(posted));
	posted.stamp_ns = 1000;
	posted.offset = UCFIFO;
	posted.width = 4;
	posted.write = true;
	posted.data = 1;
	TEST_CHECK(context, !febi_post(rig.febi, &posted, &accepted, &stop) &&
	    !accepted && stop.raised && stop.code == 0x01ffffffu &&
	    stop.error.status == CM2_ERR_INTERNAL, "a post reports the "
	    "sequencer's internal failure rather than a refusal, got %s",
	    stop.error.message);
	TEST_CHECK(context, !febi_rig_recorded(&rig,
	    CM2_INFERENCE_SEQ_UCCSD_WORD_ORDER) &&
	    (inspect_csr(&rig) & CSR_HBUS_DIRTY) == 0, "the failed post "
	    "recorded or launched nothing");
	febi_rig_fini(&rig);
}

/*
 * A write with no target (R0 disables write port 0) waits for its HBUS
 * limit and expires; what it leaves: its data and select (1, the FIFO
 * write) retained at issue, HBUS dirty, the timeout latch,
 * disable-on-error, and with the timeout enabled an interrupt request.
 * An empty-output read that expires leaves the previous last data and
 * select 4, and removes nothing though a word comes later.
 */
static void
test_expired_transfers_leave_no_target_effect(test_context_t *context)
{
	fe_cycle_result_t result;
	febi_rig_t rig;
	uint32_t csr, hstat;

	if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE |
	    CSR_DISABLE_ON_ERROR | CSR_LEVEL_3 | CSR_MASTER_ENABLE |
	    CSR_ENABLE_TIMEOUT))
		return;
	if (!cycle(context, &rig, 1000, NEXUS_R0, true, R0_WRITE_PORT_0_OFF,
	    NULL, &result))
		return;
	if (cycle(context, &rig, T0, UCFIFO, true, 0x0badf00du, NULL,
	    &result))
		expect_reply(context, "unacknowledged write", &result, FE_OK, 0,
		    T0 + 12800);
	TEST_CHECK(context, rig.pushes == 0 && rig.input_count == 0,
	    "nothing enqueued");
	csr = inspect_csr(&rig);
	hstat = inspect_hstat(&rig);
	TEST_CHECK(context, (csr & (CSR_TIMEOUT | CSR_HBUS_DIRTY)) ==
	    (CSR_TIMEOUT | CSR_HBUS_DIRTY), "timeout and dirty: 0x%08x", csr);
	TEST_CHECK(context, (csr & CSR_HBUS_ENABLE) == 0, "disable-on-error "
	    "cleared the HBUS enable");
	TEST_CHECK(context, HSTAT_SELECT(hstat) == 1, "select 1 retained: "
	    "0x%04x", hstat);
	TEST_CHECK(context, febi_irq_levels(rig.febi) == 0x04u, "timeout "
	    "requests level 3");
	if (cycle(context, &rig, T0 + 100100, LAST_DATA, false, 0, NULL,
	    &result))
		TEST_CHECK(context, result.data == 0x0badf00du, "write data "
		    "retained at issue");
	febi_rig_fini(&rig);

	if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE))
		return;
	febi_rig_produce_at(&rig, T0_TICK + 1000, 0x99u, true);
	if (!cycle(context, &rig, 1000, LAST_DATA, true, 0x13579bdfu, NULL,
	    &result))
		return;
	if (cycle(context, &rig, T0, UCFIFO, false, 0,
	    &(uint64_t){ T0 + 5000 }, &result))
		expect_reply(context, "empty-output read", &result, FE_TIMEOUT,
		    0, T0 + 5000);
	if (cycle(context, &rig, T0 + 100000, LAST_DATA, false, 0, NULL,
	    &result))
		TEST_CHECK(context, result.data == 0x13579bdfu, "a failed read "
		    "keeps the last data");
	TEST_CHECK(context, rig.pops == 0 && rig.output_count == 1,
	    "nothing removed though a word came");
	TEST_CHECK(context, HSTAT_SELECT(inspect_hstat(&rig)) == 4,
	    "select 4 retained");
	febi_rig_fini(&rig);
}

/*
 * Work before the deadline stays: an exception raised by a slot during a
 * read that then times out is latched, and the deadline is still met.
 */
static void
test_unrelated_work_before_the_deadline_stays(test_context_t *context)
{
	fe_cycle_result_t result;
	febi_rig_t rig;

	if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE))
		return;
	febi_rig_exception_at(&rig, T0_TICK + 10, true);
	if (cycle(context, &rig, T0, UCFIFO, false, 0,
	    &(uint64_t){ T0 + 2000 }, &result))
		expect_reply(context, "read during the exception", &result,
		    FE_TIMEOUT, 0, T0 + 2000);
	TEST_CHECK(context, (inspect_csr(&rig) & CSR_CM_EXCEPTION) != 0,
	    "the slot's exception was latched");
	febi_rig_fini(&rig);
}

/*
 * A deadline whose first tick is the stamp's: even a word ready at the
 * stamp is at the boundary, so the cycle ends at D with TIMEOUT. A
 * deadline one tick later lets it complete at the stamp.
 */
static void
test_deadline_within_the_stamps_tick(test_context_t *context)
{
	fe_cycle_result_t result;
	febi_rig_t rig;

	if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE))
		return;
	febi_rig_fill_output(&rig, 0xaau, true);
	if (cycle(context, &rig, T0, UCFIFO, false, 0, &(uint64_t){ T0 },
	    &result))
		expect_reply(context, "D == T", &result, FE_TIMEOUT, 0, T0);
	TEST_CHECK(context, rig.output_count == 1, "the word stays");
	if (cycle(context, &rig, T0 + 100, UCFIFO, false, 0,
	    &(uint64_t){ T0 + 140 }, &result))
		expect_reply(context, "D a tick later", &result, FE_OK, 0xaau,
		    T0 + 100);
	febi_rig_fini(&rig);
}

/*
 * IACK at a slot's start: the slot at tick 56,000 (exactly T0) raises the
 * exception the interrupt rests on, so an IACK at T0 precedes it and
 * passes, and one at T0 + 1 sees the sampled request and claims. Repeated
 * accesses at one stamp run no further slot.
 */
static void
test_iack_at_a_slot_start(test_context_t *context)
{
	fe_iack_result_t iack;
	fe_cycle_result_t result;
	febi_stop_t stop;
	febi_rig_t rig;
	size_t next_slot;

	if (!setup(context, &rig, NULL, CSR_LEVEL_3 | CSR_MASTER_ENABLE |
	    CSR_ENABLE_EXCEPTION))
		return;
	if (!cycle(context, &rig, 200, VECTOR, true, 0x000000c4u, NULL,
	    &result))
		return;
	febi_rig_exception_at(&rig, T0_TICK, true);
	TEST_CHECK(context, febi_acknowledge(rig.febi, 3, T0, &iack, &stop) &&
	    !iack.claimed, "IACK at the slot's start passes");
	TEST_CHECK(context, febi_irq_levels(rig.febi) == 0, "and its reply "
	    "carries no request");
	next_slot = rig.next_slot;
	if (cycle(context, &rig, T0, VECTOR, false, 0, NULL, &result))
		TEST_CHECK(context, rig.next_slot == next_slot, "a repeated "
		    "access at the stamp ran no slot");
	TEST_CHECK(context, febi_acknowledge(rig.febi, 3, T0 + 1, &iack,
	    &stop) && iack.claimed && iack.vector == 0xc4u, "IACK a "
	    "nanosecond later claims");
	febi_rig_fini(&rig);
}

/*
 * The latches sample at slot boundaries, not only at accesses: an
 * exception that a slot raises and the next clears before a halt is
 * latched although no register access saw it live.
 */
static void
test_slots_sample_without_access(test_context_t *context)
{
	fe_cycle_result_t result;
	febi_rig_t rig;

	if (!setup(context, &rig, NULL, 0))
		return;
	febi_rig_produce_at(&rig, 1000, 0x1u, true);
	febi_rig_exception_at(&rig, 1001, true);
	febi_rig_exception_at(&rig, 1002, false);
	febi_rig_halt_at(&rig, 1003);
	if (cycle(context, &rig, T0, VECTOR, false, 0, NULL, &result))
		TEST_CHECK(context, (inspect_csr(&rig) & (CSR_CM_EXCEPTION |
		    0x04000000u)) == (CSR_CM_EXCEPTION | 0x04000000u),
		    "exception and output ready latched by the slots: 0x%08x",
		    inspect_csr(&rig));
	TEST_CHECK(context, rig.febi_samples == 3, "each changing slot "
	    "sampled: %llu", (unsigned long long)rig.febi_samples);
	febi_rig_fini(&rig);
}

/*
 * An EEPROM write accepted at 1,010 commits at E = 1,001,010, whose first
 * tick is 28,029. Accesses at E - 1, E and E + 1; one at 1,001,005 shares
 * E's first tick and comes through a slot (tick 28,028, at 1,001,000)
 * that spans both, and still sees the old byte. A no-op whose HBUS expiry
 * is E sees the commit run before its reply.
 */
static void
test_eeprom_event_ordering(test_context_t *context)
{
	static const struct {
		uint64_t	stamp;
		uint32_t	byte;
		bool		busy;
	} reads[] = {
		{ 1001005, 0x00u, true },
		{ 1001009, 0x00u, true },
		{ 1001010, 0x3cu, false },
		{ 1001011, 0x3cu, false },
	};
	fe_cycle_result_t result;
	febi_rig_t rig;

	if (!setup(context, &rig, NULL, CSR_EEPROM_WRITE))
		return;
	febi_rig_consume_at(&rig, 28028, 0);
	if (!cycle(context, &rig, 1010, EEPROM, true, 0x3cu, NULL, &result))
		return;
	for (size_t i = 0; i < CM2_NITEMS(reads); i++) {
		if (!cycle(context, &rig, reads[i].stamp, EEPROM, false, 0,
		    NULL, &result))
			break;
		TEST_CHECK(context, result.data == reads[i].byte &&
		    ((inspect_csr(&rig) & CSR_EEPROM_NOT_BUSY) == 0) ==
		    reads[i].busy, "EEPROM at %llu: 0x%02x %s",
		    (unsigned long long)reads[i].stamp, result.data,
		    reads[i].busy ? "busy expected" : "idle expected");
	}
	febi_rig_fini(&rig);

	if (!setup(context, &rig, NULL, CSR_EEPROM_WRITE | CSR_HBUS_ENABLE))
		return;
	if (!cycle(context, &rig, 1010, EEPROM, true, 0x3cu, NULL, &result))
		return;
	if (cycle(context, &rig, 1001010 - 12800, NOOP, false, 0, NULL,
	    &result))
		expect_reply(context, "no-op expiring at E", &result, FE_OK,
		    0xffffffffu, 1001010);
	TEST_CHECK(context, (inspect_csr(&rig) & CSR_EEPROM_NOT_BUSY) != 0,
	    "the commit due at the expiry ran before the reply");
	febi_rig_fini(&rig);
}

/*
 * febi-parity-policy. A forced push stores parity_ok false and retains
 * the complemented parity bit as invalid; a forced register write is
 * suppressed with checking on and committed with it off.
 */
static void
test_parity_on_writes(test_context_t *context)
{
	fe_cycle_result_t result;
	febi_rig_t rig;
	uint32_t hstat;

	if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE | CSR_FORCE_PARITY))
		return;
	febi_rig_clear_record(&rig);
	/* 0x00000003 has two ones: the odd parity bit is 1, forced 0. */
	if (cycle(context, &rig, 1000, UCFIFO, true, 0x3u, NULL, &result))
		expect_reply(context, "forced push", &result, FE_OK, 0, 1000);
	TEST_CHECK(context, rig.pushes == 1 && !rig.input[0].parity_ok,
	    "the FIFO keeps parity_ok false");
	TEST_CHECK(context, febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_PARITY_POLICY), "records febi-parity-policy");
	hstat = inspect_hstat(&rig);
	TEST_CHECK(context, (hstat & (HSTAT_PARITY | HSTAT_PARITY_VALID)) == 0,
	    "transmitted bit 0, not valid: 0x%04x", hstat);
	febi_rig_fini(&rig);

	if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE | CSR_FORCE_PARITY |
	    CSR_CHECK_PARITY))
		return;
	if (cycle(context, &rig, 1000, UCSR0, true, 0x100u, NULL, &result))
		expect_reply(context, "checked forced write", &result, FE_OK, 0,
		    1000);
	TEST_CHECK(context, rig.register_writes == 0, "suppressed");
	TEST_CHECK(context, (inspect_csr(&rig) & CSR_PARITY_ERROR) != 0,
	    "parity error latched");
	febi_rig_fini(&rig);

	if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE | CSR_FORCE_PARITY |
	    CSR_CHECK_PARITY | CSR_BERR_ON_TIMEOUT))
		return;
	if (cycle(context, &rig, 1000, UCSR0, true, 0x100u, NULL, &result))
		expect_reply(context, "checked forced write, bit 16", &result,
		    FE_BERR, 0, 1000);
	febi_rig_fini(&rig);

	if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE | CSR_FORCE_PARITY))
		return;
	if (cycle(context, &rig, 1000, UCSR0, true, 0x100u, NULL, &result))
		TEST_CHECK(context, rig.register_writes == 1 &&
		    rig.registers[0] == 0x100u, "unchecked forced write "
		    "commits");
	febi_rig_fini(&rig);
}

/*
 * A bad-parity output word read with checking on is consumed once and
 * reported (all ones, OK, with bit 16 clear), the last data kept; the next
 * read reaches the next word. With checking off it reads normally. With
 * disable-on-error the parity error clears the HBUS enable.
 */
static void
test_parity_on_pops(test_context_t *context)
{
	fe_cycle_result_t result;
	febi_rig_t rig;

	if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE | CSR_CHECK_PARITY |
	    CSR_DISABLE_ON_ERROR))
		return;
	febi_rig_fill_output(&rig, 0x11111111u, false);
	febi_rig_fill_output(&rig, 0x22222222u, true);
	if (cycle(context, &rig, 1000, UCFIFO, false, 0, NULL, &result))
		expect_reply(context, "bad word", &result, FE_OK, 0xffffffffu,
		    1000);
	TEST_CHECK(context, rig.pops == 1 && rig.output_count == 1,
	    "consumed once");
	TEST_CHECK(context, (inspect_csr(&rig) & (CSR_PARITY_ERROR |
	    CSR_HBUS_ENABLE)) == CSR_PARITY_ERROR, "parity error, HBUS "
	    "disabled");
	if (cycle(context, &rig, 1100, LAST_DATA, false, 0, NULL, &result))
		TEST_CHECK(context, result.data == 0, "last data kept");
	if (!cycle(context, &rig, 1200, CSR, true, CSR_HBUS_ENABLE |
	    CSR_CHECK_PARITY | CSR_PARITY_ERROR, NULL, &result))
		return;
	if (cycle(context, &rig, 1300, UCFIFO, false, 0, NULL, &result))
		expect_reply(context, "next word", &result, FE_OK, 0x22222222u,
		    1300);
	febi_rig_fini(&rig);

	if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE))
		return;
	febi_rig_fill_output(&rig, 0x11111111u, false);
	if (cycle(context, &rig, 1000, UCFIFO, false, 0, NULL, &result))
		expect_reply(context, "bad word, unchecked", &result, FE_OK,
		    0x11111111u, 1000);
	febi_rig_fini(&rig);
}

/*
 * Strict mode stops before the pop it would make (the word stays) and
 * before a FIFO wait. The strict unit is configured through its own CSR
 * write, which rests on no inference.
 */
static void
test_strict_mode_stops_before_the_target(test_context_t *context)
{
	febi_rig_params_t params;
	fe_cycle_result_t result;
	febi_stop_t stop;
	febi_rig_t strict;

	febi_rig_default_params(&params, context->fastpaths);
	params.strict = true;
	if (!setup(context, &strict, &params, CSR_HBUS_ENABLE |
	    CSR_CHECK_PARITY))
		return;
	febi_rig_fill_output(&strict, 0x11111111u, false);
	TEST_CHECK(context, !febi_rig_cycle(&strict, 1000, UCFIFO, 4, false,
	    0, NULL, &result, &stop) &&
	    stop.raised && stop.code == 0x03000000u &&
	    stop.inference == CM2_INFERENCE_FEBI_ERROR_RESPONSE,
	    "strict stop naming febi-error-response, got %s",
	    stop.error.message);
	TEST_CHECK(context, strict.pops == 0 && strict.output_count == 1,
	    "the word stays");
	febi_rig_fini(&strict);

	if (!setup(context, &strict, &params, CSR_HBUS_ENABLE |
	    CSR_CHECK_PARITY))
		return;
	TEST_CHECK(context, !febi_rig_cycle(&strict, 1000, UCFIFO, 4, false,
	    0, NULL, &result, &stop) &&
	    stop.inference == CM2_INFERENCE_FEBI_FIFO_WAIT, "strict stop "
	    "before the wait, got %s", stop.error.message);
	TEST_CHECK(context, (inspect_csr(&strict) & CSR_HBUS_DIRTY) == 0,
	    "nothing launched");
	febi_rig_fini(&strict);
}

/*
 * A CM exception with disable-on-error clears the HBUS enable when a slot
 * raises it, so a following Nexus access is a disabled cycle: it ends at
 * the HBUS limit and sets HSTAT's disabled indication.
 */
static void
test_cm_exception_disables_the_hbus(test_context_t *context)
{
	fe_cycle_result_t result;
	febi_rig_t rig;

	if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE |
	    CSR_DISABLE_ON_ERROR))
		return;
	febi_rig_exception_at(&rig, 1000, true);
	if (cycle(context, &rig, T0, NEXUS_R0, false, 0, NULL, &result))
		expect_reply(context, "R0 after the exception", &result,
		    FE_OK, 0xffffffffu, T0 + 12800);
	TEST_CHECK(context, (inspect_hstat(&rig) & HSTAT_DISABLED_ERROR) != 0,
	    "disabled indication");
	febi_rig_fini(&rig);
}

/*
 * Metadata provenance is recorded only where a guest reads it: issuing a
 * transaction records nothing; HSTAT's status lane does not carry it,
 * its metadata lane records febi-hbus-metadata and febi-hbus-select once,
 * and the last data records it at its own read.
 */
static void
test_metadata_provenance_at_reads(test_context_t *context)
{
	fe_cycle_result_t result;
	febi_stop_t stop;
	febi_rig_t rig;

	if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE))
		return;
	febi_rig_clear_record(&rig);
	if (!cycle(context, &rig, 1000, UCSR0, true, 0x8u, NULL, &result))
		return;
	TEST_CHECK(context, !febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_HBUS_METADATA), "issue records no metadata");
	(void)febi_rig_cycle(&rig, 1100, HSTAT + 3, 1, false, 0, NULL, &result,
	    &stop);
	TEST_CHECK(context, !febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_HBUS_METADATA) && febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_HSTAT_ERRORS), "the status lane carries no "
	    "metadata");
	(void)febi_rig_cycle(&rig, 1200, HSTAT + 2, 1, false, 0, NULL, &result,
	    &stop);
	TEST_CHECK(context, result.data == 0x02u + HSTAT_PARITY_VALID / 256u,
	    "select 2 (UCSR0 write) and a valid parity bit 0: 0x%02x",
	    result.data);
	TEST_CHECK(context, febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_HBUS_METADATA) && febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_HBUS_SELECT), "the metadata lane records both");
	febi_rig_clear_record(&rig);
	(void)febi_rig_cycle(&rig, 1300, HSTAT + 2, 1, false, 0, NULL, &result,
	    &stop);
	TEST_CHECK(context, !febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_HBUS_METADATA), "a second read finds it "
	    "consumed");
	if (cycle(context, &rig, 1400, LAST_DATA, false, 0, NULL, &result))
		TEST_CHECK(context, result.data == 0x8u &&
		    febi_rig_recorded(&rig, CM2_INFERENCE_FEBI_HBUS_METADATA),
		    "last data records it at its read");
	febi_rig_fini(&rig);
}

/*
 * A cycle that must end with the sequencer's modeled stop reason, which
 * the sequencer raised and recorded itself, so the FEBI reports it as
 * raised elsewhere.
 */
static void
expect_sequencer_stop(test_context_t *context, febi_rig_t *rig,
    uint64_t stamp, uint32_t offset, uint32_t data,
    cm2_seq_stop_reason_t reason)
{
	fe_cycle_result_t result;
	febi_stop_t stop;

	TEST_CHECK(context, !febi_rig_cycle(rig, stamp, offset, 4, true, data,
	    NULL, &result, &stop) && !stop.raised && stop.code == 0 &&
	    stop.error.status != CM2_OK, "0x%04x: expected the sequencer's "
	    "stop, got %s", offset, stop.error.message);
	TEST_CHECK(context, rig->stop_recorded &&
	    rig->recorded_stop == reason, "0x%04x: the sequencer recorded "
	    "its stop %d", offset, (int)reason);
}

/*
 * The sequencer's modeled stops end the run as stops the sequencer's
 * commit records with its own reason: a UCCSA write under register
 * mode 3 (sequencer reason 10), and a push while the core is in reset
 * (push-in-reset, 16; design-febi.md 6.2 and 7.2). Neither changes a
 * register or a FIFO, and a sequencer in reset gives no credit.
 */
static void
test_sequencer_stops(test_context_t *context)
{
	febi_rig_params_t params;
	febi_rig_t rig;

	febi_rig_default_params(&params, context->fastpaths);
	params.stop_register_writes = true;
	if (!setup(context, &rig, &params, CSR_HBUS_ENABLE))
		return;
	expect_sequencer_stop(context, &rig, 1000, UCCSA, 0x100u,
	    (cm2_seq_stop_reason_t)10);
	TEST_CHECK(context, rig.register_writes == 0 && rig.registers[2] == 0,
	    "the register keeps its value");
	febi_rig_fini(&rig);

	febi_rig_default_params(&params, context->fastpaths);
	params.in_reset = true;
	if (!setup(context, &rig, &params, CSR_HBUS_ENABLE))
		return;
	TEST_CHECK(context, febi_rig_credit(&rig) == 0, "no credit in reset: "
	    "%u", febi_rig_credit(&rig));
	expect_sequencer_stop(context, &rig, 1000, UCFIFO, 0x1234u,
	    (cm2_seq_stop_reason_t)16);
	TEST_CHECK(context, rig.pushes == 0 && rig.input_count == 0,
	    "nothing pushed");
	febi_rig_fini(&rig);
}

/*
 * A register write the FEBI's parity check fails never reaches the
 * sequencer, so a stop the sequencer would raise for it does not happen:
 * the write completes as a parity error (febi-parity-policy), as it does
 * on the Nexus paths.
 */
static void
test_parity_before_a_sequencer_stop(test_context_t *context)
{
	febi_rig_params_t params;
	fe_cycle_result_t result;
	febi_rig_t rig;

	febi_rig_default_params(&params, context->fastpaths);
	params.stop_register_writes = true;
	if (!setup(context, &rig, &params, CSR_HBUS_ENABLE | CSR_FORCE_PARITY |
	    CSR_CHECK_PARITY))
		return;
	if (cycle(context, &rig, 1000, UCCSA, true, 0x100u, NULL, &result))
		expect_reply(context, "checked forced write", &result, FE_OK, 0,
		    1000);
	TEST_CHECK(context, !rig.stop_recorded && rig.register_writes == 0,
	    "no stop and no write");
	TEST_CHECK(context, (inspect_csr(&rig) & CSR_PARITY_ERROR) != 0,
	    "parity error latched");
	febi_rig_fini(&rig);
}

/*
 * design-febi.md 6.3's register-read row: with checking on, a read whose
 * parity check fails reports a parity error (all ones and OK with bit 16
 * clear, BERR with it set) and has no side effect: the UCCSD cursor does
 * not step, the last data stays, and the retained parity is invalid.
 * With checking off the read returns the register and steps the cursor.
 */
static void
test_register_read_parity(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint32_t	csr;
		fe_status_t	status;
		uint32_t	data;
	} reads[] = {
		{ "checked", CSR_HBUS_ENABLE | CSR_CHECK_PARITY, FE_OK,
		    0xffffffffu },
		{ "checked, bit 16", CSR_HBUS_ENABLE | CSR_CHECK_PARITY |
		    CSR_BERR_ON_TIMEOUT, FE_BERR, 0 },
	};
	febi_rig_params_t params;
	fe_cycle_result_t result;
	febi_rig_t rig;

	febi_rig_default_params(&params, context->fastpaths);
	params.bad_read_parity = true;
	for (size_t i = 0; i < CM2_NITEMS(reads); i++) {
		if (!setup(context, &rig, &params, reads[i].csr))
			return;
		rig.registers[3] = 0x0c0ffee0u;
		(void)cycle(context, &rig, 1000, LAST_DATA, true, 0x5a5a5a5au,
		    NULL, &result);
		if (cycle(context, &rig, 1100, UCCSD, false, 0, NULL, &result))
			expect_reply(context, reads[i].what, &result,
			    reads[i].status, reads[i].data, 1100);
		TEST_CHECK(context, rig.uccsd_reads == 0, "%s: the cursor "
		    "did not step", reads[i].what);
		TEST_CHECK(context, (inspect_csr(&rig) & CSR_PARITY_ERROR) !=
		    0 && (inspect_hstat(&rig) & HSTAT_PARITY_VALID) == 0,
		    "%s: parity error latched, parity invalid", reads[i].what);
		if (cycle(context, &rig, 1200, LAST_DATA, false, 0, NULL,
		    &result))
			TEST_CHECK(context, result.data == 0x5a5a5a5au,
			    "%s: last data kept: 0x%08x", reads[i].what,
			    result.data);
		febi_rig_fini(&rig);
	}

	if (!setup(context, &rig, &params, CSR_HBUS_ENABLE))
		return;
	rig.registers[3] = 0x0c0ffee0u;
	if (cycle(context, &rig, 1000, UCCSD, false, 0, NULL, &result))
		expect_reply(context, "unchecked", &result, FE_OK, 0x0c0ffee0u,
		    1000);
	TEST_CHECK(context, rig.uccsd_reads == 1 &&
	    (inspect_csr(&rig) & CSR_PARITY_ERROR) == 0, "unchecked: the "
	    "cursor stepped and no error latched");
	febi_rig_fini(&rig);
}

/*
 * febi-hbus-dirty: once a FIFO access sets dirty, sequencer-register,
 * Nexus, no-op and disabled-HBUS accesses leave it set, as they leave a
 * clear one clear.
 */
static void
test_hbus_dirty_left_alone(test_context_t *context)
{
	static const struct {
		uint32_t	offset;
		bool		write;
	} accesses[] = {
		{ UCSR0, false },
		{ UCSR0, true },
		{ NEXUS_R0, false },
		{ NOOP, false },
		{ NOOP, true },
	};
	fe_cycle_result_t result;
	uint64_t stamp = 1000;
	febi_rig_t rig;

	if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE))
		return;
	for (size_t i = 0; i < CM2_NITEMS(accesses); i++) {
		if (!cycle(context, &rig, stamp, accesses[i].offset,
		    accesses[i].write, 0, NULL, &result))
			break;
		stamp = result.completion_ns + 100;
		TEST_CHECK(context, (inspect_csr(&rig) & CSR_HBUS_DIRTY) == 0,
		    "access %zu set dirty", i);
	}
	if (!cycle(context, &rig, stamp, UCFIFO, true, 0x1u, NULL, &result))
		goto out;
	TEST_CHECK(context, (inspect_csr(&rig) & CSR_HBUS_DIRTY) != 0,
	    "the FIFO write sets dirty");
	stamp += 100;
	for (size_t i = 0; i < CM2_NITEMS(accesses); i++) {
		if (!cycle(context, &rig, stamp, accesses[i].offset,
		    accesses[i].write, 0, NULL, &result))
			break;
		stamp = result.completion_ns + 100;
		TEST_CHECK(context, (inspect_csr(&rig) & CSR_HBUS_DIRTY) != 0,
		    "access %zu cleared dirty", i);
	}
	/* A D32 CSR write of zero clears no latch and disables the HBUS. */
	if (!cycle(context, &rig, stamp, CSR, true, 0, NULL, &result) ||
	    !cycle(context, &rig, stamp + 100, UCSR0, false, 0, NULL, &result))
		goto out;
	TEST_CHECK(context, (inspect_csr(&rig) & CSR_HBUS_DIRTY) != 0 &&
	    (inspect_hstat(&rig) & HSTAT_DISABLED_ERROR) != 0, "a disabled "
	    "access leaves dirty set");
out:
	febi_rig_fini(&rig);
}

/*
 * Every decision that reads a CSR control records the control's
 * provenance. Construction leaves the controls resting on
 * febi-local-reset, which a decision records only when the stored
 * controls and the set-up word decide it differently; a D8 write to lane
 * 1 (bits 23:16) gives the HBUS enable and the parity check fresh values
 * and leaves the limit code and force-parity resting on it. An accepted
 * read uses neither; an expiry uses the limit code, 0 stored and 2 in the
 * set-up word, so it records the entry; a write uses force-parity, clear
 * in both, so it does not. Disable-on-error leaves the HBUS enable
 * resting on febi-parity-policy only when bit 18 is set and the error
 * clears the enable, so only then does the next transfer record it.
 */
static void
test_control_bits_carry_provenance(test_context_t *context)
{
	static const bool disable_on_error[] = { true, false };
	fe_cycle_result_t result;
	febi_stop_t stop;
	febi_rig_params_t params;
	febi_rig_t rig;
	cm2_error_t error;

	febi_rig_default_params(&params, context->fastpaths);
	if (!TEST_REQUIRE_STATUS(context, febi_rig_init(&rig, &params,
	    &error), CM2_OK, &error))
		return;
	if (!TEST_REQUIRE(context, febi_rig_cycle(&rig, 100, CSR + 1, 1, true,
	    (CSR_HBUS_ENABLE | CSR_CHECK_PARITY) >> 16, NULL, &result,
	    &stop), "the D8 CSR write stopped: %s", stop.error.message))
		goto out;
	febi_rig_clear_record(&rig);
	if (cycle(context, &rig, 1000, UCSR0, false, 0, NULL, &result))
		TEST_CHECK(context, !febi_rig_recorded(&rig,
		    CM2_INFERENCE_FEBI_LOCAL_RESET), "an accepted read uses "
		    "no reset control");
	if (cycle(context, &rig, 2000, NOOP, false, 0, NULL, &result))
		TEST_CHECK(context, febi_rig_recorded(&rig,
		    CM2_INFERENCE_FEBI_LOCAL_RESET), "an expiry uses the "
		    "limit code");
	febi_rig_clear_record(&rig);
	if (cycle(context, &rig, 30000, UCSR0, true, 0, NULL, &result))
		TEST_CHECK(context, !febi_rig_recorded(&rig,
		    CM2_INFERENCE_FEBI_LOCAL_RESET), "a write under "
		    "force-parity clear in both states records nothing");
out:
	febi_rig_fini(&rig);

	for (size_t i = 0; i < CM2_NITEMS(disable_on_error); i++) {
		uint32_t csr = CSR_HBUS_ENABLE |
		    (disable_on_error[i] ? CSR_DISABLE_ON_ERROR : 0);

		if (!setup(context, &rig, NULL, csr))
			return;
		if (cycle(context, &rig, 1000, NOOP, false, 0, NULL, &result))
			TEST_CHECK(context, ((inspect_csr(&rig) &
			    CSR_HBUS_ENABLE) == 0) == disable_on_error[i],
			    "bit 18 %d: the enable follows it",
			    disable_on_error[i]);
		febi_rig_clear_record(&rig);
		if (cycle(context, &rig, 20000, UCSR0, false, 0, NULL,
		    &result))
			TEST_CHECK(context, febi_rig_recorded(&rig,
			    CM2_INFERENCE_FEBI_PARITY_POLICY) ==
			    disable_on_error[i], "bit 18 %d: the next "
			    "transfer records febi-parity-policy only after "
			    "the enable was cleared", disable_on_error[i]);
		febi_rig_fini(&rig);
	}
}

/*
 * design-febi.md 6.1: the first expiry cancels target preparation, so an
 * outcome the target would have, a sequencer stop or a dropped push
 * included, cannot affect a transfer whose cut is already expired. A
 * master deadline on the stamp's own tick (T0 is a whole tick) ends each
 * in TIMEOUT at D with nothing sampled, prepared, committed or recorded of
 * the target; one tick later the same transfer stops, or completes dropped,
 * at T0. A deadline tied with H's tick lies past T0 and changes nothing.
 */
static void
test_expiry_cancels_stops_and_drops(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint32_t	offset;
		bool		in_reset;
		bool		stop_writes;
		bool		full;
	} transfers[] = {
		{ "a push in reset", UCFIFO, true, false, false },
		{ "a register write that stops", UCCSA, false, true, false },
		{ "a push into a full FIFO", UCFIFO, false, false, true },
	};
	static const uint64_t deadlines[] = { T0, T0 + 1, T0 + 12800 };

	for (size_t i = 0; i < CM2_NITEMS(transfers); i++) {
		for (size_t d = 0; d < CM2_NITEMS(deadlines); d++) {
			bool expired = deadlines[d] == T0;
			febi_rig_params_t params;
			fe_cycle_result_t result;
			febi_stop_t stop;
			febi_rig_t rig;
			bool done;

			febi_rig_default_params(&params, context->fastpaths);
			params.input_capacity = 4;
			params.in_reset = transfers[i].in_reset;
			params.stop_register_writes = transfers[i].stop_writes;
			if (!setup(context, &rig, &params, CSR_HBUS_ENABLE))
				return;
			if (transfers[i].full)
				febi_rig_fill_input(&rig, 4);
			febi_rig_clear_record(&rig);
			done = febi_rig_cycle(&rig, T0, transfers[i].offset, 4,
			    true, 0x1234u, &deadlines[d], &result, &stop);
			if (expired) {
				TEST_CHECK(context, done &&
				    result.status == FE_TIMEOUT &&
				    result.completion_ns == T0, "%s, D at T0: "
				    "TIMEOUT at D, got %s", transfers[i].what,
				    done ? "a reply" : stop.error.message);
				TEST_CHECK(context, !rig.stop_recorded &&
				    rig.samples == 0 && rig.pushes == 0 &&
				    rig.register_writes == 0 &&
				    !febi_rig_recorded(&rig,
				    CM2_INFERENCE_FEBI_IFIFO_FULL) &&
				    (inspect_csr(&rig) & CSR_TIMEOUT) != 0,
				    "%s, D at T0: nothing of the target",
				    transfers[i].what);
			} else if (transfers[i].full) {
				TEST_CHECK(context, done &&
				    result.status == FE_OK &&
				    result.completion_ns == T0 &&
				    febi_rig_recorded(&rig,
				    CM2_INFERENCE_FEBI_IFIFO_FULL),
				    "%s, D %llu: dropped at T0",
				    transfers[i].what,
				    (unsigned long long)deadlines[d]);
			} else {
				TEST_CHECK(context, !done && !stop.raised &&
				    rig.stop_recorded, "%s, D %llu: the "
				    "sequencer's stop", transfers[i].what,
				    (unsigned long long)deadlines[d]);
			}
			febi_rig_fini(&rig);
		}
	}
}

/*
 * Only an outcome an operation can have becomes a decision (seq_port.h):
 * a value that is no outcome at all, and a STOP on a pop, fail the run
 * with the sequencer's internal failure before anything launches, and
 * before what the preparation rests on (seq-uccsd-word-order here,
 * standing for any entry) is recorded, so dirty, the select and the
 * last data keep their values.
 */
static void
test_unknown_outcomes_fail_before_launch(test_context_t *context)
{
	static const struct {
		const char	*what;
		int		outcome;
		uint32_t	offset;
		bool		write;
	} cases[] = {
		{ "outcome 99 for a register read", 99, UCSR0, false },
		{ "outcome 99 for a push", 99, UCFIFO, true },
		{ "a STOP for a pop", CM2_SEQ_STOP, UCFIFO, false },
		{ "a STOP for a UCSR0 read", CM2_SEQ_STOP, UCSR0, false },
		{ "a STOP for a UCSR0 write", CM2_SEQ_STOP, UCSR0, true },
		{ "a STOP for a UCSR1 read", CM2_SEQ_STOP, UCSR1, false },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		febi_rig_params_t params;
		fe_cycle_result_t result;
		febi_stop_t stop;
		febi_rig_t rig;

		febi_rig_default_params(&params, context->fastpaths);
		params.force_outcome = true;
		params.forced_outcome = cases[i].outcome;
		params.reply_prov = CM2_SEQ_PROV_UCCSD_ORDER;
		if (!setup(context, &rig, &params, CSR_HBUS_ENABLE))
			return;
		if (!cycle(context, &rig, 500, LAST_DATA, true, 0x5a5a5a5au,
		    NULL, &result))
			goto next;
		febi_rig_clear_record(&rig);
		TEST_CHECK(context, !febi_rig_cycle(&rig, 1000,
		    cases[i].offset, 4, cases[i].write, 0x1234u, NULL, &result,
		    &stop) && stop.raised && stop.code == 0x01ffffffu &&
		    stop.error.status == CM2_ERR_INTERNAL, "%s: the "
		    "sequencer's internal failure", cases[i].what);
		TEST_CHECK(context, !febi_rig_recorded(&rig,
		    CM2_INFERENCE_SEQ_UCCSD_WORD_ORDER) &&
		    (inspect_csr(&rig) & CSR_HBUS_DIRTY) == 0 &&
		    HSTAT_SELECT(inspect_hstat(&rig)) == 0, "%s: nothing "
		    "launched or recorded", cases[i].what);
		TEST_CHECK(context, febi_rig_cycle(&rig, 1100, LAST_DATA, 4,
		    false, 0, NULL, &result, &stop) &&
		    result.data == 0x5a5a5a5au, "%s: the last data kept",
		    cases[i].what);
next:
		febi_rig_fini(&rig);
	}
}

/*
 * A write the sequencer applies and whose halt sample then stops the
 * machine is finished before the stop is reported: the UCSR0 reset
 * empties the input FIFO, and the access's sampling boundary latches
 * input empty, though the run ends as a machine stop.
 */
static void
test_post_commit_stop_samples(test_context_t *context)
{
	febi_rig_params_t params;
	fe_cycle_result_t result;
	febi_stop_t stop;
	febi_rig_t rig;

	febi_rig_default_params(&params, context->fastpaths);
	params.halt_stop = true;
	if (!setup(context, &rig, &params, CSR_HBUS_ENABLE))
		return;
	febi_rig_fill_input(&rig, 3);
	if (!cycle(context, &rig, 500, CSR, true, CSR_HBUS_ENABLE |
	    CSR_INPUT_EMPTY, NULL, &result))
		goto out;
	TEST_CHECK(context, (inspect_csr(&rig) & CSR_INPUT_EMPTY) == 0,
	    "input empty clear while the FIFO holds words");
	TEST_CHECK(context, !febi_rig_cycle(&rig, 1000, UCSR0, 4, true,
	    FEBI_RIG_UCSR0_RESET, NULL, &result, &stop) &&
	    !stop.raised, "the sequencer's stop after the write, got %s",
	    stop.error.message);
	TEST_CHECK(context, rig.register_writes == 1 && rig.input_count == 0,
	    "the write applied");
	TEST_CHECK(context, (inspect_csr(&rig) & CSR_INPUT_EMPTY) != 0,
	    "the commit's sampling latched input empty");
out:
	febi_rig_fini(&rig);
}

/*
 * Make *strict a strict twin of *lenient: a fresh strict rig given the
 * lenient unit's saved form, for a state a strict unit stops before
 * reaching itself.
 */
static bool
strict_twin(test_context_t *context, febi_rig_t *lenient, febi_rig_t *strict)
{
	febi_rig_params_t params = lenient->params;
	uint8_t saved[FEBI_RIG_SAVED_BYTES];
	cm2_error_t error;
	size_t length;

	length = febi_save(lenient->febi, saved, sizeof(saved));
	params.strict = true;
	if (!TEST_REQUIRE_STATUS(context, febi_rig_init(strict, &params,
	    &error), CM2_OK, &error))
		return (false);
	if (!TEST_REQUIRE_STATUS(context, febi_restore(strict->febi, saved,
	    length, lenient->now_ns, &error), CM2_OK, &error)) {
		febi_rig_fini(strict);
		return (false);
	}
	return (true);
}

/*
 * An expiry records what it rests on before it acts: in strict mode a
 * master deadline sharing the stamp's tick (T at 1,999,970 ns and D at
 * 2,000,000, both in tick 56,000) stops on febi-deadline-abort before
 * the FIFO read launches, so HBUS dirty stays clear, and before the
 * machine runs on to D.
 */
static void
test_strict_expiry_stops_before_launch(test_context_t *context)
{
	const uint64_t stamp = 1999970, deadline = 2000000;
	febi_rig_params_t params;
	fe_cycle_result_t result;
	febi_rig_t strict;
	febi_stop_t stop;

	febi_rig_default_params(&params, context->fastpaths);
	params.strict = true;
	if (!setup(context, &strict, &params, CSR_HBUS_ENABLE))
		return;
	TEST_CHECK(context, !febi_rig_cycle(&strict, stamp, UCFIFO, 4, false,
	    0, &deadline, &result, &stop) &&
	    stop.inference == CM2_INFERENCE_FEBI_DEADLINE_ABORT,
	    "a strict stop on febi-deadline-abort, got %s",
	    stop.error.message);
	TEST_CHECK(context, (inspect_csr(&strict) & CSR_HBUS_DIRTY) == 0,
	    "the read did not launch");
	TEST_CHECK(context, strict.now_ns == stamp, "the machine stayed at "
	    "the stamp: %llu", (unsigned long long)strict.now_ns);
	febi_rig_fini(&strict);
}

/*
 * The samples a sequencer operation rests on are taken under the route,
 * so what the HBUS enable and R0 rest on is recorded first: in strict
 * mode, an R0 left resting on nexus-access-control (by a write that
 * breaks a claim, design-febi.md 8.2) stops a UCSR0 read before the
 * sequencer takes any sample. A strict unit would stop at that R0 write,
 * so a lenient unit makes the state and its strict twin reads.
 */
static void
test_route_recorded_before_samples(test_context_t *context)
{
	fe_cycle_result_t result;
	febi_rig_t lenient, strict;
	febi_stop_t stop;

	if (!setup(context, &lenient, NULL, CSR_HBUS_ENABLE))
		return;
	if (!cycle(context, &lenient, 1000, NEXUS_R0, true, R0_BREAK_CLAIM,
	    NULL, &result))
		goto out;
	if (!strict_twin(context, &lenient, &strict))
		goto out;
	TEST_CHECK(context, !febi_rig_cycle(&strict, 20000, UCSR0, 4, false,
	    0, NULL, &result, &stop) &&
	    stop.inference == CM2_INFERENCE_NEXUS_ACCESS_CONTROL,
	    "a strict stop on R0's nexus-access-control, got %s",
	    stop.error.message);
	TEST_CHECK(context, strict.samples == 0, "no sample before the stop: "
	    "%llu", (unsigned long long)strict.samples);
	febi_rig_fini(&strict);
out:
	febi_rig_fini(&lenient);
}

/*
 * A sequencer whose next change lies before the cut a waiting transfer
 * just prepared at names a slot that has already run: an internal error,
 * refused at once, before a second preparation.
 */
static void
test_next_change_behind_the_cut_fails(test_context_t *context)
{
	febi_rig_params_t params;
	fe_cycle_result_t result;
	febi_stop_t stop;
	febi_rig_t rig;

	febi_rig_default_params(&params, context->fastpaths);
	params.next_change_behind = true;
	if (!setup(context, &rig, &params, CSR_HBUS_ENABLE))
		return;
	TEST_CHECK(context, !febi_rig_cycle(&rig, T0, UCFIFO, 4, false, 0,
	    NULL, &result, &stop) && stop.error.status == CM2_ERR_INTERNAL,
	    "an internal failure, got %s", stop.error.message);
	TEST_CHECK(context, rig.samples == 1, "one preparation, not %llu",
	    (unsigned long long)rig.samples);
	febi_rig_fini(&rig);
}

/*
 * The lenient twin of test_strict_expiry_stops_before_launch: an expiry
 * at the first cut still launches the transaction, under the HBUS enable,
 * so it records what the enable decision rests on. On a fresh unit the
 * enable is construction's, clear but set in the set-up word, so the
 * decision records febi-local-reset; a FIFO read whose master deadline
 * shares its stamp's tick records that entry beside febi-deadline-abort
 * and launches under the clear enable: HSTAT's disabled indication sets.
 */
static void
test_first_cut_expiry_records_the_enable(test_context_t *context)
{
	const uint64_t stamp = 1999970, deadline = 2000000;
	febi_rig_params_t params;
	fe_cycle_result_t result;
	febi_rig_t rig;
	cm2_error_t error;

	febi_rig_default_params(&params, context->fastpaths);
	if (!TEST_REQUIRE_STATUS(context, febi_rig_init(&rig, &params,
	    &error), CM2_OK, &error))
		return;
	if (cycle(context, &rig, stamp, UCFIFO, false, 0, &deadline, &result))
		expect_reply(context, "the read", &result, FE_TIMEOUT, 0,
		    deadline);
	TEST_CHECK(context, febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_LOCAL_RESET) && febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_DEADLINE_ABORT), "the enable's entry and the "
	    "expiry's recorded");
	TEST_CHECK(context, (inspect_hstat(&rig) & HSTAT_DISABLED_ERROR) != 0,
	    "the read launched under the clear enable");
	febi_rig_fini(&rig);
}

/*
 * A waiting transfer compares the next slot's start with the first ticks
 * of its expiries before it forms a candidate stamp (design-timing.md
 * 6.6): a slot that begins at or past them cannot complete the transfer
 * in time, so the read expires at H. The slot here begins at tick 2^62,
 * whose nanosecond lies past 2^64 - 1: a candidate formed from it would
 * not convert.
 */
static void
test_next_change_past_the_limits_expires(test_context_t *context)
{
	fe_cycle_result_t result;
	febi_rig_t rig;

	if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE))
		return;
	febi_rig_produce_at(&rig, UINT64_C(1) << 62, 0x1234u, true);
	if (cycle(context, &rig, T0, UCFIFO, false, 0, NULL, &result))
		expect_reply(context, "the read", &result, FE_OK, 0xffffffffu,
		    T0 + 12800);
	TEST_CHECK(context, rig.pops == 0, "nothing popped");
	febi_rig_fini(&rig);
}

/*
 * Only a register write takes a halt sample after its commit, so a push
 * whose commit reports a stop is the sequencer's bug: the synchronous
 * write and the posted one both end in the sequencer's internal failure
 * (code 0x01ffffff), and the post is not accepted.
 */
static void
test_push_commits_cannot_stop(test_context_t *context)
{
	febi_rig_params_t params;
	fe_cycle_result_t result;
	fe_cycle_t posted;
	febi_stop_t stop;
	febi_rig_t rig;
	bool accepted = true;

	febi_rig_default_params(&params, context->fastpaths);
	params.push_claims_stop = true;
	if (!setup(context, &rig, &params, CSR_HBUS_ENABLE))
		return;
	TEST_CHECK(context, !febi_rig_cycle(&rig, 1000, UCFIFO, 4, true,
	    0x1234u, NULL, &result, &stop) && stop.raised &&
	    stop.code == 0x01ffffffu &&
	    stop.error.status == CM2_ERR_INTERNAL, "a synchronous push: the "
	    "sequencer's internal failure, got %s", stop.error.message);
	febi_rig_fini(&rig);

	if (!setup(context, &rig, &params, CSR_HBUS_ENABLE))
		return;
	bzero(&posted, sizeof(posted));
	posted.stamp_ns = 1000;
	posted.offset = UCFIFO;
	posted.width = 4;
	posted.write = true;
	posted.data = 0x1234u;
	TEST_CHECK(context, !febi_post(rig.febi, &posted, &accepted, &stop) &&
	    !accepted && stop.raised && stop.code == 0x01ffffffu &&
	    stop.error.status == CM2_ERR_INTERNAL, "a posted push: the "
	    "sequencer's internal failure, not accepted, got %s",
	    stop.error.message);
	febi_rig_fini(&rig);
}

/*
 * A posted write is applied at its stamp without planning an HBUS
 * expiry, which is exact only while every waiting limit lasts at least a
 * tick (design-febi.md 6.1), so a unit is not created under a clock
 * whose tick outlasts the shortest limit: at 10 kHz a tick is 25,000 ns,
 * against cost model 1's 12,800 ns for code 0. The 19,532 Hz clock's
 * tick, 12,799.5 ns, rounds up to 12,800 ns and is accepted.
 */
static void
test_create_refuses_a_tick_past_the_limits(test_context_t *context)
{
	static const struct {
		uint32_t	clock_hz;
		cm2_status_t	status;
	} clocks[] = {
		{ 10000, CM2_ERR_INVALID },
		{ 19531, CM2_ERR_INVALID },
		{ 19532, CM2_OK },
		{ FEBI_RIG_CLOCK_HZ, CM2_OK },
	};
	febi_params_t params;
	cm2_error_t error;
	febi_rig_t rig;
	febi_t *febi;

	if (!setup(context, &rig, NULL, CSR_HBUS_ENABLE))
		return;
	bzero(&params, sizeof(params));
	params.seq_ops = &febi_rig_seq_ops;
	params.seq = &rig;
	params.machine_ops = &febi_rig_machine_ops;
	params.machine = &rig;
	params.profile = cm2_timing_profile_lookup(1);
	params.fastpaths = context->fastpaths;
	params.sequencers = 1;
	for (size_t i = 0; i < CM2_NITEMS(clocks); i++) {
		params.clock_hz = clocks[i].clock_hz;
		febi = NULL;
		cm2_error_clear(&error);
		TEST_CHECK_STATUS(context, febi_create(&params, &febi, &error),
		    clocks[i].status, &error);
		febi_free(febi);
	}
	febi_rig_fini(&rig);
}

/*
 * A reply's host provenance reaches the inference record: a UCSR0 read
 * whose reply carries IO_READY, as every UCSR0 read's does, records
 * io-ready-always, and one without it does not.
 */
static void
test_ucsr0_read_records_ready(test_context_t *context)
{
	static const uint32_t provs[] = { CM2_SEQ_PROV_IO_READY, 0 };
	febi_rig_params_t params;
	fe_cycle_result_t result;
	febi_rig_t rig;

	for (size_t i = 0; i < CM2_NITEMS(provs); i++) {
		febi_rig_default_params(&params, context->fastpaths);
		params.reply_prov = provs[i];
		if (!setup(context, &rig, &params, CSR_HBUS_ENABLE))
			return;
		febi_rig_clear_record(&rig);
		if (cycle(context, &rig, 1000, UCSR0, false, 0, NULL, &result))
			TEST_CHECK(context, febi_rig_recorded(&rig,
			    CM2_INFERENCE_IO_READY_ALWAYS) == (provs[i] != 0),
			    "provenance 0x%x: io-ready-always %s", provs[i],
			    provs[i] != 0 ? "not recorded" : "recorded");
		febi_rig_fini(&rig);
	}
}

static const test_case_t cases[] = {
	TEST_CASE(test_first_cut_expiry_records_the_enable),
	TEST_CASE(test_next_change_past_the_limits_expires),
	TEST_CASE(test_push_commits_cannot_stop),
	TEST_CASE(test_create_refuses_a_tick_past_the_limits),
	TEST_CASE(test_strict_expiry_stops_before_launch),
	TEST_CASE(test_ucsr0_read_records_ready),
	TEST_CASE(test_route_recorded_before_samples),
	TEST_CASE(test_next_change_behind_the_cut_fails),
	TEST_CASE(test_wait_matches_fresh_read),
	TEST_CASE(test_wait_steps_one_slot_per_advance),
	TEST_CASE(test_halted_wait_goes_to_expiry),
	TEST_CASE(test_acceptance_at_the_hbus_limit),
	TEST_CASE(test_master_deadline_against_hbus_expiry),
	TEST_CASE(test_cancel_at_h_reply_at_d),
	TEST_CASE(test_full_input_write_is_dropped),
	TEST_CASE(test_impossible_outcomes_fail),
	TEST_CASE(test_expired_transfers_leave_no_target_effect),
	TEST_CASE(test_unrelated_work_before_the_deadline_stays),
	TEST_CASE(test_deadline_within_the_stamps_tick),
	TEST_CASE(test_iack_at_a_slot_start),
	TEST_CASE(test_slots_sample_without_access),
	TEST_CASE(test_eeprom_event_ordering),
	TEST_CASE(test_parity_on_writes),
	TEST_CASE(test_parity_on_pops),
	TEST_CASE(test_strict_mode_stops_before_the_target),
	TEST_CASE(test_cm_exception_disables_the_hbus),
	TEST_CASE(test_metadata_provenance_at_reads),
	TEST_CASE(test_sequencer_stops),
	TEST_CASE(test_parity_before_a_sequencer_stop),
	TEST_CASE(test_register_read_parity),
	TEST_CASE(test_hbus_dirty_left_alone),
	TEST_CASE(test_control_bits_carry_provenance),
	TEST_CASE(test_expiry_cancels_stops_and_drops),
	TEST_CASE(test_unknown_outcomes_fail_before_launch),
	TEST_CASE(test_post_commit_stop_samples),
};

int
main(void)
{
	return (test_main("febi_cycles", cases, CM2_NITEMS(cases)));
}

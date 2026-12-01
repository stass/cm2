/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The FEBI's control decisions and what they record (design-febi.md 5.2,
 * 6.1, 10.1, 11.1), against the rig's minimal sequencer.
 *
 * No source gives the CSR's state after power-up or a bus reset. The
 * evidence leaves two candidate states for the controls: zero, the
 * model's febi-local-reset reading, and the set-up word 0x001a00b2 the
 * SunOS driver writes after every reset (ARC611 sys/cmreg.h CM_CSR_INIT:
 * time-limit code 2, interrupt level 3, master enable, check parity,
 * asynchronous HBUS and HBUS enable). A decision made under the controls
 * construction or a bus reset leaves rests on febi-local-reset only when
 * the two states give it different results. The cases below pin, as literals,
 * which decisions differ and which do not:
 *
 *   differ:  an HBUS access (bit 20), a CSR read of bits 7:0 or 23:16, an
 *            expiry's waiting limit (bits 3:0 and 19), and a request whose
 *            enable is written while the level and master enable are
 *            construction's and its latch is set;
 *   equal:   the request with no enable written, bus error on timeout
 *            (bit 16), disable-on-error (bit 18), the EEPROM write enable
 *            (bit 22), and a CSR read of bits 15:8 or of the latches.
 *
 * Construction and a VME bus reset leave the same marks: every control,
 * the vector and the retained HBUS state carry febi-local-reset, and
 * neither records it itself. Both states clear the latches, so they carry
 * nothing. Every case of the reset's state therefore runs twice
 * (run_after_each_reset()): after construction, and after a bus reset
 * that follows a CSR write of the set-up word. A soft reset records the
 * entry at once, and what it sets carries nothing. Disable-on-error is
 * the event's only when bit 18 is set, and the waiting limit and bus error
 * on timeout are one decision, made when a transfer expires; how long a
 * wait lasts before an acceptance rests on neither state.
 *
 * febi-csr-write-one-clear is recorded exactly when the two readings of a
 * CSR write (write one to clear, or latch the written value) leave
 * different latches once the write, its soft reset and the access's
 * sampling have run: when the write pulses no soft reset and a selected
 * latch that is set, or written one, has no live condition that sets it
 * again.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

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
#define UCSR0		0x1800u
#define UCSR1		0x1c00u
#define NOOP		0x2c00u
#define UCFIFO		0x4000u
#define EEPROM		0x8000u

/* The driver's set-up word (ARC611 sys/cmreg.h lines 95-96). */
#define SETUP_WORD		0x001a00b2u

#define CSR_ENABLE_INPUT_READY	0x00000200u
#define CSR_LEVEL_3		0x00000030u
#define CSR_MASTER_ENABLE	0x00000080u
#define CSR_HBUS_ENABLE		0x00100000u
#define CSR_SOFT_RESET		0x00800000u
#define CSR_INPUT_EMPTY		0x01000000u
#define CSR_INPUT_READY		0x02000000u
#define CSR_ACCESS_ERROR	0x10000000u

/* R0's access field: R1 selected, claimed by host 0. */
#define R0_SELECT_R1		0x04000000u
#define R0_BREAK_CLAIM		0x40000000u

/*
 * The state a case of the reset's two states starts from: the one
 * construction leaves, or the one a VME bus reset leaves after a CSR
 * write of the set-up word. Both are ready by RESET_READY_NS, and every
 * case's accesses come later.
 */
typedef enum reset_state {
	AFTER_CONSTRUCTION,
	AFTER_BUS_RESET
} reset_state_t;

#define RESET_STATES		2
#define RESET_READY_NS		50u

typedef void	reset_case_t(test_context_t *context, reset_state_t state);

static bool
make_rig(test_context_t *context, febi_rig_t *rig, bool strict)
{
	febi_rig_params_t params;
	cm2_error_t error;

	febi_rig_default_params(&params, context->fastpaths);
	params.strict = strict;
	return (TEST_REQUIRE_STATUS(context, febi_rig_init(rig, &params,
	    &error), CM2_OK, &error));
}

/* One cycle that must complete; returns its data. */
static uint32_t
access_ok(test_context_t *context, febi_rig_t *rig, uint64_t stamp,
    uint32_t offset, uint8_t width, bool write, uint32_t data)
{
	fe_cycle_result_t result;
	febi_stop_t stop;

	if (!febi_rig_cycle(rig, stamp, offset, width, write, data, NULL,
	    &result, &stop)) {
		TEST_CHECK(context, false, "0x%04x D%u %s at %llu stopped: %s",
		    offset, 8u * width, write ? "write" : "read",
		    (unsigned long long)stamp, stop.error.message);
		return (0);
	}
	return (result.data);
}

/*
 * A rig in the reset's state. The bus reset's path takes the set-up word
 * at 10 ns and the reset at 20 ns; neither records anything nor stops,
 * in strict mode too (design-febi.md 5.2, 10.1).
 */
static bool
make_reset_rig(test_context_t *context, febi_rig_t *rig, bool strict,
    reset_state_t state)
{
	febi_stop_t stop;

	if (!make_rig(context, rig, strict))
		return (false);
	if (state == AFTER_CONSTRUCTION)
		return (true);

	(void)access_ok(context, rig, 10, CSR, 4, true, SETUP_WORD);
	if (!TEST_REQUIRE(context, febi_bus_reset(rig->febi, 20, &stop),
	    "the bus reset stopped: %s", stop.error.message)) {
		febi_rig_fini(rig);
		return (false);
	}
	TEST_CHECK(context, cm2_inference_record_empty(&rig->record),
	    "the set-up word and the bus reset record nothing");
	return (true);
}

/*
 * Run a case of the reset's state from each of its two states, each
 * under a case name that says which, so a failure names its state.
 */
static void
run_after_each_reset(test_context_t *context, reset_case_t *run_case)
{
	static const char *const state_names[RESET_STATES] = {
		[AFTER_CONSTRUCTION] = "after construction",
		[AFTER_BUS_RESET] = "after a bus reset",
	};
	test_context_t labelled;
	char name[128];

	for (int state = 0; state < RESET_STATES; state++) {
		labelled = *context;
		(void)snprintf(name, sizeof(name), "%s %s", context->case_name,
		    state_names[state]);
		labelled.case_name = name;
		run_case(&labelled, (reset_state_t)state);
		context->failures = labelled.failures;
	}
}

static bool
records_local_reset(const febi_rig_t *rig)
{
	return (febi_rig_recorded(rig, CM2_INFERENCE_FEBI_LOCAL_RESET));
}

/*
 * A strict unit in the reset's state collects the levels of the initial
 * reply and takes a CSR write of the set-up word without a record or a
 * stop; then an R0 write, an R0 read and a sequencer read under the
 * route they form complete, since construction leaves R0 resting on
 * nothing (nexus-power-up: both readings give R0 zero).
 */
static void
strict_unit_takes_the_setup_word(test_context_t *context,
    reset_state_t state)
{
	febi_registers_t registers;
	febi_stop_t stop;
	febi_rig_t rig;
	uint8_t levels = 0xff;

	if (!make_reset_rig(context, &rig, true, state))
		return;
	TEST_CHECK(context, febi_collect_irq(rig.febi, RESET_READY_NS,
	    &levels, &stop) && levels == 0, "the initial levels: %s",
	    stop.error.message);
	(void)access_ok(context, &rig, 100, CSR, 4, true, SETUP_WORD);
	febi_inspect(rig.febi, &registers);
	TEST_CHECK(context, (registers.csr & 0x00ffffffu) == 0x003a00b2u,
	    "the controls hold the set-up word, with live not-busy: 0x%08x",
	    registers.csr);
	(void)access_ok(context, &rig, 300, NEXUS_R0, 4, true, R0_SELECT_R1);
	TEST_CHECK(context, (access_ok(context, &rig, 400, NEXUS_R0, 4, false,
	    0) & 0x1fffffffu) == R0_SELECT_R1, "R0 reads back");
	(void)access_ok(context, &rig, 500, UCSR1, 4, false, 0);
	TEST_CHECK(context, cm2_inference_record_empty(&rig.record),
	    "nothing recorded");
	febi_rig_fini(&rig);
}

static void
test_strict_unit_takes_the_setup_word(test_context_t *context)
{
	run_after_each_reset(context, strict_unit_takes_the_setup_word);
}

/*
 * Under the controls of the reset's state, each decision the two states
 * answer alike records nothing of febi-local-reset: the request with no
 * enable written, a read-only write's reply (bus error on timeout) and
 * the disable-on-error its access error applies, an EEPROM write (its
 * write enable), and CSR reads of bits 15:8 and of the latches.
 */
static void
equal_states_record_nothing(test_context_t *context, reset_state_t state)
{
	febi_stop_t stop;
	febi_rig_t rig;
	uint8_t levels;

	if (!make_reset_rig(context, &rig, false, state))
		return;
	TEST_CHECK(context, febi_collect_irq(rig.febi, RESET_READY_NS,
	    &levels, &stop) && levels == 0 && !records_local_reset(&rig),
	    "the request with no enable written");
	(void)access_ok(context, &rig, 100, HSTAT, 4, true, 0);
	TEST_CHECK(context, !records_local_reset(&rig), "a read-only write");
	(void)access_ok(context, &rig, 200, EEPROM + 3, 1, true, 0x5au);
	TEST_CHECK(context, !records_local_reset(&rig), "an EEPROM write");
	(void)access_ok(context, &rig, 300, CSR + 2, 1, false, 0);
	TEST_CHECK(context, !records_local_reset(&rig), "a CSR read of "
	    "bits 15:8");
	(void)access_ok(context, &rig, 400, CSR, 1, false, 0);
	TEST_CHECK(context, !records_local_reset(&rig), "a CSR read of the "
	    "latches");
	febi_rig_fini(&rig);
}

static void
test_equal_states_record_nothing(test_context_t *context)
{
	run_after_each_reset(context, equal_states_record_nothing);
}

/*
 * Each decision the two states answer differently records
 * febi-local-reset: an HBUS access before any CSR write, a CSR read of
 * bits 7:0 or 23:16, and a request whose enable a D8 write to bits 15:8
 * set while bits 7:0 hold the reset's level and master enable and the
 * enabled latch, input ready, is set. In strict mode the HBUS access
 * stops on the entry before its action, with no sample taken. (A strict
 * narrow CSR read stops too, but on febi-vme-lanes, which every narrow
 * local access records and which comes first in the registry.)
 */
static void
differing_states_record(test_context_t *context, reset_state_t state)
{
	static const struct {
		const char	*what;
		uint32_t	offset;
		uint8_t		width;
		bool		strict;		/* also tried strict */
	} decisions[] = {
		{ "a UCSR0 read", UCSR0, 4, true },
		{ "a CSR read of bits 7:0", CSR + 3, 1, false },
		{ "a CSR read of bits 23:16", CSR + 1, 1, false },
	};
	fe_cycle_result_t result;
	febi_state_t before, after;
	febi_stop_t stop;
	febi_rig_t rig;
	uint64_t samples_before;
	uint8_t levels;

	for (size_t i = 0; i < CM2_NITEMS(decisions); i++) {
		if (!make_reset_rig(context, &rig, false, state))
			return;
		(void)access_ok(context, &rig, 100, decisions[i].offset,
		    decisions[i].width, false, 0);
		TEST_CHECK(context, records_local_reset(&rig), "%s records "
		    "febi-local-reset", decisions[i].what);
		febi_rig_fini(&rig);

		if (!decisions[i].strict)
			continue;
		if (!make_reset_rig(context, &rig, true, state))
			return;
		febi_state(rig.febi, &before);
		samples_before = rig.samples;
		TEST_CHECK(context, !febi_rig_cycle(&rig, 100,
		    decisions[i].offset, decisions[i].width, false, 0, NULL,
		    &result, &stop) && stop.raised &&
		    stop.inference == CM2_INFERENCE_FEBI_LOCAL_RESET, "%s, "
		    "strict: a stop on febi-local-reset, got %s",
		    decisions[i].what, stop.error.message);
		febi_state(rig.febi, &after);
		TEST_CHECK(context,
		    febi_rig_state_equal(&rig, &before, &after) &&
		    rig.samples == samples_before, "%s, strict: nothing "
		    "changed or sampled", decisions[i].what);
		febi_rig_fini(&rig);
	}

	if (!make_reset_rig(context, &rig, false, state))
		return;
	(void)access_ok(context, &rig, 100, CSR + 2, 1, true,
	    CSR_ENABLE_INPUT_READY >> 8);
	febi_rig_clear_record(&rig);
	TEST_CHECK(context, febi_collect_irq(rig.febi, 200, &levels,
	    &stop) && levels == 0 && records_local_reset(&rig),
	    "an enabled request under the reset's level records "
	    "febi-local-reset");
	febi_rig_fini(&rig);
}

static void
test_differing_states_record(test_context_t *context)
{
	run_after_each_reset(context, differing_states_record);
}

/*
 * The vector and the last HBUS data the reset's state leaves zero carry
 * febi-local-reset, so a read of either records it, until a write or a
 * transfer replaces what it reads: a vector read records it again until a
 * write of the vector, a last-data read after a register read on the
 * HBUS records only what that transfer's data rests on, and one after a
 * local write of the last data records nothing.
 */
static void
reset_marks_vector_and_last_data(test_context_t *context,
    reset_state_t state)
{
	febi_rig_t rig;

	if (!make_reset_rig(context, &rig, false, state))
		return;
	(void)access_ok(context, &rig, 100, VECTOR, 4, false, 0);
	TEST_CHECK(context, records_local_reset(&rig), "a vector read records "
	    "febi-local-reset");
	febi_rig_clear_record(&rig);
	(void)access_ok(context, &rig, 200, VECTOR, 4, false, 0);
	TEST_CHECK(context, records_local_reset(&rig), "a second vector read "
	    "records it again");
	(void)access_ok(context, &rig, 300, VECTOR, 4, true, 0x5au);
	febi_rig_clear_record(&rig);
	(void)access_ok(context, &rig, 400, VECTOR, 4, false, 0);
	TEST_CHECK(context, !records_local_reset(&rig), "a written vector "
	    "reads without it");

	febi_rig_clear_record(&rig);
	(void)access_ok(context, &rig, 500, LAST_DATA, 4, false, 0);
	TEST_CHECK(context, records_local_reset(&rig), "a last-data read "
	    "records febi-local-reset");
	febi_rig_fini(&rig);

	if (!make_reset_rig(context, &rig, false, state))
		return;
	(void)access_ok(context, &rig, 100, CSR + 1, 1, true,
	    CSR_HBUS_ENABLE >> 16);
	(void)access_ok(context, &rig, 200, UCSR1, 4, false, 0);
	febi_rig_clear_record(&rig);
	(void)access_ok(context, &rig, 300, LAST_DATA, 4, false, 0);
	TEST_CHECK(context, !records_local_reset(&rig) &&
	    febi_rig_recorded(&rig, CM2_INFERENCE_FEBI_HBUS_METADATA),
	    "the last data a transfer replaced reads with its metadata "
	    "alone");
	febi_rig_fini(&rig);

	if (!make_reset_rig(context, &rig, false, state))
		return;
	(void)access_ok(context, &rig, 100, LAST_DATA, 4, true, 0x5au);
	febi_rig_clear_record(&rig);
	(void)access_ok(context, &rig, 200, LAST_DATA, 4, false, 0);
	TEST_CHECK(context, cm2_inference_record_empty(&rig.record),
	    "the last data a local write replaced reads resting on nothing");
	febi_rig_fini(&rig);
}

static void
test_reset_marks_vector_and_last_data(test_context_t *context)
{
	run_after_each_reset(context, reset_marks_vector_and_last_data);
}

/*
 * A VME bus reset leaves what construction leaves, with the same marks,
 * and records nothing itself (design-febi.md 10.1). A strict unit that
 * took the set-up word survives the reset and its reply's levels; its
 * controls are marked again, so its next HBUS access stops on
 * febi-local-reset (the enable is clear, set in the set-up word). On a
 * lenient unit a vector written before the reset reads after it with
 * febi-local-reset, and so does an HBUS access.
 */
static void
test_bus_reset_marks_like_construction(test_context_t *context)
{
	fe_cycle_result_t result;
	febi_stop_t stop;
	febi_rig_t rig;
	uint8_t levels = 0xff;

	if (!make_rig(context, &rig, true))
		return;
	(void)access_ok(context, &rig, 100, CSR, 4, true, SETUP_WORD);
	TEST_CHECK(context, febi_bus_reset(rig.febi, 200, &stop),
	    "strict: the bus reset completes: %s", stop.error.message);
	TEST_CHECK(context, febi_collect_irq(rig.febi, 200, &levels, &stop) &&
	    levels == 0, "strict: the reset's reply levels: %s",
	    stop.error.message);
	TEST_CHECK(context, !febi_rig_cycle(&rig, 300, UCSR1, 4, false, 0,
	    NULL, &result, &stop) && stop.raised &&
	    stop.inference == CM2_INFERENCE_FEBI_LOCAL_RESET, "strict: the "
	    "next HBUS access stops on febi-local-reset, got %s",
	    stop.error.message);
	febi_rig_fini(&rig);

	if (!make_rig(context, &rig, false))
		return;
	(void)access_ok(context, &rig, 100, CSR, 4, true, SETUP_WORD);
	(void)access_ok(context, &rig, 150, VECTOR, 4, true, 0x5au);
	(void)access_ok(context, &rig, 160, VECTOR, 4, false, 0);
	TEST_CHECK(context, cm2_inference_record_empty(&rig.record),
	    "the set-up word and a written vector record nothing");
	TEST_CHECK(context, febi_bus_reset(rig.febi, 200, &stop) &&
	    cm2_inference_record_empty(&rig.record), "the bus reset records "
	    "nothing");
	(void)access_ok(context, &rig, 300, VECTOR, 4, false, 0);
	TEST_CHECK(context, records_local_reset(&rig), "the vector the reset "
	    "set rests on febi-local-reset");
	febi_rig_clear_record(&rig);
	(void)access_ok(context, &rig, 400, UCSR1, 4, false, 0);
	TEST_CHECK(context, records_local_reset(&rig), "an HBUS access "
	    "after the reset records febi-local-reset");
	febi_rig_fini(&rig);
}

/*
 * A soft reset records febi-local-reset at once, in strict mode stopping
 * before it changes anything, and what it sets carries nothing. Every
 * latch is the same under both readings of febi-csr-write-one-clear
 * after a soft reset, so a soft-reset write over a set latch that no
 * live condition holds (the access error a read-only write latched)
 * records febi-local-reset alone (design-febi.md 5.2).
 */
static void
soft_reset_records_at_once(test_context_t *context, reset_state_t state)
{
	febi_state_t before, after;
	fe_cycle_result_t result;
	febi_stop_t stop;
	febi_rig_t rig;

	if (!make_reset_rig(context, &rig, false, state))
		return;
	(void)access_ok(context, &rig, 100, HSTAT, 4, true, 0);
	febi_rig_clear_record(&rig);
	(void)access_ok(context, &rig, 200, CSR, 4, true, CSR_SOFT_RESET |
	    CSR_HBUS_ENABLE);
	TEST_CHECK(context, records_local_reset(&rig) &&
	    !febi_rig_recorded(&rig, CM2_INFERENCE_FEBI_CSR_WRITE_ONE_CLEAR),
	    "the soft reset over a latch no condition holds records "
	    "febi-local-reset alone");
	febi_rig_clear_record(&rig);
	(void)access_ok(context, &rig, 300, LAST_DATA, 4, false, 0);
	TEST_CHECK(context, !records_local_reset(&rig), "what the soft "
	    "reset set carries nothing");
	febi_rig_fini(&rig);

	if (!make_reset_rig(context, &rig, true, state))
		return;
	(void)access_ok(context, &rig, 100, CSR, 4, true, SETUP_WORD);
	febi_state(rig.febi, &before);
	TEST_CHECK(context, !febi_rig_cycle(&rig, 200, CSR, 4, true,
	    SETUP_WORD | CSR_SOFT_RESET, NULL, &result, &stop) &&
	    stop.raised && stop.inference == CM2_INFERENCE_FEBI_LOCAL_RESET,
	    "strict: the soft reset stops on febi-local-reset, got %s",
	    stop.error.message);
	febi_state(rig.febi, &after);
	TEST_CHECK(context, febi_rig_state_equal(&rig, &before, &after),
	    "strict: the refused soft reset changed nothing");
	febi_rig_fini(&rig);
}

static void
test_soft_reset_records_at_once(test_context_t *context)
{
	run_after_each_reset(context, soft_reset_records_at_once);
}

/*
 * Disable-on-error is the event's only when bit 18 is set: a strict unit
 * that took the set-up word (bit 18 clear) keeps an HBUS enable resting
 * on nothing when a CM exception rises, so a later UCSR1 read completes
 * and the credit stays the input FIFO's capacity. The set-up word's
 * level 3 and master enable with no condition enabled test no latch, so
 * the request rests on nothing either, and the reply's levels collect
 * without a stop.
 */
static void
test_strict_unit_survives_an_exception(test_context_t *context)
{
	febi_stop_t stop;
	febi_rig_t rig;
	uint8_t levels = 0xff;

	if (!make_rig(context, &rig, true))
		return;
	(void)access_ok(context, &rig, 100, CSR, 4, true, SETUP_WORD);
	febi_rig_exception_at(&rig, febi_rig_first_tick(1000), true);
	(void)access_ok(context, &rig, 2000, UCSR1, 4, false, 0);
	TEST_CHECK(context, febi_collect_irq(rig.febi, 2000, &levels, &stop) &&
	    levels == 0, "the reply's levels: %s", stop.error.message);
	TEST_CHECK(context, febi_rig_credit(&rig) != 0, "the credit stays");
	TEST_CHECK(context, cm2_inference_record_empty(&rig.record),
	    "nothing recorded");
	febi_rig_fini(&rig);
}

/*
 * The waiting limit is one decision with bus error on timeout: how the
 * transfer ends at its first expiry. With HBUS enable written by a D8
 * write to lane 1 and lane 3 left as the reset's (limit code 0, 2 in the
 * set-up word):
 * - a no-op that expires at H records febi-local-reset, since the two
 *   codes place H differently;
 * - a no-op whose master deadline lies far below both H values ends in
 *   TIMEOUT at D under either state, and records nothing of it;
 * - a pop that waits for a word and gets it before either H records
 *   nothing of it either.
 */
static void
waiting_limit_decides_at_expiry(test_context_t *context, reset_state_t state)
{
	const uint64_t deadline = 3000;
	fe_cycle_result_t result;
	febi_stop_t stop;
	febi_rig_t rig;

	for (int step = 0; step < 3; step++) {
		if (!make_reset_rig(context, &rig, false, state))
			return;
		(void)access_ok(context, &rig, 100, CSR + 1, 1, true,
		    CSR_HBUS_ENABLE >> 16);
		febi_rig_clear_record(&rig);
		switch (step) {
		case 0:
			(void)access_ok(context, &rig, 1000, NOOP, 4, false, 0);
			TEST_CHECK(context, records_local_reset(&rig),
			    "an expiry at H records febi-local-reset");
			break;
		case 1:
			TEST_CHECK(context, febi_rig_cycle(&rig, 1000, NOOP, 4,
			    false, 0, &deadline, &result, &stop) &&
			    result.status == FE_TIMEOUT &&
			    result.completion_ns == deadline &&
			    !records_local_reset(&rig), "TIMEOUT at D under "
			    "both states records nothing of it: %s",
			    stop.error.message);
			break;
		default:
			febi_rig_produce_at(&rig, febi_rig_first_tick(5000),
			    0x1234u, true);
			TEST_CHECK(context, access_ok(context, &rig, 1000,
			    UCFIFO, 4, false, 0) == 0x1234u &&
			    !records_local_reset(&rig), "a pop that waits and "
			    "completes records nothing of it");
			break;
		}
		febi_rig_fini(&rig);
	}
}

static void
test_waiting_limit_decides_at_expiry(test_context_t *context)
{
	run_after_each_reset(context, waiting_limit_decides_at_expiry);
}

/*
 * A strict unit in another unit's state, given it through the saved form.
 * A strict unit cannot reach the state the wait's cases need itself: the
 * D8 CSR write that enables the HBUS records febi-vme-lanes. The form
 * carries febi-local-reset on the clear controls of lanes 2 and 3, which
 * restore accepts.
 */
static bool
make_strict_twin(test_context_t *context, const febi_rig_t *lenient,
    febi_rig_t *strict)
{
	uint8_t form[FEBI_RIG_SAVED_BYTES];
	cm2_error_t error;
	size_t length;

	length = febi_save(lenient->febi, form, sizeof(form));
	if (!make_rig(context, strict, true))
		return (false);
	if (!TEST_REQUIRE_STATUS(context, febi_restore(strict->febi, form,
	    length, strict->now_ns, &error), CM2_OK, &error)) {
		febi_rig_fini(strict);
		return (false);
	}
	return (true);
}

/*
 * The wait's length rests on no inference (design-febi.md 6.1). A unit in
 * the reset's state whose HBUS a D8 write to lane 1 enabled keeps lane 3
 * marked with febi-local-reset: limit code 0, against the set-up word's
 * code 2. Its twin takes the set-up word instead, so its controls are the
 * other reading's, unmarked. A read of the empty output FIFO at 1,000 ns
 * expires at H, 13,800 ns (tick 387) under code 0 and 39,400 ns under
 * code 2.
 */
static bool
make_waiting_unit(test_context_t *context, febi_rig_t *rig,
    reset_state_t state, bool setup_word_twin)
{
	if (!make_reset_rig(context, rig, false, state))
		return (false);
	if (setup_word_twin)
		(void)access_ok(context, rig, 100, CSR, 4, true, SETUP_WORD);
	else
		(void)access_ok(context, rig, 100, CSR + 1, 1, true,
		    CSR_HBUS_ENABLE >> 16);
	febi_rig_clear_record(rig);
	return (true);
}

/* The empty-FIFO read of the wait's cases; false when it stopped. */
static bool
read_waiting(test_context_t *context, febi_rig_t *rig,
    fe_cycle_result_t *result)
{
	febi_stop_t stop;

	return (TEST_REQUIRE(context, febi_rig_cycle(rig, 1000, UCFIFO, 4,
	    false, 0, NULL, result, &stop), "the waiting read stopped: %s",
	    stop.error.message));
}

/*
 * A word produced by the slot at tick 385 (13,750 ns), the last slot
 * whose candidate, 13,751 ns, lies in a tick before code 0's H, completes
 * the read there, and the read records febi-fifo-wait alone: nothing of
 * febi-local-reset. The twin under the set-up word's code 2 completes at
 * the same candidate with the same word, so the acceptance is the same
 * under both readings.
 */
static void
wait_gets_a_word_before_the_expiry(test_context_t *context,
    reset_state_t state)
{
	const uint64_t last_slot_tick = 385, candidate_ns = 13751;
	fe_cycle_result_t marked, twin;
	febi_rig_t rig;

	bzero(&marked, sizeof(marked));
	if (!make_waiting_unit(context, &rig, state, false))
		return;
	febi_rig_produce_at(&rig, last_slot_tick, 0x1234u, true);
	if (read_waiting(context, &rig, &marked)) {
		TEST_CHECK(context, marked.status == FE_OK &&
		    marked.data == 0x1234u &&
		    marked.completion_ns == candidate_ns, "the word: OK 0x1234 "
		    "at %llu ns, got %s 0x%x at %llu ns",
		    (unsigned long long)candidate_ns,
		    fe_status_name(marked.status), marked.data,
		    (unsigned long long)marked.completion_ns);
		TEST_CHECK(context, rig.log_count == 1 &&
		    rig.log[0] == CM2_INFERENCE_FEBI_FIFO_WAIT, "the read "
		    "records febi-fifo-wait alone, got %zu entries",
		    rig.log_count);
	}
	febi_rig_fini(&rig);

	if (!make_waiting_unit(context, &rig, state, true))
		return;
	febi_rig_produce_at(&rig, last_slot_tick, 0x1234u, true);
	if (read_waiting(context, &rig, &twin))
		TEST_CHECK(context, twin.status == marked.status &&
		    twin.data == marked.data &&
		    twin.completion_ns == marked.completion_ns, "the set-up "
		    "word's twin: %s 0x%x at %llu ns",
		    fe_status_name(twin.status), twin.data,
		    (unsigned long long)twin.completion_ns);
	febi_rig_fini(&rig);
}

/*
 * With no word the read expires at code 0's H, OK with all ones since
 * the lane-1 write left bit 16 clear, and records febi-local-reset: the
 * set-up word's twin expires later, at code 2's H.
 */
static void
wait_expires_at_code_0(test_context_t *context, reset_state_t state)
{
	const uint64_t code_0_expiry_ns = 13800, code_2_expiry_ns = 39400;
	fe_cycle_result_t result;
	febi_rig_t rig;

	if (!make_waiting_unit(context, &rig, state, false))
		return;
	if (read_waiting(context, &rig, &result))
		TEST_CHECK(context, result.status == FE_OK &&
		    result.data == 0xffffffffu &&
		    result.completion_ns == code_0_expiry_ns &&
		    records_local_reset(&rig), "no word: OK with all ones at "
		    "%llu ns recording febi-local-reset, got %s 0x%x at %llu "
		    "ns", (unsigned long long)code_0_expiry_ns,
		    fe_status_name(result.status), result.data,
		    (unsigned long long)result.completion_ns);
	febi_rig_fini(&rig);

	if (!make_waiting_unit(context, &rig, state, true))
		return;
	if (read_waiting(context, &rig, &result))
		TEST_CHECK(context, result.completion_ns == code_2_expiry_ns,
		    "the set-up word's twin expires at %llu ns, got %llu ns",
		    (unsigned long long)code_2_expiry_ns,
		    (unsigned long long)result.completion_ns);
	febi_rig_fini(&rig);
}

/*
 * A strict unit in the marked unit's state stops at the read's first cut
 * on febi-fifo-wait, the wait's own entry, before anything changes, so no
 * strict wait reaches an acceptance or an expiry.
 */
static void
strict_wait_stops_at_its_first_cut(test_context_t *context,
    reset_state_t state)
{
	fe_cycle_result_t result;
	febi_state_t before, after;
	febi_rig_t rig, strict;
	febi_stop_t stop;

	if (!make_waiting_unit(context, &rig, state, false))
		return;
	if (!make_strict_twin(context, &rig, &strict)) {
		febi_rig_fini(&rig);
		return;
	}
	febi_state(strict.febi, &before);
	TEST_CHECK(context, !febi_rig_cycle(&strict, 1000, UCFIFO, 4, false,
	    0, NULL, &result, &stop) && stop.raised &&
	    stop.inference == CM2_INFERENCE_FEBI_FIFO_WAIT, "strict: the read "
	    "stops on febi-fifo-wait, got %s", stop.error.message);
	febi_state(strict.febi, &after);
	TEST_CHECK(context, febi_rig_state_equal(&strict, &before, &after),
	    "strict: the refused read changed nothing");
	febi_rig_fini(&strict);
	febi_rig_fini(&rig);
}

/*
 * The cases of "the wait's length". A saved form that holds a control set
 * while its list carries febi-local-reset is refused
 * (test_febi_differential.c, test_restore_refuses_marked_held_controls).
 */
static void
wait_length_rests_on_no_inference(test_context_t *context,
    reset_state_t state)
{
	wait_gets_a_word_before_the_expiry(context, state);
	wait_expires_at_code_0(context, state);
	strict_wait_stops_at_its_first_cut(context, state);
}

static void
test_wait_length_rests_on_no_inference(test_context_t *context)
{
	run_after_each_reset(context, wait_length_rests_on_no_inference);
}

/*
 * febi-csr-write-one-clear is recorded exactly when a selected latch that
 * is set, or written one, has no live condition to set it again. On a
 * fresh unit the input FIFO is empty and ready, so its two latches are
 * set and held: a one written to the input-empty latch records nothing.
 * A one written to the clear access-error latch records the entry, and
 * so does a zero written over the input-empty latch once a word in the
 * FIFO has ended its condition.
 */
static void
test_write_one_clear_is_exact(test_context_t *context)
{
	febi_rig_t rig;

	if (!make_rig(context, &rig, false))
		return;
	(void)access_ok(context, &rig, 100, CSR, 4, true, CSR_INPUT_EMPTY |
	    CSR_INPUT_READY);
	TEST_CHECK(context, !febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_CSR_WRITE_ONE_CLEAR), "ones over held latches "
	    "record nothing");
	TEST_CHECK(context, (access_ok(context, &rig, 200, CSR, 1, false, 0) &
	    0x03u) == 0x03u, "both latches set again");

	(void)access_ok(context, &rig, 300, CSR, 4, true, CSR_ACCESS_ERROR);
	TEST_CHECK(context, febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_CSR_WRITE_ONE_CLEAR), "a one over a clear "
	    "access-error latch records it");
	febi_rig_fini(&rig);

	if (!make_rig(context, &rig, false))
		return;
	febi_rig_fill_input(&rig, 1);
	(void)access_ok(context, &rig, 100, CSR, 1, true, 0);
	TEST_CHECK(context, febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_CSR_WRITE_ONE_CLEAR), "a zero over a set "
	    "latch whose condition ended records it");
	febi_rig_fini(&rig);
}

static const test_case_t cases[] = {
	TEST_CASE(test_strict_unit_takes_the_setup_word),
	TEST_CASE(test_equal_states_record_nothing),
	TEST_CASE(test_differing_states_record),
	TEST_CASE(test_reset_marks_vector_and_last_data),
	TEST_CASE(test_bus_reset_marks_like_construction),
	TEST_CASE(test_soft_reset_records_at_once),
	TEST_CASE(test_strict_unit_survives_an_exception),
	TEST_CASE(test_waiting_limit_decides_at_expiry),
	TEST_CASE(test_wait_length_rests_on_no_inference),
	TEST_CASE(test_write_one_clear_is_exact),
};

int
main(void)
{
	return (test_main("febi_decisions", cases, CM2_NITEMS(cases)));
}

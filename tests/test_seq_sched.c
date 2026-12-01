/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The slot scheduler, seq_slot(), and the ends of a commit batch, on the
 * rig of tests/support/seq_rig.c: a real array and cost model, without a
 * FEBI or a Nexus.
 *
 * The run-ahead pair runs the same random machine on two rigs, one with
 * seq-run-ahead on and one with it off (lockstep, the reference), slot by
 * slot, and requires byte-equal slot results, samples, deltas and
 * effects records, array traces and final states, on one, two and four
 * cores under several routes. The router pair does the same with the
 * router modeled and busy, so the ejector's stages shift and LOADAs with
 * BSEL read the route bus under both schedules; each core starts at a
 * receive whose reads are held to an oracle and whose stored words are
 * compared as they are stored. The other cases pin the scheduler's own
 * rules: the clocked mask, the three courses of the error latch, the
 * halt samples, the stops at a slot's start, the stops after its commit,
 * the store identity check and the budget.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/budget.h>
#include <cm2/microcode.h>
#include <cm2/sha256.h>

#include "array/array_impl.h"
#include "core/schema.h"
#include "core/timing_state_gen.h"
#include "core/warning.h"
#include "harness.h"
#include "net/net.h"
#include "seq/microword.h"
#include "seq/seq.h"
#include "seq/seq_skip.h"
#include "seq/seq_state_gen.h"
#include "seq/seq_units.h"
#include "support/seq_fixture.h"
#include "support/seq_rig.h"

#define PROGRAM_WORDS	1024	/* a random program's words, from 0 */
#define PAIR_TRIALS	6	/* per core count and route */
#define PAIR_SLOTS	256	/* the most slots of one trial */
#define ROUTER_PAIR_TRIALS	24	/* per core count */
#define ROUTER_PAIR_ROUTES	40	/* the least ROUTEs per core count */
#define ROUTER_PAIR_RECEIVES	8	/* the least nonzero reads, each kind */
/* The router pair's receive, after the program and its closing jump. */
#define RECEIVE_START		(PROGRAM_WORDS + 1)
#define SECTION_CHIPS	(SEQ_RIG_SECTION_PROCESSORS / SEQ_RIG_CHIP_PROCESSORS)
#define COMBINING_ROWS	4	/* every rig chip is a Beta */

/* The routes of the pair: which cores share a group. */
typedef enum pair_route {
	ROUTE_ALONE,		/* every core its own group */
	ROUTE_GANG,		/* one group of identical members */
	ROUTE_PAIRS,		/* groups {0, 1} and {2, 3}, identical */
	ROUTE_MIXED_GANG,	/* one group of members that differ */
	ROUTE_COUNT
} pair_route_t;

/* What the pair's trials exercised, so a weak generator fails the case. */
typedef struct pair_coverage {
	unsigned long	committed;	/* slots that committed */
	unsigned long	array_stops;	/* stops the array raised */
	unsigned long	start_stops;	/* stops at a slot's start */
	unsigned long	halts;		/* cores a slot stopped running */
	unsigned long	samples[3];	/* by SEQ_SAMPLE_ bit index */
	unsigned long	routes;		/* ROUTEs in slots that ran on */
	unsigned long	bus_reads;	/* receive reads held to the oracle */
	/* the data and the present reads that delivered a 1 */
	unsigned long	nonzero_data_reads;
	unsigned long	nonzero_present_reads;
	/* trials that ran a ROUTE under a parity command with CUBE<3> set */
	unsigned long	cube3_trials;
} pair_coverage_t;

/*
 * The router pair's receive sequence, word by word from RECEIVE_START.
 * The LOADB makes the sum B on every processor; three ROUTEs without a
 * snarf carry the router output the receive found through the ejector's
 * three stages, so the data LOADA with BSEL loads it from the route bus,
 * gated by deliver-p; a fourth ROUTE latches deliver, which presents the
 * deliver-p it found, so the present LOADA loads that. Each STORE writes
 * the sum, so the word it stores is the B its LOADA loaded. The STOREs'
 * CUBE fields are 0, and no ROUTE's snarf is the reserved 4.
 */
typedef enum receive_word {
	RECEIVE_LOADB,
	RECEIVE_ROUTE_1,
	RECEIVE_ROUTE_2,
	RECEIVE_ROUTE_3,
	RECEIVE_DATA_LOADA,
	RECEIVE_DATA_STORE,
	RECEIVE_ROUTE_LATCH,
	RECEIVE_PRESENT_LOADA,
	RECEIVE_PRESENT_STORE,
	RECEIVE_JUMP,			/* into the random program */
	RECEIVE_WORDS
} receive_word_t;

/*
 * What the receive's two LOADAs must load into B on each chip of its
 * section whose WDS is 19, by chip within the section, from the router
 * as the receive's LOADB left it. Only the even chips have WDS 19.
 */
typedef struct receive_expected {
	uint16_t	data_bus[SECTION_CHIPS];
	uint16_t	present_bus[SECTION_CHIPS];
} receive_expected_t;

static bool
one_in(uint64_t *rng, uint32_t n)
{
	return (seq_fixture_random(rng) % n == 0);
}

static uint32_t
pick(uint64_t *rng, const uint32_t *choices, size_t count)
{
	return (choices[seq_fixture_random(rng) % count]);
}

/* A random value of field's width. */
static uint32_t
random_bits(uint64_t *rng, microword_field_id_t field)
{
	uint32_t width = microword_fields[field].width;

	return ((uint32_t)seq_fixture_random(rng) &
	    (width >= 32 ? UINT32_MAX : (UINT32_C(1) << width) - 1));
}

static void
set_field(cm2_microword_t *raw, microword_field_id_t field, uint32_t value)
{
	if (!microword_field_set(raw, field, value)) {
		fprintf(stderr, "set_field: %s cannot hold 0x%x\n",
		    microword_fields[field].name, (unsigned int)value);
		abort();
	}
}

/*
 * Keep a word's ROUTE inside the router's model, so that a trial on a
 * modeled router runs on past it. A ROUTE's snarf code, INSTR<14:12>, is
 * PMODE<2:0>; the reserved code 4 becomes 5, the match.
 */
static void
keep_router_in_model(cm2_microword_t *raw)
{
	microword_t w;

	microword_decode(raw, &w);
	if (w.cm_op_sf == MICROWORD_CM_OP_SF_ROUTE &&
	    (w.pmode & 0x7u) == ROUTE_SNARF_RESERVED)
		set_field(raw, MICROWORD_FIELD_PMODE,
		    (uint32_t)(w.pmode ^ 0x1u));
}

/*
 * A random defined word steered towards long runs: the plain word of
 * test_seq_slot.c (CONT, NO-BOUNDS, LIT-VERT NA, DP-DESTINATION NOP),
 * then at random a conditional jump anywhere, a D source copied to a
 * Y destination, an encoded control, a scratch write, global output and
 * an array operation of the plain chips; rarely a breakpoint, or a ROUTE,
 * which stops on the rig's unmodeled router. The other branch
 * tests and combinations that stop a slot are rare, so most trials run
 * many slots yet each stop still occurs. A word with any undefined code
 * is drawn again.
 *
 * For a rig whose router is modeled, router steers the words towards
 * ROUTEs the model runs: one word in 16 is a ROUTE rather than one in
 * 128, and keep_router_in_model() adjusts each word.
 */
static void
random_word(uint64_t *rng, cm2_microword_t *raw, bool router)
{
	static const uint32_t branch_tests[] = {
		MICROWORD_BR_CNTL_NOP, MICROWORD_BR_CNTL_SAVED_GLOBAL,
		MICROWORD_BR_CNTL_SR31, MICROWORD_BR_CNTL_SR0,
		MICROWORD_BR_CNTL_IFOR, MICROWORD_BR_CNTL_NOT_OFIR,
		MICROWORD_BR_CNTL_OF_EMPTY, MICROWORD_BR_CNTL_ADDR_ZERO,
		MICROWORD_BR_CNTL_ADDR_CO, MICROWORD_BR_CNTL_ADDR_NEG,
	};
	static const uint32_t dbus[] = {
		MICROWORD_DBUS_SRC_SEL_IFIFO, MICROWORD_DBUS_SRC_SEL_RDATA,
		MICROWORD_DBUS_SRC_SEL_SCRATCH_RAM, MICROWORD_DBUS_SRC_SEL_SR,
		MICROWORD_DBUS_SRC_SEL_LIT, MICROWORD_DBUS_SRC_SEL_OP,
		MICROWORD_DBUS_SRC_SEL_PM_LOW,
	};
	static const uint32_t ydest[] = {
		MICROWORD_YBUS_DEST_SEL_NOP, MICROWORD_YBUS_DEST_SEL_OFIFO,
		MICROWORD_YBUS_DEST_SEL_SR, MICROWORD_YBUS_DEST_SEL_COUNTER,
	};
	static const uint32_t enc_a[] = {
		MICROWORD_ENC_FLD_A_POP_IFIFO, MICROWORD_ENC_FLD_A_SAVE_GLOBAL,
		MICROWORD_ENC_FLD_A_INC_COUNTER, MICROWORD_ENC_FLD_A_DEC_COUNTER,
		MICROWORD_ENC_FLD_A_TOGGLE_ODD, MICROWORD_ENC_FLD_A_RESET_ODD,
	};
	static const uint32_t enc_b[] = {
		MICROWORD_ENC_FLD_B_GLOBAL_OUT_CM,
		MICROWORD_ENC_FLD_B_GLOBAL_OUT_SR,
	};
	static const uint32_t cm_ops[] = {
		MICROWORD_CM_OP_SF_NOP, MICROWORD_CM_OP_SF_LOADA,
		MICROWORD_CM_OP_SF_LOADB, MICROWORD_CM_OP_SF_STORE,
		MICROWORD_CM_OP_SF_READ, MICROWORD_CM_OP_SF_LOADI,
	};
	/* Not the reserved flags 4 and 5 or the router's 6. */
	static const uint32_t flags[] = { 0, 1, 2, 3, 7, 8, 9, 10, 11, 15 };
	microword_t w;

	do {
		bzero(raw, sizeof(*raw));
		set_field(raw, MICROWORD_FIELD_SEQ_I, MICROWORD_SEQ_I_CONT);
		set_field(raw, MICROWORD_FIELD_BOUND_CHK,
		    MICROWORD_BOUND_CHK_NO_BOUNDS);
		set_field(raw, MICROWORD_FIELD_LIT_VERT, MICROWORD_LIT_VERT_NA);
		set_field(raw, MICROWORD_FIELD_DP_DESTINATION,
		    MICROWORD_DP_DESTINATION_NOP);
		if (one_in(rng, 4)) {
			set_field(raw, MICROWORD_FIELD_SEQ_I,
			    MICROWORD_SEQ_I_CJP);
			set_field(raw, MICROWORD_FIELD_BR_CNTL, one_in(rng, 32) ?
			    random_bits(rng, MICROWORD_FIELD_BR_CNTL) :
			    pick(rng, branch_tests, CM2_NITEMS(branch_tests)));
			set_field(raw, MICROWORD_FIELD_INVT_BR,
			    random_bits(rng, MICROWORD_FIELD_INVT_BR));
			set_field(raw, MICROWORD_FIELD_NA_SF,
			    (uint32_t)(seq_fixture_random(rng) %
			    PROGRAM_WORDS));
		} else if (one_in(rng, 2)) {
			set_field(raw, MICROWORD_FIELD_LIT_VERT,
			    MICROWORD_LIT_VERT_LIT_32);
			set_field(raw, MICROWORD_FIELD_LIT,
			    random_bits(rng, MICROWORD_FIELD_LIT));
		}
		if (one_in(rng, 2)) {
			set_field(raw, MICROWORD_FIELD_DBUS_SRC_SEL,
			    pick(rng, dbus, CM2_NITEMS(dbus)));
			set_field(raw, MICROWORD_FIELD_YBUS_SRC_SEL,
			    MICROWORD_YBUS_SRC_SEL_BYPASS);
			set_field(raw, MICROWORD_FIELD_YBUS_DEST_SEL,
			    pick(rng, ydest, CM2_NITEMS(ydest)));
		}
		if (one_in(rng, 4))
			set_field(raw, MICROWORD_FIELD_ENC_FLD_A,
			    pick(rng, enc_a, CM2_NITEMS(enc_a)));
		if (one_in(rng, 8))
			set_field(raw, MICROWORD_FIELD_ENC_FLD_B,
			    pick(rng, enc_b, CM2_NITEMS(enc_b)));
		if (one_in(rng, 8))
			set_field(raw, MICROWORD_FIELD_SRAM_W,
			    MICROWORD_SRAM_W_WRITE);
		if (one_in(rng, 2)) {
			set_field(raw, MICROWORD_FIELD_FLAG,
			    pick(rng, flags, CM2_NITEMS(flags)));
			set_field(raw, MICROWORD_FIELD_PMODE,
			    random_bits(rng, MICROWORD_FIELD_PMODE));
			set_field(raw, MICROWORD_FIELD_CM_OP_SF,
			    pick(rng, cm_ops, CM2_NITEMS(cm_ops)));
		}
		if (one_in(rng, router ? 16 : 128))
			set_field(raw, MICROWORD_FIELD_CM_OP_SF,
			    MICROWORD_CM_OP_SF_ROUTE);
		if (router)
			keep_router_in_model(raw);
		if (one_in(rng, 64))
			set_field(raw, MICROWORD_FIELD_BREAKPOINT, 1);
		microword_set_parity(raw);
		microword_decode(raw, &w);
	} while (!microword_defined(&w));
}

/* An unconditional jump: CJP on condition NOP inverted. */
static void
jump_word(cm2_microword_t *raw, uint32_t target)
{
	bzero(raw, sizeof(*raw));
	set_field(raw, MICROWORD_FIELD_SEQ_I, MICROWORD_SEQ_I_CJP);
	set_field(raw, MICROWORD_FIELD_BR_CNTL, MICROWORD_BR_CNTL_NOP);
	set_field(raw, MICROWORD_FIELD_INVT_BR, 1);
	set_field(raw, MICROWORD_FIELD_NA_SF, target);
	set_field(raw, MICROWORD_FIELD_BOUND_CHK,
	    MICROWORD_BOUND_CHK_NO_BOUNDS);
	set_field(raw, MICROWORD_FIELD_LIT_VERT, MICROWORD_LIT_VERT_NA);
	set_field(raw, MICROWORD_FIELD_DP_DESTINATION,
	    MICROWORD_DP_DESTINATION_NOP);
	microword_set_parity(raw);
}

/*
 * A plain word (CONT, NO-BOUNDS, LIT-VERT NA, DP-DESTINATION NOP) that
 * issues the array operation op with INSTR<15:0> instr and the write
 * enables we_cntl. With ARG-INSTR clear the merge forms INSTR from
 * PMODE (bits 15:12), ALU-SF (11:4) and FLAG (3:0), so the word carries
 * instr in those fields.
 */
static void
array_op_word(cm2_microword_t *raw, uint32_t op, uint16_t instr,
    uint32_t we_cntl)
{
	microword_t w;

	bzero(raw, sizeof(*raw));
	set_field(raw, MICROWORD_FIELD_SEQ_I, MICROWORD_SEQ_I_CONT);
	set_field(raw, MICROWORD_FIELD_BOUND_CHK,
	    MICROWORD_BOUND_CHK_NO_BOUNDS);
	set_field(raw, MICROWORD_FIELD_LIT_VERT, MICROWORD_LIT_VERT_NA);
	set_field(raw, MICROWORD_FIELD_DP_DESTINATION,
	    MICROWORD_DP_DESTINATION_NOP);
	set_field(raw, MICROWORD_FIELD_CM_OP_SF, op);
	set_field(raw, MICROWORD_FIELD_WE_CNTL, we_cntl);
	set_field(raw, MICROWORD_FIELD_PMODE, (uint32_t)instr >> 12 & 0xfu);
	set_field(raw, MICROWORD_FIELD_ALU_SF, (uint32_t)instr >> 4 & 0xffu);
	set_field(raw, MICROWORD_FIELD_FLAG, (uint32_t)instr & 0xfu);
	microword_set_parity(raw);
	microword_decode(raw, &w);
	if (!microword_defined(&w)) {
		fprintf(stderr, "array_op_word: op %u instr 0x%04x is not a "
		    "defined word\n", (unsigned int)op, (unsigned int)instr);
		abort();
	}
}

/*
 * The receive sequence (receive_word_t) at RECEIVE_START of core's
 * store in the open restore, ending in a jump to program_entry. The
 * LOADB tests the zero flag, inverted, so every processor's COND is 1,
 * and its sum table 0xCC is B (bit n is the sum for n = 4A + 2B + F).
 * The LOADAs load F from the zero flag; the STOREs write both halves
 * and the zero flag, which keeps nothing.
 */
static void
put_receive(seq_form_t *form, uint32_t core, uint32_t program_entry)
{
	cm2_microword_t words[RECEIVE_WORDS];
	uint16_t sum_is_b, bus_read, store_sum, route, latch_deliver;

	sum_is_b = instr_put(0, INSTR_LOADB_COND, 7);
	sum_is_b = instr_put(sum_is_b, INSTR_LOADB_INV, 1);
	sum_is_b = instr_put(sum_is_b, INSTR_LOADB_ALUS, 0xcc);
	bus_read = instr_put(0, INSTR_LOADA_FLAGR, 7);
	bus_read = instr_put(bus_read, INSTR_LOADA_BSEL, 1);
	store_sum = instr_put(0, INSTR_STORE_FLAGW, 7);
	/* The idle cycle 62, and the check that passes every bit. */
	route = instr_put(0, INSTR_ROUTE_CYCLE, 62);
	route = instr_put(route, INSTR_ROUTE_CHECK, 3);
	latch_deliver = instr_put(route, INSTR_ROUTE_SNARF,
	    ROUTE_SNARF_LATCH_DELIVER);

	array_op_word(&words[RECEIVE_LOADB], MICROWORD_CM_OP_SF_LOADB,
	    sum_is_b, MICROWORD_WE_CNTL_NOP);
	array_op_word(&words[RECEIVE_ROUTE_1], MICROWORD_CM_OP_SF_ROUTE,
	    route, MICROWORD_WE_CNTL_NOP);
	words[RECEIVE_ROUTE_2] = words[RECEIVE_ROUTE_1];
	words[RECEIVE_ROUTE_3] = words[RECEIVE_ROUTE_1];
	array_op_word(&words[RECEIVE_DATA_LOADA], MICROWORD_CM_OP_SF_LOADA,
	    bus_read, MICROWORD_WE_CNTL_NOP);
	array_op_word(&words[RECEIVE_DATA_STORE], MICROWORD_CM_OP_SF_STORE,
	    store_sum, MICROWORD_WE_CNTL_HI_LO);
	array_op_word(&words[RECEIVE_ROUTE_LATCH], MICROWORD_CM_OP_SF_ROUTE,
	    latch_deliver, MICROWORD_WE_CNTL_NOP);
	words[RECEIVE_PRESENT_LOADA] = words[RECEIVE_DATA_LOADA];
	words[RECEIVE_PRESENT_STORE] = words[RECEIVE_DATA_STORE];
	jump_word(&words[RECEIVE_JUMP], program_entry);

	for (uint32_t i = 0; i < RECEIVE_WORDS; i++)
		seq_form_put(form, core, (uint16_t)(RECEIVE_START + i),
		    &words[i]);
}

/*
 * A random machine for one core of a rig, in the rig's open restore:
 * random registers, FIFOs and scratch RAM (seq_fixture_random_form()),
 * and a random program at 0 to PROGRAM_WORDS - 1, which holds the trap
 * vectors and every jump target. The word after the program jumps back
 * to 0, and the word at the core's next address jumps into the program,
 * so no slot leaves it. With router, the core's next address is the
 * receive sequence instead, which jumps into the program; the rest of
 * its state stays random, so a core may halt or trap before its
 * receive, and then never reaches it.
 */
static void
restore_random_core(seq_rig_t *rig, uint32_t core, uint64_t seed,
    bool router)
{
	cm2_microword_t raw;
	uint64_t rng = seed;
	uint32_t program_entry;

	seq_fixture_random_form(rig->form, core, &rng);
	program_entry = (uint32_t)(seq_fixture_random(&rng) % PROGRAM_WORDS);
	if (router) {
		put_receive(rig->form, core, program_entry);
		rig->form->core[core].next_address = RECEIVE_START;
	} else {
		jump_word(&raw, program_entry);
		seq_form_put(rig->form, core,
		    rig->form->core[core].next_address, &raw);
	}
	jump_word(&raw, 0);
	seq_form_put(rig->form, core, PROGRAM_WORDS, &raw);
	for (uint32_t a = 0; a < PROGRAM_WORDS; a++) {
		random_word(&rng, &raw, router);
		seq_form_put(rig->form, core, (uint16_t)a, &raw);
	}
}

/*
 * Enable error reporting on about one chip in four, whose loads of the
 * zero rows, stored without their check bits, then raise memory errors
 * and assert the section's error lines.
 */
static void
enable_random_errors(seq_rig_t *rig, uint64_t *rng)
{
	uint32_t chips = cm2_array_parameters(rig->array)->processors /
	    SEQ_RIG_CHIP_PROCESSORS;
	cm2_array_item_t item;
	cm2_error_t error = { 0 };

	bzero(&item, sizeof(item));
	item.kind = CM2_ARRAY_ITEM_CHIP;
	item.field = CM2_ARRAY_CHIP_ERROR_ENABLE;
	for (item.chip = 0; item.chip < chips; item.chip++) {
		if (!one_in(rng, 4))
			continue;
		if (cm2_array_restore(rig->array, &item, 1, &error) != CM2_OK) {
			fprintf(stderr, "enable_random_errors: %s\n",
			    error.message);
			abort();
		}
	}
}

/*
 * The groups of route on cores cores, and each core's seed: a member of
 * a group of identical members takes its lowest member's seed.
 */
static void
apply_route(seq_rig_t *rig, pair_route_t route, uint64_t *seeds)
{
	uint8_t all = (uint8_t)((1u << rig->cores) - 1);

	for (uint32_t x = 0; x < rig->cores; x++) {
		switch (route) {
		case ROUTE_ALONE:
			rig->route.group[x] = (uint8_t)(1u << x);
			break;
		case ROUTE_GANG:
			rig->route.group[x] = all;
			seeds[x] = seeds[0];
			break;
		case ROUTE_PAIRS:
			rig->route.group[x] = (uint8_t)(rig->cores == 1 ? 1u :
			    3u << (x & ~1u));
			seeds[x] = seeds[x & ~1u];
			break;
		case ROUTE_MIXED_GANG:
			rig->route.group[x] = all;
			break;
		case ROUTE_COUNT:
			abort();
		}
	}
}

/*
 * Make a core start running cleanly at its next address: out of RESET,
 * with neither the reset word nor a trap next, no host trap requested,
 * no breakpoint held and traps disabled, so that no trap, not even one
 * the memory errors of the chips that report them would raise, diverts
 * it. The router pair starts every core of its even trials so, which
 * makes most of their receives run to the end; its odd trials keep the
 * random control state, under which most cores halt, trap or take the
 * reset word before they receive.
 */
static void
start_cleanly(seq_core_t *registers)
{
	registers->ucsr0_written |= SEQ_UCSR0_RUN;
	registers->ucsr0_written &= ~SEQ_UCSR0_RESET;
	registers->reset_word_next = false;
	registers->breakpoint_held = false;
	registers->trap_enable = false;
	registers->trap_pending = false;
	registers->trap_vector = 0;
	registers->trap_address = 0;
	registers->host_trap = 0;
}

/*
 * A busy router: every chip's four combining rows take drawn deliver-p
 * bits, cell addresses, router output and ejector stages, so a ROUTE
 * shifts stages that hold bits and deliver-p gates some of them out;
 * even chips take WDS 19, so their LOADAs with BSEL load the route bus.
 * Every chip is a plain one, a Beta of five rows and four combining
 * rows.
 */
static void
busy_router(test_context_t *context, seq_rig_t *rig, uint64_t seed)
{
	router_state_t *state = router_current(rig->net.router);
	uint32_t chips = rig->cores * SEQ_RIG_SECTION_PROCESSORS /
	    SEQ_RIG_CHIP_PROCESSORS;
	cm2_array_item_t wds = {
		.kind = CM2_ARRAY_ITEM_CHIP, .field = CM2_ARRAY_CHIP_WDS,
	};
	cm2_error_t error = { 0 };

	for (uint32_t chip = 0; chip < chips; chip++) {
		router_live_t *live = &state->chip[chip].live;
		uint64_t draw = seq_fixture_random(&seed);

		live->deliver_p = (uint8_t)(draw >> 33 & 0x0f);
		live->output = (uint8_t)(draw & 0x1f);
		for (uint32_t stage = 0; stage < 3; stage++)
			live->eject_stage[stage] =
			    (uint8_t)(draw >> (5 + 4 * stage) & 0x0f);
		for (uint32_t row = 0; row < 4; row++)
			live->cell_address[row] =
			    (uint8_t)(draw >> (17 + 4 * row) & 0x0f);
		if (chip % 2 != 0)
			continue;
		wds.chip = chip;
		TEST_CHECK_STATUS(context, cm2_array_restore(rig->array, &wds,
		    19, &error), CM2_OK, &error);
	}
}

static bool
pair_create(test_context_t *context, seq_rig_t *ahead, seq_rig_t *lockstep,
    uint32_t cores, pair_route_t route, uint64_t trial, bool router)
{
	seq_rig_params_t params = {
		.cores = cores,
		.microcycles = CM2_BUDGET_UNLIMITED,
		.trace = true,
		.router = router,
	};
	uint64_t rng = UINT64_C(0x9e3779b97f4a7c15) ^ (trial << 8) ^
	    ((uint64_t)route << 4) ^ cores ^ ((uint64_t)router << 16);
	uint64_t seeds[CM2_ARRAY_MAX_SECTIONS], error_rng;
	bool stopped_ahead, stopped_lockstep;
	cm2_error_t error = { 0 };

	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++)
		seeds[x] = seq_fixture_random(&rng);
	params.fastpaths = context->fastpaths;
	if (!TEST_REQUIRE_STATUS(context, seq_rig_create(ahead, &params,
	    &error), CM2_OK, &error))
		return (false);
	params.fastpaths = cm2_fastpath_set_without(context->fastpaths,
	    CM2_FASTPATH_SEQ_RUN_AHEAD);
	if (!TEST_REQUIRE_STATUS(context, seq_rig_create(lockstep, &params,
	    &error), CM2_OK, &error)) {
		seq_rig_destroy(ahead);
		return (false);
	}

	apply_route(ahead, route, seeds);
	apply_route(lockstep, route, seeds);
	if (router) {
		busy_router(context, ahead, rng);
		busy_router(context, lockstep, rng);
	}
	error_rng = rng;
	enable_random_errors(ahead, &error_rng);
	error_rng = rng;
	enable_random_errors(lockstep, &error_rng);
	seq_rig_restore_open(ahead);
	seq_rig_restore_open(lockstep);
	for (uint32_t x = 0; x < cores; x++) {
		restore_random_core(ahead, x, seeds[x], router);
		restore_random_core(lockstep, x, seeds[x], router);
		if (router && trial % 2 == 0) {
			start_cleanly(&ahead->form->core[x]);
			start_cleanly(&lockstep->form->core[x]);
		}
	}
	stopped_ahead = seq_rig_restore_close(ahead);
	stopped_lockstep = seq_rig_restore_close(lockstep);
	TEST_CHECK(context, stopped_ahead == stopped_lockstep, "the restores' "
	    "halt samples stop both arrays or neither");
	return (true);
}

/*
 * The two rigs' records of the slot's cores are equal: the samples and
 * effects byte for byte, the deltas by value, since a seq_core_t has
 * padding, whose bytes no assignment defines; and so are the sequencers'
 * compared sets after the slot.
 */
static void
compare_slot_records(test_context_t *context, const seq_rig_t *ahead,
    const seq_rig_t *lockstep, uint32_t n)
{
	cm2_schema_difference_t difference = { .path = "" };
	uint32_t core = 0;

	TEST_CHECK(context, ahead->last_cores == lockstep->last_cores,
	    "slot %u: committed cores 0x%x and 0x%x", (unsigned int)n,
	    (unsigned int)ahead->last_cores,
	    (unsigned int)lockstep->last_cores);
	for (uint32_t x = 0; x < ahead->cores; x++) {
		if ((ahead->last_cores & (1u << x)) == 0)
			continue;
		TEST_CHECK(context, memcmp(&ahead->last[x].samples,
		    &lockstep->last[x].samples, sizeof(seq_samples_t)) == 0,
		    "slot %u: sequencer %u's samples differ", (unsigned int)n,
		    (unsigned int)x);
		TEST_CHECK(context, !seq_core_differs(
		    &ahead->last[x].delta.next, &lockstep->last[x].delta.next,
		    NULL, CM2_SCHEMA_COMPARED, &difference) &&
		    ahead->last[x].delta.pm_replaced ==
		    lockstep->last[x].delta.pm_replaced, "slot %u: sequencer "
		    "%u's deltas differ at %s", (unsigned int)n,
		    (unsigned int)x, difference.path);
		TEST_CHECK(context, memcmp(&ahead->last[x].fx,
		    &lockstep->last[x].fx, sizeof(seq_effects_t)) == 0,
		    "slot %u: sequencer %u's effects differ", (unsigned int)n,
		    (unsigned int)x);
	}
	TEST_CHECK(context, !seq_state_differs(ahead->seq, lockstep->seq,
	    CM2_SCHEMA_COMPARED, &difference), "slot %u: the sequencers "
	    "differ at %s", (unsigned int)n, difference.path);
	TEST_CHECK(context, !seq_rig_observed_differ(ahead, lockstep, &core),
	    "slot %u: sequencer %u's observed records differ",
	    (unsigned int)n, (unsigned int)core);
}

static void
count_slot(pair_coverage_t *coverage, const seq_rig_t *rig,
    const seq_slot_result_t *result, uint8_t running_before)
{
	for (uint32_t x = 0; x < rig->cores; x++) {
		if ((rig->last_cores & (1u << x)) == 0)
			continue;
		for (uint32_t bit = 0; bit < 3; bit++) {
			if ((rig->last[x].samples.taken & (1u << bit)) != 0)
				coverage->samples[bit]++;
		}
		if (result->outcome == SEQ_RAN &&
		    rig->last[x].fx.record.fields.cm_op == ARRAY_OP_ROUTE)
			coverage->routes++;
	}
	if (result->executed != 0)
		coverage->committed++;
	if (result->outcome == SEQ_STOPPED && result->executed != 0)
		coverage->array_stops++;
	if (result->outcome == SEQ_STOPPED && result->executed == 0)
		coverage->start_stops++;
	for (uint32_t x = 0; x < rig->cores; x++) {
		if ((running_before & ~seq_running_mask(rig->seq) &
		    (1u << x)) != 0)
			coverage->halts++;
	}
}

/* Fold one element of the array's canonical state into a digest. */
static bool
digest_element(void *self, const cm2_array_item_t *item, uint64_t value)
{
	uint64_t *digest = self;
	uint64_t words[7] = { (uint64_t)item->kind, item->field, item->chip,
	    item->row, item->section, item->entry, value };

	for (size_t i = 0; i < CM2_NITEMS(words); i++)
		*digest = (*digest ^ words[i]) * UINT64_C(0x100000001b3);
	return (true);
}

/*
 * Both rigs, drained, hold the same machine: the array's whole canonical
 * state (memory, registers, pipelines) by digest, its trace and record,
 * and the sequencer's compared set, its saved fields, its transient ones
 * and its stop record, which is also compared byte for byte, text
 * included. The error marks, in no set, are left out: the array
 * computes a bundle's may_raise_error against what is queued, so the two
 * paths may keep different marks, which decide only whether a slot
 * inspects (seq_slot.c's file comment).
 */
static void
compare_final(test_context_t *context, seq_rig_t *ahead, seq_rig_t *lockstep)
{
	const cm2_seq_stop_t *stop_a, *stop_l;
	cm2_inference_record_t record_a, record_l;
	cm2_schema_difference_t difference;
	cm2_array_view_t view;
	cm2_error_t error = { 0 };
	uint64_t state_a = UINT64_C(0xcbf29ce484222325);
	uint64_t state_l = state_a;
	char parts[160];
	bool observed;

	observed = TEST_REQUIRE_STATUS(context, cm2_array_observe(ahead->array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error);
	observed = TEST_REQUIRE_STATUS(context, cm2_array_observe(
	    lockstep->array, CM2_ARRAY_NOW, &view, &error), CM2_OK, &error) &&
	    observed;
	TEST_CHECK(context, strcmp(seq_rig_trace(ahead),
	    seq_rig_trace(lockstep)) == 0, "the array traces differ");
	array_canonical_state(ahead->array, digest_element, &state_a, 0);
	array_canonical_state(lockstep->array, digest_element, &state_l, 0);
	TEST_CHECK(context, state_a == state_l, "the arrays' canonical "
	    "states differ");
	TEST_CHECK(context, !array_parts_differ(ahead->array, lockstep->array,
	    parts, sizeof(parts)), "the arrays' parts differ: %s", parts);
	TEST_CHECK(context, cm2_array_run_state(ahead->array) ==
	    cm2_array_run_state(lockstep->array), "the arrays' run states "
	    "differ");
	/* A failed observe leaves records that cannot be read. */
	if (observed) {
		cm2_array_inferences(ahead->array, &record_a);
		cm2_array_inferences(lockstep->array, &record_l);
		TEST_CHECK(context, memcmp(&record_a, &record_l,
		    sizeof(record_a)) == 0, "the inference records differ");
	}
	TEST_CHECK(context, !cm2_timing_state_differs(&ahead->timing,
	    &lockstep->timing, NULL, CM2_SCHEMA_COMPARED, &difference),
	    "the cost models' states differ at %s", difference.path);
	TEST_CHECK(context, memcmp(&ahead->budget, &lockstep->budget,
	    sizeof(ahead->budget)) == 0, "the budgets differ");
	TEST_CHECK(context, cm2_warning_log_count(&ahead->warnings) ==
	    cm2_warning_log_count(&lockstep->warnings), "the warning logs "
	    "differ");

	stop_a = seq_stop_record(ahead->seq);
	stop_l = seq_stop_record(lockstep->seq);
	TEST_CHECK(context, (stop_a == NULL) == (stop_l == NULL) &&
	    (stop_a == NULL || memcmp(stop_a, stop_l, sizeof(*stop_a)) == 0),
	    "the stop records differ");
	TEST_CHECK(context, !seq_state_differs(ahead->seq, lockstep->seq,
	    CM2_SCHEMA_COMPARED, &difference), "the sequencers differ at %s",
	    difference.path);
}

/* Execute what the rig's array has queued, and view its state. */
static void
observe_rig(seq_rig_t *rig, cm2_array_view_t *view)
{
	cm2_error_t error = { 0 };

	if (cm2_array_observe(rig->array, CM2_ARRAY_NOW, view, &error) !=
	    CM2_OK) {
		fprintf(stderr, "observe_rig: %s\n", error.message);
		abort();
	}
}

/* An element of a viewed array's state; any failure aborts. */
static uint64_t
read_element(const cm2_array_view_t *view, cm2_array_item_kind_t kind,
    uint32_t field, uint32_t chip, uint32_t row)
{
	cm2_array_item_t item = {
		.kind = kind, .field = field, .chip = chip, .row = row,
	};
	cm2_error_t error = { 0 };
	uint64_t value;

	if (cm2_array_read(view, &item, &value, &error) != CM2_OK) {
		fprintf(stderr, "read_element: %s\n", error.message);
		abort();
	}
	return (value);
}

/*
 * The oracle of the receive: the forward route bus that a last ejector
 * stage gives under a chip's cell addresses. Processor p takes the OR,
 * over the combining rows k whose cell address is p, of bit k of the
 * stage (manual 7.2: two rows delivering to one processor are ORed).
 */
static uint16_t
route_bus_of(const router_live_t *live, uint8_t last_stage)
{
	uint16_t bus = 0;

	for (uint32_t k = 0; k < COMBINING_ROWS; k++) {
		if ((last_stage >> k & 1) != 0)
			bus = (uint16_t)(bus |
			    1U << (live->cell_address[k] & 0xf));
	}
	return (bus);
}

/*
 * Work out what the receive's LOADAs must load on core's section, once
 * its LOADB has run, from the router the lockstep rig holds then. The
 * three ROUTEs without a snarf move the output into the last stage,
 * gated there by deliver-p, and change neither deliver-p nor a cell
 * address; the latching ROUTE then loads the last stage with deliver-p
 * as it finds it. The pair's router stays forward, since no random word
 * writes a router register.
 */
static void
expect_receive(test_context_t *context, seq_rig_t *lockstep, uint32_t core,
    receive_expected_t *expected)
{
	const router_state_t *state;
	cm2_array_view_t view;

	observe_rig(lockstep, &view);
	state = router_current(lockstep->net.router);
	for (uint32_t i = 0; i < SECTION_CHIPS; i++) {
		const router_live_t *live =
		    &state->chip[core * SECTION_CHIPS + i].live;
		uint8_t data_stage = (uint8_t)(live->output & live->deliver_p &
		    ((1U << COMBINING_ROWS) - 1));

		TEST_CHECK(context, !live->backward, "core %u chip %u: the "
		    "receive found the router backward", (unsigned int)core,
		    (unsigned int)i);
		expected->data_bus[i] = route_bus_of(live, data_stage);
		expected->present_bus[i] = route_bus_of(live, live->deliver_p);
	}
}

/*
 * One of the receive's reads, after its STORE, on core's section.
 * Every chip stored the same word run ahead as in lockstep. On each
 * chip whose WDS is 19, the even ones, B is the oracle's bus on both
 * rigs, and so is the stored word, since the STORE wrote the sum, which
 * is B. Counts the read; returns whether some chip delivered a 1.
 */
static bool
check_receive_read(test_context_t *context, seq_rig_t *ahead,
    seq_rig_t *lockstep, uint32_t core, const uint16_t *expected_bus,
    pair_coverage_t *coverage)
{
	const cm2_array_params_t *params = cm2_array_parameters(ahead->array);
	cm2_array_view_t view_a, view_l;
	uint32_t row;
	bool row_aliased, delivered = false;

	observe_rig(ahead, &view_a);
	observe_rig(lockstep, &view_l);

	/* The words the STORE wrote, at the row its MADDR lines name. */
	row = memory_row_index(params->memory_bits,
	    lockstep->last[core].fx.record.fields.maddr, &row_aliased);
	for (uint32_t i = 0; i < SECTION_CHIPS; i++) {
		uint32_t chip = core * SECTION_CHIPS + i;
		uint64_t stored_a = read_element(&view_a,
		    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, chip, row);
		uint64_t stored_l = read_element(&view_l,
		    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, chip, row);

		TEST_CHECK(context, stored_a == stored_l, "core %u chip %u: "
		    "the receive stored 0x%04llx run ahead, 0x%04llx in "
		    "lockstep", (unsigned int)core, (unsigned int)chip,
		    (unsigned long long)stored_a,
		    (unsigned long long)stored_l);
	}

	/* The even chips loaded B from the route bus and stored it. */
	for (uint32_t i = 0; i < SECTION_CHIPS; i += 2) {
		uint32_t chip = core * SECTION_CHIPS + i;
		uint64_t b_a = read_element(&view_a, CM2_ARRAY_ITEM_PLANE,
		    CM2_ARRAY_PLANE_B, chip, 0);
		uint64_t b_l = read_element(&view_l, CM2_ARRAY_ITEM_PLANE,
		    CM2_ARRAY_PLANE_B, chip, 0);
		uint64_t stored = read_element(&view_l,
		    CM2_ARRAY_ITEM_MEMORY, CM2_ARRAY_MEMORY_DATA, chip, row);

		TEST_CHECK(context, b_a == expected_bus[i] &&
		    b_l == expected_bus[i] && stored == expected_bus[i],
		    "core %u chip %u: the receive loaded B 0x%04llx run "
		    "ahead, 0x%04llx in lockstep, and stored 0x%04llx, from a "
		    "route bus of 0x%04x", (unsigned int)core,
		    (unsigned int)chip, (unsigned long long)b_a,
		    (unsigned long long)b_l, (unsigned long long)stored,
		    (unsigned int)expected_bus[i]);
		if (expected_bus[i] != 0)
			delivered = true;
	}

	coverage->bus_reads++;
	return (delivered);
}

/*
 * Follow the receive of each core the slot executed: work out the
 * expected buses after its LOADB and check each read after its STORE,
 * counting the data and present reads that delivered a 1. A core
 * starts at its LOADB, and a core that a trap or a halt diverts leaves
 * the receive for good, since nothing jumps back into it, so a STORE
 * the core reaches always follows its LOADB.
 */
static void
follow_receives(test_context_t *context, seq_rig_t *ahead,
    seq_rig_t *lockstep, const seq_slot_result_t *result,
    receive_expected_t *expected, pair_coverage_t *coverage)
{
	for (uint32_t x = 0; x < ahead->cores; x++) {
		/* The control store address, below bank bits UA<17:16>. */
		uint32_t word_address = result->address[x] & 0xffffu;
		receive_word_t word;

		if ((result->executed & (1u << x)) == 0 ||
		    word_address < RECEIVE_START ||
		    word_address >= RECEIVE_START + RECEIVE_WORDS)
			continue;
		word = (receive_word_t)(word_address - RECEIVE_START);
		if (word == RECEIVE_LOADB) {
			expect_receive(context, lockstep, x, &expected[x]);
		} else if (word == RECEIVE_DATA_STORE) {
			if (check_receive_read(context, ahead, lockstep, x,
			    expected[x].data_bus, coverage))
				coverage->nonzero_data_reads++;
		} else if (word == RECEIVE_PRESENT_STORE) {
			if (check_receive_read(context, ahead, lockstep, x,
			    expected[x].present_bus, coverage))
				coverage->nonzero_present_reads++;
		}
	}
}

/*
 * One trial: slots on both rigs until a slot does not run on, or
 * PAIR_SLOTS slots, each slot's result and records compared, then the
 * final machines.
 */
static void
pair_trial(test_context_t *context, uint32_t cores, pair_route_t route,
    uint64_t trial, bool router, pair_coverage_t *coverage)
{
	receive_expected_t expected[CM2_ARRAY_MAX_SECTIONS];
	seq_rig_t ahead, lockstep;
	seq_slot_result_t result_a, result_l;
	cm2_error_t error_a = { 0 }, error_l = { 0 };
	cm2_status_t status_a, status_l;
	uint8_t running_before;

	if (!pair_create(context, &ahead, &lockstep, cores, route, trial,
	    router))
		return;
	bzero(expected, sizeof(expected));
	for (uint32_t n = 0; n < PAIR_SLOTS; n++) {
		running_before = seq_running_mask(ahead.seq);
		status_a = seq_rig_slot(&ahead, &result_a, &error_a);
		status_l = seq_rig_slot(&lockstep, &result_l, &error_l);
		if (!TEST_REQUIRE_STATUS(context, status_a, CM2_OK, &error_a) ||
		    !TEST_REQUIRE_STATUS(context, status_l, CM2_OK, &error_l))
			break;
		TEST_CHECK(context, memcmp(&result_a, &result_l,
		    sizeof(result_a)) == 0, "%u cores, route %d, trial %llu, "
		    "slot %u: the slot results differ", (unsigned int)cores,
		    (int)route, (unsigned long long)trial, (unsigned int)n);
		compare_slot_records(context, &ahead, &lockstep, n);
		count_slot(coverage, &ahead, &result_a, running_before);
		if (result_a.outcome != SEQ_RAN)
			break;
		if (router)
			follow_receives(context, &ahead, &lockstep, &result_l,
			    expected, coverage);
	}
	compare_final(context, &ahead, &lockstep);
	if (router && cm2_array_run_state(ahead.array) != CM2_ARRAY_FAILED &&
	    seq_rig_exercised(&ahead, CM2_INFERENCE_ROUTER_PARITY_CUBE3, NULL))
		coverage->cube3_trials++;
	seq_rig_destroy(&ahead);
	seq_rig_destroy(&lockstep);
}

/*
 * The exit criterion of the scheduler: run-ahead and lockstep give
 * byte-equal effects, samples and array traces over random microcode on
 * one, two and four cores. The harness's set without seq-run-ahead has
 * nothing to pair.
 */
static void
test_run_ahead_pair(test_context_t *context)
{
	static const uint32_t core_counts[] = { 1, 2, 4 };
	pair_coverage_t coverage;

	if (!cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_SEQ_RUN_AHEAD))
		return;
	bzero(&coverage, sizeof(coverage));
	for (size_t c = 0; c < CM2_NITEMS(core_counts); c++) {
		for (int route = 0; route < ROUTE_COUNT; route++) {
			if (core_counts[c] == 1 && route != ROUTE_ALONE)
				continue;
			for (uint64_t trial = 0; trial < PAIR_TRIALS; trial++)
				pair_trial(context, core_counts[c],
				    (pair_route_t)route, trial, false,
				    &coverage);
		}
	}
	TEST_CHECK(context, coverage.committed > 1000, "the pair committed "
	    "%lu slots", coverage.committed);
	TEST_CHECK(context, coverage.array_stops > 0, "no slot met an array "
	    "stop");
	TEST_CHECK(context, coverage.start_stops > 0, "no slot stopped at "
	    "its start");
	TEST_CHECK(context, coverage.halts > 0, "no slot halted a core");
	TEST_CHECK(context, coverage.samples[0] > 0, "no read-data sample");
	TEST_CHECK(context, coverage.samples[1] > 0, "no error sample");
	TEST_CHECK(context, coverage.samples[2] > 0, "no global sample");
}

/*
 * The router pair: run-ahead and lockstep agree, router state and the
 * ejector's stages included, over random microcode steered towards
 * ROUTEs the model runs, on a busy modeled router, whose ROUTEs shift
 * the stages and whose LOADAs with BSEL, which declare no stop, read the
 * route bus. Every core's next address is the receive, whose two reads
 * must load and store the oracle's bus on both rigs; the cores of the
 * even trials start cleanly, so most of them get there. Each core count
 * must commit ROUTEs of its own, make data and present reads that
 * deliver a 1, and run a ROUTE under a parity command with CUBE<3> set.
 */
static void
test_run_ahead_pair_router(test_context_t *context)
{
	static const uint32_t core_counts[] = { 1, 2, 4 };
	pair_coverage_t coverage;

	if (!cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_SEQ_RUN_AHEAD))
		return;
	for (size_t c = 0; c < CM2_NITEMS(core_counts); c++) {
		bzero(&coverage, sizeof(coverage));
		for (uint64_t trial = 0; trial < ROUTER_PAIR_TRIALS; trial++)
			pair_trial(context, core_counts[c], ROUTE_ALONE, trial,
			    true, &coverage);
		TEST_CHECK(context, coverage.committed > 500, "%u cores: the "
		    "router pair committed %lu slots",
		    (unsigned int)core_counts[c], coverage.committed);
		TEST_CHECK(context, coverage.routes >= ROUTER_PAIR_ROUTES,
		    "%u cores: the router pair ran %lu ROUTEs, fewer than %u",
		    (unsigned int)core_counts[c], coverage.routes,
		    (unsigned int)ROUTER_PAIR_ROUTES);
		TEST_CHECK(context, coverage.nonzero_data_reads >=
		    ROUTER_PAIR_RECEIVES && coverage.nonzero_present_reads >=
		    ROUTER_PAIR_RECEIVES, "%u cores: of the receives' %lu "
		    "reads of the route bus, %lu data and %lu present reads "
		    "delivered a 1, fewer than %u each",
		    (unsigned int)core_counts[c], coverage.bus_reads,
		    coverage.nonzero_data_reads, coverage.nonzero_present_reads,
		    (unsigned int)ROUTER_PAIR_RECEIVES);
		TEST_CHECK(context, coverage.cube3_trials > 0, "%u cores: no "
		    "trial ran a ROUTE under a parity command with CUBE<3> "
		    "set", (unsigned int)core_counts[c]);
	}
}

#define FIELD(name, value)	{ MICROWORD_FIELD_##name, (value) }
/*
 * Put a word whose fields are the arguments at addr of core, in a
 * restore of its own. Every word starts as test_seq_slot.c's do: CONT,
 * NO-BOUNDS, LIT-VERT NA and DP-DESTINATION NOP; the arguments override.
 */
#define PUT(rig, core, addr, ...)					\
	put_word((rig), (core), (addr),					\
	    (const seq_field_value_t[]){ __VA_ARGS__ },			\
	    sizeof((const seq_field_value_t[]){ __VA_ARGS__ }) /	\
	    sizeof(seq_field_value_t))
/* An unconditional jump: CJP with condition 0 inverted. */
#define JUMP(target)							\
	FIELD(SEQ_I, MICROWORD_SEQ_I_CJP), FIELD(INVT_BR, 1),		\
	FIELD(NA_SF, (target))
#define MAX_FIELDS	16

static void
put_word(seq_rig_t *rig, uint32_t core, uint16_t addr,
    const seq_field_value_t *fields, size_t n)
{
	seq_field_value_t all[MAX_FIELDS] = {
		FIELD(SEQ_I, MICROWORD_SEQ_I_CONT),
		FIELD(BOUND_CHK, MICROWORD_BOUND_CHK_NO_BOUNDS),
		FIELD(LIT_VERT, MICROWORD_LIT_VERT_NA),
		FIELD(DP_DESTINATION, MICROWORD_DP_DESTINATION_NOP),
	};
	size_t defaults = 4;
	cm2_microword_t raw;

	if (n > MAX_FIELDS - defaults)
		abort();
	memcpy(all + defaults, fields, n * sizeof(*fields));
	seq_word_build(&raw, all, defaults + n);
	seq_rig_put(rig, core, addr, &raw);
}

/* A rig of the case's fast paths with the array's text trace. */
static bool
open_rig(test_context_t *context, seq_rig_t *rig, uint32_t cores,
    bool strict, uint64_t microcycles)
{
	seq_rig_params_t params = {
		.fastpaths = context->fastpaths,
		.cores = cores,
		.microcycles = microcycles,
		.strict = strict,
		.trace = true,
	};
	cm2_error_t error = { 0 };

	return (TEST_REQUIRE_STATUS(context, seq_rig_create(rig, &params,
	    &error), CM2_OK, &error));
}

/* Core's registers with RUN set, RESET clear and the next word at addr. */
static seq_core_t
running_at(const seq_rig_t *rig, uint32_t core, uint16_t addr)
{
	seq_core_t registers = *seq_core(rig->seq, core);

	registers.ucsr0_written |= SEQ_UCSR0_RUN;
	registers.ucsr0_written &= ~SEQ_UCSR0_RESET;
	registers.reset_word_next = false;
	registers.next_address = addr;
	return (registers);
}

/* Start core at addr, in a restore of its own. */
static void
run_at(seq_rig_t *rig, uint32_t core, uint16_t addr)
{
	seq_core_t registers = running_at(rig, core, addr);

	seq_rig_set_core(rig, core, &registers);
}

/* The message of the stop the rig's sequencer raised, or "" for none. */
static const char *
raised_message(const seq_rig_t *rig)
{
	const char *text = seq_stop_text(rig->seq);

	return (text != NULL ? text : "");
}

/*
 * Plant error lines in entry entry of section's sense pipeline. On an
 * array whose section has clocked no bundle, entry 0 holds the bundle a
 * sample in the next cycle reads the error lines of, and entries 1 and 2
 * the two after it.
 */
static void
plant_error_lines(seq_rig_t *rig, uint32_t section, uint32_t entry,
    uint32_t lines)
{
	cm2_array_item_t item;
	cm2_error_t error = { 0 };

	bzero(&item, sizeof(item));
	item.kind = CM2_ARRAY_ITEM_PIPELINE;
	item.field = CM2_ARRAY_PIPELINE_OUTPUTS;
	item.section = section;
	item.entry = entry;
	if (cm2_array_restore(rig->array, &item,
	    CM2_ARRAY_OUTPUTS_PACK(0, lines, 0, 0, 0, 0), &error) != CM2_OK) {
		fprintf(stderr, "plant_error_lines: %s\n", error.message);
		abort();
	}
}

/*
 * Execute every bundle issued, as an observation does, so the trace
 * holds them all whatever seq-run-ahead left queued.
 */
static void
drain(seq_rig_t *rig)
{
	cm2_array_view_t view;
	cm2_error_t error = { 0 };

	if (cm2_array_observe(rig->array, CM2_ARRAY_NOW, &view, &error) !=
	    CM2_OK) {
		fprintf(stderr, "drain: %s\n", error.message);
		abort();
	}
}

/*
 * Observe the array, as a reader of the record must; then whether the
 * record holds the inference. A failed observe is a test failure, and
 * the record, which can no longer be read, is not.
 */
static bool
exercised(test_context_t *context, seq_rig_t *rig, cm2_inference_t inference)
{
	cm2_array_view_t view;
	cm2_error_t error = { 0 };

	if (!TEST_REQUIRE_STATUS(context, cm2_array_observe(rig->array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error))
		return (false);
	return (seq_rig_exercised(rig, inference, NULL));
}

/* Drain the array; then whether its trace holds text. */
static bool
trace_has(seq_rig_t *rig, const char *text)
{
	drain(rig);
	return (strstr(seq_rig_trace(rig), text) != NULL);
}

/* Drain the array; then how often its trace holds text. */
static size_t
trace_count(seq_rig_t *rig, const char *text)
{
	const char *at;
	size_t count = 0;

	drain(rig);
	for (at = strstr(seq_rig_trace(rig), text); at != NULL;
	    at = strstr(at + 1, text))
		count++;
	return (count);
}

/* Drain the array; then its stop reason, or "" while it runs. */
static const char *
array_stop_reason(seq_rig_t *rig)
{
	cm2_array_stop_info_t stop;
	cm2_array_view_t view;
	cm2_error_t error = { 0 };

	if (cm2_array_observe(rig->array, CM2_ARRAY_NOW, &view, &error) !=
	    CM2_OK || cm2_array_read_stop(&view, &stop, &error) != CM2_OK)
		return ("");
	return (stop.reason);
}

/*
 * The clocked mask: only the running cores execute, the result names
 * them with their addresses, and the bundle clocks only their sections.
 */
static void
test_clocked_mask(test_context_t *context)
{
	seq_slot_result_t result;
	cm2_error_t error = { 0 };
	seq_core_t registers;
	seq_rig_t rig;
	bool found;

	if (!open_rig(context, &rig, 4, false, CM2_BUDGET_UNLIMITED))
		return;
	PUT(&rig, 0, 0x100, FIELD(SEQ_I, MICROWORD_SEQ_I_CONT));
	PUT(&rig, 2, 0x200, JUMP(0x200));
	run_at(&rig, 0, 0x100);
	registers = running_at(&rig, 2, 0x200);
	registers.reset_word_next = true;
	seq_rig_set_core(&rig, 2, &registers);
	if (!TEST_REQUIRE_STATUS(context, seq_rig_slot(&rig, &result, &error),
	    CM2_OK, &error))
		goto out;
	TEST_CHECK(context, result.outcome == SEQ_RAN && result.executed ==
	    0x5 && rig.last_cores == 0x5, "cores 0 and 2 execute: executed "
	    "0x%x", (unsigned int)result.executed);
	TEST_CHECK(context, result.address[0] == 0x100 && result.address[1] ==
	    0 && result.address[2] == 0 && result.address[3] == 0,
	    "the executed addresses: 0x%x, 0x%x",
	    (unsigned int)result.address[0], (unsigned int)result.address[2]);
	TEST_CHECK(context, result.reset_word == 0x4, "core 2 executed the "
	    "reset word: 0x%x", (unsigned int)result.reset_word);
	TEST_CHECK(context, seq_core(rig.seq, 0)->next_address == 0x101,
	    "core 0 moved on");
	TEST_CHECK(context, result.end_tick > result.start_tick &&
	    rig.timing.next_start_tick == result.end_tick, "the slot is timed");
	TEST_CHECK(context, rig.budget.used[CM2_RESOURCE_MICROCYCLES] == 1,
	    "one microcycle charged");
	found = trace_has(&rig, "clocked=5 ");
	TEST_CHECK(context, found, "the bundle clocks sections 0 and 2:\n%s",
	    seq_rig_trace(&rig));
out:
	seq_rig_destroy(&rig);
}

/* With no core running a slot does nothing and says so. */
static void
test_halted(test_context_t *context)
{
	seq_slot_result_t result;
	cm2_error_t error = { 0 };
	uint64_t start, cycle;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 2, false, CM2_BUDGET_UNLIMITED))
		return;
	start = rig.timing.next_start_tick;
	cycle = cm2_array_next_cycle(rig.array);
	TEST_CHECK_STATUS(context, seq_rig_slot(&rig, &result, &error), CM2_OK,
	    &error);
	TEST_CHECK(context, result.outcome == SEQ_HALTED && result.cycle == 0 &&
	    result.start_tick == 0 && result.end_tick == 0 &&
	    result.executed == 0, "SEQ_HALTED, nothing else set");
	TEST_CHECK(context, rig.timing.next_start_tick == start &&
	    cm2_array_next_cycle(rig.array) == cycle &&
	    rig.budget.used[CM2_RESOURCE_MICROCYCLES] == 0 &&
	    rig.last_cores == 0, "no time, bundle, microcycle or commit");
	seq_rig_destroy(&rig);
}

/* A rig of one core looping at 0x100 on a word that touches no array. */
static bool
open_loop(test_context_t *context, seq_rig_t *rig, bool strict)
{
	if (!open_rig(context, rig, 1, strict, CM2_BUDGET_UNLIMITED))
		return (false);
	PUT(rig, 0, 0x100, JUMP(0x100));
	run_at(rig, 0, 0x100);
	return (true);
}

/*
 * The error latch's first two courses. A restore sets every mark, so
 * the first slot inspects the three bundles: with no line pending it
 * takes no sample, records nothing and clears the marks, and a bundle
 * that cannot raise an error sets none. With no mark set a slot makes
 * no array call at all, so a line planted behind the sequencer's back
 * is not seen.
 */
static void
test_error_latch_unmarked(test_context_t *context)
{
	seq_slot_result_t result;
	cm2_error_t error = { 0 };
	seq_rig_t rig;
	bool found;

	if (!open_loop(context, &rig, false))
		return;
	TEST_CHECK(context, seq_error_marks(rig.seq, 0) == SEQ_ERROR_MARKS,
	    "a restore sets every mark");
	if (!TEST_REQUIRE_STATUS(context, seq_rig_slot(&rig, &result, &error),
	    CM2_OK, &error))
		goto out;
	TEST_CHECK(context, rig.last[0].samples.taken == 0 &&
	    seq_error_marks(rig.seq, 0) == 0, "the inspection finds no line "
	    "pending: no sample, marks 0x%x", seq_error_marks(rig.seq, 0));
	found = trace_has(&rig, "expect sense section=0 error=");
	TEST_CHECK(context, !exercised(context, &rig,
	    CM2_INFERENCE_ERROR_SENSE_PATH) &&
	    !found, "the inspection records nothing:\n%s",
	    seq_rig_trace(&rig));

	plant_error_lines(&rig, 0, 0, 1);
	plant_error_lines(&rig, 0, 1, 1);
	plant_error_lines(&rig, 0, 2, 1);
	if (!TEST_REQUIRE_STATUS(context, seq_rig_slot(&rig, &result, &error),
	    CM2_OK, &error))
		goto out;
	found = trace_has(&rig, "expect sense section=0 error=");
	TEST_CHECK(context, rig.last[0].samples.taken == 0 && !found,
	    "no mark: no sample, whatever the array holds");
out:
	seq_rig_destroy(&rig);
}

/*
 * The third course: a mark set and a line pending in any of the three
 * bundles takes the error sample, which records error-sense-path and
 * latches the lines of the third-last bundle, those of entry 0 on a
 * fresh array. Under strict, the sample stops the slot at its start
 * with the stop in the array's record.
 */
static void
test_error_latch_pending(test_context_t *context)
{
	for (uint32_t entry = 0; entry < CM2_ARRAY_ERROR_LATENCY; entry++) {
		seq_slot_result_t result;
		cm2_error_t error = { 0 };
		seq_rig_t rig;

		if (!open_loop(context, &rig, false))
			return;
		plant_error_lines(&rig, 0, entry, 1);
		TEST_CHECK_STATUS(context, seq_rig_slot(&rig, &result, &error),
		    CM2_OK, &error);
		TEST_CHECK(context, (rig.last[0].samples.taken &
		    SEQ_SAMPLE_ERRORS) != 0 && rig.last[0].samples.cm_errors ==
		    (entry == 0 ? 1 : 0), "entry %u: the sample, lines 0x%x",
		    (unsigned int)entry,
		    (unsigned int)rig.last[0].samples.cm_errors);
		TEST_CHECK(context, exercised(context, &rig,
		    CM2_INFERENCE_ERROR_SENSE_PATH), "entry %u: the sample "
		    "records error-sense-path", (unsigned int)entry);
		seq_rig_destroy(&rig);
	}

}

static void
test_error_latch_strict(test_context_t *context)
{
	seq_slot_result_t result;
	cm2_error_t error = { 0 };
	seq_core_t before;
	uint64_t start;
	const char *reason;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 1, true, CM2_BUDGET_UNLIMITED))
		return;
	PUT(&rig, 0, 0x100, JUMP(0x100));
	run_at(&rig, 0, 0x100);
	/*
	 * The strict identity check stops an unknown store first, so the
	 * store is marked identified as a machine's known image would be.
	 */
	seq_core_store_identified(rig.seq, 0, &(seq_identified_t){ 0 });
	plant_error_lines(&rig, 0, 0, 1);
	before = *seq_core(rig.seq, 0);
	start = rig.timing.next_start_tick;
	TEST_CHECK_STATUS(context, seq_rig_slot(&rig, &result, &error), CM2_OK,
	    &error);
	TEST_CHECK(context, result.outcome == SEQ_STOPPED &&
	    result.executed == 0 && result.end_tick == start &&
	    rig.timing.next_start_tick == start, "strict: the sample stops "
	    "the slot at its start");
	reason = array_stop_reason(&rig);
	TEST_CHECK(context, seq_stop_record(rig.seq) == NULL &&
	    strcmp(reason, "strict-inference") == 0, "the stop is the "
	    "array's: %s", reason);
	TEST_CHECK(context, !seq_core_differs(&before, seq_core(rig.seq, 0),
	    NULL, CM2_SCHEMA_COMPARED, NULL) &&
	    rig.budget.used[CM2_RESOURCE_MICROCYCLES] == 0 &&
	    rig.last_cores == 0, "nothing committed or charged");
	TEST_CHECK_STATUS(context, seq_rig_slot(&rig, &result, &error),
	    CM2_ERR_INTERNAL, &error);
	seq_rig_destroy(&rig);
}

static void
restore_item(seq_rig_t *rig, cm2_array_item_kind_t kind, uint32_t field,
    uint64_t value)
{
	cm2_array_item_t item;
	cm2_error_t error = { 0 };

	bzero(&item, sizeof(item));
	item.kind = kind;
	item.field = field;
	if (cm2_array_restore(rig->array, &item, value, &error) != CM2_OK) {
		fprintf(stderr, "restore_item: %s\n", error.message);
		abort();
	}
}

/*
 * The error latch over a real error. Chip 0's row 0 holds check bits
 * with an uncorrectable syndrome (the zero word with E(0) XOR 0x03,
 * test_array_programs.c's BAD_WORD_0) and chip 0 reports errors, so a
 * LOADA of the row, in slot k, is marked may_raise_error and asserts
 * the section's error line in its bundle. The mark shifts through the
 * next three slots, each of which finds the line pending in the last
 * three bundles and samples; the sample of slot k + 3 reads bundle k's
 * lines and latches them. Slot k + 4 has no mark left and makes no
 * array call.
 */
static void
test_error_marks_shift(test_context_t *context)
{
	static const struct {
		uint8_t		marks;		/* after the slot */
		bool		sampled;
		uint8_t		lines;		/* the sample's value */
	} expect[] = {
		{ 0x1, false, 0 },	/* k: the restore's marks inspected */
		{ 0x2, true, 0 },	/* k + 1 reads bundle k - 2 */
		{ 0x4, true, 0 },	/* k + 2 reads bundle k - 1 */
		{ 0x0, true, 1 },	/* k + 3 reads bundle k */
		{ 0x0, false, 0 },	/* k + 4: no mark, no call */
	};
	seq_slot_result_t result;
	cm2_error_t error = { 0 };
	cm2_array_item_t row;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 1, false, CM2_BUDGET_UNLIMITED))
		return;
	PUT(&rig, 0, 0x100, FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADA));
	PUT(&rig, 0, 0x101, JUMP(0x101));
	run_at(&rig, 0, 0x100);
	bzero(&row, sizeof(row));
	row.kind = CM2_ARRAY_ITEM_MEMORY;
	row.field = CM2_ARRAY_MEMORY_CHECK;
	if (!TEST_REQUIRE_STATUS(context, cm2_array_restore(rig.array, &row,
	    0x0c, &error), CM2_OK, &error))
		goto out;
	restore_item(&rig, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_ERROR_ENABLE, 1);

	for (size_t k = 0; k < CM2_NITEMS(expect); k++) {
		const seq_samples_t *samples = &rig.last[0].samples;

		if (!TEST_REQUIRE_STATUS(context, seq_rig_slot(&rig, &result,
		    &error), CM2_OK, &error))
			break;
		TEST_CHECK(context, seq_error_marks(rig.seq, 0) ==
		    expect[k].marks, "slot k + %zu: marks 0x%x, expected 0x%x",
		    k, seq_error_marks(rig.seq, 0),
		    (unsigned int)expect[k].marks);
		TEST_CHECK(context, ((samples->taken & SEQ_SAMPLE_ERRORS) != 0)
		    == expect[k].sampled && samples->cm_errors ==
		    expect[k].lines, "slot k + %zu: sampled %d, lines 0x%x",
		    k, (samples->taken & SEQ_SAMPLE_ERRORS) != 0,
		    (unsigned int)samples->cm_errors);
	}
out:
	seq_rig_destroy(&rig);
}

/*
 * The error marks are schedule state, outside the sequencer's digest.
 *
 * The STORE at 0x100 writes one half of the memory bus (WE-CNTL
 * LO-ON-ODD) with the check bits of the whole bus, to row 0, and the
 * LOADA at 0x101 reads row 0. Until the STORE executes, the array cannot
 * tell whether it left the row's check word matching.
 *
 * Run-ahead issues the LOADA with the STORE still queued and marks it
 * may_raise_error. Lockstep has drained the STORE, which left the check
 * word matching (memory and bus are zero), and marks nothing. After the
 * LOADA's slot the marks differ and the sequencer digests are equal; the
 * next slot's inspection, which finds no line pending, clears the marks.
 */
static void
test_error_marks_schedule(test_context_t *context)
{
	static const struct {
		uint8_t		ahead;		/* the marks after the slot */
		uint8_t		lockstep;
	} expect[] = {
		{ 0x0, 0x0 },	/* the STORE: the restore's marks inspected */
		{ 0x1, 0x0 },	/* the LOADA, marked only behind the STORE */
		{ 0x0, 0x0 },	/* the loop: the mark inspected and cleared */
	};
	seq_rig_params_t params = {
		.cores = 1,
		.microcycles = CM2_BUDGET_UNLIMITED,
		.trace = true,
	};
	seq_rig_t ahead, lockstep;
	seq_rig_t *rigs[2] = { &ahead, &lockstep };
	seq_slot_result_t result_ahead, result_lockstep;
	cm2_schema_difference_t difference;
	cm2_error_t error = { 0 };

	if (!cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_SEQ_RUN_AHEAD))
		return;
	params.fastpaths = context->fastpaths;
	if (!TEST_REQUIRE_STATUS(context, seq_rig_create(&ahead, &params,
	    &error), CM2_OK, &error))
		return;
	params.fastpaths = cm2_fastpath_set_without(context->fastpaths,
	    CM2_FASTPATH_SEQ_RUN_AHEAD);
	if (!TEST_REQUIRE_STATUS(context, seq_rig_create(&lockstep, &params,
	    &error), CM2_OK, &error)) {
		seq_rig_destroy(&ahead);
		return;
	}
	for (size_t r = 0; r < CM2_NITEMS(rigs); r++) {
		PUT(rigs[r], 0, 0x100, FIELD(CM_OP_SF,
		    MICROWORD_CM_OP_SF_STORE), FIELD(WE_CNTL,
		    MICROWORD_WE_CNTL_LO_ON_ODD));
		PUT(rigs[r], 0, 0x101, FIELD(CM_OP_SF,
		    MICROWORD_CM_OP_SF_LOADA));
		PUT(rigs[r], 0, 0x102, JUMP(0x102));
		run_at(rigs[r], 0, 0x100);
	}

	for (size_t k = 0; k < CM2_NITEMS(expect); k++) {
		if (!TEST_REQUIRE_STATUS(context, seq_rig_slot(&ahead,
		    &result_ahead, &error), CM2_OK, &error) ||
		    !TEST_REQUIRE_STATUS(context, seq_rig_slot(&lockstep,
		    &result_lockstep, &error), CM2_OK, &error))
			break;
		TEST_CHECK(context, memcmp(&result_ahead, &result_lockstep,
		    sizeof(result_ahead)) == 0, "slot %zu: the slot results "
		    "differ", k);
		TEST_CHECK(context, seq_error_marks(ahead.seq, 0) ==
		    expect[k].ahead && seq_error_marks(lockstep.seq, 0) ==
		    expect[k].lockstep, "slot %zu: marks 0x%x and 0x%x, "
		    "expected 0x%x and 0x%x", k, seq_error_marks(ahead.seq, 0),
		    seq_error_marks(lockstep.seq, 0),
		    (unsigned int)expect[k].ahead,
		    (unsigned int)expect[k].lockstep);
		TEST_CHECK(context, !seq_state_differs(ahead.seq, lockstep.seq,
		    CM2_SCHEMA_COMPARED, &difference), "slot %zu: the "
		    "sequencers differ at %s", k, difference.path);
	}
	seq_rig_destroy(&ahead);
	seq_rig_destroy(&lockstep);
}

/*
 * The halt samples of a host write that clears RUN: one per stopped
 * core, in ascending order, each taken whatever an earlier one raised;
 * a nonzero sample records halted-section-unclocked, and under strict
 * the first stops the array.
 */
static void
test_halt_samples_host(test_context_t *context)
{
	for (int strict = 0; strict < 2; strict++) {
		seq_core_t registers[CM2_ARRAY_MAX_SECTIONS];
		const char *trace, *first, *second;
		const char *reason;
		seq_rig_t rig;
		bool stopped;

		if (!open_rig(context, &rig, 2, strict != 0,
		    CM2_BUDGET_UNLIMITED))
			return;
		PUT(&rig, 0, 0x100, JUMP(0x100));
		PUT(&rig, 1, 0x100, JUMP(0x100));
		seq_rig_restore_open(&rig);
		registers[0] = running_at(&rig, 0, 0x100);
		registers[1] = running_at(&rig, 1, 0x100);
		seq_rig_restore_core(&rig, 0, &registers[0]);
		seq_rig_restore_core(&rig, 1, &registers[1]);
		stopped = seq_rig_restore_close(&rig);
		TEST_CHECK(context, !stopped,
		    "running cores take no halt sample");
		rig.route.group[0] = 0x3;
		rig.route.group[1] = 0x3;
		plant_error_lines(&rig, 0, 0, 1);
		plant_error_lines(&rig, 1, 0, 1);

		registers[0].ucsr0_written &= ~SEQ_UCSR0_RUN;
		registers[1].ucsr0_written &= ~SEQ_UCSR0_RUN;
		stopped = seq_rig_host_write(&rig, 0x3, registers);
		TEST_CHECK(context, seq_running_mask(rig.seq) == 0 &&
		    seq_core(rig.seq, 0)->slots_running == 0 &&
		    seq_core(rig.seq, 1)->slots_running == 0, "both stop");
		trace = seq_rig_trace(&rig);
		first = strstr(trace, "expect sense section=0 halt=0x1");
		second = strstr(trace, "expect sense section=1 halt=0x1");
		TEST_CHECK(context, first != NULL && second != NULL &&
		    first < second, "both halt samples, in ascending order:\n%s",
		    trace);
		if (strict == 0) {
			TEST_CHECK(context, !stopped &&
			    exercised(context, &rig,
			    CM2_INFERENCE_HALTED_SECTION_UNCLOCKED),
			    "the samples record halted-section-unclocked");
		} else {
			reason = array_stop_reason(&rig);
			TEST_CHECK(context, stopped && strcmp(reason,
			    "strict-inference") == 0, "strict: the samples stop "
			    "the array: %s", reason);
		}
		seq_rig_destroy(&rig);
	}
}

/*
 * A slot that holds its core at a breakpoint takes the core's halt
 * sample at its end, with run-ahead as in lockstep; the held core runs
 * no further slot.
 */
static void
test_halt_samples_breakpoint(test_context_t *context)
{
	seq_slot_result_t result;
	cm2_error_t error = { 0 };
	seq_rig_t rig;
	bool found;

	if (!open_rig(context, &rig, 1, false, CM2_BUDGET_UNLIMITED))
		return;
	PUT(&rig, 0, 0x100, JUMP(0x101));
	PUT(&rig, 0, 0x101, FIELD(BREAKPOINT, 1), JUMP(0x101));
	run_at(&rig, 0, 0x100);
	plant_error_lines(&rig, 0, 2, 1);
	if (!TEST_REQUIRE_STATUS(context, seq_rig_slot(&rig, &result, &error),
	    CM2_OK, &error))
		goto out;
	TEST_CHECK(context, result.outcome == SEQ_RAN &&
	    seq_running_mask(rig.seq) == 0 &&
	    seq_core(rig.seq, 0)->breakpoint_held, "the slot holds the core");
	found = trace_has(&rig, "expect sense section=0 halt=0x1");
	TEST_CHECK(context, found, "the hold's halt sample sees the pending "
	    "line:\n%s", seq_rig_trace(&rig));
	TEST_CHECK_STATUS(context, seq_rig_slot(&rig, &result, &error), CM2_OK,
	    &error);
	TEST_CHECK(context, result.outcome == SEQ_HALTED &&
	    result.executed == 0, "a held core runs no slot");
out:
	seq_rig_destroy(&rig);
}

/* A restore that leaves a core halted takes its halt sample. */
static void
test_halt_samples_restore(test_context_t *context)
{
	const char *reason;
	seq_rig_t rig;
	bool stopped;

	if (!open_rig(context, &rig, 1, true, CM2_BUDGET_UNLIMITED))
		return;
	plant_error_lines(&rig, 0, 0, 1);
	seq_rig_restore_open(&rig);
	stopped = seq_rig_restore_close(&rig);
	reason = array_stop_reason(&rig);
	TEST_CHECK(context, stopped && strcmp(reason, "strict-inference") == 0,
	    "strict: the halted core's sample stops the array: %s", reason);
	seq_rig_destroy(&rig);
}

/*
 * A stop the decision pass finds ends the slot at its start: no sample,
 * no bundle, no time, no microcycle, nothing committed, the stop
 * recorded with the slot's cycle; no slot follows it.
 */
static void
test_stop_at_start(test_context_t *context)
{
	seq_slot_result_t result;
	cm2_error_t error = { 0 };
	const cm2_seq_stop_t *stop;
	seq_core_t before;
	uint64_t start, cycle;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 1, false, CM2_BUDGET_UNLIMITED))
		return;
	PUT(&rig, 0, 0x100, JUMP(0x101));
	/* The diagnostics register outside DIAGNOSTIC MODE stops. */
	PUT(&rig, 0, 0x101, FIELD(DBUS_SRC_SEL,
	    MICROWORD_DBUS_SRC_SEL_DIAGNOSTICS),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_SR));
	run_at(&rig, 0, 0x100);
	if (!TEST_REQUIRE_STATUS(context, seq_rig_slot(&rig, &result, &error),
	    CM2_OK, &error))
		goto out;
	before = *seq_core(rig.seq, 0);
	start = rig.timing.next_start_tick;
	cycle = cm2_array_next_cycle(rig.array);
	if (!TEST_REQUIRE_STATUS(context, seq_rig_slot(&rig, &result, &error),
	    CM2_OK, &error))
		goto out;
	stop = seq_stop_record(rig.seq);
	TEST_CHECK(context, result.outcome == SEQ_STOPPED &&
	    result.executed == 0 && result.cycle == cycle &&
	    result.start_tick == start && result.end_tick == start,
	    "the slot stops at its start");
	TEST_CHECK(context, stop != NULL && stop->cycle == cycle &&
	    stop->core == 0 && stop->address == 0x101 && stop->host == -1,
	    "the stop, with the slot's cycle");
	TEST_CHECK(context, rig.timing.next_start_tick == start &&
	    cm2_array_next_cycle(rig.array) == cycle &&
	    rig.budget.used[CM2_RESOURCE_MICROCYCLES] == 1 &&
	    !seq_core_differs(&before, seq_core(rig.seq, 0), NULL,
	    CM2_SCHEMA_COMPARED, NULL) && rig.last_cores == 0,
	    "no time, bundle, microcycle or commit");
	TEST_CHECK(context, cm2_array_run_state(rig.array) ==
	    CM2_ARRAY_RUNNING, "the array runs on");
	TEST_CHECK_STATUS(context, seq_rig_slot(&rig, &result, &error),
	    CM2_ERR_INTERNAL, &error);
out:
	seq_rig_destroy(&rig);
}

/*
 * Diagnostic mode through the scheduler: phase 1 asks the array's idle
 * test of each word's own record. A word that only clears the
 * performance monitor sends the array nothing, so it executes and marks
 * seq-diagnostic-mode; a word with a write enable stops the slot at its
 * start with diagnostic-mode.
 */
static void
test_diagnostic_mode(test_context_t *context)
{
	seq_slot_result_t result;
	cm2_error_t error = { 0 };
	const cm2_seq_stop_t *stop;
	seq_core_t registers;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 1, false, CM2_BUDGET_UNLIMITED))
		return;
	PUT(&rig, 0, 0x100, FIELD(ENC_FLD_A,
	    MICROWORD_ENC_FLD_A_CLEAR_PERFORMANCE_MONITOR));
	PUT(&rig, 0, 0x101, FIELD(WE_CNTL, MICROWORD_WE_CNTL_HI_LO));
	registers = running_at(&rig, 0, 0x100);
	registers.ucsr0_written |= SEQ_UCSR0_DIAGNOSTIC;
	seq_rig_set_core(&rig, 0, &registers);
	if (!TEST_REQUIRE_STATUS(context, seq_rig_slot(&rig, &result, &error),
	    CM2_OK, &error))
		goto out;
	TEST_CHECK(context, result.outcome == SEQ_RAN &&
	    (rig.last[0].fx.record.seq_marks &
	    CM2_SEQ_MARKS_SEQ_DIAGNOSTIC_MODE) != 0, "the monitor clear runs, "
	    "marked");
	if (!TEST_REQUIRE_STATUS(context, seq_rig_slot(&rig, &result, &error),
	    CM2_OK, &error))
		goto out;
	stop = seq_stop_record(rig.seq);
	TEST_CHECK(context, result.outcome == SEQ_STOPPED &&
	    result.executed == 0 && stop != NULL &&
	    stop->reason == CM2_SEQ_STOP_DIAGNOSTIC_MODE &&
	    stop->address == 0x101, "the write enable stops at its start");
out:
	seq_rig_destroy(&rig);
}

/*
 * A stop a core's computation finds reaches seq_stop_text() through the
 * scheduler with the message of the core that raised it: CRTN on an
 * empty stack. With core 0 jumping, core 1's return is the slot's stop;
 * with both returning, the lowest core's is.
 */
static void
test_computed_stop_message(test_context_t *context)
{
	seq_slot_result_t result;
	cm2_error_t error = { 0 };
	const cm2_seq_stop_t *stop;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 2, false, CM2_BUDGET_UNLIMITED))
		return;
	PUT(&rig, 0, 0x100, JUMP(0x100));
	PUT(&rig, 1, 0x200, FIELD(SEQ_I, MICROWORD_SEQ_I_CRTN),
	    FIELD(INVT_BR, 1));
	run_at(&rig, 0, 0x100);
	run_at(&rig, 1, 0x200);
	if (!TEST_REQUIRE_STATUS(context, seq_rig_slot(&rig, &result, &error),
	    CM2_OK, &error))
		goto out;
	stop = seq_stop_record(rig.seq);
	TEST_CHECK(context, result.outcome == SEQ_STOPPED && stop != NULL &&
	    stop->reason == CM2_SEQ_STOP_STACK_EMPTY && stop->core == 1 &&
	    stop->address == 0x200, "core 1's return stops the slot");
	TEST_CHECK(context, strcmp(raised_message(&rig), "sequencer 1 takes "
	    "the top of an empty stack at 0x00200") == 0,
	    "core 1's message is \"%s\"", raised_message(&rig));
	seq_rig_destroy(&rig);

	if (!open_rig(context, &rig, 2, false, CM2_BUDGET_UNLIMITED))
		return;
	PUT(&rig, 0, 0x100, FIELD(SEQ_I, MICROWORD_SEQ_I_CRTN),
	    FIELD(INVT_BR, 1));
	PUT(&rig, 1, 0x200, FIELD(SEQ_I, MICROWORD_SEQ_I_CRTN),
	    FIELD(INVT_BR, 1));
	run_at(&rig, 0, 0x100);
	run_at(&rig, 1, 0x200);
	if (!TEST_REQUIRE_STATUS(context, seq_rig_slot(&rig, &result, &error),
	    CM2_OK, &error))
		goto out;
	TEST_CHECK(context, strcmp(raised_message(&rig), "sequencer 0 takes "
	    "the top of an empty stack at 0x00100") == 0,
	    "the lowest core's message is \"%s\"", raised_message(&rig));
out:
	seq_rig_destroy(&rig);
}

/*
 * A bundle that stops the array (a ROUTE on the rig's unmodeled router)
 * is marked may_stop and drained at the end of its own slot, with
 * run-ahead as in lockstep: the slot committed, timed and charged, its
 * outcome a stop.
 */
static void
test_array_stop_after_commit(test_context_t *context)
{
	seq_slot_result_t result;
	cm2_error_t error = { 0 };
	size_t samples_before, samples_after;
	const char *reason;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 1, false, CM2_BUDGET_UNLIMITED))
		return;
	PUT(&rig, 0, 0x100, FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_ROUTE));
	PUT(&rig, 0, 0x101, FIELD(BREAKPOINT, 1));
	run_at(&rig, 0, 0x100);
	samples_before = trace_count(&rig, "halt=");
	if (!TEST_REQUIRE_STATUS(context, seq_rig_slot(&rig, &result, &error),
	    CM2_OK, &error))
		goto out;
	TEST_CHECK(context, result.outcome == SEQ_STOPPED &&
	    result.executed == 0x1 && result.end_tick > result.start_tick,
	    "the slot commits and stops");
	samples_after = trace_count(&rig, "halt=");
	TEST_CHECK(context, seq_core(rig.seq, 0)->breakpoint_held &&
	    samples_after == samples_before, "the slot holds its core, and "
	    "the drain's stop leaves out the halt sample");
	TEST_CHECK(context, seq_core(rig.seq, 0)->next_address == 0x101 &&
	    rig.budget.used[CM2_RESOURCE_MICROCYCLES] == 1 &&
	    rig.timing.next_start_tick == result.end_tick, "committed, timed "
	    "and charged");
	reason = array_stop_reason(&rig);
	TEST_CHECK(context, seq_stop_record(rig.seq) == NULL &&
	    strcmp(reason, "part-unmodeled") == 0, "the array's stop: %s",
	    reason);
out:
	seq_rig_destroy(&rig);
}

/*
 * Two members of one group whose FIFO lines would differ after the slot
 * stop it with gang-skew at its start, naming both members.
 */
static void
test_gang_skew(test_context_t *context)
{
	char message[CM2_MICROWORD_TEXT_MAX];
	seq_slot_result_t result;
	cm2_error_t error = { 0 };
	const cm2_seq_stop_t *stop;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 2, false, CM2_BUDGET_UNLIMITED))
		return;
	rig.route.group[0] = 0x3;
	rig.route.group[1] = 0x3;
	PUT(&rig, 0, 0x100, FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_OFIFO));
	PUT(&rig, 1, 0x100, JUMP(0x100));
	run_at(&rig, 0, 0x100);
	run_at(&rig, 1, 0x100);
	if (!TEST_REQUIRE_STATUS(context, seq_rig_slot(&rig, &result, &error),
	    CM2_OK, &error))
		goto out;
	stop = seq_stop_record(rig.seq);
	TEST_CHECK(context, result.outcome == SEQ_STOPPED &&
	    result.executed == 0 && stop != NULL &&
	    stop->reason == CM2_SEQ_STOP_GANG_SKEW && stop->skew.cores == 0x3 &&
	    stop->skew.first == 0 && stop->skew.other == 1,
	    "gang-skew at the slot's start");
	if (!TEST_REQUIRE(context, stop != NULL && stop->skew.line != NULL,
	    "the gang-skew names the line that differs"))
		goto out;
	(void)snprintf(message, sizeof(message), "sequencers 0x3 fall out of "
	    "step: %s is %u on sequencer 0 and %u on sequencer 1",
	    stop->skew.line, (unsigned int)stop->skew.first_value,
	    (unsigned int)stop->skew.other_value);
	TEST_CHECK(context, strcmp(raised_message(&rig), message) == 0,
	    "the message is \"%s\", not \"%s\"", raised_message(&rig), message);
out:
	seq_rig_destroy(&rig);
}

/*
 * The microcycle budget: each committed slot charges one, and the slot
 * that finds none left stops with budget at its start.
 */
static void
test_budget(test_context_t *context)
{
	seq_slot_result_t result;
	cm2_error_t error = { 0 };
	const cm2_seq_stop_t *stop;
	seq_rig_end_t end;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 1, false, 3))
		return;
	PUT(&rig, 0, 0x100, JUMP(0x100));
	run_at(&rig, 0, 0x100);
	if (!TEST_REQUIRE_STATUS(context, seq_rig_run(&rig, UINT64_MAX, &end,
	    &result, &error), CM2_OK, &error))
		goto out;
	stop = seq_stop_record(rig.seq);
	TEST_CHECK(context, end == SEQ_RIG_STOPPED && result.executed == 0 &&
	    rig.budget.used[CM2_RESOURCE_MICROCYCLES] == 3 && stop != NULL &&
	    stop->reason == CM2_SEQ_STOP_BUDGET, "three slots, then budget");
	TEST_CHECK(context, strcmp(raised_message(&rig), "the microcycle "
	    "limit of 3 is reached") == 0, "the message is \"%s\"",
	    raised_message(&rig));
out:
	seq_rig_destroy(&rig);
}

/*
 * The store identity: a running core's written store is identified
 * before its first slot, once per write. An unknown store draws one
 * warning naming its digest, kept once per digest and core; under strict
 * it stops the slot with unknown-control-store, before the budget is
 * checked, and stays unidentified.
 */
static void
test_store_identity(test_context_t *context)
{
	char message[CM2_MICROWORD_TEXT_MAX];
	char hex[CM2_SHA256_HEX_SIZE];
	seq_slot_result_t result;
	cm2_error_t error = { 0 };
	const cm2_warning_t *warning;
	cm2_sha256_digest_t digest;
	seq_memories_view_t mem;
	cm2_microword_t raw;
	seq_rig_t rig;

	if (!open_loop(context, &rig, false))
		return;
	TEST_CHECK(context, seq_store_dirty(seq_core_store(rig.seq, 0)),
	    "a written store is dirty");
	if (!TEST_REQUIRE_STATUS(context, seq_rig_slot(&rig, &result, &error),
	    CM2_OK, &error))
		goto out;
	warning = cm2_warning_log_entry(&rig.warnings, 0);
	TEST_CHECK(context, cm2_warning_log_count(&rig.warnings) == 1 &&
	    warning != NULL && warning->core == 0 && warning->cycle == 0 &&
	    strstr(warning->text, "not in the known-contents table") != NULL,
	    "one warning for the unknown store");
	TEST_CHECK(context, !seq_store_dirty(seq_core_store(rig.seq, 0)),
	    "the store is identified");

	/* The same contents written again: identified, not warned again. */
	seq_memories_view(rig.seq, 0, &mem);
	raw = mem.raw[0x100];
	seq_rig_put(&rig, 0, 0x100, &raw);
	TEST_CHECK_STATUS(context, seq_rig_slot(&rig, &result, &error), CM2_OK,
	    &error);
	TEST_CHECK(context, cm2_warning_log_count(&rig.warnings) == 1 &&
	    !seq_store_dirty(seq_core_store(rig.seq, 0)), "the same digest "
	    "is not warned twice");

	/* Other contents: a warning of their own. */
	PUT(&rig, 0, 0x200, FIELD(BREAKPOINT, 1));
	TEST_CHECK_STATUS(context, seq_rig_slot(&rig, &result, &error), CM2_OK,
	    &error);
	TEST_CHECK(context, cm2_warning_log_count(&rig.warnings) == 2,
	    "a changed store is warned again");
	seq_rig_destroy(&rig);

	/* Strict: the stop, before the budget, store left dirty. */
	if (!open_rig(context, &rig, 1, true, 0))
		return;
	PUT(&rig, 0, 0x100, JUMP(0x100));
	run_at(&rig, 0, 0x100);
	TEST_CHECK_STATUS(context, seq_rig_slot(&rig, &result, &error), CM2_OK,
	    &error);
	TEST_CHECK(context, result.outcome == SEQ_STOPPED &&
	    seq_stop_record(rig.seq) != NULL && seq_stop_record(rig.seq)->reason
	    == CM2_SEQ_STOP_UNKNOWN_CONTROL_STORE &&
	    cm2_warning_log_count(&rig.warnings) == 0 &&
	    seq_store_dirty(seq_core_store(rig.seq, 0)), "strict: "
	    "unknown-control-store, no warning, the store unidentified");
	if (!TEST_REQUIRE_STATUS(context, seq_store_digest(seq_core_store(
	    rig.seq, 0), context->fastpaths, &digest, &error), CM2_OK, &error))
		goto out;
	cm2_sha256_format_hex(&digest, hex);
	(void)snprintf(message, sizeof(message), "sequencer 0 store %s: not "
	    "in the known-contents table", hex);
	TEST_CHECK(context, strcmp(raised_message(&rig), message) == 0,
	    "strict: the message is \"%s\", not \"%s\"", raised_message(&rig),
	    message);
out:
	seq_rig_destroy(&rig);
}

static const test_case_t cases[] = {
	TEST_CASE(test_run_ahead_pair),
	TEST_CASE(test_run_ahead_pair_router),
	TEST_CASE(test_clocked_mask),
	TEST_CASE(test_halted),
	TEST_CASE(test_error_latch_unmarked),
	TEST_CASE(test_error_latch_pending),
	TEST_CASE(test_error_latch_strict),
	TEST_CASE(test_error_marks_shift),
	TEST_CASE(test_error_marks_schedule),
	TEST_CASE(test_halt_samples_host),
	TEST_CASE(test_halt_samples_breakpoint),
	TEST_CASE(test_halt_samples_restore),
	TEST_CASE(test_stop_at_start),
	TEST_CASE(test_diagnostic_mode),
	TEST_CASE(test_computed_stop_message),
	TEST_CASE(test_array_stop_after_commit),
	TEST_CASE(test_gang_skew),
	TEST_CASE(test_budget),
	TEST_CASE(test_store_identity),
};

int
main(void)
{
	return (test_main("seq_sched", cases, CM2_NITEMS(cases)));
}

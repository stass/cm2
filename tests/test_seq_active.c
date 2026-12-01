/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Active skipping (src/seq/seq_skip_active.c) on the rig of
 * tests/support/seq_rig.c, through the loops of tests/support/seq_loops.c.
 *
 * Most cases run one program on a pair of runs: one with the case's fast
 * paths, seq-active-skip among them, which skips, and one with neither
 * skipping fast path, the reference, which steps every slot. At each
 * limit both runs must hold the same machine (seq_loops_differ()), and
 * every front-panel light's latch and lit-cycle total and each core's
 * run state must read the same. The harness's sets without
 * seq-active-skip have nothing to pair; there the off switch is checked:
 * no audit opens and no active summary is made.
 *
 * The cases follow the program of tests the sequencer's design gives for
 * active skipping: the base loop and each eligibility clause broken
 * alone, the evaluation's refusals, the bounds of an application and its
 * chunks, the summary's lifetime, gangs, the lights, and random active
 * loops against stepping.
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
#include <cm2/fastpath.h>
#include <cm2/microcode.h>

#include "array/array_tables.h"
#include "harness.h"
#include "seq/microword.h"
#include "seq/seq.h"
#include "seq/seq_skip.h"
#include "seq/seq_units.h"
#include "support/seq_fixture.h"
#include "support/seq_loops.h"
#include "support/seq_rig.h"

#define FIELD		SEQ_LOOPS_FIELD
#define PUT		SEQ_LOOPS_PUT
#define JUMP		SEQ_LOOPS_JUMP
#define BRANCH		SEQ_LOOPS_BRANCH
#define COUNT_UP	SEQ_LOOPS_COUNT_UP
#define HALT		FIELD(BREAKPOINT, 1)

#define HEAD		0x100	/* every loop's first word */
#define EXIT		0x180	/* a loop's exit, which halts */
#define A		39	/* the address register */
#define FIXED_ROW	0x173	/* the row the base loop's STORE writes */
#define FIRST_ROW	0x10	/* the address register's first value */
#define MARKED_ROW	0x3f0	/* a row no loop's A reaches */
#define ROUTINE		0x140	/* the routine the dispatch register holds */
#define BASE_SLOTS	8	/* the base loop's period */
#define LONG_LIMIT	UINT64_C(400000)	/* ticks: about 57 ms */
/* Rows enough that no address the loops reach is reduced. */
#define MEMORY_BITS	1024
#define CHIPS_MAX	(CM2_ARRAY_MAX_SECTIONS * SEQ_RIG_SECTION_CHIPS)
/* The lights' readings: every LIGHTS_STEP ticks past the strobe. */
#define LIGHTS_STEP	UINT64_C(1999)
#define LIGHTS_LIMIT	UINT64_C(60000)

/* A pair of runs of one program: skipping, and stepping every slot. */
typedef struct pair {
	seq_loops_run_t	skipping;
	seq_loops_run_t	stepping;
} pair_t;

/* What changes a pair's runs: their cores, budget and the skipper's trace. */
typedef struct pair_params {
	uint32_t	cores;
	uint64_t	microcycles;	/* 0: unlimited */
	bool		trace;		/* the skipping run's array trace */
} pair_params_t;

/* Whether the case's fast paths include active skipping. */
static bool
active_on(const test_context_t *context)
{
	return (cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_SEQ_ACTIVE_SKIP));
}

/* One run with fastpaths on a rig as params say, not strict. */
static bool
run_open(test_context_t *context, seq_loops_run_t *run,
    cm2_fastpath_set_t fastpaths, const pair_params_t *params, bool trace)
{
	seq_rig_params_t rig = {
		.fastpaths = fastpaths,
		.cores = params->cores,
		.microcycles = params->microcycles != 0 ? params->microcycles :
		    CM2_BUDGET_UNLIMITED,
		.trace = trace,
		.memory_bits = MEMORY_BITS,
	};
	cm2_error_t error = { 0 };

	return (TEST_REQUIRE_STATUS(context, seq_loops_open(run, &rig,
	    &error), CM2_OK, &error));
}

/*
 * Open the pair as params say and install program in both. False, with
 * nothing open, when the case's fast paths have no seq-active-skip to
 * pair. The skipping run keeps the case's seq-idle-skip, so that active
 * skipping runs alone in the sets without it and beside it in the
 * others.
 */
static bool
pair_open_with(test_context_t *context, pair_t *pair,
    const pair_params_t *params, const seq_loops_program_t *program)
{
	cm2_fastpath_set_t stepping;

	if (!active_on(context))
		return (false);
	stepping = cm2_fastpath_set_without(cm2_fastpath_set_without(
	    context->fastpaths, CM2_FASTPATH_SEQ_IDLE_SKIP),
	    CM2_FASTPATH_SEQ_ACTIVE_SKIP);
	if (!run_open(context, &pair->skipping, context->fastpaths, params,
	    params->trace))
		return (false);
	if (!run_open(context, &pair->stepping, stepping, params, false)) {
		seq_loops_close(&pair->skipping);
		return (false);
	}
	seq_loops_install(&pair->skipping, program);
	seq_loops_install(&pair->stepping, program);
	return (true);
}

/* Open the pair on cores, with no budget and no trace. */
static bool
pair_open(test_context_t *context, pair_t *pair, uint32_t cores,
    const seq_loops_program_t *program)
{
	const pair_params_t params = { .cores = cores };

	return (pair_open_with(context, pair, &params, program));
}

static void
pair_close(pair_t *pair)
{
	seq_loops_close(&pair->skipping);
	seq_loops_close(&pair->stepping);
}

/*
 * Every light's latch and lit-cycle total and each core's run state, as
 * the front panel reads them, of a run drained to its next cycle.
 */
typedef struct readings {
	cm2_light_reading_t	lights[CHIPS_MAX];
	uint32_t		chips;
	uint32_t		running;
} readings_t;

static bool
take_readings(test_context_t *context, seq_loops_run_t *run,
    readings_t *out)
{
	cm2_array_view_t view;
	cm2_error_t error = { 0 };

	bzero(out, sizeof(*out));
	out->chips = run->rig.cores * SEQ_RIG_SECTION_CHIPS;
	out->running = seq_running_mask(run->rig.seq);
	return (TEST_REQUIRE_STATUS(context, cm2_array_observe(run->rig.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error) &&
	    TEST_REQUIRE_STATUS(context, cm2_array_read_lights(&view, 0,
	    out->chips, out->lights, &error), CM2_OK, &error));
}

/* The first light or run state in which the pair's runs differ, or NULL. */
static const char *
readings_differ(test_context_t *context, pair_t *pair)
{
	static readings_t a, b;

	if (!take_readings(context, &pair->skipping, &a) ||
	    !take_readings(context, &pair->stepping, &b))
		return ("the readings");
	if (a.running != b.running)
		return ("the cores' run states");
	for (uint32_t c = 0; c < a.chips; c++) {
		if (a.lights[c].lit != b.lights[c].lit)
			return ("a light's latch");
		if (a.lights[c].lit_cycles != b.lights[c].lit_cycles)
			return ("a light's lit-cycle total");
	}
	return (NULL);
}

/*
 * Whether some core's error marks in the skipping run lack a mark the
 * stepping run holds, which would let a slot skip an error inspection
 * stepping makes: a skip enters the marks of the last bundles it
 * applies, as their issue would, and may hold marks stepping has
 * cleared, never fewer.
 */
static const char *
marks_narrower(const pair_t *pair)
{
	for (uint32_t x = 0; x < pair->skipping.rig.cores; x++) {
		if ((seq_error_marks(pair->stepping.rig.seq, x) &
		    ~seq_error_marks(pair->skipping.rig.seq, x)) != 0)
			return ("the error marks, narrower than stepping's");
	}
	return (NULL);
}

/*
 * Advance both runs to limit_tick and require the same end, the same
 * machine and the same readings, and error marks no narrower than
 * stepping's. Returns whether both advanced and agree.
 */
static bool
pair_advance(test_context_t *context, pair_t *pair, uint64_t limit_tick,
    const char *what)
{
	cm2_error_t error_a = { 0 }, error_b = { 0 };
	seq_rig_end_t end_a, end_b;
	const char *differs;

	if (!TEST_REQUIRE_STATUS(context, seq_loops_advance(&pair->skipping,
	    limit_tick, &end_a, &error_a), CM2_OK, &error_a) ||
	    !TEST_REQUIRE_STATUS(context, seq_loops_advance(&pair->stepping,
	    limit_tick, &end_b, &error_b), CM2_OK, &error_b))
		return (false);
	differs = seq_loops_differ(&pair->skipping, &pair->stepping);
	if (differs == NULL)
		differs = readings_differ(context, pair);
	if (differs == NULL)
		differs = marks_narrower(pair);
	return (TEST_REQUIRE(context, end_a == end_b && differs == NULL,
	    "%s, at tick %llu: the runs end %d and %d; they differ in %s",
	    what, (unsigned long long)limit_tick, (int)end_a, (int)end_b,
	    differs != NULL ? differs : "nothing"));
}

/* Advance the pair through limits, stopping at the first difference. */
static bool
pair_advance_through(test_context_t *context, pair_t *pair,
    const uint64_t *limits, size_t count, const char *what)
{
	for (size_t i = 0; i < count; i++) {
		if (!pair_advance(context, pair, limits[i], what))
			return (false);
	}
	return (true);
}

/* Whether a note begins with prefix. */
static bool
note_is(const char *note, const char *prefix)
{
	return (note != NULL && strncmp(note, prefix, strlen(prefix)) == 0);
}

/* Restore one element of a run's array. */
static void
restore(test_context_t *context, seq_loops_run_t *run,
    cm2_array_item_kind_t kind, uint32_t field, uint32_t chip, uint32_t row,
    uint64_t value)
{
	cm2_array_item_t item = {
		.kind = kind, .field = field, .chip = chip, .row = row,
	};
	cm2_error_t error = { 0 };

	TEST_CHECK_STATUS(context, cm2_array_restore(run->rig.array, &item,
	    value, &error), CM2_OK, &error);
}

/* Row row of chip holds data with clean check bits, in both runs. */
static void
pair_restore_row(test_context_t *context, pair_t *pair, uint32_t chip,
    uint32_t row, uint16_t data)
{
	seq_loops_run_t *runs[2] = { &pair->skipping, &pair->stepping };

	for (int r = 0; r < 2; r++) {
		restore(context, runs[r], CM2_ARRAY_ITEM_MEMORY,
		    CM2_ARRAY_MEMORY_DATA, chip, row, data);
		restore(context, runs[r], CM2_ARRAY_ITEM_MEMORY,
		    CM2_ARRAY_MEMORY_CHECK, chip, row, ecc_check_bits(data));
	}
}

/*
 * The base loop at HEAD of core: count the address register reg up,
 * compare it with bound and leave for EXIT when they are equal, LOADB and
 * LOADA the row reg addresses, address FIXED_ROW and STORE flag 7 there,
 * save the global line and jump back. Over memory, flags and latches
 * that hold zero, every pass after the first leaves the array as it
 * found it, and only the words at HEAD, HEAD + 1 and HEAD + 3 read reg.
 */
static void
base_loop_with(seq_loops_program_t *program, uint32_t core, uint32_t reg,
    uint32_t bound)
{
	PUT(program, core, HEAD, COUNT_UP(reg));
	PUT(program, core, HEAD + 1,
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32), FIELD(LIT, bound),
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_DA),
	    FIELD(DP_ALU, MICROWORD_DP_ALU_EXOR), FIELD(DP_A, reg),
	    FIELD(DP_DESTINATION, MICROWORD_DP_DESTINATION_NOP));
	PUT(program, core, HEAD + 2,
	    BRANCH(MICROWORD_BR_CNTL_ADDR_ZERO, 0, EXIT));
	PUT(program, core, HEAD + 3,
	    FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_ZA),
	    FIELD(DP_ALU, MICROWORD_DP_ALU_OR), FIELD(DP_A, reg),
	    FIELD(DP_DESTINATION, MICROWORD_DP_DESTINATION_NOP),
	    FIELD(LD_MADDR, MICROWORD_LD_MADDR_MADDR),
	    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADB));
	PUT(program, core, HEAD + 4,
	    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADA));
	PUT(program, core, HEAD + 5,
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_20),
	    FIELD(LIT_20_SF, FIXED_ROW),
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_DZ),
	    FIELD(DP_ALU, MICROWORD_DP_ALU_ADD),
	    FIELD(LD_MADDR, MICROWORD_LD_MADDR_MADDR));
	PUT(program, core, HEAD + 6,
	    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_STORE), FIELD(FLAG, 7),
	    FIELD(WE_CNTL, MICROWORD_WE_CNTL_HI_LO),
	    FIELD(CLK_CNTL, MICROWORD_CLK_CNTL_7_TICK));
	PUT(program, core, HEAD + 7,
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_SAVE_GLOBAL), JUMP(HEAD));
	PUT(program, core, EXIT, HALT);
}

/* The base loop on core 0, started at HEAD with A at FIRST_ROW. */
static void
base_program(seq_loops_program_t *program, uint32_t passes)
{
	seq_core_t *registers;

	bzero(program, sizeof(*program));
	base_loop_with(program, 0, A, FIRST_ROW + passes);
	registers = seq_loops_start(program, 0, HEAD);
	registers->reg[A] = FIRST_ROW;
}

/*
 * The base loop becomes an active summary with A varying and is skipped
 * as stepping runs it, five slots of each period computed (the count and
 * the compare, which read A, and the LOADB, the LOADA and the word that
 * loads FIXED_ROW's lines, which run while MADDR holds A's row). The
 * period in which A reaches row 0x100 fails at its LOADB, slot 3: the
 * row is in FIXED_ROW's page of 256 rows, so its record does not open a
 * page as the observed record did, and the effects differ. The period at
 * the bound fails at its compare, slot 1, whose status the observed slot
 * did not latch, and the run halts at EXIT as stepping's does.
 */
static void
test_base_loop(test_context_t *context)
{
	static const uint64_t limits[] = {
		100, 1000, 5555, 20000, LONG_LIMIT,
	};
	seq_loops_program_t program;
	const seq_loops_tally_t *tally;
	const seq_loops_seen_t *seen;
	pair_t pair;

	base_program(&program, 900);
	if (!pair_open(context, &pair, 1, &program))
		return;
	if (!pair_advance_through(context, &pair, limits, CM2_NITEMS(limits),
	    "the base loop"))
		goto out;
	tally = &pair.skipping.tally;
	TEST_CHECK(context, tally->active_periods > 700 &&
	    tally->skipped_slots == BASE_SLOTS * tally->active_periods &&
	    tally->computed == 5 * tally->active_periods, "the base loop is "
	    "skipped, 5 slots of 8 computed: %llu periods, %llu slots, %llu "
	    "computed", (unsigned long long)tally->active_periods,
	    (unsigned long long)tally->skipped_slots,
	    (unsigned long long)tally->computed);
	seen = seq_loops_seen(tally, "evaluation: a computed slot has other "
	    "effects");
	TEST_CHECK(context, seen != NULL && seen->slot == 3, "the period "
	    "that reaches FIXED_ROW's page fails at its LOADB: %s",
	    seen != NULL ? "at another slot" : "never refused so");
	TEST_CHECK(context, note_is(tally->last_application_refused,
	    "evaluation: a computed slot leaves its core otherwise") &&
	    tally->last_refused_slot == 1 &&
	    seq_running_mask(pair.skipping.rig.seq) == 0, "the bound's period "
	    "fails at its compare and the run halts: %s at slot %u",
	    tally->last_application_refused != NULL ?
	    tally->last_application_refused : "nothing",
	    (unsigned int)tally->last_refused_slot);
out:
	pair_close(&pair);
}

/*
 * The off switch: without seq-active-skip no audit opens, so no slot of
 * the base loop is logged under one, and no active summary is made; the
 * log ends at the loop's first active bundle, as idle skipping's does.
 */
static void
test_off_switch(test_context_t *context)
{
	const pair_params_t params = { .cores = 1 };
	seq_loops_program_t program;
	seq_slot_result_t result;
	seq_loops_run_t run;
	cm2_error_t error = { 0 };
	bool audited = false;

	if (active_on(context) || !cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_SEQ_IDLE_SKIP))
		return;
	base_program(&program, 400);
	if (!run_open(context, &run, context->fastpaths, &params, false))
		return;
	seq_loops_install(&run, &program);
	for (int s = 0; s < 400 * BASE_SLOTS && seq_running_mask(run.rig.seq);
	    s++) {
		if (!TEST_REQUIRE_STATUS(context, seq_loops_step(&run, &result,
		    &error), CM2_OK, &error))
			break;
		audited = audited || seq_skip_auditing(run.rig.seq) ||
		    seq_skipper(run.rig.seq)->phase == SEQ_SKIP_ACTIVE;
	}
	TEST_CHECK(context, !audited && run.tally.active_periods == 0 &&
	    note_is(run.tally.last_refused, "effects: a slot had an effect "
	    "besides its bundle, or an active bundle"), "no audit and no "
	    "active summary: %s", run.tally.last_refused != NULL ?
	    run.tally.last_refused : "nothing refused");
	seq_loops_close(&run);
}

/* A clause of the eligibility broken alone, by one word of the loop. */
typedef struct clause_case {
	const char	*what;
	void		(*breaks)(seq_loops_program_t *program);
	const char	*expected;	/* the refusal's prefix */
} clause_case_t;

/*
 * Each of these puts a word over one of the base loop's: later words of
 * a program replace earlier ones at their address.
 */
static void
breaks_push(seq_loops_program_t *program)
{
	PUT(program, 0, HEAD + 4, FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADA),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_SR),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_OFIFO));
}

static void
breaks_scratch(seq_loops_program_t *program)
{
	PUT(program, 0, HEAD + 4, FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADA),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_SR),
	    FIELD(SRAM_W, MICROWORD_SRAM_W_WRITE));
}

static void
breaks_registers(seq_loops_program_t *program)
{
	PUT(program, 0, HEAD + 7, COUNT_UP(A + 1),
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_SAVE_GLOBAL), JUMP(HEAD));
}

/* RPCT to the next word decrements the 2910's counter every pass. */
static void
breaks_counter(seq_loops_program_t *program)
{
	PUT(program, 0, HEAD + 4, FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADA),
	    FIELD(SEQ_I, MICROWORD_SEQ_I_RPCT), FIELD(NA_SF, HEAD + 5));
	program->registers[0].counter = 50000;
}

static void
breaks_monitor(seq_loops_program_t *program)
{
	PUT(program, 0, HEAD + 4, FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADA),
	    FIELD(PERF_MON, MICROWORD_PERF_MON_STICKY_COUNT_REAL_TIME));
}

static void
breaks_latch_led(seq_loops_program_t *program)
{
	PUT(program, 0, HEAD + 6, FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_STORE),
	    FIELD(FLAG, 7), FIELD(WE_CNTL, MICROWORD_WE_CNTL_HI_LO),
	    FIELD(CLK_CNTL, MICROWORD_CLK_CNTL_7_TICK),
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_LATCH_LED));
}

/* Twenty-five more words after the save make a period of 33 slots. */
static void
breaks_length(seq_loops_program_t *program)
{
	PUT(program, 0, HEAD + 7,
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_SAVE_GLOBAL));
	for (uint16_t a = HEAD + 8; a < HEAD + 32; a++)
		PUT(program, 0, a, FIELD(SEQ_I, MICROWORD_SEQ_I_CONT));
	PUT(program, 0, HEAD + 32, JUMP(HEAD));
}

/* The STORE writes the row A addresses, a row not written before. */
static void
breaks_value(seq_loops_program_t *program)
{
	PUT(program, 0, HEAD + 5, FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_ZA),
	    FIELD(DP_ALU, MICROWORD_DP_ALU_OR), FIELD(DP_A, A),
	    FIELD(DP_DESTINATION, MICROWORD_DP_DESTINATION_NOP),
	    FIELD(LD_MADDR, MICROWORD_LD_MADDR_MADDR));
}

/*
 * Each clause broken alone refuses the base loop, naming the clause, and
 * the run still equals stepping. The STORE to a fresh row writes the
 * row A addresses, a row of chip 0 that holds alternate ones and that
 * no STORE wrote before, so every pass changes memory the audit
 * compares at its commit.
 */
static void
test_clauses(test_context_t *context)
{
	static const clause_case_t clauses[] = {
		{ "a push", breaks_push, "effects: a slot had an effect "
		    "besides its bundle and samples" },
		{ "a scratch write", breaks_scratch, "effects: a slot had an "
		    "effect besides its bundle and samples" },
		{ "two registers", breaks_registers, "environment: two "
		    "registers of one core changed" },
		{ "the 2910's counter", breaks_counter, "environment: a member "
		    "besides the varying register" },
		{ "the monitor", breaks_monitor, "performance monitor" },
		{ "LATCH-LED", breaks_latch_led, "owner" },
		{ "33 slots", breaks_length, "effects: no return to the head" },
		{ "a STORE to a fresh row", breaks_value, "changed: " },
	};
	static const uint64_t limits[] = { 1000, 4000, 16000, 64000 };
	const uint32_t passes = 600;
	seq_loops_program_t program;
	const seq_loops_tally_t *tally;
	pair_t pair;

	for (size_t i = 0; i < CM2_NITEMS(clauses); i++) {
		base_program(&program, passes);
		clauses[i].breaks(&program);
		if (!pair_open(context, &pair, 1, &program))
			return;
		if (clauses[i].breaks == breaks_value) {
			for (uint32_t row = FIRST_ROW; row <= FIRST_ROW +
			    passes; row++)
				pair_restore_row(context, &pair, 0, row,
				    0x5555);
		}
		(void)pair_advance_through(context, &pair, limits,
		    CM2_NITEMS(limits), clauses[i].what);
		tally = &pair.skipping.tally;
		TEST_CHECK(context, tally->active_periods == 0 &&
		    note_is(tally->last_refused, clauses[i].expected),
		    "%s: refused by %s, not %s (%llu active periods)",
		    clauses[i].what, tally->last_refused != NULL ?
		    tally->last_refused : "nothing", clauses[i].expected,
		    (unsigned long long)tally->active_periods);
		pair_close(&pair);
	}
}

/*
 * The base loop with a call after its save: the word at HEAD + 7 calls
 * through the dispatch register, which holds ROUTINE, carrying WCS-SP-4
 * with marked; the routine returns to HEAD + 8, which jumps back. The
 * call pops no FIFO, so with the mark the loop differs from the base
 * loop's shape only in the start of a macroinstruction.
 */
static void
called_program(seq_loops_program_t *program, uint32_t passes, bool marked)
{
	base_program(program, passes);
	PUT(program, 0, HEAD + 7,
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_SAVE_GLOBAL),
	    FIELD(SEQ_I, MICROWORD_SEQ_I_CJS), FIELD(INVT_BR, 1),
	    FIELD(BR_BUS_SRC_SEL, MICROWORD_BR_BUS_SRC_SEL_DISPATCH),
	    FIELD(WCS_SP_4, marked ? 1 : 0));
	PUT(program, 0, ROUTINE, FIELD(SEQ_I, MICROWORD_SEQ_I_CRTN),
	    FIELD(INVT_BR, 1));
	PUT(program, 0, HEAD + 8, JUMP(HEAD));
	program->registers[0].dispatch = ROUTINE;
}

/*
 * Without the mark the called loop is skipped as the base loop is. With
 * it every pass starts a macroinstruction, an effect no skip passes: no
 * active period is applied, the refusal names the effect, and both runs
 * count one macroinstruction for each of the passes - 1 calls before
 * the bound's pass leaves for EXIT (seq_loops_differ() compares the
 * counts and the ring).
 */
static void
test_marked_call(test_context_t *context)
{
	static const uint64_t limits[] = { 1000, 4000, 16000, LONG_LIMIT };
	const uint32_t passes = 600;
	seq_loops_program_t program;
	const seq_observed_t *observed;
	const seq_loops_tally_t *tally;
	pair_t pair;

	for (int marked = 0; marked <= 1; marked++) {
		called_program(&program, passes, marked != 0);
		if (!pair_open(context, &pair, 1, &program))
			return;
		if (!pair_advance_through(context, &pair, limits,
		    CM2_NITEMS(limits), marked ? "the marked call" :
		    "the unmarked call"))
			goto next;
		tally = &pair.skipping.tally;
		observed = seq_core_observed(pair.skipping.rig.seq, 0);
		TEST_CHECK(context, seq_running_mask(pair.skipping.rig.seq) ==
		    0, "the called loop runs to EXIT");
		if (!marked) {
			TEST_CHECK(context, tally->active_periods > 0 &&
			    observed->macros == 0, "unmarked: %llu active "
			    "periods, %llu macroinstructions",
			    (unsigned long long)tally->active_periods,
			    (unsigned long long)observed->macros);
			goto next;
		}
		TEST_CHECK(context, tally->active_periods == 0 &&
		    note_is(tally->last_refused, "effects: a slot had an "
		    "effect besides its bundle and samples"), "marked: %llu "
		    "active periods, refused by %s",
		    (unsigned long long)tally->active_periods,
		    tally->last_refused != NULL ? tally->last_refused :
		    "nothing");
		TEST_CHECK(context, observed->macros == passes - 1 &&
		    observed->macro_code[(passes - 2) %
		    CM2_SEQ_MACROS_RECENT] == ROUTINE, "marked: %llu "
		    "macroinstructions, not %u",
		    (unsigned long long)observed->macros,
		    (unsigned int)(passes - 1));
next:
		pair_close(&pair);
	}
}

/*
 * An array trace sink attached to the skipping run refuses the audit at
 * each log's first slot, which ends the log's candidacy for an active
 * summary; the log ends at the loop's first active bundle, or at once
 * with seq-idle-skip off, naming the trace sink, and the run steps as
 * stepping does.
 */
static void
test_trace_sink(test_context_t *context)
{
	static const uint64_t limits[] = { 1000, 8000 };
	const pair_params_t params = { .cores = 1, .trace = true };
	const char *expected = "trace-sink";
	seq_loops_program_t program;
	const seq_loops_tally_t *tally;
	pair_t pair;

	base_program(&program, 400);
	if (!pair_open_with(context, &pair, &params, &program))
		return;
	(void)pair_advance_through(context, &pair, limits, CM2_NITEMS(limits),
	    "a trace sink");
	tally = &pair.skipping.tally;
	TEST_CHECK(context, tally->active_periods == 0 &&
	    note_is(tally->last_refused, expected), "refused by %s, not %s",
	    tally->last_refused != NULL ? tally->last_refused : "nothing",
	    expected);
	pair_close(&pair);
}

/*
 * The row match. Row FIRST_ROW + 300 of chip 0 holds ones: the period
 * whose LOADB reaches it fails at that slot, slot 3, refused by the row
 * match, and is stepped; the LOADB then loads the ones, and every later
 * log is refused by the audit until the latches hold zero again, as the
 * next pass's LOADB of a row of zeros leaves them.
 */
static void
test_row_match(test_context_t *context)
{
	static const uint64_t limits[] = { 1000, 8000, 32000 };
	seq_loops_program_t program;
	const seq_loops_tally_t *tally;
	const seq_loops_seen_t *seen;
	pair_t pair;

	base_program(&program, 600);
	if (!pair_open(context, &pair, 1, &program))
		return;
	pair_restore_row(context, &pair, 0, FIRST_ROW + 300, 0xffff);
	(void)pair_advance_through(context, &pair, limits, CM2_NITEMS(limits),
	    "the row match");
	tally = &pair.skipping.tally;
	seen = seq_loops_seen(tally, "evaluation: a record's row does not "
	    "match the observed one");
	TEST_CHECK(context, seen != NULL && seen->slot == 3 &&
	    tally->active_periods > 300, "the row's period is refused at its "
	    "LOADB, the rest skipped: %s, %llu periods", seen == NULL ?
	    "no row refusal" : seen->slot != 3 ? "at another slot" : "ok",
	    (unsigned long long)tally->active_periods);
	pair_close(&pair);
}

/* The written bit of row of core 0's section set, in both runs. */
static void
pair_restore_written(test_context_t *context, pair_t *pair, uint32_t row)
{
	seq_loops_run_t *runs[2] = { &pair->skipping, &pair->stepping };
	cm2_array_item_t item = {
		.kind = CM2_ARRAY_ITEM_WRITTEN,
		.field = CM2_ARRAY_WRITTEN_MEMORY, .section = 0, .row = row,
	};
	cm2_error_t error = { 0 };

	for (int r = 0; r < 2; r++)
		TEST_CHECK_STATUS(context, cm2_array_restore(runs[r]->rig.array,
		    &item, 1, &error), CM2_OK, &error);
}

/*
 * The STORE writes the row A addresses instead of FIXED_ROW; a word
 * after it loads FIXED_ROW's lines again, so that the period ends with
 * the lines it began with, and the save and jump move to HEAD + 8.
 */
static void
stores_at_a(seq_loops_program_t *program)
{
	PUT(program, 0, HEAD + 5, FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_ZA),
	    FIELD(DP_ALU, MICROWORD_DP_ALU_OR), FIELD(DP_A, A),
	    FIELD(DP_DESTINATION, MICROWORD_DP_DESTINATION_NOP),
	    FIELD(LD_MADDR, MICROWORD_LD_MADDR_MADDR));
	PUT(program, 0, HEAD + 7,
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_20),
	    FIELD(LIT_20_SF, FIXED_ROW),
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_DZ),
	    FIELD(DP_ALU, MICROWORD_DP_ALU_ADD),
	    FIELD(LD_MADDR, MICROWORD_LD_MADDR_MADDR));
	PUT(program, 0, HEAD + 8,
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_SAVE_GLOBAL), JUMP(HEAD));
}

/*
 * The row match over rows that move and are not zero: the rows A reaches
 * of chip 0 hold equal data with clean check bits, restored data first,
 * which sets each row's may-deviate bit. The first pass's LOADB and LOADA
 * load the data, and every later pass reads an equal row, so the loop
 * is skipped as over zeros, each LOADB's row accepted by the match. A
 * stays below FIXED_ROW, whose written bit the STORE sets, so that no
 * LOADB reaches a row the match must refuse.
 */
static void
test_moved_rows(test_context_t *context)
{
	static const uint64_t limits[] = { 1000, 8000, LONG_LIMIT };
	const uint32_t passes = 300;
	seq_loops_program_t program;
	const seq_loops_tally_t *tally;
	pair_t pair;

	base_program(&program, passes);
	if (!pair_open(context, &pair, 1, &program))
		return;
	for (uint32_t row = FIRST_ROW; row <= FIRST_ROW + passes; row++)
		pair_restore_row(context, &pair, 0, row, 0xa5c3);
	(void)pair_advance_through(context, &pair, limits, CM2_NITEMS(limits),
	    "rows of equal data");
	tally = &pair.skipping.tally;
	TEST_CHECK(context, tally->active_periods > passes / 2 &&
	    seq_loops_seen(tally, "evaluation: a record's row") == NULL,
	    "the loop is skipped over equal rows: %llu periods, last "
	    "refusal %s", (unsigned long long)tally->active_periods,
	    tally->last_application_refused != NULL ?
	    tally->last_application_refused : "none");
	pair_close(&pair);
}

/*
 * The write half of the row match: the STORE writes the row A addresses,
 * a row that moves each period, rows that hold zero and whose written
 * bit is set, so each STORE writes the data and check bits the row holds
 * and leaves the written bit set, and each STORE's row is accepted.
 * Seven of the period's nine slots are computed: the two that read A
 * and the five that run while MADDR holds A's row (stores_at_a()).
 */
static void
test_moved_store(test_context_t *context)
{
	static const uint64_t limits[] = { 1000, 8000, LONG_LIMIT };
	const uint32_t passes = 300;
	seq_loops_program_t program;
	const seq_loops_tally_t *tally;
	pair_t pair;

	base_program(&program, passes);
	stores_at_a(&program);
	if (!pair_open(context, &pair, 1, &program))
		return;
	for (uint32_t row = FIRST_ROW; row <= FIRST_ROW + passes; row++)
		pair_restore_written(context, &pair, row);
	(void)pair_advance_through(context, &pair, limits, CM2_NITEMS(limits),
	    "a STORE whose row moves");
	tally = &pair.skipping.tally;
	TEST_CHECK(context, tally->active_periods > passes / 2 &&
	    tally->skipped_slots == 9 * tally->active_periods &&
	    tally->computed == 7 * tally->active_periods,
	    "the loop is skipped, 7 slots of 9 computed: %llu periods, %llu "
	    "computed, last refusal %s",
	    (unsigned long long)tally->active_periods,
	    (unsigned long long)tally->computed,
	    tally->last_application_refused != NULL ?
	    tally->last_application_refused : "none");
	pair_close(&pair);
}

/*
 * The period's end lines: the word at HEAD + 5 loads MADDR with A's row
 * rounded down to a multiple of 16, and no STORE follows it. A period
 * whose A stays within a block of 16 rows ends with the lines it began
 * with and becomes a summary; the further period whose A enters the next
 * block computes the word again and ends with other lines, refused at
 * the period's last slot.
 */
static void
test_end_lines(test_context_t *context)
{
	static const uint64_t limits[] = { 1000, 8000, LONG_LIMIT };
	seq_loops_program_t program;
	const seq_loops_tally_t *tally;
	const seq_loops_seen_t *seen;
	pair_t pair;

	base_program(&program, 600);
	PUT(&program, 0, HEAD + 5,
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32), FIELD(LIT, 0xfff0),
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_DA),
	    FIELD(DP_ALU, MICROWORD_DP_ALU_AND), FIELD(DP_A, A),
	    FIELD(DP_DESTINATION, MICROWORD_DP_DESTINATION_NOP),
	    FIELD(LD_MADDR, MICROWORD_LD_MADDR_MADDR));
	PUT(&program, 0, HEAD + 6, FIELD(SEQ_I, MICROWORD_SEQ_I_CONT));
	if (!pair_open(context, &pair, 1, &program))
		return;
	(void)pair_advance_through(context, &pair, limits, CM2_NITEMS(limits),
	    "the end lines");
	tally = &pair.skipping.tally;
	seen = seq_loops_seen(tally, "evaluation: the period ends with other "
	    "MADDR lines");
	TEST_CHECK(context, tally->active_periods > 0 && seen != NULL &&
	    seen->slot == BASE_SLOTS - 1, "the period that enters the next "
	    "block is refused at its last slot: %llu periods, %s",
	    (unsigned long long)tally->active_periods, seen == NULL ?
	    "never refused so" : seen->slot != BASE_SLOTS - 1 ?
	    "at another slot" : "ok");
	pair_close(&pair);
}

/*
 * Step the skipping run alone until an active summary lives, slot by
 * slot, and the stepping run by as many slots. Returns whether one did
 * within the slots allowed.
 */
static bool
step_to_summary(test_context_t *context, pair_t *pair)
{
	seq_slot_result_t result;
	cm2_error_t error = { 0 };

	for (int s = 0; s < 8 * BASE_SLOTS; s++) {
		if (seq_skipper(pair->skipping.rig.seq)->phase ==
		    SEQ_SKIP_ACTIVE)
			return (true);
		if (!TEST_REQUIRE_STATUS(context, seq_loops_step(
		    &pair->skipping, &result, &error), CM2_OK, &error) ||
		    !TEST_REQUIRE_STATUS(context, seq_loops_step(
		    &pair->stepping, &result, &error), CM2_OK, &error))
			return (false);
	}
	return (TEST_REQUIRE(context, false, "no active summary was made"));
}

/*
 * A restore while a log runs closes the audit's window: the log's next
 * slot ends its candidacy for an active summary, naming no-window, and
 * the runs continue equal to stepping.
 */
static void
test_no_window(test_context_t *context)
{
	static const uint64_t limits[] = { 4000, 16000 };
	seq_loops_program_t program;
	seq_slot_result_t result;
	cm2_error_t error = { 0 };
	bool logging = false;
	pair_t pair;

	base_program(&program, 400);
	if (!pair_open(context, &pair, 1, &program))
		return;
	for (int s = 0; s < 8 * BASE_SLOTS && !logging; s++) {
		if (!TEST_REQUIRE_STATUS(context, seq_loops_step(
		    &pair.skipping, &result, &error), CM2_OK, &error) ||
		    !TEST_REQUIRE_STATUS(context, seq_loops_step(
		    &pair.stepping, &result, &error), CM2_OK, &error))
			goto out;
		logging = seq_skip_auditing(pair.skipping.rig.seq) &&
		    seq_skipper(pair.skipping.rig.seq)->summary.period > 0;
	}
	if (!TEST_REQUIRE(context, logging, "no log under an audit began"))
		goto out;
	restore(context, &pair.skipping, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_DATA, 0, MEMORY_BITS - 1, 1);
	restore(context, &pair.stepping, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_DATA, 0, MEMORY_BITS - 1, 1);
	(void)pair_advance_through(context, &pair, limits, CM2_NITEMS(limits),
	    "a restore while logging");
	TEST_CHECK(context, seq_loops_seen(&pair.skipping.tally,
	    "no-window") != NULL && pair.skipping.tally.active_periods > 0,
	    "the log is refused by no-window and later ones skip: %llu "
	    "periods", (unsigned long long)pair.skipping.tally.active_periods);
out:
	pair_close(&pair);
}

/*
 * The error marks after a skip. The loop's STORE gives way to a word
 * that addresses row MARKED_ROW, and its last word LOADAs that row,
 * which holds zero but whose may-deviate bit a restore of other data
 * set, so the LOADA's bundle may raise an error. A skip, which ends at
 * the head, must enter that mark as the bundle's issue would, so that
 * the slot after the skip inspects the error lines as stepping's does.
 * The pair reaches the summary with the mark already entered by the
 * observed period's LOADA, so the skipping run's marks are cleared
 * before the application: only the skip's own entry can put the mark
 * back. After one application the stepping run steps as many slots, and
 * the skipping run's marks must hold every mark stepping's do, of which
 * there is one.
 */
static void
test_error_marks(test_context_t *context)
{
	seq_loops_program_t program;
	seq_slot_result_t result;
	cm2_error_t error = { 0 };
	uint64_t periods = 0;
	pair_t pair;

	base_program(&program, 400);
	PUT(&program, 0, HEAD + 6,
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_20),
	    FIELD(LIT_20_SF, MARKED_ROW),
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_DZ),
	    FIELD(DP_ALU, MICROWORD_DP_ALU_ADD),
	    FIELD(LD_MADDR, MICROWORD_LD_MADDR_MADDR));
	PUT(&program, 0, HEAD + 7, FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADA),
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_SAVE_GLOBAL), JUMP(HEAD));
	if (!pair_open(context, &pair, 1, &program))
		return;
	pair_restore_row(context, &pair, 0, MARKED_ROW, 1);
	pair_restore_row(context, &pair, 0, MARKED_ROW, 0);
	if (!step_to_summary(context, &pair))
		goto out;
	seq_error_marks_clear(pair.skipping.rig.seq, 0);
	if (!TEST_REQUIRE_STATUS(context, seq_loops_skip(&pair.skipping, 4000,
	    &periods, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE(context, periods > 0, "the summary applied nothing"))
		goto out;
	for (uint64_t s = 0; s < periods * BASE_SLOTS; s++) {
		if (!TEST_REQUIRE_STATUS(context, seq_loops_step(&pair.stepping,
		    &result, &error), CM2_OK, &error))
			goto out;
	}
	TEST_CHECK(context, seq_error_marks(pair.stepping.rig.seq, 0) != 0 &&
	    marks_narrower(&pair) == NULL, "after %llu periods the marks are "
	    "0x%x skipping, 0x%x stepping", (unsigned long long)periods,
	    seq_error_marks(pair.skipping.rig.seq, 0),
	    seq_error_marks(pair.stepping.rig.seq, 0));
out:
	pair_close(&pair);
}

/* A host write of register 50 with value. */
static void
set_register_50(seq_core_t *registers, uint64_t value)
{
	registers->reg[50] = (uint32_t)value;
}

/* What happens between an active summary's making and its application. */
typedef enum between {
	BETWEEN_ADVANCE,	/* another advance begins */
	BETWEEN_HOST,		/* a host commit */
	BETWEEN_RESTORE,	/* a restore of one array element */
	BETWEEN_TRACE		/* a trace sink attached */
} between_t;

/* A trace sink's one required hook, which keeps nothing. */
static void
sink_begin(void *self, const cm2_array_t *array)
{
	(void)self;
	(void)array;
}

/*
 * The summary's lifetime. After each of these between its making and
 * its application, the application applies nothing, fails nothing and
 * names the check; the runs then continue equal to stepping, the log
 * reopening at the head. The trace sink stays attached through the
 * application, which is when the token's test sees it.
 */
static void
test_lifetime(test_context_t *context)
{
	static const struct {
		between_t	between;
		const char	*expected;
	} cases[] = {
		{ BETWEEN_ADVANCE, "advance: the summary was made in another "
		    "advance" },
		{ BETWEEN_HOST, "host: a host operation took place since the "
		    "log" },
		{ BETWEEN_RESTORE, "array: the audited window's token is not "
		    "valid" },
		{ BETWEEN_TRACE, "array: the audited window's token is not "
		    "valid" },
	};
	static const uint64_t limits[] = { 4000, 16000 };
	cm2_array_trace_sink_t sink = { .begin = sink_begin };
	seq_loops_program_t program;
	cm2_error_t error = { 0 };
	uint64_t periods;
	pair_t pair;

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		base_program(&program, 400);
		if (!pair_open(context, &pair, 1, &program))
			return;
		pair.skipping.rig.env.advance++;
		if (!step_to_summary(context, &pair))
			goto next;
		switch (cases[i].between) {
		case BETWEEN_ADVANCE:
			pair.skipping.rig.env.advance++;
			break;
		case BETWEEN_HOST:
			seq_loops_host_write(&pair.skipping, 0,
			    set_register_50, 0);
			seq_loops_host_write(&pair.stepping, 0,
			    set_register_50, 0);
			break;
		case BETWEEN_RESTORE:
			restore(context, &pair.skipping, CM2_ARRAY_ITEM_MEMORY,
			    CM2_ARRAY_MEMORY_DATA, 0, FIXED_ROW, 0);
			restore(context, &pair.stepping, CM2_ARRAY_ITEM_MEMORY,
			    CM2_ARRAY_MEMORY_DATA, 0, FIXED_ROW, 0);
			break;
		case BETWEEN_TRACE:
			TEST_CHECK_STATUS(context, cm2_array_trace_attach(
			    pair.skipping.rig.array, &sink, &error), CM2_OK,
			    &error);
			break;
		}
		TEST_CHECK_STATUS(context, seq_loops_skip(&pair.skipping,
		    limits[0], &periods, &error), CM2_OK, &error);
		if (cases[i].between == BETWEEN_TRACE)
			TEST_CHECK_STATUS(context, cm2_array_trace_detach(
			    pair.skipping.rig.array, &error), CM2_OK, &error);
		TEST_CHECK(context, periods == 0 &&
		    seq_failure(pair.skipping.rig.seq) == NULL &&
		    note_is(pair.skipping.tally.last_application_refused,
		    cases[i].expected), "case %zu: %llu periods, refused by "
		    "%s, not %s", i, (unsigned long long)periods,
		    pair.skipping.tally.last_application_refused != NULL ?
		    pair.skipping.tally.last_application_refused : "nothing",
		    cases[i].expected);
		if (pair_advance_through(context, &pair, limits,
		    CM2_NITEMS(limits), "after the lifetime's check"))
			TEST_CHECK(context, pair.skipping.tally.active_periods >
			    0, "case %zu: the loop is skipped afterwards", i);
next:
		pair_close(&pair);
	}
}

/*
 * The chunks: in one advance far ahead, every application applies
 * SEQ_ACTIVE_CHUNK periods but the last, which the loop's bound ends,
 * and exactly one period, logged, runs between two. The loop is the
 * base loop with its LOADB at FIXED_ROW, so that A reaches only the
 * compare and no period meets a page boundary (a NEW PAGE that differs
 * refuses the period that meets it).
 */
static void
test_chunks(test_context_t *context)
{
	const pair_params_t params = { .cores = 1 };
	seq_loops_program_t program;
	seq_slot_result_t result;
	seq_loops_run_t run;
	cm2_error_t error = { 0 };
	uint64_t periods, applications = 0, stepped = 0, short_runs = 0;
	uint64_t last_periods = 0;
	bool between_ok = true;

	if (!active_on(context))
		return;
	base_program(&program, 1500);
	PUT(&program, 0, HEAD + 3, FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_20),
	    FIELD(LIT_20_SF, FIXED_ROW),
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_DZ),
	    FIELD(DP_ALU, MICROWORD_DP_ALU_ADD),
	    FIELD(LD_MADDR, MICROWORD_LD_MADDR_MADDR),
	    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADB));
	if (!run_open(context, &run, context->fastpaths, &params, false))
		return;
	seq_loops_install(&run, &program);
	run.rig.env.advance++;
	while (seq_running_mask(run.rig.seq) != 0) {
		if (!TEST_REQUIRE_STATUS(context, seq_loops_skip(&run,
		    UINT64_MAX, &periods, &error), CM2_OK, &error))
			break;
		if (periods == 0) {
			if (!TEST_REQUIRE_STATUS(context, seq_loops_step(&run,
			    &result, &error), CM2_OK, &error))
				break;
			stepped++;
			continue;
		}
		if (applications > 0 && stepped != BASE_SLOTS)
			between_ok = false;
		if (last_periods != 0 && last_periods != SEQ_ACTIVE_CHUNK)
			short_runs++;
		last_periods = periods;
		applications++;
		stepped = 0;
	}
	TEST_CHECK(context, applications >= 5 && between_ok &&
	    short_runs == 0, "chunks of %d with one logged period between: "
	    "%llu applications, %llu short before the last", SEQ_ACTIVE_CHUNK,
	    (unsigned long long)applications,
	    (unsigned long long)short_runs);
	seq_loops_close(&run);
}

/*
 * The budget bounds an application: with a microcycle limit both runs
 * stop at the budget, inside what would otherwise be skipped, at the
 * same slot.
 */
static void
test_budget(test_context_t *context)
{
	static const uint64_t limits[] = { LONG_LIMIT };
	const pair_params_t params = { .cores = 1, .microcycles = 3001 };
	seq_loops_program_t program;
	pair_t pair;

	base_program(&program, 4000);
	if (!pair_open_with(context, &pair, &params, &program))
		return;
	if (pair_advance_through(context, &pair, limits, CM2_NITEMS(limits),
	    "the budget"))
		TEST_CHECK(context, pair.skipping.tally.active_periods > 0 &&
		    seq_stop_record(pair.skipping.rig.seq) != NULL,
		    "skipped up to the budget's stop: %llu periods",
		    (unsigned long long)pair.skipping.tally.active_periods);
	pair_close(&pair);
}

/* Group cores mask as one gang in both runs, every other core alone. */
static void
pair_gang(pair_t *pair, uint8_t mask)
{
	seq_rig_t *rigs[2] = { &pair->skipping.rig, &pair->stepping.rig };

	for (int r = 0; r < 2; r++) {
		for (uint32_t x = 0; x < rigs[r]->cores; x++)
			rigs[r]->route.group[x] = (mask & (1u << x)) != 0 ?
			    mask : (uint8_t)(1u << x);
	}
}

/*
 * Gangs of two: cores that vary the same register from different values,
 * cores that vary different registers, and a gang of two beside two
 * halted cores; each skipped as stepping runs it. Each core's bound lies
 * the same number of passes past its first value, so the gang leaves
 * its loop together.
 */
static void
test_gangs(test_context_t *context)
{
	static const uint64_t limits[] = { 2000, 20000, LONG_LIMIT };
	static const struct {
		const char	*what;
		uint32_t	cores;
		uint32_t	reg1;		/* core 1's address register */
		uint32_t	first1;		/* its first value */
	} gangs[] = {
		{ "one register", 2, A, FIRST_ROW + 64 },
		{ "two registers", 2, A + 2, FIRST_ROW + 9 },
		{ "beside two halted", 4, A, FIRST_ROW + 3 },
	};
	const uint32_t passes = 900;
	seq_loops_program_t program;
	seq_core_t *registers;
	pair_t pair;

	for (size_t g = 0; g < CM2_NITEMS(gangs); g++) {
		bzero(&program, sizeof(program));
		base_loop_with(&program, 0, A, FIRST_ROW + passes);
		base_loop_with(&program, 1, gangs[g].reg1,
		    gangs[g].first1 + passes);
		registers = seq_loops_start(&program, 0, HEAD);
		registers->reg[A] = FIRST_ROW;
		registers = seq_loops_start(&program, 1, HEAD);
		registers->reg[gangs[g].reg1] = gangs[g].first1;
		if (!pair_open(context, &pair, gangs[g].cores, &program))
			return;
		pair_gang(&pair, 0x3);
		if (pair_advance_through(context, &pair, limits,
		    CM2_NITEMS(limits), gangs[g].what))
			TEST_CHECK(context, pair.skipping.tally.active_periods >
			    passes / 2, "%s: skipped, %llu periods",
			    gangs[g].what, (unsigned long long)
			    pair.skipping.tally.active_periods);
		pair_close(&pair);
	}
}

/*
 * The lights. Chip 0's light is lit before the base loop runs; the loop
 * leaves through a strobe at its bound, a STORE with LATCH-LED that
 * latches flag 7, which holds zero, so the light goes out. The skip ends
 * before the strobe's period, the strobe is stepped, and every light's
 * latch and lit-cycle total, read before the skip, inside the skipped
 * stretch, at the strobe and after it, equal stepping's.
 */
static void
test_lights(test_context_t *context)
{
	seq_loops_program_t program;
	readings_t *after;
	pair_t pair;

	base_program(&program, 900);
	PUT(&program, 0, EXIT, FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_STORE),
	    FIELD(FLAG, 7), FIELD(WE_CNTL, MICROWORD_WE_CNTL_HI_LO),
	    FIELD(CLK_CNTL, MICROWORD_CLK_CNTL_7_TICK),
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_LATCH_LED));
	PUT(&program, 0, EXIT + 1, HALT);
	if (!pair_open(context, &pair, 1, &program))
		return;
	restore(context, &pair.skipping, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_LIGHT_LATCH, 0, 0, 1);
	restore(context, &pair.stepping, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_LIGHT_LATCH, 0, 0, 1);
	for (uint64_t limit = 60; limit < LIGHTS_LIMIT; limit += LIGHTS_STEP) {
		if (!pair_advance(context, &pair, limit, "the lights"))
			goto out;
	}
	after = malloc(sizeof(*after));
	if (!TEST_REQUIRE(context, after != NULL, "no memory for readings"))
		goto out;
	if (take_readings(context, &pair.skipping, after))
		TEST_CHECK(context, pair.skipping.tally.active_periods > 0 &&
		    after->running == 0 && !after->lights[0].lit &&
		    after->lights[0].lit_cycles > 0, "the loop before the "
		    "strobe is skipped, and the strobe puts out the light lit "
		    "for %llu cycles: %llu periods, running 0x%x, lit %d",
		    (unsigned long long)after->lights[0].lit_cycles,
		    (unsigned long long)pair.skipping.tally.active_periods,
		    (unsigned int)after->running, (int)after->lights[0].lit);
	free(after);
out:
	pair_close(&pair);
}

/*
 * Random active loops (the property test). A program is a loop at HEAD
 * of 1 to 24 words and a jump back, drawn from: counts of the address
 * registers A and A + 1 up or down, a compare of one with a bound and a
 * branch out on it, LOADB through MADDR loaded from a register or a
 * literal row, LOADA, LOADI of a literal, a literal row's MADDR load and
 * a STORE of flag 7, a save of the global line and idle words. Its exit
 * may strobe the lights, then loads A afresh and enters the loop again,
 * so the program runs to every limit. Before the loop the trial writes
 * random memory, in which some rows repeat the row before, and random
 * planes; between advances come host writes, restores of single
 * elements and a trace sink attached to the skipping run for one
 * advance.
 *
 * A quiet trial draws no compare, no count but A's, no MADDR load from
 * a register other than A, and stores only to FIXED_ROW, over memory and
 * planes that hold zero: every pass after the first leaves the array as
 * it found it, so the quiet trials must skip.
 */
#define ACTIVE_TRIALS		8	/* in the set of every fast path */
#define ACTIVE_TRIALS_OTHER	2	/* in each other set */
#define ACTIVE_ADVANCES		10
#define ACTIVE_WORDS_MAX	24
#define OUTER			0x80	/* the exit's re-entry */
#define ROWS			MEMORY_BITS

static bool
one_in(uint64_t *rng, uint32_t n)
{
	return (seq_fixture_random(rng) % n == 0);
}

static uint32_t
below(uint64_t *rng, uint32_t n)
{
	return ((uint32_t)(seq_fixture_random(rng) % n));
}

/* The kinds of a random loop's words. */
typedef enum loop_word {
	WORD_COUNT,
	WORD_COMPARE,
	WORD_LOADB_REGISTER,
	WORD_LOADB_LITERAL,
	WORD_LOADA,
	WORD_LOADI,
	WORD_STORE,
	WORD_SAVE_GLOBAL,
	WORD_IDLE,
	WORD_KINDS
} loop_word_t;

/* Put a word that loads MADDR with literal row and issues cm_op. */
static void
put_row_literal(seq_loops_program_t *program, uint32_t core,
    uint16_t address, uint32_t row, uint32_t cm_op)
{
	PUT(program, core, address, FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_20),
	    FIELD(LIT_20_SF, row),
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_DZ),
	    FIELD(DP_ALU, MICROWORD_DP_ALU_ADD),
	    FIELD(LD_MADDR, MICROWORD_LD_MADDR_MADDR),
	    FIELD(CM_OP_SF, cm_op));
}

/* Put the LOADB of the row reg addresses at address. */
static void
put_loadb_register(seq_loops_program_t *program, uint32_t core,
    uint16_t address, uint32_t reg)
{
	PUT(program, core, address, FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_ZA),
	    FIELD(DP_ALU, MICROWORD_DP_ALU_OR), FIELD(DP_A, reg),
	    FIELD(DP_DESTINATION, MICROWORD_DP_DESTINATION_NOP),
	    FIELD(LD_MADDR, MICROWORD_LD_MADDR_MADDR),
	    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADB));
}

/* Put row's MADDR load and a STORE of flag 7 at address and the next. */
static void
put_store(seq_loops_program_t *program, uint32_t core, uint16_t address,
    uint32_t row)
{
	put_row_literal(program, core, address, row, MICROWORD_CM_OP_SF_NOP);
	PUT(program, core, (uint16_t)(address + 1),
	    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_STORE), FIELD(FLAG, 7),
	    FIELD(WE_CNTL, MICROWORD_WE_CNTL_HI_LO),
	    FIELD(CLK_CNTL, MICROWORD_CLK_CNTL_7_TICK));
}

/*
 * Put a word of kind at *address, advancing it past the words put; a
 * kind of two words that does not fit before last puts an idle word.
 */
static void
put_loop_word(uint64_t *rng, seq_loops_program_t *program, uint32_t core,
    loop_word_t kind, uint16_t *address, uint16_t last)
{
	uint32_t reg = one_in(rng, 2) ? A : A + 1;
	uint16_t at = *address;
	bool two_words = kind == WORD_COMPARE || kind == WORD_STORE;

	if (two_words && at + 1 >= last)
		kind = WORD_IDLE;
	switch (kind) {
	case WORD_COUNT:
		if (one_in(rng, 2))
			PUT(program, core, at, COUNT_UP(reg));
		else
			PUT(program, core, at, SEQ_LOOPS_COUNT_DOWN(reg));
		break;
	case WORD_COMPARE:
		PUT(program, core, at,
		    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32),
		    FIELD(LIT, below(rng, ROWS)),
		    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
		    FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_DA),
		    FIELD(DP_ALU, MICROWORD_DP_ALU_EXOR), FIELD(DP_A, reg),
		    FIELD(DP_DESTINATION, MICROWORD_DP_DESTINATION_NOP));
		PUT(program, core, (uint16_t)(at + 1),
		    BRANCH(MICROWORD_BR_CNTL_ADDR_ZERO, below(rng, 2), EXIT));
		break;
	case WORD_LOADB_REGISTER:
		put_loadb_register(program, core, at, reg);
		break;
	case WORD_LOADB_LITERAL:
		put_row_literal(program, core, at, below(rng, ROWS),
		    MICROWORD_CM_OP_SF_LOADB);
		break;
	case WORD_LOADA:
		PUT(program, core, at,
		    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADA));
		break;
	case WORD_LOADI:
		PUT(program, core, at,
		    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADI),
		    FIELD(FLAG, below(rng, 16)), FIELD(ALU_SF, below(rng, 256)));
		break;
	case WORD_STORE:
		put_store(program, core, at, one_in(rng, 2) ? FIXED_ROW :
		    below(rng, ROWS));
		break;
	case WORD_SAVE_GLOBAL:
		PUT(program, core, at,
		    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_SAVE_GLOBAL));
		break;
	case WORD_IDLE:
	case WORD_KINDS:
		PUT(program, core, at, FIELD(SEQ_I, MICROWORD_SEQ_I_CONT));
		break;
	}
	*address = (uint16_t)(at + (two_words && kind != WORD_IDLE ? 2 : 1));
}

/* A quiet loop's word: one that leaves a quiet pass quiet. */
static void
put_quiet_word(uint64_t *rng, seq_loops_program_t *program, uint32_t core,
    uint16_t *address, uint16_t last)
{
	static const loop_word_t quiet_kinds[] = {
		WORD_LOADB_REGISTER, WORD_LOADA, WORD_STORE, WORD_SAVE_GLOBAL,
		WORD_IDLE,
	};
	loop_word_t kind = quiet_kinds[below(rng, CM2_NITEMS(quiet_kinds))];
	uint16_t at = *address;

	if (kind == WORD_STORE && at + 1 < last) {
		put_store(program, core, at, FIXED_ROW);
		*address = (uint16_t)(at + 2);
		return;
	}
	if (kind == WORD_LOADB_REGISTER)
		put_loadb_register(program, core, at, A);
	else if (kind == WORD_LOADA)
		PUT(program, core, at,
		    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADA));
	else if (kind == WORD_SAVE_GLOBAL)
		PUT(program, core, at,
		    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_SAVE_GLOBAL));
	else
		PUT(program, core, at, FIELD(SEQ_I, MICROWORD_SEQ_I_CONT));
	*address = (uint16_t)(at + 1);
}

/* A random active loop for core, as the property test describes. */
static void
random_active_program(uint64_t *rng, uint32_t core, bool quiet,
    seq_loops_program_t *program)
{
	uint16_t last = (uint16_t)(HEAD + 1 + below(rng, ACTIVE_WORDS_MAX));
	uint16_t address = HEAD;
	seq_core_t *registers;

	if (quiet)
		PUT(program, core, address++, COUNT_UP(A));
	while (address < last) {
		if (quiet)
			put_quiet_word(rng, program, core, &address, last);
		else
			put_loop_word(rng, program, core,
			    (loop_word_t)below(rng, WORD_KINDS), &address,
			    last);
	}
	PUT(program, core, address, JUMP(HEAD));
	if (!quiet && one_in(rng, 2))
		PUT(program, core, EXIT,
		    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_STORE), FIELD(FLAG, 7),
		    FIELD(WE_CNTL, MICROWORD_WE_CNTL_HI_LO),
		    FIELD(CLK_CNTL, MICROWORD_CLK_CNTL_7_TICK),
		    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_LATCH_LED),
		    JUMP(OUTER));
	else
		PUT(program, core, EXIT, JUMP(OUTER));
	PUT(program, core, OUTER, SEQ_LOOPS_LOAD(A, below(rng, ROWS)));
	PUT(program, core, OUTER + 1, JUMP(HEAD));
	registers = seq_loops_start(program, core, HEAD);
	registers->reg[A] = below(rng, ROWS);
	registers->reg[A + 1] = below(rng, ROWS);
}

/* Random memory and planes before the loop, the same in both runs. */
static void
random_array(test_context_t *context, pair_t *pair, uint64_t *rng)
{
	seq_loops_run_t *runs[2] = { &pair->skipping, &pair->stepping };
	uint32_t chips = pair->skipping.rig.cores * SEQ_RIG_SECTION_CHIPS;
	uint16_t data = 0;

	for (int n = 0; n < 128; n++) {
		uint32_t chip = below(rng, chips), row = below(rng, ROWS);

		if (!one_in(rng, 3))
			data = (uint16_t)seq_fixture_random(rng);
		pair_restore_row(context, pair, chip, row, data);
		if (row + 1 < ROWS && one_in(rng, 2))
			pair_restore_row(context, pair, chip, row + 1, data);
	}
	for (int n = 0; n < 16; n++) {
		uint32_t chip = below(rng, chips);
		uint32_t plane = below(rng, CM2_ARRAY_PLANE_FLAG3 + 1);
		uint16_t bits = (uint16_t)seq_fixture_random(rng);

		for (int r = 0; r < 2; r++)
			restore(context, runs[r], CM2_ARRAY_ITEM_PLANE, plane,
			    chip, 0, bits);
	}
}

/*
 * Host traffic between advances: a host write, a restore of one row of
 * memory, or a trace sink on the skipping run for the next advance. A
 * sink attached before is detached first.
 */
static void
active_traffic(test_context_t *context, pair_t *pair, uint64_t *rng,
    bool *traced)
{
	static const cm2_array_trace_sink_t sink = { .begin = sink_begin };
	uint32_t chips = pair->skipping.rig.cores * SEQ_RIG_SECTION_CHIPS;
	cm2_error_t error = { 0 };
	uint64_t value;

	if (*traced) {
		TEST_CHECK_STATUS(context, cm2_array_trace_detach(
		    pair->skipping.rig.array, &error), CM2_OK, &error);
		*traced = false;
	}
	switch (below(rng, 4)) {
	case 0:
		value = seq_fixture_random(rng);
		seq_loops_host_write(&pair->skipping, 0, set_register_50,
		    value);
		seq_loops_host_write(&pair->stepping, 0, set_register_50,
		    value);
		break;
	case 1:
		pair_restore_row(context, pair, below(rng, chips),
		    below(rng, ROWS), (uint16_t)seq_fixture_random(rng));
		break;
	case 2:
		if (cm2_array_run_state(pair->skipping.rig.array) !=
		    CM2_ARRAY_RUNNING)
			break;
		TEST_CHECK_STATUS(context, cm2_array_trace_attach(
		    pair->skipping.rig.array, &sink, &error), CM2_OK, &error);
		*traced = true;
		break;
	default:
		break;
	}
}

/*
 * One trial on cores, gang the cores grouped as one (0: none), quiet or
 * random; its active periods and refused applications add to *total. On
 * four cores, cores 2 and 3 stay halted.
 */
static void
active_trial(test_context_t *context, uint32_t cores, uint8_t gang,
    bool quiet, uint64_t seed, seq_loops_tally_t *total)
{
	seq_loops_program_t program;
	uint64_t rng = seed, limit = 0;
	bool traced = false;
	char what[80];
	pair_t pair;

	bzero(&program, sizeof(program));
	for (uint32_t x = 0; x < cores && x < 2; x++) {
		/* A gang's cores run one program. */
		uint64_t core_rng = (gang & (1u << x)) != 0 ? seed : seed + x;

		random_active_program(&core_rng, x, quiet, &program);
	}
	if (!pair_open(context, &pair, cores, &program))
		return;
	if (gang != 0)
		pair_gang(&pair, gang);
	if (!quiet)
		random_array(context, &pair, &rng);
	(void)snprintf(what, sizeof(what), "%u cores, gang 0x%x, %s, seed "
	    "0x%llx", (unsigned int)cores, (unsigned int)gang, quiet ?
	    "quiet" : "random", (unsigned long long)seed);
	for (uint32_t n = 0; n < ACTIVE_ADVANCES; n++) {
		limit += 1 + seq_fixture_random(&rng) %
		    (n % 3 == 2 ? 40000 : 4000);
		if (!pair_advance(context, &pair, limit, what))
			break;
		if (seq_running_mask(pair.skipping.rig.seq) == 0 ||
		    seq_stop_record(pair.skipping.rig.seq) != NULL)
			break;
		if (!quiet)
			active_traffic(context, &pair, &rng, &traced);
	}
	total->active_periods += pair.skipping.tally.active_periods;
	total->applications_refused += pair.skipping.tally.applications_refused;
	pair_close(&pair);
}

/*
 * The trials on one core, two cores apart, a gang of two, and a gang of
 * two beside two halted cores, random and quiet, fewer outside the set
 * of every fast path. The quiet ones must skip, so that the comparison
 * cannot pass by never skipping.
 */
static void
test_random_active_loops(test_context_t *context)
{
	uint64_t trials = cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default()) ? ACTIVE_TRIALS : ACTIVE_TRIALS_OTHER;
	seq_loops_tally_t random_total, quiet_total;

	if (!active_on(context))
		return;
	bzero(&random_total, sizeof(random_total));
	bzero(&quiet_total, sizeof(quiet_total));
	for (uint64_t trial = 0; trial < trials; trial++) {
		uint64_t seed = UINT64_C(0xa5a5c3c35a5a3c3d) * (trial + 1);

		for (int quiet = 0; quiet < 2; quiet++) {
			seq_loops_tally_t *total = quiet ? &quiet_total :
			    &random_total;

			active_trial(context, 1, 0, quiet, seed, total);
			active_trial(context, 2, 0, quiet, seed ^ 1, total);
			active_trial(context, 2, 0x3, quiet, seed ^ 2, total);
			active_trial(context, 4, 0x3, quiet, seed ^ 3, total);
		}
	}
	TEST_CHECK(context, quiet_total.active_periods > 0, "the quiet loops "
	    "are skipped: %llu periods",
	    (unsigned long long)quiet_total.active_periods);
	printf("random: %llu periods, %llu refused applications; quiet: "
	    "%llu periods\n", (unsigned long long)random_total.active_periods,
	    (unsigned long long)random_total.applications_refused,
	    (unsigned long long)quiet_total.active_periods);
}

static const test_case_t cases[] = {
	TEST_CASE(test_base_loop),
	TEST_CASE(test_off_switch),
	TEST_CASE(test_clauses),
	TEST_CASE(test_marked_call),
	TEST_CASE(test_trace_sink),
	TEST_CASE(test_row_match),
	TEST_CASE(test_moved_rows),
	TEST_CASE(test_moved_store),
	TEST_CASE(test_end_lines),
	TEST_CASE(test_no_window),
	TEST_CASE(test_error_marks),
	TEST_CASE(test_lifetime),
	TEST_CASE(test_chunks),
	TEST_CASE(test_budget),
	TEST_CASE(test_gangs),
	TEST_CASE(test_lights),
	TEST_CASE(test_random_active_loops),
};

int
main(void)
{
	return (test_main("seq_active", cases, CM2_NITEMS(cases)));
}

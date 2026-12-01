/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The machine-level engine pairs: run-ahead against lockstep, idle
 * skipping against stepping, active skipping against it off, the packed
 * array against the scalar one, and posted against synchronous
 * input-FIFO writes, each one script of host operations run on two
 * fresh machines through tests/support/machine_pairs.h and compared at
 * every access. Each pair runs on the 8,192-processor machine of one
 * sequencer and on machines of two and four sequencers driven through
 * FEBI unit 0 (pair_machines[]). The rig-level pairs, gangs of two and
 * four cores among them, are in test_seq_sched.c, test_seq_skip.c and
 * test_seq_active.c.
 *
 * The workloads and their random scripts are those of
 * tests/support/machine_scripts.h: the copy loop with random traffic and
 * resets, the core that pops nothing, random loop programs, the marked
 * dispatch loop, whose calls start macroinstructions whose counts and
 * codes the pairs compare, and, where a pair compares memory, the store
 * loop, which writes it; on machines of several sequencers with section
 * records that differ among a gang's members, resets that reach some
 * cores and not others, and R0 writes that regroup the sequencers
 * between operations.
 *
 * Every access is compared with a state digest whose array walk costs
 * about 2 ms on the 8,192-processor machine, and the reference array
 * engine steps a slot in about 40 us there; both grow with the
 * processors. The scripts are therefore sized by the fast-path set
 * (extent_t), full in the set of every fast path, short in the others,
 * and shorter still with timed runs kept brief where either machine of
 * a pair runs the scalar engine; and by the machine (pair_machine_t),
 * whose larger sizes run fewer and shorter scripts. The packed pair,
 * whose run B always runs the scalar engine, has an extent of its own.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <strings.h>

#include <cm2/fastpath.h>
#include <cm2/microcode.h>

#include "core/machine_sizes.h"
#include "seq/microword.h"
#include "seq/seq_port.h"
#include "support/machine_drive.h"
#include "support/machine_pairs.h"
#include "support/machine_scripts.h"
#include "support/seq_loops.h"
#include "harness.h"

#define FIELD		SEQ_LOOPS_FIELD
#define PUT		SEQ_LOOPS_PUT

/* A microcycle limit no script reaches. */
#define MICROCYCLES		UINT64_C(50000000)

/* The stop codes the pairs tell apart. */
#define BUDGET_STOP	CM2_STOP_CODE(CM2_STOP_SEQUENCER, CM2_SEQ_STOP_BUDGET)
#define GANG_SKEW_STOP	CM2_STOP_CODE(CM2_STOP_SEQUENCER,		\
			    CM2_SEQ_STOP_GANG_SKEW)

/*
 * More than the longest slot lasts at the test machine's 7 MHz, four
 * ticks to a CM clock period: the longest cycle, 14 ticks, raised by up
 * to 3 ticks to an LS edge, then an 8-tick refresh, 25 ticks of 35.7 ns,
 * about 893 ns (longest_slot_ticks(), src/core/timing.c). A closing run
 * of one slot more than the budget at this length is sure to reach it.
 */
#define SLOT_NS_MAX		1200u

/* How much a case runs in one fast-path set. */
typedef struct extent {
	int		trials;		/* scripts per workload */
	size_t		steps;		/* steps per script */
	size_t		fill_steps;	/* steps of a pop-nothing posting
					   script, to fill the FIFO */
	machine_script_extent_t runs;	/* the timed runs' lengths */
	uint64_t	budget;		/* a microcycle limit the scripts
					   reach */
	bool		memory;		/* compare memory at the end */
	/* Long enough that a case requires what its runs covered. */
	bool		full;
} extent_t;

/*
 * A machine the pairs run on. A larger machine runs at most trials
 * scripts per workload, of at most steps steps, where the extent runs
 * more, and compares memory only where memory says, since that walk
 * reads every row of every chip.
 */
typedef struct pair_machine {
	const char		*name;
	const cm2_partition_t	*partition;	/* NULL: 8,192 on one */
	int			 trials;	/* at most; 0: the extent's */
	size_t			 steps;		/* at most; 0: the extent's */
	bool			 memory;
} pair_machine_t;

static const cm2_partition_t partition_16k_2 = { 16384, 2 };
static const cm2_partition_t partition_32k_4 = { 32768, 4 };
static const cm2_partition_t partition_64k_4 = { 65536, 4 };

/*
 * The 8,192-processor machine of one sequencer first, whose scripts are
 * drawn first from each seed; then a gang of two, a gang of four of
 * 8,192 processors a section, and the 65,536-processor machine, whose
 * array costs eight times the first's per cycle.
 */
static const pair_machine_t pair_machines[] = {
	{ .name = "8,192/1", .partition = NULL, .memory = true },
	{ .name = "16,384/2", .partition = &partition_16k_2, .trials = 1,
	  .steps = 60, .memory = true },
	{ .name = "32,768/4", .partition = &partition_32k_4, .trials = 1,
	  .steps = 40, .memory = true },
	{ .name = "65,536/4", .partition = &partition_64k_4, .trials = 1,
	  .steps = 24 },
};

/*
 * The extent of a pair whose machines run the sets a and b: full where a
 * is the set of every fast path and both run the packed engine, fast
 * where both run it, reference where either runs the scalar engine.
 */
static extent_t
extent_for(cm2_fastpath_set_t a, cm2_fastpath_set_t b)
{
	static const extent_t full = { .trials = 2, .steps = 120,
	    .fill_steps = 700, .runs = { .run_ns = 50000,
	    .long_run_ns = 2000000 }, .budget = 20000, .memory = true,
	    .full = true };
	static const extent_t fast = { .trials = 1, .steps = 40,
	    .fill_steps = 40, .runs = { .run_ns = 50000,
	    .long_run_ns = 500000 }, .budget = 3000 };
	static const extent_t reference = { .trials = 1, .steps = 30,
	    .fill_steps = 30, .runs = { .run_ns = 10000,
	    .long_run_ns = 10000 }, .budget = 200 };
	bool packed = cm2_fastpath_enabled(a, CM2_FASTPATH_ARRAY_PACKED) &&
	    cm2_fastpath_enabled(b, CM2_FASTPATH_ARRAY_PACKED);

	if (packed && cm2_fastpath_set_equal(a, cm2_fastpath_set_default()))
		return (full);
	if (packed)
		return (fast);
	return (reference);
}

/*
 * The packed pair's extent, whatever the sets. Its run B runs the scalar
 * engine in every set, where extent_for() would give the reference
 * extent, which compares no memory and requires no coverage; this one
 * compares memory and requires the gangs' coverage in every set that
 * holds the packed engine, with runs kept short for the scalar engine.
 */
static const extent_t packed_pair_extent = { .trials = 1, .steps = 40,
    .fill_steps = 40, .runs = { .run_ns = 20000, .long_run_ns = 200000 },
    .budget = 1000, .memory = true, .full = true };

/* The extent on machine: no more trials and steps than it allows. */
static extent_t
extent_on(extent_t extent, const pair_machine_t *machine)
{
	if (machine->trials != 0 && extent.trials > machine->trials)
		extent.trials = machine->trials;
	if (machine->steps != 0 && extent.steps > machine->steps)
		extent.steps = machine->steps;
	if (machine->steps != 0 && extent.fill_steps > machine->steps)
		extent.fill_steps = machine->steps;
	extent.memory = extent.memory && machine->memory;
	return (extent);
}

/*
 * What a pair's runs did on one machine, or on every machine of several
 * sequencers, summed over its scripts but the budget's, and whether they
 * ran in the full extent.
 */
typedef struct coverage {
	bool		full;
	uint64_t	skipped;	/* periods skipped */
	uint64_t	active_skipped;	/* of them, active summaries' */
	/* Comparisons at which run A's, and run B's, held bundles queued. */
	uint64_t	queued_a;
	uint64_t	queued_b;
	unsigned int	skewed;		/* scripts ended in gang-skew */
	unsigned int	unstopped;	/* scripts that never stopped */
	uint64_t	macros;		/* macroinstructions run A began */
	uint64_t	posts;		/* writes posted */
	uint64_t	unposted;	/* pushes beyond the credit */
	unsigned int	posting_stops;	/* scripts ended in one */
} coverage_t;

static void
cover(coverage_t *coverage, const machine_pair_tally_t *tally)
{
	coverage->skipped += tally->skipped;
	coverage->active_skipped += tally->active_skipped;
	coverage->queued_a += tally->queued_compares_a;
	coverage->queued_b += tally->queued_compares_b;
	coverage->skewed += tally->stop_code == GANG_SKEW_STOP ? 1 : 0;
	coverage->unstopped += tally->stopped ? 0 : 1;
	coverage->macros += tally->macros;
	coverage->posts += tally->posts;
	coverage->unposted += tally->unposted;
	coverage->posting_stops += tally->posting_stop ? 1 : 0;
}

/*
 * Add a machine's coverage to the gangs' where it has several cores;
 * the gangs ran in the full extent if any of them did.
 */
static void
cover_gangs(coverage_t *gangs, const pair_machine_t *machine,
    const coverage_t *coverage)
{
	if (machine->partition == NULL)
		return;
	gangs->full = gangs->full || coverage->full;
	gangs->skewed += coverage->skewed;
	gangs->unstopped += coverage->unstopped;
	gangs->macros += coverage->macros;
	gangs->posts += coverage->posts;
	gangs->unposted += coverage->unposted;
}

/*
 * In the full extent, the scripts on the machines of several sequencers
 * that do not end at the budget must have ended in gang-skew at least
 * once, so that a regrouping joined cores out of step, and must have
 * run to their end without a stop at least once, so that not every
 * script ends early in a stop.
 */
static void
require_gangs_covered(test_context_t *context, const char *pair,
    const coverage_t *gangs)
{
	if (!gangs->full)
		return;
	TEST_CHECK(context, gangs->skewed > 0 && gangs->unstopped > 0, "%s "
	    "on gangs: %u scripts ended in gang-skew, %u never stopped",
	    pair, gangs->skewed, gangs->unstopped);
}

/*
 * The workloads of the pair of fastpath under extent: the store loop
 * only where the extent compares memory, which it writes for that
 * comparison, and the loops over rows that hold alike only for active
 * skipping, whose pair they give periods to skip.
 */
#define PAIR_WORKLOADS_MAX	6

static size_t
pair_workloads(const extent_t *extent, cm2_fastpath_t fastpath,
    machine_script_workload_t workloads[PAIR_WORKLOADS_MAX])
{
	size_t count = 0;

	workloads[count++] = MACHINE_SCRIPT_COPY;
	workloads[count++] = MACHINE_SCRIPT_POP_NOTHING;
	workloads[count++] = MACHINE_SCRIPT_LOOPS;
	workloads[count++] = MACHINE_SCRIPT_DISPATCH;
	if (extent->memory)
		workloads[count++] = MACHINE_SCRIPT_STORES;
	if (fastpath == CM2_FASTPATH_SEQ_ACTIVE_SKIP)
		workloads[count++] = MACHINE_SCRIPT_ACTIVE_LOOPS;
	return (count);
}

/*
 * A run in lockstep, its set without seq-run-ahead, must hold no queued
 * bundle where the pair compares it, which shows that the count tells
 * the paths apart.
 */
static void
require_lockstep_drained(test_context_t *context, const char *run,
    cm2_fastpath_set_t set, const pair_machine_t *machine, size_t w,
    uint64_t queued_compares)
{
	if (cm2_fastpath_enabled(set, CM2_FASTPATH_SEQ_RUN_AHEAD))
		return;
	TEST_CHECK(context, queued_compares == 0, "%s, workload %zu: run %s "
	    "in lockstep held bundles queued at %llu comparisons",
	    machine->name, w, run, (unsigned long long)queued_compares);
}

/*
 * Whether a workload's scripts can be made budget trials, which nothing
 * but their microcycle limit stops: not the random loops, whose program
 * may write its output FIFO, which on a parked core nobody reads, and
 * so stop with ofifo-overrun before any limit.
 */
static bool
has_budget_trial(machine_script_workload_t workload)
{
	return (workload != MACHINE_SCRIPT_LOOPS);
}

/*
 * The fast-path pair over every workload on machine: set against set
 * without fastpath, which set must hold, in the extent fixed, or where
 * fixed is NULL in the extent of the two sets. The store loop's first
 * trial compares memory at the end. A workload that has one ends in a
 * budget trial (machine_script_end_at_budget()), its limit reached at
 * the latest in a closing run longer than the limit's slots, so that
 * the budget's stop lands inside a run or a skip; the trial must end in
 * that stop and no other. Fills *coverage.
 */
static void
fastpath_pair_on(test_context_t *context, const pair_machine_t *machine,
    cm2_fastpath_t fastpath, const extent_t *fixed, uint64_t *rng,
    machine_script_t *script, coverage_t *coverage)
{
	cm2_fastpath_set_t without = cm2_fastpath_set_without(
	    context->fastpaths, fastpath);
	extent_t extent = extent_on(fixed != NULL ? *fixed :
	    extent_for(context->fastpaths, without), machine);
	machine_script_workload_t workloads[PAIR_WORKLOADS_MAX];
	size_t nworkloads = pair_workloads(&extent, fastpath, workloads);
	machine_pair_tally_t tally;
	const char *difference;
	char why[512];

	bzero(coverage, sizeof(*coverage));
	coverage->full = extent.full;
	for (size_t w = 0; w < nworkloads; w++) {
		int trials = extent.trials +
		    (has_budget_trial(workloads[w]) ? 1 : 0);
		/*
		 * The dispatch loop draws from a copy of the stream, so the
		 * other workloads draw the same scripts with it as without
		 * it, and keep the coverage their seeds were chosen for.
		 */
		uint64_t dispatch_rng = *rng;
		uint64_t *draws = workloads[w] == MACHINE_SCRIPT_DISPATCH ?
		    &dispatch_rng : rng;

		for (int trial = 0; trial < trials; trial++) {
			bool budget_trial = trial == extent.trials;
			bool memory = workloads[w] == MACHINE_SCRIPT_STORES &&
			    trial == 0;

			machine_script_build(draws, script, &extent.runs,
			    workloads[w], machine->partition, extent.steps,
			    MICROCYCLES, memory);
			if (budget_trial)
				machine_script_end_at_budget(script,
				    extent.budget,
				    (extent.budget + 1) * SLOT_NS_MAX);
			difference = machine_pair_run(&script->pair,
			    context->fastpaths, without, &tally, why,
			    sizeof(why));
			TEST_CHECK(context, difference == NULL, "%s against "
			    "it off on %s, workload %zu, trial %d: %s",
			    cm2_fastpath_info(fastpath)->name, machine->name,
			    w, trial, difference != NULL ? difference : "");
			TEST_CHECK(context, !budget_trial ||
			    tally.stop_code == BUDGET_STOP, "%s, workload "
			    "%zu: the budget's trial ended with stop code "
			    "0x%08x, not the budget's", machine->name, w,
			    tally.stop_code);
			require_lockstep_drained(context, "A",
			    context->fastpaths, machine, w,
			    tally.queued_compares_a);
			require_lockstep_drained(context, "B", without,
			    machine, w, tally.queued_compares_b);
			if (!budget_trial)
				cover(coverage, &tally);
		}
	}
}

/*
 * A run with run-ahead must have held queued bundles where the pair
 * compared it, on every machine and in every extent, the shortest
 * included: every machine runs the random loops and, on a gang, every
 * workload issues array instructions within its first steps, and
 * run-ahead leaves their bundles queued until the comparison's drain.
 */
static void
require_run_ahead_queued(test_context_t *context, const char *run,
    cm2_fastpath_set_t set, const pair_machine_t *machine,
    uint64_t queued)
{
	if (!cm2_fastpath_enabled(set, CM2_FASTPATH_SEQ_RUN_AHEAD))
		return;
	TEST_CHECK(context, queued > 0, "%s: run %s's run-ahead never held "
	    "queued bundles at a comparison", machine->name, run);
}

/*
 * In the full extent run A's cores started macroinstructions, in the
 * dispatch loop's calls, on the machine of one sequencer and on the
 * gangs together, so that the pair compared counts and codes that were
 * not all zero; a gang's one short script may start none.
 */
static void
require_macros(test_context_t *context, const char *where,
    const coverage_t *coverage)
{
	if (!coverage->full)
		return;
	TEST_CHECK(context, coverage->macros > 0, "%s: run A started no "
	    "macroinstruction", where);
}

/*
 * The fast-path pair on every machine, where the context's set holds
 * fastpath, in the extent fixed or, where it is NULL, the sets'. Each
 * machine's runs with run-ahead must have held queued bundles, run A
 * must have started macroinstructions (require_macros()), require
 * checks the rest of its coverage (NULL: nothing more), and the gangs'
 * coverage is required.
 */
static void
fastpath_pair(test_context_t *context, cm2_fastpath_t fastpath,
    uint64_t seed, const extent_t *fixed, void (*require)(test_context_t *,
    const pair_machine_t *, const coverage_t *))
{
	uint64_t rng = seed;
	machine_script_t *script;
	coverage_t coverage, gangs;

	if (!cm2_fastpath_enabled(context->fastpaths, fastpath))
		return;
	script = malloc(sizeof(*script));
	if (!TEST_REQUIRE(context, script != NULL, "no memory for a script"))
		return;
	bzero(&gangs, sizeof(gangs));
	for (size_t i = 0; i < CM2_NITEMS(pair_machines); i++) {
		const pair_machine_t *machine = &pair_machines[i];

		fastpath_pair_on(context, machine, fastpath, fixed, &rng,
		    script, &coverage);
		require_run_ahead_queued(context, "A", context->fastpaths,
		    machine, coverage.queued_a);
		require_run_ahead_queued(context, "B",
		    cm2_fastpath_set_without(context->fastpaths, fastpath),
		    machine, coverage.queued_b);
		if (machine->partition == NULL)
			require_macros(context, machine->name, &coverage);
		if (require != NULL)
			require(context, machine, &coverage);
		cover_gangs(&gangs, machine, &coverage);
	}
	require_gangs_covered(context, cm2_fastpath_info(fastpath)->name,
	    &gangs);
	require_macros(context, "the gangs", &gangs);
	free(script);
}

/* Run-ahead against lockstep (S5). */
static void
test_run_ahead_pair(test_context_t *context)
{
	fastpath_pair(context, CM2_FASTPATH_SEQ_RUN_AHEAD, 0x5eed1b4a11u,
	    NULL, NULL);
}

/*
 * Error marks the two paths keep differently, at the machine level: the
 * program of test_seq_sched.c's test_error_marks_schedule(), which pins
 * the marks themselves.
 *
 * Address 0 stores one half of the memory bus (WE-CNTL LO-ON-ODD) with
 * the check bits of the whole bus, to row 0, and address 1 loads row 0.
 * Until the store executes, the array cannot tell whether it left the
 * row's check word matching. Run-ahead issues the load with the store
 * still queued and marks it may_raise_error; lockstep has drained the
 * store, which left the check word matching, and marks nothing.
 *
 * The pair drains the array after every step, so the store and the load
 * share one step of three slots: the reset word the start pulse leaves
 * to run first (machine_drive.h), the store and the load. The step ends
 * with the paths' marks different and every other state equal, so the
 * pair must find no difference. On a machine of several sequencers
 * every core runs the program, as one gang.
 */
static void
test_run_ahead_error_marks(test_context_t *context)
{
	const machine_pair_step_t step = { .kind = MACHINE_PAIR_STEP,
	    .amount = 3 };
	machine_pair_script_t pair = { .steps = &step, .count = 1,
	    .microcycles = MICROCYCLES };
	machine_pair_tally_t tally;
	seq_loops_program_t program;
	cm2_fastpath_set_t without;
	const char *difference;
	char why[512];

	if (!cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_SEQ_RUN_AHEAD))
		return;
	without = cm2_fastpath_set_without(context->fastpaths,
	    CM2_FASTPATH_SEQ_RUN_AHEAD);
	bzero(&program, sizeof(program));
	PUT(&program, 0, 0, FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_STORE),
	    FIELD(WE_CNTL, MICROWORD_WE_CNTL_LO_ON_ODD));
	PUT(&program, 0, 1, FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADA));
	PUT(&program, 0, 2, SEQ_LOOPS_JUMP(2));
	pair.program = &program;
	for (size_t i = 0; i < CM2_NITEMS(pair_machines); i++) {
		pair.partition = pair_machines[i].partition;
		difference = machine_pair_run(&pair, context->fastpaths,
		    without, &tally, why, sizeof(why));
		TEST_CHECK(context, difference == NULL, "%s: %s",
		    pair_machines[i].name, difference != NULL ? difference :
		    "");
	}
}

/*
 * In the full extent run A skipped periods on every machine, on several
 * sequencers in a gang's wait and in the loops of cores apart.
 */
static void
require_skipped(test_context_t *context, const pair_machine_t *machine,
    const coverage_t *coverage)
{
	if (!coverage->full)
		return;
	TEST_CHECK(context, coverage->skipped > 0, "%s: idle skipping "
	    "skipped no period", machine->name);
}

/* Idle skipping against stepping (S6). */
static void
test_idle_skip_pair(test_context_t *context)
{
	fastpath_pair(context, CM2_FASTPATH_SEQ_IDLE_SKIP, 0x5eed1b4b22u,
	    NULL, require_skipped);
}

/*
 * In the full extent run A applied active periods on every machine: the
 * loops over rows that hold alike give it periods to skip.
 */
static void
require_active_skipped(test_context_t *context,
    const pair_machine_t *machine, const coverage_t *coverage)
{
	if (!coverage->full)
		return;
	TEST_CHECK(context, coverage->active_skipped > 0, "%s: active "
	    "skipping applied no period", machine->name);
}

/*
 * Active skipping against it off. Run B keeps the set's
 * seq-idle-skip, so that active skipping is compared alone in the set
 * without it and beside it in the others.
 */
static void
test_active_skip_pair(test_context_t *context)
{
	fastpath_pair(context, CM2_FASTPATH_SEQ_ACTIVE_SKIP, 0x5eed1b4e55u,
	    NULL, require_active_skipped);
}

/*
 * The packed array against the scalar one, at the machine level: the
 * bundles the sequencer issues, partial clocked masks and section
 * records that differ among a gang's members among them, and the memory
 * the store loop writes, in packed_pair_extent under every set.
 */
static void
test_packed_pair(test_context_t *context)
{
	fastpath_pair(context, CM2_FASTPATH_ARRAY_PACKED, 0x5eed1b4d44u,
	    &packed_pair_extent, NULL);
}

/*
 * The posting pair over the copy loop, the core that pops nothing and,
 * where the extent compares memory, the store loop, whose first trial
 * compares it, on machine; the pop-nothing scripts long enough to fill
 * its input FIFO where the machine allows. Fills *coverage.
 */
static void
posting_pair_on(test_context_t *context, const pair_machine_t *machine,
    uint64_t *rng, machine_script_t *script, coverage_t *coverage)
{
	extent_t extent = extent_on(extent_for(context->fastpaths,
	    context->fastpaths), machine);
	machine_script_workload_t workloads[3];
	size_t nworkloads = 0;
	machine_pair_tally_t tally;
	const char *difference;
	char why[512];

	workloads[nworkloads++] = MACHINE_SCRIPT_COPY;
	workloads[nworkloads++] = MACHINE_SCRIPT_POP_NOTHING;
	if (extent.memory)
		workloads[nworkloads++] = MACHINE_SCRIPT_STORES;
	bzero(coverage, sizeof(*coverage));
	coverage->full = extent.full;
	for (size_t w = 0; w < nworkloads; w++) {
		for (int trial = 0; trial < extent.trials; trial++) {
			machine_script_build(rng, script, &extent.runs,
			    workloads[w], machine->partition, workloads[w] ==
			    MACHINE_SCRIPT_POP_NOTHING ? extent.fill_steps :
			    extent.steps, MICROCYCLES, workloads[w] ==
			    MACHINE_SCRIPT_STORES && trial == 0);
			difference = machine_posting_pair_run(&script->pair,
			    context->fastpaths, &tally, why, sizeof(why));
			TEST_CHECK(context, difference == NULL, "posted "
			    "against synchronous on %s, workload %zu, trial "
			    "%d: %s", machine->name, w, trial,
			    difference != NULL ? difference : "");
			cover(coverage, &tally);
		}
	}
}

/*
 * Posted against synchronous input-FIFO writes, on every machine. In the
 * full extent run A must have posted writes on every machine, and sent
 * pushes beyond the credit synchronously on the machine of one sequencer,
 * once the pop-nothing core's FIFO filled, and on the gangs together, to
 * a core in reset: a gang runs one copy-loop script, too short to fill
 * a FIFO, whose pulses may happen to take no push.
 *
 * A posting stop needs a push the credit allowed to be refused at its
 * stamp, and the pair's machines, lenient and built fresh with one FEBI
 * unit, never refuse one; the argument, not a measurement, is this. The
 * credit is the input FIFO's guaranteed room in host 0's write group,
 * which only a host access can take away: a core pops its input FIFO
 * and never pushes it, a gang's members agree in their FIFO lines or
 * stop with gang-skew at once, and every host access but a post grants
 * the credit again. A strict machine built fresh runs no program, since
 * it refuses the control-store download and stops a store not in the
 * known-contents table, so nothing changes between its credit and a
 * post. So no script of the pair's must reach its posting-stop branch.
 */
static void
test_posting_pair(test_context_t *context)
{
	uint64_t rng = 0x5eed1b4c33u;
	machine_script_t *script;
	coverage_t coverage, gangs;

	script = malloc(sizeof(*script));
	if (!TEST_REQUIRE(context, script != NULL, "no memory for a script"))
		return;
	bzero(&gangs, sizeof(gangs));
	for (size_t i = 0; i < CM2_NITEMS(pair_machines); i++) {
		const pair_machine_t *machine = &pair_machines[i];

		posting_pair_on(context, machine, &rng, script, &coverage);
		TEST_CHECK(context, coverage.posting_stops == 0, "%s: %u "
		    "posting stops no credit allows", machine->name,
		    coverage.posting_stops);
		if (coverage.full)
			TEST_CHECK(context, coverage.posts > 0 &&
			    (machine->partition != NULL ||
			    coverage.unposted > 0), "%s: run A posted %llu "
			    "writes and sent %llu beyond the credit",
			    machine->name, (unsigned long long)coverage.posts,
			    (unsigned long long)coverage.unposted);
		cover_gangs(&gangs, machine, &coverage);
	}
	require_gangs_covered(context, "posting", &gangs);
	if (gangs.full)
		TEST_CHECK(context, gangs.unposted > 0, "posting on gangs: "
		    "run A sent no push beyond the credit");
	free(script);
}

static const test_case_t cases[] = {
	TEST_CASE(test_run_ahead_pair),
	TEST_CASE(test_run_ahead_error_marks),
	TEST_CASE(test_idle_skip_pair),
	TEST_CASE(test_active_skip_pair),
	TEST_CASE(test_packed_pair),
	TEST_CASE(test_posting_pair),
};

int
main(void)
{
	return (test_main("seq_pairs", cases, CM2_NITEMS(cases)));
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Random scripts of host operations for the machine-level pairs
 * (machine_pairs.h): the workloads the pairs run, on the machine of one
 * sequencer and on every partition of several, and random traffic for
 * each.
 *
 * The workloads are a copy loop in the manner of IF-TO-OF-FOREVER,
 * which waits for an input word and moves it to the output FIFO; a core
 * that pops nothing, so that pushes meet a full FIFO; the random loops
 * of seq_loops_random_program(); a store loop, which writes a value at
 * each address the host pushes, so that a pair's comparison of memory
 * compares what the array wrote; a loop in the shape of the blinking
 * display's address scan over rows that hold zero, which gives active
 * skipping periods to skip; and a dispatch loop, which calls a routine
 * that returns for each input word, each call starting a
 * macroinstruction, so that the pairs compare the counts and codes the
 * cores keep of them. A script mixes input-FIFO
 * writes, output-FIFO reads, HSTAT and CSR reads, runs, slot steps and,
 * for the copy loop, the loader's halting and starting reset pulses,
 * with pushes inside a pulse while it holds the core in reset.
 *
 * On a machine of several sequencers every workload also pulses resets,
 * and R0 writes regroup the sequencers between operations
 * (machine_drive_r0_parked()), so a pulse reaches some cores and not
 * others and the clocked mask takes many values. The copy loop, the
 * pop-nothing core and the store loop run on every core as one gang,
 * brought up with MACHINE_PAIR_EACH: each core's copy has the same
 * control flow and FIFO traffic but issues a LOADB with a truth table,
 * or stores a value, of its own, so a gang's section records differ. A
 * regrouping mostly splits the gang for a few
 * steps that leave the FIFOs alone and rejoins it in step; the scan's
 * loop and the dispatch loop run on every core, as one gang brought up
 * the same way;
 * sometimes a
 * push inside that window reaches some members only, so the rejoin
 * joins cores out of step and stops with gang-skew, and sometimes the
 * split or the rejoin comes alone. The random loops are a program of
 * each core's own, brought up with MACHINE_PAIR_APART, so each core
 * runs alone and host 0's write group moves from one core to another; a
 * regrouping that joins cores whose programs differ is rare, and keeps
 * them in step only while their FIFO lines agree.
 *
 * A script on the machine of one sequencer draws from its seed exactly
 * what it would without the machines of several, so the scripts the
 * one-sequencer pairs run stay the same.
 */

#ifndef CM2_TESTS_MACHINE_SCRIPTS_H
#define CM2_TESTS_MACHINE_SCRIPTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/machine_sizes.h"
#include "support/machine_pairs.h"
#include "support/seq_loops.h"

/*
 * The most steps a script holds: enough pushes, at the pop-nothing
 * workload's odds, to fill the 512-word input FIFO and spend the credit.
 */
#define MACHINE_SCRIPT_STEPS_MAX	800

typedef enum machine_script_workload {
	MACHINE_SCRIPT_COPY,		/* the copy loop */
	MACHINE_SCRIPT_POP_NOTHING,	/* a core that never pops */
	MACHINE_SCRIPT_LOOPS,		/* a random loop program */
	MACHINE_SCRIPT_STORES,		/* a loop that writes memory */
	MACHINE_SCRIPT_ACTIVE_LOOPS,	/* the scan's loop over rows of zero */
	MACHINE_SCRIPT_DISPATCH		/* the marked dispatch loop */
} machine_script_workload_t;

/* How long a script's timed runs are. */
typedef struct machine_script_extent {
	uint64_t	run_ns;		/* the usual run's longest */
	uint64_t	long_run_ns;	/* one run in eight's longest */
} machine_script_extent_t;

/* A program and its steps, which pair points at. */
typedef struct machine_script {
	seq_loops_program_t	program;
	machine_pair_step_t	steps[MACHINE_SCRIPT_STEPS_MAX];
	machine_pair_script_t	pair;
} machine_script_t;

/*
 * A workload's program and a script of count steps for it on partition
 * (NULL: the 8,192-processor machine of one sequencer), from rng; the
 * pair's microcycle limit and memory_at_end as given. A script ends
 * running: a halting pulse is followed by a starting pulse, which on a
 * machine of several sequencers reaches the cores host 0's write group
 * then holds.
 */
void	machine_script_build(uint64_t *rng, machine_script_t *script,
	    const machine_script_extent_t *extent,
	    machine_script_workload_t workload,
	    const cm2_partition_t *partition, size_t count,
	    uint64_t microcycles, bool memory_at_end);

/*
 * The copy loop of IF-TO-OF-FOREVER (companion 4.5), as core 0's words
 * at addresses 0 and 1 of an otherwise empty program: address 0 waits
 * while the input FIFO holds no word; address 1 moves the holding
 * register's word to the output FIFO, pops the input FIFO and returns to
 * 0. The start pulse enters it at address 0.
 */
void	machine_script_copy_loop(seq_loops_program_t *program);

/*
 * The dispatch loop, as core 0's words of an otherwise empty program:
 * address 0 loads the dispatch register with bits 31:20 of the input
 * FIFO's oldest word, waiting there until one is there; address 1 calls
 * through the register, pops the word and, with marked, carries
 * WCS-SP-4, so that the call starts a macroinstruction; address 2 jumps
 * back to 0; and a routine that returns stands at each of the
 * MACHINE_SCRIPT_MACRO_ROUTINES codes from MACHINE_SCRIPT_MACRO_FIRST
 * on. The start pulse enters it at address 0. MACHINE_SCRIPT_REQUEST()
 * is the input word that calls the routine at a code.
 */
#define MACHINE_SCRIPT_MACRO_FIRST	0x40u
#define MACHINE_SCRIPT_MACRO_ROUTINES	24u
#define MACHINE_SCRIPT_REQUEST(code)	((uint32_t)(code) << 20)

void	machine_script_dispatch_loop(seq_loops_program_t *program,
	    bool marked);

/* Append one step; a full script takes no more. */
void	machine_script_append(machine_script_t *script,
	    machine_pair_kind_t kind, uint32_t offset, uint32_t value,
	    uint64_t amount);

/*
 * Make a built script one that only its microcycle limit can stop: drop
 * its R0 writes, which may join cores out of step (gang-skew), and its
 * pushes inside a pulse, which meet a core in reset (push-in-reset);
 * set the limit to microcycles; and append a closing run of
 * closing_run_ns, which the caller makes long enough to reach it. The
 * script must have room for the run, as every script of fewer than
 * MACHINE_SCRIPT_STEPS_MAX steps does.
 */
void	machine_script_end_at_budget(machine_script_t *script,
	    uint64_t microcycles, uint64_t closing_run_ns);

#endif /* CM2_TESTS_MACHINE_SCRIPTS_H */

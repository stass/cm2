/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The machine-level engine pairs of design-sequencer.md 11.4: one script
 * of host operations run on two fresh machines, compared at every
 * access, failing at the first difference.
 *
 * A script names a machine, the 8,192-processor machine of one sequencer
 * or any partition of several; a program, which the bring-up of
 * machine_drive.h it names downloads and starts; and steps a host
 * performs after it: register reads and writes of unit 0, R0's among
 * them, input-FIFO writes, runs and slot steps, each at the machine's
 * current time. After every step the pairs compare the reply,
 * the time, the run state, the stop record, the inference record read
 * through a draining observer, the warning count, the microcycles drawn
 * from the budget, the compared set, saved and transient fields alike,
 * of every root the state digest covers, without memory, and every
 * statistic of origin counted by cm2, which no state reaches; at the
 * end, with memory when asked, since its walk reads every row of every
 * chip.
 *
 * machine_pair_run() is the fast-path pair: the script through the
 * native API on a machine with fast paths a and one with b, such as
 * seq-run-ahead or seq-idle-skip removed.
 *
 * machine_posting_pair_run() is the posted-and-synchronous pair: the
 * script on two machines built unbegun, each with a stream of the native
 * API's times and posting on. Run A posts each input-FIFO write the
 * credit allows and records its stream; run B sends each such write
 * through the funnel's stand-in for a posted write, which must complete
 * at the write's stamp with FE_OK and deliver its word where the posted
 * write was accepted. A posting stop in run A ends the comparison at
 * that write, where run B's stand-in must then fail one of the three. A
 * run A that ends otherwise must replay synchronously on a third machine
 * without a divergence. The observer pair replays run A's recording once
 * more, on a fourth machine with the front panel's observer
 * (support/observer_pair.h), which the replay must call and which must
 * change neither the replay's outcome nor the machine it leaves, whose
 * memory it compares where the script asks. A step
 * in this pair runs as a yield of
 * MACHINE_PAIR_STEP_NS per slot, since a stream of the test's own has no
 * slot step.
 *
 * Each fills *tally with what run A did: the fast-path pair the periods
 * it skipped and the comparisons that found its bundles queued, every
 * pair how it ended, and the posting pair its posts.
 *
 * Each returns NULL when the runs agree, and otherwise a description of
 * the first difference, written into why.
 */

#ifndef CM2_TESTS_MACHINE_PAIRS_H
#define CM2_TESTS_MACHINE_PAIRS_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/fastpath.h>
#include <cm2/machine.h>
#include <cm2/sha256.h>

#include "core/machine_sizes.h"
#include "frontend/frontend.h"
#include "support/seq_loops.h"

/* The modeled time a step stands for in the posting pair. */
#define MACHINE_PAIR_STEP_NS	200u

/*
 * The full-system snapshot pair's quantum and bus timeout: a quantum
 * longer than every access delay of a script, and a timeout that a push
 * into a full input FIFO reaches.
 */
#define MACHINE_PAIR_QUANTUM_NS		10000u
#define MACHINE_PAIR_BUS_TIMEOUT_NS	2000u

/*
 * A step. A read, write or push takes place at the machine's current
 * time through the native API; in the posting pair, whose stream has
 * stamps, it is stamped amount ns after the stream's last completion,
 * as a front end's guest time moves on between accesses.
 */
typedef enum machine_pair_kind {
	MACHINE_PAIR_READ,	/* a read of offset */
	MACHINE_PAIR_WRITE,	/* a synchronous write of value to offset */
	MACHINE_PAIR_PUSH,	/* an input-FIFO write of value, postable */
	MACHINE_PAIR_RUN,	/* a run of amount ns */
	MACHINE_PAIR_STEP	/* a step of amount slots */
} machine_pair_kind_t;

typedef struct machine_pair_step {
	machine_pair_kind_t	kind;
	uint32_t		offset;
	uint32_t		value;
	uint64_t		amount;
} machine_pair_step_t;

/* What run A did, so a test can require that the pair covered it. */
typedef struct machine_pair_tally {
	uint64_t	skipped;	/* periods skipping skipped */
	uint64_t	active_skipped;	/* of them, active summaries' */
	/*
	 * The comparisons at which run A's and run B's arrays still held
	 * bundles issued and not executed, which the comparison's drain
	 * executed: what shows that run-ahead queued bundles where the
	 * pair looked, and that lockstep queued none.
	 */
	uint64_t	queued_compares_a;
	uint64_t	queued_compares_b;
	bool		stopped;	/* the run ended in a stop */
	uint32_t	stop_code;	/* its cm2_machine_stop_code(), or 0 */
	uint64_t	macros;		/* macroinstructions its cores began */
	/* The posting pair's: */
	uint64_t	posts;		/* writes posted, a stopping one too */
	uint64_t	unposted;	/* pushes beyond the credit, sent
					   synchronously by both runs */
	bool		posting_stop;	/* run A ended in the posting stop */
	/* The snapshot pairs': */
	bool		saved;		/* run A was saved and restored */
	size_t		saved_after;	/* the steps run A had taken */
	uint64_t	timeouts;	/* run A's accesses answered
					   FE_TIMEOUT, in the posting one */
} machine_pair_tally_t;

/*
 * How a script's program reaches the cores and starts them, through
 * machine_drive.h's bring-up on unit 0's registers.
 */
typedef enum machine_pair_bring_up {
	/* Every core core 0's words, all started together in host 0's
	   write group (machine_drive_bring_up()); zero, so a zeroed
	   script brings its machine up this way. */
	MACHINE_PAIR_SHARED = 0,
	/* Each core its own words, all started together
	   (machine_drive_bring_up_each()). */
	MACHINE_PAIR_EACH,
	/* Each core its own words, each started alone, so core 0 ends
	   alone in host 0's write group and the others run parked
	   (machine_drive_bring_up_apart()). */
	MACHINE_PAIR_APART,
	/* No program: cm2_machine_boot() loads the script's boot_image
	   with the image's own dispatch cycle, as a host's loader does.
	   The native pairs only, since the boot is a native API call. */
	MACHINE_PAIR_BOOT
} machine_pair_bring_up_t;

typedef struct machine_pair_script {
	const seq_loops_program_t	*program;
	const machine_pair_step_t	*steps;
	size_t				 count;
	uint64_t			 microcycles;	/* the budget's limit */
	/* The trace allowance in bytes; 0 for none. */
	uint64_t			 trace_bytes;
	/*
	 * The machine: a partition of machine_sizes.h, or NULL for the
	 * 8,192-processor machine of one sequencer.
	 */
	const cm2_partition_t		*partition;
	/* The microcode image MACHINE_PAIR_BOOT loads, by its path. */
	const char			*boot_image;
	machine_pair_bring_up_t		 bring_up;
	bool				 memory_at_end;
} machine_pair_script_t;

/*
 * Take one step through the native API on m, as the fast-path pair's
 * runs do, for a test that drives a machine to a state itself.
 */
void		machine_pair_step(cm2_machine_t *m,
		    const machine_pair_step_t *step);

const char	*machine_pair_run(const machine_pair_script_t *script,
		    cm2_fastpath_set_t a, cm2_fastpath_set_t b,
		    machine_pair_tally_t *tally, char *why, size_t size);
const char	*machine_posting_pair_run(const machine_pair_script_t *script,
		    cm2_fastpath_set_t fastpaths, machine_pair_tally_t *tally,
		    char *why, size_t size);

/*
 * The snapshot-continue pairs (design-snapshot.md 11.3), with the
 * script's microcycle limit and trace allowance for every machine.
 *
 * machine_snapshot_pair_run() runs the script through the native API on
 * run A, saves A with cm2_machine_save() after its first save_at steps,
 * restores the snapshot into machine R with cm2_machine_restore() and
 * continues A and R with the rest. A third machine, C, runs the whole
 * script and is never saved. The restore must report the save's digest
 * and R must save to the same bytes at once. After every step A and C
 * must agree as the fast-path pair requires, the save against no save,
 * and A and R must agree in every reply and in the saved state the
 * pairs read; at the end A and R must save to equal snapshots, or, when
 * the run stopped, agree in what a snapshot saves
 * (machine_saved_differs()). A script that ends A's run
 * within its first save_at steps is not saved, and the tally says so.
 *
 * machine_snapshot_posting_run() is the same on the posting pair's
 * stream, through the funnel: run A posts each input-FIFO write the
 * credit allows, from its first step, and is saved through
 * machine_snapshot_write() at the first rest point after save_at steps;
 * R is restored with fast paths lacking fe-posting, records its stream
 * from fe_begin_restored() and must post exactly as A does. Its
 * recording must then replay synchronously on a third machine restored
 * from the same snapshot. With full_system, the stream is a full-system
 * front end's, with a quantum of MACHINE_PAIR_QUANTUM_NS and a bus
 * timeout of MACHINE_PAIR_BUS_TIMEOUT_NS: a run or a step is as many
 * yields of one quantum as cover its time, an access is stamped no
 * later than one quantum after the last reply, and the snapshot is a
 * full-system one; otherwise the stream is the native API's, with
 * neither. With keep_paths, which holds two paths of PATH_MAX bytes, the
 * snapshot's file and the recording's are kept there for the caller to
 * remove; otherwise both are removed.
 */
const char	*machine_snapshot_pair_run(const machine_pair_script_t *script,
		    cm2_fastpath_set_t fastpaths, size_t save_at,
		    machine_pair_tally_t *tally, char *why, size_t size);
const char	*machine_snapshot_posting_run(
		    const machine_pair_script_t *script,
		    cm2_fastpath_set_t fastpaths, bool full_system,
		    size_t save_at, machine_pair_tally_t *tally,
		    char (*keep_paths)[PATH_MAX], char *why, size_t size);

/*
 * The snapshot pairs' comparisons, for a test that drives a saved and a
 * restored machine itself. machine_pair_compare_saved() is the one made
 * after every step: the time, the stop record, the inference record
 * through a draining observer and the microcycles drawn; step numbers
 * the steps taken in the description. machine_pair_same_snapshot() is
 * the one made at the end: two machines that have not stopped save to
 * equal snapshots on route, and two that have agree in what a snapshot
 * saves. Each returns NULL when a and b agree, and otherwise a
 * description of the first difference, written into why.
 *
 * machine_pair_saves_alike() is the one made right after a restore: the
 * restored machine m, whose stream has begun, must save on route to
 * bytes whose digest is saved, the digest the save reported, which shows
 * that every field a snapshot holds is as the save found it before any
 * call can overwrite one. NULL when it does, and otherwise a description
 * written into why.
 */
const char	*machine_pair_compare_saved(cm2_machine_t *a,
		    cm2_machine_t *b, size_t step, char *why, size_t size);
const char	*machine_pair_same_snapshot(cm2_machine_t *a,
		    cm2_machine_t *b, fe_route_t route, char *why,
		    size_t size);
const char	*machine_pair_saves_alike(cm2_machine_t *m, fe_route_t route,
		    const cm2_sha256_digest_t *saved, char *why, size_t size);

#endif /* CM2_TESTS_MACHINE_PAIRS_H */

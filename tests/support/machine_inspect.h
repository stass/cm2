/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Inspection of a machine for test cases: reads of its sequencer cores
 * and checks built on them. Each read that fails records a failure in
 * the case through the harness and gives UINT64_MAX, a value no register
 * or FIFO word holds, so a case whose reads fail fails even where it
 * compares two failed reads. Nothing here changes the machine but the
 * array's drain, which a state digest performs.
 *
 * Only test cases link these, through the harness; the fuzz targets,
 * which share the rest of tests/support/, have no harness.
 */

#ifndef CM2_TESTS_MACHINE_INSPECT_H
#define CM2_TESTS_MACHINE_INSPECT_H

#include <stdint.h>

#include <cm2/machine.h>

#include "harness.h"

/*
 * Register name, element index, of core through cm2_machine_seq_read().
 */
uint64_t	machine_inspect_register(test_context_t *context,
		    const cm2_machine_t *m, uint32_t core, const char *name,
		    uint32_t index);

/*
 * The data of the word offset places after the oldest in core's output
 * FIFO (0: the oldest, the next a pop returns), left in place. A core
 * the machine lacks or an offset at or past the FIFO's count fails. The
 * read goes to the sequencer's own FIFO, below the public API, which
 * reads a FIFO only by popping it, and then only from the sequencer a
 * host's route names.
 */
uint64_t	machine_inspect_output_word(test_context_t *context,
		    const cm2_machine_t *m, uint32_t core, uint32_t offset);

/*
 * Every sequencer of m holds in its output FIFO, oldest first, exactly
 * the count words expected(0) to expected(count - 1). A host pop returns
 * only the answering member's word, so on a gang this is the check that
 * every other member copied its words unchanged too. when names the
 * moment in a failure.
 */
void		machine_inspect_output_words(test_context_t *context,
		    const cm2_machine_t *m, uint32_t count,
		    uint32_t (*expected)(uint32_t index), const char *when);

/*
 * The original machine and its copy, a replay or a restore of it, give
 * the same state digest without memory, which hashes what a snapshot
 * saves. what names the copy in a failure.
 */
void		machine_inspect_same_digest(test_context_t *context,
		    cm2_machine_t *original, cm2_machine_t *copy,
		    const char *what);

#endif /* CM2_TESTS_MACHINE_INSPECT_H */

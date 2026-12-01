/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * cm2 test programs: ASCII text that describes a small machine, its
 * initial state, a run of cycle bundles named symbolically, and the state
 * and sense outputs expected after them.
 *
 * A program is untrusted input. cm2_testprog_parse() checks the whole text
 * before anything runs: its size, its bytes, every line's length and
 * token count, every name against the shared tables and every number
 * against its field's width, and the total number of bundles the program
 * issues. cm2_testprog_run() then executes it on a fresh machine and
 * reports each failed expectation through a callback with its line.
 *
 * The library never sees a file name: the caller reads the file, passes
 * its text, and prefixes its own diagnostics with the name.
 */

#ifndef CM2_TESTPROG_H
#define CM2_TESTPROG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <cm2/cdefs.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>

CM2_BEGIN_DECLS

/* The limits the parser enforces. */
#define CM2_TESTPROG_MAX_BYTES		(UINT32_C(1) << 20)
/*
 * A line holds every line the text trace writes. The longest is a repeat
 * of a READ bundle with a SPRINT SOP that names each of its 21 fields (8
 * INSTR fields of the SOP's layout, 13 bundle fields) once per section of
 * 4 with a different value, and each of the 38 bits of its inference
 * masks (5 of provenance, 3 of inferred, 30 of seq_marks) once plainly
 * and once with each of three suffixes, after "repeat 1048576 ", the
 * opcode name and a clocked= token, and followed by the comment on
 * unnamed fields and "\t# cycles A to B" with A and B of 19 digits: at
 * most 6,293 bytes and 240 tokens. tests/test_program_syntax.c
 * recomputes the bound from the tables, renders the line, and fails when
 * it passes either limit.
 */
#define CM2_TESTPROG_MAX_LINE		8192	/* bytes, without the LF */
#define CM2_TESTPROG_MAX_TOKENS		256
#define CM2_TESTPROG_MAX_REPEAT		(UINT32_C(1) << 20)
#define CM2_TESTPROG_MAX_BUNDLES	(UINT64_C(1) << 26)

typedef struct cm2_testprog cm2_testprog_t;	/* opaque */

/*
 * Parse a program. A malformed one fails with CM2_ERR_INVALID, a message
 * in which program text appears only quoted, and in *linep the line it
 * concerns, from 1, or 0 when it concerns the whole text (its size); host
 * memory exhaustion fails with CM2_ERR_NOMEM and line 0. The caller
 * frees the program with cm2_testprog_free().
 */
cm2_status_t	cm2_testprog_parse(const void *text, size_t length,
		    cm2_testprog_t **programp, uint32_t *linep,
		    cm2_error_t *error);
void		cm2_testprog_free(cm2_testprog_t *program);

/* The number of bundles the program issues. */
uint64_t	cm2_testprog_bundles(const cm2_testprog_t *program);

/* A failed expectation or an unexpected stop, with its program line. */
typedef void	cm2_testprog_report_t(void *self, uint32_t line,
		    const char *message);

typedef struct cm2_testprog_options {
	cm2_fastpath_set_t	 fastpaths;
	const char		*fastpath_label;	/* names the set */
	bool			 strict;	/* forces strict mode on */
	bool			 differential;	/* also run with no fast path */
	uint32_t		 shards;	/* 0: the default */
	uint64_t		 budget_bytes;	/* host memory; 0: unlimited */
	uint64_t		 max_bundles;	/* the most to issue; 0: all */
	FILE			*trace;		/* a text trace, or NULL */
	bool			 trace_sense;	/* sense outputs as comments */
	uint64_t		 trace_max_bytes;	/* 0: unbounded */
	cm2_testprog_report_t	*report;
	void			*report_self;
} cm2_testprog_options_t;

/*
 * What a run did. After a run that succeeded, the digests summarize the
 * machine's final canonical state with its stop record, if it stopped
 * (reason, cycle, chip, action, part and inference), and its inference
 * record (each inference exercised and its first cycle): two runs that
 * end alike have equal digests, so a trace's replay can be compared with
 * the run that wrote it. They are 0 after a failed run.
 */
typedef struct cm2_testprog_result {
	uint32_t	expectations;	/* checked */
	uint32_t	failures;	/* reported */
	uint64_t	bundles;	/* executed, up to a stop */
	bool		trace_cut;	/* the trace reached trace_max_bytes */
	uint64_t	state_digest;
	uint64_t	inference_digest;
} cm2_testprog_result_t;

/*
 * Run a parsed program on a fresh machine. Failed expectations are
 * reported, counted and do not stop the run. Fails only when the run
 * cannot go on: the machine cannot be created (CM2_ERR_INVALID for an
 * option the machine does not take, such as more shards than it has
 * 1024-processor blocks; CM2_ERR_BUDGET; CM2_ERR_NOMEM; the init sprint
 * lines' saved form included), the text trace asked for cannot start
 * from the machine (CM2_ERR_UNSUPPORTED, before any statement runs, for
 * one reason only: init sprint lines left SPRINT off its power-up state,
 * which no trace starts from), or the array fails (CM2_ERR_INTERNAL), in
 * which case the result holds what ran before.
 */
cm2_status_t	cm2_testprog_run(const cm2_testprog_t *program,
		    const cm2_testprog_options_t *options,
		    cm2_testprog_result_t *result, cm2_error_t *error);

CM2_END_DECLS

#endif /* CM2_TESTPROG_H */

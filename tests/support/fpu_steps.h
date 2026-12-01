/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Words for the FPU tests, issued through a SPRINT rig and checked
 * through the harness: single words, sequences written as tables of
 * steps, and the set-up sequences several suites share. Each word is
 * observed, so the rig executes it before the next, and a word the
 * array refuses, or that stops the run, records a failure in the case
 * and ends the sequence with false. Only test cases link these; the
 * fuzz targets, which share the rest of tests/support/, have no
 * harness.
 */

#ifndef CM2_TESTS_FPU_STEPS_H
#define CM2_TESTS_FPU_STEPS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/cdefs.h>

#include "support/fpu_words.h"
#include "support/sprint_rig.h"

#include "harness.h"

/*
 * One step of a sequence: a word, SPRINT's operation beside the FPU's
 * fields, issued `words` times. Rows are written with the STEP_ macros,
 * so that a sequence reads as the words the 1991 code issues.
 */
typedef struct fpu_step {
	uint32_t	op;		/* SPRINT-OP */
	uint32_t	instr;		/* SPRINT's INSTR */
	bool		ld_stat;	/* LD STAT: the FPU's static word */
	bool		dynamic;	/* STALL negated: its dynamic word */
	uint32_t	fp;		/* fp_instr<23:0> */
	uint32_t	words;		/* how many times the word is issued */
} fpu_step_t;

/* A static or dynamic FPU word with no SPRINT operation. */
#define STEP_STATIC(fp)		{ SPRINT_RIG_NOP, 0, true, false, (fp), 1 }
#define STEP_DYNAMIC(fp)	{ SPRINT_RIG_NOP, 0, false, true, (fp), 1 }
/* n dynamic words alike, with no SPRINT operation. */
#define STEP_DYNAMIC_TIMES(fp, n)					\
	{ SPRINT_RIG_NOP, 0, false, true, (fp), (n) }
/* A dynamic word beside a SPRINT operation. */
#define STEP_DYNAMIC_BESIDE(op, instr, fp)				\
	{ (op), (instr), false, true, (fp), 1 }
/* A dynamic word beside SPRINT's FB read of the bypass. */
#define STEP_DYNAMIC_READ(fp)						\
	STEP_DYNAMIC_BESIDE(SPRINT_RIG_SOP, FB_READ_BYPASS, (fp))
/* A static word beside a SPRINT operation. */
#define STEP_STATIC_BESIDE(op, instr, fp)				\
	{ (op), (instr), true, false, (fp), 1 }
/* A SPRINT word without FPU fields. */
#define STEP_SPRINT(op, instr)	{ (op), (instr), false, false, 0, 1 }
#define STEP_SOP(instr)		STEP_SPRINT(SPRINT_RIG_SOP, (instr))
/* n words with no SPRINT operation and no FPU field. */
#define STEP_IDLE(n)		{ SPRINT_RIG_NOP, 0, false, false, 0, (n) }
/* SPRINT's bypass from value, by LBL and LBH: two rows. */
#define STEP_LOAD_BYPASS(value)						\
	STEP_SPRINT(SPRINT_RIG_LBL, (value) & 0xffff),			\
	STEP_SPRINT(SPRINT_RIG_LBH, (value) >> 16)

/*
 * The set-up sequences as rows, for tables; each expands to several
 * rows, and the functions below of the same names issue them alone.
 *
 * WTL3132 register r from value, through SPRINT's bypass: the I/O-only
 * static, an fload formed in the word SPRINT's FB read drives the bypass
 * on the bus, and W32_NOP_DYN, which decides it [WTL3132 p. 22;
 * wtl3132-stall]. Leaves the static at W32_IO_STATIC.
 */
#define STEP_W32_LOAD_REGISTER(r, value)				\
	STEP_LOAD_BYPASS(value),					\
	STEP_STATIC(W32_IO_STATIC),					\
	STEP_DYNAMIC_READ(W32_DYN(.cadd = (r), .io = W32_IO_FLOAD,	\
	    .dst = W32_DST_NONE, .abin = W32_ABIN_ZERO)),		\
	STEP_DYNAMIC(W32_NOP_DYN)

/*
 * fmode: the WTL3132 mode register from Aadd (M4..M0), Cadd (M9..M5) and
 * Abin (M12..M10) [WTL3132 pp. 37-38], under misc's static with the C
 * write off, decided by W32_NOP_DYN.
 */
#define STEP_W32_FMODE(mode)						\
	STEP_STATIC(w32_static(W32_F_MISC, false)),			\
	STEP_DYNAMIC(W32_DYN(.aadd = (mode) & 31,			\
	    .cadd = ((mode) >> 5) & 31, .abin = ((mode) >> 10) & 7,	\
	    .badd = W32_MISC_FMODE, .dst = W32_DST_NONE)),		\
	STEP_DYNAMIC(W32_NOP_DYN)

/*
 * WTL3164 STATUS-LOAD of SRn from bus bits 31:24 of the bypass SPRINT
 * drives: the bypass loaded with byte, the MONADIC static naming n, then
 * the dynamic of STATUS-LOAD's group beside SPRINT's FB read
 * [wtl3164-spec.sbin4; wtl3164-init-uc.lisp].
 */
#define STEP_W64_STATUS_LOAD(n, byte)					\
	STEP_LOAD_BYPASS((uint32_t)(byte) << 24),			\
	STEP_STATIC(w64_status_static(n)),				\
	STEP_DYNAMIC_READ(w64_dynamic(0, 0, 0, W64_G_STATUS_LOAD,	\
	    W64_X_NONE))

/* Cold boot's three WTL3164 status loads, SR1, SR0 and SR2, in its order. */
#define STEP_W64_COLD_BOOT						\
	STEP_W64_STATUS_LOAD(1, COLD_SR1),				\
	STEP_W64_STATUS_LOAD(0, COLD_SR0),				\
	STEP_W64_STATUS_LOAD(2, COLD_SR2)

/*
 * WTL3164 register r's high half from value, a single, through SPRINT's
 * bypass, beside the MONADIC NOP static; in I/O mode 8 the load lands at
 * the end of its word [WTL3164 pp. 18-20].
 */
#define STEP_W64_LOAD_HIGH(r, value)					\
	STEP_LOAD_BYPASS(value),					\
	STEP_STATIC(W64_MONADIC_NOP),					\
	STEP_DYNAMIC_READ(w64_dynamic(0, (r), 0, W64_G_NOP,		\
	    W64_X_REG_HIGH))

/*
 * Issue the steps in order; false at the first word that fails, with the
 * failure, naming the step, recorded in the case.
 */
bool		run_steps(test_context_t *context, sprint_rig_t *rig,
		    const fpu_step_t *steps, size_t count);
#define RUN_STEPS(context, rig, steps)					\
	run_steps((context), (rig), (steps), CM2_NITEMS(steps))

/* Single words, each the one-row sequence of its STEP_ macro. */
bool		fword(test_context_t *context, sprint_rig_t *rig,
		    uint32_t op, uint32_t instr, bool ld_stat, bool dynamic,
		    uint32_t fp);
bool		fstatic(test_context_t *context, sprint_rig_t *rig,
		    uint32_t fp);
bool		fdynamic(test_context_t *context, sprint_rig_t *rig,
		    uint32_t fp);
bool		fdynamic_read(test_context_t *context, sprint_rig_t *rig,
		    uint32_t fp);
bool		sop(test_context_t *context, sprint_rig_t *rig,
		    uint32_t instr);
bool		idle(test_context_t *context, sprint_rig_t *rig,
		    uint32_t words);
bool		load_bypass(test_context_t *context, sprint_rig_t *rig,
		    uint32_t value);

/* Node n through the part's reader; zeroed, and a failure, if unreadable. */
sprint_node_t	node_of(test_context_t *context, sprint_rig_t *rig,
		    uint32_t n);
/* The run has not stopped. */
void		check_no_stop(test_context_t *context, sprint_rig_t *rig);

/* The set-up sequences above, each issued alone. */
bool		w32_load_register(test_context_t *context, sprint_rig_t *rig,
		    uint32_t r, uint32_t value);
bool		w32_fmode(test_context_t *context, sprint_rig_t *rig,
		    uint32_t mode);
bool		w64_status_load(test_context_t *context, sprint_rig_t *rig,
		    uint32_t n, uint8_t byte);
bool		w64_cold_boot(test_context_t *context, sprint_rig_t *rig);
bool		w64_load_high(test_context_t *context, sprint_rig_t *rig,
		    uint32_t r, uint32_t value);

#endif /* CM2_TESTS_FPU_STEPS_H */

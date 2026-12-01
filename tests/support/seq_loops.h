/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Loops for the idle-skipping tests: programs written into a fresh rig
 * in its one restore, the scheduler's advance with idle skipping, the
 * comparison of a skipping rig with a stepping one, and the random loops
 * of the property test.
 *
 * A run (seq_loops_run_t) is a rig of tests/support/seq_rig.h with a
 * tally of what its advances did: the slots stepped, the skips and the
 * periods and slots they skipped, idle skipping's notes from each slot's
 * result, and a digest of every core's slot that had an effect besides
 * its bundle and samples, or took an error sample. A skipped slot of a
 * correct skip has neither (an idle period takes no sample at all, an
 * active one no error sample), so a skipping run and a stepping run of
 * one program fold the same slots into their digests.
 *
 * seq_loops_advance() is the scheduler's loop without a FEBI: it takes
 * the advance's serial, as the machine's advance does, then at each slot
 * start before the limit, a skip if one applies, otherwise one slot,
 * until no core runs, a slot stops, or the limit is reached; a run that
 * has stopped returns at once, as the scheduler does, and one whose
 * sequencer has failed returns its failure.
 */

#ifndef CM2_TESTS_SEQ_LOOPS_H
#define CM2_TESTS_SEQ_LOOPS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/error.h>
#include <cm2/microcode.h>

#include "seq/microword.h"
#include "seq/seq.h"
#include "support/seq_fixture.h"
#include "support/seq_rig.h"

/* One field of a word, as seq_word_build() takes it. */
#define SEQ_LOOPS_FIELD(name, value)	{ MICROWORD_FIELD_##name, (value) }
/* The most fields a word may set besides the plain word's four. */
#define SEQ_LOOPS_FIELDS_MAX		16
/* The most words a program holds. */
#define SEQ_LOOPS_PROGRAM_WORDS		256

/* A word at an address of one core's store. */
typedef struct seq_loops_word {
	cm2_microword_t	raw;
	uint16_t	address;
	uint8_t		core;
} seq_loops_word_t;

/*
 * A machine's program and starting registers, installed into a fresh
 * rig in one restore: the words in order, then each core of started
 * with registers[core], every other core as seq_create() left it.
 */
typedef struct seq_loops_program {
	seq_loops_word_t	words[SEQ_LOOPS_PROGRAM_WORDS];
	seq_core_t		registers[CM2_ARRAY_MAX_SECTIONS];
	size_t			count;
	uint8_t			started;
} seq_loops_program_t;

/* The most distinct refusals a tally keeps. */
#define SEQ_LOOPS_SEEN_MAX	16

/* A refusal a run's advances named, and the slot its first naming named. */
typedef struct seq_loops_seen {
	const char	*note;
	uint32_t	slot;	/* an application's refused slot, else 0 */
} seq_loops_seen_t;

/* What a run's advances did. */
typedef struct seq_loops_tally {
	uint64_t	slots;		/* slots stepped */
	uint64_t	skips;		/* skips that applied a period */
	uint64_t	periods;	/* periods skipped */
	uint64_t	active_periods;	/* of them, active summaries' */
	uint64_t	computed;	/* slots their evaluations computed */
	uint64_t	skipped_slots;	/* slots in them */
	uint64_t	made;		/* summaries made */
	uint64_t	ended;		/* summaries a lifetime rule ended */
	uint64_t	refused;	/* periods and logs refused */
	const char	*last_ended;	/* the last lifetime rule, or NULL */
	const char	*last_refused;	/* the last clause, or NULL */
	uint64_t	applications_refused; /* skips that named a refusal */
	const char	*last_application_refused; /* its refusal, or NULL */
	uint32_t	last_refused_slot; /* the slot it named */
	uint64_t	digest;		/* slots no skip may cross */
	/* Each distinct period, log and application refusal, in order. */
	seq_loops_seen_t seen[SEQ_LOOPS_SEEN_MAX];
	uint32_t	seen_count;
} seq_loops_tally_t;

/* A rig and its tally; its observer feeds the digest. */
typedef struct seq_loops_run {
	seq_rig_t		rig;
	seq_slot_observer_t	observer;	/* before the rig's own */
	seq_loops_tally_t	tally;
	seq_slot_result_t	last;		/* the last stepped slot's */
} seq_loops_run_t;

/*
 * Build a plain word from fields: CONT, NO-BOUNDS, LIT-VERT NA and
 * DP-DESTINATION NOP, which fields override, every other field 0, odd
 * parity. More than SEQ_LOOPS_FIELDS_MAX fields aborts.
 */
void		seq_loops_word(cm2_microword_t *raw,
		    const seq_field_value_t *fields, size_t count);
/* Append a plain word at address of core to program. */
void		seq_loops_put(seq_loops_program_t *program, uint32_t core,
		    uint16_t address, const seq_field_value_t *fields,
		    size_t count);
/*
 * Start core at address: RUN set, the reset word executed, three slots
 * counted, every other register zero, then changed by the caller through
 * the returned pointer before the program is installed.
 */
seq_core_t	*seq_loops_start(seq_loops_program_t *program, uint32_t core,
		    uint16_t address);
/* Put a word, with the fields given as the remaining arguments. */
#define SEQ_LOOPS_PUT(program, core, address, ...)			\
	seq_loops_put((program), (core), (address),			\
	    (const seq_field_value_t[]){ __VA_ARGS__ },			\
	    sizeof((const seq_field_value_t[]){ __VA_ARGS__ }) /	\
	    sizeof(seq_field_value_t))
/* An unconditional jump: CJP on condition NOP, inverted. */
#define SEQ_LOOPS_JUMP(target)						\
	SEQ_LOOPS_FIELD(SEQ_I, MICROWORD_SEQ_I_CJP),			\
	SEQ_LOOPS_FIELD(INVT_BR, 1), SEQ_LOOPS_FIELD(NA_SF, (target))
/* A jump to target taken when condition holds, inverted with invert. */
#define SEQ_LOOPS_BRANCH(condition, invert, target)			\
	SEQ_LOOPS_FIELD(SEQ_I, MICROWORD_SEQ_I_CJP),			\
	SEQ_LOOPS_FIELD(BR_CNTL, (condition)),				\
	SEQ_LOOPS_FIELD(INVT_BR, (invert)), SEQ_LOOPS_FIELD(NA_SF, (target))
/* The counting form: register reg plus one (up) or minus one. */
#define SEQ_LOOPS_COUNT_UP(reg)						\
	SEQ_LOOPS_FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_ZB),		\
	SEQ_LOOPS_FIELD(DP_ALU, MICROWORD_DP_ALU_ADD),			\
	SEQ_LOOPS_FIELD(DP_CN, 1), SEQ_LOOPS_FIELD(DP_B, (reg)),	\
	SEQ_LOOPS_FIELD(DP_DESTINATION, MICROWORD_DP_DESTINATION_RAMF)
#define SEQ_LOOPS_COUNT_DOWN(reg)					\
	SEQ_LOOPS_FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_ZB),		\
	SEQ_LOOPS_FIELD(DP_ALU, MICROWORD_DP_ALU_SUBR),			\
	SEQ_LOOPS_FIELD(DP_CN, 0), SEQ_LOOPS_FIELD(DP_B, (reg)),	\
	SEQ_LOOPS_FIELD(DP_DESTINATION, MICROWORD_DP_DESTINATION_RAMF)
/*
 * Load register reg with a 32-bit literal: the literal on the D bus,
 * D plus zero, written to reg. The word's own address follows, CONT.
 */
#define SEQ_LOOPS_LOAD(reg, value)					\
	SEQ_LOOPS_FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32),		\
	SEQ_LOOPS_FIELD(LIT, (value)),					\
	SEQ_LOOPS_FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),	\
	SEQ_LOOPS_FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_DZ),		\
	SEQ_LOOPS_FIELD(DP_ALU, MICROWORD_DP_ALU_ADD),			\
	SEQ_LOOPS_FIELD(DP_B, (reg)),					\
	SEQ_LOOPS_FIELD(DP_DESTINATION, MICROWORD_DP_DESTINATION_RAMF)

/*
 * Open a run: a rig with params, whose observer is chained behind the
 * run's. The run must stay where it is until seq_loops_close().
 */
cm2_status_t	seq_loops_open(seq_loops_run_t *run,
		    const seq_rig_params_t *params, cm2_error_t *error);
void		seq_loops_close(seq_loops_run_t *run);
/* Install program in the run's fresh rig, in its one restore. */
void		seq_loops_install(seq_loops_run_t *run,
		    const seq_loops_program_t *program);

/*
 * Advance to limit_tick: while some core runs and the next slot starts
 * before limit_tick, skip the summary's periods if any applies, ending
 * before limit_tick, and otherwise run one slot. *end says why it
 * returned; with no core running, time passes as halted time up to
 * limit_tick. Returns the first failure's status.
 */
cm2_status_t	seq_loops_advance(seq_loops_run_t *run, uint64_t limit_tick,
		    seq_rig_end_t *end, cm2_error_t *error);

/*
 * The two halves of an advance, each tallied: apply the summary up to
 * limit_tick through seq_skip_apply(), setting *periods; and run one
 * slot through seq_slot(), filling *result.
 */
cm2_status_t	seq_loops_skip(seq_loops_run_t *run, uint64_t limit_tick,
		    uint64_t *periods, cm2_error_t *error);
cm2_status_t	seq_loops_step(seq_loops_run_t *run, seq_slot_result_t *result,
		    cm2_error_t *error);

/*
 * A host write to core of its committed registers with set applied,
 * through seq_host_batch(), as a host commit that changes what set
 * changes and advances the host generation. Any refusal aborts.
 */
void		seq_loops_host_write(seq_loops_run_t *run, uint32_t core,
		    void (*set)(seq_core_t *registers, uint64_t value),
		    uint64_t value);
/*
 * A host push of data with good parity into core's input FIFO, through
 * seq_host_batch(); returns the push's outcome. Any refusal aborts.
 */
cm2_seq_outcome_t seq_loops_host_push(seq_loops_run_t *run, uint32_t core,
		    uint32_t data);

/*
 * Compare two runs of one program, drained: whether the sequencers have
 * failed, the sequencer's committed
 * registers and memories, the stop records, the cost model's saved
 * state, the budget, the array's canonical state, cycle count, run
 * state and inference record, the warning logs, and the digests of the
 * slots no skip may cross; and that the stepping run stepped
 * every slot the skipping run stepped or skipped. Returns a description
 * of the first difference, or NULL when the runs agree.
 */
/*
 * The first refusal of the tally's whose note begins with prefix, or
 * NULL when its advances named none.
 */
const seq_loops_seen_t *seq_loops_seen(const seq_loops_tally_t *tally,
		    const char *prefix);
const char	*seq_loops_differ(seq_loops_run_t *skipping,
		    seq_loops_run_t *stepping);

/*
 * A random looping program for core of a machine, drawn from *rng (a
 * xorshift state, not 0): outer code that loads a counting register,
 * may set the monitor's sticky mode, may issue a marked bundle (a READ)
 * and may push an output word or write the scratch RAM, then enters a
 * loop of 1 to 16 words with idle bundles, which may count the register
 * in either direction and test the result in either sense, load the
 * scratch RAM's address counter, count in a second register, or test an
 * input-FIFO line;
 * every exit returns to the outer code, which changes the count and
 * enters the loop again, so the program runs until a limit.
 */
void		seq_loops_random_program(uint64_t *rng, uint32_t core,
		    seq_loops_program_t *program);

/*
 * A random loop for core over rows that hold alike, for active
 * skipping, drawn from *rng (not 0): at the core's start address it
 * counts an address register up or down, compares it with a bound and
 * leaves when they are equal, issues a LOADB of the row the register
 * addresses, then some of a LOADA and a LOADI of that row and a STORE
 * of flag 7 to a fixed row, perhaps samples the global line, may pass
 * idle words, and jumps back. Its exit reloads the register and enters
 * the loop again, so the program runs until a limit. Over memory, flags
 * and latches that hold zero, a loop with the STORE and without the
 * LOADI is quiet after its first pass and eligible for an active
 * summary; the others are refused, a LOADI because it and the LOADB
 * load the same plane in turn, a loop without the STORE because its
 * MADDR lines end each pass at another row. The core starts with the
 * register at its first value; a machine that starts the core with
 * every register zero runs a first pass from zero. Returns the address
 * register's number.
 */
uint32_t	seq_loops_quiet_program(uint64_t *rng, uint32_t core,
		    seq_loops_program_t *program);

#endif /* CM2_TESTS_SEQ_LOOPS_H */

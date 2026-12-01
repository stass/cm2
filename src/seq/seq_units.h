/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The functional units of one sequencer core, each a pure function of
 * its inputs: the 2901 ALU, the branch conditions and the 2910 sequencer,
 * MADDR's lines and the bounds checkers, the FIFO rings, and the values a
 * core exports (its composite error, its lines and the host's view of
 * UCSR0 and UCSR1). seq_compute() calls them in the order of a cycle;
 * the tests call them one by one; and seq.c's batch operations, which
 * only the sequencer's own files call. Private to src/seq/
 * and its tests.
 */

#ifndef CM2_SEQ_SEQ_UNITS_H
#define CM2_SEQ_SEQ_UNITS_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/error.h>

#include "seq/microword.h"
#include "seq/seq.h"
#include "seq/seq_types.h"

/*
 * The ALU. One 32-bit step of the two IDT49C402A slices: the operands
 * DP-SOURCE selects, the function DP-ALU computes with DP-CN as carry in,
 * and what DP-DESTINATION writes. The core applies the writes to its
 * delta and latches status for the next word.
 */
typedef struct seq_alu_out {
	uint32_t		f;		/* the function's result */
	uint32_t		output;		/* the 2901 output: F, or A */
	uint32_t		reg_value;	/* register DP-B's new value */
	uint32_t		q_value;	/* Q's new value */
	seq_alu_status_t	status;		/* latched for the next word */
	bool			reg_write;	/* DP-B is written */
	bool			q_write;	/* Q is written */
	bool			shifts;		/* the file or Q shifts */
	/* the D bus is an operand or the value written into DP-B or Q */
	bool			dbus_used;
} seq_alu_out_t;

void		seq_alu(const microword_t *w, const seq_core_t *core,
		    uint32_t dbus, seq_alu_out_t *out);

/*
 * The carry out of function (a DP-ALU code) on operands r and s with
 * carry in cn: the 33-bit sum's carry for the three arithmetic functions,
 * the 2901's group terms for the five logic functions.
 */
bool		seq_alu_carry(uint8_t function, uint32_t r, uint32_t s,
		    bool cn);

/* Whether DP-ALU code function is one of the five logic functions. */
bool		seq_alu_is_logic(uint8_t function);

/*
 * The branch test. passes is meaningful unless stops is set, in which
 * case the condition has no source and the word raises stop.
 */
typedef struct seq_test {
	bool			passes;
	bool			stops;
	cm2_seq_stop_reason_t	stop;
} seq_test_t;

/*
 * Test BR-CNTL code condition, inverted when invert is set, against the
 * committed core and its committed lines.
 */
seq_test_t	seq_branch_test(const seq_core_t *core,
		    const cm2_seq_lines_t *lines, uint8_t condition,
		    bool invert);

/* Where the 2910 takes its next address from. */
typedef enum seq_next_source {
	SEQ_NEXT_MICRO_PC,	/* the executing address plus one */
	SEQ_NEXT_BUS,		/* D, the branch-address bus */
	SEQ_NEXT_COUNTER,	/* R, the register/counter */
	SEQ_NEXT_TOP,		/* the top of the stack */
	SEQ_NEXT_ZERO		/* JZ: address 0 */
} seq_next_source_t;

/* The 2910's state, which one instruction updates in place. */
typedef struct seq_2910_state {
	uint16_t	stack[SEQ_STACK_DEPTH];
	uint8_t		depth;		/* 0..33 */
	uint16_t	counter;	/* R */
} seq_2910_state_t;

/* What one 2910 instruction did. */
typedef struct seq_2910_out {
	uint16_t		next;		/* the next address */
	seq_next_source_t	source;
	bool			counter_loaded;	/* R took D */
	bool			stack_full;	/* a push left 33 entries */
	bool			empty_top;	/* the top of an empty stack */
} seq_2910_out_t;

/*
 * Execute SEQ-I code instruction with the test's result, D bus and
 * micro-PC, updating *state; out->empty_top means the next address would
 * be the top of an empty stack, which has no source.
 */
void		seq_2910(uint8_t instruction, bool passes, uint16_t bus,
		    uint16_t micro_pc, seq_2910_state_t *state,
		    seq_2910_out_t *out);

/*
 * MADDR. The twenty lines a load places 2901 output p on under
 * memory-size code 0, 1 or 2 (manual 5.3; SEQSCH sheet 29). Code 3 has no
 * source and is a bug in the caller here.
 */
uint32_t	seq_maddr_lines(uint32_t p, uint32_t code);

/* The outcome of the two bounds checkers on one ALU output. */
typedef struct seq_bounds {
	uint32_t	latch;		/* any of SEQ_UCSR1_BELOW, _BETWEEN, _ABOVE */
	bool		error;		/* latch is not 0 */
} seq_bounds_t;

/*
 * Compare bits 19:4 of output with the bound registers bound[0..3]: user
 * low and high, scratch low and high, every bound inclusive, each error
 * from its own comparisons (manual 5.6; SEQSCH sheet 30; rev-4-uwdefs,
 * LD MADDR).
 */
seq_bounds_t	seq_bounds_check(uint32_t output, const uint16_t bound[4]);

/* Whether two sets of MADDR lines differ on a row line (manual 5.4). */
bool		seq_maddr_rows_differ(uint32_t old_lines, uint32_t new_lines);

/*
 * The FIFO rings. The only code that reads or writes a ring's slots and
 * indices; each function checks the count first. seq_fifo_create()
 * (seq_fifo_alloc.c) makes a ring, cleared, or returns NULL when memory
 * runs out; seq_fifo_destroy() releases one and accepts NULL;
 * seq_fifo_bytes() is the host memory one takes, for the budget.
 */
seq_fifo_t	*seq_fifo_create(void);
void		seq_fifo_destroy(seq_fifo_t *fifo);
size_t		seq_fifo_bytes(void);
uint32_t	seq_fifo_count(const seq_fifo_t *fifo);
/*
 * The word offset places after the oldest (0: the oldest), without
 * removing it; false when the FIFO holds no such word.
 */
bool		seq_fifo_peek(const seq_fifo_t *fifo, uint32_t offset,
		    cm2_seq_word_t *word);
/* Append a word; false, changing nothing, when the FIFO is full. */
bool		seq_fifo_push(seq_fifo_t *fifo, const cm2_seq_word_t *word);
/* Remove the oldest word into *word; false when the FIFO is empty. */
bool		seq_fifo_pop(seq_fifo_t *fifo, cm2_seq_word_t *word);
void		seq_fifo_clear(seq_fifo_t *fifo);

/*
 * The output ring: the same functions over seq_ofifo_t, each word with
 * its quarter tag, which enters and leaves the ring with the word.
 * seq_ofifo_push() is the only way into the output chips.
 * seq_ofifo_create() is in seq_fifo_alloc.c too.
 */
seq_ofifo_t	*seq_ofifo_create(void);
void		seq_ofifo_destroy(seq_ofifo_t *ofifo);
size_t		seq_ofifo_bytes(void);
uint32_t	seq_ofifo_count(const seq_ofifo_t *ofifo);
bool		seq_ofifo_peek(const seq_ofifo_t *ofifo, uint32_t offset,
		    seq_ofifo_word_t *word);
bool		seq_ofifo_push(seq_ofifo_t *ofifo,
		    const seq_ofifo_word_t *word);
bool		seq_ofifo_pop(seq_ofifo_t *ofifo, seq_ofifo_word_t *word);
void		seq_ofifo_clear(seq_ofifo_t *ofifo);

/*
 * The quarter tag of a word pushed while the chip-select register holds
 * chip_select: the number, modulo 4, of the section of 2^section_shift
 * chips that holds the chip or board chip_select addresses.
 */
uint8_t		seq_quarter_tag(uint16_t chip_select, uint8_t section_shift);

/*
 * What a core exports, as functions of its registers. A core is running
 * when RUN is set, RESET is clear and it is not held at a breakpoint
 * (design 6.5).
 */
bool		seq_core_running(const seq_core_t *core);
/* The UCSR1 latches the core's UCSR0 masks let count (design 6.8). */
uint32_t	seq_counted_errors(const seq_core_t *core);
/* The composite error: a latch its UCSR0 mask lets count. */
bool		seq_composite_error(const seq_core_t *core);
/*
 * The OR of the composite errors of the cores whose bits are set in
 * mask, among cores[0..CM2_ARRAY_MAX_SECTIONS - 1]; *differs is set when
 * they differ. The one accessor for every combined error.
 */
bool		seq_group_error(const seq_core_t *cores, uint8_t mask,
		    bool *differs);
/*
 * The lines of a core with these registers and these counts in its input
 * and output chips (design 6.6, 7.2). The committed lines and the lines a
 * slot predicts both come from it.
 */
void		seq_lines_form(const seq_core_t *core, uint32_t ififo_count,
		    uint32_t ofifo_count, cm2_seq_lines_t *lines);
/* Whether two sets of lines are equal, provenance and exception included. */
bool		seq_lines_equal(const cm2_seq_lines_t *a,
		    const cm2_seq_lines_t *b);
/*
 * Compare a's and b's FIFO lines in list order. Returns true when all
 * agree; otherwise sets skew->line and the two values from the first
 * line that differs and returns false.
 */
bool		cm2_seq_fifo_lines_equal(const cm2_seq_lines_t *a,
		    const cm2_seq_lines_t *b, cm2_seq_skew_t *skew);

/*
 * The core fields the members of a group must agree on beside their FIFO
 * lines (design-partitions.md 1.3, design-state-schema.md 6.6). A group
 * POP moves a member's pending output word into its chips, so whether one
 * is held counts; its value does not, as the FIFO words' values do not.
 * The pending word is no line the Nexus or the FEBI sees, which is why
 * it sits here and not in cm2_seq_lines_t.
 */
#define SEQ_GROUP_CORE_FIELDS(X)	X(bool, ofifo_pending_valid)

/*
 * What a core shows its group; a shape step reads nothing else. The
 * lines' provenance and the composite error, which no group must agree
 * on, are not in it.
 */
typedef struct seq_group_state {
#define SEQ_GROUP_STATE_MEMBER(type, name)	type name;
	CM2_SEQ_FIFO_LINES(SEQ_GROUP_STATE_MEMBER)
	SEQ_GROUP_CORE_FIELDS(SEQ_GROUP_STATE_MEMBER)
#undef SEQ_GROUP_STATE_MEMBER
} seq_group_state_t;

/*
 * The FIFO lines of a core whose input and output chips hold these
 * counts, in reset or not, into the line members of *state; its core
 * fields are left as they are. seq_lines_form() and the shape steps
 * both take the lines from here.
 */
void		seq_fifo_lines(uint32_t ififo_count, uint32_t ofifo_count,
		    bool in_reset, seq_group_state_t *state);
/* The group state of a core with these registers and these lines. */
void		seq_group_state_form(const seq_core_t *core,
		    const cm2_seq_lines_t *lines, seq_group_state_t *state);
/*
 * The committed group state of core: seq_group_state_form() of its
 * registers and cm2_seq_lines(), formed from its FIFO counts directly.
 */
void		seq_group_state(const seq_t *seq, uint32_t core,
		    seq_group_state_t *state);
/*
 * The one in-step comparison, which the slot's check, the R0 check, the
 * sample-verdict check and the host commit's prediction check share:
 * true when a and b agree; otherwise sets skew->line and the two values
 * from the first difference, the FIFO lines in list order and then
 * SEQ_GROUP_CORE_FIELDS, and returns false.
 */
bool		seq_group_states_in_step(const seq_group_state_t *a,
		    const seq_group_state_t *b, cm2_seq_skew_t *skew);
/*
 * A host operation's shape step (design-state-schema.md 6.6): op's
 * outcome on a member whose group state is before, which passed the
 * operation's guard step, and the group state the member is left in,
 * from op and before alone. The host commit checks every member's
 * committed group state against it.
 */
typedef void	seq_shape_t(const cm2_seq_op_t *op,
		    const seq_group_state_t *before,
		    seq_group_state_t *after, cm2_seq_outcome_t *outcome);
/* The shape step of op's kind, applied to before. */
void		seq_host_shape(const cm2_seq_op_t *op,
		    const seq_group_state_t *before,
		    seq_group_state_t *after, cm2_seq_outcome_t *outcome);
/*
 * UCSR0 as a host reads it (design 5.4): the written bits, the run state,
 * the core's lines, its saved global and the returned global the read
 * samples, received_global.
 */
uint32_t	seq_ucsr0_compose(const seq_core_t *core,
		    const cm2_seq_lines_t *lines, bool received_global);
/*
 * UCSR1 as a host reads it (design 5.4): the latches, the composite
 * error, IFOR, the reserved bits and bit 31, NEXUS ERROR over the core's
 * group, which the caller forms with seq_group_error().
 */
uint32_t	seq_ucsr1_compose(const seq_core_t *core, bool group_error);
/*
 * Register 2 as a host reads it: bits 10:0 as written, bit
 * 11 0 and bits 31:12 1.
 */
uint32_t	seq_reg2_compose(const seq_core_t *core);

/*
 * The batch operations: steps that only the sequencer's own files take,
 * and the tests of those files. Each runs one batch whole: it opens the
 * batch, commits every core the batch expects exactly once, from data
 * indexed by core, and ends it in the stop transition, which compares
 * the running mask taken at the open with the run states after the
 * batch, gives every core that stopped slots_running 0, and checks the
 * relations beyond the registers of every core that entered (a pending
 * output word beside full output chips; under RESET, the reset image,
 * empty chips and the reset word's timing record pending, read in
 * env->timing), a broken one being a bug in seq.c that stops through
 * cm2_fatal(). Then, with drain set, the array executes everything
 * issued, and unless that stopped it every core that stopped gives its
 * section's halt sample at the next cycle to issue, in ascending order,
 * whatever an earlier sample raised. *stopped tells that the drain or,
 * in strict mode, a halt sample stopped the array; the commit stays
 * applied.
 *
 * Each returns with no batch open, which it checks; an open batch then
 * is a bug in seq.c and stops through cm2_fatal(). Called while a
 * restore's batch is open, each fails at its open with CM2_ERR_INTERNAL
 * and changes nothing. A refusal after the open is a bug in seq.c or its
 * caller: CM2_ERR_INTERNAL, the batch discarded, and the machine has
 * failed, as after a failed array call.
 */

/* What an entry point requires of the sequencer it enters. */
typedef enum seq_entry {
	SEQ_ENTRY_RUN,		/* a slot, host operation or skip: no batch */
	SEQ_ENTRY_RESTORE	/* seq_restore_state(): fresh, no batch */
} seq_entry_t;

/*
 * The first step of every entry point (seq_slot(), cm2_seq_commit(),
 * cm2_seq_route_changed(), seq_skip_apply() and seq_restore_state()).
 * Refuses with CM2_ERR_INTERNAL a failed sequencer, naming its first
 * failure; and, failing the sequencer, a call inside another entry
 * point, as from the slot observer, whose batch it leaves to the outer
 * entry point, and for SEQ_ENTRY_RESTORE a sequencer any entry point has
 * entered since its creation. Otherwise marks the sequencer used and
 * inside an entry point, and changes nothing else. A batch opens only
 * inside an entry point seq_enter() admitted, and none survives it, so a
 * batch open at an entry is a bug in seq.c that stops through
 * cm2_fatal(); a tested batch operation is entered the same way.
 */
cm2_status_t	seq_enter(seq_t *seq, seq_entry_t entry, cm2_error_t *error);

/*
 * The last step of every entry point seq_enter() admitted: ends the
 * entry point and returns status. Any status but CM2_OK fails the
 * sequencer: a batch still open is discarded without its end, and
 * *error (or, with error NULL, a message naming the status) becomes the
 * first failure unless the sequencer has one. After CM2_OK no batch may
 * be open; one is a bug in seq.c that stops through cm2_fatal().
 */
cm2_status_t	seq_leave(seq_t *seq, cm2_status_t status,
		    const cm2_error_t *error);

/* One executing core's slot, as the slot's batch commits it. */
typedef struct seq_slot_commit {
	const seq_delta_t	*delta;
	const seq_effects_t	*fx;
} seq_slot_commit_t;

/*
 * The slot's batch, phase 4 of seq_slot(): keyed by start_tick and
 * expecting executed, which must be the running mask; each executing
 * core's memory effects (the holding-register refill, the output push,
 * the scratch-RAM write) and then its delta, from commits[core]. The
 * commit decides nothing: a record with a stop, a core that is not
 * running, or an effect the memories cannot take is a bug in the caller
 * and stops through cm2_fatal().
 */
cm2_status_t	seq_slot_batch(seq_t *seq, const seq_env_t *env,
		    uint64_t start_tick, uint8_t executed,
		    const seq_slot_commit_t commits[CM2_ARRAY_MAX_SECTIONS],
		    bool drain, bool *stopped, cm2_error_t *error);

/* A control-store word a host commit stores: a fourth UCCSD write's. */
typedef struct seq_store_word {
	cm2_microword_t	raw;
	uint16_t	address;
} seq_store_word_t;

/*
 * One host operation, as its batch commits it on every member. A fourth
 * UCCSD write stores each member's own assembled word at its own host
 * address, which members whose UCCSA or cursor differ do not share, so
 * the words are indexed by core.
 */
typedef struct seq_host_batch {
	cm2_seq_op_kind_t	kind;
	uint8_t			cores;		/* the members; 0 for a STOP */
	int8_t			source;		/* a POP's: prepared->source */
	uint8_t			stores;		/* bit x: core x stores */
	seq_core_t		registers[CM2_ARRAY_MAX_SECTIONS]; /* R, W */
	seq_store_word_t	store[CM2_ARRAY_MAX_SECTIONS];	/* W */
	cm2_seq_word_t		word;		/* a PUSH's */
} seq_host_batch_t;

/*
 * seq_core_check() of what a host commit of registers would leave core
 * with, as the stop transition leaves it: the reset image while RESET is
 * set, and slots_running the committed count, or 0 on a core that does
 * not run after the write. A refusal names the register in *error. Pure:
 * cm2_seq_commit() asks it of every member before the batch opens, and
 * the batch's commit asks it again.
 */
cm2_status_t	seq_host_registers_check(const seq_t *seq, uint32_t core,
		    const seq_core_t *registers, cm2_error_t *error);

/* What a host batch did: the source's pop, the members' push outcome. */
typedef struct seq_host_done {
	cm2_seq_word_t		 word;
	bool			 popped;
	cm2_seq_outcome_t	 outcome;
} seq_host_done_t;

/*
 * The host operation's batch: keyed by the host generation plus one,
 * which it then advances the generation to, and expecting batch->cores.
 * Each member, in ascending order:
 * - PUSH: the word into the input chips when seq_ififo_push_outcome()
 *   accepts it;
 * - POP: the oldest output word out, then a pending output word into
 *   the place it freed, behind every word before it (reading
 *   seq-ofifo-model); empty chips pop nothing;
 * - READ and WRITE: registers[core] installed, slots_running kept, and
 *   store[core] written to the store when bit core of stores is set.
 *   Registers with RESET set are installed as their reset image with
 *   both FIFOs' chips emptied, whether or not the write sets RESET anew,
 *   and the pending timing record of that member's section returns to
 *   the reset word's. Registers that are not canonical as the stop
 *   transition will leave them are CM2_ERR_INTERNAL naming the register.
 * done holds the word and flag the pop of batch->source removed, a
 * member of a POP's group, and the lowest member's push outcome. With no
 * member (a STOP) the batch opens and ends with no commit. No drain.
 */
cm2_status_t	seq_host_batch(seq_t *seq, const seq_env_t *env,
		    const seq_host_batch_t *batch, seq_host_done_t *done,
		    bool *stopped, cm2_error_t *error);

/*
 * The skip's batch: keyed by key, the first skipped slot's start, and
 * expecting cores, which must run. Each covered core takes the 2901
 * register file and the monitor's count from registers[core], every other
 * register keeping its committed value, so a skip can change nothing
 * else; a count out of range is CM2_ERR_INTERNAL. No drain, and no core
 * stops: a stop at its end is a bug in seq.c and stops through
 * cm2_fatal().
 */
cm2_status_t	seq_skip_batch(seq_t *seq, const seq_env_t *env,
		    uint64_t key, uint8_t cores,
		    const seq_core_t registers[CM2_ARRAY_MAX_SECTIONS],
		    cm2_error_t *error);

/*
 * Whether the word a core executes next sends the array nothing by
 * itself, as seq_compute() takes it in own_idle: with UCSR0 bit 3
 * (DIAGNOSTIC MODE) set, cm2_array_record_idle() of the word's own
 * record, microword_form() of w with a zeroed datapath view; the reset
 * word's own record is the idle record; true with the bit clear. Pure.
 */
bool		seq_own_idle(const cm2_array_t *array, const seq_core_t *core,
		    const microword_t *w);

/*
 * The 18-bit micro-address of core's next word: the bank bits UA<17:16>
 * above next_address. Pure.
 */
uint32_t	seq_next_micro_address(const seq_core_t *core);

/*
 * Hold core before the word raw, the store's word at address in core's
 * bank, when that word has BREAKPOINT set and returns true: sets
 * breakpoint_held and, when save_image is set, saves the trap image, the
 * word's 18-bit micro-address and raw word (reading seq-breakpoint-hold).
 * Otherwise returns false and changes nothing. The slot that chooses such
 * a word and the host write that starts a core on one both decide by it;
 * the slot taking vector 0 or 3 keeps the image the trap saved.
 */
bool		seq_breakpoint_hold(seq_core_t *core, const cm2_microword_t *raw,
		    uint16_t address, bool save_image);

/* The host generation: the identity of the last host operation. Pure. */
uint64_t	seq_host_generation(const seq_t *seq);

/*
 * Advance the host generation by one and return it: the identity of the
 * host operation whose batch seq_host_batch() has just opened, which
 * every one of its commits carries.
 */
uint64_t	seq_host_generation_advance(seq_t *seq);

/*
 * A section's error marks: bit d set when the may_raise_error mark of the
 * section's d-th last bundle (0: the newest) was set, or when a restore
 * set them all. They decide only whether a slot makes an error
 * inspection, never a value, so they are not canonical, belong to no
 * batch and stay out of snapshots and the slot environment.
 * seq_error_marks_shift() is the one way an issued bundle enters them:
 * each section the bundle clocks shifts its marks by one bundle and
 * takes the bundle's mark as the newest; every issuer of a bundle that
 * clocks a section calls it. seq_error_marks_clear() clears a section's
 * marks once an inspection found no line pending. A section at or
 * beyond CM2_ARRAY_MAX_SECTIONS is a bug in the caller and stops
 * through cm2_fatal().
 */
#define SEQ_ERROR_MARKS		0x7u	/* one per bundle of the latency */

uint8_t		seq_error_marks(const seq_t *seq, uint32_t section);
void		seq_error_marks_shift(seq_t *seq, uint8_t clocked,
		    bool may_raise_error);
void		seq_error_marks_clear(seq_t *seq, uint32_t section);

/*
 * Record stop as the run's stop, with its message text, which is copied
 * and truncated to CM2_MICROWORD_TEXT_MAX bytes. The first stop ends the
 * run, so a later one is a bug in the caller and stops through
 * cm2_fatal().
 */
void		seq_stop_raise(seq_t *seq, const cm2_seq_stop_t *stop,
		    const char *text);

/*
 * The registers a reset leaves core with (section 6.5): no half register
 * held and both cleared, no pending output word, the holding register
 * empty with its word kept, no pending trap, host trap request or trap
 * enable, OP 0, no breakpoint hold and the reset word next; every other
 * member keeps core's. The one definition of what a reset does to the
 * registers. Pure.
 */
void		seq_reset_image(const seq_core_t *core, seq_core_t *image);

#endif /* CM2_SEQ_SEQ_UNITS_H */

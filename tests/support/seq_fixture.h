/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * A sequencer without a scheduler, for tests and the fuzz target: the
 * machine's cores and memories, the pending timing records and the route
 * the slot environment needs, and a slot driver that computes every
 * running core from the same committed state and then commits each.
 *
 * The driver stands in for the scheduler, seq_slot(), so that the
 * computation can be tested on its own: it issues no bundle, calls no
 * cost model and identifies no store. Each slot's events are the
 * fixture's events member (one slot, nothing else, by default), and a
 * sampling core receives the samples the test hands in. It computes the
 * decision pass with every sample absent and, when the slot goes on, a
 * sampling pass for each core whose word needs samples, as the scheduler
 * does, and commits through seq_slot_batch(). Every batch goes through
 * the sequencer's batch operations, whose halt samples reach the
 * fixture's array, to which no bundle is issued, and whose idle test
 * answers the diagnostic-mode question; tests/support/seq_rig.h drives
 * the real scheduler.
 */

#ifndef CM2_TESTS_SEQ_FIXTURE_H
#define CM2_TESTS_SEQ_FIXTURE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/budget.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/inference.h>

#include "seq/microword.h"
#include "seq/seq.h"
#include "seq/seq_types.h"
#include "seq/seq_units.h"
#include "support/seq_form.h"

/* The scratch RAM of a rev-4 board [IMP p. 21]. */
#define SEQ_FIXTURE_SCRATCH_WORDS	16384
/* The CM clock the configuration accepts, CM2_CLOCK_HZ of config.c. */
#define SEQ_FIXTURE_CLOCK_HZ		7000000

typedef struct seq_fixture {
	seq_t				*seq;
	seq_form_t			*form;		/* an open restore's */
	cm2_budget_t			 budget;
	cm2_warning_log_t		 warnings;
	cm2_timing_state_t		 timing;	/* pending records */
	const cm2_timing_profile_t	*profile;
	cm2_chip_kind_t			*kinds;
	cm2_array_t			*array;
	cm2_nexus_route_t		 route;
	cm2_timing_events_t		 events;	/* each slot's events */
	seq_environment_view_t		 env;
	seq_env_t			 machine;	/* the batches' */
	cm2_fastpath_set_t		 fastpaths;
	uint32_t			 cores;
	uint64_t			 tick;		/* next slot's start */
} seq_fixture_t;

/* One field of a word under construction. */
typedef struct seq_field_value {
	microword_field_id_t	field;
	uint32_t		value;
} seq_field_value_t;

/* What one slot did, per core. */
typedef struct seq_fixture_slot {
	seq_delta_t	delta[CM2_ARRAY_MAX_SECTIONS];
	seq_effects_t	fx[CM2_ARRAY_MAX_SECTIONS];
	uint32_t	needed[CM2_ARRAY_MAX_SECTIONS];	/* SEQ_SAMPLE_ bits */
	uint8_t		executed;	/* bit x: core x computed the slot */
	uint8_t		halt_samples;	/* bit x: the slot stopped core x */
	int		stopped_core;	/* the lowest stopping core, or -1 */
	bool		committed;
	char		stop_text[CM2_MICROWORD_TEXT_MAX];	/* its stop's */
} seq_fixture_slot_t;

/*
 * A machine of cores sequencers, each core its own group, with the given
 * fast paths and an unlimited budget. Returns the creation's status.
 */
cm2_status_t	seq_fixture_init(seq_fixture_t *f, uint32_t cores,
		    cm2_fastpath_set_t fastpaths, cm2_error_t *error);
void		seq_fixture_fini(seq_fixture_t *f);

/*
 * Build a raw word from field values, every other field 0, with odd
 * parity. A value that does not fit its field is a bug in the test and
 * aborts.
 */
void		seq_word_build(cm2_microword_t *raw,
		    const seq_field_value_t *fields, size_t nfields);
/*
 * A restore of the fixture's machine, which the test's own changes go
 * into. seq_fixture_restore_open() takes the machine's saved form into
 * f->form (seq_form_take()), which the test edits;
 * seq_fixture_restore_core() sets one core's registers in it.
 * seq_fixture_restore_close() restores the form into a fresh sequencer
 * with the same parameters (seq_form_restore()), which replaces f->seq,
 * makes f->env again from it and returns the cores whose halt samples
 * the restore took: those not running. Pointers a test took into the
 * replaced sequencer (seq_core(), seq_memories_view()) do not survive
 * the close. What no saved form holds (the stop record, the error marks,
 * the loop summaries) starts afresh. Any refusal aborts.
 */
void		seq_fixture_restore_open(seq_fixture_t *f);
void		seq_fixture_restore_core(seq_fixture_t *f, uint32_t core,
		    const seq_core_t *registers);
uint8_t		seq_fixture_restore_close(seq_fixture_t *f);

/* Build a word and write it to core's store at address, in a restore. */
void		seq_fixture_put(seq_fixture_t *f, uint32_t core,
		    uint16_t address, const seq_field_value_t *fields,
		    size_t nfields);
/* Write a raw word to core's store at address, in a restore. */
void		seq_fixture_put_raw(seq_fixture_t *f, uint32_t core,
		    uint16_t address, const cm2_microword_t *raw);

/* A copy of core's committed registers. */
seq_core_t	seq_fixture_core(const seq_fixture_t *f, uint32_t core);
/* Core core's memories, as a slot reads them. */
seq_memories_view_t seq_fixture_memories(const seq_fixture_t *f,
		    uint32_t core);
/* The words in core's input chips and in its output chips. */
uint32_t	seq_fixture_ififo_count(const seq_fixture_t *f, uint32_t core);
uint32_t	seq_fixture_ofifo_count(const seq_fixture_t *f, uint32_t core);
/*
 * Install registers in a restore of their own, which checks them against
 * the chips and the pending timing record as they stand; aborts on
 * refusal. Returns the cores the restore left not running.
 */
uint8_t		seq_fixture_set_core(seq_fixture_t *f, uint32_t core,
		    const seq_core_t *registers);
/*
 * A host operation through seq_host_batch(), whose batch is seq_host_batch_t
 * as the caller filled it; aborts on refusal. Returns the cores the
 * operation stopped (running before it, not after) and fills *done.
 */
uint8_t		seq_fixture_host(seq_fixture_t *f,
		    const seq_host_batch_t *batch, seq_host_done_t *done);
/*
 * The batch operations, as an entry point calls them: seq_enter(), the
 * batch operation on f's machine, then seq_leave(), so a refusal fails
 * the sequencer. A slot's batch takes no drain. Each returns the
 * operation's status.
 */
cm2_status_t	seq_fixture_host_batch(seq_fixture_t *f,
		    const seq_host_batch_t *batch, seq_host_done_t *done,
		    bool *stopped, cm2_error_t *error);
cm2_status_t	seq_fixture_slot_batch(seq_fixture_t *f, uint64_t start_tick,
		    uint8_t executed,
		    const seq_slot_commit_t commits[CM2_ARRAY_MAX_SECTIONS],
		    bool *stopped, cm2_error_t *error);
cm2_status_t	seq_fixture_skip_batch(seq_fixture_t *f, uint64_t key,
		    uint8_t cores,
		    const seq_core_t registers[CM2_ARRAY_MAX_SECTIONS],
		    cm2_error_t *error);
/*
 * A host write of registers to core alone, as an operation of its own
 * (which keeps the committed slots_running); aborts on refusal. Returns
 * the cores it stopped.
 */
uint8_t		seq_fixture_host_write(seq_fixture_t *f, uint32_t core,
		    const seq_core_t *registers);
/*
 * Make core run from address with the reset word already executed, as
 * after a start whose reset word has run: RUN set, everything else as it
 * stands.
 */
void		seq_fixture_run_at(seq_fixture_t *f, uint32_t core,
		    uint16_t address);
/*
 * Push a word into core's input chips as the host does, through a PUSH
 * operation of its own; whether the chips took it.
 */
bool		seq_fixture_push(seq_fixture_t *f, uint32_t core,
		    uint32_t data, bool parity_ok);
/*
 * Append count words with good parity, data first_data, first_data + 1,
 * and so on, to one of core's FIFOs, in a restore of their own; aborts
 * on refusal.
 */
void		seq_fixture_fill(seq_fixture_t *f, uint32_t core,
		    seq_fifo_which_t which, uint32_t count,
		    uint32_t first_data);
/* Write one scratch word in a restore of its own; aborts on refusal. */
void		seq_fixture_scratch_write(seq_fixture_t *f, uint32_t core,
		    uint32_t address, uint32_t data, bool parity_ok);
/*
 * Pop the oldest output word as the host does, through a POP operation
 * of its own, which then moves a pending word into the chips; aborts on
 * refusal.
 */
bool		seq_fixture_pop(seq_fixture_t *f, uint32_t core,
		    cm2_seq_word_t *word);

/*
 * Copy fifo's words into *copy; whether fifo still holds them. The
 * output FIFO's take and compare each word's quarter tag too.
 */
void		seq_fixture_fifo_copy(const seq_fifo_t *fifo,
		    seq_fifo_copy_t *copy);
bool		seq_fixture_fifo_same(const seq_fifo_t *fifo,
		    const seq_fifo_copy_t *copy);
void		seq_fixture_ofifo_copy(const seq_ofifo_t *fifo,
		    seq_ofifo_copy_t *copy);
bool		seq_fixture_ofifo_same(const seq_ofifo_t *fifo,
		    const seq_ofifo_copy_t *copy);

/*
 * Run one slot of every running core. samples[x], if samples is not NULL,
 * is what core x's sampling pass receives (its taken member is masked to
 * what the word needs, plus SEQ_SAMPLE_ERRORS when the test sets it);
 * NULL takes no sample. A slot in which a core stops commits nothing.
 * The commits carry the fixture's tick, which a committed slot advances.
 * Returns whether the slot committed.
 */
bool		seq_fixture_slot(seq_fixture_t *f,
		    const seq_samples_t *samples, seq_fixture_slot_t *result);

/*
 * Random machines for the property tests and the fuzz target. Each
 * draws from *rng, a xorshift state that must not be 0, so a seed
 * replays the same machine.
 */
uint64_t	seq_fixture_random(uint64_t *rng);
/*
 * A canonical core: every register random within its schema bounds
 * (schema_random() over seq_core_fields[]) and the ALU status a legal
 * value; then
 * each group of related registers (the stack depth, the scratch counter,
 * the page mode, the traps and the pending reset word, UCSR0 with the
 * run state, the error latches and the host trap) assigned whole from
 * one of the states a run produces, the reset image under RESET, and the
 * pending output word clear.
 * running selects RUN set and RESET and the hold clear, with DIAGNOSTIC
 * MODE and a pending reset word rare; otherwise the core is halted, in
 * reset or held, with slots_running 0. A core that fails
 * seq_core_check() is a bug in the fixture and aborts.
 */
void		seq_fixture_random_core(uint64_t *rng, uint32_t scratch_words,
		    bool running, seq_core_t *core);
/*
 * A random raw word that is mostly defined: random bits, then each enum
 * field a defined code and each spare bit clear, each with probability
 * 15/16, BREAKPOINT rare, and odd parity with probability 31/32.
 */
void		seq_fixture_random_word(uint64_t *rng, cm2_microword_t *raw);
/*
 * Give every core, in one restore, random canonical registers, most of
 * them running, random input and output chips (empty, full and in
 * between; empty under RESET), a pending output word sometimes where one
 * can be, and a random scratch RAM with some bad parity; write random
 * words at the sixteen addresses from each core's next address. The
 * FIFOs' earlier words are replaced.
 */
void		seq_fixture_randomize(seq_fixture_t *f, uint64_t *rng);
/*
 * The part of seq_fixture_randomize() for one core of a saved form the
 * caller restores: random registers, FIFOs, scratch RAM and the sixteen
 * words from the core's next address.
 */
void		seq_fixture_random_form(seq_form_t *form, uint32_t core,
		    uint64_t *rng);

#endif /* CM2_TESTS_SEQ_FIXTURE_H */

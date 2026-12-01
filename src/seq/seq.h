/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The sequencer's internal interface: the interface between the
 * sequencer and the rest of libcm2 (the scheduler, the FEBI, snapshots
 * and the native API). No header outside libcm2 includes it.
 *
 * seq_slot() runs one slot of every running core in four phases, none of
 * which starts before the previous one has finished for every core:
 * inputs (the store's identity, the microcycle budget, each core's word),
 * compute (seq_compute(), first without samples and then, if the slot
 * goes on, again for the cores that sampled), effects (the bundle, the
 * slot's time and the performance monitors) and commit. seq_compute() is
 * pure: it reads the machine through the slot environment's view and
 * the core's memories view, both const, and writes only a delta of the
 * core's registers and an effects record of everything else.
 *
 * Every change to a core's registers or memories belongs to a commit
 * batch: one slot's commits, one host operation's, one skip's or one
 * restore's. The functions that open a batch, commit in one and end one
 * are private to seq.c, which calls them only inside one batch operation
 * per entry point: seq_slot_batch(), seq_host_batch() and
 * seq_skip_batch() of seq_units.h, and seq_restore_state(), each run one
 * batch whole and return with no batch open. A batch's end compares the
 * running mask taken at its open with the run states after it, and every
 * core that stopped takes its halt sample.
 *
 * A core's memories are private to seq.c: a slot reads them through
 * seq_memories_view(), and they change only inside a batch.
 */

#ifndef CM2_SEQ_SEQ_H
#define CM2_SEQ_SEQ_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/array.h>
#include <cm2/budget.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/microcode.h>
#include <cm2/sha256.h>

#include "core/schema.h"
#include "core/timing_impl.h"
#include "core/warning.h"
#include "seq/microword.h"
#include "seq/seq_types.h"

/* The machine's sequencers: their cores and memories. */
typedef struct seq seq_t;

typedef struct seq_params {
	cm2_fastpath_set_t	 fastpaths;
	cm2_warning_log_t	*warnings;	/* the machine's; not NULL */
	uint32_t		 cores;		/* 1, 2 or 4 */
	uint32_t		 scratch_words;	/* 16,384 on a rev-4 board */
	uint32_t		 clock_hz;	/* the CM clock */
	cm2_layout_t		 layout;	/* the configured FPUs' */
	/*
	 * The chips in each array section, a power of two up to 4,096: the
	 * machine sets it from cm2_array_section_chips(), the value by
	 * which the array places chips in sections, so an output word's
	 * quarter tag names the section that holds the chip its push
	 * addressed.
	 */
	uint32_t		 section_chips;
	bool			 strict;	/* an unknown store stops */
} seq_params_t;

/*
 * What a slot reaches outside the sequencer, lent by the scheduler for
 * the call: the array, the cost model's state and profile, the route of
 * committed R0, which no slot changes, and the machine's budget.
 * observer is NULL in a machine; a test sets it to see each executing
 * core's samples, delta and effects record. advance is the serial of the
 * driver's advance, which every advance increments first: an active
 * summary serves only the advance in which its log ended.
 */
typedef struct seq_slot_observer seq_slot_observer_t;

typedef struct seq_env {
	cm2_array_t			*array;
	cm2_timing_state_t		*timing;
	const cm2_timing_profile_t	*profile;
	const cm2_nexus_route_t		*route;
	cm2_budget_t			*budget;
	const seq_slot_observer_t	*observer;
	uint64_t			 advance;
} seq_env_t;

/*
 * Called once for each core that executes a committed slot, in ascending
 * core order, after the effects phase and before the slot's batch opens:
 * samples are those its computation received (taken 0 when it took
 * none), and delta and fx are what the commit installs.
 */
struct seq_slot_observer {
	void	*self;
	void	(*core_slot)(void *self, uint32_t core,
		    const seq_samples_t *samples, const seq_delta_t *delta,
		    const seq_effects_t *fx);
};

typedef enum seq_outcome {
	SEQ_RAN,		/* the slot committed */
	SEQ_HALTED,		/* no core runs: nothing happened */
	SEQ_STOPPED		/* a modeled stop; see seq_slot() */
} seq_outcome_t;

/* What one slot did, for the scheduler and the machine trace. */
typedef struct seq_slot_result {
	seq_outcome_t	outcome;
	uint64_t	cycle;		/* the slot's issue cycle */
	uint64_t	start_tick;	/* the slot's start */
	uint64_t	end_tick;	/* the next slot's start */
	uint8_t		executed;	/* the clocked mask */
	uint8_t		reset_word;	/* those that ran the reset word */
	bool		lines_changed;	/* the FEBI samples after the slot */
	bool		summary_made;	/* an eligible period ended here */
	const char	*summary_ended;	/* static: the lifetime rule, or NULL */
	const char	*period_refused; /* static: the clause, or NULL */
	uint32_t	address[CM2_ARRAY_MAX_SECTIONS];	/* 18 bits */
} seq_slot_result_t;

/*
 * Make the sequencers of a machine. Every core's raw store, decoded copy
 * and scratch RAM are charged to the budget's host memory before they
 * are allocated; a failure, CM2_ERR_BUDGET or CM2_ERR_NOMEM, leaves
 * nothing allocated or charged. A core starts as after a reset released
 * with RUN clear: halted, reset_word_next set, every register, FIFO,
 * scratch word and control-store word zero, its store dirty; no error
 * mark is set and no stop recorded. A count of cores other than 1, 2 or
 * 4, a scratch size other than a power of two up to 65,536, a layout
 * out of range, a section_chips that is no power of two up to 4,096 or a NULL
 * warning log is a bug in the caller (the configuration refuses such
 * machines) and stops through cm2_fatal().
 * The sequencers keep the warning log, which must outlive them.
 */
cm2_status_t	seq_create(const seq_params_t *params, cm2_budget_t *budget,
		    seq_t **seqp, cm2_error_t *error);
/*
 * Release the sequencers and their charge; NULL is accepted. It works
 * on any sequencer, a failed one or one with a restore begun and never
 * finished included, whose batch is discarded with the machine.
 */
void		seq_destroy(seq_t *seq, cm2_budget_t *budget);

/*
 * Run one slot of every running core (the four phases of the file
 * comment) and fill *result. Returns CM2_OK, or the status of a failed
 * array or store-digest call (CM2_ERR_NOMEM, CM2_ERR_INTERNAL), or
 * CM2_ERR_INTERNAL for a sample that changed a slot's verdict or a slot
 * asked for after the machine stopped; after any of these the machine has
 * failed. A stop is an outcome, not an error.
 *
 * A running core whose store is dirty is identified first: a store
 * outside the known-contents table, or of a layout the configured FPUs
 * contradict, adds a warning naming its digest to the warning log, or,
 * with strict set, stops with unknown-control-store. The microcycle
 * budget is checked next, and a slot that finds no microcycle left
 * stops with budget. A slot whose decision pass raises a stop, or that
 * would put a group out of step (gang-skew), stops too. Each of these
 * stops at the slot's start: no sample, no bundle, no time, nothing
 * committed; seq_stop_record() holds the stop, and the array is drained
 * through the bundles issued before it. A strict-mode stop the array
 * raises at one of the slot's samples stops it the same way, with the
 * stop in the array's record instead. With SEQ_STOPPED for a slot
 * stopped at its start, executed is 0, lines_changed clear and end_tick
 * equal to start_tick.
 *
 * A slot that goes on issues its bundle, is timed, charges its
 * microcycle and commits; if the bundle is marked may_stop, or always
 * with seq-run-ahead off, the array then executes it, and a stop it
 * raises makes the outcome SEQ_STOPPED with the slot committed and
 * timed, as does a strict-mode stop at a halt sample. For a slot that
 * committed, executed is the clocked mask, address[x] the 18-bit
 * micro-address core x executed for each core of executed and 0
 * otherwise, reset_word the cores that executed the reset word (address
 * 0), and lines_changed set when an executing core's record has
 * SEQ_FX_LINES. With seq-idle-skip on, summary_made, summary_ended and
 * period_refused are idle skipping's notes for the trace: summary_made
 * is set when a loop summary was made at the end of the slot;
 * summary_ended names the lifetime rule that ended one at the slot, and
 * period_refused the eligibility clause that refused the period the
 * slot completed or the log it ended, each a static string or NULL.
 * With SEQ_HALTED no other member is set.
 */
cm2_status_t	seq_slot(seq_t *seq, const seq_env_t *env,
		    seq_slot_result_t *result, cm2_error_t *error);

/*
 * The stop a slot raised, its cycle filled in, or NULL while none was:
 * the first stop of the run. A stop the array raised is in the array's
 * record.
 */
const cm2_seq_stop_t *seq_stop_record(const seq_t *seq);

/*
 * The message of the stop seq_stop_record() returns, or NULL while no
 * stop was raised: microword_explain()'s explanation of an undefined
 * word's faults, and otherwise one line. It names addresses, codes, line
 * names and register values; nothing else from the guest reaches it.
 */
const char	*seq_stop_text(const seq_t *seq);

/*
 * The sequencer's state digest (core/digest.h): the saved form
 * (src/seq/state.schema), each core's registers and memories and the host
 * generation, then seq_stop_digest() of the stop record. The store's dirty
 * flag, transient, and what is in no set (the loop summaries, the batch
 * and entry state, the error marks) are left out, so engines that model
 * the same machine, and a machine and its restore, digest alike. Pure.
 */
uint64_t	seq_state_digest(const seq_t *seq);

/*
 * Whether a and b, machines of the same numbers of cores and scratch
 * words, differ in the fields of set, the first difference in *difference.
 * The compared set, which engine pairs compare, includes the stop record,
 * in no set of the schema: whether a stop was raised and every value
 * seq_state_digest() folds of it. For tests. Pure.
 */
bool		seq_state_differs(const seq_t *a, const seq_t *b,
		    uint32_t set, cm2_schema_difference_t *difference);

/*
 * Write the sequencer's saved form, the generated encoding of its saved
 * set, to writer. A failed sequencer and an open batch are refused with
 * CM2_ERR_INTERNAL, and a stopped one, whose stop record no saved form
 * holds, with CM2_ERR_INVALID; a refusal writes nothing.
 */
cm2_status_t	seq_save(const seq_t *seq, const cm2_schema_writer_t *writer,
		    cm2_error_t *error);

/*
 * The longest saved form seq_save() writes for seq's machine, by which a
 * reader sizes its buffer before it reads the form. Pure.
 */
size_t		seq_saved_max_bytes(const seq_t *seq);

/*
 * The layout text's lines of the sequencer's saved form, the generated
 * layout of its root owner: a property of the build, which reads no
 * sequencer.
 */
void		seq_saved_layout(const cm2_schema_writer_t *writer);

/*
 * Restore every core's registers and memories and the host generation from
 * their saved form, seq_save()'s, of length bytes, into a sequencer fresh
 * from seq_create() that no entry point has entered, in one batch keyed 0
 * and expecting every core. The generated parse checks each element and
 * installs it through its one writer; then the batch's end refuses a core
 * whose registers break a relation with its memories or its section's
 * pending timing record, env->timing's (a pending output word beside
 * output chips with room; under RESET, a core off its reset image, words
 * in its chips, or a record other than the reset word's). Bad input (a
 * form longer than seq_saved_max_bytes(), truncated, with bytes left over,
 * or with a value or relation no run leaves) fails with CM2_ERR_INVALID
 * naming the field or relation, and leaves the state as seq_create() made
 * it; a sequencer not fresh, failed or inside another entry point is
 * refused with CM2_ERR_INTERNAL before anything changes. Any refusal fails
 * the sequencer, which the caller destroys. On success every section's
 * error marks are set, so each section's first slot makes an error
 * inspection, and every core restored not running gives its section's halt
 * sample, in ascending order; *stopped tells that a strict-mode halt
 * sample stopped the array, the restored state staying. A failed array
 * call returns its status, after which the machine has failed. It returns
 * with no batch open.
 */
cm2_status_t	seq_restore_state(seq_t *seq, const seq_env_t *env,
		    const uint8_t *bytes, size_t length, bool *stopped,
		    cm2_error_t *error);

uint32_t	seq_core_count(const seq_t *seq);
/* The parameters the sequencers were made with. */
const seq_params_t *seq_params_of(const seq_t *seq);
/* Core core's committed registers; core below seq_core_count(). */
const seq_core_t *seq_core(const seq_t *seq, uint32_t core);
/*
 * Core core's observed counts, for observers only: no slot, skip or
 * host operation reads them; core below seq_core_count().
 */
const seq_observed_t *seq_core_observed(const seq_t *seq, uint32_t core);
/*
 * Fill *view with core core's memories as a slot's computation may read
 * them: const pointers, made on each call from the one record of the
 * memories seq.c keeps, so no copy of its pointers outlives a change.
 */
void		seq_memories_view(const seq_t *seq, uint32_t core,
		    seq_memories_view_t *view);
/*
 * Core core's control store, for reading: the digest of the identity
 * check and the inspection of its words. Only seq.c holds a store it
 * can write.
 */
const seq_store_t *seq_core_store(const seq_t *seq, uint32_t core);
/*
 * Mark core's store identified, as found: keep found, its digest and the
 * identity and verdict seq_known_identify() gave, as the core's last
 * identification for observers, empty the core's ring of newest
 * macroinstructions, keeping their count, and clear the store's dirty
 * flag. None of it is canonical, and none belongs to a batch.
 */
void		seq_core_store_identified(seq_t *seq, uint32_t core,
		    const seq_identified_t *found);

/*
 * Fill *view with the slot environment as the machine keeps it: the
 * sequencer's cores and host generation, the cost model's pending record
 * of each section in pending[0..CM2_ARRAY_MAX_SECTIONS - 1], and the
 * route of committed R0. The view points into its arguments, which must
 * outlive it.
 */
void		seq_environment_view(const seq_t *seq,
		    const cm2_timing_record_t *pending,
		    const cm2_nexus_route_t *route,
		    seq_environment_view_t *view);

/*
 * Allocate a store of CM2_CONTROL_STORE_WORDS zero words and their
 * decodes, marked dirty; NULL, with nothing allocated, when memory runs
 * out. seq_store_destroy() releases one and accepts NULL.
 */
seq_store_t	*seq_store_create(void);
void		seq_store_destroy(seq_store_t *store);
/* The host memory one store takes, its arrays included. */
size_t		seq_store_bytes(void);
/*
 * The one writer of a control store: store the raw word at address and
 * its decode in the decoded copy, and mark the store dirty, so that the
 * next slot the core runs identifies it. seq.c alone calls it on a
 * machine's stores.
 */
void		seq_store_write(seq_store_t *store, uint16_t address,
		    const cm2_microword_t *raw);
/* Whether the store was written since seq_store_identified(). */
bool		seq_store_dirty(const seq_store_t *store);
/* Clear the store's dirty flag: its digest has been identified. */
void		seq_store_identified(seq_store_t *store);
/* The store's raw words and their decodes, for reading. */
const cm2_microword_t *seq_store_raw(const seq_store_t *store);
const microword_t *seq_store_decoded(const seq_store_t *store);
/* The digest of a store's 65,536 raw words (cm2_microword_sha256()). */
cm2_status_t	seq_store_digest(const seq_store_t *store,
		    cm2_fastpath_set_t fastpaths, cm2_sha256_digest_t *digest,
		    cm2_error_t *error);
/*
 * The decoded word at address: the predecoded copy with the fast path
 * microword-predecode, otherwise the raw word decoded into *scratch.
 * Either way the result equals microword_decode() of the raw word.
 */
const microword_t *seq_fetch(const seq_memories_view_t *mem,
		    uint16_t address, cm2_fastpath_set_t fastpaths,
		    microword_t *scratch);

/*
 * The array samples the word core executes needs (SEQ_SAMPLE_READ_DATA,
 * SEQ_SAMPLE_GLOBAL); the error sample is the scheduler's to decide. A
 * core whose next slot runs the reset word, and an undefined word, need
 * none. w is the word at the core's next address.
 */
uint32_t	seq_samples_needed(const seq_environment_view_t *env,
		    uint32_t core, const microword_t *w);
/*
 * The members of core's group whose global source is the array, whose
 * sections' global lines a slot that needs the returned global samples,
 * members that do not run included.
 */
uint8_t		seq_global_sample_cores(const seq_environment_view_t *env,
		    uint32_t core);

/*
 * One core's slot: pure. It reads the machine through env and mem, its
 * word w and its samples, and writes only *delta and *fx. core is a
 * running core; w is its word at next_address and is not read while the
 * core's next slot runs the reset word. own_idle is seq_own_idle() of
 * the executing word, which the slot's first phase asks of the array.
 * samples->taken holds the samples the slot took, or 0 in the decision
 * pass, where every sample reads 0. A word whose execution has no source
 * becomes a stop in fx, and then fx holds nothing else.
 */
void		seq_compute(const seq_environment_view_t *env, uint32_t core,
		    const seq_memories_view_t *mem, const microword_t *w,
		    bool own_idle, const seq_samples_t *samples,
		    seq_delta_t *delta, seq_effects_t *fx);

/*
 * seq_compute() that also writes, into text, the message of the stop it
 * raises: microword_explain()'s explanation of an undefined word's
 * faults, and otherwise one line naming the core, what its word does and
 * the word's address. text is always terminated, and empty when no stop
 * is raised. Its other outputs are seq_compute()'s on the same inputs;
 * seq_compute() formats no message, so the scheduler reruns the one core
 * whose stop it raises through this to write that stop's message.
 */
void		seq_compute_stop(const seq_environment_view_t *env,
		    uint32_t core, const seq_memories_view_t *mem,
		    const microword_t *w, bool own_idle,
		    const seq_samples_t *samples, seq_delta_t *delta,
		    seq_effects_t *fx, char *text, size_t size);

/*
 * The monitor's count after slots with these events: core's count plus
 * what its committed mode and one-slot count (pm_next) count, modulo
 * 2^40. section is the core's. events are those of one slot, or of slots
 * during which the mode stayed fixed and pm_next was none; a one-slot
 * count with more than one slot in events is a bug in the caller and
 * stops through cm2_fatal().
 */
uint64_t	seq_pm_advance(const seq_core_t *core,
		    const cm2_timing_events_t *events, uint32_t section);

/*
 * What one application of a summary did, for the machine trace: whether
 * the summary was active, the periods and slots applied, for an active
 * summary the slots its evaluation computed over the periods applied,
 * and why nothing or no further period was applied, with the slot of the
 * period that failed (refused NULL when the time, the budget, the cycle
 * limit or the chunk bounded the periods, or for an idle summary).
 */
typedef struct seq_skip_result {
	bool		 active;
	uint64_t	 periods;
	uint64_t	 slots;
	uint64_t	 computed;
	const char	*refused;	/* static, or NULL */
	uint32_t	 refused_slot;
} seq_skip_result_t;

/*
 * Apply the summary at the running cores' heads, idle or active, every
 * slot it skips beginning before limit_tick, and fill *result. It
 * applies nothing, opens no batch and reports 0 periods with no summary
 * at its head; for an idle summary, when the head re-check fails (an
 * environment there that is not the summary's head's but for the
 * counting registers and monitor counts, or a tested count whose
 * observed result was 0) or a tested count allows no period; for an
 * active summary, when it carries another advance's serial than
 * env->advance, when the host generation differs from the log's, when
 * the array refuses its token, or when no period passes the evaluation;
 * and for either, when limit_tick is at or before the next slot's start,
 * when the budget or the cycle limit allows no period, or when the cost
 * model's period advance allows no whole period before limit_tick. Such
 * a call changes no machine state, though as an entry point it marks the
 * sequencer used, so a restore no longer begins on it.
 * Otherwise it advances the cost model's state, draws the slots'
 * microcycles, issues the periods' bundles through cm2_array_repeat()
 * (idle) or cm2_array_quiet_repeat() (active), shifts the error marks
 * as the issued bundles would, and installs each covered core's counting
 * or varying register and monitor count through seq_skip_batch(), keyed
 * by the first skipped slot's start; no core stops and no observer is
 * called. An entry point (seq_enter()): its failures are the funnel's
 * refusals, CM2_ERR_INTERNAL for a call after the run stopped or for
 * repeated bundles the array did not find idle, and the array repeat's
 * or quiet repeat's and the batch's. Any failure fails the sequencer for
 * good, so a skip applied part way is never built on.
 */
cm2_status_t	seq_skip_apply(seq_t *seq, const seq_env_t *env,
		    uint64_t limit_tick, seq_skip_result_t *result,
		    cm2_error_t *error);

/* Whether a batch is open. Pure. */
bool		seq_batch_is_open(const seq_t *seq);

/*
 * The sequencer's first failure, or NULL while it has not failed. An
 * entry point that returns any status but CM2_OK fails the sequencer,
 * and every later entry point is refused naming this error; snapshot
 * save refuses a failed sequencer through it. The readers keep working,
 * each core holding its last committed state, and seq_destroy() releases
 * the machine. Pure.
 */
const cm2_error_t *seq_failure(const seq_t *seq);

/*
 * The cores that run: RUN set, RESET clear and not held, derived from
 * the committed registers. Pure.
 */
uint8_t		seq_running_mask(const seq_t *seq);

/*
 * What a host push into core core's input chips does: CM2_SEQ_STOP for
 * a core in reset (the stop push-in-reset), CM2_SEQ_DROPPED for chips
 * holding 512 words (the holding register's place does not count),
 * otherwise CM2_SEQ_ACCEPTED. Pure: the host interface's preparation and
 * the host batch's push both decide by it.
 */
cm2_seq_outcome_t seq_ififo_push_outcome(const seq_t *seq, uint32_t core);

/*
 * The host interface, in seq_hostops.c. Every host operation names its
 * host, below CM2_NEXUS_HOSTS, and goes through cm2_seq_sample(),
 * cm2_seq_prepare() and cm2_seq_commit(); an operation whose host, kind or
 * register is out of range, or a UCSR1 write, is a bug in the FEBI and
 * stops through cm2_fatal(). route is the route of committed R0, or for
 * the in-step check the route an R0 write would leave, and names no
 * sequencer the machine lacks.
 *
 * Take the samples op rests on, at the access cut and before its
 * preparation: for a UCSR0 READ, the global lines of each member of its
 * group whose global source is the array; for any other operation,
 * nothing, with no array call. It observes the array only when such a
 * member exists, and the array records the readings the samples rest
 * on; samples->stopped tells that a strict-mode stop at a sample stopped
 * the array. samples->epoch is the derived epoch of the state they were
 * taken in. It changes no sequencer state; a failed observe returns the
 * array's status, after which the machine has failed.
 */
cm2_status_t	cm2_seq_sample(const seq_t *seq, const seq_env_t *env,
		    const cm2_nexus_route_t *route, const cm2_seq_op_t *op,
		    cm2_seq_samples_t *samples, cm2_error_t *error);

/*
 * Resolve op's target from route and prepare the operation on every
 * core of it. Pure: reads committed state, route, timing, op and the
 * samples cm2_seq_sample() took for op at this cut, whose epoch must be
 * the current one (another stops through cm2_fatal()), and writes only
 * *prepared.
 */
void		cm2_seq_prepare(const seq_t *seq,
		    const cm2_nexus_route_t *route,
		    const cm2_timing_state_t *timing,
		    const cm2_seq_op_t *op, const cm2_seq_samples_t *samples,
		    cm2_seq_prepared_t *prepared);

/*
 * Perform a prepared operation once, on every core of its group, an
 * entry point (seq_enter()). A preparation whose epoch is not the
 * current one (stale, or committed already), an outcome other than
 * ACCEPTED or STOP or other than the one the state gives, a commit
 * after the sequencer or the array stopped the run, or registers
 * seq_core_check() refuses fail with CM2_ERR_INTERNAL before anything
 * changes; a batch report that differs from the preparation
 * fails the same way after the batch. Any failure fails the sequencer.
 * A STOP records the stop, changes no core and sets committed->stopped;
 * an ACCEPTED operation's halt samples may set it too.
 * committed->lines_changed tells that a member's lines changed.
 */
cm2_status_t	cm2_seq_commit(seq_t *seq, const seq_env_t *env,
		    const cm2_seq_prepared_t *prepared,
		    cm2_seq_committed_t *committed, cm2_error_t *error);

/* The lines host's HSTAT, interrupts and credit read. Pure. */
void		cm2_seq_host_lines(const seq_t *seq,
		    const cm2_nexus_route_t *route, uint32_t host,
		    cm2_seq_lines_t *lines);

/* One core's lines from committed state, for inspection. Pure. */
void		cm2_seq_lines(const seq_t *seq, uint32_t core,
		    cm2_seq_lines_t *lines);

/*
 * Whether every group of route is in step, by committed group states: each
 * member's FIFO lines and whether it holds a pending output word. On false,
 * *skew names the lowest group out of step. Pure.
 */
bool		cm2_seq_route_in_step(const seq_t *seq,
		    const cm2_nexus_route_t *route, cm2_seq_skew_t *skew);

/*
 * An R0 write committed: advance the host generation, which ends every
 * loop summary and every preparation made under the old route. An entry
 * point (seq_enter()): a failed sequencer, a call inside another entry
 * point or one while a restore's batch is open fails with
 * CM2_ERR_INTERNAL, changing nothing, and fails the sequencer.
 */
cm2_status_t	cm2_seq_route_changed(seq_t *seq, cm2_error_t *error);

/*
 * The next slot's start tick while a core of the prepared operation's
 * group runs; else UINT64_MAX. Pure.
 */
uint64_t	cm2_seq_next_change(const seq_t *seq,
		    const cm2_seq_prepared_t *prepared,
		    const cm2_timing_state_t *timing);

/*
 * The port's operations over a machine's sequencer (seq_febi.c), which the
 * FEBI calls through cm2_seq_port_ops_t with a seq_febi_t as its context:
 * each operation is the cm2_seq_ function of its name with the context's
 * sequencer and environment bound, and converts nothing. The machine owns
 * the context and the environment it points at, which outlive the FEBI.
 */
typedef struct seq_febi {
	seq_t		*seq;
	const seq_env_t	*env;
} seq_febi_t;

extern const cm2_seq_port_ops_t seq_febi_ops;

/*
 * Read one register of core by its member name in the register list
 * (seq_inspect.c): index selects an array element, a flag of status in
 * SEQ_ALU_STATUS_FLAGS order, or a 32-bit word of a microword register,
 * and is 0 for any other register; or one of the pseudo-registers
 * "micro-address" (seq_next_micro_address()), "run-state" (the derived
 * cm2_seq_run_state_t), "ififo-count" and "ofifo-count" (the chips'
 * words), and "ififo-words" and "ofifo-words" (the core's observed
 * counts, seq_core_observed()). A core the sequencer lacks, an unknown
 * name or an index out of range fails with CM2_ERR_INVALID. It reads
 * sequencer state and the observed record only, and drains nothing.
 */
cm2_status_t	seq_register_read(const seq_t *seq, uint32_t core,
		    const char *name, uint32_t index, uint64_t *value,
		    cm2_error_t *error);

#endif /* CM2_SEQ_SEQ_H */

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The machine's sequencers: their creation, their committed cores and
 * memories, the slot environment's view of them, and every change to
 * them: a slot's commit, a host operation's, and restore.
 *
 * A core's run state is never stored as such: seq_core_running() derives
 * it from UCSR0's RUN and RESET and breakpoint_held. Every change to a
 * core's registers or memories belongs to a commit batch, which opens
 * explicitly (seq_batch_open()) and records the cores expected to
 * commit in it. The functions that open, commit in and end a batch are
 * static here, and only the batch operations call them, one for each
 * entry point: seq_slot_batch() for a slot's phase 4, seq_host_batch()
 * for a host operation, seq_skip_batch() for a skip, and
 * seq_restore_state() for a restore. Each runs its batch whole and checks
 * that none is open when it returns, so a double commit, an omitted
 * member or a skipped end cannot be expressed outside this file. Three
 * rules make the batch hold by construction:
 *
 * - write_core() is the only code that writes seq->cores[], and
 *   memories_to_write() the only code that hands out a core's memories
 *   for writing; both require the core to have entered the open batch;
 * - a core enters only through admit_commit(), which every writer asks
 *   first and which is pure, so a misuse is refused the same way
 *   whatever the record or the chips hold: the open batch must be of the
 *   writer's kind and key, expect the core, and not have taken its
 *   commit yet (a restore's memories are handed out by the schema's mut
 *   hook, which requires the core's registers restored first);
 * - a batch ends only when every core it expects has committed, and a
 *   host operation's key is the host generation it commits
 *   (seq_host_generation_advance()).
 *
 * The batch ends in seq_stop_transition(), or seq_restore_transition()
 * for a restore, which compares the running mask taken at the open with
 * the run states after the batch; the transition from running to not
 * running is found there, whatever caused it, so no cause of stopping
 * needs code of its own to take its halt sample (seq_commit_end(),
 * seq_restore_state()). The batch's end also checks the relations
 * between a core's registers and its FIFO chips and timing record, which
 * no single commit can see whole (memory_relation()); since a core
 * changes only after entering the batch, the cores that entered are all
 * the cores the check must cover.
 *
 * The memories are private to this file: the rest of libcm2 reads them
 * through seq_memories_view(), made on each call from the one struct,
 * and changes them only through the functions below.
 *
 * struct seq and struct seq_memories are the state schema's private
 * owners (src/seq/state.schema): the generated parse, encode, digest and
 * comparison reach their storage only through the hooks defined here,
 * whose writers are the same funnels, write_core() and
 * memories_to_write(), inside the restore's batch.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/budget.h>
#include <cm2/error.h>

#include "core/digest.h"
#include "core/internal.h"
#include "core/schema.h"
#include "seq/microword.h"
#include "seq/seq.h"
#include "seq/seq_skip.h"
#include "seq/seq_units.h"

/*
 * A core's memories, the state too large to copy into a delta: a private
 * owner of the state schema, whose struct the private include below
 * gives.
 */
typedef struct seq_memories seq_memories_t;

/* The kinds of commit batch, each with the key that names one. */
typedef enum seq_batch_kind {
	SEQ_BATCH_SLOT,		/* one slot; key: its start tick */
	SEQ_BATCH_HOST,		/* one host operation; key: its identity */
	SEQ_BATCH_SKIP,		/* one skip; key: its first slot's start */
	SEQ_BATCH_RESTORE,	/* one restore; key: 0 */
	SEQ_BATCH_KIND_COUNT
} seq_batch_kind_t;

static const char *const batch_names[SEQ_BATCH_KIND_COUNT] = {
	[SEQ_BATCH_SLOT] = "a slot's",
	[SEQ_BATCH_HOST] = "a host operation's",
	[SEQ_BATCH_SKIP] = "a skip's",
	[SEQ_BATCH_RESTORE] = "a restore's",
};

/* The open batch. All 0 between batches. */
typedef struct seq_batch {
	bool			open;
	seq_batch_kind_t	kind;
	uint64_t		key;		/* start tick, operation or 0 */
	uint8_t			expected;	/* bit x: core x must commit */
	uint8_t			committed;	/* bit x: core x entered */
	uint8_t			running_before;	/* the mask when it opened */
} seq_batch_t;

/*
 * Where the sequencer stands between and inside its entry points. used
 * and failed only ever become true: used once any entry point is
 * admitted, so a restore can tell a sequencer fresh from seq_create();
 * failed once any entry point returns a status other than CM2_OK, with
 * failure holding the first such error.
 */
typedef struct seq_entry_state {
	cm2_error_t	failure;	/* valid when failed */
	bool		inside;		/* an entry point is running */
	bool		used;
	bool		failed;
} seq_entry_state_t;

/*
 * struct seq and struct seq_memories, the state schema's private owners
 * (src/seq/state.schema), with their generated functions, all static:
 * the hooks they reach the storage through are defined below.
 */
#include "seq/seq_state_gen.inc"

static uint64_t	core_memory_bytes(uint32_t scratch_words);
static bool	allocate_core_memories(seq_memories_t *memories,
		    uint32_t scratch_words);
static void	free_core_memories(seq_memories_t *memories);
static void	install_power_up(seq_t *seq);
static void	check_core_index(const seq_t *seq, uint32_t core);
static uint8_t	all_cores(const seq_t *seq);
static void	open_batch(seq_t *seq, seq_batch_kind_t kind, uint64_t key,
		    uint8_t expected);
static cm2_status_t admit_commit(const seq_t *seq, seq_batch_kind_t kind,
		    uint64_t key, uint32_t core, cm2_error_t *error);
static cm2_status_t admit_end(const seq_t *seq, seq_batch_kind_t kind,
		    uint64_t key, cm2_error_t *error);
static cm2_status_t refuse_other_batch(const seq_t *seq,
		    seq_batch_kind_t kind, uint64_t key, const char *what,
		    uint32_t core, cm2_error_t *error);
static void	enter_batch(seq_t *seq, uint32_t core);
static void	write_core(seq_t *seq, uint32_t core,
		    const seq_core_t *registers);
static seq_memories_t *memories_to_write(seq_t *seq, uint32_t core);
static uint8_t	end_batch(seq_t *seq, uint8_t running_before);
static cm2_status_t refuse_entry(seq_t *seq, cm2_error_t *error,
		    const char *format, ...) CM2_PRINTFLIKE(3, 4);
static void	record_failure(seq_t *seq, cm2_status_t status,
		    const cm2_error_t *error);
static cm2_status_t leave_batch_operation(seq_t *seq, cm2_status_t status,
		    const char *operation);
static cm2_status_t memory_relation(const seq_t *seq, uint32_t core,
		    const cm2_timing_state_t *timing, cm2_error_t *error);
static cm2_status_t relation_refused(cm2_error_t *error, const char *owner,
		    uint32_t core, const char *field, uint64_t value,
		    const char *why);
static cm2_status_t seq_batch_open(seq_t *seq, seq_batch_kind_t kind,
		    uint64_t key, uint8_t expected, cm2_error_t *error);
static void	count_observed(seq_observed_t *observed,
		    const seq_effects_t *fx);
static cm2_status_t seq_commit_slot(seq_t *seq, uint32_t core,
		    uint64_t start_tick, const seq_delta_t *delta,
		    const seq_effects_t *fx, cm2_error_t *error);
static void	host_written(const seq_t *seq, uint32_t core,
		    const seq_core_t *registers, seq_core_t *written);
static cm2_status_t seq_host_commit_core(seq_t *seq, uint32_t core,
		    uint64_t operation, const seq_core_t *registers,
		    const seq_store_word_t *store, cm2_timing_state_t *timing,
		    cm2_error_t *error);
static cm2_status_t seq_ofifo_host_pop(seq_t *seq, uint32_t core,
		    uint64_t operation, cm2_seq_word_t *word, bool *popped,
		    cm2_error_t *error);
static cm2_status_t seq_ififo_host_push(seq_t *seq, uint32_t core,
		    uint64_t operation, const cm2_seq_word_t *word,
		    cm2_seq_outcome_t *outcome, cm2_error_t *error);
static cm2_status_t seq_skip_commit_core(seq_t *seq, uint32_t core,
		    uint64_t key, const seq_core_t *registers,
		    cm2_error_t *error);
static cm2_status_t seq_commit_end(seq_t *seq, const seq_env_t *env,
		    seq_batch_kind_t kind, uint64_t key, bool drain,
		    bool *stopped, cm2_error_t *error);
static cm2_status_t seq_stop_transition(seq_t *seq, seq_batch_kind_t kind,
		    uint64_t key, const cm2_timing_state_t *timing,
		    uint8_t *stopped, cm2_error_t *error);
static cm2_status_t restore_saved_form(seq_t *seq,
		    const cm2_timing_state_t *timing, const uint8_t *bytes,
		    size_t length, uint8_t *halted, cm2_error_t *error);
static cm2_status_t seq_restore_transition(seq_t *seq,
		    const cm2_timing_state_t *timing, uint8_t *stopped,
		    cm2_error_t *error);
static cm2_status_t take_halt_samples(cm2_array_t *array, uint8_t halted,
		    bool *stopped, cm2_error_t *error);
static uint64_t	seq_stop_digest(uint64_t digest, const seq_t *seq);
static void	digest_sink(void *self, const uint8_t *bytes, size_t length);

cm2_status_t
seq_create(const seq_params_t *params, cm2_budget_t *budget, seq_t **seqp,
    cm2_error_t *error)
{
	uint64_t charge;
	cm2_status_t status;
	seq_t *seq;

	if (params->cores != 1 && params->cores != 2 && params->cores != 4)
		cm2_fatal("%u sequencers: the configuration allows 1, 2 or 4",
		    (unsigned int)params->cores);
	if (params->scratch_words == 0 ||
	    params->scratch_words > SEQ_SCRATCH_WORDS_MAX ||
	    (params->scratch_words & (params->scratch_words - 1)) != 0)
		cm2_fatal("a scratch RAM of %u words is no power of two up to "
		    "65,536", (unsigned int)params->scratch_words);
	if ((int)params->layout < 0 || params->layout >= CM2_LAYOUT_COUNT)
		cm2_fatal("control-store layout %d out of range",
		    (int)params->layout);
	if (params->section_chips == 0 ||
	    params->section_chips > SEQ_SECTION_CHIPS_MAX ||
	    (params->section_chips & (params->section_chips - 1)) != 0)
		cm2_fatal("sections of %u chips: no power of two up to 4,096",
		    (unsigned int)params->section_chips);
	if (params->warnings == NULL)
		cm2_fatal("the sequencers need the machine's warning log");

	/* Charge first: a refused charge allocates nothing. */
	charge = sizeof(seq_t) +
	    params->cores * core_memory_bytes(params->scratch_words);
	status = cm2_budget_charge(budget, CM2_RESOURCE_HOST_MEMORY, charge,
	    error);
	if (status != CM2_OK)
		return (status);

	seq = calloc(1, sizeof(*seq));
	if (seq == NULL) {
		cm2_budget_release(budget, CM2_RESOURCE_HOST_MEMORY, charge);
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "no memory for the sequencers"));
	}
	seq->charged = charge;
	seq->params = *params;
	while ((UINT32_C(1) << seq->section_shift) < params->section_chips)
		seq->section_shift++;

	for (uint32_t x = 0; x < params->cores; x++) {
		if (!allocate_core_memories(&seq->core_memories[x],
		    params->scratch_words)) {
			seq_destroy(seq, budget);
			return (cm2_error_set(error, CM2_ERR_NOMEM,
			    "no memory for sequencer %u's control store and "
			    "scratch RAM", (unsigned int)x));
		}
	}

	install_power_up(seq);
	*seqp = seq;
	return (CM2_OK);
}

/*
 * An operation that failed may leave its batch open; the machine has
 * failed then, and is discarded here with the batch.
 */
void
seq_destroy(seq_t *seq, cm2_budget_t *budget)
{
	if (seq == NULL)
		return;
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++)
		free_core_memories(&seq->core_memories[x]);
	cm2_budget_release(budget, CM2_RESOURCE_HOST_MEMORY, seq->charged);
	free(seq);
}

/* The host memory one core's store, scratch RAM and FIFO rings take. */
static uint64_t
core_memory_bytes(uint32_t scratch_words)
{
	return ((uint64_t)seq_store_bytes() + (uint64_t)seq_fifo_bytes() +
	    (uint64_t)seq_ofifo_bytes() +
	    (uint64_t)scratch_words * sizeof(seq_scratch_word_t));
}

/*
 * Allocate one core's store, scratch RAM and FIFO rings, which
 * install_power_up() then fills. On failure the caller frees what was
 * allocated.
 */
static bool
allocate_core_memories(seq_memories_t *memories, uint32_t scratch_words)
{
	memories->control_store = seq_store_create();
	memories->scratch_ram = calloc(scratch_words,
	    sizeof(*memories->scratch_ram));
	memories->ififo_ring = seq_fifo_create();
	memories->ofifo_ring = seq_ofifo_create();
	return (memories->control_store != NULL &&
	    memories->scratch_ram != NULL && memories->ififo_ring != NULL &&
	    memories->ofifo_ring != NULL);
}

/*
 * Install the state of a machine fresh from seq_create(): each core's
 * registers as their power_up reset leaves them (halted, the reset word
 * next, every other value zero), each scratch word as its power_up reset
 * leaves it (zero with good parity), every control-store word as its
 * power_up reset leaves it (zero), both FIFOs empty and the host
 * generation 0. The store stays dirty, as every store write and a fresh
 * store leave it. seq_create() installs the state, and a refused restore
 * installs it again, so a refusal leaves the state as it found it.
 * Everything is written through the one writer of each part, in a
 * restore's batch that ends with nothing counted as running before it,
 * so it stops nothing; no error mark is set, since a fresh array has
 * asserted no error line.
 */
static void
install_power_up(seq_t *seq)
{
	seq_scratch_word_t scratch_word;
	cm2_microword_t store_word;
	seq_memories_t *memories;
	seq_core_t start;

	/*
	 * Zeroed first, padding included, so that no byte of what is
	 * installed is uninitialised: the generated parse starts each
	 * restored core and scratch word from the one installed here and
	 * writes its members only. C leaves padding unspecified after a
	 * member store, so nothing compares these structs byte for byte;
	 * they compare through the generated differs functions.
	 */
	bzero(&start, sizeof(start));
	bzero(&scratch_word, sizeof(scratch_word));
	seq_core_reset(&start, &seq->params, SEQ_CORE_RESET_POWER_UP);
	seq_scratch_word_reset(&scratch_word, &seq->params,
	    SEQ_SCRATCH_WORD_RESET_POWER_UP);
	cm2_microword_reset(&store_word, &seq->params,
	    CM2_MICROWORD_RESET_POWER_UP);
	open_batch(seq, SEQ_BATCH_RESTORE, 0, all_cores(seq));
	for (uint32_t x = 0; x < seq->params.cores; x++) {
		enter_batch(seq, x);
		write_core(seq, x, &start);
		memories = memories_to_write(seq, x);
		for (uint32_t a = 0; a < CM2_CONTROL_STORE_WORDS; a++)
			seq_store_write(memories->control_store, (uint16_t)a,
			    &store_word);
		for (uint32_t i = 0; i < seq->params.scratch_words; i++)
			memories->scratch_ram[i] = scratch_word;
		seq_fifo_clear(memories->ififo_ring);
		seq_ofifo_clear(memories->ofifo_ring);
		memories->writable = false;
	}
	seq->generation = 0;
	bzero(seq->error_marks, sizeof(seq->error_marks));
	(void)end_batch(seq, 0);
}

static void
free_core_memories(seq_memories_t *memories)
{
	seq_store_destroy(memories->control_store);
	free(memories->scratch_ram);
	seq_fifo_destroy(memories->ififo_ring);
	seq_ofifo_destroy(memories->ofifo_ring);
	memories->control_store = NULL;
	memories->scratch_ram = NULL;
	memories->ififo_ring = NULL;
	memories->ofifo_ring = NULL;
}

uint32_t
seq_core_count(const seq_t *seq)
{
	return (seq->params.cores);
}

const seq_params_t *
seq_params_of(const seq_t *seq)
{
	return (&seq->params);
}

const seq_core_t *
seq_core(const seq_t *seq, uint32_t core)
{
	check_core_index(seq, core);
	return (&seq->cores[core]);
}

const seq_observed_t *
seq_core_observed(const seq_t *seq, uint32_t core)
{
	check_core_index(seq, core);
	return (&seq->observed[core]);
}

void
seq_memories_view(const seq_t *seq, uint32_t core, seq_memories_view_t *view)
{
	const seq_memories_t *memories;

	check_core_index(seq, core);
	memories = &seq->core_memories[core];
	view->raw = seq_store_raw(memories->control_store);
	view->decoded = seq_store_decoded(memories->control_store);
	view->scratch = memories->scratch_ram;
	view->scratch_words = seq->params.scratch_words;
	view->ififo = memories->ififo_ring;
	view->ofifo = memories->ofifo_ring;
	view->section_shift = seq->section_shift;
}

const seq_store_t *
seq_core_store(const seq_t *seq, uint32_t core)
{
	check_core_index(seq, core);
	return (seq->core_memories[core].control_store);
}

void
seq_core_store_identified(seq_t *seq, uint32_t core,
    const seq_identified_t *found)
{
	check_core_index(seq, core);
	seq->observed[core].identified = *found;
	seq->observed[core].macros_kept = seq->observed[core].macros;
	seq_store_identified(seq->core_memories[core].control_store);
}

seq_skipper_t *
seq_skipper(seq_t *seq)
{
	return (&seq->skipper);
}

seq_active_t *
seq_skip_active(seq_t *seq)
{
	return (&seq->active);
}

uint64_t
seq_host_generation(const seq_t *seq)
{
	return (seq->generation);
}

uint64_t
seq_host_generation_advance(seq_t *seq)
{
	return (++seq->generation);
}

void
seq_environment_view(const seq_t *seq, const cm2_timing_record_t *pending,
    const cm2_nexus_route_t *route, seq_environment_view_t *view)
{
	view->core = seq->cores;
	view->pending = pending;
	view->route = route;
	view->host_generation = &seq->generation;
}

void
cm2_seq_lines(const seq_t *seq, uint32_t core, cm2_seq_lines_t *lines)
{
	const seq_memories_t *memories;

	check_core_index(seq, core);
	memories = &seq->core_memories[core];
	seq_lines_form(&seq->cores[core], seq_fifo_count(memories->ififo_ring),
	    seq_ofifo_count(memories->ofifo_ring), lines);
}

/*
 * The lines' values from seq_fifo_lines(), as cm2_seq_lines() takes
 * them, without the provenance and the composite error a group state
 * leaves out. Every member is assigned, and group states compare member
 * by member, so the padding needs no clearing.
 */
void
seq_group_state(const seq_t *seq, uint32_t core, seq_group_state_t *state)
{
	const seq_core_t *registers;
	const seq_memories_t *memories;

	check_core_index(seq, core);
	registers = &seq->cores[core];
	memories = &seq->core_memories[core];
	seq_fifo_lines(seq_fifo_count(memories->ififo_ring),
	    seq_ofifo_count(memories->ofifo_ring),
	    (registers->ucsr0_written & SEQ_UCSR0_RESET) != 0, state);
#define FROM_CORE(type, name)	state->name = registers->name;
	SEQ_GROUP_CORE_FIELDS(FROM_CORE)
#undef FROM_CORE
}

const cm2_seq_stop_t *
seq_stop_record(const seq_t *seq)
{
	return (seq->stopped ? &seq->stop : NULL);
}

const char *
seq_stop_text(const seq_t *seq)
{
	return (seq->stopped ? seq->stop_text : NULL);
}

void
seq_stop_raise(seq_t *seq, const cm2_seq_stop_t *stop, const char *text)
{
	if (seq->stopped)
		cm2_fatal("a %s stop raised after the run's %s stop",
		    cm2_seq_stop_name(stop->reason),
		    cm2_seq_stop_name(seq->stop.reason));
	seq->stop = *stop;
	(void)strlcpy(seq->stop_text, text, sizeof(seq->stop_text));
	seq->stopped = true;
}

uint8_t
seq_error_marks(const seq_t *seq, uint32_t section)
{
	if (section >= CM2_ARRAY_MAX_SECTIONS)
		cm2_fatal("section %u out of range", (unsigned int)section);
	return (seq->error_marks[section]);
}

void
seq_error_marks_shift(seq_t *seq, uint8_t clocked, bool may_raise_error)
{
	uint8_t marks;

	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++) {
		if ((clocked & (1u << s)) == 0)
			continue;
		marks = (uint8_t)(seq->error_marks[s] << 1);
		if (may_raise_error)
			marks |= 1u;
		seq->error_marks[s] = marks & SEQ_ERROR_MARKS;
	}
}

void
seq_error_marks_clear(seq_t *seq, uint32_t section)
{
	if (section >= CM2_ARRAY_MAX_SECTIONS)
		cm2_fatal("section %u out of range", (unsigned int)section);
	seq->error_marks[section] = 0;
}

/*
 * The schema's host reset of seq_core, whose rules are the reset image
 * (reading seq-reset-effects), applied to a copy. It reads no parameter,
 * which the assertion keeps true.
 */
_Static_assert(SEQ_CORE_CONTEXT_FREE, "seq_core's host reset reads no "
    "parameter");

void
seq_reset_image(const seq_core_t *core, seq_core_t *image)
{
	*image = *core;
	seq_core_reset(image, NULL, SEQ_CORE_RESET_HOST);
}

/*
 * Open a batch of kind for key before its first change, taking the
 * running mask then; expected is the mask of the cores that must commit
 * in it. The keys and masks are checked here, once, so every writer can
 * compare its own key with the open batch's: a slot's batch expects
 * exactly the cores that run, since every running core executes in every
 * slot; a host operation's key is the generation it is about to commit;
 * a skip covers only running cores; a restore restores every core. A
 * failed sequencer, a batch already open, or another key or mask, fails
 * with CM2_ERR_INTERNAL and changes nothing, so an entry point that a
 * nested call failed commits nothing more. Only an entry point
 * seq_enter() admitted opens a batch; anything else is a bug in this
 * file.
 */
static cm2_status_t
seq_batch_open(seq_t *seq, seq_batch_kind_t kind, uint64_t key,
    uint8_t expected, cm2_error_t *error)
{
	const seq_batch_t *open = &seq->batch;

	if (!seq->state.inside)
		cm2_fatal("%s batch opens outside an entry point",
		    batch_names[kind]);
	if (seq->state.failed)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "%s batch opens on a failed sequencer: %s",
		    batch_names[kind], seq->state.failure.message));
	if (open->open)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "%s batch (key %llu) opens while %s batch (key %llu) has "
		    "not ended", batch_names[kind], (unsigned long long)key,
		    batch_names[open->kind], (unsigned long long)open->key));
	if ((expected & ~all_cores(seq)) != 0)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "%s batch expects sequencers 0x%x of a machine of %u",
		    batch_names[kind], (unsigned int)expected,
		    (unsigned int)seq->params.cores));
	if (kind == SEQ_BATCH_SLOT && expected != seq_running_mask(seq))
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "a slot's batch expects sequencers 0x%x while 0x%x run",
		    (unsigned int)expected,
		    (unsigned int)seq_running_mask(seq)));
	if (kind == SEQ_BATCH_HOST && key != seq->generation + 1)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "a host operation's batch opens with key %llu, not the "
		    "next host generation %llu", (unsigned long long)key,
		    (unsigned long long)(seq->generation + 1)));
	if (kind == SEQ_BATCH_SKIP && (expected & ~seq_running_mask(seq)) != 0)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "a skip's batch covers sequencers 0x%x while 0x%x run",
		    (unsigned int)expected,
		    (unsigned int)seq_running_mask(seq)));
	if (kind == SEQ_BATCH_RESTORE &&
	    (key != 0 || expected != all_cores(seq)))
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "a restore's batch opens with key %llu expecting 0x%x; a "
		    "restore takes key 0 and every core",
		    (unsigned long long)key, (unsigned int)expected));
	open_batch(seq, kind, key, expected);
	return (CM2_OK);
}

bool
seq_batch_is_open(const seq_t *seq)
{
	return (seq->batch.open);
}

const cm2_error_t *
seq_failure(const seq_t *seq)
{
	return (seq->state.failed ? &seq->state.failure : NULL);
}

/*
 * The entry funnel. Every entry point, the functions that return a
 * status and can change the sequencer (seq_slot(), cm2_seq_commit(),
 * cm2_seq_route_changed(), seq_skip_apply() and seq_restore_state()),
 * begins with seq_enter() and returns through seq_leave(). Because every
 * return passes seq_leave(), any status but CM2_OK fails the sequencer
 * with no list of the places that can fail: a batch left open is
 * discarded, and the first failure is kept. A failed sequencer refuses
 * every later entry point at seq_enter(), before anything changes, so
 * nothing builds on a state a failure left half-made. The readers keep
 * working, for diagnosis.
 */
cm2_status_t
seq_enter(seq_t *seq, seq_entry_t entry, cm2_error_t *error)
{
	const seq_batch_t *open = &seq->batch;

	if (seq->state.failed)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "the sequencer has failed: %s",
		    seq->state.failure.message));
	/*
	 * A call from inside another entry point, as from the slot
	 * observer, would change the state the outer one computed from. It
	 * fails the sequencer but leaves the outer entry point's frame, and
	 * any batch it holds, to that entry point, whose next batch open
	 * refuses the failed sequencer.
	 */
	if (seq->state.inside)
		return (refuse_entry(seq, error, "an entry point called "
		    "inside another"));

	/*
	 * Every batch opens and ends inside one entry point, and seq_leave()
	 * discards one a refusal left, so none is open between them.
	 */
	if (open->open)
		cm2_fatal("an entry point while %s batch is open",
		    batch_names[open->kind]);
	switch (entry) {
	case SEQ_ENTRY_RUN:
		break;
	case SEQ_ENTRY_RESTORE:
		if (seq->state.used)
			return (refuse_entry(seq, error, "a restore of "
			    "a sequencer that has run since its creation; a "
			    "restore takes a fresh one"));
		break;
	default:
		cm2_fatal("sequencer entry %d out of range", (int)entry);
	}

	seq->state.used = true;
	seq->state.inside = true;
	return (CM2_OK);
}

cm2_status_t
seq_leave(seq_t *seq, cm2_status_t status, const cm2_error_t *error)
{
	if (!seq->state.inside)
		cm2_fatal("seq_leave() without an entry point admitted");
	seq->state.inside = false;
	if (status != CM2_OK) {
		bzero(&seq->batch, sizeof(seq->batch));
		record_failure(seq, status, error);
		return (status);
	}
	if (seq->batch.open)
		cm2_fatal("an entry point returns with %s batch open",
		    batch_names[seq->batch.kind]);
	return (CM2_OK);
}

/*
 * A refusal of seq_enter(): the error, formatted from format, goes to
 * *error and fails the sequencer, leaving any batch to the entry point
 * that holds it.
 */
static cm2_status_t
refuse_entry(seq_t *seq, cm2_error_t *error, const char *format, ...)
{
	char message[CM2_ERROR_MESSAGE_MAX];
	cm2_error_t refusal;
	va_list ap;

	va_start(ap, format);
	(void)vsnprintf(message, sizeof(message), format, ap);
	va_end(ap);
	(void)cm2_error_set(&refusal, CM2_ERR_INTERNAL, "%s", message);
	record_failure(seq, CM2_ERR_INTERNAL, &refusal);
	return (cm2_error_set(error, CM2_ERR_INTERNAL, "%s", message));
}

/*
 * Keep the sequencer's first failure: status with error's message, or a
 * message naming the status when the caller kept no error. A later
 * failure leaves the first.
 */
static void
record_failure(seq_t *seq, cm2_status_t status, const cm2_error_t *error)
{
	if (seq->state.failed)
		return;
	seq->state.failed = true;
	if (error != NULL && error->status == status)
		seq->state.failure = *error;
	else
		(void)cm2_error_set(&seq->state.failure, status, "an entry "
		    "point failed with status %d", (int)status);
}

/*
 * The four batch operations. Every batch opens and ends in one of them,
 * and each leaves no batch open on any return: its own batch ended, or,
 * after a refusal, discarded with a machine that has failed.
 */

cm2_status_t
seq_slot_batch(seq_t *seq, const seq_env_t *env, uint64_t start_tick,
    uint8_t executed, const seq_slot_commit_t commits[CM2_ARRAY_MAX_SECTIONS],
    bool drain, bool *stopped, cm2_error_t *error)
{
	cm2_status_t status;

	*stopped = false;
	status = seq_batch_open(seq, SEQ_BATCH_SLOT, start_tick, executed,
	    error);
	if (status != CM2_OK)
		return (status);
	for (uint32_t x = 0; x < seq->params.cores; x++) {
		if ((executed & (1u << x)) == 0)
			continue;
		status = seq_commit_slot(seq, x, start_tick, commits[x].delta,
		    commits[x].fx, error);
		if (status != CM2_OK)
			return (leave_batch_operation(seq, status,
			    "seq_slot_batch"));
	}
	status = seq_commit_end(seq, env, SEQ_BATCH_SLOT, start_tick, drain,
	    stopped, error);
	return (leave_batch_operation(seq, status, "seq_slot_batch"));
}

/*
 * Every member commits through the one call of its kind, which carries
 * the operation's identity. A POP reports what its source's pop
 * removed, the answering member chosen during preparation, which need
 * not be the lowest member; a PUSH reports the lowest member's outcome,
 * which every member's equals while the group is in step.
 */
cm2_status_t
seq_host_batch(seq_t *seq, const seq_env_t *env,
    const seq_host_batch_t *batch, seq_host_done_t *done, bool *stopped,
    cm2_error_t *error)
{
	cm2_seq_outcome_t outcome;
	cm2_seq_word_t word;
	cm2_status_t status;
	uint64_t operation;
	bool lowest, popped;

	bzero(done, sizeof(*done));
	*stopped = false;
	if (batch->kind == CM2_SEQ_POP && (batch->source < 0 ||
	    batch->source >= CM2_ARRAY_MAX_SECTIONS ||
	    (batch->cores & (1u << batch->source)) == 0))
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "a pop of sequencers 0x%x names source %d outside them",
		    (unsigned int)batch->cores, (int)batch->source));
	operation = seq->generation + 1;
	status = seq_batch_open(seq, SEQ_BATCH_HOST, operation, batch->cores,
	    error);
	if (status != CM2_OK)
		return (status);
	if (seq_host_generation_advance(seq) != operation)
		cm2_fatal("a host operation's identity is not the generation "
		    "it advanced to");

	for (uint32_t x = 0; x < seq->params.cores; x++) {
		const seq_store_word_t *store = NULL;

		if ((batch->cores & (1u << x)) == 0)
			continue;
		lowest = (batch->cores & ((1u << x) - 1)) == 0;
		switch (batch->kind) {
		case CM2_SEQ_PUSH:
			status = seq_ififo_host_push(seq, x, operation,
			    &batch->word, &outcome, error);
			if (status == CM2_OK && lowest)
				done->outcome = outcome;
			break;
		case CM2_SEQ_POP:
			status = seq_ofifo_host_pop(seq, x, operation, &word,
			    &popped, error);
			if (status == CM2_OK && (int)x == batch->source) {
				done->word = word;
				done->popped = popped;
			}
			break;
		case CM2_SEQ_READ:
		case CM2_SEQ_WRITE:
			/* A read commits the registers too, unchanged. */
			if ((batch->stores & (1u << x)) != 0)
				store = &batch->store[x];
			status = seq_host_commit_core(seq, x, operation,
			    &batch->registers[x], store, env->timing, error);
			break;
		case CM2_SEQ_OP_KIND_COUNT:
		default:
			cm2_fatal("host operation kind %d out of range",
			    (int)batch->kind);
		}
		if (status != CM2_OK)
			return (leave_batch_operation(seq, status,
			    "seq_host_batch"));
	}
	status = seq_commit_end(seq, env, SEQ_BATCH_HOST, operation, false,
	    stopped, error);
	return (leave_batch_operation(seq, status, "seq_host_batch"));
}

cm2_status_t
seq_skip_batch(seq_t *seq, const seq_env_t *env, uint64_t key, uint8_t cores,
    const seq_core_t registers[CM2_ARRAY_MAX_SECTIONS], cm2_error_t *error)
{
	cm2_status_t status;
	bool stopped;

	status = seq_batch_open(seq, SEQ_BATCH_SKIP, key, cores, error);
	if (status != CM2_OK)
		return (status);
	for (uint32_t x = 0; x < seq->params.cores; x++) {
		if ((cores & (1u << x)) == 0)
			continue;
		status = seq_skip_commit_core(seq, x, key, &registers[x],
		    error);
		if (status != CM2_OK)
			return (leave_batch_operation(seq, status,
			    "seq_skip_batch"));
	}
	/* A skip changes no run state, so no core stops and none samples. */
	status = seq_commit_end(seq, env, SEQ_BATCH_SKIP, key, false, &stopped,
	    error);
	if (status == CM2_OK && stopped)
		cm2_fatal("a skip stopped the run, which changes no run state");
	return (leave_batch_operation(seq, status, "seq_skip_batch"));
}

/*
 * seq_enter() admits a restore only on a fresh sequencer. A refusal at
 * any step fails the sequencer, whose caller destroys the machine it was
 * building; before that, the refusal discards the batch and installs the
 * power-up state again, so the state is as fresh as the restore found
 * it and no half-restored core is ever observed.
 */
cm2_status_t
seq_restore_state(seq_t *seq, const seq_env_t *env, const uint8_t *bytes,
    size_t length, bool *stopped, cm2_error_t *error)
{
	cm2_status_t status;
	uint8_t halted;

	*stopped = false;
	status = seq_enter(seq, SEQ_ENTRY_RESTORE, error);
	if (status != CM2_OK)
		return (status);
	status = restore_saved_form(seq, env->timing, bytes, length, &halted,
	    error);
	if (status == CM2_OK)
		status = take_halt_samples(env->array, halted, stopped, error);
	if (status != CM2_OK) {
		bzero(&seq->batch, sizeof(seq->batch));
		install_power_up(seq);
		*stopped = false;
	}
	return (seq_leave(seq, status, error));
}

/*
 * The restore's batch, from its open to its end: the saved form, no
 * longer than seq_max_bytes() allows, parsed whole by the generated
 * seq_parse() through the hooks below, no byte left over, then the
 * transition that checks the relations between each core's registers
 * and its memories and timing record. *halted is the mask of the cores
 * restored not running. The memories are writable only while the parse
 * runs.
 */
static cm2_status_t
restore_saved_form(seq_t *seq, const cm2_timing_state_t *timing,
    const uint8_t *bytes, size_t length, uint8_t *halted, cm2_error_t *error)
{
	cm2_schema_reader_t reader = { .bytes = bytes, .length = length };
	size_t longest = seq_max_bytes(&seq->params);
	cm2_status_t status;

	*halted = 0;
	if (length > longest)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "a sequencer saved form of %zu bytes, longer than the "
		    "longest, %zu", length, longest));
	status = seq_batch_open(seq, SEQ_BATCH_RESTORE, 0, all_cores(seq),
	    error);
	if (status != CM2_OK)
		return (status);
	status = seq_parse(seq, &seq->params, &reader, error);
	for (uint32_t x = 0; x < seq->params.cores; x++)
		seq->core_memories[x].writable = false;
	if (status != CM2_OK)
		return (status);
	if (reader.offset != length)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "%zu bytes left over after the sequencer saved form",
		    length - reader.offset));
	status = seq_relations(seq, &seq->params, error);
	if (status != CM2_OK)
		return (status);
	return (seq_restore_transition(seq, timing, halted, error));
}

/*
 * The return of a batch operation: no batch may be open after a success,
 * which would be a bug in this file; after a refusal the batch is
 * discarded, the machine having failed.
 */
static cm2_status_t
leave_batch_operation(seq_t *seq, cm2_status_t status, const char *operation)
{
	if (!seq->batch.open)
		return (status);
	if (status == CM2_OK)
		cm2_fatal("%s returns with %s batch open", operation,
		    batch_names[seq->batch.kind]);
	bzero(&seq->batch, sizeof(seq->batch));
	return (status);
}

/*
 * Apply the record's effects on the memories, in the order the effects
 * phase applies them, then install the delta. The computation decided
 * each effect against the committed state, so the memories can always
 * take it, and the batch admits each core once, so no record is
 * committed twice. A running core's slot leaves it running unless the
 * slot holds it at a breakpoint, which the record says with SEQ_FX_HOLD;
 * a disagreement is a bug in the computation.
 */
static cm2_status_t
seq_commit_slot(seq_t *seq, uint32_t core, uint64_t start_tick,
    const seq_delta_t *delta, const seq_effects_t *fx, cm2_error_t *error)
{
	seq_memories_t *memories;
	seq_ofifo_word_t output;
	cm2_seq_word_t word;
	cm2_status_t status;
	bool holds, moved;

	check_core_index(seq, core);
	status = admit_commit(seq, SEQ_BATCH_SLOT, start_tick, core, error);
	if (status != CM2_OK)
		return (status);
	if ((fx->kinds & SEQ_FX_STOP) != 0)
		cm2_fatal("sequencer %u: a stopped slot committed",
		    (unsigned int)core);
	if (!seq_core_running(&seq->cores[core]))
		cm2_fatal("sequencer %u: a slot committed while not running",
		    (unsigned int)core);
	holds = (fx->kinds & SEQ_FX_HOLD) != 0;
	if (seq_core_running(&delta->next) == holds)
		cm2_fatal("sequencer %u: a slot's hold and run state disagree",
		    (unsigned int)core);

	enter_batch(seq, core);
	memories = memories_to_write(seq, core);
	if ((fx->kinds & SEQ_FX_IFIFO_REFILL) != 0) {
		moved = seq_fifo_pop(memories->ififo_ring, &word);
		if (!moved)
			cm2_fatal("sequencer %u: a refill from empty input "
			    "chips", (unsigned int)core);
	}
	if ((fx->kinds & SEQ_FX_OFIFO_PUSH) != 0) {
		output.data = fx->ofifo_word;
		output.parity_ok = fx->ofifo_parity_ok;
		output.quarter = fx->ofifo_quarter;
		moved = seq_ofifo_push(memories->ofifo_ring, &output);
		if (!moved)
			cm2_fatal("sequencer %u: a push to full output chips",
			    (unsigned int)core);
	}
	if ((fx->kinds & SEQ_FX_SCRATCH_WRITE) != 0) {
		if (fx->scratch_address >= seq->params.scratch_words)
			cm2_fatal("sequencer %u: scratch address 0x%x beyond the "
			    "RAM", (unsigned int)core,
			    (unsigned int)fx->scratch_address);
		memories->scratch_ram[fx->scratch_address] = fx->scratch_word;
	}
	count_observed(&seq->observed[core], fx);
	write_core(seq, core, &delta->next);
	return (CM2_OK);
}

/*
 * The observed counts of a committed slot's work and its macroinstruction:
 * this commit is their only writer, so each counts the work every engine
 * and fast path commits, whatever skipped the slots between. A word the
 * microcode pushes while the output chips are full joins them at the
 * host's next pop, which is no slot commit, and is left out. A
 * macroinstruction's code goes into the ring at its number, overwriting
 * the oldest once eight are kept.
 */
static void
count_observed(seq_observed_t *observed, const seq_effects_t *fx)
{
	if ((fx->kinds & SEQ_FX_COUNTED) == 0)
		return;
	if ((fx->kinds & SEQ_FX_IFIFO_POP) != 0)
		observed->ififo_words++;
	if ((fx->kinds & SEQ_FX_OFIFO_PUSH) != 0)
		observed->ofifo_words++;
	if ((fx->kinds & SEQ_FX_MACRO) != 0) {
		observed->macro_code[observed->macros %
		    CM2_SEQ_MACROS_RECENT] = fx->macro_code;
		observed->macros++;
	}
}

/*
 * A host read or write of core's registers in the host operation's
 * batch, and the store of *store unless it is NULL. It is the host reset
 * commit too: registers with RESET set are installed as their reset
 * image, with both FIFOs' chips emptied and the core's section given the
 * reset word's pending timing record, whether or not the write sets
 * RESET anew. A reset held active keeps clear what it clears (an
 * inference, part of seq-reset-effects), so a core under RESET always
 * equals its image with the reset word's record pending, which the
 * batch's end checks. The cost model's state lies outside the batch
 * funnel; a refusal after this commit leaves the change with a sequencer
 * that has failed. slots_running stays, for the stop transition to clear
 * on a core the write stops.
 */
static cm2_status_t
seq_host_commit_core(seq_t *seq, uint32_t core, uint64_t operation,
    const seq_core_t *registers, const seq_store_word_t *store,
    cm2_timing_state_t *timing, cm2_error_t *error)
{
	seq_memories_t *memories;
	seq_core_t written;
	cm2_status_t status;
	cm2_error_t why;
	bool in_reset;

	check_core_index(seq, core);
	status = admit_commit(seq, SEQ_BATCH_HOST, operation, core, error);
	if (status != CM2_OK)
		return (status);
	in_reset = (registers->ucsr0_written & SEQ_UCSR0_RESET) != 0;
	host_written(seq, core, registers, &written);
	if (seq_host_registers_check(seq, core, registers, &why) != CM2_OK)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "a host write leaves sequencer %u's registers out of "
		    "range: %s", (unsigned int)core, why.message));

	enter_batch(seq, core);
	memories = memories_to_write(seq, core);
	if (in_reset) {
		seq_fifo_clear(memories->ififo_ring);
		seq_ofifo_clear(memories->ofifo_ring);
		cm2_timing_reset_pending(timing, (uint8_t)(1u << core));
	}
	if (store != NULL)
		seq_store_write(memories->control_store, store->address,
		    &store->raw);
	write_core(seq, core, &written);
	return (CM2_OK);
}

/*
 * The registers a host commit installs on core from registers: their
 * reset image while RESET is set, and the committed slots_running, which
 * the stop transition clears on a core the write stops.
 */
static void
host_written(const seq_t *seq, uint32_t core, const seq_core_t *registers,
    seq_core_t *written)
{
	if ((registers->ucsr0_written & SEQ_UCSR0_RESET) != 0)
		seq_reset_image(registers, written);
	else
		*written = *registers;
	written->slots_running = seq->cores[core].slots_running;
}

/* The check runs on the registers as the stop transition leaves them. */
cm2_status_t
seq_host_registers_check(const seq_t *seq, uint32_t core,
    const seq_core_t *registers, cm2_error_t *error)
{
	seq_core_t after_transition;

	check_core_index(seq, core);
	host_written(seq, core, registers, &after_transition);
	if (!seq_core_running(&after_transition))
		after_transition.slots_running = 0;
	return (seq_core_check(&after_transition, &seq->params, error));
}

/*
 * A skip advances only a core's 2901 register file, where its counting
 * register is, and its monitor's count: those two come from registers,
 * every other register stays as committed.
 */
static cm2_status_t
seq_skip_commit_core(seq_t *seq, uint32_t core, uint64_t key,
    const seq_core_t *registers, cm2_error_t *error)
{
	seq_core_t written;
	cm2_status_t status;
	cm2_error_t why;

	check_core_index(seq, core);
	status = admit_commit(seq, SEQ_BATCH_SKIP, key, core, error);
	if (status != CM2_OK)
		return (status);
	written = seq->cores[core];
	bcopy(registers->reg, written.reg, sizeof(written.reg));
	written.pm_count = registers->pm_count;
	if (seq_core_check(&written, &seq->params, &why) != CM2_OK)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "a skip leaves sequencer %u's registers out of range: %s",
		    (unsigned int)core, why.message));
	enter_batch(seq, core);
	write_core(seq, core, &written);
	return (CM2_OK);
}

/*
 * The host's pop of core's output FIFO, as core's one commit in the host
 * operation's batch: the oldest chip word into *word with *popped true,
 * or *word 0 and *popped false, nothing changed, when the chips are
 * empty. The host receives the word and its parity flag; its quarter tag
 * leaves the chips with it and goes no further. A pending output word
 * then moves into the place the pop freed, behind every word before it,
 * with its tag, and the pending registers return to 0 (reading
 * seq-ofifo-model).
 */
static cm2_status_t
seq_ofifo_host_pop(seq_t *seq, uint32_t core, uint64_t operation,
    cm2_seq_word_t *word, bool *popped, cm2_error_t *error)
{
	seq_memories_t *memories;
	seq_ofifo_word_t oldest, pending;
	seq_core_t registers;
	cm2_status_t status;
	bool moved;

	check_core_index(seq, core);
	bzero(word, sizeof(*word));
	*popped = false;
	status = admit_commit(seq, SEQ_BATCH_HOST, operation, core, error);
	if (status != CM2_OK)
		return (status);

	enter_batch(seq, core);
	memories = memories_to_write(seq, core);
	if (!seq_ofifo_pop(memories->ofifo_ring, &oldest))
		return (CM2_OK);
	*popped = true;
	word->data = oldest.data;
	word->parity_ok = oldest.parity_ok;
	registers = seq->cores[core];
	if (!registers.ofifo_pending_valid)
		return (CM2_OK);

	/* The place the pop freed takes the pending word, after it. */
	pending.data = registers.ofifo_pending;
	pending.parity_ok = registers.ofifo_pending_parity_ok;
	pending.quarter = registers.ofifo_pending_quarter;
	moved = seq_ofifo_push(memories->ofifo_ring, &pending);
	if (!moved)
		cm2_fatal("sequencer %u: the pending output word found no "
		    "place after a pop", (unsigned int)core);
	registers.ofifo_pending = 0;
	registers.ofifo_pending_valid = false;
	registers.ofifo_pending_parity_ok = false;
	registers.ofifo_pending_quarter = 0;
	write_core(seq, core, &registers);
	return (CM2_OK);
}

/*
 * A push to a core in reset is the stop push-in-reset; one to full
 * chips is dropped, the holding register's place not counted (research
 * survey 31, finding 3).
 */
cm2_seq_outcome_t
seq_ififo_push_outcome(const seq_t *seq, uint32_t core)
{
	check_core_index(seq, core);
	if ((seq->cores[core].ucsr0_written & SEQ_UCSR0_RESET) != 0)
		return (CM2_SEQ_STOP);
	if (seq_fifo_count(seq->core_memories[core].ififo_ring) >=
	    SEQ_FIFO_DEPTH)
		return (CM2_SEQ_DROPPED);
	return (CM2_SEQ_ACCEPTED);
}

/*
 * The one host push, as core's one commit in the host operation's batch:
 * *outcome is seq_ififo_push_outcome()'s, and only an accepted push
 * appends word to the input chips; the caller raises a stop.
 */
static cm2_status_t
seq_ififo_host_push(seq_t *seq, uint32_t core, uint64_t operation,
    const cm2_seq_word_t *word, cm2_seq_outcome_t *outcome,
    cm2_error_t *error)
{
	seq_memories_t *memories;
	cm2_status_t status;
	bool pushed;

	check_core_index(seq, core);
	status = admit_commit(seq, SEQ_BATCH_HOST, operation, core, error);
	if (status != CM2_OK)
		return (status);

	enter_batch(seq, core);
	*outcome = seq_ififo_push_outcome(seq, core);
	if (*outcome != CM2_SEQ_ACCEPTED)
		return (CM2_OK);
	memories = memories_to_write(seq, core);
	pushed = seq_fifo_push(memories->ififo_ring, word);
	if (!pushed)
		cm2_fatal("sequencer %u: an accepted push found full chips",
		    (unsigned int)core);
	return (CM2_OK);
}

uint8_t
seq_running_mask(const seq_t *seq)
{
	uint8_t mask = 0;

	for (uint32_t x = 0; x < seq->params.cores; x++) {
		if (seq_core_running(&seq->cores[x]))
			mask |= (uint8_t)(1u << x);
	}
	return (mask);
}

/* The mask of every core the machine has. */
static uint8_t
all_cores(const seq_t *seq)
{
	return ((uint8_t)((1u << seq->params.cores) - 1));
}

/* Make the batch open; seq_batch_open() and creation checked its key. */
static void
open_batch(seq_t *seq, seq_batch_kind_t kind, uint64_t key, uint8_t expected)
{
	seq->batch.open = true;
	seq->batch.kind = kind;
	seq->batch.key = key;
	seq->batch.expected = expected;
	seq->batch.committed = 0;
	seq->batch.running_before = seq_running_mask(seq);
}

/*
 * Whether core may make its one commit, of kind and key, in the open
 * batch: the batch is of that kind and key, expects the core, and has
 * not taken its commit yet; a host operation's key is moreover the
 * current host generation, which the operation advanced to after its
 * open. Pure, and asked before anything else, so a misuse is refused
 * whatever the record or the chips hold. Anything else means an earlier
 * batch did not end, a commit of the wrong core, or a host operation
 * without its own generation: a bug in the caller.
 */
static cm2_status_t
admit_commit(const seq_t *seq, seq_batch_kind_t kind, uint64_t key,
    uint32_t core, cm2_error_t *error)
{
	const seq_batch_t *open = &seq->batch;
	uint8_t bit = (uint8_t)(1u << core);

	if (!open->open || open->kind != kind || open->key != key)
		return (refuse_other_batch(seq, kind, key, "commit", core,
		    error));
	if (kind == SEQ_BATCH_HOST && key != seq->generation)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "a host operation on sequencer %u carries identity %llu, "
		    "not the host generation %llu", (unsigned int)core,
		    (unsigned long long)key,
		    (unsigned long long)seq->generation));
	if ((open->expected & bit) == 0)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "%s batch (key %llu) does not expect sequencer %u",
		    batch_names[kind], (unsigned long long)key,
		    (unsigned int)core));
	if ((open->committed & bit) != 0)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "%s batch (key %llu) commits sequencer %u twice",
		    batch_names[kind], (unsigned long long)key,
		    (unsigned int)core));
	return (CM2_OK);
}

/*
 * Whether the open batch may end as a batch of kind and key: it is that
 * batch, and every core it expects has committed. A batch that ends
 * short of a core would leave that core's change, or its halt sample,
 * to a later batch.
 */
static cm2_status_t
admit_end(const seq_t *seq, seq_batch_kind_t kind, uint64_t key,
    cm2_error_t *error)
{
	const seq_batch_t *open = &seq->batch;
	uint8_t missing;

	if (!open->open)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "the end of %s batch (key %llu) with no batch open",
		    batch_names[kind], (unsigned long long)key));
	if (open->kind != kind || open->key != key)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "the end of %s batch (key %llu) while %s batch (key %llu) "
		    "is open", batch_names[kind], (unsigned long long)key,
		    batch_names[open->kind], (unsigned long long)open->key));
	missing = open->expected & (uint8_t)~open->committed;
	if (missing != 0)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "%s batch (key %llu) ends before sequencers 0x%x commit",
		    batch_names[kind], (unsigned long long)key,
		    (unsigned int)missing));
	return (CM2_OK);
}

/* The refusal of a write of kind and key outside the open batch. */
static cm2_status_t
refuse_other_batch(const seq_t *seq, seq_batch_kind_t kind, uint64_t key,
    const char *what, uint32_t core, cm2_error_t *error)
{
	const seq_batch_t *open = &seq->batch;

	if (!open->open)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "%s %s (key %llu) to sequencer %u with no batch open",
		    batch_names[kind], what, (unsigned long long)key,
		    (unsigned int)core));
	return (cm2_error_set(error, CM2_ERR_INTERNAL,
	    "%s %s (key %llu) to sequencer %u while %s batch (key %llu) is "
	    "open", batch_names[kind], what, (unsigned long long)key,
	    (unsigned int)core, batch_names[open->kind],
	    (unsigned long long)open->key));
}

/* Enter core into the open batch, which admit_commit() admitted it to. */
static void
enter_batch(seq_t *seq, uint32_t core)
{
	seq->batch.committed |= (uint8_t)(1u << core);
}

/* The only code that writes seq->cores[]: a core the open batch entered. */
static void
write_core(seq_t *seq, uint32_t core, const seq_core_t *registers)
{
	if (!seq->batch.open || (seq->batch.committed & (1u << core)) == 0)
		cm2_fatal("sequencer %u's registers written outside its batch",
		    (unsigned int)core);
	seq->cores[core] = *registers;
}

/*
 * The only way to a core's memories for writing: its FIFO chips, scratch
 * RAM and store change only through the pointer this returns, for a core
 * the open batch entered, so the batch's end sees every core whose
 * memories changed.
 */
static seq_memories_t *
memories_to_write(seq_t *seq, uint32_t core)
{
	if (!seq->batch.open || (seq->batch.committed & (1u << core)) == 0)
		cm2_fatal("sequencer %u's memories written outside its batch",
		    (unsigned int)core);
	return (&seq->core_memories[core]);
}

/*
 * End the open batch: the cores of running_before that no longer run
 * have stopped, and each gets slots_running 0, since the count is of
 * slots since the core last ran none. A core stops only by a change, so
 * every stopped core entered the batch. Returns the stopped cores.
 */
static uint8_t
end_batch(seq_t *seq, uint8_t running_before)
{
	uint8_t stopped = running_before & (uint8_t)~seq_running_mask(seq);

	for (uint32_t x = 0; x < seq->params.cores; x++) {
		seq_core_t registers = seq->cores[x];

		if ((stopped & (1u << x)) == 0 || registers.slots_running == 0)
			continue;
		registers.slots_running = 0;
		write_core(seq, x, &registers);
	}
	bzero(&seq->batch, sizeof(seq->batch));
	return (stopped);
}

/*
 * The relations that tie a core's registers to state beyond them, which
 * hold at the end of every batch: a word becomes pending only when a
 * push finds the output chips full, and the pop that frees a place moves
 * it in; a core under RESET equals its reset image with both FIFOs'
 * chips empty; and its section has the reset word's record pending in
 * the cost model, as the reset that the host commit applies leaves it
 * and no slot of a core in reset replaces. A broken relation is
 * CM2_ERR_INVALID naming the field it rests on by its path in the saved
 * form, as an element's refusal does; the reset image is compared in
 * the compared set, the first register that differs named.
 */
static cm2_status_t
memory_relation(const seq_t *seq, uint32_t core,
    const cm2_timing_state_t *timing, cm2_error_t *error)
{
	const seq_core_t *registers = &seq->cores[core];
	const seq_memories_t *memories = &seq->core_memories[core];
	uint32_t ififo = seq_fifo_count(memories->ififo_ring);
	uint32_t ofifo = seq_ofifo_count(memories->ofifo_ring);
	cm2_schema_difference_t difference;
	seq_core_t image;

	if (registers->ofifo_pending_valid && ofifo < SEQ_FIFO_DEPTH)
		return (relation_refused(error, "core", core,
		    "ofifo_pending_valid", 1, "set beside output chips with "
		    "room"));
	if ((registers->ucsr0_written & SEQ_UCSR0_RESET) == 0)
		return (CM2_OK);
	seq_reset_image(registers, &image);
	if (seq_core_differs(registers, &image, NULL, CM2_SCHEMA_COMPARED,
	    &difference))
		return (relation_refused(error, "core", core, difference.path,
		    difference.a, "off the reset image while RESET is set"));
	if (ififo != 0)
		return (relation_refused(error, "memories", core,
		    "ififo_count", ififo, "words in the input chips while "
		    "RESET is set"));
	if (ofifo != 0)
		return (relation_refused(error, "memories", core,
		    "ofifo_count", ofifo, "words in the output chips while "
		    "RESET is set"));
	if (!cm2_timing_reset_word_pending(timing, core))
		return (relation_refused(error, "core", core, "ucsr0_written",
		    registers->ucsr0_written, "RESET is set while the "
		    "section's pending timing record is not the reset word's"));
	return (CM2_OK);
}

/*
 * A broken relation of core's, refused with CM2_ERR_INVALID naming
 * field of core's element of owner ("core" or "memories") and its value.
 */
static cm2_status_t
relation_refused(cm2_error_t *error, const char *owner, uint32_t core,
    const char *field, uint64_t value, const char *why)
{
	cm2_status_t status;

	status = cm2_schema_refuse(error, field, CM2_SCHEMA_SCALAR, value,
	    why);
	return (cm2_schema_nest(error, status, owner, core));
}

/*
 * End the open batch, a slot's, a host operation's or a skip's of kind
 * and key, once every core it expects has committed: each core that ran
 * when the batch opened and no longer runs gets slots_running 0, and
 * *stopped is the mask of those cores. Those commits keep the relations
 * by construction (the computation and the host functions decide from
 * them), so a broken one here is a bug in the sequencer. Another batch
 * or none, or an expected core not committed, fails with
 * CM2_ERR_INTERNAL, *stopped 0 and nothing changed.
 */
static cm2_status_t
seq_stop_transition(seq_t *seq, seq_batch_kind_t kind, uint64_t key,
    const cm2_timing_state_t *timing, uint8_t *stopped, cm2_error_t *error)
{
	cm2_error_t broken;
	cm2_status_t status;

	*stopped = 0;
	if (kind == SEQ_BATCH_RESTORE)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "a stop transition for a restore, which ends in "
		    "seq_restore_transition()"));
	status = admit_end(seq, kind, key, error);
	if (status != CM2_OK)
		return (status);
	for (uint32_t x = 0; x < seq->params.cores; x++) {
		if ((seq->batch.committed & (1u << x)) == 0)
			continue;
		if (memory_relation(seq, x, timing, &broken) != CM2_OK)
			cm2_fatal("at the end of %s batch: %s",
			    batch_names[kind], broken.message);
	}
	*stopped = end_batch(seq, seq->batch.running_before);
	return (CM2_OK);
}

/*
 * The hooks through which the generated functions of the private owners
 * reach their storage. The get and ref hooks read. The set and mut hooks
 * write, and only the generated parse calls them, inside
 * seq_restore_state()'s batch: a core's registers through write_core()
 * once the batch admits the core, its memories through
 * memories_to_write(), which requires the core's registers installed
 * first, as the root's field order (every core before any memories)
 * gives. A write anywhere else is a bug in this file and stops.
 */

/* A field's elements in use: one per core the machine has. */
static uint32_t
seq_live(const seq_params_t *context, seq_field_t field)
{
	if (field != SEQ_FIELD_CORE && field != SEQ_FIELD_MEMORIES)
		cm2_fatal("seq field %d has no live count", (int)field);
	return (context->cores);
}

/* The scratch words in use: as many as the scratch RAM holds. */
static uint32_t
seq_memories_live(const seq_params_t *context, seq_memories_field_t field)
{
	if (field != SEQ_MEMORIES_FIELD_SCRATCH)
		cm2_fatal("seq_memories field %d has no live count",
		    (int)field);
	return (context->scratch_words);
}

/* What every set and mut hook of seq requires: a restore's parse. */
static void
require_restore(const seq_t *seq, const char *what)
{
	if (!seq->state.inside || !seq->batch.open ||
	    seq->batch.kind != SEQ_BATCH_RESTORE)
		cm2_fatal("%s written outside a restore", what);
}

static void
seq_get_core(const seq_t *state, uint32_t index, seq_core_t *element)
{
	*element = state->cores[index];
}

/* The parse has checked the core whole before it installs it. */
static void
seq_set_core(seq_t *state, uint32_t index, const seq_core_t *element)
{
	cm2_error_t refusal;

	require_restore(state, "a restored core");
	if (admit_commit(state, SEQ_BATCH_RESTORE, 0, index, &refusal) !=
	    CM2_OK)
		cm2_fatal("%s", refusal.message);
	enter_batch(state, index);
	write_core(state, index, element);
}

static const seq_memories_t *
seq_ref_memories(const seq_t *state, uint32_t index)
{
	return (&state->core_memories[index]);
}

static seq_memories_t *
seq_mut_memories(seq_t *state, uint32_t index)
{
	seq_memories_t *memories;

	require_restore(state, "restored memories");
	memories = memories_to_write(state, index);
	memories->writable = true;
	return (memories);
}

static void
seq_get_host_generation(const seq_t *state, uint32_t index CM2_UNUSED,
    uint64_t *element)
{
	*element = state->generation;
}

static void
seq_set_host_generation(seq_t *state, uint32_t index CM2_UNUSED,
    const uint64_t *element)
{
	require_restore(state, "the restored host generation");
	state->generation = *element;
}

/* What every set hook of seq_memories requires: seq_mut_memories(). */
static void
require_writable(const seq_memories_t *memories, const char *what)
{
	if (!memories->writable)
		cm2_fatal("%s written outside a restore", what);
}

static void
seq_memories_get_store(const seq_memories_t *state, uint32_t index,
    cm2_microword_t *element)
{
	*element = seq_store_raw(state->control_store)[index];
}

/*
 * Through the store's one writer, which rebuilds the word's decode and
 * marks the store dirty. The index is below the store's 65,536 words,
 * the field's count.
 */
static void
seq_memories_set_store(seq_memories_t *state, uint32_t index,
    const cm2_microword_t *element)
{
	require_writable(state, "a control-store word");
	seq_store_write(state->control_store, (uint16_t)index, element);
}

static void
seq_memories_get_store_dirty(const seq_memories_t *state,
    uint32_t index CM2_UNUSED, uint64_t *element)
{
	*element = seq_store_dirty(state->control_store) ? 1 : 0;
}

/* The index is below the scratch RAM's size, the field's live count. */
static void
seq_memories_get_scratch(const seq_memories_t *state, uint32_t index,
    seq_scratch_word_t *element)
{
	*element = state->scratch_ram[index];
}

static void
seq_memories_set_scratch(seq_memories_t *state, uint32_t index,
    const seq_scratch_word_t *element)
{
	require_writable(state, "a scratch word");
	state->scratch_ram[index] = *element;
}

/*
 * A restored FIFO word comes only in a restore, after a count of at most
 * 512 that the parse checked, and oldest first, behind the count words
 * set before it.
 */
static void
check_fifo_restore(const seq_memories_t *memories, uint32_t index,
    uint32_t count)
{
	require_writable(memories, "a FIFO word");
	if (index != count)
		cm2_fatal("FIFO word %u restored behind %u words",
		    (unsigned int)index, (unsigned int)count);
}

/* The input FIFO's word count. */
static void
seq_memories_get_ififo_count(const seq_memories_t *state,
    uint32_t index CM2_UNUSED, uint64_t *element)
{
	*element = seq_fifo_count(state->ififo_ring);
}

/*
 * The input FIFO's index-th word from the oldest, or the zero word past
 * the words it holds, which the parse reads before it sets the next
 * word; and the setter, which appends the word behind the last.
 */
static void
seq_memories_get_ififo(const seq_memories_t *state, uint32_t index,
    cm2_seq_word_t *element)
{
	if (!seq_fifo_peek(state->ififo_ring, index, element))
		bzero(element, sizeof(*element));
}

static void
seq_memories_set_ififo(seq_memories_t *state, uint32_t index,
    const cm2_seq_word_t *element)
{
	check_fifo_restore(state, index, seq_fifo_count(state->ififo_ring));
	if (!seq_fifo_push(state->ififo_ring, element))
		cm2_fatal("FIFO word %u restored into a full FIFO",
		    (unsigned int)index);
}

/* The output FIFO's word count. */
static void
seq_memories_get_ofifo_count(const seq_memories_t *state,
    uint32_t index CM2_UNUSED, uint64_t *element)
{
	*element = seq_ofifo_count(state->ofifo_ring);
}

/*
 * The output FIFO's index-th word from the oldest with its tag, or the
 * zero word past the words it holds; and the setter, which appends the
 * word and its tag behind the last through the output chips' one way in.
 */
static void
seq_memories_get_ofifo(const seq_memories_t *state, uint32_t index,
    seq_ofifo_word_t *element)
{
	if (!seq_ofifo_peek(state->ofifo_ring, index, element))
		bzero(element, sizeof(*element));
}

static void
seq_memories_set_ofifo(seq_memories_t *state, uint32_t index,
    const seq_ofifo_word_t *element)
{
	check_fifo_restore(state, index, seq_ofifo_count(state->ofifo_ring));
	if (!seq_ofifo_push(state->ofifo_ring, element))
		cm2_fatal("FIFO word %u restored into a full FIFO",
		    (unsigned int)index);
}

/*
 * End the open restore's batch, as a stop transition from every core
 * running: *stopped is the mask of the cores restored not running. A
 * restore takes registers, chips and timing records from untrusted
 * input, so a broken relation is bad input, CM2_ERR_INVALID naming the
 * core and the relation; another batch or none, or a core the parse did
 * not install, is CM2_ERR_INTERNAL. Either refusal leaves *stopped 0.
 * On success every section's error marks are set, since the restored
 * array's last three bundles may have asserted anything.
 */
static cm2_status_t
seq_restore_transition(seq_t *seq, const cm2_timing_state_t *timing,
    uint8_t *stopped, cm2_error_t *error)
{
	cm2_status_t status;

	*stopped = 0;
	status = admit_end(seq, SEQ_BATCH_RESTORE, 0, error);
	if (status != CM2_OK)
		return (status);
	for (uint32_t x = 0; x < seq->params.cores; x++) {
		status = memory_relation(seq, x, timing, error);
		if (status != CM2_OK)
			return (status);
	}
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
		seq->error_marks[s] = SEQ_ERROR_MARKS;
	*stopped = end_batch(seq, all_cores(seq));
	return (CM2_OK);
}

/*
 * End the open batch of kind and key: the stop transition; then, with
 * drain set, the array executes everything issued; then, unless that
 * drain stopped the array, which then halts with the commit applied,
 * the halt sample of every core that stopped. A refusal of the
 * transition takes no drain or sample.
 */
static cm2_status_t
seq_commit_end(seq_t *seq, const seq_env_t *env, seq_batch_kind_t kind,
    uint64_t key, bool drain, bool *stopped, cm2_error_t *error)
{
	cm2_array_view_t view;
	cm2_status_t status;
	uint8_t halted;

	*stopped = false;
	status = seq_stop_transition(seq, kind, key, env->timing, &halted,
	    error);
	if (status != CM2_OK)
		return (status);
	if (drain) {
		status = cm2_array_observe(env->array, CM2_ARRAY_NOW, &view,
		    error);
		if (status != CM2_OK)
			return (status);
		if (cm2_array_run_state(env->array) != CM2_ARRAY_RUNNING) {
			*stopped = true;
			return (CM2_OK);
		}
	}
	return (take_halt_samples(env->array, halted, stopped, error));
}

/*
 * The halt sample of each halted core's section, at the next cycle to
 * issue, in ascending core order. Every sample is taken whatever an
 * earlier one raised, so the inference record is a function of the
 * issued bundles; in strict mode the first that rests on a pending line
 * stops the array, the lowest core's.
 */
static cm2_status_t
take_halt_samples(cm2_array_t *array, uint8_t halted, bool *stopped,
    cm2_error_t *error)
{
	cm2_array_view_t view;
	cm2_status_t status;
	uint16_t pending;
	bool was_running;

	if (halted == 0)
		return (CM2_OK);
	status = cm2_array_observe(array, CM2_ARRAY_NOW, &view, error);
	if (status != CM2_OK)
		return (status);
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if ((halted & (1u << x)) == 0)
			continue;
		was_running = cm2_array_run_state(array) == CM2_ARRAY_RUNNING;
		status = cm2_array_sample(array, &view, CM2_ARRAY_OUTPUT_HALT, x,
		    &pending, error);
		if (status != CM2_OK)
			return (status);
		if (was_running &&
		    cm2_array_run_state(array) != CM2_ARRAY_RUNNING)
			*stopped = true;
	}
	return (CM2_OK);
}

/*
 * The checks and relations of seq_core and seq_alu_status that no bound,
 * mask or unless rule of the schema states.
 */

/* The scratch counter addresses a word of the scratch RAM. */
bool
seq_core_check_scratch_counter(const seq_params_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	if (*element >= context->scratch_words) {
		*why = "beyond the scratch RAM";
		return (false);
	}
	return (true);
}

/* The host's trap request is none or a host vector, 4 to 7. */
bool
seq_core_check_host_trap(const seq_params_t *context CM2_UNUSED,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	if (*element != 0 && *element < SEQ_TRAP_VECTOR_HOST) {
		*why = "neither 0 nor a host vector, 4 to 7";
		return (false);
	}
	return (true);
}

/* Zero and bit 31 come from one F, which cannot be both. */
cm2_status_t
seq_alu_status_relations_hook(const seq_alu_status_t *status,
    const seq_params_t *context CM2_UNUSED, cm2_error_t *error)
{
	if (status->zero && status->negative)
		return (cm2_schema_refuse(error, "negative", CM2_SCHEMA_SCALAR,
		    1, "set with zero, which no 32-bit result gives"));
	return (CM2_OK);
}

/*
 * The relations between a core's registers that no run leaves: a latched
 * error while RESET ERROR holds the latches clear; a trap vector a pending
 * trap cannot take, or any while none is pending; a pending trap or a trap
 * enable beside the reset word, which clears both before any slot; a trap
 * address while no vector 0 or 3 image is pending; slots counted on a core
 * that does not run; and a pending output word beside a waiting half
 * register or under RESET.
 */
cm2_status_t
seq_core_relations_hook(const seq_core_t *core,
    const seq_params_t *context CM2_UNUSED, cm2_error_t *error)
{
	bool vector_valid, saves_image;

	if ((core->ucsr0_written & SEQ_UCSR0_RESET_ERROR) != 0 &&
	    core->ucsr1_latched != 0)
		return (cm2_schema_refuse(error, "ucsr1_latched",
		    CM2_SCHEMA_SCALAR, core->ucsr1_latched, "an error latched "
		    "while RESET ERROR holds the latches clear"));
	vector_valid = core->trap_vector == SEQ_TRAP_VECTOR_ERROR ||
	    core->trap_vector == SEQ_TRAP_VECTOR_FORCED ||
	    core->trap_vector >= SEQ_TRAP_VECTOR_HOST;
	if (core->trap_pending && !vector_valid)
		return (cm2_schema_refuse(error, "trap_vector",
		    CM2_SCHEMA_SCALAR, core->trap_vector, "not 0, 3 or 4 to 7 "
		    "while a trap is pending"));
	if (!core->trap_pending && core->trap_vector != 0)
		return (cm2_schema_refuse(error, "trap_vector",
		    CM2_SCHEMA_SCALAR, core->trap_vector, "nonzero while no "
		    "trap is pending"));
	if (core->trap_pending && core->reset_word_next)
		return (cm2_schema_refuse(error, "trap_pending",
		    CM2_SCHEMA_SCALAR, 1, "set while the reset word is next"));
	if (core->trap_enable && core->reset_word_next)
		return (cm2_schema_refuse(error, "trap_enable",
		    CM2_SCHEMA_SCALAR, 1, "set while the reset word is next"));
	saves_image = core->trap_pending &&
	    (core->trap_vector == SEQ_TRAP_VECTOR_ERROR ||
	    core->trap_vector == SEQ_TRAP_VECTOR_FORCED);
	if (!saves_image && core->trap_address != 0)
		return (cm2_schema_refuse(error, "trap_address",
		    CM2_SCHEMA_SCALAR, core->trap_address, "nonzero while no "
		    "vector 0 or 3 trap is pending"));
	if (core->slots_running != 0 && !seq_core_running(core))
		return (cm2_schema_refuse(error, "slots_running",
		    CM2_SCHEMA_SCALAR, core->slots_running, "nonzero while the "
		    "core does not run"));
	if (core->ofifo_pending_valid &&
	    core->ofifo_held != SEQ_OFIFO_HELD_NONE)
		return (cm2_schema_refuse(error, "ofifo_held",
		    CM2_SCHEMA_SCALAR, (uint64_t)core->ofifo_held, "a half "
		    "register waits while an output word is pending"));
	if (core->ofifo_pending_valid &&
	    (core->ucsr0_written & SEQ_UCSR0_RESET) != 0)
		return (cm2_schema_refuse(error, "ofifo_pending_valid",
		    CM2_SCHEMA_SCALAR, 1, "set while RESET is set"));
	return (CM2_OK);
}

/*
 * The saved form is the generated encoding of the saved set. A stopped
 * sequencer is refused: its stop record is the run's output, in no set,
 * and a saved form would drop it.
 */
cm2_status_t
seq_save(const seq_t *seq, const cm2_schema_writer_t *writer,
    cm2_error_t *error)
{
	if (seq->state.failed)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "a save of a failed sequencer: %s",
		    seq->state.failure.message));
	if (seq->batch.open)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "a save while %s batch is open",
		    batch_names[seq->batch.kind]));
	if (seq->stopped)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "a save of a sequencer stopped by %s; no saved form holds "
		    "a stop record", cm2_seq_stop_name(seq->stop.reason)));
	seq_encode(seq, &seq->params, writer);
	return (CM2_OK);
}

size_t
seq_saved_max_bytes(const seq_t *seq)
{
	return (seq_max_bytes(&seq->params));
}

void
seq_saved_layout(const cm2_schema_writer_t *writer)
{
	seq_layout(writer);
}

/*
 * The saved form, which leaves out the stores' dirty flags, transient, and
 * the error marks, in no set. The error marks are schedule state, which
 * run-ahead and lockstep keep differently by design, and decide only
 * whether a slot inspects (seq_slot.c). Then the stop record, also in no
 * set.
 */
uint64_t
seq_state_digest(const seq_t *seq)
{
	uint64_t digest = CM2_DIGEST_BASIS;
	cm2_schema_writer_t writer = { .sink = digest_sink, .self = &digest };

	seq_encode(seq, &seq->params, &writer);
	return (seq_stop_digest(digest, seq));
}

static void
digest_sink(void *self, const uint8_t *bytes, size_t length)
{
	uint64_t *digest = self;

	*digest = cm2_digest_bytes(*digest, bytes, length);
}

/*
 * Whether a stop was raised, then the stop record's values. Its message
 * is left out: it is diagnostic text, not state, and the machine pairs
 * compare it where it is read, in the machine stop record's explanation.
 * The skew's line is named by its text, a NULL line by the word
 * UINT64_MAX.
 */
static uint64_t
seq_stop_digest(uint64_t digest, const seq_t *seq)
{
	const cm2_seq_stop_t *stop = &seq->stop;

	digest = cm2_digest_word(digest, seq->stopped ? 1 : 0);
	if (!seq->stopped)
		return (digest);
	digest = cm2_digest_word(digest, (uint64_t)stop->reason);
	digest = cm2_digest_bytes(digest, stop->word.word,
	    sizeof(stop->word.word));
	digest = cm2_digest_word(digest, stop->cycle);
	digest = cm2_digest_word(digest, stop->address);
	digest = cm2_digest_word(digest, stop->core);
	digest = cm2_digest_word(digest, (uint64_t)(int64_t)stop->host);
	digest = cm2_digest_word(digest, stop->skew.cores);
	digest = cm2_digest_word(digest, stop->skew.first);
	digest = cm2_digest_word(digest, stop->skew.other);
	digest = cm2_digest_word(digest, stop->skew.first_value);
	digest = cm2_digest_word(digest, stop->skew.other_value);
	if (stop->skew.line == NULL)
		return (cm2_digest_word(digest, UINT64_MAX));
	return (cm2_digest_bytes(digest, stop->skew.line,
	    strlen(stop->skew.line) + 1));
}

/*
 * The generated comparison reads both machines with a's parameters, so
 * the two must have the same numbers of cores and scratch words. The
 * stop records compare through seq_stop_digest(), the one list of their
 * values, so the comparison and the state digest cover the same values;
 * two records that differ give equal digests only by a 64-bit
 * collision.
 */
bool
seq_state_differs(const seq_t *a, const seq_t *b, uint32_t set,
    cm2_schema_difference_t *difference)
{
	uint64_t stop_a, stop_b;

	if (a->params.cores != b->params.cores ||
	    a->params.scratch_words != b->params.scratch_words)
		cm2_fatal("seq_state_differs: machines of %u and %u cores, %u "
		    "and %u scratch words", (unsigned int)a->params.cores,
		    (unsigned int)b->params.cores,
		    (unsigned int)a->params.scratch_words,
		    (unsigned int)b->params.scratch_words);
	if (seq_differs(a, b, &a->params, set, difference))
		return (true);
	if (set != CM2_SCHEMA_COMPARED)
		return (false);
	stop_a = seq_stop_digest(CM2_DIGEST_BASIS, a);
	stop_b = seq_stop_digest(CM2_DIGEST_BASIS, b);
	if (stop_a == stop_b)
		return (false);
	if (difference != NULL) {
		(void)snprintf(difference->path, sizeof(difference->path),
		    "stop record (digest)");
		difference->a = stop_a;
		difference->b = stop_b;
	}
	return (true);
}

/* Core indices come from cm2 code, never from input. */
static void
check_core_index(const seq_t *seq, uint32_t core)
{
	if (core >= seq->params.cores)
		cm2_fatal("sequencer %u out of range (%u sequencers)",
		    (unsigned int)core, (unsigned int)seq->params.cores);
}

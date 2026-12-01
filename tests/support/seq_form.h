/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * A sequencer's saved form as a test edits it (design-sequencer.md 5.9):
 * every core's registers, store, scratch words and FIFO words and the
 * host generation, as values. seq_form_take() reads them from a
 * sequencer through its readers; the test changes them; seq_form_encode()
 * writes the form seq_save() would write for them, and seq_form_restore()
 * restores it into a fresh sequencer, the only way a sequencer's state
 * is set but by running it. The order of the private owners' fields,
 * which no public function gives, is written out once, in
 * seq_form_encode(), and read once, in seq_form_expand();
 * test_seq_state compares the encoding with seq_save()'s byte for byte
 * on random machines, and the expansion of the compact encoding with
 * the full one, so neither can drift.
 *
 * The compact form is the saved form with every core's control store
 * left out: 65,536 words of 16 bytes per core, which the fuzz target of
 * the restore (tests/fuzz/fuzz_seq_restore.c) takes in place of the
 * stores and its seeds do not carry.
 */

#ifndef CM2_TESTS_SEQ_FORM_H
#define CM2_TESTS_SEQ_FORM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/budget.h>
#include <cm2/microcode.h>

#include "seq/seq.h"
#include "seq/seq_units.h"

/* Which of a core's FIFOs seq_form_push() fills. */
typedef enum seq_fifo_which {
	SEQ_FIFO_INPUT,
	SEQ_FIFO_OUTPUT
} seq_fifo_which_t;

/* A FIFO's words, oldest first. */
typedef struct seq_fifo_copy {
	uint32_t	count;
	cm2_seq_word_t	word[SEQ_FIFO_DEPTH];
} seq_fifo_copy_t;

/* The output FIFO's words and their quarter tags, oldest first. */
typedef struct seq_ofifo_copy {
	uint32_t		count;
	seq_ofifo_word_t	word[SEQ_FIFO_DEPTH];
} seq_ofifo_copy_t;

typedef struct seq_form {
	uint32_t		 cores;
	uint32_t		 scratch_words;
	seq_core_t		 core[CM2_ARRAY_MAX_SECTIONS];
	/* CM2_CONTROL_STORE_WORDS words per core */
	cm2_microword_t		*store[CM2_ARRAY_MAX_SECTIONS];
	/* scratch_words words per core */
	seq_scratch_word_t	*scratch[CM2_ARRAY_MAX_SECTIONS];
	seq_fifo_copy_t		 ififo[CM2_ARRAY_MAX_SECTIONS];
	seq_ofifo_copy_t	 ofifo[CM2_ARRAY_MAX_SECTIONS];
	uint64_t		 host_generation;
	/* not saved: bit x is set once seq_form_put() wrote core x's store */
	uint8_t			 stores_written;
} seq_form_t;

/* A saved form's bytes, which seq_form_bytes_free() releases. */
typedef struct seq_form_bytes {
	uint8_t	*bytes;
	size_t	 length;
	size_t	 capacity;
} seq_form_bytes_t;

/* Copy seq's state into a form; aborts when memory runs out. */
seq_form_t	*seq_form_take(const seq_t *seq);
void		 seq_form_free(seq_form_t *form);

/* Write raw to core's store at address, marking the store written. */
void		 seq_form_put(seq_form_t *form, uint32_t core,
		    uint16_t address, const cm2_microword_t *raw);

/*
 * Append word to one of core's FIFOs, an output word with quarter tag 0;
 * false, changing nothing, at 512. seq_form_push_output() appends an
 * output word with the tag it carries.
 */
bool		 seq_form_push(seq_form_t *form, uint32_t core,
		    seq_fifo_which_t which, const cm2_seq_word_t *word);
bool		 seq_form_push_output(seq_form_t *form, uint32_t core,
		    const seq_ofifo_word_t *word);

/* The saved form of the form's state, as seq_save() writes it. */
void		 seq_form_encode(const seq_form_t *form,
		    seq_form_bytes_t *out);

/* The compact form of the form's state: its saved form without stores. */
void		 seq_form_encode_compact(const seq_form_t *form,
		    seq_form_bytes_t *out);

/*
 * The saved form of a machine of cores sequencers with scratch_words
 * scratch words each, from size bytes of its compact form, every store
 * holding zero words: the compact bytes in order with a store's zero
 * words put where each core's memories begin. The input may be anything;
 * a store is put in only where the input reaches the place it goes, and
 * whatever the input holds past the host generation follows it.
 */
void		 seq_form_expand(const uint8_t *compact, size_t size,
		    uint32_t cores, uint32_t scratch_words,
		    seq_form_bytes_t *out);
void		 seq_form_bytes_free(seq_form_bytes_t *bytes);

/*
 * Restore the form into a sequencer fresh from seq_create() with old's
 * parameters, charged to budget, through seq_restore_state() with env;
 * any refusal aborts. A core whose store old had identified and the form
 * left unwritten has it identified again (seq_core_store_identified()),
 * so the fresh sequencer continues old's machine with only the form's
 * changes; the stop record, the error marks and the loop summaries,
 * which no saved form holds, start afresh. *stopped tells that a
 * strict-mode halt sample stopped the array. The caller destroys old.
 */
seq_t		*seq_form_restore(const seq_form_t *form, const seq_t *old,
		    cm2_budget_t *budget, const seq_env_t *env,
		    bool *stopped);

/*
 * seq_save() of seq into *out, which grows to hold it; aborts on
 * refusal.
 */
void		 seq_form_save(const seq_t *seq, seq_form_bytes_t *out);

#endif /* CM2_TESTS_SEQ_FORM_H */

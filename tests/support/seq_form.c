/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * A sequencer's saved form as a test edits it (see seq_form.h).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#include <cm2/budget.h>
#include <cm2/error.h>
#include <cm2/microcode.h>

#include "core/schema.h"
#include "seq/seq.h"
#include "seq/seq_state_gen.h"
#include "seq/seq_units.h"
#include "support/seq_form.h"

/* The public owners the form encodes read no parameter. */
_Static_assert(SEQ_CORE_CONTEXT_FREE && CM2_MICROWORD_CONTEXT_FREE &&
    SEQ_SCRATCH_WORD_CONTEXT_FREE && CM2_SEQ_WORD_CONTEXT_FREE &&
    SEQ_OFIFO_WORD_CONTEXT_FREE,
    "the form's owners encode without a context");

/* A FIFO's count in the saved form: its u10 kind takes two bytes. */
#define FIFO_COUNT_BYTES	2

/* A control store's saved bytes, which a compact form leaves out. */
#define STORE_BYTES	((size_t)CM2_CONTROL_STORE_WORDS * \
			    CM2_MICROWORD_SAVED_BYTES)

/* seq_form_expand()'s place in the compact form it reads. */
typedef struct expansion {
	const uint8_t		*compact;
	size_t			 size;
	size_t			 at;
	seq_form_bytes_t	*out;
} expansion_t;

static void	*allocate(size_t count, size_t size);
static void	encode_form(const seq_form_t *form, bool with_stores,
		    seq_form_bytes_t *out);
static void	bytes_sink(void *self, const uint8_t *bytes, size_t length);
static uint8_t	*grow(seq_form_bytes_t *out, size_t length);
static bool	take(expansion_t *x, size_t length);
static bool	take_fifo(expansion_t *x, size_t word_bytes);
static void	encode_fifo(const seq_fifo_copy_t *fifo,
		    const cm2_schema_writer_t *writer);
static void	encode_ofifo(const seq_ofifo_copy_t *fifo,
		    const cm2_schema_writer_t *writer);
static void	copy_fifo(const seq_fifo_t *fifo, seq_fifo_copy_t *copy);
static void	copy_ofifo(const seq_ofifo_t *fifo, seq_ofifo_copy_t *copy);
static void	check_core(const seq_form_t *form, uint32_t core,
		    const char *caller);

seq_form_t *
seq_form_take(const seq_t *seq)
{
	const seq_params_t *params = seq_params_of(seq);
	seq_memories_view_t mem;
	seq_form_t *form;

	form = allocate(1, sizeof(*form));
	form->cores = params->cores;
	form->scratch_words = params->scratch_words;
	for (uint32_t x = 0; x < form->cores; x++) {
		form->core[x] = *seq_core(seq, x);
		seq_memories_view(seq, x, &mem);
		form->store[x] = allocate(CM2_CONTROL_STORE_WORDS,
		    sizeof(*form->store[x]));
		bcopy(mem.raw, form->store[x],
		    CM2_CONTROL_STORE_WORDS * sizeof(*form->store[x]));
		form->scratch[x] = allocate(form->scratch_words,
		    sizeof(*form->scratch[x]));
		bcopy(mem.scratch, form->scratch[x],
		    form->scratch_words * sizeof(*form->scratch[x]));
		copy_fifo(mem.ififo, &form->ififo[x]);
		copy_ofifo(mem.ofifo, &form->ofifo[x]);
	}
	form->host_generation = seq_host_generation(seq);
	return (form);
}

void
seq_form_free(seq_form_t *form)
{
	if (form == NULL)
		return;
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		free(form->store[x]);
		free(form->scratch[x]);
	}
	free(form);
}

void
seq_form_put(seq_form_t *form, uint32_t core, uint16_t address,
    const cm2_microword_t *raw)
{
	check_core(form, core, "seq_form_put");
	form->store[core][address] = *raw;
	form->stores_written |= (uint8_t)(1u << core);
}

bool
seq_form_push(seq_form_t *form, uint32_t core, seq_fifo_which_t which,
    const cm2_seq_word_t *word)
{
	seq_ofifo_word_t output = {
		.data = word->data,
		.parity_ok = word->parity_ok,
		.quarter = 0,
	};
	seq_fifo_copy_t *fifo;

	if (which == SEQ_FIFO_OUTPUT)
		return (seq_form_push_output(form, core, &output));
	check_core(form, core, "seq_form_push");
	fifo = &form->ififo[core];
	if (fifo->count >= SEQ_FIFO_DEPTH)
		return (false);
	fifo->word[fifo->count++] = *word;
	return (true);
}

bool
seq_form_push_output(seq_form_t *form, uint32_t core,
    const seq_ofifo_word_t *word)
{
	seq_ofifo_copy_t *fifo;

	check_core(form, core, "seq_form_push_output");
	fifo = &form->ofifo[core];
	if (fifo->count >= SEQ_FIFO_DEPTH)
		return (false);
	fifo->word[fifo->count++] = *word;
	return (true);
}

/* A caller naming a sequencer the form does not hold aborts. */
static void
check_core(const seq_form_t *form, uint32_t core, const char *caller)
{
	if (core >= form->cores) {
		fprintf(stderr, "%s: no sequencer %u\n", caller,
		    (unsigned int)core);
		abort();
	}
}

void
seq_form_encode(const seq_form_t *form, seq_form_bytes_t *out)
{
	encode_form(form, true, out);
}

void
seq_form_encode_compact(const seq_form_t *form, seq_form_bytes_t *out)
{
	encode_form(form, false, out);
}

/*
 * The compact form's bytes in order, with STORE_BYTES zero bytes put
 * where each core's memories begin, as long as the input reaches there:
 * after every core's registers and after each memories element's
 * scratch words and two FIFOs, whose lengths the FIFOs' counts give.
 */
void
seq_form_expand(const uint8_t *compact, size_t size, uint32_t cores,
    uint32_t scratch_words, seq_form_bytes_t *out)
{
	expansion_t x = {
		.compact = compact, .size = size, .at = 0, .out = out,
	};

	out->length = 0;
	if (!take(&x, cores * SEQ_CORE_SAVED_BYTES))
		return;
	for (uint32_t c = 0; c < cores; c++) {
		bzero(grow(out, STORE_BYTES), STORE_BYTES);
		if (!take(&x, scratch_words * SEQ_SCRATCH_WORD_SAVED_BYTES) ||
		    !take_fifo(&x, CM2_SEQ_WORD_SAVED_BYTES) ||
		    !take_fifo(&x, SEQ_OFIFO_WORD_SAVED_BYTES))
			return;
	}
	/* The host generation, and whatever follows it. */
	(void)take(&x, size - x.at);
}

void
seq_form_bytes_free(seq_form_bytes_t *bytes)
{
	free(bytes->bytes);
	bzero(bytes, sizeof(*bytes));
}

seq_t *
seq_form_restore(const seq_form_t *form, const seq_t *old,
    cm2_budget_t *budget, const seq_env_t *env, bool *stopped)
{
	seq_form_bytes_t saved = { 0 };
	cm2_error_t error = { 0 };
	seq_t *fresh;

	if (seq_create(seq_params_of(old), budget, &fresh, &error) != CM2_OK) {
		fprintf(stderr, "seq_form_restore: %s\n", error.message);
		abort();
	}
	seq_form_encode(form, &saved);
	if (seq_restore_state(fresh, env, saved.bytes, saved.length, stopped,
	    &error) != CM2_OK) {
		fprintf(stderr, "seq_form_restore: %s\n", error.message);
		abort();
	}
	seq_form_bytes_free(&saved);
	for (uint32_t x = 0; x < form->cores; x++) {
		if (!seq_store_dirty(seq_core_store(old, x)) &&
		    (form->stores_written & (1u << x)) == 0)
			seq_core_store_identified(fresh, x,
			    &seq_core_observed(old, x)->identified);
	}
	return (fresh);
}

void
seq_form_save(const seq_t *seq, seq_form_bytes_t *out)
{
	cm2_schema_writer_t writer = { .sink = bytes_sink, .self = out };
	cm2_error_t error = { 0 };

	out->length = 0;
	if (seq_save(seq, &writer, &error) != CM2_OK) {
		fprintf(stderr, "seq_form_save: %s\n", error.message);
		abort();
	}
}

/*
 * The order of src/seq/state.schema's root: every core's registers, then
 * each core's memories (the store's words unless with_stores is false,
 * the scratch words, then each FIFO's count and words, oldest first),
 * then the host generation.
 */
static void
encode_form(const seq_form_t *form, bool with_stores, seq_form_bytes_t *out)
{
	cm2_schema_writer_t writer = { .sink = bytes_sink, .self = out };

	out->length = 0;
	for (uint32_t x = 0; x < form->cores; x++)
		seq_core_encode(&form->core[x], NULL, &writer);
	for (uint32_t x = 0; x < form->cores; x++) {
		for (uint32_t a = 0; with_stores && a < CM2_CONTROL_STORE_WORDS;
		    a++)
			cm2_microword_encode(&form->store[x][a], NULL, &writer);
		for (uint32_t i = 0; i < form->scratch_words; i++)
			seq_scratch_word_encode(&form->scratch[x][i], NULL,
			    &writer);
		encode_fifo(&form->ififo[x], &writer);
		encode_ofifo(&form->ofifo[x], &writer);
	}
	cm2_schema_put_u(&writer, 8, form->host_generation);
}

static void *
allocate(size_t count, size_t size)
{
	void *p = calloc(count, size);

	if (p == NULL) {
		fprintf(stderr, "seq_form: out of memory\n");
		abort();
	}
	return (p);
}

/* Append to a buffer. */
static void
bytes_sink(void *self, const uint8_t *bytes, size_t length)
{
	uint8_t *at = grow(self, length);

	/* Byte by byte: the encoders hand over a few bytes at a time. */
	for (size_t i = 0; i < length; i++)
		at[i] = bytes[i];
}

/*
 * Lengthen a buffer by length bytes, doubling it while it is too short;
 * the place of the bytes added, which the caller fills.
 */
static uint8_t *
grow(seq_form_bytes_t *out, size_t length)
{
	size_t capacity;
	uint8_t *grown;

	if (length > out->capacity - out->length) {
		capacity = out->capacity != 0 ? out->capacity : 4096;
		while (length > capacity - out->length)
			capacity *= 2;
		grown = realloc(out->bytes, capacity);
		if (grown == NULL) {
			fprintf(stderr, "seq_form: out of memory\n");
			abort();
		}
		out->bytes = grown;
		out->capacity = capacity;
	}
	out->length += length;
	return (out->bytes + out->length - length);
}

/*
 * Copy the compact form's next length bytes, or as many as it has left;
 * true when it had them all.
 */
static bool
take(expansion_t *x, size_t length)
{
	size_t left = x->size - x->at;
	size_t copied = length < left ? length : left;

	if (copied != 0)
		bcopy(x->compact + x->at, grow(x->out, copied), copied);
	x->at += copied;
	return (copied == length);
}

/*
 * A FIFO's count and the words it counts, of word_bytes each,
 * little-endian as encoded.
 */
static bool
take_fifo(expansion_t *x, size_t word_bytes)
{
	uint32_t count = 0;

	if (x->size - x->at < FIFO_COUNT_BYTES)
		return (take(x, FIFO_COUNT_BYTES));
	for (uint32_t i = 0; i < FIFO_COUNT_BYTES; i++)
		count |= (uint32_t)x->compact[x->at + i] << (8 * i);
	(void)take(x, FIFO_COUNT_BYTES);
	return (take(x, (size_t)count * word_bytes));
}

static void
encode_fifo(const seq_fifo_copy_t *fifo, const cm2_schema_writer_t *writer)
{
	cm2_schema_put_u(writer, FIFO_COUNT_BYTES, fifo->count);
	for (uint32_t i = 0; i < fifo->count; i++)
		cm2_seq_word_encode(&fifo->word[i], NULL, writer);
}

static void
encode_ofifo(const seq_ofifo_copy_t *fifo, const cm2_schema_writer_t *writer)
{
	cm2_schema_put_u(writer, FIFO_COUNT_BYTES, fifo->count);
	for (uint32_t i = 0; i < fifo->count; i++)
		seq_ofifo_word_encode(&fifo->word[i], NULL, writer);
}

static void
copy_fifo(const seq_fifo_t *fifo, seq_fifo_copy_t *copy)
{
	bzero(copy, sizeof(*copy));
	copy->count = seq_fifo_count(fifo);
	for (uint32_t i = 0; i < copy->count; i++)
		(void)seq_fifo_peek(fifo, i, &copy->word[i]);
}

static void
copy_ofifo(const seq_ofifo_t *fifo, seq_ofifo_copy_t *copy)
{
	bzero(copy, sizeof(*copy));
	copy->count = seq_ofifo_count(fifo);
	for (uint32_t i = 0; i < copy->count; i++)
		(void)seq_ofifo_peek(fifo, i, &copy->word[i]);
}

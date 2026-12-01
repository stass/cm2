/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The FIFO chips: a ring of 512 words per FIFO, four 7201As of 512 x 9
 * bits each [SEQSCH sheets 1, 3; IDT7201 p. 4]. The output FIFO's ring
 * keeps a quarter tag beside each word, in the slot of its word: the
 * board latches its QTR value with the word's upper half and keeps it in
 * the ninth bits of two of the four chips [SEQSCH sheets 3, 34].
 *
 * The ring's struct is defined here and nowhere else, so these functions
 * are the only code that reaches a ring's words and indices. Each checks
 * the count before it reads or writes a slot, so a full or an empty FIFO
 * is a refused push or pop, never an index outside the ring; the slot
 * index is reduced modulo the depth where it is formed. The file
 * allocates nothing, since the slot's computation reads rings through
 * it; seq_fifo_alloc.c makes and releases them.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <strings.h>

#include "core/internal.h"
#include "seq/seq_units.h"

struct seq_fifo {
	cm2_seq_word_t	word[SEQ_FIFO_DEPTH];
	uint16_t	first;		/* index of the oldest word */
	uint16_t	count;		/* 0..512 */
};

/*
 * The output ring: a word ring, whose operations move the words and the
 * indices, and each word's tag at the slot index its word holds.
 */
struct seq_ofifo {
	seq_fifo_t	words;
	uint8_t		quarter[SEQ_FIFO_DEPTH];
};

static uint32_t	slot_index(const seq_fifo_t *fifo, uint32_t offset);

size_t
seq_fifo_bytes(void)
{
	return (sizeof(seq_fifo_t));
}

uint32_t
seq_fifo_count(const seq_fifo_t *fifo)
{
	return (fifo->count);
}

bool
seq_fifo_peek(const seq_fifo_t *fifo, uint32_t offset, cm2_seq_word_t *word)
{
	if (offset >= fifo->count)
		return (false);
	*word = fifo->word[slot_index(fifo, offset)];
	return (true);
}

bool
seq_fifo_push(seq_fifo_t *fifo, const cm2_seq_word_t *word)
{
	if (fifo->count >= SEQ_FIFO_DEPTH)
		return (false);
	fifo->word[slot_index(fifo, fifo->count)] = *word;
	fifo->count++;
	return (true);
}

bool
seq_fifo_pop(seq_fifo_t *fifo, cm2_seq_word_t *word)
{
	if (fifo->count == 0)
		return (false);
	*word = fifo->word[slot_index(fifo, 0)];
	fifo->first = (uint16_t)slot_index(fifo, 1);
	fifo->count--;
	return (true);
}

void
seq_fifo_clear(seq_fifo_t *fifo)
{
	bzero(fifo, sizeof(*fifo));
}

size_t
seq_ofifo_bytes(void)
{
	return (sizeof(seq_ofifo_t));
}

uint32_t
seq_ofifo_count(const seq_ofifo_t *ofifo)
{
	return (seq_fifo_count(&ofifo->words));
}

bool
seq_ofifo_peek(const seq_ofifo_t *ofifo, uint32_t offset,
    seq_ofifo_word_t *word)
{
	cm2_seq_word_t held;

	if (!seq_fifo_peek(&ofifo->words, offset, &held))
		return (false);
	word->data = held.data;
	word->parity_ok = held.parity_ok;
	word->quarter = ofifo->quarter[slot_index(&ofifo->words, offset)];
	return (true);
}

/*
 * The one way into the output chips, so every tag a ring holds is a
 * quarter, 0 to 3: another is a bug in the caller.
 */
bool
seq_ofifo_push(seq_ofifo_t *ofifo, const seq_ofifo_word_t *word)
{
	cm2_seq_word_t held = { .data = word->data,
	    .parity_ok = word->parity_ok };

	if (word->quarter > 3)
		cm2_fatal("an output word tagged %u, not a quarter",
		    (unsigned int)word->quarter);
	if (!seq_fifo_push(&ofifo->words, &held))
		return (false);
	ofifo->quarter[slot_index(&ofifo->words,
	    seq_fifo_count(&ofifo->words) - 1)] = word->quarter;
	return (true);
}

bool
seq_ofifo_pop(seq_ofifo_t *ofifo, seq_ofifo_word_t *word)
{
	uint8_t quarter = ofifo->quarter[slot_index(&ofifo->words, 0)];
	cm2_seq_word_t held;

	if (!seq_fifo_pop(&ofifo->words, &held))
		return (false);
	word->data = held.data;
	word->parity_ok = held.parity_ok;
	word->quarter = quarter;
	return (true);
}

void
seq_ofifo_clear(seq_ofifo_t *ofifo)
{
	bzero(ofifo, sizeof(*ofifo));
}

/*
 * A chip address in the chip-select register is the chip's index in the
 * array, which numbers its chips from physical chip 0 across every
 * section, 2^section_shift to a section; a board's register value has
 * bit 12 set and the board's first chip address plus a register number
 * below 32 in bits 11:0, and a board lies in one section. So the bits
 * above the section's chip bits give the section in both cases, and the
 * tag keeps the two lowest of them [SEQSCH sheet 34; manual 5.8]
 * (reading nexus-read-arbitration). seq_create() admits only a shift
 * below 13.
 */
uint8_t
seq_quarter_tag(uint16_t chip_select, uint8_t section_shift)
{
	return ((uint8_t)((uint32_t)chip_select >> section_shift & 3u));
}

/* The ring slot offset words after the oldest. */
static uint32_t
slot_index(const seq_fifo_t *fifo, uint32_t offset)
{
	return (((uint32_t)fifo->first + offset) % SEQ_FIFO_DEPTH);
}

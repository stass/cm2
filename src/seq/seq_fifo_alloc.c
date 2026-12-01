/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The FIFO rings' allocation, apart from seq_fifo.c because the slot's
 * computation reads rings through that file and the import check
 * (tests/tools/seq-imports.rb) keeps allocation out of the slot's
 * closure. seq_fifo_create() and seq_ofifo_create() are the one way to
 * make each kind of ring, and each returns the ring cleared, so no ring
 * is used before its clear.
 */

#include <stdlib.h>

#include "seq/seq_units.h"

seq_fifo_t *
seq_fifo_create(void)
{
	seq_fifo_t *fifo = calloc(1, seq_fifo_bytes());

	if (fifo != NULL)
		seq_fifo_clear(fifo);
	return (fifo);
}

void
seq_fifo_destroy(seq_fifo_t *fifo)
{
	free(fifo);
}

seq_ofifo_t *
seq_ofifo_create(void)
{
	seq_ofifo_t *ofifo = calloc(1, seq_ofifo_bytes());

	if (ofifo != NULL)
		seq_ofifo_clear(ofifo);
	return (ofifo);
}

void
seq_ofifo_destroy(seq_ofifo_t *ofifo)
{
	free(ofifo);
}

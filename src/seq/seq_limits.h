/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The sizes of a sequencer's registers and memories, which the state
 * schema's generated types header (seq_state_types_gen.h, from
 * src/seq/state.schema) includes for its array counts. It includes
 * nothing of the sequencer's, so the generated header and every header
 * that includes it stay free of cycles.
 */

#ifndef CM2_SEQ_SEQ_LIMITS_H
#define CM2_SEQ_SEQ_LIMITS_H

#define SEQ_REGISTERS		64	/* the 2901 registers [IDT402 p. 5] */
#define SEQ_STACK_DEPTH		33	/* the 2910 stack [IDT410 p. 1] */
#define SEQ_FIFO_DEPTH		512	/* four 7201As [SEQSCH sheets 1, 3] */
#define SEQ_FIFO_HALF		256	/* the 7201A's half-full threshold */
/* The largest scratch RAM a configuration can name: a 16-bit counter. */
#define SEQ_SCRATCH_WORDS_MAX	65536
/*
 * The most chips a section can hold: the chip-select register's bits
 * 11:0 address chips, bit 12 the boards' registers (manual 5.8).
 */
#define SEQ_SECTION_CHIPS_MAX	4096

#endif /* CM2_SEQ_SEQ_LIMITS_H */

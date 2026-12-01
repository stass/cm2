/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The packed engine's state, for the files of the packed engine
 * (packed_engine.c, packed_memory.c) and for the tests that look inside
 * it (test_array_api.c, test_array_differential.c). Nothing else
 * includes this.
 *
 * Elements. Every plane and every per-chip element is one array of words
 * in the layout of packed_kernels.h, processor p at bit p, chip c in lane
 * c mod 4 of word c / 4. Each array has `words` words, the processors'
 * words rounded up to an even count so that it is a whole number of
 * 16-byte vectors; the bits beyond the machine's processors are zero in
 * every array at every commit.
 *
 * Steps. Each element has a current array and a next array. A step reads
 * the current arrays and writes, section by section, the next array of
 * each element it changes, setting the element's bit in the section's
 * dirty mask; a step function either writes every word of its section's
 * range or first copies the section's current words. Commit visits the
 * elements of the masks' union in ascending order, copies the current
 * words of the sections a dirty element was not written in, clears the
 * padding and exchanges the two arrays. begin_step clears the masks, so
 * what a discarded step wrote into the next arrays is never committed.
 *
 * Memory. Data rows and the deviation store live in reserved address
 * space, committed in units when a write first stores a nonzero byte in
 * one (packed_memory.c).
 */

#ifndef CM2_ARRAY_PACKED_ENGINE_H
#define CM2_ARRAY_PACKED_ENGINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/array.h>
#include <cm2/error.h>

#include "array/array_impl.h"
#include "platform/platform.h"

/* The elements: the planes, then the per-chip fields, each one array. */
#define PACKED_PLANE(plane)	((int)(plane))
#define PACKED_FIELD(field)	((int)CM2_ARRAY_PLANE_COUNT + (int)(field))
#define PACKED_ELEMENT_COUNT						\
	((int)CM2_ARRAY_PLANE_COUNT + (int)CM2_ARRAY_CHIP_ENGINE_FIELD_COUNT)

_Static_assert(PACKED_ELEMENT_COUNT <= 64,
    "a section's dirty mask has one bit per element");

/* An element's bit in a dirty mask. */
#define PACKED_ELEMENT_BIT(element)	(UINT64_C(1) << (element))

/*
 * A block of ARRAY_BLOCK_PROCESSORS processors is PACKED_BLOCK_WORDS words
 * of every element. A range, and each section of a machine of two or more
 * sections, is a run of whole blocks, so a fact kept per block is
 * rederived for one section without touching another section's blocks.
 */
#define PACKED_BLOCK_WORDS	(ARRAY_BLOCK_PROCESSORS / 64)
#define PACKED_MAX_BLOCKS						\
	((CM2_ARRAY_MAX_PROCESSORS + ARRAY_BLOCK_PROCESSORS - 1) /	\
	ARRAY_BLOCK_PROCESSORS)

/*
 * One store of memory: rows of `stride` bytes, a power of two, in reserved
 * address space committed `unit` bytes at a time, a power of two no smaller
 * than the stride or the host page. So every row lies in one unit, and a
 * row whose unit is uncommitted holds only zero bytes: a unit is committed
 * by the first write that stores a nonzero byte in it.
 */
typedef struct packed_store {
	cm2_vm_region_t	 region;
	size_t		 stride;
	size_t		 unit;
	uint64_t	*committed;	/* bit u: unit u is committed */
	uint64_t	 units_committed;
} packed_store_t;

/*
 * A section's memory write, computed in its step and stored at commit:
 * the row, and the merged data words and deviation bytes of the section's
 * chips in staged_data and staged_deviation. A write at a part's per-node
 * rows merges each chip's word at its own node's row and is stored chip
 * by chip at those rows (array_step_memory_row()).
 */
typedef struct packed_staged_write {
	bool		active;
	bool		deviation_zero;	/* every deviation is 0 */
	bool		node_rows;	/* at per-node rows, not at row */
	uint32_t	row;
} packed_staged_write_t;

typedef struct packed_engine {
	const cm2_array_params_t *params;
	uint32_t	 chips;
	uint32_t	 rows;
	uint32_t	 words;		/* per element, rounded up to even */
	uint32_t	 used_words;	/* the words holding processors */
	uint64_t	 last_mask;	/* processors of the last used word */
	bool		 flip_skip;	/* the fast path array-flip-skip */

	/*
	 * The state: per element, its current and next words, which commit
	 * exchanges; both point into one allocation.
	 */
	uint64_t	*elements;
	uint64_t	*current[PACKED_ELEMENT_COUNT];
	uint64_t	*next[PACKED_ELEMENT_COUNT];

	/*
	 * Facts derived from the current state, rederived where commit or
	 * restore changes what they come from.
	 */
	uint64_t	(*flip_masks)[4];	/* per word, one per stage */
	/* Per block: every flip mask of its words is 0, the identity. */
	bool		 flip_identity[PACKED_MAX_BLOCKS];
	uint32_t	 parity_chips;		/* chips with Parity-p set */
	/* Per section: a chip holds a pending code, or any pending field. */
	bool		 codes_pending[CM2_ARRAY_MAX_SECTIONS];
	bool		 pending_nonzero[CM2_ARRAY_MAX_SECTIONS];

	/* Memory (packed_memory.c). */
	packed_store_t	 data;		/* the rows, processor p at bit p */
	packed_store_t	 deviation;	/* per row and chip: K XOR E(D) */
	uint64_t	*deviation_rows;	/* bit r: a nonzero deviation */
	bool		 any_deviation_row;	/* a bit of it is set */
	/* E(D) = ecc_low[D & 0xff] ^ ecc_high[D >> 8], E being affine. */
	uint8_t		 ecc_low[256];
	uint8_t		 ecc_high[256];
	/* Per stage and control byte: the low positions it exchanges. */
	uint16_t	 flip_stage_masks[4][256];

	/* The step's own state, valid between begin_step and commit. */
	/* Per section, the elements the step wrote there: bit e, element e. */
	uint64_t	 dirty[CM2_ARRAY_MAX_SECTIONS];
	uint64_t	 covered[CM2_ARRAY_MAX_SECTIONS];	/* item bits */
	/*
	 * Whether a load checked on a chip of the section had a syndrome
	 * other than 0; then syndrome[] holds each chip's, 0 if unchecked.
	 */
	bool		 syndrome_nonzero[CM2_ARRAY_MAX_SECTIONS];
	bool		 next_codes_pending[CM2_ARRAY_MAX_SECTIONS];
	bool		 next_pending_nonzero[CM2_ARRAY_MAX_SECTIONS];
	packed_staged_write_t staged[CM2_ARRAY_MAX_SECTIONS];
	uint64_t	*staged_data;		/* words, as the rows */
	uint8_t		*staged_deviation;	/* per chip */
	uint64_t	*loaded;		/* words: corrected loads */
	uint64_t	*lanes;			/* words: gathered data lanes */
	uint64_t	*driven;		/* words: the chips' drive */
	uint8_t		*lane_deviation;	/* per chip: K XOR E(D) */
	uint8_t		*syndrome;		/* per chip */
	uint64_t	*values;		/* words: a part's values */
	uint64_t	*discarded;		/* words: an unwritten flag */
} packed_engine_t;

/* The memory of the packed engine (packed_memory.c). */

/* Address space and heap the memory of these parameters takes. */
uint64_t	packed_memory_bytes(const cm2_array_params_t *params);
cm2_status_t	packed_memory_create(packed_engine_t *engine,
		    cm2_error_t *error);
void		packed_memory_destroy(packed_engine_t *engine);

/* E(D), from the engine's tables. */
uint8_t		packed_ecc(const packed_engine_t *engine, uint16_t data);

/*
 * The words of a row, or a static zero row where its unit is uncommitted;
 * the deviation bytes of a row, indexed by chip, or NULL when every one is
 * zero.
 */
const uint64_t	*packed_row(const packed_engine_t *engine, uint32_t row);
const uint8_t	*packed_row_deviation(const packed_engine_t *engine,
		    uint32_t row);

/*
 * Commit the units a write of a row needs before it stores: the data unit
 * when it stores a nonzero data byte, the deviation unit when it stores a
 * nonzero deviation. The only fallible step of a memory write.
 */
cm2_status_t	packed_memory_reserve(packed_engine_t *engine, uint32_t row,
		    bool data_nonzero, bool deviation_nonzero,
		    cm2_error_t *error);

/*
 * The write funnel, the only writer of memory: store the lanes of chips
 * [first_chip, end_chip), a range that is not empty, of a row from data
 * (words indexed as the row) and their deviations from deviation
 * (indexed by chip), NULL for none. A row whose deviation
 * becomes nonzero is marked, and the mark is never cleared. The units of
 * any nonzero byte were reserved. While audited has an audit window open,
 * the first chip whose stored word, data or check bits, changes is
 * reported to it; a restore passes NULL, since it closes any window
 * itself.
 */
void		packed_memory_write(packed_engine_t *engine,
		    cm2_array_t *audited, uint32_t row, uint32_t first_chip,
		    uint32_t end_chip, const uint64_t *data,
		    const uint8_t *deviation);

/*
 * Whether rows row_a and row_b hold the same in chips [first_chip,
 * end_chip): data, deviation and may-deviate bit, read through the
 * commit bitmaps.
 */
bool		packed_rows_equal(const packed_engine_t *engine,
		    uint32_t first_chip, uint32_t end_chip, uint32_t row_a,
		    uint32_t row_b);

bool		packed_row_may_deviate(const packed_engine_t *engine,
		    uint32_t row);
uint64_t	packed_pages_committed(const packed_engine_t *engine);

#endif /* CM2_ARRAY_PACKED_ENGINE_H */

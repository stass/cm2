/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The packed engine's memory: the data rows, the deviation store and the
 * write funnel.
 *
 * A data row holds a bit per processor, processor p at bit p, so a chip's
 * 16-bit word is its lane of the row's words. The deviation store holds a
 * byte per chip and row: Delta = K XOR E(D), the stored check bits against
 * the ECC-mode check bits of the stored data. A full ECC-mode write by the
 * chips stores Delta = 0, so the store stays zero, and uncommitted, for
 * memory written that way, and an ECC-mode read finds its syndrome in it
 * without computing a check bit.
 *
 * Both stores are reserved address space, committed one unit at a time by
 * the first write that stores a nonzero byte in the unit; until then the
 * unit reads as zero without being touched, through a static zero row.
 * Nothing is decommitted. Committing is the one fallible step of a write,
 * so a step reserves the units its write needs while it can still fail
 * and stores them only at commit (packed_memory_reserve(), then
 * packed_memory_write()).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/error.h>

#include "array/array_tables.h"
#include "array/packed_engine.h"
#include "array/packed_kernels.h"
#include "core/internal.h"
#include "platform/platform.h"

/* What an uncommitted unit reads as: the widest row of either store. */
static const uint64_t	zero_row[CM2_ARRAY_MAX_PROCESSORS / 64];

/* The layout of one store, from its row size and row count. */
typedef struct store_shape {
	size_t	stride;
	size_t	unit;
	size_t	bytes;		/* the reservation, whole units */
	size_t	bitmap_words;	/* one bit per unit */
} store_shape_t;

static void		audit_write(const packed_engine_t *engine,
			    cm2_array_t *audited, uint32_t row,
			    uint32_t first_chip, uint32_t end_chip,
			    const uint64_t *data, const uint8_t *deviation);
static void		check_row(const packed_engine_t *engine, uint32_t row);
static void		mark_row_may_deviate(packed_engine_t *engine,
			    uint32_t row);
static bool		deviation_none(const uint8_t *deviation,
			    uint32_t first_chip, uint32_t end_chip);
static uint64_t		range_lanes(uint32_t first_chip, uint32_t end_chip,
			    uint32_t w);
static store_shape_t	store_shape(size_t row_bytes, uint32_t rows);
static cm2_status_t	store_create(packed_store_t *store, store_shape_t shape,
			    cm2_error_t *error);
static bool		store_unit_committed(const packed_store_t *store,
			    uint32_t row);
static cm2_status_t	store_reserve_row(packed_store_t *store, uint32_t row,
			    cm2_error_t *error);
static void		store_destroy(packed_store_t *store);

/* Data rows hold a bit per processor; the deviation store a byte per chip. */
static store_shape_t
data_shape(const cm2_array_params_t *params)
{
	return (store_shape(params->processors / 8, params->memory_bits));
}

static store_shape_t
deviation_shape(const cm2_array_params_t *params)
{
	return (store_shape(params->processors / 16, params->memory_bits));
}

/*
 * The stride is the row size rounded up to a power of two of at least 16
 * bytes, so rows stay 16-byte aligned and a unit holds whole rows; the
 * unit is the larger of the stride and the host page.
 */
static store_shape_t
store_shape(size_t row_bytes, uint32_t rows)
{
	size_t page = cm2_vm_page_size();
	store_shape_t shape;
	size_t units;

	shape.stride = 16;
	while (shape.stride < row_bytes)
		shape.stride *= 2;
	shape.unit = shape.stride > page ? shape.stride : page;
	units = ((size_t)rows * shape.stride + shape.unit - 1) / shape.unit;
	shape.bytes = units * shape.unit;
	shape.bitmap_words = (units + 63) / 64;
	return (shape);
}

uint64_t
packed_memory_bytes(const cm2_array_params_t *params)
{
	store_shape_t data = data_shape(params);
	store_shape_t deviation = deviation_shape(params);
	size_t row_marks = ((size_t)params->memory_bits + 63) / 64;

	return ((uint64_t)data.bytes + deviation.bytes +
	    (data.bitmap_words + deviation.bitmap_words + row_marks) *
	    sizeof(uint64_t));
}

cm2_status_t
packed_memory_create(packed_engine_t *engine, cm2_error_t *error)
{
	const cm2_array_params_t *params = engine->params;
	cm2_status_t status;

	for (unsigned int byte = 0; byte < 256; byte++) {
		engine->ecc_low[byte] = ecc_check_bits((uint16_t)byte);
		engine->ecc_high[byte] = (uint8_t)(ecc_check_bits(
		    (uint16_t)(byte << 8)) ^ ECC_ZERO_CHECK);
	}

	engine->deviation_rows = calloc(((size_t)params->memory_bits + 63) /
	    64, sizeof(uint64_t));
	if (engine->deviation_rows == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "out of memory for the deviation marks of %u rows",
		    params->memory_bits));
	status = store_create(&engine->data, data_shape(params), error);
	if (status == CM2_OK)
		status = store_create(&engine->deviation,
		    deviation_shape(params), error);
	return (status);
}

static cm2_status_t
store_create(packed_store_t *store, store_shape_t shape, cm2_error_t *error)
{
	cm2_status_t status;

	store->stride = shape.stride;
	store->unit = shape.unit;
	store->committed = calloc(shape.bitmap_words, sizeof(uint64_t));
	if (store->committed == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "out of memory for a commit bitmap of %zu words",
		    shape.bitmap_words));
	status = cm2_vm_reserve(shape.bytes, &store->region, error);
	if (status != CM2_OK)
		store->region.base = NULL;
	return (status);
}

/* Releases whatever packed_memory_create() took, even partly. */
void
packed_memory_destroy(packed_engine_t *engine)
{
	store_destroy(&engine->data);
	store_destroy(&engine->deviation);
	free(engine->deviation_rows);
}

static void
store_destroy(packed_store_t *store)
{
	if (store->region.base != NULL)
		cm2_vm_release(&store->region);
	free(store->committed);
}

uint8_t
packed_ecc(const packed_engine_t *engine, uint16_t data)
{
	return ((uint8_t)(engine->ecc_low[data & 0xff] ^
	    engine->ecc_high[data >> 8]));
}

/*
 * Every row index reaches the stores through here first. Decode masks a
 * cycle's address to the memory and restores check theirs, so a row
 * beyond the memory is an internal error, never a guest's.
 */
static void
check_row(const packed_engine_t *engine, uint32_t row)
{
	if (row >= engine->rows)
		cm2_fatal("row %u beyond the memory's %u", row, engine->rows);
}

const uint64_t *
packed_row(const packed_engine_t *engine, uint32_t row)
{
	const packed_store_t *store = &engine->data;

	check_row(engine, row);
	if (!store_unit_committed(store, row))
		return (zero_row);
	return ((const uint64_t *)(const void *)(store->region.base +
	    (size_t)row * store->stride));
}

const uint8_t *
packed_row_deviation(const packed_engine_t *engine, uint32_t row)
{
	const packed_store_t *store = &engine->deviation;

	if (!packed_row_may_deviate(engine, row) ||
	    !store_unit_committed(store, row))
		return (NULL);
	return (store->region.base + (size_t)row * store->stride);
}

/*
 * Set row's may-deviate bit and the engine's flag that some row may
 * deviate: the one writer of both. Neither is ever cleared, so the bits
 * cover every row that holds a deviating word.
 */
static void
mark_row_may_deviate(packed_engine_t *engine, uint32_t row)
{
	check_row(engine, row);
	engine->deviation_rows[row / 64] |= UINT64_C(1) << (row % 64);
	engine->any_deviation_row = true;
}

bool
packed_row_may_deviate(const packed_engine_t *engine, uint32_t row)
{
	check_row(engine, row);
	return ((engine->deviation_rows[row / 64] >> (row % 64) & 1) != 0);
}

cm2_status_t
packed_memory_reserve(packed_engine_t *engine, uint32_t row,
    bool data_nonzero, bool deviation_nonzero, cm2_error_t *error)
{
	cm2_status_t status = CM2_OK;

	check_row(engine, row);
	if (data_nonzero)
		status = store_reserve_row(&engine->data, row, error);
	if (status == CM2_OK && deviation_nonzero)
		status = store_reserve_row(&engine->deviation, row, error);
	return (status);
}

static cm2_status_t
store_reserve_row(packed_store_t *store, uint32_t row, cm2_error_t *error)
{
	size_t unit = (size_t)row * store->stride / store->unit;
	cm2_status_t status;

	if (store_unit_committed(store, row))
		return (CM2_OK);
	status = cm2_vm_commit(&store->region, unit * store->unit, store->unit,
	    error);
	if (status != CM2_OK)
		return (status);
	store->committed[unit / 64] |= UINT64_C(1) << (unit % 64);
	store->units_committed++;
	return (CM2_OK);
}

static bool
store_unit_committed(const packed_store_t *store, uint32_t row)
{
	size_t unit = (size_t)row * store->stride / store->unit;

	return ((store->committed[unit / 64] >> (unit % 64) & 1) != 0);
}

/*
 * The lanes of chips [first_chip, end_chip) within word w: whole words in
 * the middle of the range, part of a word at either end.
 */
static uint64_t
range_lanes(uint32_t first_chip, uint32_t end_chip, uint32_t w)
{
	uint64_t mask = 0;

	for (unsigned int lane = 0; lane < PACKED_WORD_CHIPS; lane++) {
		uint32_t chip = w * PACKED_WORD_CHIPS + lane;

		if (chip >= first_chip && chip < end_chip)
			mask |= UINT64_C(0xffff) << (16 * lane);
	}
	return (mask);
}

void
packed_memory_write(packed_engine_t *engine, cm2_array_t *audited,
    uint32_t row, uint32_t first_chip, uint32_t end_chip,
    const uint64_t *data, const uint8_t *deviation)
{
	packed_store_t *data_store = &engine->data;
	packed_store_t *deviation_store = &engine->deviation;
	uint32_t first_word, last_word;
	uint64_t first_lanes, last_lanes;
	uint8_t *stored_deviation;
	bool deviation_nonzero = false;

	check_row(engine, row);
	if (end_chip <= first_chip || end_chip > engine->chips)
		cm2_fatal("row %u: a write of chips %u to %u", row, first_chip,
		    end_chip);
	first_word = first_chip / PACKED_WORD_CHIPS;
	last_word = (end_chip - 1) / PACKED_WORD_CHIPS;
	first_lanes = range_lanes(first_chip, end_chip, first_word);
	last_lanes = range_lanes(first_chip, end_chip, last_word);
	if (audited != NULL && array_audit_open(audited))
		audit_write(engine, audited, row, first_chip, end_chip, data,
		    deviation);

	/*
	 * The data lanes: merged into the row where its unit is committed;
	 * elsewhere the row holds zeros, which the lanes must be. Only the
	 * range's first and last words can hold chips outside it.
	 */
	if (store_unit_committed(data_store, row)) {
		uint8_t *row_bytes = data_store->region.base +
		    (size_t)row * data_store->stride;
		uint64_t *stored = (uint64_t *)(void *)row_bytes;
		uint64_t first_kept = stored[first_word] & ~first_lanes;
		uint64_t last_kept = stored[last_word] & ~last_lanes;

		bcopy(data + first_word, stored + first_word,
		    (size_t)(last_word - first_word + 1) * sizeof(uint64_t));
		stored[first_word] = first_kept |
		    (stored[first_word] & first_lanes);
		stored[last_word] = last_kept |
		    (stored[last_word] & last_lanes);
	} else {
		uint64_t bits = (data[first_word] & first_lanes) |
		    (data[last_word] & last_lanes);

		for (uint32_t w = first_word + 1; w < last_word; w++)
			bits |= data[w];
		if (bits != 0)
			cm2_fatal("row %u: a nonzero data word without its "
			    "unit reserved", row);
	}

	/*
	 * The deviations: a row with none stored and none to store already
	 * holds zeros, committed or not, and needs no access.
	 */
	if (deviation != NULL) {
		uint8_t bits = 0;

		for (uint32_t chip = first_chip; chip < end_chip; chip++)
			bits |= deviation[chip];
		deviation_nonzero = bits != 0;
	}
	if (!deviation_nonzero && !packed_row_may_deviate(engine, row))
		return;
	if (deviation_nonzero)
		mark_row_may_deviate(engine, row);
	if (!store_unit_committed(deviation_store, row)) {
		if (deviation_nonzero)
			cm2_fatal("row %u: a nonzero deviation without its "
			    "unit reserved", row);
		return;
	}
	stored_deviation = deviation_store->region.base +
	    (size_t)row * deviation_store->stride;
	if (deviation != NULL)
		bcopy(deviation + first_chip, stored_deviation + first_chip,
		    end_chip - first_chip);
	else
		bzero(stored_deviation + first_chip, end_chip - first_chip);
}

/*
 * The audit's comparison of a write with the words it replaces: the first
 * chip whose data, or else whose check bits, Delta XOR E(D), it changes.
 */
static void
audit_write(const packed_engine_t *engine, cm2_array_t *audited,
    uint32_t row, uint32_t first_chip, uint32_t end_chip,
    const uint64_t *data, const uint8_t *deviation)
{
	const uint64_t *stored = packed_row(engine, row);
	const uint8_t *stored_deviation = packed_row_deviation(engine, row);
	cm2_array_item_t item = {
		.kind = CM2_ARRAY_ITEM_MEMORY,
		.row = row,
	};

	for (uint32_t chip = first_chip; chip < end_chip; chip++) {
		uint32_t w = chip / PACKED_WORD_CHIPS;
		unsigned int lane = chip % PACKED_WORD_CHIPS;
		uint16_t was_data = packed_lane(stored[w], lane);
		uint16_t now_data = packed_lane(data[w], lane);
		uint8_t was_check = packed_ecc(engine, was_data) ^
		    (stored_deviation != NULL ? stored_deviation[chip] : 0);
		uint8_t now_check = packed_ecc(engine, now_data) ^
		    (deviation != NULL ? deviation[chip] : 0);

		item.chip = chip;
		if (was_data != now_data) {
			item.field = CM2_ARRAY_MEMORY_DATA;
			array_audit_changed(audited, &item, was_data,
			    now_data);
			return;
		}
		if (was_check != now_check) {
			item.field = CM2_ARRAY_MEMORY_CHECK;
			array_audit_changed(audited, &item, was_check,
			    now_check);
			return;
		}
	}
}

bool
packed_rows_equal(const packed_engine_t *engine, uint32_t first_chip,
    uint32_t end_chip, uint32_t row_a, uint32_t row_b)
{
	const uint64_t *data_a = packed_row(engine, row_a);
	const uint64_t *data_b = packed_row(engine, row_b);
	const uint8_t *deviation_a, *deviation_b;
	uint32_t first_word, last_word;

	if (end_chip <= first_chip || end_chip > engine->chips)
		cm2_fatal("rows %u and %u: a comparison of chips %u to %u",
		    row_a, row_b, first_chip, end_chip);
	if (packed_row_may_deviate(engine, row_a) !=
	    packed_row_may_deviate(engine, row_b))
		return (false);
	/*
	 * The range's first and last words may hold chips outside it, so
	 * they compare through the range's lanes; the words between hold
	 * only chips inside it and compare whole.
	 */
	first_word = first_chip / PACKED_WORD_CHIPS;
	last_word = (end_chip - 1) / PACKED_WORD_CHIPS;
	if (((data_a[first_word] ^ data_b[first_word]) &
	    range_lanes(first_chip, end_chip, first_word)) != 0 ||
	    ((data_a[last_word] ^ data_b[last_word]) &
	    range_lanes(first_chip, end_chip, last_word)) != 0)
		return (false);
	if (last_word > first_word + 1 && bcmp(data_a + first_word + 1,
	    data_b + first_word + 1, (last_word - first_word - 1) *
	    sizeof(data_a[0])) != 0)
		return (false);
	/*
	 * A row with no deviation storage deviates nowhere, so it equals
	 * another such row, and a row with storage only where every byte of
	 * the range is zero.
	 */
	deviation_a = packed_row_deviation(engine, row_a);
	deviation_b = packed_row_deviation(engine, row_b);
	if (deviation_a == NULL && deviation_b == NULL)
		return (true);
	if (deviation_a != NULL && deviation_b != NULL)
		return (bcmp(deviation_a + first_chip, deviation_b + first_chip,
		    end_chip - first_chip) == 0);
	return (deviation_none(deviation_a != NULL ? deviation_a : deviation_b,
	    first_chip, end_chip));
}

/* Whether deviation holds zero for chips first_chip to end_chip - 1. */
static bool
deviation_none(const uint8_t *deviation, uint32_t first_chip,
    uint32_t end_chip)
{
	for (uint32_t chip = first_chip; chip < end_chip; chip++) {
		if (deviation[chip] != 0)
			return (false);
	}
	return (true);
}

uint64_t
packed_pages_committed(const packed_engine_t *engine)
{
	size_t page = cm2_vm_page_size();

	return ((engine->data.units_committed * engine->data.unit +
	    engine->deviation.units_committed * engine->deviation.unit) /
	    page);
}

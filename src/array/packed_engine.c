/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The packed engine: the fast path array-packed, defined as equal to the
 * reference engine at every observable boundary.
 *
 * Every plane and per-chip element is an array of 64-bit words, 64
 * processors or four chips to a word (packed_kernels.h), and memory is a
 * bit per processor per row plus a deviation byte per chip and row
 * (packed_memory.c). Each opcode is one step function over a section's
 * words: it reads the current arrays and writes whole words of the next
 * arrays (packed_engine.h), so a step never changes the state it reads,
 * and a stop discards the step as it does the reference engine's. The
 * rare opcodes, READ and the RUG operations, and the error machinery work
 * chip by chip on the same arrays.
 *
 * A step reaches the engine in one of two ways. Bus by bus, the driver
 * asks for the chips' drives of each bus into their slot (packed_drive())
 * and, once every bus is resolved, for the chips' receive, which gathers
 * the resolved lanes into words (packed_receive()). In a bundle the
 * one-pass step takes, the driver hands the engine each section whole
 * (packed_step_alone()), after the parts' receives: every memory lane
 * then carries what the chips drive where they drive it and the stored
 * bit elsewhere, so the engine loads the stored row directly and
 * computes its drives in the same pass. Both ways end in the same
 * section receive, receive_section().
 *
 * The memory check uses the deviation Delta = K XOR E(D) of the resolved
 * lanes: a chip in ECC mode whose deviation is zero reads clean. Every
 * chip of a row with no deviation stored does, so the check looks only
 * at chips in parity mode and at chips with a nonzero deviation.
 *
 * The engine follows the cycles' declarations rather than checking them:
 * the reference engine's checked accessors enforce them, and the
 * differential suite compares the written bits and inference records
 * that the two engines' loads and reads lead to.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>

#include "array/array_impl.h"
#include "array/array_tables.h"
#include "array/part.h"
#include "array/packed_engine.h"
#include "array/packed_kernels.h"
#include "core/internal.h"
#include "platform/platform.h"

/* One section's view of a step, as the step functions use it. */
typedef struct packed_section {
	packed_engine_t			*engine;
	array_step_t			*step;
	const array_cycle_t		*cycle;
	uint32_t			 section;
	uint32_t			 selected;	/* a chip, or NO_CHIP */
	uint32_t			 first_chip;
	uint32_t			 end_chip;
	uint32_t			 first_word;
	uint32_t			 end_word;
	/* What the chips drove toward the sequencer, for a step alone. */
	uint8_t				 global_lines;
	bool				 instr_driven;
	uint16_t			 instr_word;
} packed_section_t;

/* A section's resolved memory lanes, as its loads receive them. */
typedef struct packed_lanes {
	const uint64_t	*data;		/* words, as the rows */
	const uint8_t	*deviation;	/* per chip: K XOR E(D); NULL: all 0 */
} packed_lanes_t;

/*
 * How a step's receive treats the words its chips drive, as
 * packed_step_alone() decides it (alone_drive_write()). The step bus by
 * bus and a step that writes nothing do not use them. A step alone that
 * writes takes them from the receive in the engine's driven words, for
 * prepare_write(), except a clean STORE write, whose receive stages them
 * as the row's words and reserves the row itself.
 */
typedef enum drive_write {
	DRIVE_WRITE_NONE,	/* the drive is not written */
	DRIVE_WRITE_SCRATCH,	/* into driven, for prepare_write() */
	DRIVE_WRITE_STAGED	/* the staged row, reserved by the STORE */
} drive_write_t;

/*
 * How the words a strobing cycle hands pass_light_inputs() hold each
 * chip's term: as a lane that is nonzero where the term is set, as the
 * global drive computes it, or as the chip's next Global-latch, which a
 * STORE's receive sets to the NOR of the term over the chip's processors
 * and so is 0 in lane bit 0 where the term is set.
 */
typedef enum light_terms {
	LIGHT_TERMS_NONZERO,
	LIGHT_TERMS_NEXT_LATCH
} light_terms_t;

/*
 * A STORE's section-wide inputs, as its per-word functions read them: the
 * section's ALU tables, the state before the step and the cycle's CUBE.
 */
typedef struct store_inputs {
	packed_table_t		 carry_table;
	packed_table_t		 sum_table;
	const uint64_t		*a;
	const uint64_t		*b;
	const uint64_t		*c;
	const uint64_t		*f;
	const uint64_t		*cond;
	const uint64_t		*flag;		/* flag FLAGW, or zero words */
	const uint64_t		*enable;	/* Global-Enable */
	const uint64_t		*cube_sel_xor;
	uint64_t		 cube;		/* CUBE in every lane */
	uint64_t		(*flip_masks)[4];
} store_inputs_t;

/* A word's carry, and its global term: COND AND the carry. */
typedef struct store_term {
	uint64_t	carry;
	uint64_t	term;
} store_term_t;

/*
 * A word's receive: the next words of flag FLAGW, the global latch and
 * cube select; in lane ones, bit 0 of each chip's lane (the bits of
 * PACKED_LANE_ONES), the chips that pull their half's global line; and
 * the processors whose COND is 0.
 */
typedef struct store_receive {
	uint64_t	flag;
	uint64_t	global_latch;
	uint64_t	cube_select;
	uint64_t	pulls;
	uint64_t	missing;
} store_receive_t;

/*
 * Where a STORE's pass writes: the next words of flag FLAGW, or the
 * engine's discarded words when FLAGW names no plane, of the global latch
 * and of cube select, and the words the chips drive, or NULL when the
 * pass does not drive.
 */
typedef struct store_outputs {
	uint64_t	*flag;
	uint64_t	*global_latch;
	uint64_t	*cube_select;
	uint64_t	*drive;
} store_outputs_t;

/*
 * What a STORE's pass does over a run of words besides the receive: no
 * more, or also each word's drive, through the flippers or, in a run
 * whose flippers are all at the identity under array-flip-skip, not.
 */
typedef enum store_mode {
	STORE_RECEIVE,
	STORE_DRIVE_FLIPPED,
	STORE_DRIVE_UNFLIPPED
} store_mode_t;

/* What a STORE's pass gathers over a run of words. */
typedef struct store_sums {
	uint64_t	pulls;		/* lane ones: chips pulling the line */
	uint64_t	missing;	/* processors whose COND is 0 */
	uint64_t	drive_bits;	/* the OR of the driven words */
} store_sums_t;

/*
 * A run of a section's words in one half of the section (word_run_at()).
 * The drives either flip every word of the run, or, under array-flip-skip,
 * none, every flipper of every block of the run being at the identity.
 * processors holds the bits of each of its words that hold processors:
 * all of them but in the machine's last word when it is partial, which
 * is a run of its own.
 */
typedef struct word_run {
	uint32_t	first_word;
	uint32_t	end_word;
	uint32_t	half;
	bool		flip;
	uint64_t	processors;
} word_run_t;

/*
 * A row as the stored-word reads see it: its data words and its
 * deviations, or NULL where it holds none (packed_row_deviation()).
 */
typedef struct packed_row_view {
	uint32_t	 row;
	const uint64_t	*data;
	const uint8_t	*deviation;
} packed_row_view_t;

/* A half of a section is 512 chips (array_chip_half()). */
#define PACKED_HALF_CHIPS	512U

/* Reads as an element, a plane or a flag that is 0 everywhere. */
static const uint64_t	zero_words[CM2_ARRAY_MAX_PROCESSORS / 64];

_Static_assert(PACKED_BLOCK_WORDS * PACKED_WORD_CHIPS == ARRAY_BLOCK_CHIPS,
    "a block's chips fill its words, four to a word");

static const uint64_t	*check_loads(packed_section_t *ps,
			    const packed_lanes_t *lanes, bool cycle_parity,
			    uint32_t only_chip);
static void	check_chip_load(packed_section_t *ps, uint32_t chip,
		    bool parity_mode, uint8_t deviation);
static uint16_t	chip_value(const uint64_t *words, uint32_t chip);
static drive_write_t alone_drive_write(const packed_section_t *ps);
static void	drive_cube(packed_section_t *ps, array_part_drive_t *slot);
static void	pass_light_inputs(packed_section_t *ps, array_range_t range,
		    const uint64_t *terms, light_terms_t form);
static void	drive_route_global(packed_section_t *ps,
		    array_part_drive_t *slot, const uint64_t *enable,
		    uint64_t *terms);
static void	drive_route_output(packed_section_t *ps, array_bus_t bus,
		    array_part_drive_t *slot);
static void	latch_cube(packed_section_t *ps);
static void	load_io_lines(packed_section_t *ps);
static uint64_t	*release_io_lines(packed_section_t *ps);
static void	route_memory_check(packed_section_t *ps,
		    const packed_lanes_t *lanes);
static uint16_t	router_value(packed_section_t *ps,
		    const array_action_t *action, array_part_value_t what,
		    uint32_t chip, uint32_t arg);
static void	store_request(packed_section_t *ps);
static packed_row_view_t row_view(const packed_engine_t *engine,
		    uint32_t row);
static void	packed_stored_word(const packed_engine_t *engine,
		    uint32_t chip, uint32_t row, uint16_t *data,
		    uint8_t *check);
static bool	chips_drive_word(const array_cycle_t *cycle);
static bool	block_at_identity(const packed_engine_t *engine,
		    uint32_t block);
static bool	block_flips(const packed_engine_t *engine, uint32_t block);
static void	audit_element(const packed_engine_t *engine,
		    cm2_array_t *audited, int element,
		    const uint64_t *current, const uint64_t *next);
static void	commit_element(packed_engine_t *engine,
		    cm2_array_t *audited, int element);
static void	compute_global_terms(packed_section_t *ps,
		    uint64_t *restrict out);
static void	compute_rug_read_lanes(packed_section_t *ps, uint64_t *out);
static void	compute_store_lanes(packed_section_t *ps, uint64_t *out);
static void	cover(packed_section_t *ps, cm2_array_written_t item);
static void	derive_flip_masks(packed_engine_t *engine, uint32_t first_word,
		    uint32_t end_word);
static void	derive_pending(packed_engine_t *engine, uint32_t section);
static void	drive_route_check(packed_section_t *ps,
		    array_part_drive_t *slot);
static void	drive_word(packed_section_t *ps, array_bus_t bus,
		    array_part_drive_t *slot);
static const uint64_t *element_after(const packed_section_t *ps, int element);
static uint64_t	*element_change(packed_section_t *ps, int element);
static uint64_t	*element_write(packed_section_t *ps, int element);
static cm2_array_written_t field_item(cm2_array_chip_field_t field);
static uint64_t	*field_load(packed_section_t *ps, cm2_array_chip_field_t field);
static uint16_t	field_mask(cm2_array_chip_field_t field);
static void	finish_errors(packed_section_t *ps);
static const uint64_t *flag_words(packed_section_t *ps, uint8_t flag);
static void	flip_every_word(uint64_t *restrict words,
		    uint64_t (*restrict masks)[4], uint32_t first_word,
		    uint32_t end_word);
static void	flip_section(const packed_section_t *ps, uint64_t *words);
static uint64_t	*plane_load(packed_section_t *ps, cm2_array_plane_t plane);
static uint32_t	popcount64(uint64_t word);
static void	prepare_node_rows_write(packed_section_t *ps,
		    const uint64_t *data, const uint8_t *check);
static void	prepare_row_write(packed_section_t *ps,
		    const uint64_t *data, const uint8_t *check);
static void	prepare_write(packed_section_t *ps, const uint64_t *data,
		    const uint8_t *check);
static void	raise_forced_parity_error(packed_section_t *ps);
static void	receive_loada(packed_section_t *ps,
		    const packed_lanes_t *lanes);
static void	receive_loadb(packed_section_t *ps,
		    const packed_lanes_t *lanes);
static void	receive_loadi(packed_section_t *ps,
		    const packed_lanes_t *lanes);
static void	receive_read(packed_section_t *ps,
		    const packed_lanes_t *lanes);
static void	receive_rug(packed_section_t *ps, const packed_lanes_t *lanes,
		    uint64_t *driven);
static void	receive_section(packed_section_t *ps,
		    const packed_lanes_t *lanes, drive_write_t drive_write);
static void	receive_store(packed_section_t *ps,
		    drive_write_t drive_write);
static void	record_cycle_inferences(packed_section_t *ps);
static void	record_pending_errors(packed_section_t *ps);
static void	record_register_read(packed_section_t *ps, uint8_t reg);
static bool	references_error_register(const array_cycle_t *cycle);
static void	register_read(packed_section_t *ps, uint8_t reg,
		    uint64_t *loaded);
static bool	register_read_by_chip(uint8_t reg);
static bool	register_value(const packed_engine_t *engine, uint32_t chip,
		    uint8_t reg, bool selected, uint16_t *value);
static void	register_words(const packed_engine_t *engine, uint8_t reg,
		    uint32_t first_word, uint32_t end_word,
		    uint32_t selected_chip, uint64_t *out);
static void	register_write(packed_section_t *ps, uint32_t chip, uint8_t reg,
		    uint16_t value);
static void	reserve_row_write(packed_section_t *ps, bool data_nonzero,
		    bool deviation_zero, bool deviation_nonzero);
static bool	row_write_clean(const packed_section_t *ps,
		    const uint8_t *check);
static void	section_copy(const packed_section_t *ps, uint64_t *to,
		    const uint64_t *from);
static void	section_begin(packed_section_t *ps, packed_engine_t *engine,
		    array_step_t *step, array_range_t range);
static void	section_words(const packed_engine_t *engine, uint32_t section,
		    uint32_t *first_word, uint32_t *end_word);
static uint64_t	selection_word(uint32_t chip);
static void	set_chip_value(uint64_t *words, uint32_t chip, uint16_t value);
static void	signal_error(packed_section_t *ps, uint32_t chip,
		    uint8_t codes);
static bool	stage_deviations(packed_section_t *ps, const uint64_t *data,
		    const uint8_t *check);
static inline uint64_t store_drive(const store_inputs_t *in, size_t w,
		    bool flip);
static inline void store_drive_words(const store_inputs_t *in,
		    uint32_t first_word, uint32_t end_word, bool flip,
		    uint64_t *restrict out);
static void	store_inputs_begin(packed_section_t *ps, store_inputs_t *in);
static inline store_receive_t store_receive(const store_inputs_t *in,
		    size_t w, store_term_t term, uint64_t processors);
static store_sums_t store_run(const store_inputs_t *in,
		    const word_run_t *run, store_mode_t mode,
		    const store_outputs_t *next);
static inline store_term_t store_term(const store_inputs_t *in, size_t w);
static inline store_sums_t store_words(const store_inputs_t *in,
		    const word_run_t *run, store_mode_t mode,
		    uint64_t *restrict flag_next,
		    uint64_t *restrict global_latch_next,
		    uint64_t *restrict cube_select_next,
		    uint64_t *restrict drive);
static uint16_t	wired_register_read(packed_section_t *ps, uint32_t chip,
		    uint8_t reg);
static uint64_t	word_processors(const packed_engine_t *engine, uint32_t w);
static word_run_t word_run_at(const packed_section_t *ps,
		    uint32_t first_word);
static bool	writes_error_register(const array_cycle_t *cycle);

/*
 * The size of every heap allocation of packed_create(): the element arrays
 * (current and next of each), the flipper masks and the step's scratch.
 * packed_create() allocates exactly these and packed_host_bytes() charges
 * them with the memory's, so the charge cannot drift from what is taken.
 */
typedef enum packed_heap {
	PACKED_HEAP_ELEMENTS,
	PACKED_HEAP_FLIP_MASKS,
	PACKED_HEAP_STAGED_DATA,
	PACKED_HEAP_STAGED_DEVIATION,
	PACKED_HEAP_LOADED,
	PACKED_HEAP_LANES,
	PACKED_HEAP_DRIVEN,
	PACKED_HEAP_LANE_DEVIATION,
	PACKED_HEAP_SYNDROME,
	PACKED_HEAP_VALUES,
	PACKED_HEAP_DISCARDED,
	PACKED_HEAP_COUNT
} packed_heap_t;

static void
packed_sizes(const cm2_array_params_t *params, size_t heap[PACKED_HEAP_COUNT])
{
	size_t chips = params->processors / 16;
	size_t used_words = ((size_t)params->processors + 63) / 64;
	size_t words = (used_words + 1) / 2 * 2;
	size_t word_bytes = words * sizeof(uint64_t);

	heap[PACKED_HEAP_ELEMENTS] = 2 * PACKED_ELEMENT_COUNT * word_bytes;
	heap[PACKED_HEAP_FLIP_MASKS] = 4 * word_bytes;
	heap[PACKED_HEAP_STAGED_DATA] = word_bytes;
	heap[PACKED_HEAP_STAGED_DEVIATION] = chips;
	heap[PACKED_HEAP_LOADED] = word_bytes;
	heap[PACKED_HEAP_LANES] = word_bytes;
	heap[PACKED_HEAP_DRIVEN] = word_bytes;
	heap[PACKED_HEAP_LANE_DEVIATION] = chips;
	heap[PACKED_HEAP_SYNDROME] = chips;
	heap[PACKED_HEAP_VALUES] = word_bytes;
	heap[PACKED_HEAP_DISCARDED] = word_bytes;
}

static uint64_t
packed_host_bytes(const cm2_array_params_t *params)
{
	size_t heap[PACKED_HEAP_COUNT];
	uint64_t bytes = sizeof(packed_engine_t);

	packed_sizes(params, heap);
	for (int i = 0; i < PACKED_HEAP_COUNT; i++)
		bytes += heap[i];
	return (bytes + packed_memory_bytes(params));
}

/* Releases whatever packed_create() took, even partly. */
static void
packed_destroy(void *opaque)
{
	packed_engine_t *engine = opaque;

	if (engine == NULL)
		return;
	packed_memory_destroy(engine);
	free(engine->elements);
	free(engine->flip_masks);
	free(engine->staged_data);
	free(engine->staged_deviation);
	free(engine->loaded);
	free(engine->lanes);
	free(engine->driven);
	free(engine->lane_deviation);
	free(engine->syndrome);
	free(engine->values);
	free(engine->discarded);
	free(engine);
}

/*
 * Allocate everything zeroed, so every element holds its power-up value 0
 * and memory reads as zero words with valid check bits; then build the
 * flipper's stage table, derive the flipper masks and set the serial
 * numbers.
 */
static cm2_status_t
packed_create(const cm2_array_params_t *params, void **enginep,
    cm2_error_t *error)
{
	size_t heap[PACKED_HEAP_COUNT];
	packed_engine_t *engine;
	cm2_status_t status;

	engine = calloc(1, sizeof(*engine));
	if (engine == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "out of memory for the packed engine"));
	engine->params = params;
	engine->chips = params->processors / 16;
	engine->rows = params->memory_bits;
	engine->used_words = (params->processors + 63) / 64;
	engine->words = (engine->used_words + 1) / 2 * 2;
	engine->last_mask = params->processors % 64 == 0 ? ~UINT64_C(0) :
	    (UINT64_C(1) << (params->processors % 64)) - 1;
	engine->flip_skip = cm2_fastpath_enabled(params->fastpaths,
	    CM2_FASTPATH_ARRAY_FLIP_SKIP);

	packed_sizes(params, heap);
	engine->elements = calloc(1, heap[PACKED_HEAP_ELEMENTS]);
	engine->flip_masks = calloc(1, heap[PACKED_HEAP_FLIP_MASKS]);
	engine->staged_data = calloc(1, heap[PACKED_HEAP_STAGED_DATA]);
	engine->staged_deviation = calloc(1,
	    heap[PACKED_HEAP_STAGED_DEVIATION]);
	engine->loaded = calloc(1, heap[PACKED_HEAP_LOADED]);
	engine->lanes = calloc(1, heap[PACKED_HEAP_LANES]);
	engine->driven = calloc(1, heap[PACKED_HEAP_DRIVEN]);
	engine->lane_deviation = calloc(1, heap[PACKED_HEAP_LANE_DEVIATION]);
	engine->syndrome = calloc(1, heap[PACKED_HEAP_SYNDROME]);
	engine->values = calloc(1, heap[PACKED_HEAP_VALUES]);
	engine->discarded = calloc(1, heap[PACKED_HEAP_DISCARDED]);
	if (engine->elements == NULL || engine->flip_masks == NULL ||
	    engine->staged_data == NULL ||
	    engine->staged_deviation == NULL || engine->loaded == NULL ||
	    engine->lanes == NULL || engine->driven == NULL ||
	    engine->lane_deviation == NULL || engine->syndrome == NULL ||
	    engine->values == NULL || engine->discarded == NULL) {
		packed_destroy(engine);
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "out of memory for %u chips", params->processors / 16));
	}
	status = packed_memory_create(engine, error);
	if (status != CM2_OK) {
		packed_destroy(engine);
		return (status);
	}

	for (int e = 0; e < PACKED_ELEMENT_COUNT; e++) {
		engine->current[e] = engine->elements +
		    (size_t)(2 * e) * engine->words;
		engine->next[e] = engine->elements +
		    (size_t)(2 * e + 1) * engine->words;
	}
	for (unsigned int stage = 0; stage < 4; stage++) {
		for (unsigned int byte = 0; byte < 256; byte++) {
			uint16_t mask = 0;

			for (unsigned int k = 0; k < 8; k++) {
				if ((byte >> k & 1) != 0)
					mask = (uint16_t)(mask | 1U <<
					    flip_exchangers[8 * stage + k].low);
			}
			engine->flip_stage_masks[stage][byte] = mask;
		}
	}
	derive_flip_masks(engine, 0, engine->used_words);
	for (uint32_t chip = 0; chip < engine->chips; chip++)
		set_chip_value(engine->current[PACKED_FIELD(
		    CM2_ARRAY_CHIP_SERIAL_NUMBER)], chip,
		    array_chip_serial_number(params->chip_kinds[chip]));
	*enginep = engine;
	return (CM2_OK);
}

/* A step starts with nothing written, covered, checked or pending. */
static void
packed_begin_step(void *opaque)
{
	packed_engine_t *engine = opaque;

	bzero(engine->dirty, sizeof(engine->dirty));
	bzero(engine->covered, sizeof(engine->covered));
	bzero(engine->syndrome_nonzero, sizeof(engine->syndrome_nonzero));
	bzero(engine->staged, sizeof(engine->staged));
}

/*
 * The chips' drives of one bus for the chips of range, into their slot,
 * as the reference engine defines them: the data lanes and their check
 * bits in STORE and the RUG reads, P of the resolved data lanes on the
 * check lanes in ROUTE, the selected chip's checked word on the
 * instruction bus in READ, in STORE the global pin of each chip that
 * Global-Enable lets drive it; in ROUTE the router's output on the half
 * odd does not name and the router's message-present term on the global
 * pins; and the cube pins of the sending chips.
 */
static void
packed_drive(void *opaque, array_step_t *step, array_bus_t bus,
    array_range_t range)
{
	array_part_drive_t *slot = array_step_chips_drive(step);
	const uint64_t *parity_p, *enable;
	packed_section_t ps;
	uint64_t *driven;
	uint32_t lanes;
	ecc_read_t read;

	section_begin(&ps, opaque, step, range);
	driven = ps.engine->driven;
	parity_p = ps.engine->current[PACKED_FIELD(CM2_ARRAY_CHIP_PARITY_P)];
	enable = ps.engine->current[PACKED_FIELD(
	    CM2_ARRAY_CHIP_GLOBAL_ENABLE)];

	switch (bus) {
	case ARRAY_BUS_LO:
	case ARRAY_BUS_HI:
	case ARRAY_BUS_CHECK:
		if (chips_drive_word(ps.cycle))
			drive_word(&ps, bus, slot);
		else if (bus == ARRAY_BUS_CHECK &&
		    ps.cycle->op == ARRAY_OP_ROUTE)
			drive_route_check(&ps, slot);
		else if (ps.cycle->op == ARRAY_OP_ROUTE &&
		    bus == array_route_output_half(ps.cycle))
			drive_route_output(&ps, bus, slot);
		break;
	case ARRAY_BUS_INSTR:
		if (ps.cycle->op != ARRAY_OP_READ ||
		    ps.selected == CM2_ARRAY_NO_CHIP)
			break;
		lanes = array_step_lanes(step, ps.selected);
		read = ecc_check_read((uint16_t)lanes, (uint8_t)(lanes >> 16),
		    chip_value(parity_p, ps.selected) != 0);
		slot->value[ps.selected] = read.data;
		slot->driven[ps.selected] = 0xffff;
		break;
	case ARRAY_BUS_GLOBAL:
		if (ps.cycle->op == ARRAY_OP_ROUTE) {
			drive_route_global(&ps, slot, enable, driven);
		} else if (ps.cycle->op == ARRAY_OP_STORE) {
			compute_global_terms(&ps, driven);
			for (uint32_t chip = ps.first_chip; chip < ps.end_chip;
			    chip++) {
				if (chip_value(enable, chip) == 0)
					continue;
				slot->value[chip] = chip_value(driven, chip) !=
				    0;
				slot->driven[chip] = 1;
			}
		} else {
			break;
		}
		if (ps.cycle->lights != NULL)
			pass_light_inputs(&ps, range, driven,
			    LIGHT_TERMS_NONZERO);
		break;
	case ARRAY_BUS_CUBE:
		drive_cube(&ps, slot);
		break;
	}
}

/*
 * A ROUTE's global pins: each chip's term is the router's message-present
 * bit, which it drives where Global-Enable is set, recording the
 * inference router-message-present there and only there. In a strobing
 * cycle every chip's term also goes into terms, for the lights, whatever
 * Global-Enable says; otherwise terms is left alone.
 */
static void
drive_route_global(packed_section_t *ps, array_part_drive_t *slot,
    const uint64_t *enable, uint64_t *terms)
{
	const array_action_t *entry = ps->cycle->actions[ARRAY_TABLE_OPCODE];
	bool strobed = ps->cycle->lights != NULL;

	if (strobed) {
		for (uint32_t w = ps->first_word; w < ps->end_word; w++)
			terms[w] = 0;
	}
	for (uint32_t chip = ps->first_chip; chip < ps->end_chip; chip++) {
		bool enabled = chip_value(enable, chip) != 0;
		uint16_t term;

		if (!enabled && !strobed)
			continue;
		term = router_value(ps, entry, ARRAY_VALUE_MESSAGE_PRESENT,
		    chip, 0) & 1;
		if (enabled) {
			array_record(ps->step,
			    CM2_INFERENCE_ROUTER_MESSAGE_PRESENT,
			    CM2_ARRAY_NO_CHIP);
			slot->value[chip] = term;
			slot->driven[chip] = 1;
		}
		if (strobed)
			set_chip_value(terms, chip, term);
	}
}

/*
 * The light inputs of a strobing cycle's blocks, as the reference engine
 * passes them chip by chip: terms holds each chip's term, whatever
 * Global-Enable says, in the form form names, and the Global-latch and
 * Led-Enable lanes of the state before the step hold 0 or 1; the latter
 * two are observations outside the chips' declared reads. Each block's
 * 16 words give its 64 bits, four at a time. In a machine of fewer than
 * 64 chips the section's words end inside its one block, so the loop
 * stops at the section's last word rather than read past it; lanes
 * beyond the machine's last chip are masked off.
 */
static void
pass_light_inputs(packed_section_t *ps, array_range_t range,
    const uint64_t *terms, light_terms_t form)
{
	const uint64_t *global_latch =
	    ps->engine->current[PACKED_FIELD(CM2_ARRAY_CHIP_GLOBAL_LATCH)];
	const uint64_t *led_enable =
	    ps->engine->current[PACKED_FIELD(CM2_ARRAY_CHIP_LED_ENABLE)];
	/* A next latch is 0 where the term is set: lane bit 0 inverted. */
	const uint64_t inverted = form == LIGHT_TERMS_NEXT_LATCH ?
	    PACKED_LANE_ONES : 0;

	for (uint32_t b = range.first_block; b < range.end_block; b++) {
		uint32_t first_word = b * PACKED_BLOCK_WORDS;
		uint32_t end_word = first_word + PACKED_BLOCK_WORDS;
		uint64_t mask = array_block_chip_mask(ps->engine->chips, b);
		array_light_inputs_t *inputs;
		uint64_t term = 0, latch = 0, enabled = 0;

		inputs = array_step_chips_light_inputs(ps->step, b);
		if (inputs == NULL)
			return;
		if (end_word > ps->end_word)
			end_word = ps->end_word;
		for (uint32_t w = first_word; w < end_word; w++) {
			unsigned int shift = PACKED_WORD_CHIPS *
			    (w - first_word);

			term |= packed_lane_bits(packed_lanes_nonzero_bit(
			    terms[w]) ^ inverted) << shift;
			latch |= packed_lane_bits(global_latch[w]) << shift;
			enabled |= packed_lane_bits(led_enable[w]) << shift;
		}
		inputs->term = term & mask;
		inputs->global_latch = latch & mask;
		inputs->led_enable = enabled & mask;
	}
}

/*
 * The half of the data lanes a ROUTE's chips drive, with the router's
 * output for each chip (design-router.md 6.14).
 */
static void
drive_route_output(packed_section_t *ps, array_bus_t bus,
    array_part_drive_t *slot)
{
	const array_action_t *entry = ps->cycle->actions[ARRAY_TABLE_OPCODE];

	for (uint32_t chip = ps->first_chip; chip < ps->end_chip; chip++) {
		uint16_t output = router_value(ps, entry,
		    ARRAY_VALUE_ROUTER_OUTPUT, chip, 0) & 0xff;

		slot->value[chip] = bus == ARRAY_BUS_LO ? output :
		    (uint16_t)(output << 8);
		slot->driven[chip] = bus == ARRAY_BUS_LO ? 0x00ff : 0xff00;
	}
}

/*
 * The sending chips' cube pins, chip by chip, by each chip's WDS, with R
 * and cube-select as the cycle leaves them (array_cube_send_latches()).
 */
static void
drive_cube(packed_section_t *ps, array_part_drive_t *slot)
{
	packed_engine_t *engine = ps->engine;
	const uint64_t *r = engine->current[PACKED_PLANE(CM2_ARRAY_PLANE_R)];
	const uint64_t *parity_p =
	    engine->current[PACKED_FIELD(CM2_ARRAY_CHIP_PARITY_P)];
	const uint64_t *cube_select =
	    engine->current[PACKED_FIELD(CM2_ARRAY_CHIP_CUBE_SELECT)];
	const uint64_t *cube_sel_xor =
	    engine->current[PACKED_FIELD(CM2_ARRAY_CHIP_CUBE_SEL_XOR)];
	const uint64_t *wds = engine->current[PACKED_FIELD(CM2_ARRAY_CHIP_WDS)];
	uint64_t reads, writes;

	array_section_actions(ps->cycle, ps->section, &reads, &writes);
	for (uint32_t chip = ps->first_chip; chip < ps->end_chip; chip++) {
		array_cube_send_before_t before;
		array_cube_latches_t latches;
		uint16_t value, driven;

		if (!array_cube_chip_sends(ps->step, chip))
			continue;
		before = (array_cube_send_before_t){
			.r = chip_value(r, chip),
			.cube_select = (uint8_t)chip_value(cube_select, chip),
			.cube_sel_xor = (uint8_t)chip_value(cube_sel_xor, chip),
			.parity_mode = ps->cycle->pmode ||
			    chip_value(parity_p, chip) != 0,
		};
		latches = array_cube_send_latches(ps->step, chip, writes,
		    &before);
		array_cube_send(ps->step, chip, (uint8_t)chip_value(wds, chip),
		    &latches, writes, &value, &driven);
		slot->value[chip] = value;
		slot->driven[chip] = driven;
	}
}

/*
 * The latching chips load cube-in, chip by chip, by each chip's WDR, from
 * cube-select, the I/O latch and the edge latch as the cycle leaves them
 * (inference cube-transfer-post-load); the edge latch is section-wide
 * (array_cycle_edge()). The load covers cube-in when
 * every chip of the section loaded all of its processors.
 */
static void
latch_cube(packed_section_t *ps)
{
	packed_engine_t *engine = ps->engine;
	const uint64_t *cube_select = element_after(ps,
	    PACKED_FIELD(CM2_ARRAY_CHIP_CUBE_SELECT));
	const uint64_t *io_latch = element_after(ps,
	    PACKED_FIELD(CM2_ARRAY_CHIP_IO_LATCH));
	const uint64_t *io_from_pin = element_after(ps,
	    PACKED_FIELD(CM2_ARRAY_CHIP_IO_FROM_PIN));
	const uint64_t *wdr = engine->current[PACKED_FIELD(CM2_ARRAY_CHIP_WDR)];
	uint64_t *cube_in = NULL;
	uint64_t reads, writes;
	bool edge, covered = true;

	array_section_actions(ps->cycle, ps->section, &reads, &writes);
	edge = array_cycle_edge(ps->cycle,
	    array_step_section_latch(ps->step, CM2_ARRAY_SECTION_EDGE) != 0);
	for (uint32_t chip = ps->first_chip; chip < ps->end_chip; chip++) {
		array_cube_latches_t latches = {
			.cube_select = (uint8_t)chip_value(cube_select, chip),
			.io_latch = chip_value(io_latch, chip) != 0,
			.io_from_pin = chip_value(io_from_pin, chip) != 0,
			.edge = edge,
		};
		uint16_t value, extent = 0;

		if (array_cube_chip_latches(ps->step, chip))
			extent = array_cube_latch(ps->step, chip,
			    (uint8_t)chip_value(wdr, chip), &latches, writes,
			    &value);
		if (extent != 0xffff)
			covered = false;
		if (extent == 0)
			continue;
		if (cube_in == NULL)
			cube_in = element_change(ps,
			    PACKED_PLANE(CM2_ARRAY_PLANE_CUBE_IN));
		set_chip_value(cube_in, chip, (uint16_t)((chip_value(cube_in,
		    chip) & ~extent) | (value & extent)));
	}
	if (covered)
		cover(ps, CM2_ARRAY_WRITTEN_CUBE_IN);
}

/*
 * A block command's I/O table entry loads the section's I/O lines into
 * the next line array, which no step function of the opcodes writes: a
 * READ-BLOCK's chip by chip from the I/O system's value for each, a
 * WRITE-BLOCK's released, a word at a time. A LOADA in the same cycle
 * has read the current array.
 */
static void
load_io_lines(packed_section_t *ps)
{
	const array_action_t *entry = ps->cycle->actions[ARRAY_TABLE_IO];
	uint64_t *next;

	if (entry == NULL)
		return;
	switch (entry->io_load) {
	case ARRAY_IO_LOAD_NONE:
		break;
	case ARRAY_IO_LOAD_VALUE:
		next = release_io_lines(ps);
		for (uint32_t chip = ps->first_chip; chip < ps->end_chip;
		    chip++)
			set_chip_value(next, chip,
			    (uint16_t)array_step_io_line(ps->step, chip));
		break;
	case ARRAY_IO_LOAD_RELEASE:
		(void)release_io_lines(ps);
		break;
	}
}

/*
 * Every word of the section's next line array released, which writes the
 * whole range as element_write() requires; the array, for the chips'
 * values. A word of released lanes is 0 since released is 0.
 */
_Static_assert(ARRAY_IO_LINE_RELEASED == 0, "a released line is 0");

static uint64_t *
release_io_lines(packed_section_t *ps)
{
	uint64_t *next = element_write(ps,
	    PACKED_FIELD(CM2_ARRAY_CHIP_IO_LINE));

	for (uint32_t w = ps->first_word; w < ps->end_word; w++)
		next[w] = 0;
	return (next);
}

/*
 * ROUTE's memory check (inference route-memory-check), chip by chip: the
 * stored check bit 0 of the buffer word, from memory before the step,
 * against the even parity of the resolved data lanes.
 */
static void
route_memory_check(packed_section_t *ps, const packed_lanes_t *lanes)
{
	packed_engine_t *engine = ps->engine;
	const array_action_t *check = ps->cycle->actions[ARRAY_TABLE_OPCODE];

	bzero(engine->syndrome + ps->first_chip, ps->end_chip - ps->first_chip);
	for (uint32_t chip = ps->first_chip; chip < ps->end_chip; chip++) {
		uint16_t stored_data;
		uint8_t stored_check;
		ecc_read_t read;

		packed_stored_word(engine, chip,
		    array_cycle_memory_row(ps->step, ps->cycle, chip),
		    &stored_data, &stored_check);
		read = ecc_check_read(chip_value(lanes->data, chip),
		    stored_check, true);
		engine->syndrome[chip] = read.syndrome;
		if (read.syndrome != 0)
			engine->syndrome_nonzero[ps->section] = true;
		for (int code = 0; code < ARRAY_ERROR_CODE_COUNT; code++) {
			if ((read.errors & ARRAY_ERROR_BIT(code)) != 0)
				(void)array_raise_error(ps->step, check,
				    (array_error_code_t)code, chip);
		}
	}
}

/* A value of the router, read through action (array_step_part_value()). */
static uint16_t
router_value(packed_section_t *ps, const array_action_t *action,
    array_part_value_t what, uint32_t chip, uint32_t arg)
{
	return (array_step_part_value(ps->step, action, CM2_ARRAY_PART_ROUTER,
	    what, chip, arg));
}

/*
 * The word the chips drive in STORE and the RUG reads, on one memory
 * bus: its low or high half on LO or HI, and on CHECK the check bits of
 * the whole word in each chip's mode.
 */
static void
drive_word(packed_section_t *ps, array_bus_t bus, array_part_drive_t *slot)
{
	packed_engine_t *engine = ps->engine;
	const uint64_t *parity_p =
	    engine->current[PACKED_FIELD(CM2_ARRAY_CHIP_PARITY_P)];
	uint64_t *driven = engine->driven;

	if (ps->cycle->op == ARRAY_OP_STORE)
		compute_store_lanes(ps, driven);
	else
		compute_rug_read_lanes(ps, driven);
	for (uint32_t chip = ps->first_chip; chip < ps->end_chip; chip++) {
		uint16_t word = chip_value(driven, chip);
		bool parity_mode = ps->cycle->pmode ||
		    chip_value(parity_p, chip) != 0;

		if (bus == ARRAY_BUS_CHECK) {
			slot->value[chip] = parity_mode ?
			    ecc_parity_check_bits(word) :
			    packed_ecc(engine, word);
			slot->driven[chip] = ECC_CHECK_MASK;
		} else {
			slot->value[chip] = word;
			slot->driven[chip] = bus == ARRAY_BUS_LO ?
			    0x00ff : 0xff00;
		}
	}
}

/*
 * The check lanes in ROUTE: each chip drives the parity bits of the data
 * lanes as they resolved, the memory having driven them.
 */
static void
drive_route_check(packed_section_t *ps, array_part_drive_t *slot)
{
	for (uint32_t chip = ps->first_chip; chip < ps->end_chip; chip++) {
		uint16_t word = array_step_data_lanes(ps->step, chip);

		slot->value[chip] = ecc_parity_check_bits(word);
		slot->driven[chip] = ECC_CHECK_MASK;
	}
}

/*
 * The chips' receive for range, bus by bus: gather the resolved lanes
 * into words and deviations, receive the section from them, and compute
 * the memory write the commit stores from the resolved lanes.
 */
static void
packed_receive(void *opaque, array_step_t *step, array_range_t range)
{
	packed_lanes_t resolved;
	packed_section_t ps;
	packed_engine_t *engine;
	bool any_deviation = false;

	section_begin(&ps, opaque, step, range);
	engine = ps.engine;
	if ((step->resolved & ARRAY_BUS_MEMORY) != ARRAY_BUS_MEMORY) {
		array_fail(step, "the chips received before the memory lanes "
		    "resolved");
		return;
	}
	for (uint32_t w = ps.first_word; w < ps.end_word; w++)
		engine->lanes[w] = 0;
	for (uint32_t chip = ps.first_chip; chip < ps.end_chip; chip++) {
		uint16_t data = step->data[chip];

		set_chip_value(engine->lanes, chip, data);
		engine->lane_deviation[chip] = (uint8_t)((step->check[chip] ^
		    packed_ecc(engine, data)) & ECC_CHECK_MASK);
		any_deviation |= engine->lane_deviation[chip] != 0;
	}
	resolved.data = engine->lanes;
	resolved.deviation = any_deviation ? engine->lane_deviation : NULL;

	receive_section(&ps, &resolved, DRIVE_WRITE_NONE);
	if (ps.cycle->write.lo || ps.cycle->write.hi)
		prepare_write(&ps, engine->lanes, step->check);
}

/*
 * The chips' whole step for range in a bundle the one-pass step takes.
 * Loads take the stored row, since nothing drives the lanes of a cycle
 * that loads; a cycle that drives its data lanes writes what it drives,
 * with the check bits it drives, in the halves it writes, as
 * alone_drive_write() decides. A strobing STORE then gives the lights
 * the inputs its global drive would give them bus by bus: each chip's
 * term from the next Global-latch its pass wrote apart from the current
 * one, and its Global-latch and Led-Enable as they were before the step.
 * In every other strobing cycle the chips drive no global pin, and the
 * inputs stay as the driver cleared them. The section's global lines and
 * instruction bus go back to the driver in *lines.
 */
static void
packed_step_alone(void *opaque, array_step_t *step, array_range_t range,
    array_alone_lines_t *lines)
{
	packed_lanes_t stored;
	packed_section_t ps;
	drive_write_t drive_write;

	section_begin(&ps, opaque, step, range);
	stored.data = packed_row(ps.engine, array_cycle_row(ps.cycle));
	stored.deviation = packed_row_deviation(ps.engine,
	    array_cycle_row(ps.cycle));
	drive_write = alone_drive_write(&ps);
	if (drive_write != DRIVE_WRITE_NONE && !chips_drive_word(ps.cycle)) {
		array_fail(step, "a write the chips do not drive in a bundle "
		    "they take alone");
		return;
	}

	receive_section(&ps, &stored, drive_write);
	if (drive_write == DRIVE_WRITE_SCRATCH)
		prepare_write(&ps, ps.engine->driven, NULL);
	if (ps.cycle->lights != NULL && ps.cycle->op == ARRAY_OP_STORE)
		pass_light_inputs(&ps, range, element_after(&ps,
		    PACKED_FIELD(CM2_ARRAY_CHIP_GLOBAL_LATCH)),
		    LIGHT_TERMS_NEXT_LATCH);
	lines->global_lines = ps.global_lines;
	lines->instr_driven = ps.instr_driven;
	lines->instr_word = ps.instr_word;
}

/*
 * How a step alone writes (drive_write_t): not at all when the cycle
 * writes no half; in STORE's one pass when the write is clean, of both
 * halves in ECC mode at the cycle's row (row_write_clean()), since such a
 * row takes every word from the drive and stores no deviation; otherwise
 * through prepare_write().
 */
static drive_write_t
alone_drive_write(const packed_section_t *ps)
{
	const array_cycle_t *cycle = ps->cycle;

	if (!cycle->write.lo && !cycle->write.hi)
		return (DRIVE_WRITE_NONE);
	if (cycle->op == ARRAY_OP_STORE && cycle->node_rows_parts == 0 &&
	    row_write_clean(ps, NULL))
		return (DRIVE_WRITE_STAGED);
	return (DRIVE_WRITE_SCRATCH);
}

/*
 * Every chip of the section computes its next state, in the phases the
 * reference engine gives each chip: it records the error the previous
 * bundle left pending, executes its cycle, loads its I/O line under a
 * block command, latches its cube pins when its cube group latches,
 * marks the memory word a full write loads, takes a forced parity error,
 * and settles this step's errors and its error pin. A phase's raises and
 * records do not depend
 * on the order of the chips, so each phase runs over all of them.
 *
 * lanes are the resolved memory lanes the loads receive. drive_write
 * says what the receive does with the words the chips drive: with
 * DRIVE_WRITE_SCRATCH it leaves them in the engine's driven words, and
 * with DRIVE_WRITE_STAGED, a STORE's only, the STORE stages and reserves
 * the row.
 */
static void
receive_section(packed_section_t *ps, const packed_lanes_t *lanes,
    drive_write_t drive_write)
{
	record_cycle_inferences(ps);
	record_pending_errors(ps);
	switch (ps->cycle->op) {
	case ARRAY_OP_NOP:
		break;
	case ARRAY_OP_LOADA:
		receive_loada(ps, lanes);
		break;
	case ARRAY_OP_LOADB:
		receive_loadb(ps, lanes);
		break;
	case ARRAY_OP_STORE:
		receive_store(ps, drive_write);
		break;
	case ARRAY_OP_READ:
		receive_read(ps, lanes);
		break;
	case ARRAY_OP_LOADI:
		receive_loadi(ps, lanes);
		break;
	case ARRAY_OP_ROUTE:
		route_memory_check(ps, lanes);
		break;
	case ARRAY_OP_RUG:
		receive_rug(ps, lanes, drive_write == DRIVE_WRITE_SCRATCH ?
		    ps->engine->driven : NULL);
		break;
	case ARRAY_OP_COUNT:
		cm2_fatal("opcode %d out of range", (int)ps->cycle->op);
	}
	load_io_lines(ps);
	if (ps->cycle->cube_latches != 0)
		latch_cube(ps);
	if (ps->cycle->write.lo && ps->cycle->write.hi)
		cover(ps, CM2_ARRAY_WRITTEN_MEMORY);
	raise_forced_parity_error(ps);
	finish_errors(ps);
}

/*
 * LOADA [BETA pp. 6-7, 16, 23]: F from flag FLAGR, A and C from memory,
 * the I/O latch from the chip's I/O line, and with BSEL, B from cube-in,
 * or on a chip whose WDS is 19 from the router's route bus. A line's
 * lane holds 0 (released), 1 (low) or 2 (high), so the latch is the
 * lane's bit 1 and io-from-pin is set where neither bit is, four chips
 * a word.
 */
static void
receive_loada(packed_section_t *ps, const packed_lanes_t *lanes)
{
	packed_engine_t *engine = ps->engine;
	const array_loada_t *loada = &ps->cycle->u.loada;
	const uint64_t *word, *flag, *wds, *restrict line;
	uint64_t *f, *a, *c, *b, *restrict io_latch, *restrict io_from_pin;

	word = check_loads(ps, lanes, ps->cycle->pmode, CM2_ARRAY_NO_CHIP);
	flag = flag_words(ps, loada->flagr);
	f = plane_load(ps, CM2_ARRAY_PLANE_F);
	a = plane_load(ps, CM2_ARRAY_PLANE_A);
	c = plane_load(ps, CM2_ARRAY_PLANE_C);
	section_copy(ps, f, flag);
	section_copy(ps, a, word);
	section_copy(ps, c, word);
	io_latch = field_load(ps, CM2_ARRAY_CHIP_IO_LATCH);
	io_from_pin = element_write(ps,
	    PACKED_FIELD(CM2_ARRAY_CHIP_IO_FROM_PIN));
	line = engine->current[PACKED_FIELD(CM2_ARRAY_CHIP_IO_LINE)];
	for (uint32_t w = ps->first_word; w < ps->end_word; w++) {
		io_latch[w] = (line[w] >> 1) & PACKED_LANE_ONES;
		io_from_pin[w] = ~(line[w] | line[w] >> 1) & PACKED_LANE_ONES;
	}
	if (!loada->bsel)
		return;

	b = plane_load(ps, CM2_ARRAY_PLANE_B);
	section_copy(ps, b,
	    engine->current[PACKED_PLANE(CM2_ARRAY_PLANE_CUBE_IN)]);
	wds = engine->current[PACKED_FIELD(CM2_ARRAY_CHIP_WDS)];
	for (uint32_t chip = ps->first_chip; chip < ps->end_chip; chip++) {
		if (chip_value(wds, chip) == CUBE_ROUTER_WIRES)
			set_chip_value(b, chip, router_value(ps,
			    ps->cycle->actions[ARRAY_TABLE_OPCODE],
			    ARRAY_VALUE_ROUTE_BUS, chip, 0));
	}
}

/* LOADB [BETA pp. 6, 8]: COND from flag COND XOR INV, B and R from memory. */
static void
receive_loadb(packed_section_t *ps, const packed_lanes_t *lanes)
{
	const array_loadb_t *loadb = &ps->cycle->u.loadb;
	const uint64_t invert = loadb->inv ? ~UINT64_C(0) : 0;
	const uint64_t *word, *restrict flag;
	uint64_t *b, *r, *restrict cond;

	word = check_loads(ps, lanes, ps->cycle->pmode, CM2_ARRAY_NO_CHIP);
	flag = flag_words(ps, loadb->cond);
	b = plane_load(ps, CM2_ARRAY_PLANE_B);
	r = plane_load(ps, CM2_ARRAY_PLANE_R);
	cond = plane_load(ps, CM2_ARRAY_PLANE_COND);
	section_copy(ps, b, word);
	section_copy(ps, r, word);
	for (uint32_t w = ps->first_word; w < ps->end_word; w++)
		cond[w] = flag[w] ^ invert;
}

/*
 * The run of the section's words that starts at first_word, the
 * section's first word or the end of the run before it. The run ends at
 * the first of the section's end, the end of the half of the section,
 * the machine's partial last word, and the first block whose
 * block_flips() differs from the run's first block's.
 *
 * A block is skipped when array-flip-skip is on and its flag says every
 * flipper of the block is at the identity; with the fast path off every
 * block is flipped. A delta swap with a zero mask returns its word, so
 * each skip is exact. The machine's last word, when its processors do
 * not fill it, is a run of its own, so that within any other run every
 * bit is a processor's and a per-word loop applies one mask throughout.
 *
 * A section starts at a block's first word: a one-section machine's at
 * word 0, and each section of a machine of two or more is whole blocks.
 * A half is 512 chips, eight whole blocks. Only a one-section machine's
 * last block can end before its 16 words, where the section's words end.
 */
static word_run_t
word_run_at(const packed_section_t *ps, uint32_t first_word)
{
	const packed_engine_t *engine = ps->engine;
	const cm2_array_t *array = ps->step->array;
	const uint32_t first_chip = first_word * PACKED_WORD_CHIPS;
	const uint32_t in_section = first_chip % array->chips_per_section;
	const uint32_t section_first_chip = first_chip - in_section;
	const uint32_t half_end_word = (section_first_chip +
	    (in_section / PACKED_HALF_CHIPS + 1) * PACKED_HALF_CHIPS) /
	    PACKED_WORD_CHIPS;
	const bool last_partial = engine->last_mask != ~UINT64_C(0);
	const uint32_t last_word = engine->used_words - 1;
	const uint32_t first_block = first_word / PACKED_BLOCK_WORDS;
	word_run_t run;

	run.first_word = first_word;
	run.half = array_chip_half(array, first_chip);
	run.flip = block_flips(engine, first_block);
	run.processors = ~UINT64_C(0);
	if (last_partial && first_word == last_word) {
		run.end_word = first_word + 1;
		run.processors = engine->last_mask;
		return (run);
	}

	run.end_word = ps->end_word;
	if (run.end_word > half_end_word)
		run.end_word = half_end_word;
	if (last_partial && run.end_word > last_word)
		run.end_word = last_word;
	for (uint32_t b = first_block + 1;
	    b * PACKED_BLOCK_WORDS < run.end_word; b++) {
		if (block_flips(engine, b) != run.flip) {
			run.end_word = b * PACKED_BLOCK_WORDS;
			break;
		}
	}
	return (run);
}

/* Whether the drives flip the words of a block (word_run_at()). */
static bool
block_flips(const packed_engine_t *engine, uint32_t block)
{
	return (!engine->flip_skip || !engine->flip_identity[block]);
}

/* The section's words through their chips' flippers, in place. */
static void
flip_section(const packed_section_t *ps, uint64_t *words)
{
	word_run_t run;

	for (uint32_t w = ps->first_word; w < ps->end_word; w = run.end_word) {
		run = word_run_at(ps, w);
		if (run.flip)
			flip_every_word(words, ps->engine->flip_masks,
			    run.first_word, run.end_word);
	}
}

/*
 * Words first_word to end_word through their masks, with no test per
 * word, so that the compiler can vectorize the loop. The masks are read
 * only, but their parameter is not const-qualified: C17 does not convert
 * a pointer to an array to a pointer to a const-qualified array.
 */
static void
flip_every_word(uint64_t *restrict words, uint64_t (*restrict masks)[4],
    uint32_t first_word, uint32_t end_word)
{
	for (uint32_t w = first_word; w < end_word; w++)
		words[w] = packed_flip(words[w], masks[w]);
}

/*
 * STORE [BETA pp. 8, 16, 18]: where COND is 1, flag FLAGW takes the carry
 * (a masked store, which covers the flag only when COND is 1 everywhere);
 * the global latch takes the NOR over the chip's processors of COND AND
 * carry; cube-select takes CUBE XOR cube-sel-xor; flag 6, REQUEST, takes
 * R whatever COND (inference request-write). A chip that Global-Enable
 * lets drive its global pin pulls its half's line when its term is not
 * zero.
 *
 * The receive runs as one pass over the section's words, a run at a time
 * (word_run_at()), each word through store_term() and store_receive().
 * In a step alone that writes (drive_write), the same pass drives each
 * word, store_drive(), into the engine's driven words, or for a clean
 * write into the staged row, which it then reserves.
 */
static void
receive_store(packed_section_t *ps, drive_write_t drive_write)
{
	packed_engine_t *engine = ps->engine;
	const uint8_t flagw = ps->cycle->u.store.flagw;
	const bool writes_flag = flagw <= 3;
	store_outputs_t next;
	uint64_t missing = 0, drive_bits = 0;
	store_inputs_t in;
	word_run_t run;

	store_inputs_begin(ps, &in);
	/*
	 * Flags 4 and 5 are not writable (inference reserved-flag-write),
	 * and the zero flag, 7, ignores writes [BETA p. 5]: for them the
	 * pass writes the discarded words.
	 */
	next.flag = engine->discarded;
	if (writes_flag)
		next.flag = element_write(ps,
		    PACKED_PLANE(CM2_ARRAY_PLANE_FLAG0 + flagw));
	else if (flagw == 6)
		store_request(ps);
	next.global_latch = field_load(ps, CM2_ARRAY_CHIP_GLOBAL_LATCH);
	next.cube_select = field_load(ps, CM2_ARRAY_CHIP_CUBE_SELECT);
	next.drive = NULL;
	if (drive_write == DRIVE_WRITE_SCRATCH)
		next.drive = engine->driven;
	else if (drive_write == DRIVE_WRITE_STAGED)
		next.drive = engine->staged_data;

	for (uint32_t w = ps->first_word; w < ps->end_word; w = run.end_word) {
		store_mode_t mode = STORE_RECEIVE;
		store_sums_t sums;

		run = word_run_at(ps, w);
		if (next.drive != NULL)
			mode = run.flip ? STORE_DRIVE_FLIPPED :
			    STORE_DRIVE_UNFLIPPED;
		sums = store_run(&in, &run, mode, &next);
		if (sums.pulls != 0)
			ps->global_lines |= (uint8_t)(1U << run.half);
		missing |= sums.missing;
		drive_bits |= sums.drive_bits;
	}

	/*
	 * A processor whose COND is 0 kept its flag, so the write covers the
	 * flag only when no processor of the section is missing.
	 */
	if (writes_flag && missing == 0)
		cover(ps, (cm2_array_written_t)(CM2_ARRAY_WRITTEN_FLAG0 +
		    flagw));
	if (drive_write == DRIVE_WRITE_STAGED)
		reserve_row_write(ps, drive_bits != 0, true, false);
}

/*
 * A run through store_words(), with the mode as a constant in each call,
 * so that each copy the compiler inlines tests nothing per word and stays
 * a loop it can vectorize.
 */
static store_sums_t
store_run(const store_inputs_t *in, const word_run_t *run, store_mode_t mode,
    const store_outputs_t *next)
{
	switch (mode) {
	case STORE_RECEIVE:
		return (store_words(in, run, STORE_RECEIVE, next->flag,
		    next->global_latch, next->cube_select, NULL));
	case STORE_DRIVE_FLIPPED:
		return (store_words(in, run, STORE_DRIVE_FLIPPED, next->flag,
		    next->global_latch, next->cube_select, next->drive));
	case STORE_DRIVE_UNFLIPPED:
		return (store_words(in, run, STORE_DRIVE_UNFLIPPED, next->flag,
		    next->global_latch, next->cube_select, next->drive));
	}
	cm2_fatal("store mode %d out of range", (int)mode);
}

/*
 * The one pass over a run's words: each word's term and receive, whose
 * next words it writes, and unless mode is STORE_RECEIVE, its drive, less
 * the bits beyond the processors, which stay zero in the rows. The
 * outputs are restrict: each is a next array or scratch that no input
 * aliases.
 */
static inline CM2_ALWAYS_INLINE store_sums_t
store_words(const store_inputs_t *in, const word_run_t *run,
    store_mode_t mode, uint64_t *restrict flag_next,
    uint64_t *restrict global_latch_next, uint64_t *restrict cube_select_next,
    uint64_t *restrict drive)
{
	const uint64_t processors = run->processors;
	store_sums_t sums = { 0, 0, 0 };

	for (size_t w = run->first_word; w < run->end_word; w++) {
		store_term_t term = store_term(in, w);
		store_receive_t received = store_receive(in, w, term,
		    processors);

		flag_next[w] = received.flag;
		global_latch_next[w] = received.global_latch;
		cube_select_next[w] = received.cube_select;
		sums.pulls |= received.pulls;
		sums.missing |= received.missing;
		if (mode != STORE_RECEIVE) {
			uint64_t word = store_drive(in, w,
			    mode == STORE_DRIVE_FLIPPED) & processors;

			drive[w] = word;
			sums.drive_bits |= word;
		}
	}
	return (sums);
}

/*
 * A STORE's section-wide inputs, from the state before the step. A flag
 * FLAGW that is no plane reads as zero words.
 */
static void
store_inputs_begin(packed_section_t *ps, store_inputs_t *in)
{
	packed_engine_t *engine = ps->engine;
	const array_store_t *store = &ps->cycle->u.store;

	in->carry_table = packed_table_expand((uint8_t)
	    array_step_section_latch(ps->step, CM2_ARRAY_SECTION_ALU_CARRY));
	in->sum_table = packed_table_expand((uint8_t)array_step_section_latch(
	    ps->step, CM2_ARRAY_SECTION_ALU_SUM));
	in->a = engine->current[PACKED_PLANE(CM2_ARRAY_PLANE_A)];
	in->b = engine->current[PACKED_PLANE(CM2_ARRAY_PLANE_B)];
	in->c = engine->current[PACKED_PLANE(CM2_ARRAY_PLANE_C)];
	in->f = engine->current[PACKED_PLANE(CM2_ARRAY_PLANE_F)];
	in->cond = engine->current[PACKED_PLANE(CM2_ARRAY_PLANE_COND)];
	in->flag = zero_words;
	if (store->flagw <= 3)
		in->flag = engine->current[PACKED_PLANE(CM2_ARRAY_PLANE_FLAG0 +
		    store->flagw)];
	in->enable = engine->current[PACKED_FIELD(
	    CM2_ARRAY_CHIP_GLOBAL_ENABLE)];
	in->cube_sel_xor = engine->current[PACKED_FIELD(
	    CM2_ARRAY_CHIP_CUBE_SEL_XOR)];
	in->cube = packed_replicate(store->cube);
	in->flip_masks = engine->flip_masks;
}

/*
 * Word w's carry, by the section's carry table, and its global term,
 * COND AND carry: the one definition of the term, which the receive and
 * the global pins' drive (compute_global_terms()) both take.
 */
static inline CM2_ALWAYS_INLINE store_term_t
store_term(const store_inputs_t *in, size_t w)
{
	store_term_t term;

	term.carry = packed_table_apply(&in->carry_table, in->a[w], in->b[w],
	    in->f[w]);
	term.term = in->cond[w] & term.carry;
	return (term);
}

/*
 * The word a STORE drives on the data lanes: each processor's sum through
 * its chip's flipper where COND is 1, its C latch where COND is 0 [BETA
 * pp. 8, 19]. flip is false only in a run whose flippers are all at the
 * identity under array-flip-skip (word_run_at()).
 */
static inline CM2_ALWAYS_INLINE uint64_t
store_drive(const store_inputs_t *in, size_t w, bool flip)
{
	uint64_t sum = packed_table_apply(&in->sum_table, in->a[w], in->b[w],
	    in->f[w]);

	if (flip)
		sum = packed_flip(sum, in->flip_masks[w]);
	return (packed_select(in->cond[w], sum, in->c[w]));
}

/*
 * Word w's receive, given its term: the next words of flag FLAGW, which
 * reads as zero words when it is no plane, of the global latch, which
 * takes the NOR of the term over each chip's processors, and of cube
 * select, CUBE XOR cube-sel-xor per lane (array_store_cube_select(), four
 * chips at a time). With them, in lane ones, the chips whose latch took 0
 * and whose Global-Enable lets them pull their half's line, and, of the
 * bits processors marks as the word's processors, those whose COND is 0.
 */
static inline CM2_ALWAYS_INLINE store_receive_t
store_receive(const store_inputs_t *in, size_t w, store_term_t term,
    uint64_t processors)
{
	const uint64_t cond = in->cond[w];
	store_receive_t received;

	received.flag = packed_select(cond, term.carry, in->flag[w]);
	received.global_latch = packed_lanes_nonzero_bit(term.term) ^
	    PACKED_LANE_ONES;
	received.cube_select = (in->cube ^ in->cube_sel_xor[w]) &
	    packed_replicate(0xf);
	received.pulls = ~received.global_latch & in->enable[w] &
	    PACKED_LANE_ONES;
	received.missing = ~cond & processors;
	return (received);
}

/*
 * A STORE's write of flag 6, the REQUEST plane: it strobes R into the
 * plane in every processor, whatever COND (inference request-write).
 */
static void
store_request(packed_section_t *ps)
{
	section_copy(ps, plane_load(ps, CM2_ARRAY_PLANE_FLAG6),
	    ps->engine->current[PACKED_PLANE(CM2_ARRAY_PLANE_R)]);
	array_record(ps->step, CM2_INFERENCE_REQUEST_WRITE, CM2_ARRAY_NO_CHIP);
}

/*
 * READ [BETA pp. 8, 21, 29]: every chip latches whether it is selected;
 * the selected chip checks the row in Parity-p's mode, raising its errors,
 * and drives the checked word onto the instruction bus.
 */
static void
receive_read(packed_section_t *ps, const packed_lanes_t *lanes)
{
	const uint64_t *word;
	uint64_t *cs;

	cs = field_load(ps, CM2_ARRAY_CHIP_CS_LATCH);
	for (uint32_t w = ps->first_word; w < ps->end_word; w++)
		cs[w] = 0;
	if (ps->selected == CM2_ARRAY_NO_CHIP)
		return;
	set_chip_value(cs, ps->selected, 1);
	word = check_loads(ps, lanes, false, ps->selected);
	ps->instr_driven = true;
	ps->instr_word = chip_value(word, ps->selected);
}

/*
 * LOADI [BETA pp. 6, 8-9, 11-12]: A from INSTR, processor p from bit p;
 * C from the row, checked in Parity-p's mode; COND with ones on the
 * selected chip and zeros elsewhere; the CS latch.
 */
static void
receive_loadi(packed_section_t *ps, const packed_lanes_t *lanes)
{
	const uint64_t data = packed_replicate(ps->cycle->u.loadi_data);
	const uint64_t *word;
	uint64_t *a, *c, *cond, *cs;

	word = check_loads(ps, lanes, false, CM2_ARRAY_NO_CHIP);
	a = plane_load(ps, CM2_ARRAY_PLANE_A);
	c = plane_load(ps, CM2_ARRAY_PLANE_C);
	cond = plane_load(ps, CM2_ARRAY_PLANE_COND);
	cs = field_load(ps, CM2_ARRAY_CHIP_CS_LATCH);

	for (uint32_t w = ps->first_word; w < ps->end_word; w++) {
		a[w] = data;
		c[w] = word[w];
		cond[w] = 0;
		cs[w] = 0;
	}
	if (ps->selected != CM2_ARRAY_NO_CHIP) {
		set_chip_value(cond, ps->selected, 0xffff);
		set_chip_value(cs, ps->selected, 1);
	}
}

/*
 * The RUG operations [BETA pp. 6, 9-12], chip by chip: every one latches
 * CS. A write moves A or C into the register and loads the other latch
 * from memory; a read loads A or C from the register and COND with 0
 * (RUG-R-A) or 1 (RUG-R-C), and drives the other latch through the
 * flipper. RUG-NEWS loads R and cube-in from memory, RUG-CUBE cube-in;
 * operation 6 does nothing more. Each reads the state before the cycle.
 */
static void
receive_rug(packed_section_t *ps, const packed_lanes_t *lanes,
    uint64_t *driven)
{
	packed_engine_t *engine = ps->engine;
	const array_rug_t *rug = &ps->cycle->u.rug;
	const uint64_t *word, *source;
	uint64_t *cs, *loaded, *cond, *r;
	uint64_t cond_value;

	cs = field_load(ps, CM2_ARRAY_CHIP_CS_LATCH);
	for (uint32_t w = ps->first_word; w < ps->end_word; w++)
		cs[w] = 0;
	if (ps->selected != CM2_ARRAY_NO_CHIP)
		set_chip_value(cs, ps->selected, 1);

	switch (rug->op) {
	case ARRAY_RUG_W_C:
	case ARRAY_RUG_W_A:
		source = engine->current[PACKED_PLANE(rug->op ==
		    ARRAY_RUG_W_C ? CM2_ARRAY_PLANE_C : CM2_ARRAY_PLANE_A)];
		for (uint32_t chip = ps->first_chip; chip < ps->end_chip;
		    chip++)
			register_write(ps, chip, rug->reg,
			    chip_value(source, chip));
		word = check_loads(ps, lanes, ps->cycle->pmode,
		    CM2_ARRAY_NO_CHIP);
		loaded = plane_load(ps, rug->op == ARRAY_RUG_W_C ?
		    CM2_ARRAY_PLANE_A : CM2_ARRAY_PLANE_C);
		for (uint32_t w = ps->first_word; w < ps->end_word; w++)
			loaded[w] = word[w];
		break;
	case ARRAY_RUG_R_C:
	case ARRAY_RUG_R_A:
		if (driven != NULL)
			compute_rug_read_lanes(ps, driven);
		loaded = plane_load(ps, rug->op == ARRAY_RUG_R_C ?
		    CM2_ARRAY_PLANE_C : CM2_ARRAY_PLANE_A);
		cond = plane_load(ps, CM2_ARRAY_PLANE_COND);
		cond_value = rug->op == ARRAY_RUG_R_C ? ~UINT64_C(0) : 0;
		for (uint32_t w = ps->first_word; w < ps->end_word; w++)
			cond[w] = cond_value;
		register_read(ps, rug->reg, loaded);
		break;
	case ARRAY_RUG_NEWS:
	case ARRAY_RUG_CUBE:
		word = check_loads(ps, lanes, ps->cycle->pmode,
		    CM2_ARRAY_NO_CHIP);
		loaded = plane_load(ps, CM2_ARRAY_PLANE_CUBE_IN);
		r = rug->op == ARRAY_RUG_NEWS ?
		    plane_load(ps, CM2_ARRAY_PLANE_R) : NULL;
		for (uint32_t w = ps->first_word; w < ps->end_word; w++) {
			loaded[w] = word[w];
			if (r != NULL)
				r[w] = word[w];
		}
		break;
	case ARRAY_RUG_RESERVED_6:
		break;
	case ARRAY_RUG_RESERVED_4:
	case ARRAY_RUG_OP_COUNT:
		cm2_fatal("RUG operation %d reached a chip", (int)rug->op);
	}
}

/*
 * The words a STORE drives on the data lanes of the section, by
 * store_drive(), a run at a time; flip is a constant in each call of
 * store_drive_words(), so neither inlined loop tests it per word.
 */
static void
compute_store_lanes(packed_section_t *ps, uint64_t *out)
{
	store_inputs_t in;
	word_run_t run;

	store_inputs_begin(ps, &in);
	for (uint32_t w = ps->first_word; w < ps->end_word; w = run.end_word) {
		run = word_run_at(ps, w);
		if (run.flip)
			store_drive_words(&in, run.first_word, run.end_word,
			    true, out);
		else
			store_drive_words(&in, run.first_word, run.end_word,
			    false, out);
	}
}

/* The drive's words first_word to end_word - 1, into out. */
static inline CM2_ALWAYS_INLINE void
store_drive_words(const store_inputs_t *in, uint32_t first_word,
    uint32_t end_word, bool flip, uint64_t *restrict out)
{
	for (size_t w = first_word; w < end_word; w++)
		out[w] = store_drive(in, w, flip);
}

/* RUG-R-C drives flip(A), RUG-R-A flip(C) [BETA pp. 9, 12]. */
static void
compute_rug_read_lanes(packed_section_t *ps, uint64_t *out)
{
	cm2_array_plane_t source = ps->cycle->u.rug.op == ARRAY_RUG_R_C ?
	    CM2_ARRAY_PLANE_A : CM2_ARRAY_PLANE_C;
	const uint64_t *words = ps->engine->current[PACKED_PLANE(source)];

	section_copy(ps, out, words);
	flip_section(ps, out);
}

/*
 * Each chip's global term in a STORE, as a lane mask: 0xFFFF where some
 * processor of the chip has COND and carry both 1.
 */
static void
compute_global_terms(packed_section_t *ps, uint64_t *restrict out)
{
	store_inputs_t in;

	store_inputs_begin(ps, &in);
	for (size_t w = ps->first_word; w < ps->end_word; w++)
		out[w] = packed_lanes_nonzero(store_term(&in, w).term);
}

/*
 * The memory check of the chips that load [BETA pp. 21-22]: each loading
 * chip receives its lanes checked in its mode, the cycle's parity mode or
 * its own Parity-p, and raises what the check finds through the cycle's
 * opcode entry. only_chip limits the loads to one chip (a READ's selected
 * chip); CM2_ARRAY_NO_CHIP lets every chip of the section load. Returns
 * the words the chips receive: the lanes' own when no chip can need a
 * correction, else a copy with the corrections.
 */
static const uint64_t *
check_loads(packed_section_t *ps, const packed_lanes_t *lanes,
    bool cycle_parity, uint32_t only_chip)
{
	packed_engine_t *engine = ps->engine;
	const uint64_t *parity_p =
	    engine->current[PACKED_FIELD(CM2_ARRAY_CHIP_PARITY_P)];
	uint32_t first = ps->first_chip, end = ps->end_chip;

	/* No chip in parity mode and no deviation: every word is clean. */
	if (!cycle_parity && engine->parity_chips == 0 &&
	    lanes->deviation == NULL)
		return (lanes->data);

	section_copy(ps, engine->loaded, lanes->data);
	bzero(engine->syndrome + ps->first_chip, ps->end_chip - ps->first_chip);
	if (only_chip != CM2_ARRAY_NO_CHIP) {
		first = only_chip;
		end = only_chip + 1;
	}
	for (uint32_t chip = first; chip < end; chip++) {
		bool parity_mode = cycle_parity ||
		    chip_value(parity_p, chip) != 0;
		uint8_t deviation = lanes->deviation != NULL ?
		    lanes->deviation[chip] : 0;

		if (parity_mode || deviation != 0)
			check_chip_load(ps, chip, parity_mode, deviation);
	}
	return (engine->loaded);
}

/* One chip's check: its syndrome, its errors, its corrected word. */
static void
check_chip_load(packed_section_t *ps, uint32_t chip, bool parity_mode,
    uint8_t deviation)
{
	packed_engine_t *engine = ps->engine;
	const array_action_t *check = ps->cycle->actions[ARRAY_TABLE_OPCODE];
	uint16_t data = chip_value(engine->loaded, chip);
	ecc_read_t read;

	read = ecc_check_read(data, (uint8_t)(deviation ^
	    packed_ecc(engine, data)), parity_mode);
	engine->syndrome[chip] = read.syndrome;
	if (read.syndrome != 0)
		engine->syndrome_nonzero[ps->section] = true;
	set_chip_value(engine->loaded, chip, read.data);
	for (int code = 0; code < ARRAY_ERROR_CODE_COUNT; code++) {
		if ((read.errors & ARRAY_ERROR_BIT(code)) != 0)
			(void)array_raise_error(ps->step, check,
			    (array_error_code_t)code, chip);
	}

	if ((read.errors & ARRAY_ERROR_BIT(ARRAY_ERROR_UNCORRECTABLE)) != 0)
		array_record(ps->step, CM2_INFERENCE_UNCORRECTABLE_SYNDROME,
		    chip);
	if (read.errors != 0 && ps->cycle->op == ARRAY_OP_LOADI)
		array_record(ps->step, CM2_INFERENCE_MEMORY_CHECK_IN_LOADI,
		    chip);
	if (read.corrected && ps->cycle->op == ARRAY_OP_READ)
		array_record(ps->step, CM2_INFERENCE_READ_DATA_CORRECTED,
		    chip);
}

/*
 * The section's memory write, from the data lanes (words) and the check
 * lanes: check[chip], or with check NULL the check bits the chips drove,
 * those of their own word in their mode. The written halves take the data
 * lanes and the others keep the stored data; the check bits take the
 * check lanes whole, kept as their deviation from the merged word. The
 * write is at the cycle's row, or in a cycle that takes a part's per-node
 * rows, at each node's own row.
 */
static void
prepare_write(packed_section_t *ps, const uint64_t *data,
    const uint8_t *check)
{
	if (ps->cycle->node_rows_parts != 0)
		prepare_node_rows_write(ps, data, check);
	else
		prepare_row_write(ps, data, check);
}

/*
 * The write at the cycle's row, word by word over the section, staged in
 * staged_data and, unless the write is clean, staged_deviation.
 */
static void
prepare_row_write(packed_section_t *ps, const uint64_t *data,
    const uint8_t *check)
{
	packed_engine_t *engine = ps->engine;
	const array_cycle_t *cycle = ps->cycle;
	const uint64_t *restrict stored = packed_row(engine,
	    array_cycle_row(cycle));
	const uint64_t *restrict written = data;
	const uint32_t last = ps->end_word - 1;
	uint64_t halves = (cycle->write.lo ? packed_replicate(0x00ff) : 0) |
	    (cycle->write.hi ? packed_replicate(0xff00) : 0);
	uint64_t *restrict staged_data = engine->staged_data;
	bool deviation_zero, deviation_nonzero;
	uint64_t data_bits = 0;

	/* The bits beyond the processors stay zero in the rows. */
	for (uint32_t w = ps->first_word; w < ps->end_word; w++)
		staged_data[w] = (stored[w] & ~halves) | (written[w] & halves);
	staged_data[last] &= word_processors(engine, last);
	for (uint32_t w = ps->first_word; w < ps->end_word; w++)
		data_bits |= staged_data[w];

	deviation_zero = row_write_clean(ps, check);
	deviation_nonzero = false;
	if (!deviation_zero)
		deviation_nonzero = stage_deviations(ps, data, check);
	reserve_row_write(ps, data_bits != 0, deviation_zero,
	    deviation_nonzero);
}

/*
 * Whether a write at the cycle's row stores deviation 0 without computing
 * it: a full write of the chips' own word (check NULL) in ECC mode on
 * every chip, whose check lanes carry E of its data.
 */
static bool
row_write_clean(const packed_section_t *ps, const uint8_t *check)
{
	const array_cycle_t *cycle = ps->cycle;

	return (check == NULL && cycle->write.lo && cycle->write.hi &&
	    !cycle->pmode && cycle->op != ARRAY_OP_ROUTE &&
	    ps->engine->parity_chips == 0);
}

/*
 * Reserve the units a staged write at the cycle's row needs, while the
 * step can still fail, and mark it for the commit to store: staged_data
 * holds its words, any of them nonzero when data_nonzero, and unless
 * deviation_zero, staged_deviation its deviations, any of them nonzero
 * when deviation_nonzero.
 */
static void
reserve_row_write(packed_section_t *ps, bool data_nonzero,
    bool deviation_zero, bool deviation_nonzero)
{
	packed_staged_write_t *staged = &ps->engine->staged[ps->section];
	uint32_t row = array_cycle_row(ps->cycle);
	cm2_error_t error;
	cm2_status_t status;

	status = packed_memory_reserve(ps->engine, row, data_nonzero,
	    deviation_nonzero, &error);
	if (status != CM2_OK) {
		array_fail_host(ps->step, status, "%s", error.message);
		return;
	}
	staged->active = true;
	staged->deviation_zero = deviation_zero;
	staged->node_rows = false;
	staged->row = row;
}

/*
 * The write at per-node rows: each chip's written halves merged into the
 * stored word at its own node's row, its deviation staged against the
 * merged word as prepare_row_write() stages a row's, and the units of
 * each chip's row reserved, while the step can still fail. Only the
 * section's chips are staged; the rest of staged_data, such as the
 * processors beyond the machine in its last word, may hold another
 * write's values, which is harmless because the commit stores this write
 * chip by chip, each chip of the section at its own row, and reads
 * nothing else (packed_commit()).
 */
static void
prepare_node_rows_write(packed_section_t *ps, const uint64_t *data,
    const uint8_t *check)
{
	packed_engine_t *engine = ps->engine;
	const array_cycle_t *cycle = ps->cycle;
	uint16_t halves = (uint16_t)((cycle->write.lo ? 0x00ff : 0) |
	    (cycle->write.hi ? 0xff00 : 0));
	packed_staged_write_t *staged = &engine->staged[ps->section];
	cm2_error_t error;
	cm2_status_t status;

	for (uint32_t chip = ps->first_chip; chip < ps->end_chip; chip++) {
		uint32_t row = array_cycle_memory_row(ps->step, cycle, chip);
		uint16_t stored = chip_value(packed_row(engine, row), chip);

		set_chip_value(engine->staged_data, chip, (uint16_t)(
		    (stored & ~halves) | (chip_value(data, chip) & halves)));
	}
	(void)stage_deviations(ps, data, check);

	for (uint32_t chip = ps->first_chip; chip < ps->end_chip; chip++) {
		status = packed_memory_reserve(engine,
		    array_cycle_memory_row(ps->step, cycle, chip),
		    chip_value(engine->staged_data, chip) != 0,
		    engine->staged_deviation[chip] != 0, &error);
		if (status != CM2_OK) {
			array_fail_host(ps->step, status, "%s", error.message);
			return;
		}
	}
	staged->active = true;
	staged->deviation_zero = false;
	staged->node_rows = true;
}

/*
 * Stage each chip's deviation in engine->staged_deviation: the check
 * lanes it writes (check[chip], or with check NULL those of its own word
 * in its mode) XOR the check bits of its merged staged word. Returns
 * whether any deviation is not 0.
 */
static bool
stage_deviations(packed_section_t *ps, const uint64_t *data,
    const uint8_t *check)
{
	packed_engine_t *engine = ps->engine;
	const array_cycle_t *cycle = ps->cycle;
	const uint64_t *parity_p =
	    engine->current[PACKED_FIELD(CM2_ARRAY_CHIP_PARITY_P)];
	bool deviation_nonzero = false;

	for (uint32_t chip = ps->first_chip; chip < ps->end_chip; chip++) {
		uint16_t merged = chip_value(engine->staged_data, chip);
		uint16_t own = chip_value(data, chip);
		bool parity_mode = cycle->pmode ||
		    cycle->op == ARRAY_OP_ROUTE ||
		    chip_value(parity_p, chip) != 0;
		uint8_t lanes;

		if (check != NULL)
			lanes = check[chip];
		else
			lanes = parity_mode ? ecc_parity_check_bits(own) :
			    packed_ecc(engine, own);
		engine->staged_deviation[chip] = (uint8_t)((lanes ^
		    packed_ecc(engine, merged)) & ECC_CHECK_MASK);
		deviation_nonzero |= engine->staged_deviation[chip] != 0;
	}
	return (deviation_nonzero);
}

/*
 * The inferences the decoded cycle alone decides, recorded once per
 * section and naming no chip.
 */
static void
record_cycle_inferences(packed_section_t *ps)
{
	const array_cycle_t *cycle = ps->cycle;
	const array_selection_t *selection = &cycle->selection[ps->section];
	const uint64_t memory = ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_MEMORY);
	uint64_t reads, writes;

	array_section_actions(cycle, ps->section, &reads, &writes);
	if (cycle->mbz_set != 0)
		array_record(ps->step, CM2_INFERENCE_INSTR_UNUSED_BITS_IGNORED,
		    CM2_ARRAY_NO_CHIP);
	if (cycle->row_aliased && ((reads | writes) & memory) != 0)
		array_record(ps->step, CM2_INFERENCE_MEMORY_ADDRESS_ALIAS,
		    CM2_ARRAY_NO_CHIP);
	if (cycle->op == ARRAY_OP_LOADI && cycle->u.loadi_data != 0 &&
	    cycle->u.loadi_data != 0xffff)
		array_record(ps->step, CM2_INFERENCE_LOADI_BIT_ORDER,
		    CM2_ARRAY_NO_CHIP);
	if (cycle->write.lo != cycle->write.hi)
		array_record(ps->step, CM2_INFERENCE_PARTIAL_WRITE,
		    CM2_ARRAY_NO_CHIP);
	if (cycle->op == ARRAY_OP_ROUTE &&
	    (cycle->write.lo || cycle->write.hi))
		array_record(ps->step, CM2_INFERENCE_ROUTE_CHECK_LANES,
		    CM2_ARRAY_NO_CHIP);
	if (cycle->op == ARRAY_OP_ROUTE)
		array_record(ps->step, CM2_INFERENCE_ROUTE_MEMORY_CHECK,
		    CM2_ARRAY_NO_CHIP);
	array_cube_record_cycle(ps->step);
	if (cycle->op == ARRAY_OP_RUG &&
	    cycle->u.rug.op == ARRAY_RUG_RESERVED_6)
		array_record(ps->step, CM2_INFERENCE_RUG_RESERVED_NO_OP,
		    CM2_ARRAY_NO_CHIP);
	if (array_store_writes_reserved_flag(cycle))
		array_record(ps->step, CM2_INFERENCE_RESERVED_FLAG_WRITE,
		    CM2_ARRAY_NO_CHIP);
	if (cycle->actions[ARRAY_TABLE_FORCE]->errors != 0 && writes != 0)
		array_record(ps->step, CM2_INFERENCE_PARITY_ERROR_EXECUTES,
		    CM2_ARRAY_NO_CHIP);

	/*
	 * A READ and a RUG read of the status register take the section's
	 * selection when they execute.
	 */
	if (cycle->op == ARRAY_OP_READ || (cycle->op == ARRAY_OP_RUG &&
	    (cycle->u.rug.op == ARRAY_RUG_R_A ||
	    cycle->u.rug.op == ARRAY_RUG_R_C) &&
	    cycle->u.rug.reg == RUG_REG_STATUS)) {
		array_record_selection(ps->step, selection->kind,
		    array_step_selection_same_word(ps->step),
		    selection->kind == ARRAY_SELECT_CHIP ? selection->index :
		    CM2_ARRAY_NO_CHIP);
	}
}

/*
 * Each chip records the errors the previous bundle raised on it: the code
 * and syndrome fields of its error register take them, unless the
 * previous bundle or this one reads or writes register 19 [BETA pp. 14,
 * 21]. The recording is no action's load and covers nothing. A section
 * whose chips hold no pending code has nothing to record.
 */
static void
record_pending_errors(packed_section_t *ps)
{
	packed_engine_t *engine = ps->engine;
	const array_cycle_t *cycle = ps->cycle;
	const uint64_t *codes_before, *suppress_before, *syndrome_before;
	uint64_t *error_code, *syndrome;

	if (!engine->codes_pending[ps->section])
		return;
	codes_before = engine->current[PACKED_FIELD(
	    CM2_ARRAY_CHIP_PENDING_CODES)];
	suppress_before = engine->current[PACKED_FIELD(
	    CM2_ARRAY_CHIP_PENDING_SUPPRESS)];
	syndrome_before = engine->current[PACKED_FIELD(
	    CM2_ARRAY_CHIP_PENDING_SYNDROME)];

	for (uint32_t chip = ps->first_chip; chip < ps->end_chip; chip++) {
		uint16_t codes = chip_value(codes_before, chip);
		uint32_t raised;

		if (codes == 0)
			continue;
		if (cycle->op == ARRAY_OP_NOP || (cycle->op == ARRAY_OP_READ &&
		    chip != ps->selected))
			array_record(ps->step,
			    CM2_INFERENCE_PENDING_ERROR_ANY_OPCODE, chip);
		if (writes_error_register(cycle))
			array_record(ps->step,
			    CM2_INFERENCE_ERROR_PIN_ENABLES, chip);
		if (chip_value(suppress_before, chip) != 0 ||
		    references_error_register(cycle))
			continue;

		error_code = element_change(ps,
		    PACKED_FIELD(CM2_ARRAY_CHIP_ERROR_CODE));
		syndrome = element_change(ps,
		    PACKED_FIELD(CM2_ARRAY_CHIP_SYNDROME));
		set_chip_value(error_code, chip, codes);
		set_chip_value(syndrome, chip,
		    chip_value(syndrome_before, chip));
		raised = popcount64(codes);
		if ((codes & ARRAY_ERROR_MEMORY_CHECKS) == 0 || raised > 1)
			array_record(ps->step,
			    CM2_INFERENCE_ERROR_REGISTER_CONTENTS, chip);
	}
}

/* A forced parity error reaches every chip of the section. */
static void
raise_forced_parity_error(packed_section_t *ps)
{
	const array_action_t *force = ps->cycle->actions[ARRAY_TABLE_FORCE];

	if (force->errors == 0)
		return;
	for (uint32_t chip = ps->first_chip; chip < ps->end_chip; chip++)
		(void)array_raise_error(ps->step, force,
		    ARRAY_ERROR_INSTRUCTION_PARITY, chip);
}

/*
 * Settle the section's errors: each chip's pending fields take this
 * step's codes, its syndrome and whether the cycle references register
 * 19, and a chip that raised a code may drive its error pin. A section
 * with no code, no syndrome, no reference and no pending field set
 * leaves its pending fields at zero, as they are.
 */
static void
finish_errors(packed_section_t *ps)
{
	packed_engine_t *engine = ps->engine;
	const uint8_t *codes = ps->step->error_codes;
	const bool any_codes = ps->step->errors_raised[ps->section];
	const bool any_syndrome = engine->syndrome_nonzero[ps->section];
	bool suppress = references_error_register(ps->cycle);
	uint64_t *pending_codes, *pending_syndrome, *pending_suppress;

	if (!any_codes && !any_syndrome && !suppress &&
	    !engine->pending_nonzero[ps->section])
		return;

	pending_codes = element_write(ps,
	    PACKED_FIELD(CM2_ARRAY_CHIP_PENDING_CODES));
	pending_syndrome = element_write(ps,
	    PACKED_FIELD(CM2_ARRAY_CHIP_PENDING_SYNDROME));
	pending_suppress = element_write(ps,
	    PACKED_FIELD(CM2_ARRAY_CHIP_PENDING_SUPPRESS));
	for (uint32_t w = ps->first_word; w < ps->end_word; w++) {
		pending_codes[w] = 0;
		pending_syndrome[w] = 0;
		pending_suppress[w] = suppress ? PACKED_LANE_ONES : 0;
	}
	for (uint32_t chip = ps->first_chip; chip < ps->end_chip; chip++) {
		set_chip_value(pending_codes, chip, codes[chip]);
		if (any_syndrome)
			set_chip_value(pending_syndrome, chip,
			    engine->syndrome[chip]);
	}
	engine->next_codes_pending[ps->section] = any_codes;
	engine->next_pending_nonzero[ps->section] = any_codes ||
	    any_syndrome || suppress;

	if (!any_codes)
		return;
	for (uint32_t chip = ps->first_chip; chip < ps->end_chip; chip++) {
		if (codes[chip] != 0)
			signal_error(ps, chip, codes[chip]);
	}
}

/*
 * A chip's error pin is asserted when Error-Enable is set and a code other
 * than 3 was raised, or code 3 with Signal-All-Errors set [BETA pp. 14,
 * 21-22], with both enables as they stand after this step (inference
 * error-pin-enables).
 */
static void
signal_error(packed_section_t *ps, uint32_t chip, uint8_t codes)
{
	const uint8_t corrected = ARRAY_ERROR_BIT(ARRAY_ERROR_CORRECTED);

	if (writes_error_register(ps->cycle))
		array_record(ps->step, CM2_INFERENCE_ERROR_PIN_ENABLES, chip);
	if (chip_value(element_after(ps,
	    PACKED_FIELD(CM2_ARRAY_CHIP_ERROR_ENABLE)), chip) == 0)
		return;
	if ((codes & ~corrected) != 0 || chip_value(element_after(ps,
	    PACKED_FIELD(CM2_ARRAY_CHIP_SIGNAL_ALL_ERRORS)), chip) != 0)
		array_step_error_pin(ps->step, chip);
}

/*
 * A RUG read of a register into every chip of the section [BETA pp.
 * 14-18], with the inferences its fields rest on. A router register's
 * value is the router's, and cube-out's depends on each chip's WDS, so
 * those two are read chip by chip. Every other register holds the chips'
 * own state and is read four chips to a word; the commit clears the
 * lanes of a last word beyond the machine's chips (commit_element()).
 */
static void
register_read(packed_section_t *ps, uint8_t reg, uint64_t *loaded)
{
	if (register_read_by_chip(reg)) {
		for (uint32_t w = ps->first_word; w < ps->end_word; w++)
			loaded[w] = 0;
		for (uint32_t chip = ps->first_chip; chip < ps->end_chip;
		    chip++)
			set_chip_value(loaded, chip,
			    wired_register_read(ps, chip, reg));
		return;
	}

	record_register_read(ps, reg);
	register_words(ps->engine, reg, ps->first_word, ps->end_word,
	    ps->selected, loaded + ps->first_word);
}

/*
 * Whether a read of reg is the router's or depends on each chip's WDS
 * (a router register, or cube-out), so that the chips read it one by
 * one; every other register holds the chips' own state.
 */
static bool
register_read_by_chip(uint8_t reg)
{
	return (rug_registers[reg].owner == RUG_OWNER_ROUTER ||
	    reg == RUG_REG_CUBE_OUT);
}

/*
 * A chip's read of a router register, the router's value, or of
 * cube-out, the router's wire output on a chip whose WDS is 19
 * (inference cube-out-register) and a stop on any other.
 */
static uint16_t
wired_register_read(packed_section_t *ps, uint32_t chip, uint8_t reg)
{
	packed_engine_t *engine = ps->engine;
	const array_action_t *entry = ps->cycle->actions[ARRAY_TABLE_RUG_REG];

	if (rug_registers[reg].owner == RUG_OWNER_ROUTER)
		return (router_value(ps, entry, ARRAY_VALUE_RUG, chip, reg));
	if (chip_value(engine->current[PACKED_FIELD(CM2_ARRAY_CHIP_WDS)],
	    chip) != CUBE_ROUTER_WIRES) {
		array_raise(ps->step, entry, ARRAY_STOP_UNKNOWN_RUG_READ, chip);
		return (0);
	}
	array_record(ps->step, CM2_INFERENCE_CUBE_OUT_REGISTER, chip);
	return (router_value(ps, entry, ARRAY_VALUE_WIRE_OUT, chip, 0));
}

/*
 * The inferences and errors each chip of the section raises when it
 * reads a chip-owned register. None of them changes the state the value
 * is read from, so they may come before the value.
 */
static void
record_register_read(packed_section_t *ps, uint8_t reg)
{
	packed_engine_t *engine = ps->engine;
	const array_action_t *entry = ps->cycle->actions[ARRAY_TABLE_RUG_REG];
	const uint64_t *cs = engine->current[PACKED_FIELD(
	    CM2_ARRAY_CHIP_CS_LATCH)];
	const uint64_t *io_from_pin = engine->current[PACKED_FIELD(
	    CM2_ARRAY_CHIP_IO_FROM_PIN)];

	switch (reg) {
	case RUG_REG_STATUS:
		for (uint32_t chip = ps->first_chip; chip < ps->end_chip;
		    chip++) {
			bool selected = chip == ps->selected;

			if (selected != (chip_value(cs, chip) != 0))
				array_record(ps->step,
				    CM2_INFERENCE_STATUS_CS_SENSE, chip);
			if (chip_value(io_from_pin, chip) != 0)
				array_record(ps->step,
				    CM2_INFERENCE_IO_PIN_RELEASED, chip);
			array_record(ps->step, CM2_INFERENCE_RUG_UNUSED_BITS,
			    chip);
		}
		break;
	case RUG_REG_CUBE_CONTROL:
		for (uint32_t chip = ps->first_chip; chip < ps->end_chip;
		    chip++)
			array_record(ps->step, CM2_INFERENCE_RUG_UNUSED_BITS,
			    chip);
		break;
	case RUG_REG_ILLEGAL:
		for (uint32_t chip = ps->first_chip; chip < ps->end_chip;
		    chip++) {
			(void)array_raise_error(ps->step, entry,
			    ARRAY_ERROR_ILLEGAL_RUG, chip);
			array_record(ps->step, CM2_INFERENCE_ILLEGAL_RUG_READ,
			    chip);
		}
		break;
	default:
		break;
	}
}

/*
 * The value a RUG read of a chip-owned register returns from a chip's
 * current state, with the chip selected or not; false for a register no
 * read returns.
 */
static bool
register_value(const packed_engine_t *engine, uint32_t chip, uint8_t reg,
    bool selected, uint16_t *value)
{
	uint32_t w = chip / PACKED_WORD_CHIPS;
	uint64_t word;

	if (register_read_by_chip(reg))
		return (false);
	register_words(engine, reg, w, w + 1,
	    selected ? chip : CM2_ARRAY_NO_CHIP, &word);
	*value = packed_lane(word, chip % PACKED_WORD_CHIPS);
	return (true);
}

/*
 * The values a RUG read of a chip-owned register other than cube-out
 * returns from the current state of the chips of words first_word to
 * end_word, each in its chip's lane, into out[0] onward, when the cycle
 * selects selected_chip (or CM2_ARRAY_NO_CHIP). Fields pack from bit 0
 * in the RUG map's order and unused bits read 0; the cs field reads the
 * selection. Request reads the flag-6 plane, cube-in its plane, spread
 * NOT the global latch in all 16 bits [BETA pp. 16-18]; those three
 * have no fields, so their words replace the empty packing. Each field
 * is cut to the register bits it reaches before it moves to its place,
 * so none of its bits leaves its chip's lane. Every lane of each word is
 * written, a lane past the machine's last chip too. out[i] holds word
 * first_word + i, so that register_value() can pass a one-word buffer.
 */
static void
register_words(const packed_engine_t *engine, uint8_t reg,
    uint32_t first_word, uint32_t end_word, uint32_t selected_chip,
    uint64_t *out)
{
	const rug_register_t *map = &rug_registers[reg];
	uint32_t count = end_word - first_word;
	uint32_t selected_word = selected_chip / PACKED_WORD_CHIPS;
	const uint64_t *from;

	for (uint32_t i = 0; i < count; i++)
		out[i] = 0;
	for (size_t f = 0; f < map->field_count; f++) {
		const rug_field_t *field = &map->fields[f];
		uint64_t field_lanes = packed_replicate((uint16_t)(
		    ((1U << field->width) - 1) & (0xffffU >> field->low_bit)));

		if (field->element == CM2_ARRAY_CHIP_CS_LATCH) {
			uint64_t cs = selection_word(selected_chip);

			if (selected_chip != CM2_ARRAY_NO_CHIP &&
			    selected_word >= first_word &&
			    selected_word < end_word)
				out[selected_word - first_word] |=
				    (cs & field_lanes) << field->low_bit;
			continue;
		}
		from = engine->current[PACKED_FIELD(field->element)] +
		    first_word;
		for (uint32_t i = 0; i < count; i++)
			out[i] |= (from[i] & field_lanes) << field->low_bit;
	}

	switch (reg) {
	case RUG_REG_CUBE_IN:
		from = engine->current[PACKED_PLANE(CM2_ARRAY_PLANE_CUBE_IN)] +
		    first_word;
		for (uint32_t i = 0; i < count; i++)
			out[i] = from[i];
		break;
	case RUG_REG_REQUEST:
		from = engine->current[PACKED_PLANE(CM2_ARRAY_PLANE_FLAG6)] +
		    first_word;
		for (uint32_t i = 0; i < count; i++)
			out[i] = from[i];
		break;
	case RUG_REG_SPREAD:
		from = engine->current[PACKED_FIELD(
		    CM2_ARRAY_CHIP_GLOBAL_LATCH)] + first_word;
		for (uint32_t i = 0; i < count; i++)
			out[i] = ~packed_lanes_nonzero(from[i]);
		break;
	default:
		break;
	}
}

/*
 * A word with bit 0 of chip's lane set and every other bit clear: chip's
 * cs latch as the selection sets it, in the word that holds chip.
 */
static uint64_t
selection_word(uint32_t chip)
{
	return (UINT64_C(1) << (16 * (chip % PACKED_WORD_CHIPS)));
}

/*
 * A RUG write of a register [BETA pp. 14-18]: each writable field takes
 * its bits of the value. Setting pin-test-p stops; changing the I/O or
 * global latch through the status register rests on inference
 * rug-spy-writable, and an I/O latch written so no longer holds a value
 * from the pin. A write of request loads the flag-6 plane. A write of
 * register 30 raises the illegal-RUG error; a router register's write is
 * the router's.
 */
static void
register_write(packed_section_t *ps, uint32_t chip, uint8_t reg,
    uint16_t value)
{
	packed_engine_t *engine = ps->engine;
	const rug_register_t *map = &rug_registers[reg];
	const array_action_t *entry = ps->cycle->actions[ARRAY_TABLE_RUG_REG];

	if (map->owner == RUG_OWNER_ROUTER)
		return;
	if (reg == RUG_REG_ILLEGAL) {
		(void)array_raise_error(ps->step, entry,
		    ARRAY_ERROR_ILLEGAL_RUG, chip);
		return;
	}
	if (reg == RUG_REG_REQUEST) {
		set_chip_value(element_change(ps,
		    PACKED_PLANE(CM2_ARRAY_PLANE_FLAG6)), chip, value);
		cover(ps, CM2_ARRAY_WRITTEN_FLAG6);
		return;
	}
	for (size_t f = 0; f < map->field_count; f++) {
		const rug_field_t *field = &map->fields[f];
		int element = PACKED_FIELD(field->element);
		uint16_t bits = (uint16_t)((value >> field->low_bit) &
		    ((1U << field->width) - 1));
		uint64_t *changed, *io_from_pin;

		if (!field->writable)
			continue;
		if (field->element == CM2_ARRAY_CHIP_PIN_TEST_P && bits != 0) {
			array_raise(ps->step, entry, ARRAY_STOP_PIN_TEST, chip);
			continue;
		}
		if (reg == RUG_REG_STATUS &&
		    (field->element == CM2_ARRAY_CHIP_IO_LATCH ||
		    field->element == CM2_ARRAY_CHIP_GLOBAL_LATCH) &&
		    chip_value(engine->current[element], chip) != bits)
			array_record(ps->step, CM2_INFERENCE_RUG_SPY_WRITABLE,
			    chip);
		changed = element_change(ps, element);
		set_chip_value(changed, chip,
		    bits & field_mask(field->element));
		cover(ps, field_item(field->element));
		if (field->element == CM2_ARRAY_CHIP_IO_LATCH) {
			io_from_pin = element_change(ps,
			    PACKED_FIELD(CM2_ARRAY_CHIP_IO_FROM_PIN));
			set_chip_value(io_from_pin, chip, 0);
		}
	}
}

/* Whether the cycle reads or writes register 19, which holds errors back. */
static bool
references_error_register(const array_cycle_t *cycle)
{
	return (cycle->op == ARRAY_OP_RUG &&
	    cycle->u.rug.op <= ARRAY_RUG_R_A &&
	    cycle->u.rug.reg == RUG_REG_ERROR);
}

static bool
writes_error_register(const array_cycle_t *cycle)
{
	return (references_error_register(cycle) &&
	    (cycle->u.rug.op == ARRAY_RUG_W_A ||
	    cycle->u.rug.op == ARRAY_RUG_W_C));
}

/* Whether the cycle's chips drive their data lanes: STORE, the RUG reads. */
static bool
chips_drive_word(const array_cycle_t *cycle)
{
	return (cycle->op == ARRAY_OP_STORE || (cycle->op == ARRAY_OP_RUG &&
	    (cycle->u.rug.op == ARRAY_RUG_R_A ||
	    cycle->u.rug.op == ARRAY_RUG_R_C)));
}

/* The range is one section, whose coverage the step functions kept. */
static uint64_t
packed_covered(const void *opaque, const cm2_array_t *array,
    array_range_t range)
{
	const packed_engine_t *engine = opaque;
	uint32_t first, end;

	array_range_chips(array, range, &first, &end);
	return (engine->covered[array_chip_section(array, first)]);
}

/*
 * Store each section's memory write through the funnel, then commit every
 * element the step changed and rederive what depends on it.
 */
static void
packed_commit(void *opaque, array_step_t *step)
{
	packed_engine_t *engine = opaque;
	const uint32_t sections = engine->params->sections;
	const uint32_t chips_per_section = engine->chips / sections;
	const uint64_t flip_bits = PACKED_ELEMENT_BIT(PACKED_FIELD(
	    CM2_ARRAY_CHIP_FLIP0)) | PACKED_ELEMENT_BIT(PACKED_FIELD(
	    CM2_ARRAY_CHIP_FLIP1));
	const uint64_t pending_codes_bit = PACKED_ELEMENT_BIT(PACKED_FIELD(
	    CM2_ARRAY_CHIP_PENDING_CODES));
	const uint64_t parity_p_bit = PACKED_ELEMENT_BIT(PACKED_FIELD(
	    CM2_ARRAY_CHIP_PARITY_P));
	uint64_t changed_anywhere = 0;

	for (uint32_t s = 0; s < sections; s++) {
		const packed_staged_write_t *write = &engine->staged[s];
		uint32_t first = s * chips_per_section;
		uint32_t end = first + chips_per_section;

		if (!write->active)
			continue;
		if (!write->node_rows) {
			packed_memory_write(engine, step->array, write->row,
			    first, end,
			    engine->staged_data, write->deviation_zero ? NULL :
			    engine->staged_deviation);
			continue;
		}
		for (uint32_t chip = first; chip < end; chip++)
			packed_memory_write(engine, step->array,
			    array_step_memory_row(step,
			    chip), chip, chip + 1, engine->staged_data,
			    engine->staged_deviation);
	}

	/*
	 * Each element some section wrote, in ascending element order: an
	 * audit window notes only the first change a commit makes, so the
	 * order fixes which change a refusal names.
	 */
	for (uint32_t s = 0; s < sections; s++)
		changed_anywhere |= engine->dirty[s];
	for (uint64_t left = changed_anywhere; left != 0; left &= left - 1)
		commit_element(engine, step->array, __builtin_ctzll(left));

	/*
	 * finish_errors() is the only step function that writes the pending
	 * codes, and it writes them whenever it computes the section's next
	 * summaries, so their dirty bit says "finish_errors ran for the
	 * section"; a section it skipped keeps its summaries as they are.
	 */
	for (uint32_t s = 0; s < sections; s++) {
		uint32_t first_word, end_word;

		section_words(engine, s, &first_word, &end_word);
		if ((engine->dirty[s] & flip_bits) != 0)
			derive_flip_masks(engine, first_word, end_word);
		if ((engine->dirty[s] & pending_codes_bit) != 0) {
			engine->codes_pending[s] =
			    engine->next_codes_pending[s];
			engine->pending_nonzero[s] =
			    engine->next_pending_nonzero[s];
		}
	}
	if ((changed_anywhere & parity_p_bit) != 0) {
		const uint64_t *parity_p =
		    engine->current[PACKED_FIELD(CM2_ARRAY_CHIP_PARITY_P)];

		engine->parity_chips = 0;
		for (uint32_t w = 0; w < engine->used_words; w++)
			engine->parity_chips += popcount64(parity_p[w]);
	}
}

/*
 * Make an element's next words current: the sections the step did not
 * write keep their current words, and the bits beyond the processors stay
 * zero whatever a step function left there. While audited has an audit
 * window open, the first chip whose value the commit changes is reported
 * to it: a plane for the elements below CM2_ARRAY_PLANE_COUNT, a chip
 * field above.
 */
static void
commit_element(packed_engine_t *engine, cm2_array_t *audited, int element)
{
	const uint64_t bit = PACKED_ELEMENT_BIT(element);
	uint64_t *current = engine->current[element];
	uint64_t *next = engine->next[element];

	for (uint32_t s = 0; s < engine->params->sections; s++) {
		uint32_t first_word, end_word;

		if ((engine->dirty[s] & bit) != 0)
			continue;
		section_words(engine, s, &first_word, &end_word);
		bcopy(current + first_word, next + first_word,
		    (size_t)(end_word - first_word) * sizeof(uint64_t));
	}
	next[engine->used_words - 1] &= engine->last_mask;
	if (array_audit_open(audited))
		audit_element(engine, audited, element, current, next);
	engine->current[element] = next;
	engine->next[element] = current;
}

static void
audit_element(const packed_engine_t *engine, cm2_array_t *audited,
    int element, const uint64_t *current, const uint64_t *next)
{
	for (uint32_t w = 0; w < engine->used_words; w++) {
		uint64_t differ = current[w] ^ next[w];
		unsigned int lane;
		cm2_array_item_t item;

		if (differ == 0)
			continue;
		lane = (unsigned int)__builtin_ctzll(differ) / 16;
		item = (cm2_array_item_t){
			.kind = element < CM2_ARRAY_PLANE_COUNT ?
			    CM2_ARRAY_ITEM_PLANE : CM2_ARRAY_ITEM_CHIP,
			.field = (uint32_t)(element < CM2_ARRAY_PLANE_COUNT ?
			    element : element - CM2_ARRAY_PLANE_COUNT),
			.chip = w * PACKED_WORD_CHIPS + lane,
		};
		array_audit_changed(audited, &item,
		    packed_lane(current[w], lane), packed_lane(next[w], lane));
		return;
	}
}

/*
 * The flipper masks of words first_word to end_word, each stage from its
 * chips' controls, then the identity flag of each block they lie in. This
 * is the only writer of the masks and the flags. The flag is a fact about
 * every word of its block, so each block the range touches is rescanned
 * whole: after a restore rederives one chip's word, a block with another
 * chip's flipper out of the identity still has its flag clear.
 */
static void
derive_flip_masks(packed_engine_t *engine, uint32_t first_word,
    uint32_t end_word)
{
	const uint64_t *flip0 =
	    engine->current[PACKED_FIELD(CM2_ARRAY_CHIP_FLIP0)];
	const uint64_t *flip1 =
	    engine->current[PACKED_FIELD(CM2_ARRAY_CHIP_FLIP1)];
	const uint32_t first_block = first_word / PACKED_BLOCK_WORDS;
	const uint32_t end_block = (end_word + PACKED_BLOCK_WORDS - 1) /
	    PACKED_BLOCK_WORDS;

	for (uint32_t w = first_word; w < end_word; w++) {
		uint64_t *masks = engine->flip_masks[w];

		masks[0] = masks[1] = masks[2] = masks[3] = 0;
		for (unsigned int lane = 0; lane < PACKED_WORD_CHIPS; lane++) {
			uint32_t control = (uint32_t)packed_lane(flip0[w],
			    lane) | (uint32_t)packed_lane(flip1[w], lane) << 16;

			for (unsigned int stage = 0; stage < 4; stage++)
				masks[stage] |= (uint64_t)engine->
				    flip_stage_masks[stage][(control >>
				    (8 * stage)) & 0xff] << (16 * lane);
		}
	}
	for (uint32_t b = first_block; b < end_block; b++)
		engine->flip_identity[b] = block_at_identity(engine, b);
}

/*
 * Whether every mask of the block's words is 0, every flipper of the
 * block at the identity. A one-section machine whose processors are not
 * a whole number of blocks ends in a partial block, which holds the words
 * up to the last used one.
 */
static bool
block_at_identity(const packed_engine_t *engine, uint32_t block)
{
	uint32_t first_word = block * PACKED_BLOCK_WORDS;
	uint32_t end_word = first_word + PACKED_BLOCK_WORDS;
	uint64_t any = 0;

	if (end_word > engine->used_words)
		end_word = engine->used_words;
	for (uint32_t w = first_word; w < end_word; w++) {
		const uint64_t *masks = engine->flip_masks[w];

		any |= masks[0] | masks[1] | masks[2] | masks[3];
	}
	return (any == 0);
}

/* Whether a section's chips hold a pending code, or any pending field. */
static void
derive_pending(packed_engine_t *engine, uint32_t section)
{
	const uint64_t *codes =
	    engine->current[PACKED_FIELD(CM2_ARRAY_CHIP_PENDING_CODES)];
	const uint64_t *syndrome =
	    engine->current[PACKED_FIELD(CM2_ARRAY_CHIP_PENDING_SYNDROME)];
	const uint64_t *suppress =
	    engine->current[PACKED_FIELD(CM2_ARRAY_CHIP_PENDING_SUPPRESS)];
	uint64_t any_codes = 0, any_field = 0;
	uint32_t first_word, end_word;

	section_words(engine, section, &first_word, &end_word);
	for (uint32_t w = first_word; w < end_word; w++) {
		any_codes |= codes[w];
		any_field |= codes[w] | syndrome[w] | suppress[w];
	}
	engine->codes_pending[section] = any_codes != 0;
	engine->pending_nonzero[section] = any_field != 0;
}

/* Forget the step: begin_step starts the next one from the current state. */
static void
packed_discard(void *opaque)
{
	packed_engine_t *engine = opaque;

	bzero(engine->staged, sizeof(engine->staged));
}

static packed_row_view_t
row_view(const packed_engine_t *engine, uint32_t row)
{
	packed_row_view_t view = {
		.row = row,
		.data = packed_row(engine, row),
		.deviation = packed_row_deviation(engine, row),
	};

	return (view);
}

/*
 * A chip's stored word in a row: its 16 bits of the row's data, and its
 * check bits, the row's deviation for the chip XOR the ECC of the data,
 * masked to the six check bits.
 */
static inline void
row_stored_word(const packed_engine_t *engine, const packed_row_view_t *view,
    uint32_t chip, uint16_t *data, uint8_t *check)
{
	uint8_t deviation = view->deviation != NULL ? view->deviation[chip] :
	    0;

	*data = chip_value(view->data, chip);
	*check = (uint8_t)((deviation ^ packed_ecc(engine, *data)) &
	    ECC_CHECK_MASK);
}

static void
packed_stored_word(const packed_engine_t *engine, uint32_t chip,
    uint32_t row, uint16_t *data, uint8_t *check)
{
	packed_row_view_t view = row_view(engine, row);

	row_stored_word(engine, &view, chip, data, check);
}

/*
 * The stored words of chips first to end - 1, each at the row its node
 * reaches. The row's view is looked up again only where a chip's row
 * differs from the previous chip's, so a cycle without per-node rows
 * looks it up once.
 */
static void
packed_stored_words(const void *opaque, const array_step_t *step,
    const array_cycle_t *cycle, uint32_t first, uint32_t end,
    uint16_t *data, uint8_t *check)
{
	const packed_engine_t *engine = opaque;
	packed_row_view_t view;

	if (first > end || end > engine->chips)
		cm2_fatal("the stored words of chips %u to %u of %u", first,
		    end, engine->chips);
	if (first == end)
		return;
	view = row_view(engine, array_cycle_memory_row(step, cycle, first));
	for (uint32_t chip = first; chip < end; chip++) {
		uint32_t row = array_cycle_memory_row(step, cycle, chip);

		if (row != view.row)
			view = row_view(engine, row);
		row_stored_word(engine, &view, chip, &data[chip],
		    &check[chip]);
	}
}

static uint64_t
packed_read(const void *opaque, const cm2_array_item_t *item)
{
	const packed_engine_t *engine = opaque;
	uint16_t data;
	uint8_t check;

	switch (item->kind) {
	case CM2_ARRAY_ITEM_MEMORY:
		packed_stored_word(engine, item->chip, item->row, &data,
		    &check);
		return (item->field == CM2_ARRAY_MEMORY_DATA ? data : check);
	case CM2_ARRAY_ITEM_PLANE:
		return (chip_value(engine->current[PACKED_PLANE(item->field)],
		    item->chip));
	case CM2_ARRAY_ITEM_CHIP:
		return (chip_value(engine->current[PACKED_FIELD(item->field)],
		    item->chip));
	case CM2_ARRAY_ITEM_SECTION:
	case CM2_ARRAY_ITEM_WRITTEN:
	case CM2_ARRAY_ITEM_PIPELINE:
	case CM2_ARRAY_ITEM_COUNTER:
	case CM2_ARRAY_ITEM_KIND_COUNT:
		break;
	}
	cm2_fatal("the packed engine holds no element of kind %d",
	    (int)item->kind);
}

/*
 * Write one element through its writer: memory through the write funnel,
 * after reserving its units, which is how a restore can fail; a per-chip
 * element in place, rederiving what depends on it; pin-test-p refused at
 * 1 as a RUG write refuses it. The caller checked indices, width and
 * writability.
 */
static cm2_status_t
packed_restore(void *opaque, const cm2_array_item_t *item, uint64_t value,
    cm2_error_t *error)
{
	packed_engine_t *engine = opaque;
	const uint32_t chip = item->chip;
	uint64_t *words;
	cm2_status_t status;
	uint16_t data;
	uint8_t check, deviation;

	switch (item->kind) {
	case CM2_ARRAY_ITEM_MEMORY:
		packed_stored_word(engine, chip, item->row, &data, &check);
		if (item->field == CM2_ARRAY_MEMORY_DATA)
			data = (uint16_t)value;
		else
			check = (uint8_t)value;
		deviation = (uint8_t)((check ^ packed_ecc(engine, data)) &
		    ECC_CHECK_MASK);
		status = packed_memory_reserve(engine, item->row, data != 0,
		    deviation != 0, error);
		if (status != CM2_OK)
			return (status);
		set_chip_value(engine->staged_data, chip, data);
		engine->staged_deviation[chip] = deviation;
		packed_memory_write(engine, NULL, item->row, chip, chip + 1,
		    engine->staged_data, engine->staged_deviation);
		return (CM2_OK);
	case CM2_ARRAY_ITEM_PLANE:
		set_chip_value(engine->current[PACKED_PLANE(item->field)], chip,
		    (uint16_t)value);
		return (CM2_OK);
	case CM2_ARRAY_ITEM_CHIP:
		if (item->field == CM2_ARRAY_CHIP_PIN_TEST_P && value != 0)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "chip %u pin-test-p: 1 is refused as the stop "
			    "pin-test, a mode no source describes", chip));
		words = engine->current[PACKED_FIELD(item->field)];
		if (item->field == CM2_ARRAY_CHIP_PARITY_P &&
		    chip_value(words, chip) != value)
			engine->parity_chips = value != 0 ?
			    engine->parity_chips + 1 : engine->parity_chips - 1;
		set_chip_value(words, chip, (uint16_t)value);
		if (item->field == CM2_ARRAY_CHIP_FLIP0 ||
		    item->field == CM2_ARRAY_CHIP_FLIP1)
			derive_flip_masks(engine, chip / PACKED_WORD_CHIPS,
			    chip / PACKED_WORD_CHIPS + 1);
		if (item->field == CM2_ARRAY_CHIP_PENDING_CODES ||
		    item->field == CM2_ARRAY_CHIP_PENDING_SYNDROME ||
		    item->field == CM2_ARRAY_CHIP_PENDING_SUPPRESS)
			derive_pending(engine, chip /
			    (engine->chips / engine->params->sections));
		return (CM2_OK);
	case CM2_ARRAY_ITEM_SECTION:
	case CM2_ARRAY_ITEM_WRITTEN:
	case CM2_ARRAY_ITEM_PIPELINE:
	case CM2_ARRAY_ITEM_COUNTER:
	case CM2_ARRAY_ITEM_KIND_COUNT:
		break;
	}
	cm2_fatal("the packed engine holds no element of kind %d",
	    (int)item->kind);
}

static uint32_t
packed_parity_chips(const void *opaque)
{
	const packed_engine_t *engine = opaque;

	return (engine->parity_chips);
}

static bool
packed_errors_pending(const void *opaque, uint32_t s)
{
	const packed_engine_t *engine = opaque;

	return (engine->codes_pending[s]);
}

static bool
packed_row_may_deviate_op(const void *opaque, uint32_t row)
{
	return (packed_row_may_deviate(opaque, row));
}

static bool
packed_any_row_may_deviate(const void *opaque)
{
	const packed_engine_t *engine = opaque;

	return (engine->any_deviation_row);
}

static bool
packed_rows_equal_op(const void *opaque, const cm2_array_t *array,
    array_range_t range, uint32_t row_a, uint32_t row_b)
{
	uint32_t first, end;

	array_range_chips(array, range, &first, &end);
	return (packed_rows_equal(opaque, first, end, row_a, row_b));
}

static bool
packed_rug_value(const void *opaque, uint32_t chip, uint8_t reg,
    bool selected, uint16_t *value)
{
	return (register_value(opaque, chip, reg, selected, value));
}

static uint64_t
packed_pages_committed_op(const void *opaque)
{
	return (packed_pages_committed(opaque));
}

const array_engine_ops_t packed_engine_ops = {
	.name = "packed",
	.host_bytes = packed_host_bytes,
	.create = packed_create,
	.destroy = packed_destroy,
	.begin_step = packed_begin_step,
	.drive = packed_drive,
	.receive = packed_receive,
	.step_alone = packed_step_alone,
	.covered = packed_covered,
	.commit = packed_commit,
	.discard = packed_discard,
	.stored_words = packed_stored_words,
	.read = packed_read,
	.restore = packed_restore,
	.parity_chips = packed_parity_chips,
	.errors_pending = packed_errors_pending,
	.row_may_deviate = packed_row_may_deviate_op,
	.any_row_may_deviate = packed_any_row_may_deviate,
	.rows_equal = packed_rows_equal_op,
	.rug_value = packed_rug_value,
	.pages_committed = packed_pages_committed_op,
};

static void
section_begin(packed_section_t *ps, packed_engine_t *engine,
    array_step_t *step, array_range_t range)
{
	const array_selection_t *selection;

	ps->engine = engine;
	ps->step = step;
	ps->cycle = step->cycle;
	ps->section = step->section;
	selection = &ps->cycle->selection[ps->section];
	ps->selected = selection->kind == ARRAY_SELECT_CHIP ?
	    selection->index : CM2_ARRAY_NO_CHIP;
	array_range_chips(step->array, range, &ps->first_chip, &ps->end_chip);
	ps->first_word = ps->first_chip / PACKED_WORD_CHIPS;
	ps->end_word = (ps->end_chip + PACKED_WORD_CHIPS - 1) /
	    PACKED_WORD_CHIPS;
	ps->global_lines = 0;
	ps->instr_driven = false;
	ps->instr_word = 0;
}

/*
 * A section's words: its chips' words, whole words since a machine of
 * several sections has sections of whole 1,024-processor blocks.
 */
static void
section_words(const packed_engine_t *engine, uint32_t section,
    uint32_t *first_word, uint32_t *end_word)
{
	uint32_t chips_per_section = engine->chips / engine->params->sections;

	*first_word = section * chips_per_section / PACKED_WORD_CHIPS;
	*end_word = ((section + 1) * chips_per_section + PACKED_WORD_CHIPS -
	    1) / PACKED_WORD_CHIPS;
}

/*
 * The next words of an element in the section, for a step function that
 * writes every word of the section's range.
 */
static uint64_t *
element_write(packed_section_t *ps, int element)
{
	ps->engine->dirty[ps->section] |= PACKED_ELEMENT_BIT(element);
	return (ps->engine->next[element]);
}

/*
 * The next words of an element in the section, for a step function that
 * changes some chips: the section's current words come first.
 */
static uint64_t *
element_change(packed_section_t *ps, int element)
{
	packed_engine_t *engine = ps->engine;
	const uint64_t bit = PACKED_ELEMENT_BIT(element);

	if ((engine->dirty[ps->section] & bit) == 0) {
		bcopy(engine->current[element] + ps->first_word,
		    engine->next[element] + ps->first_word,
		    (size_t)(ps->end_word - ps->first_word) *
		    sizeof(uint64_t));
		engine->dirty[ps->section] |= bit;
	}
	return (engine->next[element]);
}

/* The section's words of from into to, which must not overlap. */
static void
section_copy(const packed_section_t *ps, uint64_t *to, const uint64_t *from)
{
	bcopy(from + ps->first_word, to + ps->first_word,
	    (size_t)(ps->end_word - ps->first_word) * sizeof(uint64_t));
}

/* An element as the step leaves it so far in the section. */
static const uint64_t *
element_after(const packed_section_t *ps, int element)
{
	if ((ps->engine->dirty[ps->section] & PACKED_ELEMENT_BIT(element)) != 0)
		return (ps->engine->next[element]);
	return (ps->engine->current[element]);
}

/* A load of a plane or a field in every chip of the section, covered. */
static uint64_t *
plane_load(packed_section_t *ps, cm2_array_plane_t plane)
{
	cover(ps, (cm2_array_written_t)((int)CM2_ARRAY_WRITTEN_A +
	    (int)plane));
	return (element_write(ps, PACKED_PLANE(plane)));
}

static uint64_t *
field_load(packed_section_t *ps, cm2_array_chip_field_t field)
{
	cover(ps, field_item(field));
	return (element_write(ps, PACKED_FIELD(field)));
}

static void
cover(packed_section_t *ps, cm2_array_written_t item)
{
	ps->engine->covered[ps->section] |= ARRAY_ITEM_BIT(item);
}

/*
 * A flag's value for LOADA or LOADB [BETA p. 5]: flags 0-3 are planes, 7
 * reads 0. Flags 4 and 5 stop at decode. Flag 6 is the router's value
 * from REQUEST (design-router.md 6.6), read chip by chip into the
 * engine's value words.
 */
static const uint64_t *
flag_words(packed_section_t *ps, uint8_t flag)
{
	uint64_t *values = ps->engine->values;

	if (flag <= 3)
		return (ps->engine->current[PACKED_PLANE(CM2_ARRAY_PLANE_FLAG0 +
		    flag)]);
	if (flag != 6)
		return (zero_words);
	for (uint32_t w = ps->first_word; w < ps->end_word; w++)
		values[w] = 0;
	for (uint32_t chip = ps->first_chip; chip < ps->end_chip; chip++)
		set_chip_value(values, chip, router_value(ps,
		    ps->cycle->actions[ARRAY_TABLE_FLAG_READ],
		    ARRAY_VALUE_FLAG6, chip, 0));
	return (values);
}

static uint16_t
chip_value(const uint64_t *words, uint32_t chip)
{
	return (packed_lane(words[chip / PACKED_WORD_CHIPS],
	    chip % PACKED_WORD_CHIPS));
}

static void
set_chip_value(uint64_t *words, uint32_t chip, uint16_t value)
{
	uint64_t *word = &words[chip / PACKED_WORD_CHIPS];

	*word = packed_with_lane(*word, chip % PACKED_WORD_CHIPS, value);
}

/* The bits of word w that hold processors. */
static uint64_t
word_processors(const packed_engine_t *engine, uint32_t w)
{
	return (w + 1 == engine->used_words ? engine->last_mask :
	    ~UINT64_C(0));
}

/*
 * The per-chip elements with a written bit are numbered as their items;
 * the pending error, the serial number and the source field have none.
 */
static cm2_array_written_t
field_item(cm2_array_chip_field_t field)
{
	if (field > CM2_ARRAY_CHIP_CUBE_SEL_XOR)
		cm2_fatal("chip field %d has no written item", (int)field);
	return ((cm2_array_written_t)((int)CM2_ARRAY_WRITTEN_CS_LATCH +
	    (int)field));
}

/*
 * The mask of one of the engine's fields, each at most 16 bits wide;
 * the lights' wider fields are not the engine's, and asking for one is
 * an internal error.
 */
static uint16_t
field_mask(cm2_array_chip_field_t field)
{
	const cm2_array_field_info_t *info =
	    cm2_array_field_info(CM2_ARRAY_ITEM_CHIP, (uint32_t)field);

	if (info->width > 16)
		cm2_fatal("chip field %s is not the engine's field",
		    info->name);
	return ((uint16_t)((1U << info->width) - 1));
}

/* The number of set bits of a word. */
static uint32_t
popcount64(uint64_t word)
{
	word = word - ((word >> 1) & UINT64_C(0x5555555555555555));
	word = (word & UINT64_C(0x3333333333333333)) +
	    ((word >> 2) & UINT64_C(0x3333333333333333));
	word = (word + (word >> 4)) & UINT64_C(0x0f0f0f0f0f0f0f0f);
	return ((uint32_t)((word * UINT64_C(0x0101010101010101)) >> 56));
}

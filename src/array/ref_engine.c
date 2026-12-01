/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The reference engine: the definition of what the processor chips do.
 *
 * Each chip's latches, flags and registers are 16-bit values, bit p for
 * processor p, and memory is two flat arrays: data[row][chip] and
 * check[row][chip], the second holding the stored check bits XOR E(0), so
 * that zero-filled memory holds the zero word with valid ECC-mode check
 * bits. Each opcode is one function that transcribes the chip's cycle
 * definition one chip at a time.
 *
 * A step never changes the state it reads. begin_step copies every chip's
 * state into a next-state copy; the receive functions read the state
 * before the step and the resolved buses, and write only the next state,
 * through the checked accessors below; commit stores the written memory
 * lanes through the write funnel and makes the next state current. So
 * the order in which chips, parts and buses are evaluated cannot change a
 * result.
 *
 * The checked accessors enforce the decode tables' declarations. A read
 * of an item the section's actions do not declare in their reads, or a
 * load of one they do not declare in their writes, fails the array as an
 * internal error. Each load names its extent, the processors or elements
 * it reaches; the accessor marks them in the step's coverage, and a load
 * that reaches an element twice in one step fails too. The coverage tells
 * the step driver which written bits the step completes.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/error.h>

#include "array/array_impl.h"
#include "array/array_tables.h"
#include "array/part.h"
#include "array/ref_engine.h"
#include "core/internal.h"
#include "platform/platform.h"

/* One section's view of a step, as the chips' functions use it. */
typedef struct ref_step {
	ref_engine_t			*engine;
	array_step_t			*step;
	const array_cycle_t		*cycle;
	const array_selection_t		*selection;
	uint32_t			 section;
	uint64_t			 reads;	/* the section's actions' */
	uint64_t			 writes;
} ref_step_t;

static uint16_t	alu_outputs(uint8_t table, uint16_t a, uint16_t b,
		    uint16_t f);
static bool	chip_selected(const ref_step_t *rs, uint32_t chip);
static uint16_t	chip_memory_load(ref_step_t *rs, uint32_t chip,
		    const array_action_t *check, bool parity_mode);
static bool	chip_parity_mode(ref_step_t *rs, uint32_t chip);
static const array_action_t *opcode_entry(const ref_step_t *rs);
static uint16_t	*coverage_of(ref_engine_t *engine, uint32_t chip,
		    cm2_array_written_t item);
static uint16_t	field_after(ref_step_t *rs, uint32_t chip,
		    cm2_array_chip_field_t field);
static uint16_t	field_before(ref_step_t *rs, uint32_t chip,
		    cm2_array_chip_field_t field);
static cm2_array_written_t field_item(cm2_array_chip_field_t field);
static void	field_load(ref_step_t *rs, uint32_t chip,
		    cm2_array_chip_field_t field, uint16_t value);
static uint16_t	field_mask(cm2_array_chip_field_t field);
static void	execute_cycle(ref_step_t *rs, uint32_t chip);
static void	finish_errors(ref_step_t *rs, uint32_t chip);
static uint16_t	flag_read(ref_step_t *rs, uint32_t chip, uint8_t flag);
static void	audit_chips(const ref_engine_t *engine,
		    cm2_array_t *array);
static void	memory_store(ref_engine_t *engine, cm2_array_t *audited,
		    uint32_t chip,
		    uint32_t row, uint16_t data, uint8_t check,
		    array_write_t write);
static void	mark_row_may_deviate(ref_engine_t *engine, uint32_t row);
static uint16_t	plane_before(ref_step_t *rs, uint32_t chip,
		    cm2_array_plane_t plane);
static cm2_array_written_t plane_item(cm2_array_plane_t plane);
static void	plane_load(ref_step_t *rs, uint32_t chip,
		    cm2_array_plane_t plane, uint16_t value, uint16_t extent);
static void	cover_memory_write(ref_step_t *rs, uint32_t chip);
static void	raise_forced_parity_error(ref_step_t *rs, uint32_t chip);
static void	record_cycle_inferences(ref_step_t *rs);
static void	record_pending_error(ref_step_t *rs, uint32_t chip);
static bool	references_error_register(const array_cycle_t *cycle);
static void	ref_step_begin(ref_step_t *rs, ref_engine_t *engine,
		    array_step_t *step);
static uint16_t	register_read(ref_step_t *rs, uint32_t chip, uint8_t reg);
static bool	register_value(const ref_chip_t *state, uint8_t reg,
		    bool selected, uint16_t *value);
static void	register_write(ref_step_t *rs, uint32_t chip, uint8_t reg,
		    uint16_t value);
static uint16_t	store_lanes(ref_step_t *rs, uint32_t chip);
static void	drive_cube(ref_step_t *rs, uint32_t chip,
		    array_part_drive_t *slot);
static void	drive_global_pin(ref_step_t *rs, uint32_t chip,
		    array_part_drive_t *slot);
static void	pass_light_inputs(ref_step_t *rs, uint32_t chip, bool term);
static uint16_t	observed_field(const ref_step_t *rs, uint32_t chip,
		    cm2_array_chip_field_t field);
static bool	store_global_term(ref_step_t *rs, uint32_t chip);
static void	latch_cube(ref_step_t *rs, uint32_t chip);
static void	load_io_line(ref_step_t *rs, uint32_t chip);
static uint16_t	router_value(ref_step_t *rs, const array_action_t *action,
		    array_part_value_t what, uint32_t chip, uint32_t arg);
static void	route_memory_check(ref_step_t *rs, uint32_t chip);
static void	ref_stored_word(const ref_engine_t *engine, uint32_t chip,
		    uint32_t row, uint16_t *data, uint8_t *check);
static uint16_t	rug_read_lanes(ref_step_t *rs, uint32_t chip);
static bool	writes_error_register(const array_cycle_t *cycle);

static void	receive_loada(ref_step_t *rs, uint32_t chip);
static void	receive_loadb(ref_step_t *rs, uint32_t chip);
static void	receive_store(ref_step_t *rs, uint32_t chip);
static void	receive_read(ref_step_t *rs, uint32_t chip);
static void	receive_loadi(ref_step_t *rs, uint32_t chip);
static void	receive_rug(ref_step_t *rs, uint32_t chip);

/*
 * The size of every allocation of ref_create(): the heap arrays, and the
 * data and check regions in whole pages. ref_create() allocates exactly
 * these sizes and ref_host_bytes() charges their sum, so the charge cannot
 * drift from what is allocated.
 */
typedef enum ref_heap {
	REF_HEAP_CURRENT,	/* the chip state */
	REF_HEAP_NEXT,		/* its next copy */
	REF_HEAP_COVERAGE,
	REF_HEAP_SYNDROME,
	REF_HEAP_DEVIATION_ROWS,
	REF_HEAP_COUNT
} ref_heap_t;

typedef enum ref_region {
	REF_REGION_DATA,
	REF_REGION_CHECK,
	REF_REGION_COUNT
} ref_region_t;

typedef struct ref_sizes {
	size_t	heap[REF_HEAP_COUNT];
	size_t	region[REF_REGION_COUNT];
} ref_sizes_t;

static ref_sizes_t
ref_sizes(const cm2_array_params_t *params)
{
	size_t chips = params->processors / 16;
	size_t page = cm2_vm_page_size();
	size_t words = chips * params->memory_bits;
	ref_sizes_t sizes = {
		.heap = {
			[REF_HEAP_CURRENT] = chips * sizeof(ref_chip_t),
			[REF_HEAP_NEXT] = chips * sizeof(ref_chip_t),
			[REF_HEAP_COVERAGE] = chips *
			    CM2_ARRAY_WRITTEN_COUNT * sizeof(uint16_t),
			[REF_HEAP_SYNDROME] = chips * sizeof(uint8_t),
			[REF_HEAP_DEVIATION_ROWS] =
			    ((size_t)params->memory_bits + 63) / 64 *
			    sizeof(uint64_t),
		},
		.region = {
			[REF_REGION_DATA] = (words * sizeof(uint16_t) +
			    page - 1) / page * page,
			[REF_REGION_CHECK] = (words * sizeof(uint8_t) +
			    page - 1) / page * page,
		},
	};

	return (sizes);
}

/* Host memory: the engine structure and every allocation of ref_sizes(). */
static uint64_t
ref_host_bytes(const cm2_array_params_t *params)
{
	ref_sizes_t sizes = ref_sizes(params);
	uint64_t bytes = sizeof(ref_engine_t);

	for (int i = 0; i < REF_HEAP_COUNT; i++)
		bytes += sizes.heap[i];
	for (int i = 0; i < REF_REGION_COUNT; i++)
		bytes += sizes.region[i];
	return (bytes);
}

static void
ref_destroy(void *opaque)
{
	ref_engine_t *engine = opaque;

	if (engine == NULL)
		return;
	if (engine->data_region.base != NULL)
		cm2_vm_release(&engine->data_region);
	if (engine->check_region.base != NULL)
		cm2_vm_release(&engine->check_region);
	free(engine->current);
	free(engine->next);
	free(engine->coverage);
	free(engine->syndrome);
	free(engine->deviation_rows);
	free(engine);
}

/*
 * Reserve and commit memory in full: the host supplies zero pages on
 * first touch, and the budget was charged for every byte before.
 */
static cm2_status_t
ref_create(const cm2_array_params_t *params, void **enginep,
    cm2_error_t *error)
{
	ref_sizes_t sizes = ref_sizes(params);
	ref_engine_t *engine;
	cm2_status_t status;

	engine = calloc(1, sizeof(*engine));
	if (engine == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "out of memory for the reference engine"));
	engine->params = params;
	engine->chips = params->processors / 16;
	engine->rows = params->memory_bits;
	engine->current = calloc(1, sizes.heap[REF_HEAP_CURRENT]);
	engine->next = calloc(1, sizes.heap[REF_HEAP_NEXT]);
	engine->coverage = calloc(1, sizes.heap[REF_HEAP_COVERAGE]);
	engine->syndrome = calloc(1, sizes.heap[REF_HEAP_SYNDROME]);
	engine->deviation_rows = calloc(1,
	    sizes.heap[REF_HEAP_DEVIATION_ROWS]);
	if (engine->current == NULL || engine->next == NULL ||
	    engine->coverage == NULL || engine->syndrome == NULL ||
	    engine->deviation_rows == NULL) {
		ref_destroy(engine);
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "out of memory for %u chips", params->processors / 16));
	}

	status = cm2_vm_reserve(sizes.region[REF_REGION_DATA],
	    &engine->data_region, error);
	if (status == CM2_OK)
		status = cm2_vm_commit(&engine->data_region, 0,
		    sizes.region[REF_REGION_DATA], error);
	if (status == CM2_OK)
		status = cm2_vm_reserve(sizes.region[REF_REGION_CHECK],
		    &engine->check_region, error);
	if (status == CM2_OK)
		status = cm2_vm_commit(&engine->check_region, 0,
		    sizes.region[REF_REGION_CHECK], error);
	if (status != CM2_OK) {
		ref_destroy(engine);
		return (status);
	}
	engine->data = (uint16_t *)(void *)engine->data_region.base;
	engine->check = engine->check_region.base;

	for (uint32_t chip = 0; chip < engine->chips; chip++)
		engine->current[chip].field[CM2_ARRAY_CHIP_SERIAL_NUMBER] =
		    array_chip_serial_number(params->chip_kinds[chip]);
	*enginep = engine;
	return (CM2_OK);
}

static void
ref_begin_step(void *opaque)
{
	ref_engine_t *engine = opaque;

	bcopy(engine->current, engine->next,
	    engine->chips * sizeof(ref_chip_t));
	bzero(engine->coverage, (size_t)engine->chips *
	    CM2_ARRAY_WRITTEN_COUNT * sizeof(uint16_t));
	bzero(engine->syndrome, engine->chips);
}

/*
 * The chips' drives of one bus for the chips of range, from the state
 * before the step and the buses resolved before this one [BETA pp. 8-9,
 * 21, 29]:
 * - the data lanes in STORE (flip(sum) where COND, C elsewhere), RUG-R-C
 *   (flip(A)) and RUG-R-A (flip(C));
 * - the check lanes with the mode's check bits of the word the chip drives
 *   in those cycles, and in ROUTE with P of the resolved data lanes, both
 *   halves (inference route-check-lanes);
 * - the selected chip's instruction bus in READ, with the corrected word,
 *   unpermuted (inference read-data-corrected);
 * - the global pin in STORE, where Global-Enable lets the chip drive it,
 *   asserted when some processor has COND and carry both 1;
 * - in ROUTE, the half of the data lanes odd does not name with the
 *   router's output, and the global pin, where Global-Enable lets the
 *   chip drive it, with the router's message-present term
 *   (design-router.md 6.14, 6.15);
 * - the cube pins of a sending chip, by its WDS (cube_chip.c).
 */
static void
ref_drive(void *opaque, array_step_t *step, array_bus_t bus,
    array_range_t range)
{
	ref_engine_t *engine = opaque;
	array_part_drive_t *slot = array_step_chips_drive(step);
	uint32_t first, end;
	ref_step_t rs;

	ref_step_begin(&rs, engine, step);
	array_range_chips(step->array, range, &first, &end);
	for (uint32_t chip = first; chip < end; chip++) {
		const array_cycle_t *cycle = rs.cycle;
		bool drives_word = cycle->op == ARRAY_OP_STORE ||
		    (cycle->op == ARRAY_OP_RUG &&
		    (cycle->u.rug.op == ARRAY_RUG_R_A ||
		    cycle->u.rug.op == ARRAY_RUG_R_C));
		uint16_t word;

		switch (bus) {
		case ARRAY_BUS_LO:
		case ARRAY_BUS_HI:
			if (cycle->op == ARRAY_OP_ROUTE &&
			    bus == array_route_output_half(cycle)) {
				word = router_value(&rs, opcode_entry(&rs),
				    ARRAY_VALUE_ROUTER_OUTPUT, chip, 0) & 0xff;
				slot->value[chip] = bus == ARRAY_BUS_LO ?
				    word : (uint16_t)(word << 8);
				slot->driven[chip] = bus == ARRAY_BUS_LO ?
				    0x00ff : 0xff00;
				break;
			}
			if (!drives_word)
				break;
			word = cycle->op == ARRAY_OP_STORE ?
			    store_lanes(&rs, chip) : rug_read_lanes(&rs, chip);
			slot->value[chip] = word;
			slot->driven[chip] = bus == ARRAY_BUS_LO ? 0x00ff :
			    0xff00;
			break;
		case ARRAY_BUS_CHECK:
			if (drives_word) {
				word = cycle->op == ARRAY_OP_STORE ?
				    store_lanes(&rs, chip) :
				    rug_read_lanes(&rs, chip);
				slot->value[chip] = ecc_mode_check_bits(word,
				    chip_parity_mode(&rs, chip));
				slot->driven[chip] = ECC_CHECK_MASK;
			} else if (cycle->op == ARRAY_OP_ROUTE) {
				uint16_t data = array_step_data_lanes(step,
				    chip);

				slot->value[chip] = ecc_parity_check_bits(data);
				slot->driven[chip] = ECC_CHECK_MASK;
			}
			break;
		case ARRAY_BUS_INSTR:
			if (cycle->op == ARRAY_OP_READ &&
			    chip_selected(&rs, chip)) {
				uint32_t lanes = array_step_lanes(step, chip);
				ecc_read_t read = ecc_check_read(
				    (uint16_t)lanes, (uint8_t)(lanes >> 16),
				    field_before(&rs, chip,
				    CM2_ARRAY_CHIP_PARITY_P) != 0);

				slot->value[chip] = read.data;
				slot->driven[chip] = 0xffff;
			}
			break;
		case ARRAY_BUS_GLOBAL:
			drive_global_pin(&rs, chip, slot);
			break;
		case ARRAY_BUS_CUBE:
			if (array_cube_chip_sends(step, chip))
				drive_cube(&rs, chip, slot);
			break;
		}
	}
}

/*
 * A chip's global term and pin. The term is, in a STORE, whether some
 * processor has COND and carry both 1, and in a ROUTE the router's
 * message-present bit. The chip drives it onto its pin where Global-Enable
 * is set, and passes it to the lights in a strobing cycle whatever
 * Global-Enable says, since Global-Enable gates only the pin [BETA pp. 9,
 * 16, 28-29]. Driving the ROUTE term onto the pin rests on the inference
 * router-message-present, so the chip records it there and only there.
 */
static void
drive_global_pin(ref_step_t *rs, uint32_t chip, array_part_drive_t *slot)
{
	bool enabled = field_before(rs, chip,
	    CM2_ARRAY_CHIP_GLOBAL_ENABLE) != 0;
	bool strobed = rs->cycle->lights != NULL;
	bool term = false;

	if (!enabled && !strobed)
		return;
	switch (rs->cycle->op) {
	case ARRAY_OP_STORE:
		term = store_global_term(rs, chip);
		break;
	case ARRAY_OP_ROUTE:
		term = (router_value(rs, opcode_entry(rs),
		    ARRAY_VALUE_MESSAGE_PRESENT, chip, 0) & 1) != 0;
		break;
	case ARRAY_OP_NOP:
	case ARRAY_OP_LOADA:
	case ARRAY_OP_LOADB:
	case ARRAY_OP_READ:
	case ARRAY_OP_LOADI:
	case ARRAY_OP_RUG:
	case ARRAY_OP_COUNT:
		return;
	}

	if (enabled) {
		if (rs->cycle->op == ARRAY_OP_ROUTE)
			array_record(rs->step,
			    CM2_INFERENCE_ROUTER_MESSAGE_PRESENT,
			    CM2_ARRAY_NO_CHIP);
		slot->value[chip] = term ? 1 : 0;
		slot->driven[chip] = 1;
	}
	if (strobed)
		pass_light_inputs(rs, chip, term);
}

/* A STORE's global term: some processor has COND and carry both 1. */
static bool
store_global_term(ref_step_t *rs, uint32_t chip)
{
	uint16_t carry = alu_outputs((uint8_t)array_step_section_latch(
	    rs->step, CM2_ARRAY_SECTION_ALU_CARRY),
	    plane_before(rs, chip, CM2_ARRAY_PLANE_A),
	    plane_before(rs, chip, CM2_ARRAY_PLANE_B),
	    plane_before(rs, chip, CM2_ARRAY_PLANE_F));
	uint16_t cond = plane_before(rs, chip, CM2_ARRAY_PLANE_COND);

	return ((cond & carry) != 0);
}

/* A strobed chip's bits of its block's light inputs. */
static void
pass_light_inputs(ref_step_t *rs, uint32_t chip, bool term)
{
	array_light_inputs_t *inputs;
	uint64_t bit = UINT64_C(1) << (chip % ARRAY_BLOCK_CHIPS);

	inputs = array_step_chips_light_inputs(rs->step,
	    chip / ARRAY_BLOCK_CHIPS);
	if (inputs == NULL)
		return;
	if (term)
		inputs->term |= bit;
	if (observed_field(rs, chip, CM2_ARRAY_CHIP_GLOBAL_LATCH) != 0)
		inputs->global_latch |= bit;
	if (observed_field(rs, chip, CM2_ARRAY_CHIP_LED_ENABLE) != 0)
		inputs->led_enable |= bit;
}

/*
 * A chip's field before the step, read for the front-panel lights: an
 * observation outside the chips' declared reads, which records no
 * inference, as the lights change no result.
 */
static uint16_t
observed_field(const ref_step_t *rs, uint32_t chip,
    cm2_array_chip_field_t field)
{
	return (rs->engine->current[chip].field[field]);
}

/*
 * Every chip of range computes its next state from the state before the
 * step and the resolved buses, in seven phases: it records the error the
 * previous bundle left pending, executes its cycle, loads its I/O line
 * under a block command, latches its cube pins when its cube group
 * latches, marks the memory word a full write loads, takes a forced
 * parity error, and settles this step's errors and its error pin.
 */
static void
ref_receive(void *opaque, array_step_t *step, array_range_t range)
{
	ref_engine_t *engine = opaque;
	uint32_t first, end;
	ref_step_t rs;

	ref_step_begin(&rs, engine, step);
	record_cycle_inferences(&rs);
	array_range_chips(step->array, range, &first, &end);
	for (uint32_t chip = first; chip < end; chip++) {
		record_pending_error(&rs, chip);
		execute_cycle(&rs, chip);
		load_io_line(&rs, chip);
		if (rs.cycle->cube_latches != 0 &&
		    array_cube_chip_latches(step, chip))
			latch_cube(&rs, chip);
		cover_memory_write(&rs, chip);
		raise_forced_parity_error(&rs, chip);
		finish_errors(&rs, chip);
	}
}

/* A chip executes its cycle's opcode. */
static void
execute_cycle(ref_step_t *rs, uint32_t chip)
{
	switch (rs->cycle->op) {
	case ARRAY_OP_NOP:
		break;
	case ARRAY_OP_LOADA:
		receive_loada(rs, chip);
		break;
	case ARRAY_OP_LOADB:
		receive_loadb(rs, chip);
		break;
	case ARRAY_OP_STORE:
		receive_store(rs, chip);
		break;
	case ARRAY_OP_READ:
		receive_read(rs, chip);
		break;
	case ARRAY_OP_LOADI:
		receive_loadi(rs, chip);
		break;
	case ARRAY_OP_ROUTE:
		route_memory_check(rs, chip);
		break;
	case ARRAY_OP_RUG:
		receive_rug(rs, chip);
		break;
	case ARRAY_OP_COUNT:
		cm2_fatal("opcode %d out of range", (int)rs->cycle->op);
	}
}

/*
 * A block command's I/O table entry loads the chip's I/O line: a
 * READ-BLOCK's with the I/O system's value for the chip, a WRITE-BLOCK's
 * released. The line is no latch of the chip and has no written bit, so
 * the load goes past the checked accessors, as io-from-pin's does.
 */
static void
load_io_line(ref_step_t *rs, uint32_t chip)
{
	const array_action_t *entry = rs->cycle->actions[ARRAY_TABLE_IO];
	uint16_t *line = &rs->engine->next[chip].field[CM2_ARRAY_CHIP_IO_LINE];

	if (entry == NULL)
		return;
	switch (entry->io_load) {
	case ARRAY_IO_LOAD_NONE:
		break;
	case ARRAY_IO_LOAD_VALUE:
		*line = (uint16_t)array_step_io_line(rs->step, chip);
		break;
	case ARRAY_IO_LOAD_RELEASE:
		*line = ARRAY_IO_LINE_RELEASED;
		break;
	}
}

/*
 * ROUTE's memory check (inference route-memory-check): the stored check
 * bit 0 of the buffer word, from memory before the step, against the
 * even parity of the resolved data lanes, as a parity-mode read compares
 * them; the router loads RBP and the chips nothing else
 * (design-router.md 6.14).
 */
static void
route_memory_check(ref_step_t *rs, uint32_t chip)
{
	uint16_t stored_data;
	uint8_t stored_check;
	ecc_read_t read;

	ref_stored_word(rs->engine, chip, array_cycle_memory_row(rs->step,
	    rs->cycle, chip), &stored_data, &stored_check);
	read = ecc_check_read(array_step_data_lanes(rs->step, chip),
	    stored_check, true);
	rs->engine->syndrome[chip] = read.syndrome;
	for (int code = 0; code < ARRAY_ERROR_CODE_COUNT; code++) {
		if ((read.errors & ARRAY_ERROR_BIT(code)) != 0)
			(void)array_raise_error(rs->step, opcode_entry(rs),
			    (array_error_code_t)code, chip);
	}
}

/*
 * A sending chip's cube pins, by its WDS, with R and cube-select as its
 * cycle leaves them (array_cube_send_latches()).
 */
static void
drive_cube(ref_step_t *rs, uint32_t chip, array_part_drive_t *slot)
{
	array_cube_send_before_t before = {
		.r = plane_before(rs, chip, CM2_ARRAY_PLANE_R),
		.cube_select = (uint8_t)field_before(rs, chip,
		    CM2_ARRAY_CHIP_CUBE_SELECT),
		.cube_sel_xor = rs->cycle->op == ARRAY_OP_STORE ?
		    (uint8_t)field_before(rs, chip,
		    CM2_ARRAY_CHIP_CUBE_SEL_XOR) : 0,
		.parity_mode = (rs->writes &
		    ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_R)) != 0 &&
		    chip_parity_mode(rs, chip),
	};
	array_cube_latches_t latches;
	uint16_t value, driven;

	latches = array_cube_send_latches(rs->step, chip, rs->writes, &before);
	array_cube_send(rs->step, chip,
	    (uint8_t)field_before(rs, chip, CM2_ARRAY_CHIP_WDS), &latches,
	    rs->writes, &value, &driven);
	slot->value[chip] = value;
	slot->driven[chip] = driven;
}

/*
 * A latching chip loads cube-in by its WDR, after its cycle has executed,
 * from cube-select, the I/O latch and the edge latch as the cycle leaves
 * them (inference cube-transfer-post-load). The edge latch is
 * section-wide (array_cycle_edge()).
 */
static void
latch_cube(ref_step_t *rs, uint32_t chip)
{
	const ref_chip_t *after = &rs->engine->next[chip];
	array_cube_latches_t latches = { 0 };
	uint16_t value, extent;

	latches.cube_select = (uint8_t)field_after(rs, chip,
	    CM2_ARRAY_CHIP_CUBE_SELECT);
	latches.io_latch = field_after(rs, chip, CM2_ARRAY_CHIP_IO_LATCH) != 0;
	latches.io_from_pin = after->field[CM2_ARRAY_CHIP_IO_FROM_PIN] != 0;
	latches.edge = array_cycle_edge(rs->cycle,
	    array_step_section_latch(rs->step, CM2_ARRAY_SECTION_EDGE) != 0);
	extent = array_cube_latch(rs->step, chip,
	    (uint8_t)field_before(rs, chip, CM2_ARRAY_CHIP_WDR), &latches,
	    rs->writes, &value);
	if (extent != 0)
		plane_load(rs, chip, CM2_ARRAY_PLANE_CUBE_IN, value, extent);
}

/* A value of the router, read through action (array_step_part_value()). */
static uint16_t
router_value(ref_step_t *rs, const array_action_t *action,
    array_part_value_t what, uint32_t chip, uint32_t arg)
{
	return (array_step_part_value(rs->step, action,
	    CM2_ARRAY_PART_ROUTER, what, chip, arg));
}

/*
 * A write of both halves at the cycle's row loads the whole word, so the
 * chip's memory word is written from then on. The actions must declare
 * the write.
 */
static void
cover_memory_write(ref_step_t *rs, uint32_t chip)
{
	if (!rs->cycle->write.lo || !rs->cycle->write.hi)
		return;
	if ((rs->writes & ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_MEMORY)) == 0)
		array_fail(rs->step, "chip %u writes memory its actions do "
		    "not declare", chip);
	*coverage_of(rs->engine, chip, CM2_ARRAY_WRITTEN_MEMORY) = 1;
}

/* A forced parity error reaches every chip of the section. */
static void
raise_forced_parity_error(ref_step_t *rs, uint32_t chip)
{
	const array_action_t *force = rs->cycle->actions[ARRAY_TABLE_FORCE];

	if (force->errors != 0)
		(void)array_raise_error(rs->step, force,
		    ARRAY_ERROR_INSTRUCTION_PARITY, chip);
}

/*
 * The items whose every element in range the step's loads marked: a
 * plane's coverage holds its 16 processors in each chip, any other item's
 * the chip itself.
 */
static uint64_t
ref_covered(const void *opaque, const cm2_array_t *array,
    array_range_t range)
{
	const ref_engine_t *engine = opaque;
	uint64_t covered = 0;
	uint32_t first, end;

	array_range_chips(array, range, &first, &end);
	for (size_t item = 0; item < CM2_ARRAY_WRITTEN_COUNT; item++) {
		uint16_t full = array_written_kind((cm2_array_written_t)item) ==
		    CM2_ARRAY_ITEM_PLANE ? 0xffff : 1;
		bool every_chip = true;

		for (uint32_t chip = first; chip < end && every_chip; chip++)
			every_chip = engine->coverage[(size_t)chip *
			    CM2_ARRAY_WRITTEN_COUNT + item] == full;
		if (every_chip)
			covered |= ARRAY_ITEM_BIT(item);
	}
	return (covered);
}

/*
 * Store every written chip's lanes through the write funnel and make the
 * next state current.
 */
static void
ref_commit(void *opaque, array_step_t *step)
{
	ref_engine_t *engine = opaque;
	const cm2_array_t *array = step->array;

	ARRAY_FOREACH_CLOCKED(s, step->bundle->clocked) {
		const array_cycle_t *cycle;
		array_range_t range = array_section_range(array, s);
		uint32_t first, end;

		cycle = array_bundle_cycle(step->bundle, s);
		if (!cycle->write.lo && !cycle->write.hi)
			continue;
		array_range_chips(array, range, &first, &end);
		for (uint32_t chip = first; chip < end; chip++)
			memory_store(engine, step->array, chip,
			    array_cycle_memory_row(step,
			    cycle, chip), step->data[chip], step->check[chip],
			    cycle->write);
	}

	for (uint32_t chip = 0; chip < engine->chips; chip++) {
		uint16_t was = engine->current[chip].field[
		    CM2_ARRAY_CHIP_PARITY_P];
		uint16_t now = engine->next[chip].field[
		    CM2_ARRAY_CHIP_PARITY_P];

		if (was != now)
			engine->parity_chips = now != 0 ?
			    engine->parity_chips + 1 : engine->parity_chips - 1;
	}
	if (array_audit_open(step->array))
		audit_chips(engine, step->array);
	bcopy(engine->next, engine->current,
	    engine->chips * sizeof(ref_chip_t));
}

/*
 * The audit's comparison of the chips, reported before the commit
 * installs the next state: the first plane word it changes, in plane
 * order, else the first field word, in field order, as the packed engine
 * finds them, so both engines name the same kind.
 */
static void
audit_chips(const ref_engine_t *engine, cm2_array_t *array)
{
	cm2_array_item_t item = { .kind = CM2_ARRAY_ITEM_PLANE };

	for (int plane = 0; plane < CM2_ARRAY_PLANE_COUNT; plane++) {
		for (uint32_t chip = 0; chip < engine->chips; chip++) {
			uint16_t was = engine->current[chip].plane[plane];
			uint16_t now = engine->next[chip].plane[plane];

			if (was == now)
				continue;
			item.field = (uint32_t)plane;
			item.chip = chip;
			array_audit_changed(array, &item, was, now);
			return;
		}
	}
	item.kind = CM2_ARRAY_ITEM_CHIP;
	for (int field = 0; field < CM2_ARRAY_CHIP_ENGINE_FIELD_COUNT;
	    field++) {
		for (uint32_t chip = 0; chip < engine->chips; chip++) {
			uint16_t was = engine->current[chip].field[field];
			uint16_t now = engine->next[chip].field[field];

			if (was == now)
				continue;
			item.field = (uint32_t)field;
			item.chip = chip;
			array_audit_changed(array, &item, was, now);
			return;
		}
	}
}

/* Nothing to drop: begin_step rebuilds the next state from the current. */
static void
ref_discard(void *opaque CM2_UNUSED)
{
}

/*
 * A chip's stored word at a row: its data bits, and its check bits as
 * stored, which the engine keeps XORed with E(0), masked to the six
 * check bits.
 */
static void
ref_stored_word(const ref_engine_t *engine, uint32_t chip, uint32_t row,
    uint16_t *data, uint8_t *check)
{
	size_t index = (size_t)row * engine->chips + chip;

	*data = engine->data[index];
	*check = (uint8_t)((engine->check[index] ^ ECC_ZERO_CHECK) &
	    ECC_CHECK_MASK);
}

/* The stored words of chips first to end - 1, chip by chip. */
static void
ref_stored_words(const void *opaque, const array_step_t *step,
    const array_cycle_t *cycle, uint32_t first, uint32_t end,
    uint16_t *data, uint8_t *check)
{
	const ref_engine_t *engine = opaque;

	if (first > end || end > engine->chips)
		cm2_fatal("the stored words of chips %u to %u of %u", first,
		    end, engine->chips);
	for (uint32_t chip = first; chip < end; chip++)
		ref_stored_word(engine, chip, array_cycle_memory_row(step,
		    cycle, chip), &data[chip], &check[chip]);
}

static uint64_t
ref_read(const void *opaque, const cm2_array_item_t *item)
{
	const ref_engine_t *engine = opaque;
	uint16_t data;
	uint8_t check;

	switch (item->kind) {
	case CM2_ARRAY_ITEM_MEMORY:
		ref_stored_word(engine, item->chip, item->row, &data, &check);
		return (item->field == CM2_ARRAY_MEMORY_DATA ? data : check);
	case CM2_ARRAY_ITEM_PLANE:
		return (engine->current[item->chip].plane[item->field]);
	case CM2_ARRAY_ITEM_CHIP:
		return (engine->current[item->chip].field[item->field]);
	case CM2_ARRAY_ITEM_SECTION:
	case CM2_ARRAY_ITEM_WRITTEN:
	case CM2_ARRAY_ITEM_PIPELINE:
	case CM2_ARRAY_ITEM_COUNTER:
	case CM2_ARRAY_ITEM_KIND_COUNT:
		break;
	}
	cm2_fatal("the reference engine holds no element of kind %d",
	    (int)item->kind);
}

/*
 * Write one element through its writer: memory through the write funnel,
 * Parity-p through the counter of parity chips, pin-test-p refused at 1
 * as a RUG write refuses it. The caller checked indices, width and
 * writability.
 */
static cm2_status_t
ref_restore(void *opaque, const cm2_array_item_t *item, uint64_t value,
    cm2_error_t *error)
{
	ref_engine_t *engine = opaque;
	const array_write_t both = { .lo = true, .hi = true };
	ref_chip_t *state;
	uint16_t data;
	uint8_t check;

	switch (item->kind) {
	case CM2_ARRAY_ITEM_MEMORY:
		ref_stored_word(engine, item->chip, item->row, &data, &check);
		if (item->field == CM2_ARRAY_MEMORY_DATA)
			data = (uint16_t)value;
		else
			check = (uint8_t)value;
		memory_store(engine, NULL, item->chip, item->row, data, check,
		    both);
		return (CM2_OK);
	case CM2_ARRAY_ITEM_PLANE:
		engine->current[item->chip].plane[item->field] =
		    (uint16_t)value;
		return (CM2_OK);
	case CM2_ARRAY_ITEM_CHIP:
		state = &engine->current[item->chip];
		if (item->field == CM2_ARRAY_CHIP_PIN_TEST_P && value != 0)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "chip %u pin-test-p: 1 is refused as the stop "
			    "pin-test, a mode no source describes",
			    item->chip));
		if (item->field == CM2_ARRAY_CHIP_PARITY_P &&
		    state->field[item->field] != value)
			engine->parity_chips = value != 0 ?
			    engine->parity_chips + 1 : engine->parity_chips - 1;
		state->field[item->field] = (uint16_t)value;
		return (CM2_OK);
	case CM2_ARRAY_ITEM_SECTION:
	case CM2_ARRAY_ITEM_WRITTEN:
	case CM2_ARRAY_ITEM_PIPELINE:
	case CM2_ARRAY_ITEM_COUNTER:
	case CM2_ARRAY_ITEM_KIND_COUNT:
		break;
	}
	cm2_fatal("the reference engine holds no element of kind %d",
	    (int)item->kind);
}

static uint32_t
ref_parity_chips(const void *opaque)
{
	const ref_engine_t *engine = opaque;

	return (engine->parity_chips);
}

static bool
ref_errors_pending(const void *opaque, uint32_t s)
{
	const ref_engine_t *engine = opaque;
	uint32_t per_section = engine->chips / engine->params->sections;

	for (uint32_t chip = s * per_section; chip < (s + 1) * per_section;
	    chip++) {
		if (engine->current[chip].field[
		    CM2_ARRAY_CHIP_PENDING_CODES] != 0)
			return (true);
	}
	return (false);
}

static bool
ref_row_may_deviate(const void *opaque, uint32_t row)
{
	const ref_engine_t *engine = opaque;

	return ((engine->deviation_rows[row / 64] >> (row % 64) & 1) != 0);
}

static bool
ref_any_row_may_deviate(const void *opaque)
{
	const ref_engine_t *engine = opaque;

	return (engine->any_deviation_row);
}

/*
 * Everything the engine keeps for a row in the chips of range: the data,
 * the raw check bits and the row's may-deviate bit. Both regions are
 * committed in full, so every row is read directly.
 */
static bool
ref_rows_equal(const void *opaque, const cm2_array_t *array,
    array_range_t range, uint32_t row_a, uint32_t row_b)
{
	const ref_engine_t *engine = opaque;
	size_t a = (size_t)row_a * engine->chips;
	size_t b = (size_t)row_b * engine->chips;
	uint32_t first, end;

	if (row_a >= engine->rows || row_b >= engine->rows)
		cm2_fatal("rows %u and %u: the memory has %u", row_a, row_b,
		    engine->rows);
	if (ref_row_may_deviate(engine, row_a) !=
	    ref_row_may_deviate(engine, row_b))
		return (false);
	array_range_chips(array, range, &first, &end);
	for (uint32_t chip = first; chip < end; chip++) {
		if (engine->data[a + chip] != engine->data[b + chip] ||
		    engine->check[a + chip] != engine->check[b + chip])
			return (false);
	}
	return (true);
}

static bool
ref_rug_value(const void *opaque, uint32_t chip, uint8_t reg,
    bool selected, uint16_t *value)
{
	const ref_engine_t *engine = opaque;

	return (register_value(&engine->current[chip], reg, selected,
	    value));
}

/* The reference engine commits both memory regions in full at creation. */
static uint64_t
ref_pages_committed(const void *opaque)
{
	const ref_engine_t *engine = opaque;

	return ((engine->data_region.size + engine->check_region.size) /
	    cm2_vm_page_size());
}

const array_engine_ops_t ref_engine_ops = {
	.name = "reference",
	.host_bytes = ref_host_bytes,
	.create = ref_create,
	.destroy = ref_destroy,
	.begin_step = ref_begin_step,
	.drive = ref_drive,
	.receive = ref_receive,
	.step_alone = NULL,
	.covered = ref_covered,
	.commit = ref_commit,
	.discard = ref_discard,
	.stored_words = ref_stored_words,
	.read = ref_read,
	.restore = ref_restore,
	.parity_chips = ref_parity_chips,
	.errors_pending = ref_errors_pending,
	.row_may_deviate = ref_row_may_deviate,
	.any_row_may_deviate = ref_any_row_may_deviate,
	.rows_equal = ref_rows_equal,
	.rug_value = ref_rug_value,
	.pages_committed = ref_pages_committed,
};

/*
 * LOADA [BETA pp. 6-7, 16, 23]: ALU-CARRY from ALUC (the step driver's,
 * since it is section-wide), F from flag FLAGR, A and C from memory, the
 * I/O latch from the I/O pin, and with BSEL, B from cube-in, or on a
 * chip whose WDS is 19 from the router's route bus. The pin carries the
 * chip's I/O line before the step: the latch takes 1 where a board drives
 * the line high and 0 where a board drives it low or none drives it,
 * which io-from-pin notes (inference io-pin-released, recorded where the
 * latch is read). The line has no written bit, so its read records
 * nothing.
 */
static void
receive_loada(ref_step_t *rs, uint32_t chip)
{
	const array_loada_t *loada = &rs->cycle->u.loada;
	uint16_t line, word;

	word = chip_memory_load(rs, chip, opcode_entry(rs),
	    chip_parity_mode(rs, chip));
	plane_load(rs, chip, CM2_ARRAY_PLANE_F,
	    flag_read(rs, chip, loada->flagr), 0xffff);
	plane_load(rs, chip, CM2_ARRAY_PLANE_A, word, 0xffff);
	plane_load(rs, chip, CM2_ARRAY_PLANE_C, word, 0xffff);
	line = rs->engine->current[chip].field[CM2_ARRAY_CHIP_IO_LINE];
	field_load(rs, chip, CM2_ARRAY_CHIP_IO_LATCH,
	    line == ARRAY_IO_LINE_HIGH ? 1 : 0);
	rs->engine->next[chip].field[CM2_ARRAY_CHIP_IO_FROM_PIN] =
	    line == ARRAY_IO_LINE_RELEASED ? 1 : 0;
	if (loada->bsel) {
		if (field_before(rs, chip, CM2_ARRAY_CHIP_WDS) ==
		    CUBE_ROUTER_WIRES)
			word = router_value(rs, opcode_entry(rs),
			    ARRAY_VALUE_ROUTE_BUS, chip, 0);
		else
			word = plane_before(rs, chip, CM2_ARRAY_PLANE_CUBE_IN);
		plane_load(rs, chip, CM2_ARRAY_PLANE_B, word, 0xffff);
	}
}

/*
 * LOADB [BETA pp. 6, 8]: ALU-SUM from ALUS (the step driver's), COND from
 * flag COND XOR INV, B and R from memory.
 */
static void
receive_loadb(ref_step_t *rs, uint32_t chip)
{
	const array_loadb_t *loadb = &rs->cycle->u.loadb;
	uint16_t cond, word;

	word = chip_memory_load(rs, chip, opcode_entry(rs),
	    chip_parity_mode(rs, chip));
	cond = flag_read(rs, chip, loadb->cond);
	if (loadb->inv)
		cond = (uint16_t)~cond;
	plane_load(rs, chip, CM2_ARRAY_PLANE_COND, cond, 0xffff);
	plane_load(rs, chip, CM2_ARRAY_PLANE_B, word, 0xffff);
	plane_load(rs, chip, CM2_ARRAY_PLANE_R, word, 0xffff);
}

/*
 * STORE [BETA pp. 8, 16, 18]: where COND is 1, flag FLAGW takes the carry;
 * the global latch takes the NOR over the processors of COND AND carry,
 * as BETA's RUG map and TMC's 1991 chip test have it (manual 7.6); the
 * cube-select latch takes CUBE XOR cube-sel-xor. Flag 6 is REQUEST, which
 * takes R in every processor, whatever COND (inference request-write).
 * The edge latch is the step driver's. The lanes were driven in the
 * drive phase.
 */
static void
receive_store(ref_step_t *rs, uint32_t chip)
{
	const array_store_t *store = &rs->cycle->u.store;
	uint16_t carry, cond;

	carry = alu_outputs(
	    (uint8_t)array_step_section_latch(rs->step,
	    CM2_ARRAY_SECTION_ALU_CARRY),
	    plane_before(rs, chip, CM2_ARRAY_PLANE_A),
	    plane_before(rs, chip, CM2_ARRAY_PLANE_B),
	    plane_before(rs, chip, CM2_ARRAY_PLANE_F));
	cond = plane_before(rs, chip, CM2_ARRAY_PLANE_COND);

	switch (store->flagw) {
	case 0:
	case 1:
	case 2:
	case 3:
		plane_load(rs, chip,
		    (cm2_array_plane_t)(CM2_ARRAY_PLANE_FLAG0 + store->flagw),
		    carry, cond);
		break;
	case 4:
	case 5:
		/* Not writable: nothing (inference reserved-flag-write). */
		break;
	case 6:
		plane_load(rs, chip, CM2_ARRAY_PLANE_FLAG6,
		    plane_before(rs, chip, CM2_ARRAY_PLANE_R), 0xffff);
		array_record(rs->step, CM2_INFERENCE_REQUEST_WRITE,
		    CM2_ARRAY_NO_CHIP);
		break;
	case 7:
		/* The zero flag ignores writes [BETA p. 5]. */
		break;
	}
	field_load(rs, chip, CM2_ARRAY_CHIP_GLOBAL_LATCH,
	    (cond & carry) == 0 ? 1 : 0);
	field_load(rs, chip, CM2_ARRAY_CHIP_CUBE_SELECT,
	    array_store_cube_select(rs->cycle, field_before(rs, chip,
	    CM2_ARRAY_CHIP_CUBE_SEL_XOR)));
}

/*
 * READ [BETA pp. 8, 21, 29]: every chip latches whether it is selected;
 * the selected chip checks the row in Parity-p's mode, raising its errors,
 * and has driven the corrected word onto the instruction bus.
 */
static void
receive_read(ref_step_t *rs, uint32_t chip)
{
	bool selected = chip_selected(rs, chip);

	field_load(rs, chip, CM2_ARRAY_CHIP_CS_LATCH, selected ? 1 : 0);
	if (selected)
		(void)chip_memory_load(rs, chip, opcode_entry(rs),
		    field_before(rs, chip, CM2_ARRAY_CHIP_PARITY_P) != 0);
}

/*
 * LOADI [BETA pp. 6, 8-9, 11-12]: A from INSTR, processor p from bit p
 * (inference loadi-bit-order); C from the row, checked in Parity-p's mode
 * (inference memory-check-in-loadi); ALU-SUM with 0xF0 (the step
 * driver's); COND with ones on the selected chip and zeros elsewhere; the
 * CS latch.
 */
static void
receive_loadi(ref_step_t *rs, uint32_t chip)
{
	bool selected = chip_selected(rs, chip);
	uint16_t word;

	word = chip_memory_load(rs, chip, opcode_entry(rs),
	    field_before(rs, chip, CM2_ARRAY_CHIP_PARITY_P) != 0);
	plane_load(rs, chip, CM2_ARRAY_PLANE_A, rs->cycle->u.loadi_data,
	    0xffff);
	plane_load(rs, chip, CM2_ARRAY_PLANE_C, word, 0xffff);
	plane_load(rs, chip, CM2_ARRAY_PLANE_COND, selected ? 0xffff : 0,
	    0xffff);
	field_load(rs, chip, CM2_ARRAY_CHIP_CS_LATCH, selected ? 1 : 0);
}

/*
 * The RUG operations [BETA pp. 6, 9-12]. Every one latches CS. A write
 * moves A or C into the register and loads the other latch from memory;
 * a read loads A or C from the register and COND with 0 (RUG-R-A) or 1
 * (RUG-R-C), the lanes having been driven with the other latch through
 * the flipper. Each reads the state before the cycle, which the RUG
 * pipelines of BETA p. 11 rely on. RUG-NEWS loads R and cube-in from
 * memory, RUG-CUBE cube-in; operation 6 does nothing more (inference
 * rug-reserved-no-op).
 */
static void
receive_rug(ref_step_t *rs, uint32_t chip)
{
	const array_rug_t *rug = &rs->cycle->u.rug;
	bool parity_mode;
	uint16_t word;

	field_load(rs, chip, CM2_ARRAY_CHIP_CS_LATCH,
	    chip_selected(rs, chip) ? 1 : 0);

	switch (rug->op) {
	case ARRAY_RUG_W_C:
		register_write(rs, chip, rug->reg,
		    plane_before(rs, chip, CM2_ARRAY_PLANE_C));
		parity_mode = chip_parity_mode(rs, chip);
		word = chip_memory_load(rs, chip, opcode_entry(rs),
		    parity_mode);
		plane_load(rs, chip, CM2_ARRAY_PLANE_A, word, 0xffff);
		break;
	case ARRAY_RUG_W_A:
		register_write(rs, chip, rug->reg,
		    plane_before(rs, chip, CM2_ARRAY_PLANE_A));
		parity_mode = chip_parity_mode(rs, chip);
		word = chip_memory_load(rs, chip, opcode_entry(rs),
		    parity_mode);
		plane_load(rs, chip, CM2_ARRAY_PLANE_C, word, 0xffff);
		break;
	case ARRAY_RUG_R_C:
		plane_load(rs, chip, CM2_ARRAY_PLANE_C,
		    register_read(rs, chip, rug->reg), 0xffff);
		plane_load(rs, chip, CM2_ARRAY_PLANE_COND, 0xffff, 0xffff);
		break;
	case ARRAY_RUG_R_A:
		plane_load(rs, chip, CM2_ARRAY_PLANE_A,
		    register_read(rs, chip, rug->reg), 0xffff);
		plane_load(rs, chip, CM2_ARRAY_PLANE_COND, 0, 0xffff);
		break;
	case ARRAY_RUG_NEWS:
		word = chip_memory_load(rs, chip, opcode_entry(rs),
		    chip_parity_mode(rs, chip));
		plane_load(rs, chip, CM2_ARRAY_PLANE_R, word, 0xffff);
		plane_load(rs, chip, CM2_ARRAY_PLANE_CUBE_IN, word, 0xffff);
		break;
	case ARRAY_RUG_CUBE:
		word = chip_memory_load(rs, chip, opcode_entry(rs),
		    chip_parity_mode(rs, chip));
		plane_load(rs, chip, CM2_ARRAY_PLANE_CUBE_IN, word, 0xffff);
		break;
	case ARRAY_RUG_RESERVED_6:
		break;
	case ARRAY_RUG_RESERVED_4:
	case ARRAY_RUG_OP_COUNT:
		cm2_fatal("RUG operation %d reached a chip", (int)rug->op);
	}
}

/*
 * The inferences the decoded cycle alone decides, recorded once per range
 * and naming no chip, so that the record is the same whichever range
 * records it.
 */
static void
record_cycle_inferences(ref_step_t *rs)
{
	const array_cycle_t *cycle = rs->cycle;
	const uint64_t memory = ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_MEMORY);

	if (cycle->mbz_set != 0)
		array_record(rs->step, CM2_INFERENCE_INSTR_UNUSED_BITS_IGNORED,
		    CM2_ARRAY_NO_CHIP);
	if (cycle->row_aliased && ((rs->reads | rs->writes) & memory) != 0)
		array_record(rs->step, CM2_INFERENCE_MEMORY_ADDRESS_ALIAS,
		    CM2_ARRAY_NO_CHIP);
	if (cycle->op == ARRAY_OP_LOADI && cycle->u.loadi_data != 0 &&
	    cycle->u.loadi_data != 0xffff)
		array_record(rs->step, CM2_INFERENCE_LOADI_BIT_ORDER,
		    CM2_ARRAY_NO_CHIP);
	if (cycle->write.lo != cycle->write.hi)
		array_record(rs->step, CM2_INFERENCE_PARTIAL_WRITE,
		    CM2_ARRAY_NO_CHIP);
	if (cycle->op == ARRAY_OP_ROUTE &&
	    (cycle->write.lo || cycle->write.hi))
		array_record(rs->step, CM2_INFERENCE_ROUTE_CHECK_LANES,
		    CM2_ARRAY_NO_CHIP);
	if (cycle->op == ARRAY_OP_ROUTE)
		array_record(rs->step, CM2_INFERENCE_ROUTE_MEMORY_CHECK,
		    CM2_ARRAY_NO_CHIP);
	array_cube_record_cycle(rs->step);
	if (cycle->op == ARRAY_OP_RUG &&
	    cycle->u.rug.op == ARRAY_RUG_RESERVED_6)
		array_record(rs->step, CM2_INFERENCE_RUG_RESERVED_NO_OP,
		    CM2_ARRAY_NO_CHIP);
	if (array_store_writes_reserved_flag(cycle))
		array_record(rs->step, CM2_INFERENCE_RESERVED_FLAG_WRITE,
		    CM2_ARRAY_NO_CHIP);
	if (cycle->actions[ARRAY_TABLE_FORCE]->errors != 0 &&
	    rs->writes != 0)
		array_record(rs->step, CM2_INFERENCE_PARITY_ERROR_EXECUTES,
		    CM2_ARRAY_NO_CHIP);

	/*
	 * A READ and a RUG read of the status register take the section's
	 * selection when they execute.
	 */
	if (cycle->op == ARRAY_OP_READ || (cycle->op == ARRAY_OP_RUG &&
	    (cycle->u.rug.op == ARRAY_RUG_R_A ||
	    cycle->u.rug.op == ARRAY_RUG_R_C) &&
	    cycle->u.rug.reg == RUG_REG_STATUS)) {
		array_record_selection(rs->step, rs->selection->kind,
		    array_step_selection_same_word(rs->step),
		    rs->selection->kind == ARRAY_SELECT_CHIP ?
		    rs->selection->index : CM2_ARRAY_NO_CHIP);
	}
}

/*
 * A chip records the errors the previous bundle raised on it in this
 * step: the code and syndrome fields of the error register take them,
 * unless the previous bundle or this one reads or writes register 19
 * [BETA pp. 14, 21]. The recording is no action's load, so it goes past
 * the checked accessors and sets no written bit. This bundle's opcode
 * does not matter (inference pending-error-any-opcode), and every
 * recorded error loads the syndrome (inference error-register-contents).
 */
static void
record_pending_error(ref_step_t *rs, uint32_t chip)
{
	const ref_chip_t *before = &rs->engine->current[chip];
	ref_chip_t *after = &rs->engine->next[chip];
	uint16_t codes = before->field[CM2_ARRAY_CHIP_PENDING_CODES];
	unsigned int raised = 0;

	if (codes == 0)
		return;
	if (rs->cycle->op == ARRAY_OP_NOP || (rs->cycle->op ==
	    ARRAY_OP_READ && !chip_selected(rs, chip)))
		array_record(rs->step, CM2_INFERENCE_PENDING_ERROR_ANY_OPCODE,
		    chip);
	if (writes_error_register(rs->cycle))
		array_record(rs->step, CM2_INFERENCE_ERROR_PIN_ENABLES, chip);
	if (before->field[CM2_ARRAY_CHIP_PENDING_SUPPRESS] != 0 ||
	    references_error_register(rs->cycle))
		return;

	after->field[CM2_ARRAY_CHIP_ERROR_CODE] = codes;
	after->field[CM2_ARRAY_CHIP_SYNDROME] =
	    before->field[CM2_ARRAY_CHIP_PENDING_SYNDROME];
	for (uint16_t rest = codes; rest != 0; rest &= (uint16_t)(rest - 1))
		raised++;
	if ((codes & ARRAY_ERROR_MEMORY_CHECKS) == 0 || raised > 1)
		array_record(rs->step, CM2_INFERENCE_ERROR_REGISTER_CONTENTS,
		    chip);
}

/*
 * Settle this step's errors on a chip: they become the chip's pending
 * error, recorded in the next step, and drive its error pin, which the
 * sequencer sees as this bundle's error line. The pin is asserted when
 * Error-Enable is set and a code other than 3 was raised, or code 3 with
 * Signal-All-Errors set [BETA pp. 14, 21-22], with both enables as they
 * stand after this step (inference error-pin-enables).
 */
static void
finish_errors(ref_step_t *rs, uint32_t chip)
{
	ref_chip_t *after = &rs->engine->next[chip];
	uint8_t codes = array_step_error_codes(rs->step, chip);
	uint8_t corrected = ARRAY_ERROR_BIT(ARRAY_ERROR_CORRECTED);

	after->field[CM2_ARRAY_CHIP_PENDING_CODES] = codes;
	after->field[CM2_ARRAY_CHIP_PENDING_SYNDROME] =
	    rs->engine->syndrome[chip];
	after->field[CM2_ARRAY_CHIP_PENDING_SUPPRESS] =
	    references_error_register(rs->cycle) ? 1 : 0;
	if (codes == 0)
		return;

	if (writes_error_register(rs->cycle))
		array_record(rs->step, CM2_INFERENCE_ERROR_PIN_ENABLES, chip);
	if (field_after(rs, chip, CM2_ARRAY_CHIP_ERROR_ENABLE) == 0)
		return;
	if ((codes & ~corrected) != 0 || field_after(rs, chip,
	    CM2_ARRAY_CHIP_SIGNAL_ALL_ERRORS) != 0)
		array_step_error_pin(rs->step, chip);
}

/*
 * What a chip receives when it loads from memory: the resolved lanes,
 * checked in the given mode [BETA pp. 21-22]. Each error code the check
 * raises is raised through check, the action that declares the memory
 * checks: the opcode's entry, or in a READ the selected chip's entry.
 */
static uint16_t
chip_memory_load(ref_step_t *rs, uint32_t chip, const array_action_t *check,
    bool parity_mode)
{
	uint32_t lanes = array_step_lanes(rs->step, chip);
	ecc_read_t read;

	read = ecc_check_read((uint16_t)lanes, (uint8_t)(lanes >> 16),
	    parity_mode);
	rs->engine->syndrome[chip] = read.syndrome;
	for (int code = 0; code < ARRAY_ERROR_CODE_COUNT; code++) {
		if ((read.errors & ARRAY_ERROR_BIT(code)) != 0)
			(void)array_raise_error(rs->step, check,
			    (array_error_code_t)code, chip);
	}

	if ((read.errors & ARRAY_ERROR_BIT(ARRAY_ERROR_UNCORRECTABLE)) != 0)
		array_record(rs->step, CM2_INFERENCE_UNCORRECTABLE_SYNDROME,
		    chip);
	if (read.errors != 0 && rs->cycle->op == ARRAY_OP_LOADI)
		array_record(rs->step, CM2_INFERENCE_MEMORY_CHECK_IN_LOADI,
		    chip);
	if (read.corrected && rs->cycle->op == ARRAY_OP_READ)
		array_record(rs->step, CM2_INFERENCE_READ_DATA_CORRECTED,
		    chip);
	return (read.data);
}

/*
 * The memory port runs in parity mode when the opcode's PMODE bit is set,
 * when the chip's Parity-p is set, or in ROUTE [BETA pp. 7-9, 16, 21].
 */
static bool
chip_parity_mode(ref_step_t *rs, uint32_t chip)
{
	if (rs->cycle->pmode || rs->cycle->op == ARRAY_OP_ROUTE)
		return (true);
	return (field_before(rs, chip, CM2_ARRAY_CHIP_PARITY_P) != 0);
}

/*
 * A flag's value for LOADA or LOADB [BETA p. 5]: flags 0-3 are planes, 7
 * reads 0. Flags 4 and 5 stop at decode. Flag 6 is the router's value
 * from REQUEST (design-router.md 6.6).
 */
static uint16_t
flag_read(ref_step_t *rs, uint32_t chip, uint8_t flag)
{
	if (flag <= 3)
		return (plane_before(rs, chip,
		    (cm2_array_plane_t)(CM2_ARRAY_PLANE_FLAG0 + flag)));
	if (flag == 6)
		return (router_value(rs,
		    rs->cycle->actions[ARRAY_TABLE_FLAG_READ],
		    ARRAY_VALUE_FLAG6, chip, 0));
	return (0);
}

/*
 * The 16 values a chip's STORE drives onto its data lanes: each
 * processor's sum, from A, B and F through its section's ALU-SUM table,
 * permuted by the flipper; then, lane by lane, the permuted sum where the
 * processor's COND is 1 and its C latch where it is 0 [BETA pp. 8, 19].
 */
static uint16_t
store_lanes(ref_step_t *rs, uint32_t chip)
{
	uint16_t sum, flipped, cond;

	sum = alu_outputs(
	    (uint8_t)array_step_section_latch(rs->step,
	    CM2_ARRAY_SECTION_ALU_SUM),
	    plane_before(rs, chip, CM2_ARRAY_PLANE_A),
	    plane_before(rs, chip, CM2_ARRAY_PLANE_B),
	    plane_before(rs, chip, CM2_ARRAY_PLANE_F));
	flipped = flip_apply(field_before(rs, chip, CM2_ARRAY_CHIP_FLIP0),
	    field_before(rs, chip, CM2_ARRAY_CHIP_FLIP1), sum);
	cond = plane_before(rs, chip, CM2_ARRAY_PLANE_COND);
	return ((uint16_t)((flipped & cond) |
	    (plane_before(rs, chip, CM2_ARRAY_PLANE_C) & ~cond)));
}

/* RUG-R-C drives flip(A), RUG-R-A flip(C) [BETA pp. 9, 12]. */
static uint16_t
rug_read_lanes(ref_step_t *rs, uint32_t chip)
{
	cm2_array_plane_t driven = rs->cycle->u.rug.op == ARRAY_RUG_R_C ?
	    CM2_ARRAY_PLANE_A : CM2_ARRAY_PLANE_C;

	return (flip_apply(field_before(rs, chip, CM2_ARRAY_CHIP_FLIP0),
	    field_before(rs, chip, CM2_ARRAY_CHIP_FLIP1),
	    plane_before(rs, chip, driven)));
}

/*
 * Each processor's output of an 8-bit truth table: bit n of the table is
 * the output for n = 4A + 2B + F [BETA pp. 4-5], so the shift is at most
 * 7.
 */
static uint16_t
alu_outputs(uint8_t table, uint16_t a, uint16_t b, uint16_t f)
{
	uint16_t outputs = 0;

	for (unsigned int p = 0; p < 16; p++) {
		unsigned int n = 4 * ((a >> p) & 1U) + 2 * ((b >> p) & 1U) +
		    ((f >> p) & 1U);

		outputs = (uint16_t)(outputs | (((table >> n) & 1U) << p));
	}
	return (outputs);
}

/*
 * A RUG read of a register into the chip [BETA pp. 14-18]. The value is
 * the RUG map's packing of the register's fields; the reads it makes are
 * checked against the declarations first. A router register's value is
 * the router's; cube-out reads the router's wire output on a chip whose
 * WDS is 19 (inference cube-out-register) and stops on any other.
 */
static uint16_t
register_read(ref_step_t *rs, uint32_t chip, uint8_t reg)
{
	const rug_register_t *map = &rug_registers[reg];
	const array_action_t *entry = rs->cycle->actions[ARRAY_TABLE_RUG_REG];
	bool selected = chip_selected(rs, chip);
	uint16_t value;

	if (map->owner == RUG_OWNER_ROUTER)
		return (router_value(rs, entry, ARRAY_VALUE_RUG, chip, reg));
	if (reg == RUG_REG_CUBE_OUT) {
		if (field_before(rs, chip, CM2_ARRAY_CHIP_WDS) !=
		    CUBE_ROUTER_WIRES) {
			array_raise(rs->step, entry,
			    ARRAY_STOP_UNKNOWN_RUG_READ, chip);
			return (0);
		}
		array_record(rs->step, CM2_INFERENCE_CUBE_OUT_REGISTER, chip);
		return (router_value(rs, entry, ARRAY_VALUE_WIRE_OUT, chip, 0));
	}
	for (size_t f = 0; f < map->field_count; f++) {
		cm2_array_chip_field_t element = map->fields[f].element;

		if (element != CM2_ARRAY_CHIP_SERIAL_NUMBER)
			(void)field_before(rs, chip, element);
	}

	switch (reg) {
	case RUG_REG_STATUS:
		if (selected != (field_before(rs, chip,
		    CM2_ARRAY_CHIP_CS_LATCH) != 0))
			array_record(rs->step, CM2_INFERENCE_STATUS_CS_SENSE,
			    chip);
		if (rs->engine->current[chip].field[
		    CM2_ARRAY_CHIP_IO_FROM_PIN] != 0)
			array_record(rs->step, CM2_INFERENCE_IO_PIN_RELEASED,
			    chip);
		array_record(rs->step, CM2_INFERENCE_RUG_UNUSED_BITS, chip);
		break;
	case RUG_REG_CUBE_CONTROL:
		array_record(rs->step, CM2_INFERENCE_RUG_UNUSED_BITS, chip);
		break;
	case RUG_REG_CUBE_IN:
		(void)plane_before(rs, chip, CM2_ARRAY_PLANE_CUBE_IN);
		break;
	case RUG_REG_REQUEST:
		(void)plane_before(rs, chip, CM2_ARRAY_PLANE_FLAG6);
		break;
	case RUG_REG_SPREAD:
		(void)field_before(rs, chip, CM2_ARRAY_CHIP_GLOBAL_LATCH);
		break;
	case RUG_REG_ILLEGAL:
		(void)array_raise_error(rs->step, entry,
		    ARRAY_ERROR_ILLEGAL_RUG, chip);
		array_record(rs->step, CM2_INFERENCE_ILLEGAL_RUG_READ, chip);
		break;
	default:
		break;
	}

	if (!register_value(&rs->engine->current[chip], reg, selected, &value))
		cm2_fatal("RUG register %u has no value a read returns", reg);
	return (value);
}

/*
 * The value a RUG read of a chip-owned register returns from a chip's
 * state, with the chip selected or not; false for a register whose value
 * is not the chip's (a router register, cube-out). Fields pack from bit 0
 * in the RUG map's order and unused bits read 0 (inference
 * rug-unused-bits); the cs field reads the selection (inference
 * status-cs-sense) and the serial number the chip's kind. Request reads
 * the flag-6 plane, cube-in its plane; spread reads NOT the global latch
 * in all 16 bits; register 30 and the sink read 0 [BETA pp. 16-18].
 */
static bool
register_value(const ref_chip_t *state, uint8_t reg, bool selected,
    uint16_t *value)
{
	const rug_register_t *map = &rug_registers[reg];
	uint16_t packed = 0;

	if (map->owner == RUG_OWNER_ROUTER || reg == RUG_REG_CUBE_OUT)
		return (false);
	for (size_t f = 0; f < map->field_count; f++) {
		const rug_field_t *field = &map->fields[f];
		uint16_t element = state->field[field->element];

		if (field->element == CM2_ARRAY_CHIP_CS_LATCH)
			element = selected ? 1 : 0;
		element &= (uint16_t)((1U << field->width) - 1);
		packed = (uint16_t)(packed | element << field->low_bit);
	}
	if (reg == RUG_REG_CUBE_IN)
		packed = state->plane[CM2_ARRAY_PLANE_CUBE_IN];
	if (reg == RUG_REG_REQUEST)
		packed = state->plane[CM2_ARRAY_PLANE_FLAG6];
	if (reg == RUG_REG_SPREAD)
		packed = state->field[CM2_ARRAY_CHIP_GLOBAL_LATCH] != 0 ? 0 :
		    0xffff;
	*value = packed;
	return (true);
}

/*
 * A RUG write of a register [BETA pp. 14-18]: a chip register's writable
 * fields take their bits of the value, following the 1991 write mask
 * (rug.c). A write of the status register that sets pin-test-p stops; one
 * that changes the input or global latch rests on inference
 * rug-spy-writable, and an input latch written this way no longer holds a
 * value from the pin. A write of request loads the flag-6 plane. A write
 * of register 30 raises the illegal-RUG error. A router register's write
 * is the router's: an unmodeled router skips it, a modeled one makes it
 * in its own receive.
 */
static void
register_write(ref_step_t *rs, uint32_t chip, uint8_t reg, uint16_t value)
{
	const rug_register_t *map = &rug_registers[reg];
	const array_action_t *entry = rs->cycle->actions[ARRAY_TABLE_RUG_REG];

	if (map->owner == RUG_OWNER_ROUTER)
		return;
	if (reg == RUG_REG_ILLEGAL) {
		(void)array_raise_error(rs->step, entry,
		    ARRAY_ERROR_ILLEGAL_RUG, chip);
		return;
	}
	if (reg == RUG_REG_REQUEST) {
		plane_load(rs, chip, CM2_ARRAY_PLANE_FLAG6, value, 0xffff);
		return;
	}
	for (size_t f = 0; f < map->field_count; f++) {
		const rug_field_t *field = &map->fields[f];
		uint16_t bits = (uint16_t)((value >> field->low_bit) &
		    ((1U << field->width) - 1));

		if (!field->writable)
			continue;
		if (field->element == CM2_ARRAY_CHIP_PIN_TEST_P && bits != 0) {
			array_raise(rs->step, entry, ARRAY_STOP_PIN_TEST, chip);
			continue;
		}
		if (reg == RUG_REG_STATUS &&
		    (field->element == CM2_ARRAY_CHIP_IO_LATCH ||
		    field->element == CM2_ARRAY_CHIP_GLOBAL_LATCH) &&
		    rs->engine->current[chip].field[field->element] != bits)
			array_record(rs->step, CM2_INFERENCE_RUG_SPY_WRITABLE,
			    chip);
		field_load(rs, chip, field->element, bits);
		if (field->element == CM2_ARRAY_CHIP_IO_LATCH)
			rs->engine->next[chip].field[
			    CM2_ARRAY_CHIP_IO_FROM_PIN] = 0;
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

/* The cycle's opcode entry, which declares the memory checks of its loads. */
static const array_action_t *
opcode_entry(const ref_step_t *rs)
{
	return (rs->cycle->actions[ARRAY_TABLE_OPCODE]);
}

static bool
chip_selected(const ref_step_t *rs, uint32_t chip)
{
	return (rs->selection->kind == ARRAY_SELECT_CHIP &&
	    rs->selection->index == chip);
}

static void
ref_step_begin(ref_step_t *rs, ref_engine_t *engine, array_step_t *step)
{
	rs->engine = engine;
	rs->step = step;
	rs->cycle = step->cycle;
	rs->section = step->section;
	rs->selection = &step->cycle->selection[step->section];
	array_section_actions(rs->cycle, rs->section, &rs->reads,
	    &rs->writes);
}

static cm2_array_written_t
plane_item(cm2_array_plane_t plane)
{
	return ((cm2_array_written_t)((int)CM2_ARRAY_WRITTEN_A + (int)plane));
}

/*
 * The per-chip elements with a written bit are numbered as their items;
 * the pending error, the serial number and the source field have
 * none.
 */
static cm2_array_written_t
field_item(cm2_array_chip_field_t field)
{
	if (field > CM2_ARRAY_CHIP_CUBE_SEL_XOR)
		cm2_fatal("chip field %d has no written item", (int)field);
	return ((cm2_array_written_t)((int)CM2_ARRAY_WRITTEN_CS_LATCH +
	    (int)field));
}

_Static_assert(CM2_ARRAY_WRITTEN_FLAG6 - CM2_ARRAY_WRITTEN_A ==
    CM2_ARRAY_PLANE_FLAG6 - CM2_ARRAY_PLANE_A,
    "planes and their items are numbered alike");
_Static_assert(CM2_ARRAY_WRITTEN_CUBE_SEL_XOR - CM2_ARRAY_WRITTEN_CS_LATCH ==
    CM2_ARRAY_CHIP_CUBE_SEL_XOR - CM2_ARRAY_CHIP_CS_LATCH,
    "per-chip elements and their items are numbered alike");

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

static uint16_t *
coverage_of(ref_engine_t *engine, uint32_t chip, cm2_array_written_t item)
{
	return (&engine->coverage[(size_t)chip * CM2_ARRAY_WRITTEN_COUNT +
	    item]);
}

static uint16_t
plane_before(ref_step_t *rs, uint32_t chip, cm2_array_plane_t plane)
{
	if ((rs->reads & ARRAY_ITEM_BIT(plane_item(plane))) == 0)
		array_fail(rs->step, "chip %u reads plane %s, which its "
		    "actions do not declare", chip,
		    cm2_array_field_info(CM2_ARRAY_ITEM_PLANE, plane)->name);
	return (rs->engine->current[chip].plane[plane]);
}

/* Load the processors of extent; the rest keep their next value. */
static void
plane_load(ref_step_t *rs, uint32_t chip, cm2_array_plane_t plane,
    uint16_t value, uint16_t extent)
{
	cm2_array_written_t item = plane_item(plane);
	uint16_t *covered = coverage_of(rs->engine, chip, item);
	uint16_t *next = &rs->engine->next[chip].plane[plane];

	if ((rs->writes & ARRAY_ITEM_BIT(item)) == 0)
		array_fail(rs->step, "chip %u loads plane %s, which its "
		    "actions do not declare", chip,
		    cm2_array_field_info(CM2_ARRAY_ITEM_PLANE, plane)->name);
	if ((*covered & extent) != 0)
		array_fail(rs->step, "chip %u loads plane %s twice in one "
		    "step", chip,
		    cm2_array_field_info(CM2_ARRAY_ITEM_PLANE, plane)->name);
	*next = (uint16_t)((*next & ~extent) | (value & extent));
	*covered |= extent;
}

static uint16_t
field_before(ref_step_t *rs, uint32_t chip, cm2_array_chip_field_t field)
{
	if (field <= CM2_ARRAY_CHIP_CUBE_SEL_XOR &&
	    (rs->reads & ARRAY_ITEM_BIT(field_item(field))) == 0)
		array_fail(rs->step, "chip %u reads %s, which its actions do "
		    "not declare", chip,
		    cm2_array_field_info(CM2_ARRAY_ITEM_CHIP, field)->name);
	return (rs->engine->current[chip].field[field]);
}

/*
 * A field as this step leaves it; the error pin reads its enables so. The
 * cycle declares the field in its reads, or loads it itself in its writes.
 */
static uint16_t
field_after(ref_step_t *rs, uint32_t chip, cm2_array_chip_field_t field)
{
	if (((rs->reads | rs->writes) & ARRAY_ITEM_BIT(field_item(field))) == 0)
		array_fail(rs->step, "chip %u reads %s, which its actions do "
		    "not declare", chip,
		    cm2_array_field_info(CM2_ARRAY_ITEM_CHIP, field)->name);
	return (rs->engine->next[chip].field[field]);
}

static void
field_load(ref_step_t *rs, uint32_t chip, cm2_array_chip_field_t field,
    uint16_t value)
{
	cm2_array_written_t item = field_item(field);
	uint16_t *covered = coverage_of(rs->engine, chip, item);

	if ((rs->writes & ARRAY_ITEM_BIT(item)) == 0)
		array_fail(rs->step, "chip %u loads %s, which its actions do "
		    "not declare", chip,
		    cm2_array_field_info(CM2_ARRAY_ITEM_CHIP, field)->name);
	if (*covered != 0)
		array_fail(rs->step, "chip %u loads %s twice in one step",
		    chip,
		    cm2_array_field_info(CM2_ARRAY_ITEM_CHIP, field)->name);
	rs->engine->next[chip].field[field] = value & field_mask(field);
	*covered = 1;
}

/*
 * The write funnel, the only writer of memory: the written halves take
 * the given data lanes, the other halves keep the stored data, and the
 * check bits take the given check lanes whole. The stored check bits are
 * kept XOR E(0). A stored word whose check bits are not its ECC-mode check
 * bits marks its row as deviating, which the error mark reads; the mark
 * is never cleared, so it may be wider than the truth, never narrower.
 * While audited has an audit window open, a word whose data or stored
 * check bits differ from the word it replaces is reported to it; a
 * restore passes NULL, since it closes any window itself.
 */
static void
memory_store(ref_engine_t *engine, cm2_array_t *audited, uint32_t chip,
    uint32_t row, uint16_t data, uint8_t check, array_write_t write)
{
	size_t index = (size_t)row * engine->chips + chip;
	uint16_t written = (uint16_t)((write.lo ? 0x00ff : 0) |
	    (write.hi ? 0xff00 : 0));
	uint16_t stored_data;
	uint8_t stored_check;

	stored_data = (uint16_t)((engine->data[index] & ~written) |
	    (data & written));
	stored_check = (uint8_t)(check & ECC_CHECK_MASK);
	if (audited != NULL && array_audit_open(audited)) {
		uint8_t replaced_check =
		    (uint8_t)(engine->check[index] ^ ECC_ZERO_CHECK);
		cm2_array_item_t item = {
			.kind = CM2_ARRAY_ITEM_MEMORY,
			.chip = chip,
			.row = row,
		};

		if (engine->data[index] != stored_data) {
			item.field = CM2_ARRAY_MEMORY_DATA;
			array_audit_changed(audited, &item, engine->data[index],
			    stored_data);
		} else if (replaced_check != stored_check) {
			item.field = CM2_ARRAY_MEMORY_CHECK;
			array_audit_changed(audited, &item, replaced_check,
			    stored_check);
		}
	}
	engine->data[index] = stored_data;
	engine->check[index] = (uint8_t)(stored_check ^ ECC_ZERO_CHECK);
	if (stored_check != ecc_check_bits(stored_data))
		mark_row_may_deviate(engine, row);
}

/*
 * Set row's may-deviate bit and the engine's flag that some row may
 * deviate: the one writer of both. Neither is ever cleared, so the bits
 * cover every row that holds a deviating word.
 */
static void
mark_row_may_deviate(ref_engine_t *engine, uint32_t row)
{
	engine->deviation_rows[row / 64] |= UINT64_C(1) << (row % 64);
	engine->any_deviation_row = true;
}

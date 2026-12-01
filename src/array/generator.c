/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The differential generator (generator.h): random machine shapes, their
 * initial states and their bundle streams, all from one seed, and the
 * comparison of two machines that ran a stream. Each machine models the
 * router and the cube wires (design-router.md 7.2).
 *
 * A bundle is made in three stages. Each section's record is drawn legal:
 * any opcode, any value of each of its INSTR fields but the reserved
 * ones, write enables only where the cycle drives its lanes.
 * In a machine of several sections, now and then each field is taken
 * from another section's draw with even odds, which can pair an opcode
 * with another's INSTR or write enables, and the records are made legal
 * again. Now and then the first section of a partition group takes a
 * cube code and the group's other sections codes that keep every cube
 * wire to one driver (draw_cube_controls()). Every chip's cube-control
 * register holds legal Which-Dims values from the start, and the stream
 * writes it only with legal ones, so every stream, a legal one too,
 * sends and latches on the cube wires, the router's wire outputs among
 * them. Then, in a stream that is not legal, one illegal value is put
 * into one record now and then: a reserved field value, a field of an
 * unmodeled part, a cube control, under which the chips send and latch by
 * whatever Which-Dims values their registers hold, a ROUTE with any
 * fields, a write nothing drives, a RUG access of any register, a MADDR
 * beyond the memory, a board register the matrix boards' bounded model
 * does not cover. Every stream keeps its drawn ROUTEs from stopping
 * (keep_routes_legal()): once a RUG write of register 23 may have
 * turned a router backward, every ROUTE takes the fields a backward
 * ROUTE allows. So most bundles execute, every stop is reached, and a
 * stream runs a few hundred to a few thousand bundles before it stops.
 *
 * Last, the bundle's clocked mask and its records' inference masks are
 * drawn. In a machine of several sections one bundle in four clocks a
 * random nonempty set of sections, the others all of them; the records
 * of the sections outside the mask are zero, as a producer leaves them
 * (design-array.md 5.1). A RUG write keeps the mask of the record that
 * set it up, and every bundle of a period shares one mask, as
 * cm2_array_repeat() requires. Each clocked record now and then marks
 * random bits of provenance, inferred and seq_marks, so the recording of
 * the masks is compared between the engines like any other result.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/budget.h>
#include <cm2/bundle.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/inference.h>

#include "array/array_impl.h"
#include "array/array_tables.h"
#include "array/array_types.h"
#include "array/board.h"
#include "array/generator.h"
#include "array/testprog_impl.h"
#include "core/internal.h"

/* The router's registers (design-router.md 5.4), which some address. */
static const uint8_t	router_registers[] = {
	0, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 20, 23, 24, 25,
	28,
};

/*
 * The registers the chips own, which most RUG cycles address. A legal
 * stream writes the cube-control register only through a LOADI of a
 * legal value and the write of A that follows it (gen_instr()).
 */
static const uint8_t	chip_registers[] = {
	RUG_REG_FLIP0, RUG_REG_FLIP1, RUG_REG_ERROR, RUG_REG_STATUS,
	RUG_REG_CUBE_CONTROL, RUG_REG_CUBE_OUT, RUG_REG_CUBE_IN,
	RUG_REG_SPREAD, RUG_REG_ILLEGAL, RUG_REG_SINK,
};

/*
 * The memory sizes that were built, in bits per processor [TS87 p. 24,
 * CMIS p. 7, TS90 p. 12], each with SPRINT's memory-size setting for it.
 */
typedef struct built_memory {
	uint32_t		bits;
	array_sprint_memory_t	setting;
} built_memory_t;

static const built_memory_t	built_memories[] = {
	{ 65536, ARRAY_SPRINT_MEMORY_64K },
	{ 262144, ARRAY_SPRINT_MEMORY_256K },
	{ 1048576, ARRAY_SPRINT_MEMORY_1M },
};

/* The status register's pin-test-p bit, which stops when written as 1. */
#define STATUS_PIN_TEST_BIT	0x0002

/* One in ILLEGAL_ODDS bundles of a stream that is not legal is illegal. */
#define ILLEGAL_ODDS		512

/*
 * The cube codes' draws: the first clocked section of one partition
 * group in CUBE_DRAW_ODDS takes a cube code (draw_cube_controls()), and
 * one such draw in CUBE_NEWS_ODDS gives a partner section RUG-NEWS.
 */
#define CUBE_DRAW_ODDS		10
#define CUBE_NEWS_ODDS		8

/* The opcodes the first section of a group takes with its cube code. */
static const array_op_t	cube_ops[] = {
	ARRAY_OP_LOADA, ARRAY_OP_LOADB, ARRAY_OP_STORE, ARRAY_OP_NOP,
};

/*
 * The Which-Dims values that name no reserved source [BETA pp. 23-24]:
 * 0 to 11 name one cube pin, 18 all twelve, and 31 nothing; a WDR of 29
 * receives the I/O latch and one of 30 the edge latch, and a WDS of 19
 * (CUBE_ROUTER_WIRES) sends the router's wire outputs.
 */
#define WHICH_DIMS_PINS		12
#define WHICH_DIMS_ALL		18
#define WHICH_DIMS_IO_LATCH	29
#define WHICH_DIMS_EDGE_LATCH	30
#define WHICH_DIMS_NOTHING	31

/* The opcodes a legal record draws, and their weights. */
typedef struct op_weight {
	array_op_t	op;
	uint32_t	weight;
} op_weight_t;

static const op_weight_t	op_weights[] = {
	{ ARRAY_OP_NOP, 6 },
	{ ARRAY_OP_LOADA, 18 },
	{ ARRAY_OP_LOADB, 18 },
	{ ARRAY_OP_STORE, 20 },
	{ ARRAY_OP_READ, 8 },
	{ ARRAY_OP_LOADI, 10 },
	{ ARRAY_OP_RUG, 20 },
	{ ARRAY_OP_ROUTE, 6 },
};

static bool	compare_visit(void *self, const cm2_array_item_t *item,
		    uint64_t value);
static bool	drives_lanes(const cm2_cycle_fields_t *fields);
static cm2_status_t	install_sprint(array_gen_machine_t *machine,
			    cm2_sprint_t version, cm2_fpu_t fpu,
			    cm2_error_t *error);
static uint8_t	draw_clocked(array_gen_stream_t *stream);
static uint8_t	draw_code_sending_from(array_gen_random_t *random,
		    uint8_t send_group, bool latching);
static void	draw_cube_controls(array_gen_stream_t *stream,
		    cm2_bundle_t *bundle);
static void	draw_group_cube_codes(array_gen_stream_t *stream,
		    cm2_bundle_t *bundle, uint32_t leader);
static uint32_t	draw_lines(array_gen_stream_t *stream);
static void	draw_groups(array_gen_stream_t *stream, cm2_bundle_t *bundle);
static void	draw_marks(array_gen_stream_t *stream,
		    cm2_section_record_t *record);
static void	draw_sprint(array_gen_stream_t *stream,
		    cm2_cycle_fields_t *fields);
static void	keep_sprint_legal(const array_gen_stream_t *stream,
		    cm2_cycle_fields_t *fields);
static void	draw_record(array_gen_stream_t *stream,
		    cm2_cycle_fields_t *fields);
static uint16_t	gen_chip_select(array_gen_stream_t *stream, uint32_t section);
static uint16_t	board_chip_select(array_gen_stream_t *stream,
		    uint32_t section, uint32_t reg);
static void	set_covered_board_register(array_gen_random_t *random,
		    cm2_section_record_t *record);
static uint8_t	gen_read_flag(array_gen_random_t *random);
static uint8_t	gen_write_flag(array_gen_random_t *random);
static bool	flag_read_stops(uint16_t flag);
static uint16_t	gen_instr(array_gen_stream_t *stream, array_op_t op);
static array_op_t	gen_op(array_gen_random_t *random);
static void	keep_routes_legal(array_gen_stream_t *stream,
		    cm2_bundle_t *bundle, uint32_t injected);
static uint16_t	legal_cube_control(array_gen_random_t *random);
static uint8_t	legal_wdr(array_gen_random_t *random);
static uint8_t	legal_wds(array_gen_random_t *random);
static uint8_t	send_only_code(uint8_t send_group);
static void	set_cube_record(array_gen_stream_t *stream,
		    cm2_cycle_fields_t *fields, array_op_t op, uint16_t instr);
static uint16_t	backward_route_instr(array_gen_random_t *random,
		    uint16_t instr);
static void	initial_lights(array_gen_stream_t *stream,
		    void (*restore)(void *self, const cm2_array_item_t *item,
		    uint64_t value), void *self);
static void	inject_illegal(array_gen_stream_t *stream, uint32_t section,
		    cm2_section_record_t *record);
static bool	machines_differ(array_gen_machine_t *main,
		    array_gen_machine_t *reference, bool whole,
		    const array_gen_rows_t *rows, char *difference,
		    size_t size);
static bool	read_stop(cm2_array_t *array, cm2_array_stop_info_t *stop);
static uint32_t	rug_op_of(uint16_t instr);
static uint16_t	sprint_field_put(uint16_t instr, uint8_t op,
		    const char *name, uint32_t value);
static uint16_t	sprint_layout_instr(array_gen_random_t *random, uint8_t op);
static uint8_t	sprint_op_value(const char *name);
static bool	sprint_setting_of(uint32_t memory_bits, uint32_t *setting);
static uint32_t	sprint_lines(array_gen_stream_t *stream, uint32_t setting);

void
array_gen_seed(array_gen_random_t *random, uint64_t seed)
{
	random->state = seed;
}

uint64_t
array_gen_next(array_gen_random_t *random)
{
	uint64_t z;

	random->state += UINT64_C(0x9e3779b97f4a7c15);
	z = random->state;
	z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
	z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
	return (z ^ (z >> 31));
}

uint32_t
array_gen_below(array_gen_random_t *random, uint32_t bound)
{
	return ((uint32_t)(((array_gen_next(random) >> 32) * bound) >> 32));
}

bool
array_gen_one_in(array_gen_random_t *random, uint32_t odds)
{
	return (array_gen_below(random, odds) == 0);
}

/*
 * 32m processors with m roughly log-uniform in [1, 256]: a power of two
 * p up to 128 plus a whole number from 0 to p, so that m reaches 256
 * (8,192 processors) as well as 1. Each octave is equally likely; within
 * one the draw is uniform, and powers of two above 1 can come from two
 * octaves. Several sections need whole 1,024-processor
 * blocks in each, at most 16,384 processors per section. One machine in
 * ARRAY_GEN_FULL_SECTION_ODDS has instead one or two full sections of
 * 16,384 processors, with 64 to 256 bits each, and one in
 * ARRAY_GEN_BUILT_MEMORY_ODDS one or two nodes with a memory size that
 * was built.
 */
void
array_gen_shape(array_gen_random_t *random, array_gen_shape_t *shape)
{
	uint32_t power = 1U << array_gen_below(random, 8);
	uint32_t nodes = power + array_gen_below(random, power + 1);
	uint32_t chips;

	bzero(shape, sizeof(*shape));
	shape->sections = 1;
	shape->processors = 32 * nodes;
	shape->memory_bits = 64U << array_gen_below(random, 7);
	if (array_gen_one_in(random, ARRAY_GEN_BUILT_MEMORY_ODDS)) {
		/* One or two nodes with a memory size that was built. */
		shape->processors = 32 * (1 + array_gen_below(random, 2));
		shape->memory_bits = built_memories[array_gen_below(random,
		    CM2_NITEMS(built_memories))].bits;
	} else if (array_gen_one_in(random, ARRAY_GEN_FULL_SECTION_ODDS)) {
		/* Full sections: the chips of half 1 drive their own lines. */
		shape->sections = 1 + array_gen_below(random, 2);
		shape->processors = shape->sections *
		    CM2_ARRAY_MAX_SECTION_PROCESSORS;
		shape->memory_bits = 64U << array_gen_below(random, 3);
	} else if (shape->processors >= 2048 && !array_gen_one_in(random, 2)) {
		uint32_t blocks = shape->processors / 1024;

		shape->sections = 1 + array_gen_below(random, 4);
		while (blocks % shape->sections != 0 ||
		    blocks / shape->sections > 16)
			shape->sections--;
		if (shape->sections > 1)
			shape->processors = blocks * 1024;
	}
	chips = shape->processors / 16;
	shape->first_chip = 32 * array_gen_below(random,
	    (CM2_ARRAY_PHYSICAL_CHIPS - chips) / 32 + 1);
	shape->chip_kind = (cm2_chip_kind_t)array_gen_below(random,
	    (uint32_t)CM2_CHIP_STUD + 1);
	shape->strict = array_gen_one_in(random, 16);
}

cm2_status_t
array_gen_machine_prepare(array_gen_machine_t *machine,
    const array_gen_shape_t *shape, cm2_fastpath_set_t fastpaths,
    cm2_error_t *error)
{
	uint32_t chips = shape->processors / 16;
	cm2_budget_limits_t limits;

	bzero(machine, sizeof(*machine));
	bzero(&limits, sizeof(limits));
	limits.limit[CM2_RESOURCE_HOST_MEMORY] = CM2_BUDGET_UNLIMITED;
	cm2_budget_init(&machine->budget, &limits);
	machine->chip_kinds = calloc(chips, sizeof(cm2_chip_kind_t));
	if (machine->chip_kinds == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "out of memory for %u chip kinds", chips));
	for (uint32_t chip = 0; chip < chips; chip++)
		machine->chip_kinds[chip] = shape->chip_kind;

	machine->params.processors = shape->processors;
	machine->params.memory_bits = shape->memory_bits;
	machine->params.sections = shape->sections;
	machine->params.first_chip = shape->first_chip;
	machine->params.strict = shape->strict;
	machine->params.chip_kinds = machine->chip_kinds;
	machine->params.fastpaths = fastpaths;
	machine->params.budget = &machine->budget;
	machine->params.part_state[CM2_ARRAY_PART_ROUTER] =
	    CM2_ARRAY_PART_UNMODELED;
	machine->params.part_state[CM2_ARRAY_PART_CUBE_WIRES] =
	    CM2_ARRAY_PART_UNMODELED;
	array_board_install(&machine->params, &machine->board);
	machine->params.part_state[CM2_ARRAY_PART_DIRECT_PATH] =
	    CM2_ARRAY_PART_UNMODELED;
	return (CM2_OK);
}

cm2_status_t
array_gen_machine_create(array_gen_machine_t *machine,
    const array_gen_shape_t *shape, cm2_fastpath_set_t fastpaths,
    cm2_error_t *error)
{
	cm2_status_t status;

	status = array_gen_machine_prepare(machine, shape, fastpaths, error);
	if (status == CM2_OK)
		status = net_install(&machine->params, &machine->net, error);
	if (status == CM2_OK)
		status = cm2_array_create(&machine->params, &machine->array,
		    error);
	if (status != CM2_OK)
		array_gen_machine_destroy(machine);
	return (status);
}

cm2_status_t
array_gen_machine_create_sprint(array_gen_machine_t *machine,
    const array_gen_shape_t *shape, cm2_sprint_t version,
    cm2_fastpath_set_t fastpaths, cm2_error_t *error)
{
	return (array_gen_machine_create_sprint_fpu(machine, shape, version,
	    CM2_FPU_NONE, fastpaths, error));
}

cm2_status_t
array_gen_machine_create_sprint_fpu(array_gen_machine_t *machine,
    const array_gen_shape_t *shape, cm2_sprint_t version, cm2_fpu_t fpu,
    cm2_fastpath_set_t fastpaths, cm2_error_t *error)
{
	cm2_status_t status;

	status = array_gen_machine_prepare(machine, shape, fastpaths, error);
	if (status == CM2_OK)
		status = net_install(&machine->params, &machine->net, error);
	if (status == CM2_OK)
		status = install_sprint(machine, version, fpu, error);
	if (status == CM2_OK)
		status = cm2_array_create(&machine->params, &machine->array,
		    error);
	if (status != CM2_OK)
		array_gen_machine_destroy(machine);
	return (status);
}

cm2_status_t
array_gen_machine_create_io(array_gen_machine_t *machine,
    const array_gen_shape_t *shape, cm2_sprint_t version,
    const cm2_io_config_t *io, cm2_fastpath_set_t fastpaths,
    cm2_error_t *error)
{
	io_part_params_t io_params = {
		.io = *io, .sections = shape->sections,
		.section_chips = shape->processors / 16 / shape->sections,
	};
	cm2_status_t status;

	status = array_gen_machine_prepare(machine, shape, fastpaths, error);
	if (status == CM2_OK)
		status = net_install(&machine->params, &machine->net, error);
	if (status == CM2_OK)
		status = install_sprint(machine, version, CM2_FPU_NONE, error);
	if (status == CM2_OK) {
		io_params.budget = &machine->budget;
		status = io_part_create(&io_params, &machine->io, error);
	}
	if (status == CM2_OK) {
		io_part_install(machine->io, &machine->params);
		status = cm2_array_create(&machine->params, &machine->array,
		    error);
	}
	if (status != CM2_OK)
		array_gen_machine_destroy(machine);
	return (status);
}

/* SPRINT's model of a version, with FPUs of a type. */
static cm2_status_t
install_sprint(array_gen_machine_t *machine, cm2_sprint_t version,
    cm2_fpu_t fpu, cm2_error_t *error)
{
	sprint_config_t config;
	cm2_status_t status;

	status = sprint_config_of(&machine->params, version, fpu, &config,
	    error);
	if (status == CM2_OK)
		status = sprint_create(&config, &machine->budget,
		    &machine->sprint, error);
	if (status == CM2_OK) {
		sprint_install(machine->sprint, &machine->params);
		machine->sprint_config = config;
	}
	return (status);
}

void
array_gen_machine_destroy(array_gen_machine_t *machine)
{
	cm2_array_destroy(machine->array);
	machine->array = NULL;
	io_part_free(machine->io);
	machine->io = NULL;
	net_release(&machine->net);
	sprint_destroy(machine->sprint);
	machine->sprint = NULL;
	free(machine->chip_kinds);
	machine->chip_kinds = NULL;
}

void
array_gen_stream_init(array_gen_stream_t *stream,
    const array_gen_shape_t *shape, uint64_t seed, bool legal)
{
	bzero(stream, sizeof(*stream));
	array_gen_seed(&stream->random, seed);
	stream->shape = *shape;
	stream->legal = legal;
	for (uint32_t s = 0; s < shape->sections; s++)
		stream->chip_select[s] = gen_chip_select(stream, s);
}

void
array_gen_stream_sprint(array_gen_stream_t *stream,
    const sprint_config_t *config)
{
	if (stream->legal)
		cm2_fatal("array_gen_stream_sprint: a legal stream draws no "
		    "SPRINT words");
	stream->sprint = true;
	stream->sprint_config = *config;
}

/*
 * One bundle, in the stages of the file comment. The chip selects are
 * kept from bundle to bundle and redrawn now and then, one value for
 * every section or each section its own.
 */
void
array_gen_bundle(array_gen_stream_t *stream, cm2_bundle_t *bundle)
{
	array_gen_random_t *random = &stream->random;
	const uint32_t sections = stream->shape.sections;
	/* The write of a RUG pair, which keeps its setup's mask. */
	const bool rug_write = stream->rug_write_next;
	/* The section with an illegal value; CM2_ARRAY_MAX_SECTIONS: none. */
	uint32_t injected = CM2_ARRAY_MAX_SECTIONS;
	cm2_cycle_fields_t fields;

	bzero(bundle, sizeof(*bundle));
	draw_record(stream, &fields);
	for (uint32_t s = 0; s < sections; s++)
		bundle->section[s].fields = fields;
	if (sections > 1 && array_gen_one_in(random, 16)) {
		for (uint32_t s = 1; s < sections; s++) {
			cm2_section_record_t other = { .chip_select = 0 };

			draw_record(stream, &other.fields);
			for (int id = 0; id < BUNDLE_FIELD_COUNT; id++) {
				if (id == BUNDLE_FIELD_CHIP_SELECT ||
				    array_gen_one_in(random, 2))
					continue;
				bundle_field_set(&bundle->section[s],
				    (bundle_field_id_t)id, bundle_field_get(
				    &other, (bundle_field_id_t)id));
			}
			array_gen_make_legal(&bundle->section[s].fields,
			    stream->shape.memory_bits);
			keep_sprint_legal(stream, &bundle->section[s].fields);
		}
		/*
		 * The sections' LOADIs and LOADAs may now load different
		 * values, so no RUG write that one of the records drawn for
		 * this bundle set up may follow it.
		 */
		stream->rug_write_next = false;
	}

	if (array_gen_one_in(random, 4)) {
		bool own = sections > 1 && array_gen_one_in(random, 2);
		uint16_t common = gen_chip_select(stream, 0);

		for (uint32_t s = 0; s < sections; s++)
			stream->chip_select[s] = own ?
			    gen_chip_select(stream, s) : common;
	}
	for (uint32_t s = 0; s < sections; s++) {
		bundle->section[s].chip_select = stream->chip_select[s];
		set_covered_board_register(random, &bundle->section[s]);
	}

	if (rug_write)
		bundle->clocked = stream->clocked;
	else if (stream->period_clocked != 0)
		bundle->clocked = stream->period_clocked;
	else
		bundle->clocked = draw_clocked(stream);
	stream->clocked = bundle->clocked;
	draw_groups(stream, bundle);

	/* A RUG pair's two records keep the fields they were drawn with. */
	if (!rug_write && !stream->rug_write_next)
		draw_cube_controls(stream, bundle);

	if (!stream->legal && array_gen_one_in(random, ILLEGAL_ODDS)) {
		injected = array_gen_below(random, sections);
		inject_illegal(stream, injected, &bundle->section[injected]);
	}

	for (uint32_t s = 0; s < sections; s++) {
		if ((bundle->clocked >> s & 1) != 0)
			draw_marks(stream, &bundle->section[s]);
		else
			bzero(&bundle->section[s],
			    sizeof(bundle->section[s]));
	}
	keep_routes_legal(stream, bundle, injected);
}

/*
 * The fields of a ROUTE that a backward ROUTE allows (design-router.md
 * 6.9): a cycle field at which no column decides, check either, and
 * snarf 0 or match. The xor and odd fields stay as drawn.
 */
static uint16_t
backward_route_instr(array_gen_random_t *random, uint16_t instr)
{
	uint16_t cycle = (uint16_t)array_gen_below(random, 64);

	/* Even cycles and cycles from 24 up but 61 decide nothing. */
	if (cycle % 2 == 1 && cycle < 24)
		cycle--;
	if (cycle == 61)
		cycle = 62;
	instr = instr_put(instr, INSTR_ROUTE_CYCLE, cycle);
	instr = instr_put(instr, INSTR_ROUTE_CHECK, 3);
	return (instr_put(instr, INSTR_ROUTE_SNARF,
	    array_gen_one_in(random, 2) ? 5 : 0));
}

/*
 * A drawn ROUTE must not stop, so that a stream runs on past it; only the
 * section injected with an illegal value, if any, keeps a ROUTE that may
 * stop. Whether one stops depends on the router's direction, which a RUG
 * write of register 23 writes from latches the stream does not follow, so
 * from the first such write on, in any clocked section, every ROUTE takes
 * the fields a backward ROUTE allows.
 */
static void
keep_routes_legal(array_gen_stream_t *stream, cm2_bundle_t *bundle,
    uint32_t injected)
{
	for (uint32_t s = 0; s < stream->shape.sections; s++) {
		cm2_cycle_fields_t *fields = &bundle->section[s].fields;
		uint32_t rug_op = rug_op_of(fields->instr);

		if ((bundle->clocked >> s & 1) == 0)
			continue;
		if (fields->cm_op == ARRAY_OP_RUG &&
		    (rug_op == ARRAY_RUG_W_A || rug_op == ARRAY_RUG_W_C) &&
		    instr_get(fields->instr, INSTR_RUG_REG) == 23)
			stream->direction_unknown = true;
		else if (fields->cm_op == ARRAY_OP_ROUTE && s != injected &&
		    stream->direction_unknown)
			fields->instr = backward_route_instr(&stream->random,
			    fields->instr);
	}
}

/*
 * The cube controls, drawn legal in every stream before a stream that is
 * not legal takes its injected values. Every cube wire joins a chip of
 * the even cube group to one of the odd (inference cube-chip-parity), so
 * a wire has two drivers only where both groups send, and a partition
 * group's wires end at its boundary: one send group per partition group
 * keeps every wire to one driver. One partition group in CUBE_DRAW_ODDS
 * draws its sections' codes. The codes need no check of the cube-control
 * register: a legal stream writes it only with legal values (gen_instr(),
 * array_gen_make_legal()).
 */
static void
draw_cube_controls(array_gen_stream_t *stream, cm2_bundle_t *bundle)
{
	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		/* A group's first clocked section leads it (canonical). */
		if (bundle->group[s] == s &&
		    array_gen_one_in(&stream->random, CUBE_DRAW_ODDS))
			draw_group_cube_codes(stream, bundle, s);
	}
}

/*
 * The cube codes of the partition group that section leader leads. The
 * leader takes a code from 1 to 7 and an opcode among cube_ops[]; the
 * group's other clocked sections take codes that send from the leader's
 * send group or from none, 0 and 7 among them. One draw in
 * CUBE_NEWS_ODDS, where the group has another clocked section, gives one
 * of them RUG-NEWS under the send-only code of a send group instead, and
 * the leader a latching code that sends from that group or from none, so
 * the RUG-NEWS send is heard. Last, a section whose cycle loads cube-in
 * itself, where a latching code stops at decode, takes the send-only code
 * of its code's send group, or 0 under code 7. The codes' groups and the
 * cycles that load cube-in come from decode (array_cube_code_sends(),
 * array_cube_code_latches(), array_fields_load_cube_in()), so no code or
 * cycle is listed here.
 */
static void
draw_group_cube_codes(array_gen_stream_t *stream, cm2_bundle_t *bundle,
    uint32_t leader)
{
	array_gen_random_t *random = &stream->random;
	cm2_cycle_fields_t *lead = &bundle->section[leader].fields;
	uint32_t members[CM2_ARRAY_MAX_SECTIONS], count = 0;
	uint32_t partner = CM2_ARRAY_MAX_SECTIONS;
	uint8_t send_group;

	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		if (s != leader && bundle->group[s] == leader)
			members[count++] = s;
	}

	set_cube_record(stream, lead, cube_ops[array_gen_below(random,
	    CM2_NITEMS(cube_ops))], lead->instr);
	if (count > 0 && array_gen_one_in(random, CUBE_NEWS_ODDS)) {
		cm2_cycle_fields_t *heard;
		uint16_t news;

		send_group = array_gen_one_in(random, 2) ?
		    ARRAY_CUBE_GROUP_EVEN : ARRAY_CUBE_GROUP_ODD;
		lead->cube_cntl = draw_code_sending_from(random, send_group,
		    true);
		partner = members[array_gen_below(random, count)];
		heard = &bundle->section[partner].fields;
		news = instr_put(0, INSTR_RUG_RW, ARRAY_RUG_NEWS & 1);
		news = instr_put(news, INSTR_RUG_AC, ARRAY_RUG_NEWS >> 1 & 1);
		news = instr_put(news, INSTR_RUG_NEWS, ARRAY_RUG_NEWS >> 2 & 1);
		set_cube_record(stream, heard, ARRAY_OP_RUG, news);
		heard->cube_cntl = send_only_code(send_group);
	} else {
		lead->cube_cntl = (uint8_t)(1 + array_gen_below(random, 7));
		send_group = array_cube_code_sends(lead->cube_cntl);
	}
	for (uint32_t m = 0; m < count; m++) {
		if (members[m] != partner)
			bundle->section[members[m]].fields.cube_cntl =
			    draw_code_sending_from(random, send_group, false);
	}

	members[count++] = leader;
	for (uint32_t m = 0; m < count; m++) {
		cm2_cycle_fields_t *fields =
		    &bundle->section[members[m]].fields;

		if (array_fields_load_cube_in(fields) &&
		    array_cube_code_latches(fields->cube_cntl) != 0)
			fields->cube_cntl = send_only_code(
			    array_cube_code_sends(fields->cube_cntl));
	}
}

/*
 * Give a record of the cube draw an opcode and INSTR and make it legal
 * again, as a mixed record is (array_gen_make_legal(),
 * keep_sprint_legal()): the INSTR drawn for another opcode may hold a
 * value the new one stops on.
 */
static void
set_cube_record(array_gen_stream_t *stream, cm2_cycle_fields_t *fields,
    array_op_t op, uint16_t instr)
{
	fields->cm_op = (uint8_t)op;
	fields->instr = instr;
	array_gen_make_legal(fields, stream->shape.memory_bits);
	keep_sprint_legal(stream, fields);
}

/*
 * A random code under which the chips send from send_group or from no
 * group, and which latches if latching is set; codes 0 and 7 send from
 * none, and 7 latches, so there is always one.
 */
static uint8_t
draw_code_sending_from(array_gen_random_t *random, uint8_t send_group,
    bool latching)
{
	uint8_t codes[8], count = 0;

	for (uint8_t code = 0; code < 8; code++) {
		uint8_t sends = array_cube_code_sends(code);

		if (sends != 0 && sends != send_group)
			continue;
		if (latching && array_cube_code_latches(code) == 0)
			continue;
		codes[count++] = code;
	}
	return (codes[array_gen_below(random, count)]);
}

/*
 * The code under which the chips of send_group send and none latches; 0,
 * which sends and latches nothing, for send_group 0.
 */
static uint8_t
send_only_code(uint8_t send_group)
{
	for (uint8_t code = 0; code < 8; code++) {
		if (array_cube_code_sends(code) == send_group &&
		    array_cube_code_latches(code) == 0)
			return (code);
	}
	return (0);
}

/*
 * A legal value of the cube-control register: a WDR and a WDS that name
 * no reserved source, any cube-sel-xor and any value of the unused bits,
 * in the register's fields (WDR in bits 4:0, WDS in 9:5, cube-sel-xor in
 * 13:10, unused 15:14) [BETA pp. 16, 23-24].
 */
static uint16_t
legal_cube_control(array_gen_random_t *random)
{
	uint32_t wdr = legal_wdr(random);
	uint32_t wds = legal_wds(random);
	uint32_t cube_sel_xor = array_gen_below(random, 16);
	uint32_t unused = array_gen_below(random, 4);

	return ((uint16_t)(wdr | wds << 5 | cube_sel_xor << 10 |
	    unused << 14));
}

/*
 * A Which-Dims-Receive among 0 to 11, 18, 29 (the I/O latch), 30 (the
 * edge latch) and 31 (nothing) [BETA pp. 23-24].
 */
static uint8_t
legal_wdr(array_gen_random_t *random)
{
	static const uint8_t	sources[] = {
		WHICH_DIMS_ALL, WHICH_DIMS_IO_LATCH, WHICH_DIMS_EDGE_LATCH,
		WHICH_DIMS_NOTHING,
	};
	uint32_t pick = array_gen_below(random,
	    WHICH_DIMS_PINS + CM2_NITEMS(sources));

	if (pick < WHICH_DIMS_PINS)
		return ((uint8_t)pick);
	return (sources[pick - WHICH_DIMS_PINS]);
}

/*
 * A Which-Dims-Send: one time in two 19, the router's wire outputs,
 * otherwise one among 0 to 11, 18 and 31.
 */
static uint8_t
legal_wds(array_gen_random_t *random)
{
	uint32_t pick;

	if (array_gen_one_in(random, 2))
		return (CUBE_ROUTER_WIRES);
	pick = array_gen_below(random, WHICH_DIMS_PINS + 2);
	if (pick < WHICH_DIMS_PINS)
		return ((uint8_t)pick);
	return (pick == WHICH_DIMS_PINS ? WHICH_DIMS_ALL : WHICH_DIMS_NOTHING);
}

/*
 * A clocked mask: in a machine of several sections, one in four a random
 * nonempty set of its sections, otherwise every section.
 */
static uint8_t
draw_clocked(array_gen_stream_t *stream)
{
	const uint32_t every = (1U << stream->shape.sections) - 1;

	if (every > 1 && array_gen_one_in(&stream->random, 4))
		return ((uint8_t)(1 + array_gen_below(&stream->random,
		    every)));
	return ((uint8_t)every);
}

/*
 * The partition groups of a bundle's clocked sections (cm2_bundle_t
 * .group): in a machine of several sections, one bundle in four splits
 * them at random, each section leading a group of its own or joining the
 * group a lower clocked section leads; otherwise they form one group.
 * Either way the groups are canonical.
 */
static void
draw_groups(array_gen_stream_t *stream, cm2_bundle_t *bundle)
{
	cm2_bundle_set_one_group(bundle);
	if (stream->shape.sections == 1 ||
	    !array_gen_one_in(&stream->random, 4))
		return;
	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		uint32_t leader = array_gen_below(&stream->random, s + 1);

		bundle->group[s] = (uint8_t)(leader < s &&
		    (bundle->clocked >> leader & 1) != 0 &&
		    bundle->group[leader] == leader ? leader : s);
	}
}

/*
 * The inference masks of a clocked record: each mask, one record in
 * eight, takes random bits among the ones its member names.
 */
static void
draw_marks(array_gen_stream_t *stream, cm2_section_record_t *record)
{
	for (int id = 0; id < BUNDLE_RECORDER_COUNT; id++) {
		uint32_t named = (uint32_t)((UINT64_C(1) <<
		    bundle_recorders[id].nbits) - 1);

		if (array_gen_one_in(&stream->random, 8))
			bundle_recorder_set(record, (bundle_recorder_id_t)id,
			    (uint32_t)array_gen_next(&stream->random) & named);
	}
}

/*
 * A period for cm2_array_repeat(): half the time idle bundles, NOPs on
 * legal lines with nothing else but inference masks, which the array may
 * skip; otherwise bundles of the stream. Every bundle of the period takes
 * one clocked mask. A RUG write the stream owes must follow the record
 * that set it up, which a later copy of a longer period would not do, so
 * it makes a period of its own, with its setup's mask.
 */
uint32_t
array_gen_period(array_gen_stream_t *stream, cm2_bundle_t *bundles)
{
	array_gen_random_t *random = &stream->random;
	uint32_t period;
	bool idle;

	if (stream->rug_write_next) {
		array_gen_bundle(stream, &bundles[0]);
		return (1);
	}
	period = 1 + array_gen_below(random, CM2_ARRAY_PERIOD_MAX);
	idle = array_gen_one_in(random, 2);
	stream->period_clocked = draw_clocked(stream);
	for (uint32_t b = 0; b < period; b++) {
		if (!idle) {
			array_gen_bundle(stream, &bundles[b]);
			continue;
		}
		bzero(&bundles[b], sizeof(bundles[b]));
		bundles[b].clocked = stream->period_clocked;
		cm2_bundle_set_one_group(&bundles[b]);
		ARRAY_FOREACH_CLOCKED(s, bundles[b].clocked) {
			cm2_section_record_t *record = &bundles[b].section[s];

			record->chip_select = stream->chip_select[s];
			record->fields.cm_op = ARRAY_OP_NOP;
			record->fields.maddr = draw_lines(stream);
			record->fields.odd = array_gen_one_in(random, 2);
			draw_marks(stream, record);
		}
	}
	stream->period_clocked = 0;
	return (period);
}

/*
 * One legal record: an opcode and its INSTR, write enables where the
 * cycle drives its lanes, forced parity errors and LATCH-LED now and
 * then. A RUG write is two records: a LOADI of a random value, then the
 * write of A.
 */
static void
draw_record(array_gen_stream_t *stream, cm2_cycle_fields_t *fields)
{
	array_gen_random_t *random = &stream->random;
	array_op_t op;

	bzero(fields, sizeof(*fields));
	stream->load_status_row = false;
	if (stream->rug_write_next) {
		stream->rug_write_next = false;
		op = ARRAY_OP_RUG;
		fields->instr = instr_put(0, INSTR_RUG_AC,
		    stream->rug_write_c ? 0 : 1);
		fields->instr = instr_put(fields->instr, INSTR_RUG_REG,
		    stream->rug_write_reg);
	} else {
		op = gen_op(random);
		fields->instr = gen_instr(stream, op);
	}
	fields->cm_op = (uint8_t)op;
	/* Every row but the status row, which only its preparation loads. */
	fields->maddr = stream->load_status_row ?
	    ARRAY_GEN_STATUS_ROW(stream->shape.memory_bits) :
	    draw_lines(stream);
	fields->odd = array_gen_one_in(random, 2);
	if (drives_lanes(fields)) {
		switch (array_gen_below(random, 8)) {
		case 0:
			fields->we_cntl = 0;
			break;
		case 1:
		case 2:
			fields->we_cntl = 2;
			break;
		default:
			fields->we_cntl = 1;
			break;
		}
	}
	switch (array_gen_below(random, 16)) {
	case 0:
		fields->enc_a = ENC_A_CM_PARITY_ERROR;
		break;
	case 1:
	case 2:
		fields->enc_a = ENC_A_LATCH_LED;
		break;
	default:
		break;
	}
	if (stream->sprint && array_gen_one_in(random, 4))
		draw_sprint(stream, fields);
}

/*
 * SPRINT's fields in a legal record (array_gen_stream_sprint()). The
 * operations and the INSTR layouts come from SPRINT's own tables, read
 * by name, and the word is kept only where SPRINT's decode takes it.
 */
static void
draw_sprint(array_gen_stream_t *stream, cm2_cycle_fields_t *fields)
{
	static const char *const ops[] = { "sop", "rug", "lbl", "lbh" };
	array_gen_random_t *random = &stream->random;
	const char *op = ops[array_gen_below(random, CM2_NITEMS(ops))];
	cm2_cycle_fields_t drawn = *fields;

	drawn.sprint_op = sprint_op_value(op);
	if (stream->sprint_config.fpu != CM2_FPU_NONE) {
		drawn.fp_instr = array_gen_below(random, 1U << 24);
		drawn.fp_ld_stat = array_gen_one_in(random, 2);
		drawn.fp_dynamic = array_gen_one_in(random, 2);
	}
	if (fields->cm_op == ARRAY_OP_NOP) {
		drawn.instr = sprint_layout_instr(random, drawn.sprint_op);
		if (strcmp(op, "sop") == 0 && array_gen_one_in(random, 2)) {
			/* An MB write of any device but the sink, 0. */
			drawn.instr = sprint_field_put(drawn.instr,
			    drawn.sprint_op, "mb-rw", 0);
			drawn.instr = sprint_field_put(drawn.instr,
			    drawn.sprint_op, "mb-dev",
			    1 + array_gen_below(random, 7));
		}
	}
	if (sprint_decode_stops(&stream->sprint_config, &drawn))
		return;
	*fields = drawn;
}

/*
 * A mixed record whose SPRINT word SPRINT's decode would stop on goes
 * without SPRINT, as draw_sprint() leaves such a word out: mixing takes
 * SPRINT's fields and INSTR from different records.
 */
static void
keep_sprint_legal(const array_gen_stream_t *stream,
    cm2_cycle_fields_t *fields)
{
	if (!stream->sprint ||
	    !sprint_decode_stops(&stream->sprint_config, fields))
		return;
	fields->sprint_op = sprint_op_value("nop");
	fields->fp_instr = 0;
	fields->fp_ld_stat = 0;
	fields->fp_dynamic = 0;
}

/* The value of SPRINT-OP that SPRINT's table of names calls name. */
static uint8_t
sprint_op_value(const char *name)
{
	for (uint32_t op = 0; op < sprint_op_names.count; op++) {
		const char *op_name = sprint_op_names.names[op];

		if (op_name != NULL && strcmp(op_name, name) == 0)
			return ((uint8_t)op);
	}
	cm2_fatal("sprint_op_value: SPRINT has no operation %s", name);
}

/* An INSTR whose every field of op's layout holds a random value. */
static uint16_t
sprint_layout_instr(array_gen_random_t *random, uint8_t op)
{
	uint16_t instr = 0;

	for (size_t i = 0; i < sprint_instr_field_count; i++) {
		const sprint_instr_field_t *field = &sprint_instr_fields[i];

		if (field->op != op)
			continue;
		instr = (uint16_t)(instr | array_gen_below(random,
		    1U << field->width) << field->shift);
	}
	return (instr);
}

/* instr with the field of op's layout named name set to value. */
static uint16_t
sprint_field_put(uint16_t instr, uint8_t op, const char *name,
    uint32_t value)
{
	for (size_t i = 0; i < sprint_instr_field_count; i++) {
		const sprint_instr_field_t *field = &sprint_instr_fields[i];
		uint32_t mask;

		if (field->op != op || strcmp(field->name, name) != 0)
			continue;
		mask = ((1U << field->width) - 1) << field->shift;
		return ((uint16_t)((instr & ~mask) |
		    (value << field->shift & mask)));
	}
	cm2_fatal("sprint_field_put: SPRINT operation %u has no field %s",
	    op, name);
}

/*
 * The MADDR lines of a legal record: any row but the status row. On a
 * machine with a memory size that was built, one record in four takes
 * the lines from a SPRINT address under the setting for that size, which
 * the memory decodes completely.
 */
static uint32_t
draw_lines(array_gen_stream_t *stream)
{
	const uint32_t memory_bits = stream->shape.memory_bits;
	uint32_t setting;

	if (sprint_setting_of(memory_bits, &setting) &&
	    array_gen_one_in(&stream->random, 4))
		return (sprint_lines(stream, setting) & (memory_bits - 1));
	return (array_gen_below(&stream->random, memory_bits - 1));
}

/* SPRINT's memory-size setting for a memory size that was built. */
static bool
sprint_setting_of(uint32_t memory_bits, uint32_t *setting)
{
	for (size_t i = 0; i < CM2_NITEMS(built_memories); i++) {
		if (built_memories[i].bits == memory_bits) {
			*setting = (uint32_t)built_memories[i].setting;
			return (true);
		}
	}
	return (false);
}

/*
 * The lines of a random SPRINT address under a setting, with the decoded
 * lines kept off the status row (all ones), which only its preparation
 * addresses: line 0 is cleared when they would reach it.
 */
static uint32_t
sprint_lines(array_gen_stream_t *stream, uint32_t setting)
{
	const uint32_t memory_bits = stream->shape.memory_bits;
	uint32_t lines;

	if (!memory_sprint_lines(setting,
	    array_gen_below(&stream->random, 1U << ARRAY_MADDR_LINES), &lines))
		cm2_fatal("sprint_lines: setting %u has no lines", setting);
	if ((lines & (memory_bits - 1)) == ARRAY_GEN_STATUS_ROW(memory_bits))
		lines &= ~1U;
	return (lines);
}

static array_op_t
gen_op(array_gen_random_t *random)
{
	uint32_t total = 0, pick;

	for (size_t i = 0; i < CM2_NITEMS(op_weights); i++)
		total += op_weights[i].weight;
	pick = array_gen_below(random, total);
	for (size_t i = 0; i < CM2_NITEMS(op_weights); i++) {
		if (pick < op_weights[i].weight)
			return (op_weights[i].op);
		pick -= op_weights[i].weight;
	}
	return (ARRAY_OP_NOP);
}

/* The flags that hold or sink a value: 0-3, 6 (the router's) and 7. */
static const uint8_t defined_flags[] = { 0, 1, 2, 3, 6, 7 };

/* A flag to read: one of the defined flags, whose reads do not stop. */
static uint8_t
gen_read_flag(array_gen_random_t *random)
{
	return (defined_flags[array_gen_below(random,
	    CM2_NITEMS(defined_flags))]);
}

/*
 * A flag to write. No write stops, but 4 and 5 take nothing (inference
 * reserved-flag-write), so they are drawn one time in sixteen and the
 * defined flags, whose writes the engines must agree on, the rest.
 */
static uint8_t
gen_write_flag(array_gen_random_t *random)
{
	if (array_gen_one_in(random, 16))
		return ((uint8_t)(4 + array_gen_below(random, 2)));
	return (gen_read_flag(random));
}

static uint16_t
gen_instr(array_gen_stream_t *stream, array_op_t op)
{
	array_gen_random_t *random = &stream->random;
	bool pmode = array_gen_one_in(random, 8);
	uint16_t instr = 0;
	uint32_t rug_op;
	uint8_t reg;

	switch (op) {
	case ARRAY_OP_LOADA:
		instr = instr_put(instr, INSTR_LOADA_FLAGR,
		    gen_read_flag(random));
		/*
		 * One LOADA in sixteen loads B under BSEL, from the route bus
		 * on a chip whose WDS is 19, a read that never stops.
		 */
		instr = instr_put(instr, INSTR_LOADA_BSEL,
		    array_gen_one_in(random, 16) ? 1 : 0);
		instr = instr_put(instr, INSTR_LOADA_ALUC,
		    (uint16_t)array_gen_below(random, 256));
		instr = instr_put(instr, INSTR_LOADA_PMODE, pmode ? 1 : 0);
		/*
		 * Now and then the LOADA loads the status row into A, and a
		 * RUG write of A gives each chip its own status register.
		 */
		if (array_gen_one_in(random, 64)) {
			stream->load_status_row = true;
			stream->rug_write_next = true;
			stream->rug_write_c = false;
			stream->rug_write_reg = RUG_REG_STATUS;
		}
		break;
	case ARRAY_OP_LOADB:
		instr = instr_put(instr, INSTR_LOADB_COND,
		    gen_read_flag(random));
		instr = instr_put(instr, INSTR_LOADB_INV,
		    array_gen_one_in(random, 2) ? 1 : 0);
		instr = instr_put(instr, INSTR_LOADB_ALUS,
		    (uint16_t)array_gen_below(random, 256));
		instr = instr_put(instr, INSTR_LOADB_PMODE, pmode ? 1 : 0);
		break;
	case ARRAY_OP_STORE:
		instr = instr_put(instr, INSTR_STORE_FLAGW,
		    gen_write_flag(random));
		instr = instr_put(instr, INSTR_STORE_EDGE,
		    array_gen_one_in(random, 2) ? 1 : 0);
		instr = instr_put(instr, INSTR_STORE_CUBE,
		    (uint16_t)array_gen_below(random, 16));
		instr = instr_put(instr, INSTR_STORE_PMODE, pmode ? 1 : 0);
		break;
	case ARRAY_OP_LOADI:
		instr = (uint16_t)array_gen_below(random, 1U << 16);
		if (array_gen_one_in(random, 4))
			instr = array_gen_one_in(random, 2) ? 0 : 0xffff;
		/*
		 * Half the LOADIs set up a RUG write of their value into a
		 * register the chips own, the status register's pin-test-p
		 * clear and the cube-control register's value legal but
		 * rarely. Half the status-register writes take instead each
		 * chip's own word of the status row, which the LOADI loads
		 * into C, so the chips' Parity-p differ.
		 */
		if (array_gen_one_in(random, 2)) {
			reg = chip_registers[array_gen_below(random,
			    CM2_NITEMS(chip_registers))];
			if (reg == RUG_REG_STATUS && (stream->legal ||
			    !array_gen_one_in(random, 64)))
				instr &= (uint16_t)~STATUS_PIN_TEST_BIT;
			if (reg == RUG_REG_CUBE_CONTROL && (stream->legal ||
			    !array_gen_one_in(random, 64)))
				instr = legal_cube_control(random);
			stream->rug_write_next = true;
			stream->rug_write_c = reg == RUG_REG_STATUS &&
			    array_gen_one_in(random, 2);
			stream->load_status_row = stream->rug_write_c;
			stream->rug_write_reg = reg;
		}
		return (instr);
	case ARRAY_OP_RUG:
		rug_op = array_gen_below(random, ARRAY_RUG_OP_COUNT);
		if (rug_op == ARRAY_RUG_RESERVED_4)
			rug_op = ARRAY_RUG_CUBE;
		reg = chip_registers[array_gen_below(random,
		    CM2_NITEMS(chip_registers))];
		/* One RUG access in four reaches a router register. */
		if (array_gen_one_in(random, 4))
			reg = router_registers[array_gen_below(random,
			    CM2_NITEMS(router_registers))];
		/*
		 * A RUG write of C to the status register could test pins,
		 * and one to the cube-control register could name a reserved
		 * Which-Dims.
		 */
		if ((rug_op == ARRAY_RUG_W_A || rug_op == ARRAY_RUG_W_C) &&
		    (reg == RUG_REG_STATUS || reg == RUG_REG_CUBE_CONTROL))
			reg = RUG_REG_SINK;
		if ((rug_op == ARRAY_RUG_R_A || rug_op == ARRAY_RUG_R_C) &&
		    reg == RUG_REG_CUBE_OUT)
			reg = RUG_REG_CUBE_IN;
		instr = instr_put(instr, INSTR_RUG_RW, (uint16_t)(rug_op & 1));
		instr = instr_put(instr, INSTR_RUG_AC,
		    (uint16_t)(rug_op >> 1 & 1));
		instr = instr_put(instr, INSTR_RUG_NEWS,
		    (uint16_t)(rug_op >> 2 & 1));
		instr = instr_put(instr, INSTR_RUG_REG, reg);
		instr = instr_put(instr, INSTR_RUG_PMODE, pmode ? 1 : 0);
		break;
	case ARRAY_OP_ROUTE:
		instr = (uint16_t)(array_gen_below(random, 1U << 16) &
		    ~(uint32_t)instr_mbz_mask[op]);
		/* Snarf code 4 is reserved and stops (design-router 6.10). */
		if (instr_get(instr, INSTR_ROUTE_SNARF) == 4)
			instr = instr_put(instr, INSTR_ROUTE_SNARF, 0);
		break;
	case ARRAY_OP_NOP:
	case ARRAY_OP_READ:
		instr = (uint16_t)(array_gen_below(random, 1U << 16) &
		    ~(uint32_t)instr_mbz_mask[op]);
		break;
	case ARRAY_OP_COUNT:
		break;
	}
	/* Must-be-zero bits, which execute and record an inference. */
	if (!stream->legal && array_gen_one_in(random, 64))
		instr |= (uint16_t)(array_gen_below(random, 1U << 16) &
		    instr_mbz_mask[op]);
	return (instr);
}

/*
 * Whether a flag number is one whose read stops: 4 and 5 [BETA p. 5]. A
 * write of either is legal (inference reserved-flag-write).
 */
static bool
flag_read_stops(uint16_t flag)
{
	return (flag == 4 || flag == 5);
}

/* The RUG operation an INSTR word holds: R/W + 2 A/C + 4 NEWS. */
static uint32_t
rug_op_of(uint16_t instr)
{
	return ((uint32_t)instr_get(instr, INSTR_RUG_RW) |
	    (uint32_t)instr_get(instr, INSTR_RUG_AC) << 1 |
	    (uint32_t)instr_get(instr, INSTR_RUG_NEWS) << 2);
}

/* Whether the record's cycle drives its data lanes: STORE, a RUG read. */
static bool
drives_lanes(const cm2_cycle_fields_t *fields)
{
	uint32_t rug_op = rug_op_of(fields->instr);

	return (fields->cm_op == ARRAY_OP_STORE ||
	    (fields->cm_op == ARRAY_OP_RUG && (rug_op == ARRAY_RUG_R_A ||
	    rug_op == ARRAY_RUG_R_C)));
}

/*
 * Make a record that mixed two draws legal again: the values a mix can
 * pair with an opcode that stops on them are replaced by ones that do
 * not. A RUG access of the status register or of cube-out goes to the
 * sink. Last, on the record as normalized, so whatever made it a write,
 * a RUG write of the cube-control register goes to the sink too: it
 * would store A or C that no LOADI of a legal value loaded for it.
 */
void
array_gen_make_legal(cm2_cycle_fields_t *fields, uint32_t memory_bits)
{
	uint16_t instr = fields->instr;
	uint32_t rug_op = rug_op_of(instr);
	uint8_t reg = (uint8_t)instr_get(instr, INSTR_RUG_REG);

	switch ((array_op_t)fields->cm_op) {
	case ARRAY_OP_LOADA:
		if (flag_read_stops(instr_get(instr, INSTR_LOADA_FLAGR)))
			instr = instr_put(instr, INSTR_LOADA_FLAGR, 7);
		break;
	case ARRAY_OP_LOADB:
		if (flag_read_stops(instr_get(instr, INSTR_LOADB_COND)))
			instr = instr_put(instr, INSTR_LOADB_COND, 7);
		break;
	case ARRAY_OP_RUG:
		if (rug_op == ARRAY_RUG_RESERVED_4)
			instr = instr_put(instr, INSTR_RUG_NEWS, 0);
		if ((rug_registers[reg].owner != RUG_OWNER_CHIPS &&
		    !array_rug_is_router(reg)) ||
		    reg == RUG_REG_STATUS || reg == RUG_REG_CUBE_OUT)
			instr = instr_put(instr, INSTR_RUG_REG, RUG_REG_SINK);
		break;
	case ARRAY_OP_ROUTE:
		if (instr_get(instr, INSTR_ROUTE_SNARF) == 4)
			instr = instr_put(instr, INSTR_ROUTE_SNARF, 0);
		break;
	case ARRAY_OP_NOP:
	case ARRAY_OP_STORE:
	case ARRAY_OP_READ:
	case ARRAY_OP_LOADI:
	case ARRAY_OP_COUNT:
		break;
	}
	fields->instr = (uint16_t)(instr & ~(uint32_t)instr_mbz_mask[
	    fields->cm_op]);
	rug_op = rug_op_of(fields->instr);
	if (fields->cm_op == ARRAY_OP_RUG &&
	    (rug_op == ARRAY_RUG_W_A || rug_op == ARRAY_RUG_W_C) &&
	    instr_get(fields->instr, INSTR_RUG_REG) == RUG_REG_CUBE_CONTROL)
		fields->instr = instr_put(fields->instr, INSTR_RUG_REG,
		    RUG_REG_SINK);
	if (!drives_lanes(fields))
		fields->we_cntl = 0;
	if (fields->we_cntl == 3)
		fields->we_cntl = 1;
	fields->maddr &= memory_bits - 1;
	/* A mix may take the status row's address; only its LOADIs may. */
	if (fields->maddr == ARRAY_GEN_STATUS_ROW(memory_bits))
		fields->maddr = 0;
}

/*
 * One illegal value in the record of the given section: each kind of
 * value that stops at decode or in the step, chosen with equal odds.
 */
static void
inject_illegal(array_gen_stream_t *stream, uint32_t section,
    cm2_section_record_t *record)
{
	array_gen_random_t *random = &stream->random;
	cm2_cycle_fields_t *fields = &record->fields;
	uint32_t setting;
	uint16_t flag;

	switch (array_gen_below(random, 11)) {
	case 0:		/* a read of a reserved flag */
		flag = (uint16_t)(4 + array_gen_below(random, 2));
		if (array_gen_one_in(random, 2)) {
			fields->cm_op = ARRAY_OP_LOADA;
			fields->instr = instr_put(fields->instr,
			    INSTR_LOADA_FLAGR, flag);
		} else {
			fields->cm_op = ARRAY_OP_LOADB;
			fields->instr = instr_put(fields->instr,
			    INSTR_LOADB_COND, flag);
		}
		fields->we_cntl = 0;
		break;
	case 1:		/* RUG operation 4 */
		fields->cm_op = ARRAY_OP_RUG;
		fields->instr = instr_put(fields->instr, INSTR_RUG_RW, 0);
		fields->instr = instr_put(fields->instr, INSTR_RUG_AC, 0);
		fields->instr = instr_put(fields->instr, INSTR_RUG_NEWS, 1);
		break;
	case 2:		/* a RUG access of any register */
		fields->cm_op = ARRAY_OP_RUG;
		fields->instr = instr_put(fields->instr, INSTR_RUG_REG,
		    (uint16_t)array_gen_below(random, RUG_REG_COUNT));
		break;
	case 3:		/* any write enable code on any cycle */
		fields->we_cntl = (uint8_t)array_gen_below(random, 4);
		break;
	case 4:
		fields->cm_op = ARRAY_OP_ROUTE;
		break;
	case 5:
		fields->enc_a = (uint8_t)array_gen_below(random, 16);
		break;
	case 6:
		fields->enc_b = (uint8_t)array_gen_below(random, 8);
		break;
	case 7:
		fields->cube_cntl = (uint8_t)array_gen_below(random, 8);
		break;
	case 8:		/* the fields of SPRINT, the FPU and the I/O system */
		fields->sprint_op = (uint8_t)array_gen_below(random, 8);
		fields->io_cntl = (uint8_t)array_gen_below(random, 8);
		fields->fp_instr = array_gen_below(random, 1U << 24);
		fields->fp_ld_stat = array_gen_one_in(random, 2);
		fields->fp_dynamic = array_gen_one_in(random, 2);
		break;
	case 9:		/* MADDR beyond the memory */
		if (sprint_setting_of(stream->shape.memory_bits, &setting) &&
		    array_gen_one_in(random, 2)) {
			/* A SPRINT address under any setting, unmasked. */
			fields->maddr = sprint_lines(stream,
			    array_gen_below(random,
			    (uint32_t)ARRAY_SPRINT_MEMORY_1M + 1));
			break;
		}
		fields->maddr |= array_gen_below(random, 1U << 20) &
		    ~(stream->shape.memory_bits - 1);
		break;
	default:	/* any register of a board of the section */
		fields->cm_op = array_gen_one_in(random, 2) ? ARRAY_OP_READ :
		    ARRAY_OP_LOADI;
		fields->we_cntl = 0;
		record->chip_select = board_chip_select(stream, section,
		    array_gen_below(random, ARRAY_BOARD_REG_MASK + 1));
		break;
	}
}

/*
 * A chip select: a chip of the section most often, a chip of another
 * section, or a value that names nothing, and now and then a board of
 * the section. A board value names register 0, which stands for the uses
 * the bounded model covers (set_covered_board_register()); in a stream
 * that is not legal, half of them name a random register instead, which
 * stops the first READ or LOADI that takes it unless it is covered.
 */
static uint16_t
gen_chip_select(array_gen_stream_t *stream, uint32_t section)
{
	array_gen_random_t *random = &stream->random;
	const array_gen_shape_t *shape = &stream->shape;
	uint32_t chips_per_section = shape->processors / 16 / shape->sections;
	uint32_t pick = array_gen_below(random, 16);

	if (pick < 10)
		return ((uint16_t)(shape->first_chip + section *
		    chips_per_section + array_gen_below(random,
		    chips_per_section)));
	if (pick < 12)
		return ((uint16_t)(shape->first_chip + array_gen_below(random,
		    shape->processors / 16)));
	if (array_gen_one_in(random, 8)) {
		uint32_t reg = ARRAY_BOARD_REG_STATUS;

		if (!stream->legal && array_gen_one_in(random, 2))
			reg = array_gen_below(random,
			    ARRAY_BOARD_REG_MASK + 1);
		return (board_chip_select(stream, section, reg));
	}
	return ((uint16_t)array_gen_below(random, 1U << 12));
}

/*
 * The chip-select value that addresses register reg of a random board of
 * the section: bit 12 set, the board's number in bits 11:5, the register
 * in bits 4:0 (manual 5.8). A section smaller than a board holds one.
 */
static uint16_t
board_chip_select(array_gen_stream_t *stream, uint32_t section,
    uint32_t reg)
{
	const array_gen_shape_t *shape = &stream->shape;
	uint32_t chips_per_section = shape->processors / 16 / shape->sections;
	uint32_t board = shape->first_chip / 32 +
	    section * chips_per_section / 32 +
	    array_gen_below(&stream->random, (chips_per_section + 31) / 32);

	return ((uint16_t)(0x1000 | board << 5 | reg));
}

/*
 * A board value that names register 0 stands for every use the matrix
 * boards' bounded model covers in the record's opcode. A READ keeps
 * register 0, the status read. A LOADI keeps it half the time, the
 * status-register LOADI, and otherwise takes register 2, the bus-parity
 * clear, so that streams that are legal draw both. Other opcodes address
 * no register, and a value that names another register is left as drawn.
 */
static void
set_covered_board_register(array_gen_random_t *random,
    cm2_section_record_t *record)
{
	uint32_t without_register = record->chip_select &
	    ~ARRAY_BOARD_REG_MASK;

	if ((record->chip_select & 0x1000) == 0 ||
	    (record->chip_select & ARRAY_BOARD_REG_MASK) !=
	    ARRAY_BOARD_REG_STATUS)
		return;
	if (record->fields.cm_op == ARRAY_OP_LOADI &&
	    array_gen_one_in(random, 2))
		record->chip_select = (uint16_t)(without_register |
		    ARRAY_BOARD_REG_PARITY_CLEAR);
}

/*
 * Random words of memory, one in eight with check bits that are not its
 * ECC-mode check bits (half of those its parity-mode check bits), random
 * values of every plane of a few chips, and a legal cube-control
 * register in every chip (legal_cube_control()).
 */
void
array_gen_initial_state(array_gen_stream_t *stream,
    void (*restore)(void *self, const cm2_array_item_t *item,
    uint64_t value), void *self)
{
	array_gen_random_t *random = &stream->random;
	const uint32_t chips = stream->shape.processors / 16;
	const uint32_t words = chips * stream->shape.memory_bits;
	const uint32_t written = words < 1024 ? words : 1024;
	cm2_array_item_t item;

	for (uint32_t i = 0; i < written; i++) {
		uint16_t data = (uint16_t)array_gen_below(random, 1U << 16);
		uint8_t check = ecc_check_bits(data);

		if (array_gen_one_in(random, 8))
			check = array_gen_one_in(random, 2) ?
			    ecc_parity_check_bits(data) :
			    (uint8_t)array_gen_below(random, 64);
		bzero(&item, sizeof(item));
		item.kind = CM2_ARRAY_ITEM_MEMORY;
		item.chip = array_gen_below(random, chips);
		item.row = array_gen_below(random, stream->shape.memory_bits);
		item.field = CM2_ARRAY_MEMORY_DATA;
		restore(self, &item, data);
		item.field = CM2_ARRAY_MEMORY_CHECK;
		restore(self, &item, check);
	}

	for (uint32_t i = 0; i < 16; i++) {
		bzero(&item, sizeof(item));
		item.kind = CM2_ARRAY_ITEM_PLANE;
		item.chip = array_gen_below(random, chips);
		for (item.field = 0; item.field < CM2_ARRAY_PLANE_COUNT;
		    item.field++)
			restore(self, &item, array_gen_below(random, 1U << 16));
	}

	/* Chips whose registers differ from their neighbours' in a word. */
	for (uint32_t chip = 0; chip < chips; chip++) {
		if (!array_gen_one_in(random, 4))
			continue;
		bzero(&item, sizeof(item));
		item.kind = CM2_ARRAY_ITEM_CHIP;
		item.chip = chip;
		for (item.field = 0;
		    item.field < CM2_ARRAY_CHIP_ENGINE_FIELD_COUNT;
		    item.field++) {
			const cm2_array_field_info_t *info =
			    cm2_array_field_info(item.kind, item.field);
			/* An I/O line has three states, and 3 is refused. */
			uint32_t states = item.field ==
			    CM2_ARRAY_CHIP_IO_LINE ? ARRAY_IO_LINE_HIGH + 1 :
			    1U << info->width;
			uint32_t value = array_gen_below(random, states);

			if (info->read_only)
				continue;
			if (item.field == CM2_ARRAY_CHIP_PIN_TEST_P)
				value = 0;
			restore(self, &item, value);
		}
	}

	/* Every chip's cube-control register holds a legal value. */
	for (uint32_t chip = 0; chip < chips; chip++) {
		bzero(&item, sizeof(item));
		item.kind = CM2_ARRAY_ITEM_CHIP;
		item.chip = chip;
		item.field = CM2_ARRAY_CHIP_WDR;
		restore(self, &item, legal_wdr(random));
		item.field = CM2_ARRAY_CHIP_WDS;
		restore(self, &item, legal_wds(random));
		item.field = CM2_ARRAY_CHIP_CUBE_SEL_XOR;
		restore(self, &item, array_gen_below(random, 16));
	}

	bzero(&item, sizeof(item));
	item.kind = CM2_ARRAY_ITEM_MEMORY;
	item.row = ARRAY_GEN_STATUS_ROW(stream->shape.memory_bits);
	for (item.chip = 0; item.chip < chips; item.chip++) {
		uint16_t data = (uint16_t)(array_gen_below(random, 1U << 16) &
		    ~(uint32_t)STATUS_PIN_TEST_BIT);

		item.field = CM2_ARRAY_MEMORY_DATA;
		restore(self, &item, data);
		item.field = CM2_ARRAY_MEMORY_CHECK;
		restore(self, &item, ecc_check_bits(data));
	}

	initial_lights(stream, restore, self);
}

/*
 * The front-panel lights of some chips and sections restored to random
 * values, so that the engines also meet a light lit before the stream's
 * first strobe, totals near the cap of 2^63 - 1 and a last strobe after
 * the cycle count, all of which restore accepts.
 */
static void
initial_lights(array_gen_stream_t *stream, void (*restore)(void *self,
    const cm2_array_item_t *item, uint64_t value), void *self)
{
	array_gen_random_t *random = &stream->random;
	const uint32_t chips = stream->shape.processors / 16;
	const uint64_t near_cap = CM2_ARRAY_CYCLE_LIMIT - 1 - 4096;
	cm2_array_item_t item;

	for (uint32_t chip = 0; chip < chips; chip++) {
		if (!array_gen_one_in(random, 4))
			continue;
		bzero(&item, sizeof(item));
		item.kind = CM2_ARRAY_ITEM_CHIP;
		item.chip = chip;
		item.field = CM2_ARRAY_CHIP_LIGHT_LATCH;
		restore(self, &item, array_gen_below(random, 2));
		item.field = CM2_ARRAY_CHIP_LIGHT_LIT_BEFORE;
		if (array_gen_one_in(random, 8))
			restore(self, &item, near_cap +
			    array_gen_below(random, 4096));
		else
			restore(self, &item, array_gen_below(random, 1U << 20));
	}
	for (uint32_t s = 0; s < stream->shape.sections; s++) {
		if (!array_gen_one_in(random, 2))
			continue;
		bzero(&item, sizeof(item));
		item.kind = CM2_ARRAY_ITEM_SECTION;
		item.section = s;
		item.field = CM2_ARRAY_SECTION_LIGHT_LATCHED_AT;
		restore(self, &item, array_gen_below(random, 64));
	}
}

/* The first element two machines' canonical states disagree on. */
typedef struct gen_compare {
	const cm2_array_t	*reference;
	bool			 differs;
	cm2_array_item_t	 item;
	uint64_t		 value;
	uint64_t		 reference_value;
} gen_compare_t;

static bool
compare_visit(void *self, const cm2_array_item_t *item, uint64_t value)
{
	gen_compare_t *compare = self;
	uint64_t reference_value;

	reference_value = array_read_item(compare->reference, item);
	if (reference_value == value)
		return (true);
	compare->differs = true;
	compare->item = *item;
	compare->value = value;
	compare->reference_value = reference_value;
	return (false);
}

static bool
read_stop(cm2_array_t *array, cm2_array_stop_info_t *stop)
{
	cm2_array_view_t view;

	return (cm2_array_observe(array, CM2_ARRAY_NOW, &view, NULL) ==
	    CM2_OK && cm2_array_read_stop(&view, stop, NULL) == CM2_OK);
}

static bool
machines_differ(array_gen_machine_t *main, array_gen_machine_t *reference,
    bool whole, const array_gen_rows_t *rows, char *difference, size_t size)
{
	const cm2_array_t *array = main->array;
	gen_compare_t compare = { .reference = reference->array };
	cm2_array_stop_info_t main_stop, reference_stop;
	cm2_inference_record_t main_record, reference_record;
	cm2_array_view_t view;
	cm2_error_t error;

	if (cm2_array_observe(main->array, CM2_ARRAY_NOW, &view, &error) !=
	    CM2_OK || cm2_array_observe(reference->array, CM2_ARRAY_NOW,
	    &view, &error) != CM2_OK) {
		(void)snprintf(difference, size, "a drain failed: %s",
		    error.message);
		return (true);
	}

	(void)array_canonical_state(array, compare_visit, &compare,
	    whole ? 0 : ARRAY_STATE_NO_MEMORY);
	for (uint32_t r = 0; !whole && !compare.differs && r < rows->count;
	    r++) {
		cm2_array_item_t item = {
			.kind = CM2_ARRAY_ITEM_MEMORY,
			.row = rows->row[r],
		};

		for (item.chip = 0; !compare.differs &&
		    item.chip < array->chips; item.chip++) {
			for (item.field = 0; !compare.differs &&
			    item.field < CM2_ARRAY_MEMORY_FIELD_COUNT;
			    item.field++)
				(void)compare_visit(&compare, &item,
				    array_read_item(array, &item));
		}
	}
	if (compare.differs) {
		const cm2_array_item_t *item = &compare.item;

		(void)snprintf(difference, size, "state: %s %s chip %u row %u "
		    "section %u entry %u is 0x%llx with the fast paths and "
		    "0x%llx without", cm2_array_item_kind_name(item->kind),
		    cm2_array_field_info(item->kind, item->field)->name,
		    item->chip, item->row, item->section, item->entry,
		    (unsigned long long)compare.value,
		    (unsigned long long)compare.reference_value);
		return (true);
	}
	if (array_parts_differ(main->array, reference->array, difference,
	    size))
		return (true);

	if (cm2_array_run_state(main->array) !=
	    cm2_array_run_state(reference->array)) {
		(void)snprintf(difference, size, "run state: the machines' run "
		    "states differ");
		return (true);
	}
	if (cm2_array_run_state(main->array) == CM2_ARRAY_STOPPED &&
	    (!read_stop(main->array, &main_stop) ||
	    !read_stop(reference->array, &reference_stop) ||
	    !testrun_stops_equal(&main_stop, &reference_stop))) {
		(void)snprintf(difference, size, "stop: the stop records "
		    "differ");
		return (true);
	}
	cm2_array_inferences(main->array, &main_record);
	cm2_array_inferences(reference->array, &reference_record);
	if (testrun_inference_digest(&main_record) !=
	    testrun_inference_digest(&reference_record)) {
		(void)snprintf(difference, size, "inference record: the "
		    "records differ");
		return (true);
	}
	return (false);
}

bool
array_gen_exercised(const array_gen_machine_t *machine,
    cm2_inference_t inference, uint64_t *cycle)
{
	cm2_inference_record_t record;

	cm2_array_inferences(machine->array, &record);
	return (cm2_inference_exercised(&record, inference, cycle));
}

cm2_status_t
array_gen_copy_inferences(const cm2_array_t *from, cm2_array_t *to,
    cm2_error_t *error)
{
	cm2_inference_record_t record;
	uint64_t cycle;

	cm2_array_inferences(from, &record);
	for (int i = CM2_INFERENCE_NONE + 1; i < CM2_INFERENCE_COUNT; i++) {
		cm2_status_t status;

		if (!cm2_inference_exercised(&record, (cm2_inference_t)i,
		    &cycle))
			continue;
		status = cm2_array_restore_inference(to, (cm2_inference_t)i,
		    cycle, error);
		if (status != CM2_OK)
			return (status);
	}
	return (CM2_OK);
}

bool
array_gen_differ(array_gen_machine_t *main, array_gen_machine_t *reference,
    bool whole, array_gen_rows_t *rows, char *difference, size_t size)
{
	bool differs;

	differs = machines_differ(main, reference, whole, rows, difference,
	    size);
	rows->count = 0;
	return (differs);
}

bool
array_gen_rows_fit(const array_gen_rows_t *rows, uint32_t sections,
    uint32_t bundles)
{
	return (bundles <= (ARRAY_GEN_ROWS_MAX - rows->count) / sections);
}

void
array_gen_rows_note(array_gen_rows_t *rows, const cm2_array_params_t *params,
    const cm2_bundle_t *bundle)
{
	if (!array_gen_rows_fit(rows, params->sections, 1))
		cm2_fatal("array_gen_rows_note: %u rows noted, no room for "
		    "%u more", rows->count, params->sections);
	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		bool aliased, known = false;
		uint32_t row;

		row = memory_row_index(params->memory_bits,
		    bundle->section[s].fields.maddr, &aliased);
		for (uint32_t r = 0; r < rows->count; r++)
			known |= rows->row[r] == row;
		if (!known)
			rows->row[rows->count++] = row;
	}
}

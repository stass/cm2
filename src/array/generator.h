/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The differential generator: seeded random machines, initial states and
 * bundle streams, for the differential suite, the bundle fuzzer and the
 * array-random benchmark, and the one comparison of two machines that the
 * suite and the fuzzer share. Everything follows from the seed, so a
 * failing stream is replayed by its seed.
 *
 * Machines have 32m processors, m drawn roughly log-uniformly from 1 to
 * 256, one to four sections (of whole 1,024-processor blocks when there
 * are two or more), a random first chip that is a multiple of 32, and 64
 * to 4,096 bits of memory per processor; now and then one or two full
 * sections of 16,384 processors with 64 to 256 bits, or one or two nodes
 * with a memory size that was built, whose records sometimes take their
 * MADDR lines from a SPRINT address. The chips' registers
 * differ within a word from the start and through RUG writes of the
 * status register from a row prepared for it. Streams mix every opcode and
 * field value, illegal ones rarely so that stops are covered, chip
 * selects naming a chip or board of the section, of another section or
 * nothing, RUG writes of random values to every register (legal ones to
 * the cube-control register, but rarely in a stream that is not legal),
 * cube codes that send and latch on the cube wires without two drivers
 * on a wire, write enables, forced parity errors and PMODE. In machines
 * of several sections most bundles give every section the same cycle
 * fields; some give each section its own chip select, kept until the
 * next redraw, and about one in sixteen redraws each cycle field per
 * section with even odds. A stream for a machine that models SPRINT may also draw
 * SPRINT's words beside every opcode (array_gen_stream_sprint()).
 * Periods for repeats are idle NOPs or bundles of the stream.
 */

#ifndef CM2_ARRAY_GENERATOR_H
#define CM2_ARRAY_GENERATOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/array.h>
#include <cm2/budget.h>
#include <cm2/bundle.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/inference.h>

#include "array/board.h"
#include "io/io.h"
#include "net/net.h"
#include "sprint/sprint.h"

/* A seeded random sequence (splitmix64). */
typedef struct array_gen_random {
	uint64_t	state;
} array_gen_random_t;

void		array_gen_seed(array_gen_random_t *random, uint64_t seed);
uint64_t	array_gen_next(array_gen_random_t *random);
/* A value in [0, bound), bound at least 1. */
uint32_t	array_gen_below(array_gen_random_t *random, uint32_t bound);
/* True with odds of one in `odds`. */
bool		array_gen_one_in(array_gen_random_t *random, uint32_t odds);

/* A machine's shape. */
typedef struct array_gen_shape {
	uint32_t	processors;
	uint32_t	memory_bits;
	uint32_t	sections;
	uint32_t	first_chip;
	cm2_chip_kind_t	chip_kind;
	bool		strict;
} array_gen_shape_t;

/*
 * One shape in ARRAY_GEN_FULL_SECTION_ODDS has one or two full sections,
 * so that a section's half 1 (chips 512 to 1,023) drives its own global
 * and error lines. Its streams should run at most
 * ARRAY_GEN_FULL_SECTION_BUNDLES bundles, since the reference engine
 * takes a tenth of a millisecond or more per bundle there.
 */
#define ARRAY_GEN_FULL_SECTION_ODDS	32
#define ARRAY_GEN_FULL_SECTION_BUNDLES	384

/*
 * One shape in ARRAY_GEN_BUILT_MEMORY_ODDS has one or two nodes with a
 * memory size that was built, 65,536, 262,144 or 1,048,576 bits per
 * processor, so that its records can carry SPRINT's addresses.
 */
#define ARRAY_GEN_BUILT_MEMORY_ODDS	16

/* A random shape, as the file comment describes. */
void		array_gen_shape(array_gen_random_t *random,
		    array_gen_shape_t *shape);

/*
 * A machine of a shape: the engine-test machine with the router and the
 * cube wires modeled (net_install()), the direct path unmodeled, the
 * matrix boards with their bounded model and SPRINT absent, with its own
 * budget and chip kinds; its inference record is the array's
 * (cm2_array_inferences()). The structure holds what the array points to,
 * so it must stay in place while the array lives.
 */
typedef struct array_gen_machine {
	cm2_array_params_t	 params;
	cm2_budget_t		 budget;
	cm2_chip_kind_t		*chip_kinds;
	array_board_t		 board;
	net_parts_t		 net;		/* the router, the cube wires */
	sprint_t		*sprint;	/* or NULL */
	sprint_config_t		 sprint_config;	/* with sprint */
	io_part_t		*io;		/* or NULL */
	cm2_array_t		*array;
} array_gen_machine_t;

cm2_status_t	array_gen_machine_create(array_gen_machine_t *machine,
		    const array_gen_shape_t *shape,
		    cm2_fastpath_set_t fastpaths, cm2_error_t *error);
/* The same machine with SPRINT's model, of a version, without FPUs. */
cm2_status_t	array_gen_machine_create_sprint(array_gen_machine_t *machine,
		    const array_gen_shape_t *shape, cm2_sprint_t version,
		    cm2_fastpath_set_t fastpaths, cm2_error_t *error);
/* The same with FPUs of a type, which SPRINT's model runs. */
cm2_status_t	array_gen_machine_create_sprint_fpu(
		    array_gen_machine_t *machine,
		    const array_gen_shape_t *shape, cm2_sprint_t version,
		    cm2_fpu_t fpu, cm2_fastpath_set_t fastpaths,
		    cm2_error_t *error);
/*
 * The same with SPRINT of a version, without FPUs, and the I/O system with
 * io's board or none.
 */
cm2_status_t	array_gen_machine_create_io(array_gen_machine_t *machine,
		    const array_gen_shape_t *shape, cm2_sprint_t version,
		    const cm2_io_config_t *io, cm2_fastpath_set_t fastpaths,
		    cm2_error_t *error);
/*
 * Everything array_gen_machine_create() does but create the router, the
 * cube wires and the array: the parameters and what they point to, with
 * both parts unmodeled, so that a test can check a shape against the
 * array's validation without the cost of a machine. Release with
 * array_gen_machine_destroy(), as a created machine.
 */
cm2_status_t	array_gen_machine_prepare(array_gen_machine_t *machine,
		    const array_gen_shape_t *shape,
		    cm2_fastpath_set_t fastpaths, cm2_error_t *error);
void		array_gen_machine_destroy(array_gen_machine_t *machine);

/*
 * A stream of bundles for one machine shape. With legal, the stream holds
 * no value that stops: no reserved field value, no unmodeled part, no
 * floating write, no pin test, no MADDR beyond the memory.
 */
typedef struct array_gen_stream {
	array_gen_random_t	 random;
	array_gen_shape_t	 shape;
	bool			 legal;
	/* The chip selects kept since the last redraw, one per section. */
	uint16_t		 chip_select[CM2_ARRAY_MAX_SECTIONS];
	/*
	 * A RUG write of rug_write_reg follows the record just emitted: of
	 * A after a LOADI or a LOADA, of C after a LOADI with rug_write_c.
	 */
	bool			 rug_write_next;
	bool			 rug_write_c;
	uint8_t			 rug_write_reg;
	/* The record being drawn loads ARRAY_GEN_STATUS_ROW. */
	bool			 load_status_row;
	/*
	 * The clocked mask of the bundle last drawn, which the RUG write
	 * that follows it keeps, so the write reads the A or C its setup
	 * loaded in every section it clocks.
	 */
	uint8_t			 clocked;
	/* Nonzero: the mask every bundle of the period being drawn takes. */
	uint8_t			 period_clocked;
	/*
	 * What a stream keeps of the router's state so that no ROUTE it
	 * draws stops (keep_routes_legal()): whether a RUG write of
	 * register 23 may have turned some router backward.
	 */
	bool			 direction_unknown;
	/*
	 * Whether the stream's machine models SPRINT, of sprint_config,
	 * whose words one legal record in four draws
	 * (array_gen_stream_sprint()).
	 */
	bool			 sprint;
	sprint_config_t		 sprint_config;
} array_gen_stream_t;

void		array_gen_stream_init(array_gen_stream_t *stream,
		    const array_gen_shape_t *shape, uint64_t seed, bool legal);
/*
 * Draw SPRINT's words into a stream that is not legal, for a machine
 * that models SPRINT of config. One legal record in four then carries
 * SPRINT's fields: an operation among SOP, SPRINT-RUG, LBL and LBH, and
 * on a machine with FPUs the FPU fields. INSTR, which SPRINT shares with
 * the chips' opcode, stays the word drawn for the opcode, which SPRINT
 * reads as its fields; beside a NOP, which reads no INSTR bit, it takes
 * random values of the operation's layout instead, an SOP there moving
 * the memory bus toward SPRINT one time in two. A word SPRINT's decode
 * would stop on (sprint_decode_stops()) leaves the record without
 * SPRINT. Such words may still stop as they execute, a memory-bus read
 * beside a STORE on a bus conflict for one, so a legal stream draws
 * none, and the call on one is fatal.
 */
void		array_gen_stream_sprint(array_gen_stream_t *stream,
		    const sprint_config_t *config);
void		array_gen_bundle(array_gen_stream_t *stream,
		    cm2_bundle_t *bundle);
/*
 * Make a record whose fields were mixed from two draws legal again, for
 * a machine of memory_bits bits per processor: the generator's own
 * normalization of mixed and redrawn records, exported so that the
 * suites can hold it to its rules.
 */
void		array_gen_make_legal(cm2_cycle_fields_t *fields,
		    uint32_t memory_bits);
/*
 * A period of 1 to CM2_ARRAY_PERIOD_MAX bundles for cm2_array_repeat(),
 * into bundles, which has room for CM2_ARRAY_PERIOD_MAX; returns its
 * length. Half the periods are idle: NOPs on rows a legal stream may
 * address, with the stream's chip selects and random inference masks.
 * The others are bundles of the stream. Every bundle of a period has the
 * same clocked mask.
 */
uint32_t	array_gen_period(array_gen_stream_t *stream,
		    cm2_bundle_t *bundles);

/* The status row of a machine of memory_bits rows (below). */
#define ARRAY_GEN_STATUS_ROW(memory_bits)	((memory_bits) - 1)

/*
 * The initial state of a stream's machine, as restores: random words of
 * memory, a few with check bits that are not their ECC-mode check bits;
 * random planes; random values of every writable per-chip register of a
 * random quarter of the chips, pin-test-p 0; and the status row, the last
 * row of memory, whose words have the status register's pin-test-p bit
 * (bit 1) clear and valid check bits. No record of a stream addresses the
 * status row but the LOADI or LOADA that prepares a RUG write of the
 * status register from it, which gives each chip its own Parity-p
 * without testing pins. restore is called once per element.
 */
void		array_gen_initial_state(array_gen_stream_t *stream,
		    void (*restore)(void *self, const cm2_array_item_t *item,
		    uint64_t value), void *self);

/*
 * The distinct rows the bundles issued since a comparison addressed. A
 * driver asks array_gen_rows_fit() before each bundle or period and
 * compares first when their rows might not fit, which a whole period
 * always does after a comparison, so no addressed row goes
 * uncompared; array_gen_rows_note() refuses a bundle that does not fit.
 */
#define ARRAY_GEN_ROWS_MAX	(CM2_ARRAY_MAX_SECTIONS * CM2_ARRAY_PERIOD_MAX)

typedef struct array_gen_rows {
	uint32_t	row[ARRAY_GEN_ROWS_MAX];
	uint32_t	count;
} array_gen_rows_t;

/* Whether the rows of any bundles of a machine of sections fit. */
bool		array_gen_rows_fit(const array_gen_rows_t *rows,
		    uint32_t sections, uint32_t bundles);
/* Add the rows the bundle's records address; a full set is fatal. */
void		array_gen_rows_note(array_gen_rows_t *rows,
		    const cm2_array_params_t *params,
		    const cm2_bundle_t *bundle);

/*
 * The first observable difference between two machines that were issued
 * the same bundles, after draining both: their canonical states, whole or
 * without memory and then every row of rows on every chip; their run
 * states and stop records; their inference records. Returns false when
 * they agree, else true with the difference described in difference,
 * which names reference's values as those "without" the fast paths. A
 * drain that fails is a difference. Either way rows is emptied.
 */
bool		array_gen_differ(array_gen_machine_t *main,
		    array_gen_machine_t *reference, bool whole,
		    array_gen_rows_t *rows, char *difference, size_t size);

/*
 * Whether the machine's inference record holds the inference, and if so,
 * when cycle is not NULL, its first cycle. The record is read through
 * cm2_array_inferences(), so nothing may be queued: the caller observes
 * the machine first.
 */
bool		array_gen_exercised(const array_gen_machine_t *machine,
		    cm2_inference_t inference, uint64_t *cycle);

/*
 * Copy the inference record of from, whose caller has observed it so
 * that nothing is queued, into to, entry by entry through
 * cm2_array_restore_inference(), the record's one restore path. Fails as
 * that call fails, after the entries before the failing one.
 */
cm2_status_t	array_gen_copy_inferences(const cm2_array_t *from,
		    cm2_array_t *to, cm2_error_t *error);

#endif /* CM2_ARRAY_GENERATOR_H */

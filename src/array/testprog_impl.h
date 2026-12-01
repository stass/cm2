/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * A parsed test program, shared by the parser (testprog.c) and the runner
 * (testrun.c). Every value in it was checked against its field's width
 * and the machine's sizes when it was parsed.
 */

#ifndef CM2_ARRAY_TESTPROG_IMPL_H
#define CM2_ARRAY_TESTPROG_IMPL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/config.h>
#include <cm2/inference.h>
#include <cm2/testprog.h>

#include "array/array_types.h"
#include "sprint/sprint.h"

typedef enum testprog_statement_kind {
	TESTPROG_BUNDLE,		/* a bundle, issued count times */
	TESTPROG_INIT,			/* restores */
	TESTPROG_INIT_INFERENCE,	/* an inference record entry */
	TESTPROG_INIT_WRITTEN_ALL,	/* every written bit set */
	TESTPROG_EXPECT_ITEM,		/* comparisons through the view */
	TESTPROG_EXPECT_SPRINT,		/* a SPRINT element's value */
	TESTPROG_EXPECT_RUG,		/* what a RUG read would return */
	TESTPROG_EXPECT_SENSE,		/* the next cycle's samples */
	TESTPROG_EXPECT_STOP,
	TESTPROG_EXPECT_INFERENCE,
	TESTPROG_EXPECT_INFERENCE_SET	/* exactly these, or none */
} testprog_statement_kind_t;

/* A set of inferences: member[i] for cm2_inference_t i. */
typedef struct testprog_inference_set {
	bool	member[CM2_INFERENCE_COUNT];
} testprog_inference_set_t;

/* One element to restore, or to compare under mask. */
typedef struct testprog_assignment {
	cm2_array_item_t	item;
	uint64_t		value;
	uint64_t		mask;
} testprog_assignment_t;

/* The sense outputs, in cm2_array_output_t order. */
#define TESTPROG_SENSE_OUTPUTS	4

typedef struct testprog_statement {
	testprog_statement_kind_t	kind;
	uint32_t			line;
	union {
		/*
		 * A period of bundles issued count times: the program's
		 * records first to first + period - 1. A bundle line is a
		 * period of one issued once.
		 */
		struct {
			size_t		first;	/* into the records */
			uint32_t	period;
			uint32_t	count;
		} bundle;
		struct {
			size_t		first;	/* into the assignments */
			size_t		count;
		} assignments;
		struct {
			uint32_t	chip;
			uint8_t		reg;
			uint16_t	value;
		} rug;
		struct {
			uint32_t	section;
			bool		given[TESTPROG_SENSE_OUTPUTS];
			uint16_t	value[TESTPROG_SENSE_OUTPUTS];
		} sense;
		struct {
			array_stop_reason_t	reason;
			/* strict-inference's, or NONE for any */
			cm2_inference_t		inference;
		} stop;
		size_t				sprint;	/* an assignment */
		cm2_inference_t			inference;
		testprog_inference_set_t	inference_set;
		struct {
			cm2_inference_t	inference;
			uint64_t	cycle;
		} restored;
	} u;
} testprog_statement_t;

struct cm2_testprog {
	/* The machine line. */
	uint32_t		 processors;
	uint32_t		 memory_bits;
	uint32_t		 sections;
	uint32_t		 first_chip;
	cm2_chip_kind_t		 chip;
	bool			 strict;
	/* Each part's state, from the machine line's part keys. */
	cm2_array_part_state_t	 parts[CM2_ARRAY_PART_COUNT];
	/* SPRINT's variant, from the keys sprint and fpu, with SPRINT. */
	cm2_sprint_t		 sprint;
	cm2_fpu_t		 fpu;
	/* The I/O system's board, from the key io, with the I/O system. */
	cm2_io_config_t		 io;
	/*
	 * The statements in order, and the assignments, SPRINT assignments
	 * and bundle records they own.
	 */
	testprog_statement_t	*statements;
	size_t			 statement_count;
	size_t			 statement_capacity;
	testprog_assignment_t	*assignments;
	size_t			 assignment_count;
	size_t			 assignment_capacity;
	sprint_assignment_t	*sprint_assignments;
	size_t			 sprint_assignment_count;
	size_t			 sprint_assignment_capacity;
	/*
	 * The init sprint lines make no statement: they come before every
	 * bundle and expect, so their assignments are the first
	 * sprint_init_count, and the runner applies them together when it
	 * creates the part, before the array; sprint_init_line is the
	 * first one's line.
	 */
	size_t			 sprint_init_count;
	uint32_t		 sprint_init_line;
	cm2_bundle_t		*records;
	size_t			 record_count;
	size_t			 record_capacity;
	uint64_t		 bundles;
};

/* The records of a bundle statement's period. */
const cm2_bundle_t	*testprog_statement_records(
			    const cm2_testprog_t *program,
			    const testprog_statement_t *statement);

/*
 * Whether two stop records are the same stop: every field equal, the
 * texts compared by content.
 */
bool	testrun_stops_equal(const cm2_array_stop_info_t *a,
	    const cm2_array_stop_info_t *b);

/*
 * The digest of an inference record that cm2_testprog_result_t carries:
 * each exercised inference with its first cycle.
 */
uint64_t	testrun_inference_digest(const cm2_inference_record_t *record);

/*
 * How a machine line names a part (design-array.md 5.8): not at all, by
 * a part key whose value is the part's state, or by the part's own keys
 * whose values are its variant, which make it modeled.
 */
typedef enum testprog_part_key {
	TESTPROG_PART_UNKEYED,
	TESTPROG_PART_STATE,
	TESTPROG_PART_VARIANT
} testprog_part_key_t;

/*
 * The parts of an engine-test machine, from the one table beside the
 * runner's machine_create() (testrun.c). A keyed part is named by the
 * machine line's key spelled cm2_array_part_name(part); any part has its
 * fallback state when the line does not name it. The parts with
 * variants are SPRINT, whose keys sprint and fpu take the configuration's
 * values (design-sprint-fpu.md 7.5), and the I/O system, whose key io
 * takes the configuration's io values.
 */
testprog_part_key_t	testprog_part_key(cm2_array_part_t part);
cm2_array_part_state_t	testprog_part_fallback(cm2_array_part_t part);

/*
 * Write the machine line's keys of every part params hold, each with a
 * leading space: a state-keyed part's key and state, and the keys of
 * SPRINT and the I/O system with their variants when they are modeled.
 * params must hold the parts testprog_check_parts() accepts.
 */
void		testprog_write_part_keys(FILE *stream,
		    const cm2_array_params_t *params);

/*
 * Whether the runner can build a machine whose parts have these states,
 * failing with CM2_ERR_INVALID and a message naming the part if not.
 * The rules, each read from the table: the array accepts each state
 * (array_check_part_state()); an unkeyed part has its fallback; a part
 * keyed by its variant is modeled or has its fallback; a modeled part
 * has a runner model; and the parts one model makes are modeled
 * together. The parser refuses a machine line that breaks one.
 */
cm2_status_t	testprog_check_part_states(
		    const cm2_array_part_state_t states[CM2_ARRAY_PART_COUNT],
		    cm2_error_t *error);

/*
 * Whether the runner, given the part keys of params' states, builds the
 * same parts as params hold: the states pass testprog_check_part_states(),
 * each modeled part has exactly the hooks the runner's model installs,
 * and each holds its power-up state, the only state a machine line can
 * start a part from. Fails with CM2_ERR_UNSUPPORTED and a message naming
 * the part if not. The text trace refuses an array that fails it. The
 * runner checks its own machine after installing by the same rules,
 * except power-up for a SPRINT its init sprint lines changed.
 */
cm2_status_t	testprog_check_parts(const cm2_array_params_t *params,
		    cm2_error_t *error);

#endif /* CM2_ARRAY_TESTPROG_IMPL_H */

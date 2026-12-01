/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The SPRINT part: every node's SPRINT chip, and on a machine with FPUs
 * every node's FPU, as a part of the array. This build holds the cold-boot
 * subset, ISOP and the FPU models: SOP, ISOP, LBL, LBH and SPRINT-RUG on
 * every device, address formation, the RAS/CAS pipeline and the rows hook,
 * the float bus and status lines with a WTL3132, a WTL3164 or no FPU,
 * check bits, errors and outputs, the section clock and the state schema.
 * A configuration with isop_model false, the cold-boot subset alone, stops
 * an ISOP at decode.
 *
 * The part's object is its self and its configuration at once
 * (cm2_array_params_t.part_self and part_config). Whoever creates it
 * installs it in the parameters before cm2_array_create() with
 * sprint_install(), keeps it while the array lives and destroys it
 * after.
 */

#ifndef CM2_SPRINT_SPRINT_H
#define CM2_SPRINT_SPRINT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/array.h>
#include <cm2/budget.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>

#include "core/schema.h"
#include "sprint/sprint_state_types_gen.h"

typedef struct sprint sprint_t;		/* private to sprint.c */

/* What the part is created with; constant for the machine's life. */
typedef struct sprint_config {
	cm2_sprint_t		version;	/* configuration key sprint */
	cm2_fpu_t		fpu;		/* configuration key fpu */
	uint32_t		nodes;		/* processors / 32 */
	uint32_t		blocks;		/* 1,024-processor blocks */
	uint32_t		sections;	/* 1, 2 or 4 */
	uint32_t		memory_bits;	/* bits per processor */
	bool			fpu_model;	/* false: cold-boot subset */
	bool			isop_model;	/* false: cold-boot subset */
	cm2_fastpath_set_t	fastpaths;	/* the machine's set */
} sprint_config_t;

/*
 * The part's hooks, for cm2_array_params_t.part_ops: the step's hooks,
 * settle and the state hooks, all static functions of sprint.c over its
 * generated code. The array calls settle only from array_part_settled(),
 * and encode and differs only on a part that function has settled.
 */
extern const cm2_array_part_ops_t	sprint_part_ops;

/*
 * The configuration of the machine params describe: the version and FPU
 * type given, the sizes from params, the models this build has and the
 * machine's fast paths. Validates params as cm2_array_create() would,
 * and refuses with CM2_ERR_INVALID sizes no SPRINT has, such as three
 * sections, as sprint_create() does.
 */
cm2_status_t	sprint_config_of(const cm2_array_params_t *params,
		    cm2_sprint_t version, cm2_fpu_t fpu,
		    sprint_config_t *config, cm2_error_t *error);

/*
 * Whether this build models a configuration: the one definition of the
 * refusal sprint_create() applies and the machine asks before it installs
 * the part. False, with CM2_ERR_UNSUPPORTED in error, for an FPU
 * configuration in a build without the FPU models.
 */
bool		sprint_config_supported(const sprint_config_t *config,
		    cm2_error_t *error);

/*
 * Whether this build models SPRINT of a version with FPUs of a type on a
 * machine of processors in sections, sizes the array accepts:
 * CM2_ERR_UNSUPPORTED as sprint_config_supported() refuses the variant,
 * then CM2_ERR_INVALID for sizes no SPRINT has, with the message
 * sprint_config_of() and sprint_create() give. The test-program parser
 * asks it of a machine line, so a program it accepts names a SPRINT the
 * runner can create.
 */
cm2_status_t	sprint_machine_supported(cm2_sprint_t version, cm2_fpu_t fpu,
		    uint32_t processors, uint32_t sections,
		    cm2_error_t *error);

/*
 * Whether SPRINT's decode stops on a word under a configuration: the
 * decode-time stop sprint_decode() gives the word's action, the one
 * predicate it stops by. A generator of random words asks it to leave
 * out the words decode would stop on, so it keeps no list of SPRINT's
 * rules.
 */
bool		sprint_decode_stops(const sprint_config_t *config,
		    const cm2_cycle_fields_t *fields);

/*
 * Create the part for a machine of config's variant: every node at
 * power-up, every element zero (inference sprint-power-up-zero), the
 * block facts and the step's scratch, all charged to budget in full.
 * Fails with CM2_ERR_UNSUPPORTED for a configuration
 * sprint_config_supported() refuses, CM2_ERR_INVALID for sizes no
 * machine has, CM2_ERR_BUDGET, or CM2_ERR_NOMEM when the host refuses
 * memory the budget allowed, leaving nothing allocated and the budget
 * unchanged.
 */
cm2_status_t	sprint_create(const sprint_config_t *config,
		    cm2_budget_t *budget, sprint_t **sprintp,
		    cm2_error_t *error);

/*
 * Field paths. A path names one field of the canonical state by the names
 * of the generated schema tables, each "_" written "-" as in every
 * test-program name: a field of the root's arrays, control, block or node,
 * then the fields of nested owners, joined by ".", as in "node.rows",
 * "node.status-ptr", "block.written" and "control.fpu.mode". Its indices
 * are the root element's, a section, a block or a node, then one for each
 * array field the path passes through, in order, an FPU model's owner of
 * one element included.
 */
#define SPRINT_PATH_MAX		64	/* a path's bytes, NUL included */
#define SPRINT_PATH_INDICES	4	/* the root's and three arrays' */

/* One element of the canonical state and a value for it. */
typedef struct sprint_assignment {
	char		path[SPRINT_PATH_MAX];
	uint32_t	indices[SPRINT_PATH_INDICES];
	uint64_t	value;
} sprint_assignment_t;

/* Elements of the canonical state and their values, for creation. */
typedef struct sprint_init {
	const sprint_assignment_t	*assignments;
	size_t				 count;
} sprint_init_t;

/*
 * Create the part as sprint_create() does, then set it, before it is in
 * any array, to its power-up state with each of init's assignments set to
 * its value, in order, a later one over an earlier: the saved form of that
 * state goes through sprint_restore() with every clock 0, so the element
 * checks and the schema's relations apply to what the assignments build
 * together, as to a snapshot's form. The form's buffer is charged to
 * budget while it exists. A part already in an array is never changed this
 * way, so no view, trace or bundle can see the change.
 *
 * Fails as sprint_create() does, and with CM2_ERR_INVALID for an
 * assignment sprint_read() would refuse or a value outside its field's
 * width, maximum or mask, with a message naming the path, or for a state
 * the checked restore refuses, with the restore's message, which names
 * the element or the relation as it does for a snapshot (such as
 * "control[0] = 0x5: ..."); and with CM2_ERR_BUDGET or CM2_ERR_NOMEM for
 * the form. On every failure it creates nothing and leaves the budget as
 * it was.
 */
cm2_status_t	sprint_create_initialized(const sprint_config_t *config,
		    cm2_budget_t *budget, const sprint_init_t *init,
		    sprint_t **sprintp, cm2_error_t *error);

/*
 * Release the part and the charge it took from its budget; NULL is
 * allowed. The budget sprint_create() charged must still exist: the
 * part keeps a pointer to it, so whoever owns the budget destroys the
 * part first.
 */
void		sprint_destroy(sprint_t *sprint);

/* Make the part the modeled SPRINT of the array params describe. */
void		sprint_install(sprint_t *sprint, cm2_array_params_t *params);

/*
 * Whether params hold this part as sprint_install() leaves it: SPRINT
 * modeled with the part's hooks. Then part_config is the part's
 * sprint_config_t and part_self the part.
 */
bool		sprint_installed(const cm2_array_params_t *params);

/*
 * Whether the part sprint_installed() finds in params holds its power-up
 * state, every element zero, at whatever clocks the array has reached.
 * It compares the stored state, settled or not, and ignores each
 * section's settled clock: settling changes only that clock and lands
 * an address in flight, and a part with no address in flight settled to
 * any clock is the power-up part settled there. The array never takes a
 * section's clock back on a machine with SPRINT, so the settled clock
 * never lies ahead of it. Settles nothing.
 */
bool		sprint_at_power_up(const cm2_array_params_t *params);

/*
 * The word a column read at pointer p returns: bit r is bit p of
 * rows[r], p taken modulo 32. Every column read of the part equals it,
 * and readers outside the part call it instead of restating it.
 */
uint32_t	sprint_column(const uint32_t rows[32], uint32_t p);

/* The names of a field's values: names[v] names value v, or is NULL. */
typedef struct sprint_names {
	const char *const	*names;
	uint32_t		 count;
} sprint_names_t;

/*
 * One field of a SPRINT operation's INSTR layout: the SPRINT-OP value
 * whose layout holds it, its bits, its test-program name and the names of
 * its values (NULL: numbers only). sprint_instr_fields[] is the one table
 * of the layouts, which the part's decode, the test-program syntax and the
 * trace renderer read. Each layout's fields are distinct bits of INSTR and
 * have distinct names; the bits no field of a layout names are its unused
 * bits.
 */
typedef struct sprint_instr_field {
	const char		*name;
	uint32_t		 op;
	uint32_t		 shift;
	uint32_t		 width;
	const sprint_names_t	*values;
} sprint_instr_field_t;

extern const sprint_instr_field_t	sprint_instr_fields[];
extern const size_t			sprint_instr_field_count;

/* The names of SPRINT-OP's values: nop, sop, lbl, lbh, rug and isop. */
extern const sprint_names_t		sprint_op_names;

/*
 * The 32 rows and the pointer of transposer t (0 to 3, A to D) in node
 * n, from the canonical state: the part is taken from
 * array_part_settled_at(view), which settles it first, and fails as that
 * function does, with CM2_ERR_INVALID for a stale view or a machine
 * without a modeled SPRINT. CM2_ERR_INVALID too for a node beyond the
 * machine's, t above 3, or t = 3 on version 1. Records nothing.
 */
cm2_status_t	sprint_transposer(const cm2_array_view_t *view,
		    uint32_t node, uint32_t t, uint32_t rows[32],
		    uint32_t *pointer, cm2_error_t *error);

/* What a field path takes, for a reader that forms its indices. */
typedef struct sprint_path_shape {
	const char	*root_key;	/* section, block or node */
	uint32_t	 root_count;	/* the machine's elements of it */
	uint32_t	 arrays;	/* the array fields after the root */
	/* The elements in use of each, every count at least 1. */
	uint32_t	 count[SPRINT_PATH_INDICES - 1];
	uint32_t	 width;		/* the field's bits; 1 for a flag */
} sprint_path_shape_t;

/*
 * The shape of a path of length bytes on a machine of processors in
 * sections, which sprint_config_of() would accept, whose nodes have FPUs
 * of type fpu: the counts are the machine's elements in use, as
 * sprint_read() checks indices against them. CM2_ERR_INVALID naming the
 * first part of the path the schema's tables do not give, a path that
 * ends in an owner rather than a field, one through an array of which
 * the machine has no element (an FPU model it lacks), or one longer than
 * SPRINT_PATH_MAX - 1 bytes. Reads no part.
 */
cm2_status_t	sprint_path_shape(const char *path, size_t length,
		    uint32_t processors, uint32_t sections, cm2_fpu_t fpu,
		    sprint_path_shape_t *shape, cm2_error_t *error);

/*
 * One element of the canonical state, by its path and indices, as the
 * saved form holds it: the part taken from array_part_settled_at(view),
 * which settles it first, failing as that function does.
 * CM2_ERR_INVALID too for a path sprint_path_shape() refuses, an index
 * past its count, or an element past its live count, such as the FPU
 * model the machine lacks. Records nothing.
 */
cm2_status_t	sprint_read(const cm2_array_view_t *view, const char *path,
		    const uint32_t indices[SPRINT_PATH_INDICES],
		    uint64_t *value, cm2_error_t *error);

/*
 * Elements of the canonical state as the saved form holds them, taken
 * from array_part_settled_at(view) as sprint_transposer() takes them:
 * node n's SPRINT chip, section s's control and block b's written bits.
 * CM2_ERR_INVALID for an index beyond the machine's, besides that
 * function's failures. Record nothing.
 */
cm2_status_t	sprint_node_state(const cm2_array_view_t *view,
		    uint32_t node, sprint_node_t *element, cm2_error_t *error);
cm2_status_t	sprint_control_state(const cm2_array_view_t *view,
		    uint32_t section, sprint_control_t *element,
		    cm2_error_t *error);
cm2_status_t	sprint_block_state(const cm2_array_view_t *view,
		    uint32_t block, sprint_block_t *element,
		    cm2_error_t *error);

/*
 * Whether every block of each section holds equal control, and every
 * block's arming summary is what its nodes' enables arm. It compares the
 * blocks as they stand, which settling never makes unequal, so it settles
 * nothing.
 */
bool		sprint_check_control(const sprint_t *sprint);

/*
 * The saved form of the canonical state: the part taken from
 * array_part_settled_at(view), which settles it first, then the
 * generated encode of the part's root owner. Fails as that function
 * does, writing nothing. sprint_saved_max_bytes() bounds the form for
 * the machine's context, which it reads alone.
 */
cm2_status_t	sprint_save(const cm2_array_view_t *view,
		    const cm2_schema_writer_t *writer, cm2_error_t *error);
size_t		sprint_saved_max_bytes(const sprint_t *sprint);

/*
 * Restore the part, fresh from sprint_create(), from a saved form, with
 * clocks[s] each section's restored count of clocked bundles: the
 * generated checked restore, which compares the parameters with the
 * machine's (CM2_ERR_MISMATCH), parses every element and checks the
 * schema's relations (CM2_ERR_INVALID), naming the field or relation; then
 * the block facts that are not state are rebuilt. After a failure the part
 * holds a partial state, and the caller discards the machine.
 */
cm2_status_t	sprint_restore(sprint_t *sprint, const uint64_t *clocks,
		    const uint8_t *bytes, size_t length, cm2_error_t *error);

#endif /* CM2_SPRINT_SPRINT_H */

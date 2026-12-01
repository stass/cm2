/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The router part: the router's state, its registers, the view, the values
 * the chips read from it, and ROUTE, which advances every router of the
 * ROUTE's sections through the stages of router_heart.c and
 * router_delivery.c. A ROUTE outside what the model covers stops as
 * part-unmodeled, through the router's action "route outside the model",
 * so no bundle runs on an approximation: snarf code 4, and a backward
 * ROUTE outside the limits BWD-ROUTE keeps to: no decision cycle, check
 * either, and snarf 0 or 5.
 *
 * State. One router_chip_t per chip, generated from router.schema. Its
 * router_deferred owner holds the latches LOADA and STORE load;
 * router_view() is their one reader, applying the section's pending field,
 * so every action, value and register read works from the view. The router
 * changes only in its own actions, a ROUTE or a RUG write of a router
 * register, the only cycles in which the step calls its hooks; a receive
 * writes each chip of its range's next state whole, from the chip's view,
 * and commit copies the range.
 *
 * Locality. Every action is node-local: a chip's router reads only its own
 * state, its chip's planes and lanes through the step and its section's
 * pending field, and drives nothing; the chips drive every pin with the
 * values the value hook gives them.
 *
 * Counts. A chip kind's rows B, injector rows I, combining rows K and
 * match boxes M bound every row index; the fields are the Boxer's width,
 * and the check hooks refuse bits beyond the configured kind's counts.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/budget.h>
#include <cm2/error.h>
#include <cm2/inference.h>

#include "array/array_tables.h"
#include "array/part.h"
#include "core/internal.h"
#include "core/schema.h"
#include "net/net.h"
#include "net/router_impl.h"
#include "net/router_state_gen.h"

#define ITEM(name)	ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_##name)

/* What a chip gives its router in a ROUTE, as the state before it holds. */
typedef struct route_inputs {
	uint16_t	r;		/* R of the chip's processors */
	uint16_t	cube_in;	/* Cube-In 0-11, the wires' bits */
	uint16_t	request;	/* REQUEST, the flag-6 plane */
} route_inputs_t;

struct router {
	router_context_t	 context;
	router_counts_t		 counts;
	router_state_t		*current;
	router_state_t		*next;
	cm2_budget_t		*budget;
	uint64_t		 charge;
};

static void	router_decode(const void *config,
		    const cm2_cycle_fields_t *fields, array_part_cycle_t *slot);
static void	router_receive(void *self, array_step_t *step,
		    array_range_t range);
static void	router_commit(void *self, array_range_t range);
static void	router_discard(void *self);
static bool	router_idle(const void *self);
static uint16_t	router_value(const void *self, array_step_t *step,
		    array_part_value_t what, uint32_t chip, uint32_t arg);
static bool	router_differs(const void *self, const void *other,
		    cm2_schema_difference_t *difference);
static void	router_encode(const void *self, const cm2_schema_writer_t *out);
static cm2_status_t	router_restore(void *self, const uint64_t *clocks,
			    const uint8_t *bytes, size_t length,
			    cm2_error_t *error);
static size_t	router_max_bytes(const void *self);

static void	record_route(array_step_t *step);
static router_view_t	chip_view(const router_t *router, array_step_t *step,
			    uint32_t chip);
static uint16_t	chip_plane(array_step_t *step, uint32_t chip,
		    cm2_array_plane_t plane);
static void	record_parity_cube3(array_step_t *step,
		    const router_view_t *view, uint32_t chip);
static bool	route_outside_model(const array_route_t *route,
		    const router_view_t *view);
static void	route_forward(const router_t *router, array_step_t *step,
		    uint32_t chip, const router_view_t *view,
		    const router_parity_command_t *command,
		    router_chip_t *next);
static void	route_backward(const router_t *router, array_step_t *step,
		    uint32_t chip, const router_view_t *view,
		    const router_parity_command_t *command,
		    router_chip_t *next);
static void	write_snarf(const router_snarf_t *snarf, router_live_t *next);
static void	check_parity(const router_t *router, array_step_t *step,
		    uint32_t chip, const router_view_t *view,
		    const router_parity_command_t *command, uint32_t present);
static void	write_chip(const router_t *router, array_step_t *step,
		    uint32_t chip, router_chip_t *next);
static uint16_t	register_value(const router_t *router,
		    const router_view_t *view, uint32_t reg);
static void	register_write(const router_t *router, uint32_t reg,
		    uint16_t value, router_chip_t *next);
static void	range_chips(const router_t *router, array_range_t range,
		    uint32_t *first, uint32_t *end);

const cm2_array_part_ops_t router_part_ops = {
	.reach = CM2_ARRAY_REACH_OWN_SECTION,
	.decode = router_decode,
	.receive = router_receive,
	.commit = router_commit,
	.discard = router_discard,
	.idle = router_idle,
	.value = router_value,
	.differs = router_differs,
	.encode = router_encode,
	.restore = router_restore,
	.layout = router_state_layout,
	.max_bytes = router_max_bytes,
};

/*
 * The router's declarations. A ROUTE may raise part-unmodeled, which names
 * this action, for a ROUTE outside the model; the declaration is named for
 * that case. It declares error code 0, router message parity, which a
 * checking parity unit raises, and the memory read of its receive, which
 * takes the resolved data lanes through array_step_lanes(). A RUG write
 * of a router register reads the latch the write moves into the
 * register. Every router action takes its fields from INSTR, ROUTE's
 * cycle, check, XOR and snarf fields or the RUG's operation and
 * register, so each declares reads_instr.
 */
static const array_action_t route_action = {
	.name = "route outside the model",
	.use = ARRAY_PART_USE_OBSERVABLE, .part = CM2_ARRAY_PART_ROUTER,
	.stops = ARRAY_STOP_BIT(ARRAY_STOP_PART_UNMODELED),
	.reads_instr = true,
	.errors = ARRAY_ERROR_BIT(ARRAY_ERROR_ROUTER), .node_local = true,
	.reads = ITEM(R) | ITEM(CUBE_IN) | ITEM(FLAG6) | ITEM(MEMORY),
};

static const array_action_t write_from_a_action = {
	.name = "router register write from a",
	.use = ARRAY_PART_USE_INTERNAL, .part = CM2_ARRAY_PART_ROUTER,
	.node_local = true, .reads = ITEM(A), .reads_instr = true,
};

static const array_action_t write_from_c_action = {
	.name = "router register write from c",
	.use = ARRAY_PART_USE_INTERNAL, .part = CM2_ARRAY_PART_ROUTER,
	.node_local = true, .reads = ITEM(C), .reads_instr = true,
};

cm2_status_t
router_create(const cm2_array_params_t *params, router_t **routerp,
    cm2_error_t *error)
{
	uint64_t charge = sizeof(router_t) + 2 * sizeof(router_state_t);
	router_t *router;
	cm2_status_t status;

	*routerp = NULL;
	status = cm2_budget_charge(params->budget, CM2_RESOURCE_HOST_MEMORY,
	    charge, error);
	if (status != CM2_OK)
		return (status);
	router = calloc(1, sizeof(*router));
	if (router != NULL) {
		router->current = calloc(1, sizeof(router_state_t));
		router->next = calloc(1, sizeof(router_state_t));
	}
	if (router == NULL || router->current == NULL || router->next == NULL) {
		if (router != NULL) {
			free(router->current);
			free(router->next);
		}
		free(router);
		cm2_budget_release(params->budget, CM2_RESOURCE_HOST_MEMORY,
		    charge);
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "out of memory for the router"));
	}
	router->context.chips = params->processors / 16;
	router->context.kind = params->chip_kinds[0];
	router->counts = router_counts_of(router->context.kind);
	router->budget = params->budget;
	router->charge = charge;
	router_state_reset(router->current, &router->context,
	    ROUTER_STATE_RESET_POWER_UP);
	router->current->kind = router->context.kind;
	router->current->chips = router->context.chips;
	*routerp = router;
	return (CM2_OK);
}

void
router_destroy(router_t *router)
{
	if (router == NULL)
		return;
	cm2_budget_release(router->budget, CM2_RESOURCE_HOST_MEMORY,
	    router->charge);
	free(router->current);
	free(router->next);
	free(router);
}

router_state_t *
router_current(router_t *router)
{
	return (router->current);
}

cm2_status_t
net_install(cm2_array_params_t *params, net_parts_t *parts,
    cm2_error_t *error)
{
	cm2_status_t status;

	parts->cube = NULL;
	parts->router = NULL;
	status = array_validate_params(params, error);
	if (status != CM2_OK)
		return (status);
	status = cube_create(params, &parts->cube, error);
	if (status != CM2_OK)
		return (status);
	status = router_create(params, &parts->router, error);
	if (status != CM2_OK) {
		cube_destroy(parts->cube);
		parts->cube = NULL;
		return (status);
	}
	params->part_state[CM2_ARRAY_PART_CUBE_WIRES] = CM2_ARRAY_PART_MODELED;
	params->part_ops[CM2_ARRAY_PART_CUBE_WIRES] = &cube_part_ops;
	params->part_config[CM2_ARRAY_PART_CUBE_WIRES] = parts->cube;
	params->part_self[CM2_ARRAY_PART_CUBE_WIRES] = parts->cube;
	params->part_state[CM2_ARRAY_PART_ROUTER] = CM2_ARRAY_PART_MODELED;
	params->part_ops[CM2_ARRAY_PART_ROUTER] = &router_part_ops;
	params->part_config[CM2_ARRAY_PART_ROUTER] = parts->router;
	params->part_self[CM2_ARRAY_PART_ROUTER] = parts->router;
	return (CM2_OK);
}

bool
net_installed(const cm2_array_params_t *params)
{
	return (params->part_state[CM2_ARRAY_PART_ROUTER] ==
	    CM2_ARRAY_PART_MODELED &&
	    params->part_ops[CM2_ARRAY_PART_ROUTER] == &router_part_ops &&
	    params->part_state[CM2_ARRAY_PART_CUBE_WIRES] ==
	    CM2_ARRAY_PART_MODELED &&
	    params->part_ops[CM2_ARRAY_PART_CUBE_WIRES] == &cube_part_ops);
}

bool
net_at_power_up(const cm2_array_params_t *params)
{
	const router_t *router = params->part_self[CM2_ARRAY_PART_ROUTER];
	cm2_schema_difference_t difference;
	router_chip_t power_up;

	router_chip_reset(&power_up, &router->context,
	    ROUTER_CHIP_RESET_POWER_UP);
	for (uint32_t chip = 0; chip < router->context.chips; chip++) {
		bzero(&difference, sizeof(difference));
		if (router_chip_differs(&router->current->chip[chip], &power_up,
		    &router->context, CM2_SCHEMA_COMPARED, &difference))
			return (false);
	}
	return (true);
}

void
net_release(net_parts_t *parts)
{
	router_destroy(parts->router);
	cube_destroy(parts->cube);
	parts->router = NULL;
	parts->cube = NULL;
}

/*
 * The view: a LOADA or a STORE since the router's last action has copied
 * RBP into RBI; a LOADA has latched the last exit bits into heart-out and
 * copied each parity unit's first latch into its second; a STORE has
 * loaded the parity command from its CUBE field (inference
 * router-transfers).
 */
router_view_t
router_view(const router_chip_t *chip, uint8_t pending)
{
	router_view_t view = { .live = &chip->live, .deferred = chip->deferred };

	if ((pending & (CM2_ARRAY_ROUTER_PENDING_LOADA |
	    CM2_ARRAY_ROUTER_PENDING_STORE)) != 0)
		view.deferred.rbi = chip->live.rbp;
	if ((pending & CM2_ARRAY_ROUTER_PENDING_LOADA) != 0) {
		view.deferred.heart_out = chip->live.exit[0];
		view.deferred.parity_out_2 = chip->live.parity_out;
		view.deferred.parity_in_2 = chip->live.parity_in;
	}
	if ((pending & CM2_ARRAY_ROUTER_PENDING_STORE) != 0)
		view.deferred.parity_cmd = (uint8_t)((pending &
		    CM2_ARRAY_ROUTER_PENDING_CUBE_MASK) >>
		    CM2_ARRAY_ROUTER_PENDING_CUBE_SHIFT);
	return (view);
}

/*
 * The router acts in its actions, a ROUTE and a RUG write (W-A or W-C) of
 * a router register (array_router_action()); a write's action reads the
 * latch the write moves, A under W-A and C under W-C.
 */
static void
router_decode(const void *config CM2_UNUSED,
    const cm2_cycle_fields_t *fields, array_part_cycle_t *slot)
{
	slot->acts = array_router_action(fields);
	if (!slot->acts)
		return;
	if (fields->cm_op == ARRAY_OP_ROUTE)
		slot->action = route_action;
	else if (instr_get(fields->instr, INSTR_RUG_AC) != 0)
		slot->action = write_from_a_action;
	else
		slot->action = write_from_c_action;
}

/*
 * A router action's receive, chip by chip over the range: the next state
 * starts as the chip's view, then the action's own change, a ROUTE's or
 * a register write's. The step calls it only where the router's slot
 * acts (array_selection_t.hook_parts): a cycle that only reads the
 * router's values calls no hook.
 */
static void
router_receive(void *self, array_step_t *step, array_range_t range)
{
	router_t *router = self;
	const array_cycle_t *cycle = array_step_cycle(step);
	uint32_t first, end;

	if (cycle->op == ARRAY_OP_ROUTE)
		record_route(step);

	range_chips(router, range, &first, &end);
	for (uint32_t chip = first; chip < end; chip++) {
		router_view_t view = chip_view(router, step, chip);
		router_chip_t *next = &router->next->chip[chip];
		const router_parity_command_t *command =
		    router_parity_command(view.deferred.parity_cmd);

		next->live = *view.live;
		next->deferred = view.deferred;
		if (cycle->op != ARRAY_OP_ROUTE) {
			write_chip(router, step, chip, next);
			continue;
		}
		if (route_outside_model(&cycle->u.route, &view)) {
			array_raise(step, &cycle->parts.slot[
			    CM2_ARRAY_PART_ROUTER].action,
			    ARRAY_STOP_PART_UNMODELED, chip);
			continue;
		}
		record_parity_cube3(step, &view, chip);

		/*
		 * Every ROUTE that runs moves the ejector, whatever its
		 * direction, before the direction's own steps, which leave
		 * the stages alone.
		 */
		router_eject_shift(&router->counts, &view,
		    (route_snarf_t)cycle->u.route.snarf,
		    next->live.eject_stage);
		if (view.live->backward)
			route_backward(router, step, chip, &view, command,
			    next);
		else
			route_forward(router, step, chip, &view, command,
			    next);
	}
}

/*
 * The readings a ROUTE's result rests on, which the decoded cycle alone
 * decides: power-up-zero, since a hidden latch may keep its power-up
 * value; the forward data path, the address checker, the match boxes
 * and the combiner, and the parity units, which act in every ROUTE; the
 * decision rule in a decision cycle; and the direct write of the router
 * output where the ROUTE writes its half. Those that a chip's state
 * decides (the grant, the Boxer's parity check) are recorded where a
 * chip meets them. The ejector's stages, which every ROUTE shifts, are
 * observable only through the route bus, so a forward read of the bus
 * records router-eject (router_value()) and a ROUTE does not. The record
 * may name a reading no result needed, but never misses one that a
 * result the chips observe rests on.
 */
static void
record_route(array_step_t *step)
{
	const array_cycle_t *cycle = array_step_cycle(step);

	array_record(step, CM2_INFERENCE_POWER_UP_ZERO, CM2_ARRAY_NO_CHIP);
	array_record(step, CM2_INFERENCE_ROUTER_HEART_PATH, CM2_ARRAY_NO_CHIP);
	array_record(step, CM2_INFERENCE_ROUTER_SNARF, CM2_ARRAY_NO_CHIP);
	array_record(step, CM2_INFERENCE_ROUTER_COMBINE, CM2_ARRAY_NO_CHIP);
	array_record(step, CM2_INFERENCE_ROUTER_PARITY, CM2_ARRAY_NO_CHIP);
	if (router_decision_cycle(cycle->u.route.cycle))
		array_record(step, CM2_INFERENCE_ROUTER_HEART_DECISION,
		    CM2_ARRAY_NO_CHIP);
	if ((array_route_output_half(cycle) == ARRAY_BUS_LO ?
	    cycle->write.lo : cycle->write.hi))
		array_record(step, CM2_INFERENCE_ROUTER_BUFFER_WRITE,
		    CM2_ARRAY_NO_CHIP);
}

/*
 * Record router-parity-cube3 on a chip whose view holds a parity command
 * with CUBE<3> set. A result computed under that command rests on the
 * router ignoring CUBE<3> (router_parity_command()).
 */
static void
record_parity_cube3(array_step_t *step, const router_view_t *view,
    uint32_t chip)
{
	if (view->deferred.parity_cmd >= ROUTER_PARITY_COMMANDS)
		array_record(step, CM2_INFERENCE_ROUTER_PARITY_CUBE3, chip);
}

/*
 * Whether a ROUTE on a chip lies outside what the model covers, so that
 * it must stop as part-unmodeled through the router's action, the stop
 * discarding what the receive wrote. Snarf code 4 is reserved. A
 * backward ROUTE must keep to the limits no source goes beyond: no
 * decision cycle, check either and snarf 0 or 5, as BWD-ROUTE issues
 * it. The last cycle sets no limit: a backward ROUTE shifts every column
 * whatever it was (inference router-heart-backward).
 */
static bool
route_outside_model(const array_route_t *route, const router_view_t *view)
{
	if (route->snarf == ROUTE_SNARF_RESERVED)
		return (true);
	if (!view->live->backward)
		return (false);
	return (router_decision_cycle(route->cycle) ||
	    route->check != ROUTE_CHECK_EITHER ||
	    (route->snarf != ROUTE_SNARF_NONE &&
	    route->snarf != ROUTE_SNARF_MATCH));
}

/*
 * One forward ROUTE on one chip, under the view's parity command. Each
 * step is a function of the view, the state before the ROUTE and the
 * values of the steps above it, and returns its results; the next state
 * takes them in step order, so where the snarf action sets a field an
 * earlier step set, the snarf action's value stands.
 *
 *  1. Inputs: R, Cube-In and REQUEST, and the ROUTE's fields.
 *  2. The rows' inputs, and what enters column 0: the rows' inputs, or
 *     under a parity select the input-end unit's second latch. The
 *     input-end parity unit takes the rows' inputs.
 *  3. The heart: every column shifts, holds or releases, and the bits
 *     leaving column 11 are this ROUTE's exit bits.
 *  4. The decisions of a decision cycle, from the latches after the
 *     shift.
 *  5. The combiner on the view's heart-out: the router output, which the
 *     chips drove from the same view, and the combiner latches it leaves.
 *  6. The match boxes compare the view's heart-out.
 *  7. The address checker checks the exit bits; then the snarf action.
 *  8. The output-end parity unit on the view's heart-out.
 *  9. RBP takes the half of the buffer word odd names.
 *
 * The router output is computed here from the view rather than read back
 * from the written half of the data lanes, where the chips drove the same
 * value: the combination must run here anyway for its latches.
 */
static void
route_forward(const router_t *router, array_step_t *step, uint32_t chip,
    const router_view_t *view, const router_parity_command_t *command,
    router_chip_t *next)
{
	const router_counts_t *counts = &router->counts;
	const array_route_t *route = &array_step_cycle(step)->u.route;
	const router_live_t *live = view->live;
	uint32_t heart_out = view->deferred.heart_out;
	router_combination_t combination;
	route_inputs_t chip_inputs;
	heart_cells_t cells;
	router_snarf_t snarf;
	uint32_t row_inputs, column0_input, exit_bits, checking, next_exit;
	uint32_t lanes;
	uint16_t dimension[ROUTER_COLUMNS];
	uint16_t boxes;

	/* The chip's inputs. */
	chip_inputs.r = chip_plane(step, chip, CM2_ARRAY_PLANE_R);
	chip_inputs.cube_in = chip_plane(step, chip, CM2_ARRAY_PLANE_CUBE_IN);
	chip_inputs.request = chip_plane(step, chip, CM2_ARRAY_PLANE_FLAG6);
	if (chip_inputs.request != 0)
		array_record(step, CM2_INFERENCE_ROUTER_GRANT,
		    CM2_ARRAY_NO_CHIP);

	/* The rows' inputs, and what enters column 0 after a select. */
	row_inputs = router_row_inputs(counts, view, chip_inputs.r,
	    chip_inputs.request);
	column0_input = command->select_forward ?
	    view->deferred.parity_in_2 : row_inputs;

	/* The heart, and its decisions from the latches after the shift. */
	exit_bits = router_heart_forward(counts, live, column0_input,
	    chip_inputs.cube_in, &cells);

	bcopy(live->dimension, dimension, sizeof(dimension));
	router_heart_decide(counts, live, &cells, route->cycle, dimension);

	/* The combiner and the match boxes, on the view's heart-out. */
	router_combine(counts, view, &combination);
	boxes = router_compare_boxes(counts, live, heart_out);

	/*
	 * The check; and for latch cell address, the exit bits the next
	 * ROUTE would produce: what column 11 would pass on from the state
	 * this ROUTE leaves, its latches, its register and the mode this
	 * ROUTE's cycle field gives it. The wire's bit enters only the
	 * bottom row, which has no cell address (B - 1 >= K on every
	 * kind), so it is taken as 0.
	 */
	checking = router_check(counts, live->checking,
	    (route_check_t)route->check, exit_bits);
	next_exit = 0;
	if (route->snarf == ROUTE_SNARF_LATCH_CELL_ADDRESS)
		next_exit = router_column_pass(counts, ROUTER_COLUMNS - 1,
		    cells.s[ROUTER_COLUMNS - 1], cells.h[ROUTER_COLUMNS - 1],
		    dimension[ROUTER_COLUMNS - 1], route->cycle, 0);
	snarf = router_snarf(counts, (route_snarf_t)route->snarf, view,
	    checking, exit_bits, next_exit);

	/* The buffer word, whose half odd names RBP takes. */
	lanes = array_step_lanes(step, chip);

	/* The next state, in step order. */
	next->live.parity_in = (uint8_t)router_parity_next(
	    view->deferred.parity_in_2, row_inputs, command->clear_in);
	bcopy(cells.s, next->live.cell_s, sizeof(cells.s));
	bcopy(cells.h, next->live.cell_h, sizeof(cells.h));
	next->live.exit[1] = live->exit[0];
	next->live.exit[0] = (uint8_t)exit_bits;
	next->live.last_cycle = route->cycle;
	bcopy(dimension, next->live.dimension, sizeof(dimension));
	next->live.output = combination.output;
	next->live.max_dropped = combination.max_dropped;
	bcopy(combination.add_carry, next->live.add_carry,
	    sizeof(combination.add_carry));
	next->live.match_box = boxes;
	next->live.checking = (uint8_t)checking;
	write_snarf(&snarf, &next->live);
	next->live.parity_out = (uint8_t)router_parity_next(
	    view->deferred.parity_out_2, heart_out, command->clear_out);
	if (command->latch_bwd_msgp)
		next->live.bwd_msgp = (uint8_t)row_inputs;
	next->live.rbp = (uint8_t)(route->odd ? lanes >> 8 : lanes);

	check_parity(router, step, chip, view, command, live->fwd_msgp);
}

/*
 * One backward ROUTE on one chip (inference router-heart-backward), under
 * the view's parity command and within the limits route_outside_model()
 * checks: no column decides, and every column shifts whatever the last
 * cycle field. The steps, each a function of the view, the state before
 * the ROUTE and the steps above it, with the next state written in step
 * order:
 *
 *  1. Inputs: R and Cube-In.
 *  2. The entry: the rows' replies, and what E latches after a parity
 *     select.
 *  3. The heart: every S takes what its column passes on backward, every
 *     H the wire's bit in its valved rows, E the entry; the exit bits
 *     are E as it stood, but the bottom row takes Cube-In[11] where
 *     column 11 merges its bottom row.
 *  4. The address checker under check either, which passes every bit,
 *     so router_check() returns checking unchanged (it holds only the
 *     combining rows' bits); then the snarf action, 0 or match. Match
 *     sets matched, so that the replayed boxes fold the rows again, and
 *     resets the combiner, clearing max_dropped and add_carry. The next
 *     exit bits passed to router_snarf() are 0: only latch cell address
 *     reads them, and it lies outside the backward limits.
 *  5. The parity units: the output-end unit on the replies, the
 *     input-end unit on the bits leaving column 0.
 *  6. RBP takes the half of the buffer word odd names.
 *
 * The router output, which the chips drove from the same view, is the bits
 * leaving column 0 in this ROUTE, the S(0) the heart step computes. The
 * dimension registers, the match boxes and the combiner's latches other
 * than those match resets do not change.
 */
static void
route_backward(const router_t *router, array_step_t *step, uint32_t chip,
    const router_view_t *view, const router_parity_command_t *command,
    router_chip_t *next)
{
	const router_counts_t *counts = &router->counts;
	const array_route_t *route = &array_step_cycle(step)->u.route;
	const router_live_t *live = view->live;
	router_entry_t entry;
	heart_cells_t cells;
	router_snarf_t snarf;
	uint32_t leaving, exit_bits, checking, lanes;
	uint16_t r, cube_in;

	array_record(step, CM2_INFERENCE_ROUTER_HEART_BACKWARD,
	    CM2_ARRAY_NO_CHIP);

	/* The chip's inputs. */
	r = chip_plane(step, chip, CM2_ARRAY_PLANE_R);
	cube_in = chip_plane(step, chip, CM2_ARRAY_PLANE_CUBE_IN);

	/* The entry, and the heart. */
	entry = router_backward_entry(counts, view, r);
	leaving = router_output_rows(counts, view);
	exit_bits = router_heart_backward(counts, live, cube_in, &cells);

	/* The check, which under either keeps every detector. */
	checking = router_check(counts, live->checking,
	    (route_check_t)route->check, exit_bits);
	snarf = router_snarf(counts, (route_snarf_t)route->snarf, view,
	    checking, exit_bits, 0);

	/* The buffer word, whose half odd names RBP takes. */
	lanes = array_step_lanes(step, chip);

	/* The next state, in step order. */
	bcopy(cells.s, next->live.cell_s, sizeof(cells.s));
	bcopy(cells.h, next->live.cell_h, sizeof(cells.h));
	next->live.bwd_entry = (uint8_t)entry.latched;
	next->live.exit[1] = live->exit[0];
	next->live.exit[0] = (uint8_t)exit_bits;
	next->live.last_cycle = route->cycle;
	next->live.output = (uint8_t)leaving;
	next->live.checking = (uint8_t)checking;
	write_snarf(&snarf, &next->live);
	next->live.parity_out = (uint8_t)router_parity_next(
	    view->deferred.parity_out_2, entry.replies, command->clear_out);
	next->live.parity_in = (uint8_t)router_parity_next(
	    view->deferred.parity_in_2, leaving, command->clear_in);
	if (command->latch_bwd_msgp)
		next->live.bwd_msgp = (uint8_t)leaving;
	next->live.rbp = (uint8_t)(route->odd ? lanes >> 8 : lanes);

	check_parity(router, step, chip, view, command, live->bwd_msgp);
}

/* The receive's write of the fields a snarf action sets. */
static void
write_snarf(const router_snarf_t *snarf, router_live_t *next)
{
	if ((snarf->sets & ROUTER_SNARF_SETS_EMPTY_P) != 0)
		next->empty_p = snarf->empty_p;
	if ((snarf->sets & ROUTER_SNARF_SETS_CHECKING) != 0)
		next->checking = snarf->checking;
	if ((snarf->sets & ROUTER_SNARF_SETS_FWD_MSGP) != 0)
		next->fwd_msgp = snarf->fwd_msgp;
	if ((snarf->sets & ROUTER_SNARF_SETS_MATCH_BOX) != 0)
		next->match_box = snarf->match_box;
	if ((snarf->sets & ROUTER_SNARF_SETS_MATCHED) != 0)
		next->matched = snarf->matched;
	if ((snarf->sets & ROUTER_SNARF_SETS_COMBINER) != 0) {
		next->max_dropped = 0;
		bzero(next->add_carry, sizeof(next->add_carry));
	}
	if ((snarf->sets & ROUTER_SNARF_SETS_CELL_ADDRESS) != 0)
		bcopy(snarf->cell_address, next->cell_address,
		    sizeof(snarf->cell_address));
	if ((snarf->sets & ROUTER_SNARF_SETS_DELIVER_P) != 0)
		next->deliver_p = snarf->deliver_p;
}

/*
 * The parity units that check under the ROUTE's parity command raise the
 * message-parity error, code 0, on the chip where their second latch, as
 * the last LOADA copied it, is 1 in a row whose message-present bit is
 * set: fwd_msgp forward, bwd_msgp backward, both as the view holds them
 * (router_parity_fails()). The units' bits in this ROUTE enter only
 * their first latches, which the next LOADA copies into the second.
 *
 * A Boxer checks in ROUTE like the other kinds. The erratum by which it
 * checks on the instructions after the enabling STORE is not reproduced,
 * and every Boxer ROUTE that checks records router-parity-boxer.
 */
static void
check_parity(const router_t *router, array_step_t *step, uint32_t chip,
    const router_view_t *view, const router_parity_command_t *command,
    uint32_t present)
{
	const array_action_t *action =
	    &array_step_cycle(step)->parts.slot[CM2_ARRAY_PART_ROUTER].action;
	bool fails = false;

	if (!command->check_in && !command->check_out)
		return;
	if (router->context.kind == CM2_CHIP_BOXER)
		array_record(step, CM2_INFERENCE_ROUTER_PARITY_BOXER,
		    CM2_ARRAY_NO_CHIP);
	if (command->check_in &&
	    router_parity_fails(view->deferred.parity_in_2, present))
		fails = true;
	if (command->check_out &&
	    router_parity_fails(view->deferred.parity_out_2, present))
		fails = true;
	if (fails)
		(void)array_raise_error(step, action, ARRAY_ERROR_ROUTER, chip);
}

/*
 * A RUG write of a router register on one chip, from the latch the
 * write moves into the register: A under W-A, C under W-C (router_decode
 * acts only on those two).
 */
static void
write_chip(const router_t *router, array_step_t *step, uint32_t chip,
    router_chip_t *next)
{
	const array_cycle_t *cycle = array_step_cycle(step);
	cm2_array_plane_t source = cycle->u.rug.op == ARRAY_RUG_W_A ?
	    CM2_ARRAY_PLANE_A : CM2_ARRAY_PLANE_C;

	register_write(router, cycle->u.rug.reg,
	    chip_plane(step, chip, source), next);
}
/*
 * Commit copies the range's chips, which the range's receive wrote whole,
 * from next to current.
 */
static void
router_commit(void *self, array_range_t range)
{
	router_t *router = self;
	uint32_t first, end;

	range_chips(router, range, &first, &end);
	bcopy(&router->next->chip[first], &router->current->chip[first],
	    (end - first) * sizeof(router_chip_t));
}

/*
 * A stop discards nothing: a range's next state is written whole by its
 * receive before it is committed, so what a stopped step wrote is never
 * read.
 */
static void
router_discard(void *self CM2_UNUSED)
{
}

/* A router changes only in its own actions, and an idle bundle is none. */
static bool
router_idle(const void *self CM2_UNUSED)
{
	return (true);
}

/*
 * A value the chips read, from the chip's view. Every read records
 * power-up-zero. Every value is defined in every state, so no read
 * stops. Every forward read of the route bus records router-eject,
 * whatever deliver-p and the stages hold: its value rests on the
 * ejector's stage count and on where deliver-p gates them, which no
 * source settles, so every read that could depend on them names the
 * inference, even one whose value would be the same under any reading.
 */
static uint16_t
router_value(const void *self, array_step_t *step, array_part_value_t what,
    uint32_t chip, uint32_t arg)
{
	const router_t *router = self;
	router_view_t view;
	uint16_t request;

	if (chip >= router->context.chips) {
		array_fail(step, "a router value of chip %u, beyond the "
		    "machine's %u", chip, router->context.chips);
		return (0);
	}
	view = chip_view(router, step, chip);
	array_record(step, CM2_INFERENCE_POWER_UP_ZERO, CM2_ARRAY_NO_CHIP);
	switch (what) {
	case ARRAY_VALUE_FLAG6:
		/* NOT REQUEST OR granted (inference router-grant). */
		array_record(step, CM2_INFERENCE_ROUTER_GRANT,
		    CM2_ARRAY_NO_CHIP);
		request = chip_plane(step, chip, CM2_ARRAY_PLANE_FLAG6);
		return ((uint16_t)(~request | router_grant(&router->counts,
		    &view, request, false, NULL)));
	case ARRAY_VALUE_ROUTE_BUS:
		if (view.live->backward) {
			array_record(step, CM2_INFERENCE_ROUTER_HEART_BACKWARD,
			    CM2_ARRAY_NO_CHIP);
			array_record(step, CM2_INFERENCE_ROUTER_GRANT,
			    CM2_ARRAY_NO_CHIP);
		} else {
			array_record(step, CM2_INFERENCE_ROUTER_EJECT,
			    CM2_ARRAY_NO_CHIP);
		}
		request = chip_plane(step, chip, CM2_ARRAY_PLANE_FLAG6);
		return (router_route_bus(&router->counts, &view, request));
	case ARRAY_VALUE_RUG:
		if (arg >= RUG_REG_COUNT || !array_rug_is_router(arg)) {
			array_fail(step, "a router register read of register "
			    "%u, which is not the router's", arg);
			return (0);
		}
		array_record(step, CM2_INFERENCE_RUG_UNUSED_BITS,
		    CM2_ARRAY_NO_CHIP);
		return (register_value(router, &view, arg));
	case ARRAY_VALUE_WIRE_OUT:
		if (view.live->backward) {
			/*
			 * Wire 11 carries the bottom bit the next ROUTE's
			 * entry takes, RBP's or, under a parity select, the
			 * output-end unit's first latch's (backward_wires()).
			 */
			array_record(step, CM2_INFERENCE_ROUTER_HEART_BACKWARD,
			    CM2_ARRAY_NO_CHIP);
			array_record(step, CM2_INFERENCE_ROUTER_PARITY,
			    CM2_ARRAY_NO_CHIP);
			record_parity_cube3(step, &view, chip);
		} else {
			array_record(step, CM2_INFERENCE_ROUTER_HEART_PATH,
			    CM2_ARRAY_NO_CHIP);
		}
		return (router_heart_wires(&router->counts, &view));
	case ARRAY_VALUE_ROUTER_OUTPUT:
		return (router_output_word(router_output_rows(&router->counts,
		    &view)));
	case ARRAY_VALUE_MESSAGE_PRESENT:
		/*
		 * The chips record router-message-present where they drive
		 * the term onto their global pin; a front-panel strobe reads
		 * it as an observation and records nothing.
		 */
		return (view.live->fwd_msgp != 0 ? 1 : 0);
	case ARRAY_VALUE_IO_LINE:	/* the I/O system's value */
	case ARRAY_VALUE_COUNT:
		break;
	}
	array_fail(step, "router value %d out of range", (int)what);
	return (0);
}

/*
 * The router's registers: each register's fields, in BETA's order from bit
 * 0 [BETA pp. 15-17], each a field of the chip's state with its width on
 * the configured kind. A register shows exactly these fields of the view;
 * its unused bits read 0 and writes ignore them (inference
 * rug-unused-bits). The one table both the register read and the register
 * write walk.
 */
typedef enum field_width {
	WIDTH_ROWS,		/* B */
	WIDTH_TWO_ROWS,		/* 2B: a dimension register */
	WIDTH_COMBINING,	/* K */
	WIDTH_INJECTORS,	/* I */
	WIDTH_BOXES,		/* M */
	WIDTH_CELL,		/* 4 for combining row arg, else 0 */
	WIDTH_FIXED		/* arg bits on every kind */
} field_width_t;

typedef struct register_field {
	uint8_t		reg;
	uint8_t		width;		/* field_width_t */
	uint8_t		arg;		/* WIDTH_CELL's row, WIDTH_FIXED's bits */
	uint8_t		size;		/* of the state field: 1 or 2 bytes */
	uint16_t	offset;		/* of the state field in router_chip_t */
} register_field_t;

#define ROUTER_REGISTER_FIELDS(X)					\
	X(0, live.empty_p, WIDTH_ROWS, 0)				\
	X(0, live.eject_p, WIDTH_COMBINING, 0)				\
	X(2, live.match_box, WIDTH_BOXES, 0)				\
	X(3, live.dimension[0], WIDTH_TWO_ROWS, 0)			\
	X(4, live.dimension[1], WIDTH_TWO_ROWS, 0)			\
	X(5, live.dimension[2], WIDTH_TWO_ROWS, 0)			\
	X(6, live.dimension[3], WIDTH_TWO_ROWS, 0)			\
	X(7, live.dimension[4], WIDTH_TWO_ROWS, 0)			\
	X(8, live.dimension[5], WIDTH_TWO_ROWS, 0)			\
	X(9, live.dimension[6], WIDTH_TWO_ROWS, 0)			\
	X(10, live.dimension[7], WIDTH_TWO_ROWS, 0)			\
	X(11, live.dimension[8], WIDTH_TWO_ROWS, 0)			\
	X(12, live.dimension[9], WIDTH_TWO_ROWS, 0)			\
	X(13, live.dimension[10], WIDTH_TWO_ROWS, 0)			\
	X(14, live.dimension[11], WIDTH_TWO_ROWS, 0)			\
	X(15, live.cell_address[0], WIDTH_CELL, 0)			\
	X(15, live.cell_address[1], WIDTH_CELL, 1)			\
	X(15, live.cell_address[2], WIDTH_CELL, 2)			\
	X(15, live.cell_address[3], WIDTH_CELL, 3)			\
	X(16, live.cell_address[4], WIDTH_CELL, 4)			\
	X(16, live.cell_address[5], WIDTH_CELL, 5)			\
	X(20, live.fwd_msgp, WIDTH_ROWS, 0)				\
	X(20, live.bwd_msgp, WIDTH_ROWS, 0)				\
	X(23, live.fop, WIDTH_FIXED, 2)					\
	X(23, live.backward, WIDTH_FIXED, 1)				\
	X(23, live.inject_p, WIDTH_INJECTORS, 0)			\
	X(23, live.desperate, WIDTH_ROWS, 0)				\
	X(24, live.bad_wire, WIDTH_FIXED, 12)				\
	X(25, live.parity_out, WIDTH_ROWS, 0)				\
	X(25, live.parity_in, WIDTH_ROWS, 0)				\
	X(28, deferred.heart_out, WIDTH_ROWS, 0)			\
	X(28, live.deliver_p, WIDTH_COMBINING, 0)

#define REGISTER_FIELD(reg, member, width, arg)				\
	{ (reg), (width), (arg),					\
	    sizeof(((router_chip_t *)NULL)->member),			\
	    offsetof(router_chip_t, member) },
#define REGISTER_BIT(reg, member, width, arg)	| (UINT32_C(1) << (reg))

static const register_field_t register_fields[] = {
	ROUTER_REGISTER_FIELDS(REGISTER_FIELD)
};

/* The table's registers are the RUG map's router registers (rug.c). */
_Static_assert((0 ROUTER_REGISTER_FIELDS(REGISTER_BIT)) ==
    ARRAY_ROUTER_REGISTERS, "the register table covers the router's RUG "
    "registers");

/* A field's width on the configured kind. */
static uint32_t
field_bits(const router_t *router, const register_field_t *field)
{
	const router_counts_t *n = &router->counts;

	switch ((field_width_t)field->width) {
	case WIDTH_ROWS:
		return (n->rows);
	case WIDTH_TWO_ROWS:
		return (2 * n->rows);
	case WIDTH_COMBINING:
		return (n->combining);
	case WIDTH_INJECTORS:
		return (n->injectors);
	case WIDTH_BOXES:
		return (n->boxes);
	case WIDTH_CELL:
		return (field->arg < n->combining ? 4 : 0);
	case WIDTH_FIXED:
		return (field->arg);
	}
	cm2_fatal("register field width %u out of range", field->width);
}

static uint32_t
field_load(const router_chip_t *chip, const register_field_t *field)
{
	const uint8_t *at = (const uint8_t *)chip + field->offset;
	uint16_t wide;
	uint8_t narrow;

	if (field->size == sizeof(wide)) {
		bcopy(at, &wide, sizeof(wide));
		return (wide);
	}
	bcopy(at, &narrow, sizeof(narrow));
	return (narrow);
}

static void
field_store(router_chip_t *chip, const register_field_t *field,
    uint32_t value)
{
	uint8_t *at = (uint8_t *)chip + field->offset;
	uint16_t wide = (uint16_t)value;
	uint8_t narrow = (uint8_t)value;

	if (field->size == sizeof(wide))
		bcopy(&wide, at, sizeof(wide));
	else
		bcopy(&narrow, at, sizeof(narrow));
}

/* A router register's value in the view (register_fields[]). */
static uint16_t
register_value(const router_t *router, const router_view_t *view,
    uint32_t reg)
{
	const router_chip_t viewed = {
		.live = *view->live, .deferred = view->deferred,
	};
	uint32_t value = 0, low = 0;

	for (size_t i = 0; i < CM2_NITEMS(register_fields); i++) {
		const register_field_t *field = &register_fields[i];
		uint32_t bits;

		if (field->reg != reg)
			continue;
		bits = field_bits(router, field);
		value |= (field_load(&viewed, field) & router_low_bits(bits)) <<
		    low;
		low += bits;
	}
	return ((uint16_t)value);
}

/*
 * A RUG write of a router register: each of the register's fields takes
 * its bits of value, bit i from processor i, and every other field keeps
 * the view's (register_fields[]).
 */
static void
register_write(const router_t *router, uint32_t reg, uint16_t value,
    router_chip_t *next)
{
	uint32_t low = 0;

	if (reg >= RUG_REG_COUNT || (ARRAY_ROUTER_REGISTERS >> reg & 1) == 0)
		cm2_fatal("RUG register %u is not the router's", reg);
	for (size_t i = 0; i < CM2_NITEMS(register_fields); i++) {
		const register_field_t *field = &register_fields[i];
		uint32_t bits;

		if (field->reg != reg)
			continue;
		bits = field_bits(router, field);
		field_store(next, field, (uint32_t)value >> low &
		    router_low_bits(bits));
		low += bits;
	}
}

static bool
router_differs(const void *self, const void *other,
    cm2_schema_difference_t *difference)
{
	const router_t *a = self, *b = other;

	return (router_state_differs(a->current, b->current, &a->context,
	    CM2_SCHEMA_COMPARED, difference));
}

static void
router_encode(const void *self, const cm2_schema_writer_t *out)
{
	const router_t *router = self;

	router_state_encode(router->current, &router->context, out);
}

/*
 * The router keeps its committed state in current and writes next whole in
 * a receive before it commits it, so a restore sets current alone. Its
 * representation is canonical after every commit, so the counts of clocked
 * bundles do not enter.
 */
static cm2_status_t
router_restore(void *self, const uint64_t *clocks CM2_UNUSED,
    const uint8_t *bytes, size_t length, cm2_error_t *error)
{
	router_t *router = self;

	return (router_state_restore(router->current, &router->context, bytes,
	    length, error));
}

static size_t
router_max_bytes(const void *self)
{
	const router_t *router = self;

	return (router_state_max_bytes(&router->context));
}

/*
 * A chip's view from its section's pending field, recording
 * router-transfers when the field applies an effect.
 */
static router_view_t
chip_view(const router_t *router, array_step_t *step, uint32_t chip)
{
	uint8_t pending = array_step_router_pending(step);

	if ((pending & (CM2_ARRAY_ROUTER_PENDING_LOADA |
	    CM2_ARRAY_ROUTER_PENDING_STORE)) != 0)
		array_record(step, CM2_INFERENCE_ROUTER_TRANSFERS,
		    CM2_ARRAY_NO_CHIP);
	return (router_view(&router->current->chip[chip], pending));
}

/* A plane of the router's chip, as the state before the step holds it. */
static uint16_t
chip_plane(array_step_t *step, uint32_t chip, cm2_array_plane_t plane)
{
	cm2_array_item_t item = {
		.kind = CM2_ARRAY_ITEM_PLANE,
		.field = (uint32_t)plane,
		.chip = chip,
	};

	return ((uint16_t)array_step_read(step, &item));
}

static void
range_chips(const router_t *router, array_range_t range, uint32_t *first,
    uint32_t *end)
{
	uint64_t range_first = (uint64_t)range.first_block * ARRAY_BLOCK_CHIPS;
	uint64_t range_end = (uint64_t)range.end_block * ARRAY_BLOCK_CHIPS;

	*first = (uint32_t)(range_first < router->context.chips ? range_first :
	    router->context.chips);
	*end = (uint32_t)(range_end < router->context.chips ? range_end :
	    router->context.chips);
}

/*
 * The schema's check hooks: a field that holds a bit per row, combining
 * row, injector row or match box holds none beyond the context's kind's
 * counts.
 */
static bool
within(const uint64_t *element, uint32_t count, const char **why)
{
	if ((*element & ~(uint64_t)router_low_bits(count)) == 0)
		return (true);
	*why = "sets a bit beyond the chip kind's rows";
	return (false);
}

#define ROWS(context)		(router_counts_of((context)->kind).rows)
#define INJECTORS(context)	(router_counts_of((context)->kind).injectors)
#define COMBINING(context)	(router_counts_of((context)->kind).combining)
#define BOXES(context)		(router_counts_of((context)->kind).boxes)

bool
router_live_check_empty_p(const router_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	return (within(element, ROWS(context), why));
}

bool
router_live_check_eject_p(const router_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	return (within(element, COMBINING(context), why));
}

bool
router_live_check_match_box(const router_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	return (within(element, BOXES(context), why));
}

bool
router_live_check_dimension(const router_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	return (within(element, 2 * ROWS(context), why));
}

/* A row without a combiner has no cell address. */
bool
router_live_check_cell_address(const router_context_t *context,
    uint32_t index, const uint64_t *element, const char **why)
{
	if (index < COMBINING(context) || *element == 0)
		return (true);
	*why = "a cell address of a row without a combiner";
	return (false);
}

bool
router_live_check_fwd_msgp(const router_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	return (within(element, ROWS(context), why));
}

bool
router_live_check_bwd_msgp(const router_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	return (within(element, ROWS(context), why));
}

bool
router_live_check_inject_p(const router_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	return (within(element, INJECTORS(context), why));
}

bool
router_live_check_desperate(const router_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	return (within(element, ROWS(context), why));
}

bool
router_live_check_parity_out(const router_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	return (within(element, ROWS(context), why));
}

bool
router_live_check_parity_in(const router_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	return (within(element, ROWS(context), why));
}

bool
router_live_check_deliver_p(const router_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	return (within(element, COMBINING(context), why));
}

bool
router_live_check_cell_s(const router_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	return (within(element, ROWS(context), why));
}

bool
router_live_check_cell_h(const router_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	return (within(element, ROWS(context), why));
}

bool
router_live_check_exit(const router_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	return (within(element, ROWS(context), why));
}

bool
router_live_check_bwd_entry(const router_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	return (within(element, ROWS(context), why));
}

bool
router_live_check_checking(const router_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	return (within(element, COMBINING(context), why));
}

bool
router_live_check_max_dropped(const router_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	return (within(element, COMBINING(context), why));
}

/* A class root's carry, below K, on a combining row only. */
bool
router_live_check_add_carry(const router_context_t *context,
    uint32_t index, const uint64_t *element, const char **why)
{
	if (index < COMBINING(context) ? *element < COMBINING(context) :
	    *element == 0)
		return (true);
	*why = "a carry beyond K - 1, or on a row without a combiner";
	return (false);
}

bool
router_live_check_output(const router_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	return (within(element, ROWS(context), why));
}

/* Each stage holds a bit per combining row: rows K and up have no ejector. */
bool
router_live_check_eject_stage(const router_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	return (within(element, COMBINING(context), why));
}

bool
router_deferred_check_heart_out(const router_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	return (within(element, ROWS(context), why));
}

bool
router_deferred_check_parity_out_2(const router_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	return (within(element, ROWS(context), why));
}

bool
router_deferred_check_parity_in_2(const router_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	return (within(element, ROWS(context), why));
}

/* Every router of the machine's chips is in use. */
uint32_t
router_state_live(const router_context_t *context,
    router_state_field_t field CM2_UNUSED)
{
	return (context->chips);
}

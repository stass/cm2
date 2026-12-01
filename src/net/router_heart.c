/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The router's heart (docs/design-router.md 6.7 to 6.9): the columns'
 * decisions, the forward and backward data paths and the wire outputs.
 *
 * The heart has a column for each cube dimension d and, in each column, a
 * cell for each buffer row; each cell has two latches, S and H (P235 col.
 * 13). Forward, a message enters column 0 one bit per ROUTE, its
 * present bit first and then its relative cube address, and crosses the
 * columns toward column 11. Column d's mode in a ROUTE comes from the
 * cycle field c of the router's previous ROUTE: it holds while
 * 2d + 2 <= c <= 2d + 12, which keeps its address bit in H while the
 * other address bits pass through S, releases at c = 2d + 13 and shifts
 * otherwise. Under the 1991 schedule, which issues cycles 0, 1, 2 and so
 * on, the present bit then sits in H(d) and the address bit a_d in S(d)
 * at cycle 2d + 1, the cycle at which column d decides which row crosses
 * dimension d.
 *
 * Backward, replies retrace those paths: the bits enter an entry latch E
 * beyond column 11 and cross one latch per cell, S(d), toward column 0,
 * each column undoing its valves and merges. The bits column 0 passes on
 * in a ROUTE leave the heart: S(0) takes them, the ROUTE writes them into
 * the buffer word as the router output, and the route bus shows them
 * from S(0) until the next ROUTE. A backward ROUTE shifts every column,
 * whatever the last cycle field, and runs only outside the decision
 * cycles, so it never holds, releases or decides.
 *
 * Every rule here is an inference: router-heart-path for the data path
 * and the wires, router-heart-decision for the decisions,
 * router-heart-backward for the backward data path and wires. Each
 * reproduces every value TMC's heart tester records (research survey
 * 40, findings 1-3). The backward output's timing and wire 11's source
 * rest on TMC's backward router tester, the 1991 get's buffer schedule
 * and *Lisp's gets on the full system (research survey 59).
 */

#include <stdbool.h>
#include <stdint.h>

#include "net/router_impl.h"

/* What a column does in a forward ROUTE (design-router.md 6.8). */
typedef enum column_mode {
	COLUMN_SHIFT,
	COLUMN_HOLD,
	COLUMN_RELEASE
} column_mode_t;

static column_mode_t	column_mode(uint32_t d, uint32_t last_cycle);
static uint32_t	column_pass(const router_counts_t *counts, uint8_t s,
		    uint8_t h, uint16_t dimension, column_mode_t mode,
		    uint32_t wire_in);
static uint32_t	backward_column(const router_counts_t *counts,
		    uint32_t stream, uint8_t h, uint16_t dimension);
static uint32_t	backward_entering(const router_counts_t *counts,
		    const router_live_t *live, uint32_t d);
static uint16_t	forward_wires(const router_counts_t *counts,
		    const router_live_t *live);
static uint16_t	backward_wires(const router_counts_t *counts,
		    const router_view_t *view);

static column_mode_t
column_mode(uint32_t d, uint32_t last_cycle)
{
	if (last_cycle >= 2 * d + 2 && last_cycle <= 2 * d + 12)
		return (COLUMN_HOLD);
	if (last_cycle == 2 * d + 13)
		return (COLUMN_RELEASE);
	return (COLUMN_SHIFT);
}

bool
router_decision_cycle(uint32_t cycle)
{
	return (cycle == ROUTE_CYCLE_ALL_DECIDE ||
	    (cycle % 2 == 1 && cycle / 2 < ROUTER_COLUMNS));
}

/*
 * A column's row outputs: S under hold and H otherwise. A valved row's
 * output goes to wire d and is withheld from the row; each other row
 * passes on its own output or, when it merges, the output of the row
 * below it, the bottom row taking the bit that arrived on wire d.
 */
static uint32_t
column_pass(const router_counts_t *counts, uint8_t s, uint8_t h,
    uint16_t dimension, column_mode_t mode, uint32_t wire_in)
{
	uint32_t bottom = counts->rows - 1;
	router_switches_t switches = router_switches(dimension, counts->rows);
	uint32_t outputs = mode == COLUMN_HOLD ? s : h;
	uint32_t gated = outputs & ~switches.valves &
	    router_low_bits(counts->rows);
	uint32_t from_below = gated >> 1 | (wire_in & 1) << bottom;

	return ((gated & ~switches.merges) | (from_below & switches.merges));
}

uint32_t
router_column_pass(const router_counts_t *counts, uint32_t d, uint8_t s,
    uint8_t h, uint16_t dimension, uint32_t last_cycle, uint32_t wire_in)
{
	return (column_pass(counts, s, h, dimension, column_mode(d,
	    last_cycle), wire_in));
}

/*
 * Every column at once, from the latches before the ROUTE: S(0) takes the
 * rows' inputs and S(d) what column d - 1 passes on; H takes S except
 * under hold, when it keeps its bit. What column 11 passes on leaves the
 * heart as the ROUTE's exit bits.
 */
uint32_t
router_heart_forward(const router_counts_t *counts, const router_live_t *live,
    uint32_t entering, uint16_t cube_in, heart_cells_t *cells)
{
	uint32_t into_column = entering;

	for (uint32_t d = 0; d < ROUTER_COLUMNS; d++) {
		column_mode_t mode = column_mode(d, live->last_cycle);
		uint32_t passed = column_pass(counts, live->cell_s[d],
		    live->cell_h[d], live->dimension[d], mode,
		    (uint32_t)cube_in >> d & 1);

		cells->h[d] = mode == COLUMN_HOLD ? live->cell_h[d] :
		    live->cell_s[d];
		cells->s[d] = (uint8_t)into_column;
		into_column = passed;
	}
	return (into_column);
}

/*
 * The decision rule, rows taken from the top (design-router.md 6.7;
 * inference router-heart-decision). A grant enters row 0 unless the
 * column's wire is bad and passes down until a row valves; full enters
 * row 0 and passes down while each row holds a message and does not
 * valve:
 *
 *   valve(r)     = grant(r) AND ((S(r) AND H(r)) OR (desperate(r) AND full(r)))
 *   grant(r + 1) = grant(r) AND NOT valve(r)
 *   full(r + 1)  = full(r) AND H(r) AND NOT valve(r)
 *   merge(r)     = NOT full(r + 1)
 *
 * So the topmost row whose message wants the dimension valves, or with
 * desperation routing the first row with every row above it full, and
 * every row from the first hole down merges.
 */
uint16_t
router_column_decision(const router_counts_t *counts, uint32_t address,
    uint32_t present, uint32_t desperate, bool bad_wire)
{
	bool grant = !bad_wire;
	bool full = true;
	uint16_t dimension = 0;

	for (uint32_t r = 0; r < counts->rows; r++) {
		bool wants = (address >> r & 1) != 0 && (present >> r & 1) != 0;
		bool despairs = (desperate >> r & 1) != 0 && full;
		bool valve = grant && (wants || despairs);

		grant = grant && !valve;
		full = full && (present >> r & 1) != 0 && !valve;
		if (!valve)
			dimension = (uint16_t)(dimension | 1U << (2 * r));
		if (full)	/* full(r + 1): row r does not merge */
			dimension = (uint16_t)(dimension | 1U << (2 * r + 1));
	}
	return (dimension);
}

/*
 * A column decides from its latches after the ROUTE's shift, S as the
 * address bits and H as the present bits; its register takes effect from
 * the next ROUTE.
 */
void
router_heart_decide(const router_counts_t *counts, const router_live_t *live,
    const heart_cells_t *cells, uint32_t cycle,
    uint16_t dimension[ROUTER_COLUMNS])
{
	if (!router_decision_cycle(cycle))
		return;
	for (uint32_t d = 0; d < ROUTER_COLUMNS; d++) {
		if (cycle != ROUTE_CYCLE_ALL_DECIDE && cycle != 2 * d + 1)
			continue;
		dimension[d] = router_column_decision(counts, cells->s[d],
		    cells->h[d], live->desperate,
		    (live->bad_wire >> d & 1) != 0);
	}
}

/*
 * What enters S(d) backward (design-router.md 6.9): the stream leaving
 * column d + 1 crosses column d's switch. A valved row takes H(d, r),
 * the bit wire d brought at the previous ROUTE; a row below a merged row
 * takes that row's bit, stream(r - 1), undoing the forward merge, which
 * moved the bit up a row; a merged row with neither takes 0; every other
 * row keeps its own bit.
 */
static uint32_t
backward_column(const router_counts_t *counts, uint32_t stream, uint8_t h,
    uint16_t dimension)
{
	router_switches_t switches = router_switches(dimension, counts->rows);
	uint32_t rows = router_low_bits(counts->rows);
	uint32_t below_merge = (switches.merges << 1) & rows;
	uint32_t from_above = (stream << 1) & below_merge;
	uint32_t own = stream & ~below_merge & ~switches.merges;

	return (((h & switches.valves) |
	    ((from_above | own) & ~switches.valves)) & rows);
}

/*
 * What S(d) takes at the next backward ROUTE, from the latches before it:
 * the stream leaving column d + 1, or E for column 11, crossing column
 * d's switch. The heart step, the router output and the wires all read
 * it here, so they cannot disagree.
 */
static uint32_t
backward_entering(const router_counts_t *counts, const router_live_t *live,
    uint32_t d)
{
	uint32_t stream = d + 1 < ROUTER_COLUMNS ? live->cell_s[d + 1] :
	    live->bwd_entry;

	return (backward_column(counts, stream, live->cell_h[d],
	    live->dimension[d]));
}

/*
 * Every column at once, backward, from the latches before the ROUTE
 * (design-router.md 6.9): S(d) takes what column d passes on from S(d + 1),
 * column 11 from the entry latch E; H(d) takes cube-in bit d in its
 * valved rows and 0 elsewhere. The exit bits are E as it stood, but the
 * bottom row takes cube-in bit 11 where column 11 merges its bottom row,
 * as TMC's backward heart switch test records (research survey 40,
 * finding 3).
 */
uint32_t
router_heart_backward(const router_counts_t *counts,
    const router_live_t *live, uint16_t cube_in, heart_cells_t *cells)
{
	uint32_t bottom = counts->rows - 1;
	router_switches_t last;
	uint32_t exit_bits;

	for (uint32_t d = 0; d < ROUTER_COLUMNS; d++) {
		router_switches_t switches = router_switches(
		    live->dimension[d], counts->rows);

		cells->s[d] = (uint8_t)backward_entering(counts, live, d);
		cells->h[d] = (uint8_t)(((uint32_t)cube_in >> d & 1) != 0 ?
		    switches.valves : 0);
	}
	last = router_switches(live->dimension[ROUTER_COLUMNS - 1],
	    counts->rows);
	exit_bits = live->bwd_entry & router_low_bits(counts->rows);
	if ((last.merges >> bottom & 1) != 0) {
		exit_bits &= ~(UINT32_C(1) << bottom);
		exit_bits |= ((uint32_t)cube_in >> (ROUTER_COLUMNS - 1) & 1) <<
		    bottom;
	}
	return (exit_bits);
}

/*
 * The bits leaving column 0 in the next backward ROUTE: what S(0) takes
 * in it, the value router_heart_backward() commits to S(0).
 */
uint32_t
router_heart_backward_leaving(const router_counts_t *counts,
    const router_live_t *live)
{
	return (backward_entering(counts, live, 0));
}

/*
 * The forward wires (design-router.md 6.8): wire d carries the OR, over
 * column d's valved rows, of their outputs, complemented under release.
 * More than one valved row arises only from a register write.
 */
static uint16_t
forward_wires(const router_counts_t *counts, const router_live_t *live)
{
	uint16_t wires = 0;

	for (uint32_t d = 0; d < ROUTER_COLUMNS; d++) {
		column_mode_t mode = column_mode(d, live->last_cycle);
		router_switches_t switches = router_switches(
		    live->dimension[d], counts->rows);
		uint32_t outputs = mode == COLUMN_HOLD ? live->cell_s[d] :
		    live->cell_h[d];

		if (mode == COLUMN_RELEASE)
			outputs = ~outputs;
		if ((outputs & switches.valves) != 0)
			wires = (uint16_t)(wires | 1U << d);
	}
	return (wires);
}

/*
 * The backward wires: wire d carries the bottom row of what S(d + 1)
 * takes at the next ROUTE, wire 11 the bottom row of what E takes. The
 * bottom row never combines (K < B, asserted in router_delivery.c), so E
 * takes its buffer bit there, from RBI, or under a select the output-end
 * unit's second latch. Every llsr's LOADA, and its STORE, loads RBI from
 * RBP, and the LOADA loads the second latch from the first, before the
 * llsr's ROUTE. Wire 11 therefore carries the bottom bit of RBP, or of
 * the first latch under a select: the bit the next ROUTE enters, whether
 * the chip sends in the llsr's first bundle, before the LOADA, as an
 * even-parity chip does, or in its third, after it, as an odd-parity
 * chip does. TMC's 1991 get crosses dimension 11 with replies from both
 * kinds of chip, and on the full system receives them intact only so
 * (research survey 59).
 *
 * Two cases fall outside, both part of the inference
 * router-heart-backward. The select in force is the one the last STORE
 * loaded; the llsr's own STORE, which may change it for the next ROUTE,
 * comes after both groups send, so in the llsr whose STORE turns the
 * select on or off wire 11 follows the previous one. No 1991 routine
 * selects backward (its select STORE carries code 2). And a ROUTE with
 * no LOADA or STORE since the last ROUTE enters the RBI it finds, which
 * wire 11 does not follow; neither TMC backward schedule issues one.
 */
static uint16_t
backward_wires(const router_counts_t *counts, const router_view_t *view)
{
	const router_live_t *live = view->live;
	const router_parity_command_t *command =
	    router_parity_command(view->deferred.parity_cmd);
	uint32_t bottom = counts->rows - 1;
	uint32_t next_entry;
	uint16_t wires = 0;

	for (uint32_t d = 0; d + 1 < ROUTER_COLUMNS; d++) {
		uint32_t entering = backward_entering(counts, live, d + 1);

		wires = (uint16_t)(wires | (entering >> bottom & 1) << d);
	}
	next_entry = command->select_backward ? live->parity_out : live->rbp;
	wires = (uint16_t)(wires | (next_entry >> bottom & 1) <<
	    (ROUTER_COLUMNS - 1));
	return (wires);
}

uint16_t
router_heart_wires(const router_counts_t *counts, const router_view_t *view)
{
	if (view->live->backward)
		return (backward_wires(counts, view));
	return (forward_wires(counts, view->live));
}

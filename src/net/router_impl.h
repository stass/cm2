/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The router's stages (docs/design-router.md 6.4 to 6.14), shared by the
 * part (router.c), the heart (router_heart.c) and the delivery stages
 * (router_delivery.c: grant, backward entry, address checker, match
 * boxes, combiner, ejector and parity units). Nothing outside src/net/
 * and the router's tests includes this.
 *
 * Every stage is a pure function of a chip's view, the chip's latches
 * and the ROUTE's fields, and returns its results; none is handed the
 * next state. The part's receive writes the results into the next state
 * in the order of design-router.md 6.4, so no stage can see a field that
 * an earlier stage of the same ROUTE changed. A stage takes the view,
 * never a router_chip_t, so no stage can reach a stored deferred latch
 * without the section's pending field applied (invariant R4).
 *
 * Row sets are bit masks: bit r stands for row r, row 0 at the top, and
 * no mask holds a bit at or above the kind's count of the rows it ranges
 * over (B rows, I injector rows, K combining rows).
 */

#ifndef CM2_NET_ROUTER_IMPL_H
#define CM2_NET_ROUTER_IMPL_H

#include <stdbool.h>
#include <stdint.h>

#include "array/array_tables.h"
#include "net/net.h"

/* The heart's columns, one per cube dimension. */
#define ROUTER_COLUMNS		12

/* The most rows, combining rows and processors of any chip kind. */
#define ROUTER_MAX_ROWS		7
#define ROUTER_MAX_COMBINING	6
#define ROUTER_PROCESSORS	16

/* ROUTE's check codes [manual 7.2, after router-utils.sbin4]. */
typedef enum route_check {
	ROUTE_CHECK_NEITHER = 0,	/* no bit passes */
	ROUTE_CHECK_ZERO = 1,		/* a 0 passes */
	ROUTE_CHECK_ONE = 2,		/* a 1 passes */
	ROUTE_CHECK_EITHER = 3		/* every bit passes */
} route_check_t;

/* The cycle field's value at which every column decides [manual 7.2]. */
#define ROUTE_CYCLE_ALL_DECIDE	61

/*
 * The parity commands, and the mask of the STORE's CUBE field that
 * selects one, CUBE<2:0>.
 */
#define ROUTER_PARITY_COMMANDS	8
#define ROUTER_PARITY_CUBE_MASK	0x7

/* The combining functions, router-mode's fop field [BETA p. 17]. */
typedef enum router_fop {
	ROUTER_FOP_MAX = 0,
	ROUTER_FOP_ADD = 1,
	ROUTER_FOP_OR = 2,
	ROUTER_FOP_OVERWRITE = 3
} router_fop_t;

/*
 * A chip kind's row counts (design-router.md 1.3, 5.5), and where each
 * match box lies in the match-box field.
 */
typedef struct router_counts {
	uint32_t	rows;		/* B */
	uint32_t	injectors;	/* I */
	uint32_t	combining;	/* K */
	uint32_t	boxes;		/* M */
	/* box_bit[i][j], i < j < K: the bit of match box (i, j) */
	uint8_t		box_bit[ROUTER_MAX_COMBINING][ROUTER_MAX_COMBINING];
} router_counts_t;

/* B, I, K and M of a chip kind, and its match boxes' bits. */
router_counts_t	router_counts_of(cm2_chip_kind_t kind);

/* A mask of the low count bits; every count here is below 32. */
static inline uint32_t
router_low_bits(uint32_t count)
{
	return ((UINT32_C(1) << (count & 31)) - 1);
}

/*
 * A column's switches as its dimension register sets them: the rows that
 * valve and the rows that merge. The register holds, for row r, NOT
 * valve in bit 2r and NOT merge in bit 2r + 1 (design-router.md 5.4).
 */
typedef struct router_switches {
	uint32_t	valves;
	uint32_t	merges;
} router_switches_t;

/*
 * The complemented register's even bits (valve) stay in the low 16 bits
 * of a word and its odd bits (merge) move to the high 16, both at even
 * positions: bit 2r of each half is row r's. Three rounds of the usual
 * compression then move bit 2r of each half to bit r: they gather up to
 * 8 rows per half, and a register has at most 7 (14 bits). No bit
 * crosses from one half to the other: a round shifting by n (1, 2, 4)
 * carries a high-half bit down to bits 16 - n to 15 at most, where that
 * round's mask is 0.
 */
static inline router_switches_t
router_switches(uint16_t dimension, uint32_t rows)
{
	uint32_t active = ~(uint32_t)dimension;
	uint32_t bits = (active & 0x5555) | (active & 0xaaaa) << 15;
	router_switches_t switches;

	bits = (bits | bits >> 1) & 0x33333333;
	bits = (bits | bits >> 2) & 0x0f0f0f0f;
	bits = (bits | bits >> 4) & 0x00ff00ff;
	switches.valves = bits & router_low_bits(rows);
	switches.merges = (bits >> 16) & router_low_bits(rows);
	return (switches);
}

/*
 * The heart (router_heart.c). Its latches as a ROUTE, forward or
 * backward, leaves them: per column, the rows' S and H latches.
 */
typedef struct heart_cells {
	uint8_t		s[ROUTER_COLUMNS];
	uint8_t		h[ROUTER_COLUMNS];
} heart_cells_t;

/*
 * Whether a ROUTE's cycle field makes some column decide: column d at
 * cycle 2d + 1, every column at cycle 61 (design-router.md 6.7).
 */
bool		router_decision_cycle(uint32_t cycle);

/*
 * The rows of column d that the forward heart passes into column d + 1
 * (or out of the heart, for column 11), from latches s and h, the
 * column's dimension register, the last ROUTE's cycle field, from which
 * the column's mode comes, and the bit that arrived on wire d
 * (design-router.md 6.8).
 */
uint32_t	router_column_pass(const router_counts_t *counts, uint32_t d,
		    uint8_t s, uint8_t h, uint16_t dimension,
		    uint32_t last_cycle, uint32_t wire_in);

/*
 * One forward ROUTE of the heart, every column at once from the live
 * latches: entering holds the rows' inputs to column 0, cube_in the bits
 * that arrived on the wires. Fills cells with the latches the ROUTE
 * leaves and returns its exit bits, the rows column 11 passes on.
 */
uint32_t	router_heart_forward(const router_counts_t *counts,
		    const router_live_t *live, uint32_t entering,
		    uint16_t cube_in, heart_cells_t *cells);

/*
 * The decisions of a ROUTE whose cycle field is cycle, from the latches
 * cells after its shift: each deciding column's dimension register in
 * dimension takes the column's valves and merges; the other columns'
 * registers are left as they are (design-router.md 6.7).
 */
void		router_heart_decide(const router_counts_t *counts,
		    const router_live_t *live, const heart_cells_t *cells,
		    uint32_t cycle, uint16_t dimension[ROUTER_COLUMNS]);

/*
 * One column's decision from its S latches (the address bits), its H
 * latches (the message-present bits), the rows with desperation routing
 * enabled and whether its wire is bad: the column's dimension register.
 */
uint16_t	router_column_decision(const router_counts_t *counts,
		    uint32_t address, uint32_t present, uint32_t desperate,
		    bool bad_wire);

/*
 * One backward ROUTE of the heart, every column at once from the live
 * latches, cube_in the bits that arrived on the wires (design-router.md
 * 6.9). Fills cells with the S and H latches the ROUTE leaves and returns
 * its exit bits; the entry latch E is the caller's to load.
 */
uint32_t	router_heart_backward(const router_counts_t *counts,
		    const router_live_t *live, uint16_t cube_in,
		    heart_cells_t *cells);

/*
 * The bits leaving column 0 in a backward ROUTE, computed from the live
 * latches before it: what column 0 passes on from S(1) and H(0), which
 * S(0) takes in the same ROUTE.
 */
uint32_t	router_heart_backward_leaving(const router_counts_t *counts,
		    const router_live_t *live);

/* The wire outputs, bit d for wire d, from the view's latches. */
uint16_t	router_heart_wires(const router_counts_t *counts,
		    const router_view_t *view);

/*
 * The delivery stages (router_delivery.c). The free injector rows
 * granted to the requesting processors of request (design-router.md
 * 6.6): returns the processors granted a row, and with rows not NULL
 * sets rows[p] to the row processor p is granted. every_injector takes
 * every injector row as enabled, as the backward exit does.
 */
uint16_t	router_grant(const router_counts_t *counts,
		    const router_view_t *view, uint16_t request,
		    bool every_injector, uint8_t rows[ROUTER_PROCESSORS]);

/*
 * Each row's input to a forward ROUTE before a parity select replaces it:
 * the buffer bit for a row holding a message, R of the processor granted
 * a free injector row, 0 for any other row (design-router.md 6.6).
 */
uint32_t	router_row_inputs(const router_counts_t *counts,
		    const router_view_t *view, uint16_t r, uint16_t request);

/*
 * What enters the backward heart's entry latch E (design-router.md 6.9),
 * from the view and R of the chip's processors. replies are the rows'
 * bits: R in a delivering row, the root's bit in a folded row and RBI
 * elsewhere; the output-end parity unit takes them. latched are the bits
 * E takes: the output-end unit's second latch under a parity select,
 * and replies otherwise.
 */
typedef struct router_entry {
	uint32_t	replies;
	uint32_t	latched;
} router_entry_t;

router_entry_t	router_backward_entry(const router_counts_t *counts,
		    const router_view_t *view, uint16_t r);

/*
 * The folds of the view (design-router.md 6.11): while matched is set,
 * each combining row j holding a message folds into the lowest row i < j
 * holding one whose match box (i, j) is 1. root[k] is the row reached
 * from combining row k by following its folds, k itself for a row that
 * does not fold; folded holds the rows that fold.
 */
typedef struct router_folds {
	uint8_t		folded;
	uint8_t		root[ROUTER_MAX_COMBINING];
} router_folds_t;

void		router_fold(const router_counts_t *counts,
		    const router_live_t *live, router_folds_t *folds);

/*
 * The combiner on the view's heart-out (design-router.md 6.11): the
 * router output's row bits, and the combiner latches the combination
 * leaves.
 */
typedef struct router_combination {
	uint8_t		output;
	uint8_t		max_dropped;
	uint8_t		add_carry[ROUTER_MAX_COMBINING];
} router_combination_t;

void		router_combine(const router_counts_t *counts,
		    const router_view_t *view,
		    router_combination_t *combination);

/*
 * The match boxes after a forward ROUTE's comparison, ahead of the snarf
 * action: while the view's matched is clear, each box ANDed with the
 * agreement of its two rows' bits in heart_out; otherwise unchanged.
 */
uint16_t	router_compare_boxes(const router_counts_t *counts,
		    const router_live_t *live, uint32_t heart_out);

/*
 * The rows whose message-present bit is set out of the combiner, as
 * latch deliver and latch empty-p read it: fwd_msgp but 0 in a row folded
 * into another (design-router.md 6.10).
 */
uint32_t	router_message_out(const router_counts_t *counts,
		    const router_live_t *live);

/*
 * What a snarf action sets (design-router.md 6.10): the fields named in
 * sets take the values beside them; under ROUTER_SNARF_SETS_COMBINER
 * max_dropped and every add_carry take 0. The receive writes them after
 * the steps before the snarf action, so its values stand over theirs.
 */
enum {
	ROUTER_SNARF_SETS_EMPTY_P = 1U << 0,
	ROUTER_SNARF_SETS_CHECKING = 1U << 1,
	ROUTER_SNARF_SETS_FWD_MSGP = 1U << 2,
	ROUTER_SNARF_SETS_MATCH_BOX = 1U << 3,
	ROUTER_SNARF_SETS_MATCHED = 1U << 4,
	ROUTER_SNARF_SETS_COMBINER = 1U << 5,
	ROUTER_SNARF_SETS_CELL_ADDRESS = 1U << 6,
	ROUTER_SNARF_SETS_DELIVER_P = 1U << 7
};

typedef struct router_snarf {
	uint32_t	sets;
	uint8_t		empty_p;
	uint8_t		checking;
	uint8_t		fwd_msgp;
	uint16_t	match_box;
	bool		matched;
	uint8_t		cell_address[ROUTER_MAX_COMBINING];
	uint8_t		deliver_p;
} router_snarf_t;

/*
 * The snarf action code of a ROUTE, after its check: checking holds the
 * zero detectors the check left, exit_bits the ROUTE's exit bits and
 * next_exit, for latch cell address, those the next ROUTE would produce.
 * Code 4, which the receive refuses first, sets nothing.
 */
router_snarf_t	router_snarf(const router_counts_t *counts, route_snarf_t code,
		    const router_view_t *view, uint32_t checking,
		    uint32_t exit_bits, uint32_t next_exit);

/*
 * The address checker's zero detectors after a ROUTE's check of its exit
 * bits (design-router.md 6.10): each combining row's detector ANDed with
 * whether the check code passes the row's exit bit.
 */
uint32_t	router_check(const router_counts_t *counts, uint32_t checking,
		    route_check_t check, uint32_t exit_bits);

/*
 * The router output's row bits from the view: forward the combiner's
 * output, backward the bits leaving column 0.
 */
uint32_t	router_output_rows(const router_counts_t *counts,
		    const router_view_t *view);

/* The ejector's stages per combining row. */
#define ROUTER_EJECT_STAGES	3

/*
 * The ejector's three stages, eject_stage[0] to [2], as a ROUTE leaves
 * them, from the view, the state before it, and the ROUTE's snarf code.
 * Every ROUTE that runs, forward or backward, calls it, and nothing else
 * changes the stages.
 */
void		router_eject_shift(const router_counts_t *counts,
		    const router_view_t *view, route_snarf_t snarf,
		    uint8_t next[ROUTER_EJECT_STAGES]);

/*
 * The route bus, B under BSEL on a chip whose WDS is 19, from the view and
 * the chip's REQUEST plane, which the backward bus grants from: forward
 * from the ejector's last stage and the cell addresses alone.
 */
uint16_t	router_route_bus(const router_counts_t *counts,
		    const router_view_t *view, uint16_t request);

/*
 * The router output word, bits 7:0 of the half a ROUTE writes: the row
 * bits, and in bit 7 the XOR of bits 0-6, which makes the half even
 * (design-router.md 6.14).
 */
uint16_t	router_output_word(uint32_t row_bits);

/*
 * What a parity command does in a ROUTE, one entry per command below
 * ROUTER_PARITY_COMMANDS. router_parity_command() gives the entry of any
 * CUBE field, never NULL.
 */
typedef struct router_parity_command {
	bool	clear_in;	/* the input-end unit's first latch <- 0 */
	bool	clear_out;	/* the output-end unit's first latch <- 0 */
	bool	select_forward;	/* forward rows take parity_in_2 */
	bool	select_backward; /* backward entry takes parity_out_2 */
	bool	check_out;	/* the output-end unit checks */
	bool	check_in;	/* the input-end unit checks */
	bool	latch_bwd_msgp;	/* bwd_msgp <- the input-end bits */
} router_parity_command_t;

const router_parity_command_t *router_parity_command(uint32_t command);

/*
 * One parity unit in a ROUTE: its first latch's next value, the second
 * latch XOR the unit's bits, or 0 under a clear.
 */
uint32_t	router_parity_next(uint32_t second, uint32_t bits, bool clear);

/*
 * Whether a checking unit raises the message-parity error: its second
 * latch is 1 in some row whose message-present bit is set. The unit's
 * bits in the checking ROUTE enter only its first latch.
 */
bool		router_parity_fails(uint32_t second, uint32_t present);

#endif /* CM2_NET_ROUTER_IMPL_H */

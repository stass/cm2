/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The router's stages around the heart (docs/design-router.md 6.6, 6.10
 * to 6.14): the grant and the rows' inputs, the address checker, the
 * match boxes and the combiner, the ejector, the router output and the
 * two message-parity units.
 *
 * The combiner works on combining rows, the rows below K, which alone
 * have an address checker, a cell address and a match box per pair. A
 * match (snarf 5) makes it combine: while the router's matched latch is
 * set, each row holding a message folds into the lowest row above it that
 * holds one and whose match box with it is 1, so the rows whose messages
 * agreed in every bit the boxes compared form a class, whose lowest row,
 * its root, outputs the class's combination while the others output 0.
 * The folds are derived from the boxes, fwd_msgp and matched whenever a
 * stage needs them and are never stored, so no state can hold a fold the
 * boxes do not show.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <strings.h>

#include "core/internal.h"
#include "net/router_impl.h"

static uint32_t	combine_class(router_fop_t fop, uint32_t root,
		    uint32_t members, uint32_t bits, uint8_t *max_dropped,
		    uint8_t *carry);

/*
 * B, I, K and M by chip kind [ARC61 tape 2,
 * defs/beta/f6101/constant.lisp]; the Stud's are the Boxer's (manual 7.2).
 * Box (i, j) is bit T(K - 2 - i) + (j - i - 1), T(n) = n(n + 1) / 2: the
 * order of TMC's match-box location tables [same file], so the boxes of
 * row 0 are the highest bits and box (K - 2, K - 1) is bit 0.
 */
#define BETA_ROWS		5
#define BETA_INJECTORS		4
#define BETA_COMBINING		4
#define BOXER_ROWS		7
#define BOXER_INJECTORS		6
#define BOXER_COMBINING		6

/* The bottom row never combines, which the backward wires rely on. */
_Static_assert(BETA_COMBINING < BETA_ROWS &&
    BOXER_COMBINING < BOXER_ROWS, "a kind combines its bottom row");

router_counts_t
router_counts_of(cm2_chip_kind_t kind)
{
	router_counts_t counts = { 0 };

	switch (kind) {
	case CM2_CHIP_BETA:
		counts = (router_counts_t){ .rows = BETA_ROWS,
		    .injectors = BETA_INJECTORS,
		    .combining = BETA_COMBINING, .boxes = 6 };
		break;
	case CM2_CHIP_BOXER:
	case CM2_CHIP_STUD:
		counts = (router_counts_t){ .rows = BOXER_ROWS,
		    .injectors = BOXER_INJECTORS,
		    .combining = BOXER_COMBINING, .boxes = 15 };
		break;
	default:
		cm2_fatal("chip kind %d out of range", (int)kind);
	}
	for (uint32_t i = 0; i + 1 < counts.combining; i++) {
		uint32_t n = counts.combining - 2 - i;

		for (uint32_t j = i + 1; j < counts.combining; j++)
			counts.box_bit[i][j] = (uint8_t)(n * (n + 1) / 2 +
			    (j - i - 1));
	}
	return (counts);
}

/*
 * In ascending processor order, the j-th requesting processor is granted
 * the j-th free row in ascending row order, while rows remain; a free
 * row is an injector row, r < I, that is empty and enabled for injection
 * (manual 7.2; the grant tester; inference router-grant).
 */
uint16_t
router_grant(const router_counts_t *counts, const router_view_t *view,
    uint16_t request, bool every_injector, uint8_t rows[ROUTER_PROCESSORS])
{
	uint32_t injectors = router_low_bits(counts->injectors);
	uint32_t enabled = every_injector ? injectors : view->live->inject_p;
	uint32_t free_rows = view->live->empty_p & enabled & injectors;
	uint32_t waiting = request;
	uint16_t granted = 0;

	while (waiting != 0 && free_rows != 0) {
		uint32_t p = (uint32_t)__builtin_ctz(waiting);
		uint32_t row = (uint32_t)__builtin_ctz(free_rows);

		granted = (uint16_t)(granted | 1U << p);
		if (rows != NULL)
			rows[p] = (uint8_t)row;
		waiting &= waiting - 1;
		free_rows &= free_rows - 1;
	}
	return (granted);
}

/*
 * A row whose empty-p is clear holds a message and feeds the heart from
 * its buffer, bit r of the view's RBI; a free row granted to processor p
 * takes R[p], the bit the LOADB of the same llsr loaded (design-router.md
 * 6.6).
 */
uint32_t
router_row_inputs(const router_counts_t *counts, const router_view_t *view,
    uint16_t r, uint16_t request)
{
	uint32_t holding = ~(uint32_t)view->live->empty_p &
	    router_low_bits(counts->rows);
	uint32_t inputs = view->deferred.rbi & holding;
	uint8_t rows[ROUTER_PROCESSORS] = { 0 };
	uint16_t granted;

	if (request == 0)
		return (inputs);
	granted = router_grant(counts, view, request, false, rows);
	for (uint32_t p = 0; p < ROUTER_PROCESSORS; p++) {
		if ((granted >> p & 1) != 0 && (r >> p & 1) != 0)
			inputs |= UINT32_C(1) << rows[p];
	}
	return (inputs);
}

/*
 * The backward entry (design-router.md 6.9; inference
 * router-heart-backward): a combining row with deliver-p set takes R of
 * the processor its cell address names; a row folded into a root takes
 * the bit its root takes, so one reply fans out to every row the forward
 * pass combined into the root; every other row takes its buffer bit from
 * the view's RBI. A folded row takes its root's bit even where its own
 * deliver-p is set, which the 1991 schedule never leaves, its latch
 * deliver following the match, though other ROUTE sequences can (say, a
 * latch deliver while matched is clear, then a match); that a fold wins
 * there is part of the inference. Under a parity select every row enters
 * the output-end unit's second latch instead.
 */
router_entry_t
router_backward_entry(const router_counts_t *counts,
    const router_view_t *view, uint16_t r)
{
	const router_live_t *live = view->live;
	const router_parity_command_t *command =
	    router_parity_command(view->deferred.parity_cmd);
	uint32_t rows = router_low_bits(counts->rows);
	uint32_t own = view->deferred.rbi & rows;
	router_folds_t folds;
	router_entry_t entry;

	for (uint32_t k = 0; k < counts->combining; k++) {
		uint32_t processor = live->cell_address[k] & 0xf;

		if ((live->deliver_p >> k & 1) == 0)
			continue;
		own &= ~(UINT32_C(1) << k);
		own |= ((uint32_t)r >> processor & 1) << k;
	}
	router_fold(counts, live, &folds);
	entry.replies = own;
	for (uint32_t k = 0; k < counts->combining; k++) {
		if ((folds.folded >> k & 1) == 0)
			continue;
		entry.replies &= ~(UINT32_C(1) << k);
		entry.replies |= (own >> folds.root[k] & 1) << k;
	}
	entry.latched = command->select_backward ?
	    view->deferred.parity_out_2 & rows : entry.replies;
	return (entry);
}

/*
 * Rows in ascending order: a row's fold target is a lower row, whose root
 * is already known, so following the folds needs no recursion and at
 * most K - 1 steps (manual 7.2: the higher-numbered row folds into the
 * lower; the order for three or more rows is inference router-combine).
 */
void
router_fold(const router_counts_t *counts, const router_live_t *live,
    router_folds_t *folds)
{
	folds->folded = 0;
	for (uint32_t k = 0; k < ROUTER_MAX_COMBINING; k++)
		folds->root[k] = (uint8_t)k;
	if (!live->matched)
		return;
	for (uint32_t j = 1; j < counts->combining; j++) {
		if ((live->fwd_msgp >> j & 1) == 0)
			continue;
		for (uint32_t i = 0; i < j; i++) {
			if ((live->fwd_msgp >> i & 1) == 0 ||
			    (live->match_box >> counts->box_bit[i][j] & 1) == 0)
				continue;
			folds->folded = (uint8_t)(folds->folded | 1U << j);
			folds->root[j] = folds->root[i];
			break;
		}
	}
}

/*
 * One class's output bit and its latches' next values under the
 * combining function (design-router.md 6.11). members holds the class's
 * rows and bits their heart-out bits; the root is the lowest member.
 *
 * - max: the OR of the members not yet dropped; a member drops at the
 *   first bit at which it holds 0 while another member not dropped
 *   holds 1, so the class follows the largest value, most significant
 *   bit first;
 * - add: the serial sum, least significant bit first, with the root's
 *   carry, which stays below K since at most K members add;
 * - OR: the OR of the bits;
 * - overwrite: the root's bit.
 */
static uint32_t
combine_class(router_fop_t fop, uint32_t root, uint32_t members,
    uint32_t bits, uint8_t *max_dropped, uint8_t *carry)
{
	uint32_t alive, sum;

	switch (fop) {
	case ROUTER_FOP_MAX:
		alive = members & ~(uint32_t)*max_dropped;
		if ((bits & alive) == 0)
			return (0);
		*max_dropped = (uint8_t)(*max_dropped | (alive & ~bits));
		return (1);
	case ROUTER_FOP_ADD:
		sum = *carry + (uint32_t)__builtin_popcount(bits);
		*carry = (uint8_t)(sum >> 1);
		return (sum & 1);
	case ROUTER_FOP_OR:
		return (bits != 0 ? 1 : 0);
	case ROUTER_FOP_OVERWRITE:
		return (bits >> root & 1);
	}
	cm2_fatal("combining function %d out of range", (int)fop);
}

/*
 * From the ROUTE after a match until the next latch message-present, each
 * root outputs its class's combination of its members' heart-out bits and
 * the rows folded into it output 0; a row alone in its class, and every
 * row without a combiner, outputs its own bit. A class of one never
 * reaches combine_class(), so it neither reads nor changes the latches,
 * whatever a combination it left behind stored there. With matched
 * clear nothing combines and the latches keep their values; a match
 * resets them, and only a match does: a register write that changes the
 * classes leaves them as they are (inference router-combine).
 */
void
router_combine(const router_counts_t *counts, const router_view_t *view,
    router_combination_t *combination)
{
	const router_live_t *live = view->live;
	uint32_t heart_out = view->deferred.heart_out &
	    router_low_bits(counts->rows);
	uint32_t members[ROUTER_MAX_COMBINING] = { 0 };
	router_folds_t folds;
	uint32_t output;

	combination->max_dropped = live->max_dropped;
	for (uint32_t k = 0; k < ROUTER_MAX_COMBINING; k++)
		combination->add_carry[k] = live->add_carry[k];
	if (!live->matched) {
		combination->output = (uint8_t)heart_out;
		return;
	}

	router_fold(counts, live, &folds);
	for (uint32_t k = 0; k < counts->combining; k++)
		members[folds.root[k]] |= UINT32_C(1) << k;
	output = heart_out & ~router_low_bits(counts->combining);
	for (uint32_t root = 0; root < counts->combining; root++) {
		/* A folded row is no row's root and outputs 0. */
		if (members[root] == 0)
			continue;
		/* A class of one: the row's own bit, no latch touched. */
		if (members[root] == UINT32_C(1) << root) {
			output |= heart_out & members[root];
			continue;
		}
		output |= combine_class((router_fop_t)live->fop, root,
		    members[root], heart_out & members[root],
		    &combination->max_dropped,
		    &combination->add_carry[root]) << root;
	}
	combination->output = (uint8_t)output;
}

/*
 * Every box whose two rows' heart-out bits differ clears; the boxes stop
 * comparing at a match and keep, until the next latch message-present,
 * what the match saw (inference router-combine).
 */
uint16_t
router_compare_boxes(const router_counts_t *counts, const router_live_t *live,
    uint32_t heart_out)
{
	uint32_t combining = router_low_bits(counts->combining);
	uint32_t boxes = live->match_box;

	if (live->matched)
		return (live->match_box);
	for (uint32_t i = 0; i + 1 < counts->combining; i++) {
		/*
		 * Row i's bit copied into every combining row: XORed with
		 * heart-out it leaves set the rows that differ from row i,
		 * of which those below i name boxes (i, j).
		 */
		uint32_t row_i = (heart_out >> i & 1) != 0 ? combining : 0;
		uint32_t below = combining & ~router_low_bits(i + 1);
		uint32_t differing = (heart_out ^ row_i) & below;

		for (; differing != 0; differing &= differing - 1) {
			uint32_t j = (uint32_t)__builtin_ctz(differing);

			boxes &= ~(UINT32_C(1) << counts->box_bit[i][j]);
		}
	}
	return ((uint16_t)boxes);
}

uint32_t
router_message_out(const router_counts_t *counts, const router_live_t *live)
{
	router_folds_t folds;

	router_fold(counts, live, &folds);
	return (live->fwd_msgp & ~(uint32_t)folds.folded &
	    router_low_bits(counts->rows));
}

/*
 * Check neither fails every bit, check for 0 passes a 0, check for 1
 * passes a 1 and either passes every bit (manual 7.2; inference
 * router-snarf). Rows without a checker keep a 0.
 */
uint32_t
router_check(const router_counts_t *counts, uint32_t checking,
    route_check_t check, uint32_t exit_bits)
{
	uint32_t passing = 0;

	switch (check) {
	case ROUTE_CHECK_NEITHER:
		passing = 0;
		break;
	case ROUTE_CHECK_ZERO:
		passing = ~exit_bits;
		break;
	case ROUTE_CHECK_ONE:
		passing = exit_bits;
		break;
	case ROUTE_CHECK_EITHER:
		passing = UINT32_MAX;
		break;
	}
	return (checking & passing & router_low_bits(counts->combining));
}

/*
 * The snarf actions (design-router.md 6.10, 6.11; inference
 * router-snarf). msgp_out is a row's message-present bit out of the
 * combiner, fwd_msgp but 0 in a row folded into another, from the view.
 * Rows without a checker keep a 0 detector, so they empty only when they
 * hold no message.
 */
router_snarf_t
router_snarf(const router_counts_t *counts, route_snarf_t code,
    const router_view_t *view, uint32_t checking, uint32_t exit_bits,
    uint32_t next_exit)
{
	const router_live_t *live = view->live;
	router_snarf_t snarf;

	bzero(&snarf, sizeof(snarf));
	switch (code) {
	case ROUTE_SNARF_NONE:
	case ROUTE_SNARF_RESERVED:
		break;
	case ROUTE_SNARF_LATCH_EMPTY:
		snarf.sets = ROUTER_SNARF_SETS_EMPTY_P;
		snarf.empty_p = (uint8_t)((checking |
		    ~router_message_out(counts, live)) &
		    router_low_bits(counts->rows));
		break;
	case ROUTE_SNARF_RESET_DETECTORS:
		snarf.sets = ROUTER_SNARF_SETS_CHECKING;
		snarf.checking = live->eject_p;
		break;
	case ROUTE_SNARF_LATCH_MESSAGE_PRESENT:
		/* Heart-out, the exit bits the last LOADA latched. */
		snarf.sets = ROUTER_SNARF_SETS_FWD_MSGP |
		    ROUTER_SNARF_SETS_MATCH_BOX | ROUTER_SNARF_SETS_MATCHED;
		snarf.fwd_msgp = view->deferred.heart_out;
		snarf.match_box = (uint16_t)router_low_bits(counts->boxes);
		snarf.matched = false;
		break;
	case ROUTE_SNARF_MATCH:
		snarf.sets = ROUTER_SNARF_SETS_MATCHED |
		    ROUTER_SNARF_SETS_COMBINER;
		snarf.matched = true;
		break;
	case ROUTE_SNARF_LATCH_CELL_ADDRESS:
		/*
		 * The processor bits, oldest in bit 0: the exit bits of the
		 * last two ROUTEs, this ROUTE's, and those the next ROUTE
		 * would produce from the state after this one. Rows without
		 * a combiner keep their cell addresses.
		 */
		snarf.sets = ROUTER_SNARF_SETS_CELL_ADDRESS;
		bcopy(live->cell_address, snarf.cell_address,
		    sizeof(snarf.cell_address));
		for (uint32_t k = 0; k < counts->combining; k++) {
			uint32_t oldest = (uint32_t)live->exit[1] >> k & 1;
			uint32_t older = (uint32_t)live->exit[0] >> k & 1;
			uint32_t latest = exit_bits >> k & 1;
			uint32_t coming = next_exit >> k & 1;

			snarf.cell_address[k] = (uint8_t)(oldest |
			    older << 1 | latest << 2 | coming << 3);
		}
		break;
	case ROUTE_SNARF_LATCH_DELIVER:
		snarf.sets = ROUTER_SNARF_SETS_DELIVER_P;
		snarf.deliver_p = (uint8_t)(router_message_out(counts, live) &
		    checking);
		break;
	}
	return (snarf);
}

uint16_t
router_output_word(uint32_t row_bits)
{
	uint32_t bits = row_bits & 0x7f;

	return ((uint16_t)(bits | (uint32_t)(__builtin_popcount(bits) & 1) <<
	    7));
}

_Static_assert(ROUTER_PARITY_CUBE_MASK + 1 == ROUTER_PARITY_COMMANDS,
    "CUBE<2:0> selects one of the parity commands");

/*
 * The parity commands (design-router.md 6.13; inference router-parity),
 * TMC's names after router-utils.sbin4. Every command makes each unit's
 * first latch its second XOR the unit's bits, unless it clears the unit.
 */
static const router_parity_command_t parity_commands[ROUTER_PARITY_COMMANDS] = {
	[0] = { .clear_in = false },		/* nop */
	[1] = { .clear_in = true },		/* clear-parity-fwd */
	[2] = { .clear_out = true },		/* clear-parity-bwd */
	[3] = { .select_forward = true },	/* select-parity-fwd */
	[4] = { .select_backward = true },	/* select-parity-bwd */
	[5] = { .check_out = true },		/* enable-parity-error-fwd */
	/*
	 * The table gives 6 its check in either direction, though TMC's
	 * name says backward; a forward ROUTE under 6 checks the input-end
	 * unit's bits, the rows' inputs.
	 */
	[6] = { .check_in = true },		/* enable-parity-error-bwd */
	/* clear-parity-fwd-and-latch-message-p-bwd */
	[7] = { .clear_in = true, .latch_bwd_msgp = true },
};

/*
 * The entry of a parity command, the STORE's CUBE field: CUBE<2:0>
 * select it and CUBE<3> is ignored (inference router-parity-cube3). No
 * source describes the router's decode. TMC's table gives eight
 * commands (router-utils.sbin4), and SPRINT's overwrite send, in
 * SPRINT-DELIVERY-PHASE-1-PHASE-2-NO-COMBINING and
 * SPRINT-DELIVERY-PHASE-4-OVERWRITE, issues its ROUTEs after STOREs
 * whose CUBE is 8 or 9: sprint-router.lisp's store-to-TA builds one word
 * that is both the STORE and a SPRINT operation, ORs the llsr's parity
 * code into CUBE<1:0> only, and leaves CUBE<3> as SPRINT's post-add bit
 * (instr-bits.lisp). Under the table's commands the send passes its
 * cycle-24 check only if 9 clears the input-end unit as 1 does, and
 * delivers only if 8 neither selects nor checks (research survey 51).
 */
const router_parity_command_t *
router_parity_command(uint32_t command)
{
	return (&parity_commands[command & ROUTER_PARITY_CUBE_MASK]);
}

uint32_t
router_parity_next(uint32_t second, uint32_t bits, bool clear)
{
	if (clear)
		return (0);
	return (second ^ bits);
}

/*
 * The check reads the second latch alone (inference router-parity):
 * the 1991 send checks at cycle 24, the first ROUTE at which the second
 * latch holds the whole sum through the parity bit, while heart-out
 * holds the next messages' send flag, so a check that XORed the ROUTE's
 * bits in would fail every send from its second petit cycle; and TMC's
 * message-parity tester pumps the parity into the second latch with a
 * ROUTE and a LOADA before it checks (router-uc.lisp, the cycle-24
 * llsr; msg-parity-tester.lisp; research survey 48, finding 6; 49,
 * finding 6).
 */
bool
router_parity_fails(uint32_t second, uint32_t present)
{
	return ((second & present) != 0);
}

/*
 * The router output's row bits: forward, the combiner's output on the
 * view's heart-out; backward, the bits leaving column 0 in the ROUTE,
 * which S(0) takes in the same ROUTE and the route bus then shows.
 *
 * Both TMC schedules that run the backward router need that timing. A
 * reply that waited in a buffer during the forward pass comes back
 * through the buffer: the backward pass replays the forward pass's
 * routing rounds in reverse, the reply leaves column 0 in the replay of
 * the later round and is written into its row's buffer word, and in the
 * replay of the earlier round the row enters that word, through RBP and
 * the LOADA's copy into RBI, beside the replies fetched from R. In TMC's
 * backward router tester (backward-router-tester.lisp,
 * SIMPLE-BACKWARD-PETIT-CYCLE) and the 1991 get (backward.lisp, BWD-INIT
 * and BWD-LLSR), reply bit j leaves column 0 in ROUTE 13 + j of a round,
 * which writes it into a buffer word; ROUTE j of the next round reads
 * that word, and ROUTE j + 1 enters it beside R's bit j. Only the bit
 * leaving in the writing ROUTE is bit j: S(0) as it stood before that
 * ROUTE holds bit j - 1. The timing is part of the inference
 * router-heart-backward.
 */
uint32_t
router_output_rows(const router_counts_t *counts, const router_view_t *view)
{
	router_combination_t combination;

	if (view->live->backward)
		return (router_heart_backward_leaving(counts, view->live));
	router_combine(counts, view, &combination);
	return (combination.output);
}

/* The schema's stage count is the one the shift computes. */
_Static_assert(sizeof(((router_live_t *)NULL)->eject_stage) ==
    ROUTER_EJECT_STAGES, "the schema declares the ejector's stages");

/*
 * The ejector (inference router-eject): three stages per combining row
 * between the router output and the route bus, which only ROUTE loads.
 * A bit the combiner outputs in some ROUTE enters eject_stage[0] in the
 * next, eject_stage[1] in the one after and eject_stage[2] in the third,
 * gated there by deliver-p, so a bit that leaves the heart reaches B at
 * the LOADA of the fifth llsr after the one it left in, as both of TMC's
 * sends receive it (router-uc.lisp, the llsr macro and phases 3 and 4;
 * sprint-router.lisp, phase 3; research survey 49, findings 2 and 3).
 * TMC's ejector tester reads the bus four ROUTEs after it writes
 * heart-out (ejector-tester.lisp, SEND-SLICE-TO-COMBINER-FOR-PROCESSOR).
 * Rows K and above have no ejector, so their output bits never enter it.
 *
 * A latch deliver loads the last stage with deliver-p as the view holds
 * it, the value the same ROUTE's latch replaces at commit: TMC's comment
 * on latch deliver says it presents the old deliver-p to the processors
 * at once, and both sends take message-present in the llsr after their
 * second latch deliver (sprint-router.lisp, the llsr macro; research
 * survey 49, finding 4). Where deliver-p gates the stages, and that a
 * backward ROUTE moves them too, no source settles; the last stage's
 * input is the simplest place that fits every TMC sequence.
 */
void
router_eject_shift(const router_counts_t *counts, const router_view_t *view,
    route_snarf_t snarf, uint8_t next[ROUTER_EJECT_STAGES])
{
	const router_live_t *live = view->live;

	next[0] = (uint8_t)(live->output & router_low_bits(counts->combining));
	next[1] = live->eject_stage[0];
	if (snarf == ROUTE_SNARF_LATCH_DELIVER)
		next[2] = live->deliver_p;
	else
		next[2] = (uint8_t)(live->eject_stage[1] & live->deliver_p);
}

/*
 * The route bus. Forward, processor p takes the OR, over the combining
 * rows k whose cell address is p, of bit k of the ejector's last stage
 * (manual 7.2: two rows delivering to one processor are ORed; inference
 * router-eject); deliver-p acted at the ROUTE that loaded the stage.
 * Backward, processor p takes the S(0) bit of the row granted to it
 * under request, with every injector row taken as enabled (inference
 * router-heart-backward), and the stages do not enter.
 */
uint16_t
router_route_bus(const router_counts_t *counts, const router_view_t *view,
    uint16_t request)
{
	const router_live_t *live = view->live;
	uint8_t rows[ROUTER_PROCESSORS] = { 0 };
	uint16_t bus = 0, granted;

	if (!live->backward) {
		uint32_t delivered = live->eject_stage[ROUTER_EJECT_STAGES - 1];

		for (uint32_t k = 0; k < counts->combining; k++) {
			if ((delivered >> k & 1) != 0)
				bus = (uint16_t)(bus | 1U <<
				    (live->cell_address[k] & 0xf));
		}
		return (bus);
	}
	granted = router_grant(counts, view, request, true, rows);
	for (uint32_t p = 0; p < ROUTER_PROCESSORS; p++) {
		if ((granted >> p & 1) != 0 &&
		    (live->cell_s[0] >> rows[p] & 1) != 0)
			bus = (uint16_t)(bus | 1U << p);
	}
	return (bus);
}

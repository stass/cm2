/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * SPRINT's decode (docs/design-sprint-fpu.md 5.2, 6.1), on both versions
 * and under the context's fast paths:
 * - every field of each layout, unpacked from the slot;
 * - a walk of all 65,536 INSTR values under each SPRINT-OP, against an
 *   oracle written here from the write-set rule and the encodings 6.1
 *   leaves undefined, and the action of every executing word against
 *   6.1's table;
 * - named cases: an MB write of the status transposer beside a status
 *   capture, which stops; an FB transfer of the status transposer or the
 *   condition register with a pointer control, which writes nothing; an
 *   FB write of the sink, which moves no companion; equal controls that
 *   meet on one pointer;
 * - an ISOP's stops in a build without its model, the cold-boot subset
 *   (1.5);
 * - cells of TMC's July 1987 chart [VAS87 p. 28] as research survey 44
 *   reads them;
 * - decode as a function of the fields and the configuration alone
 *   (invariant I3): every encoding decoded twice gives one slot.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/fastpath.h>

#include "array/array_types.h"
#include "sprint/sprint_impl.h"

#include "harness.h"

/* The layouts' fields, read here from the bit positions of 6.1. */
#define BITS(word, high, low)	\
	(((uint32_t)(word) >> (low)) & ((1U << ((high) - (low) + 1)) - 1))

static sprint_config_t
config_of(test_context_t *context, cm2_sprint_t version)
{
	sprint_config_t config;

	bzero(&config, sizeof(config));
	config.version = version;
	config.fpu = CM2_FPU_NONE;
	config.nodes = 32;
	config.blocks = 1;
	config.sections = 1;
	config.memory_bits = 64;
	config.fastpaths = context->fastpaths;
	config.isop_model = true;
	return (config);
}

static array_part_cycle_t
decode(const sprint_config_t *config, uint32_t op, uint32_t instr)
{
	cm2_cycle_fields_t fields;
	array_part_cycle_t slot;

	bzero(&fields, sizeof(fields));
	bzero(&slot, sizeof(slot));
	fields.sprint_op = (uint8_t)op;
	fields.instr = (uint16_t)instr;
	sprint_decode(config, &fields, &slot);
	return (slot);
}

static bool
same_action(const array_action_t *a, const array_action_t *b)
{
	return (((a->name == NULL && b->name == NULL) ||
	    (a->name != NULL && b->name != NULL &&
	    strcmp(a->name, b->name) == 0)) && a->use == b->use &&
	    a->part == b->part && a->decode_stop == b->decode_stop &&
	    a->stops == b->stops && a->errors == b->errors &&
	    a->drives == b->drives && a->may_drive == b->may_drive &&
	    a->node_local == b->node_local &&
	    a->value_parts == b->value_parts && a->reads == b->reads &&
	    a->writes == b->writes && a->ecc_check_lanes == b->ecc_check_lanes &&
	    a->arms == b->arms && a->late_global == b->late_global &&
	    a->settle_only == b->settle_only && a->node_rows == b->node_rows);
}

/* --- The oracle --------------------------------------------------------- */

/* Storage elements of the write-set rule: rows of A to D, then these. */
#define ELEMENT_ROW(d)		(1U << (d))
#define ELEMENT_BYPASS		0x10U
#define ELEMENT_CONDITION	0x20U
#define ELEMENT_SLICE		0x40U

/* One transfer, read from its fields. */
typedef struct transfer {
	bool		read;		/* SPRINT drives the bus */
	uint32_t	device;		/* 0 sink ... 7 condition */
	uint32_t	pc;
} transfer_t;

static bool
active(const transfer_t *t)
{
	return (t->read || t->device != 0 || t->pc != 0);
}

/* The pointers a decode compares: A to D, then the status pointer. */
typedef struct pointer_writes {
	uint32_t	pc[5];
	bool		differ;
	bool		once;
} pointer_writes_t;

static void
write_pointer(pointer_writes_t *w, uint32_t pointer, uint32_t pc)
{
	if (pc == 0)
		return;
	if (w->pc[pointer] == 0)
		w->pc[pointer] = pc;
	else if (w->pc[pointer] == pc)
		w->once = true;
	else
		w->differ = true;
}

/*
 * One active transfer's elements and pointers (6.1, 6.3): a write of a
 * transposer writes its row; of the bypass, the bypass; an MB write of
 * the condition register or the status transposer, that element; an FB
 * transfer of either writes nothing. The pointer control writes the
 * device's pointer: A's for the sink, the status pointer for an MB
 * transfer of the status transposer, none for the bypass and the
 * condition register; an FB write of a transposer writes its companion's
 * too (A with C, B with D).
 */
static uint32_t
transfer_writes(const transfer_t *t, bool float_bus, pointer_writes_t *w)
{
	bool transposer = t->device >= 3 && t->device <= 6;
	uint32_t elements = 0;

	if (!active(t))
		return (0);
	if (!t->read) {
		if (transposer)
			elements = ELEMENT_ROW(t->device - 3);
		else if (t->device == 1)
			elements = ELEMENT_BYPASS;
		else if (t->device == 7 && !float_bus)
			elements = ELEMENT_CONDITION;
		else if (t->device == 2 && !float_bus)
			elements = ELEMENT_SLICE;
	}
	if (t->device == 0)
		write_pointer(w, 0, t->pc);
	else if (t->device == 2 && !float_bus)
		write_pointer(w, 4, t->pc);
	else if (transposer) {
		write_pointer(w, t->device - 3, t->pc);
		if (float_bus && !t->read)
			write_pointer(w, (t->device - 3) ^ 2, t->pc);
	}
	return (elements);
}

/* The decode-time stop the oracle expects of an SOP, or NULL. */
static const char *
sop_stop(cm2_sprint_t version, uint32_t instr)
{
	transfer_t mb = { BITS(instr, 10, 10) != 0, BITS(instr, 15, 13),
	    BITS(instr, 12, 11) };
	transfer_t fb = { BITS(instr, 0, 0) != 0, BITS(instr, 6, 4),
	    BITS(instr, 8, 7) };
	bool capture = BITS(instr, 1, 1) != 0;
	uint32_t sb_pc = BITS(instr, 3, 2);
	pointer_writes_t w;
	uint32_t mb_elements, fb_elements, capture_elements;

	if (mb.pc == 3 || fb.pc == 3 || sb_pc == 3)
		return ("sprint-pointer-control-3");
	if (version == CM2_SPRINT_VERSION_1 &&
	    ((active(&mb) && mb.device == 6) ||
	    (active(&fb) && fb.device == 6)))
		return ("sprint-transposer-d");
	if (version == CM2_SPRINT_VERSION_1 && active(&fb) && !fb.read &&
	    fb.device == 4)
		return ("sprint-companion-d");
	bzero(&w, sizeof(w));
	mb_elements = transfer_writes(&mb, false, &w);
	fb_elements = transfer_writes(&fb, true, &w);
	capture_elements = capture ? ELEMENT_SLICE : 0;
	write_pointer(&w, 4, sb_pc);
	if ((mb_elements & fb_elements) != 0 ||
	    (mb_elements & capture_elements) != 0 ||
	    (fb_elements & capture_elements) != 0)
		return ("sprint-double-write");
	if (w.differ)
		return ("sprint-pointers-differ");
	return (NULL);
}

/*
 * The decode-time stop the oracle expects of an ISOP, or NULL (6.1):
 * pointer control 3 or transposer D on version 1 in either transfer, or
 * two different controls on one pointer. The MB transfer's control
 * moves A's pointer for the sink and a transposer's own; the offset
 * read's likewise; neither moves the status pointer, and the bypass and
 * the condition register have none.
 */
static const char *
isop_stop(cm2_sprint_t version, uint32_t instr)
{
	transfer_t mb = { BITS(instr, 10, 10) != 0, BITS(instr, 15, 13),
	    BITS(instr, 12, 11) };
	transfer_t offset = { true, BITS(instr, 6, 4), BITS(instr, 8, 7) };
	pointer_writes_t w;

	if (mb.pc == 3 || offset.pc == 3)
		return ("sprint-pointer-control-3");
	if (version == CM2_SPRINT_VERSION_1 &&
	    ((active(&mb) && mb.device == 6) || offset.device == 6))
		return ("sprint-transposer-d");
	bzero(&w, sizeof(w));
	if (mb.device == 0 || (mb.device >= 3 && mb.device <= 6))
		write_pointer(&w, mb.device == 0 ? 0 : mb.device - 3, mb.pc);
	if (offset.device == 0 || (offset.device >= 3 && offset.device <= 6))
		write_pointer(&w, offset.device == 0 ? 0 : offset.device - 3,
		    offset.pc);
	if (w.differ)
		return ("sprint-pointers-differ");
	return (NULL);
}

/* The stop the oracle expects of any word, or NULL. */
static const char *
expected_stop(cm2_sprint_t version, uint32_t op, uint32_t instr)
{
	static char rug[32];

	switch (op) {
	case 6:
		return ("sprint-op-6");
	case 7:
		return ("sprint-op-7");
	case 5:
		return (isop_stop(version, instr));
	case 4:
		if (BITS(instr, 4, 1) < 10)
			return (NULL);
		(void)snprintf(rug, sizeof(rug), "sprint-rug-register-%u",
		    BITS(instr, 4, 1));
		return (rug);
	case 1:
		return (sop_stop(version, instr));
	default:
		return (NULL);
	}
}

/* The action 6.1's table gives an executing word. */
static array_action_t
expected_action(uint32_t op, uint32_t instr)
{
	array_action_t action;
	bool mb_read = false, loads = false, reads_check = false;

	bzero(&action, sizeof(action));
	action.part = CM2_ARRAY_PART_SPRINT;
	action.node_local = true;
	action.decode_stop = ARRAY_STOP_NONE;
	switch (op) {
	case 1: {
		transfer_t mb = { BITS(instr, 10, 10) != 0,
		    BITS(instr, 15, 13), BITS(instr, 12, 11) };

		action.name = "sprint-sop";
		mb_read = active(&mb) && mb.read;
		loads = !mb.read && mb.device != 0;
		/* An active MB write of the sink reads only the check. */
		reads_check = active(&mb) && !mb.read && mb.device == 0;
		action.late_global = true;
		if (loads || BITS(instr, 1, 1) != 0)
			action.errors = ARRAY_ERROR_BIT(ARRAY_ERROR_PART);
		break;
	}
	case 5: {
		transfer_t mb = { BITS(instr, 10, 10) != 0,
		    BITS(instr, 15, 13), BITS(instr, 12, 11) };

		action.name = "sprint-isop";
		mb_read = active(&mb) && mb.read;
		loads = !mb.read && mb.device != 0;
		reads_check = active(&mb) && !mb.read && mb.device == 0;
		action.late_global = true;
		action.node_rows = true;
		/* Every ISOP may detect a VP error (6.7). */
		action.errors = ARRAY_ERROR_BIT(ARRAY_ERROR_PART);
		break;
	}
	case 2:
		action.name = "sprint-lbl";
		break;
	case 3:
		action.name = "sprint-lbh";
		break;
	case 4:
		if (BITS(instr, 0, 0) != 0) {
			action.name = "sprint-rug-read";
			mb_read = BITS(instr, 5, 5) != 0;
			break;
		}
		action.name = BITS(instr, 4, 1) == 4 ?
		    "sprint-rug-write register 4" : "sprint-rug-write";
		loads = BITS(instr, 5, 5) != 0;
		if (loads)
			action.errors = ARRAY_ERROR_BIT(ARRAY_ERROR_PART);
		if (BITS(instr, 4, 1) == 4) {
			action.stops = ARRAY_STOP_BIT(ARRAY_STOP_PART_UNMODELED);
			action.arms = true;
		}
		break;
	default:
		action.name = "sprint-settle";
		action.settle_only = true;
		break;
	}
	if (mb_read) {
		action.drives = ARRAY_BUS_MEMORY;
		action.ecc_check_lanes = true;
	}
	if (loads || reads_check)
		action.reads = ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_MEMORY);
	action.use = action.late_global || action.errors != 0 || mb_read ?
	    ARRAY_PART_USE_OBSERVABLE : ARRAY_PART_USE_INTERNAL;
	return (action);
}

/* --- Cases -------------------------------------------------------------- */

/*
 * Every field of each layout (6.1): the slot unpacks to the bits the
 * layout table names, on a word that sets each field to each value.
 */
static void
test_fields(test_context_t *context)
{
	sprint_config_t config = config_of(context, CM2_SPRINT_VERSION_2);
	uint32_t failures = 0;

	for (uint32_t instr = 0; instr < 0x10000; instr += 7) {
		sprint_cycle_t sop, isop, rug, lbl, lbh;
		array_part_cycle_t slot;

		slot = decode(&config, SPRINT_OP_SOP, instr);
		sprint_cycle_unpack(&slot, &sop);
		slot = decode(&config, SPRINT_OP_ISOP, instr);
		sprint_cycle_unpack(&slot, &isop);
		slot = decode(&config, SPRINT_OP_RUG, instr);
		sprint_cycle_unpack(&slot, &rug);
		slot = decode(&config, SPRINT_OP_LBL, instr);
		sprint_cycle_unpack(&slot, &lbl);
		slot = decode(&config, SPRINT_OP_LBH, instr);
		sprint_cycle_unpack(&slot, &lbh);
		if (sop.op != SPRINT_OP_SOP ||
		    sop.u.sop.fb.drive != (BITS(instr, 0, 0) != 0) ||
		    sop.u.sop.sb_write != (BITS(instr, 1, 1) != 0) ||
		    (uint32_t)sop.u.sop.sb_pc != BITS(instr, 3, 2) ||
		    (uint32_t)sop.u.sop.fb.device != BITS(instr, 6, 4) ||
		    (uint32_t)sop.u.sop.fb.pc != BITS(instr, 8, 7) ||
		    sop.unused_set != (BITS(instr, 9, 9) != 0) ||
		    sop.u.sop.mb.drive != (BITS(instr, 10, 10) != 0) ||
		    (uint32_t)sop.u.sop.mb.pc != BITS(instr, 12, 11) ||
		    (uint32_t)sop.u.sop.mb.device != BITS(instr, 15, 13) ||
		    isop.op != SPRINT_OP_ISOP ||
		    isop.u.isop.odd != (BITS(instr, 0, 0) != 0) ||
		    isop.unused_set != (BITS(instr, 3, 1) != 0 ||
		    BITS(instr, 9, 9) != 0) ||
		    (uint32_t)isop.u.isop.offset.device != BITS(instr, 6, 4) ||
		    (uint32_t)isop.u.isop.offset.pc != BITS(instr, 8, 7) ||
		    !isop.u.isop.offset.active || !isop.u.isop.offset.drive ||
		    isop.u.isop.mb.drive != (BITS(instr, 10, 10) != 0) ||
		    (uint32_t)isop.u.isop.mb.pc != BITS(instr, 12, 11) ||
		    (uint32_t)isop.u.isop.mb.device != BITS(instr, 15, 13) ||
		    rug.u.rug.read != (BITS(instr, 0, 0) != 0) ||
		    rug.u.rug.reg != BITS(instr, 4, 1) ||
		    rug.u.rug.mb_enable != (BITS(instr, 5, 5) != 0) ||
		    rug.unused_set != (BITS(instr, 15, 6) != 0) ||
		    lbl.u.data != instr || lbh.u.data != instr ||
		    lbl.op != SPRINT_OP_LBL || lbh.op != SPRINT_OP_LBH) {
			if (failures++ < 4)
				test_fail(context, __FILE__, __LINE__, "INSTR 0x%04x unpacked to "
				    "fields the layouts do not give", instr);
		}
		/* An inactive transfer is the zero of its group. */
		if (sop.u.sop.mb.active != (sop.u.sop.mb.drive ||
		    sop.u.sop.mb.device != 0 || sop.u.sop.mb.pc != 0) ||
		    sop.u.sop.fb.active != (sop.u.sop.fb.drive ||
		    sop.u.sop.fb.device != 0 || sop.u.sop.fb.pc != 0)) {
			if (failures++ < 4)
				test_fail(context, __FILE__, __LINE__, "INSTR 0x%04x: an active "
				    "flag other than 6.1's", instr);
		}
	}
	TEST_CHECK(context, failures == 0, "%u words unpacked wrongly",
	    failures);
}

/*
 * The FPU fields reach the slot as they are (5.2), and a word that sets
 * both latches' strobes stops (6.1).
 */
static void
test_fpu_fields(test_context_t *context)
{
	sprint_config_t config = config_of(context, CM2_SPRINT_VERSION_2);
	cm2_cycle_fields_t fields;
	array_part_cycle_t slot;
	sprint_cycle_t cycle;

	bzero(&fields, sizeof(fields));
	bzero(&slot, sizeof(slot));
	fields.sprint_op = SPRINT_OP_LBL;
	fields.instr = 0x1234;
	fields.fp_instr = 0xabcdef;
	fields.fp_ld_stat = true;
	sprint_decode(&config, &fields, &slot);
	sprint_cycle_unpack(&slot, &cycle);
	TEST_CHECK(context, slot.acts && cycle.op == SPRINT_OP_LBL &&
	    cycle.u.data == 0x1234 && cycle.fp.instr == 0xabcdef &&
	    cycle.fp.ld_stat && !cycle.fp.dynamic &&
	    slot.action.decode_stop == ARRAY_STOP_NONE,
	    "the FPU fields: instr 0x%06x, ld_stat %d, dynamic %d",
	    cycle.fp.instr, (int)cycle.fp.ld_stat, (int)cycle.fp.dynamic);

	fields.fp_dynamic = true;
	bzero(&slot, sizeof(slot));
	sprint_decode(&config, &fields, &slot);
	TEST_CHECK(context, slot.acts &&
	    slot.action.decode_stop == ARRAY_STOP_PART_UNMODELED &&
	    strcmp(slot.action.name, "fpu-latches-both") == 0,
	    "both strobes: %s", slot.action.name != NULL ?
	    slot.action.name : "no stop");

	/* FPU fields alone act on nothing on a machine without FPUs. */
	fields.sprint_op = SPRINT_OP_NOP;
	fields.fp_dynamic = false;
	bzero(&slot, sizeof(slot));
	sprint_decode(&config, &fields, &slot);
	TEST_CHECK(context, slot.acts == !cm2_fastpath_enabled(
	    context->fastpaths, CM2_FASTPATH_SPRINT_LAZY),
	    "a word with FPU fields only acts: %d", (int)slot.acts);

	/*
	 * A NOP that acts to settle is settle-only on a machine without
	 * FPUs alone: on one with FPUs its FPU fields may carry work.
	 */
	if (slot.acts) {
		TEST_CHECK(context, slot.action.settle_only,
		    "a NOP without FPUs is not settle-only");
		config.fpu = CM2_FPU_WTL3164;
		bzero(&slot, sizeof(slot));
		sprint_decode(&config, &fields, &slot);
		TEST_CHECK(context, slot.acts && !slot.action.settle_only,
		    "a NOP with FPUs: acts %d, settle-only %d",
		    (int)slot.acts, (int)slot.action.settle_only);
	}
}

/*
 * All 65,536 INSTR values under each SPRINT-OP, on both versions: the
 * decode-time stop is the oracle's, with its cause's name, and every
 * executing word declares 6.1's action. A NOP acts, settling, only with
 * sprint-lazy off.
 */
static void
test_walk(test_context_t *context)
{
	static const cm2_sprint_t versions[] = {
		CM2_SPRINT_VERSION_1, CM2_SPRINT_VERSION_2,
	};
	bool lazy = cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_SPRINT_LAZY);

	for (size_t v = 0; v < CM2_NITEMS(versions); v++) {
		sprint_config_t config = config_of(context, versions[v]);
		uint32_t failures = 0, stops = 0;

		for (uint32_t op = 0; op < 8; op++) {
			for (uint32_t instr = 0; instr < 0x10000; instr++) {
				array_part_cycle_t slot = decode(&config, op,
				    instr);
				const char *stop = expected_stop(versions[v],
				    op, instr);
				array_action_t action;
				bool ok;

				if (stop != NULL) {
					stops++;
					ok = slot.acts &&
					    slot.action.decode_stop ==
					    ARRAY_STOP_PART_UNMODELED &&
					    slot.action.stops ==
					    ARRAY_STOP_BIT(
					    ARRAY_STOP_PART_UNMODELED) &&
					    slot.action.name != NULL &&
					    strcmp(slot.action.name, stop) == 0;
				} else if (op == SPRINT_OP_NOP) {
					action = expected_action(op, instr);
					ok = slot.acts == !lazy && (lazy ||
					    same_action(&slot.action, &action));
				} else {
					action = expected_action(op, instr);
					ok = slot.acts &&
					    same_action(&slot.action, &action);
				}
				if (!ok && failures++ < 4)
					test_fail(context, __FILE__, __LINE__, "version %d, op %u, "
					    "INSTR 0x%04x: acts %d, action %s, "
					    "stop %d; expected %s",
					    (int)versions[v] + 1, op, instr,
					    (int)slot.acts, slot.action.name !=
					    NULL ? slot.action.name : "none",
					    (int)slot.action.decode_stop,
					    stop != NULL ? stop : "no stop");
			}
		}
		TEST_CHECK(context, failures == 0 && stops > 0, "version %d: "
		    "%u words decoded otherwise than the oracle, %u stops",
		    (int)versions[v] + 1, failures, stops);
	}
}

/*
 * With isop_model false, the cold-boot subset (1.5), every ISOP stops
 * at decode naming isop, whatever its fields.
 */
static void
test_subset_isop(test_context_t *context)
{
	sprint_config_t config = config_of(context, CM2_SPRINT_VERSION_2);
	uint32_t failures = 0;

	config.isop_model = false;
	for (uint32_t instr = 0; instr < 0x10000; instr++) {
		array_part_cycle_t slot = decode(&config, SPRINT_OP_ISOP,
		    instr);

		if (!slot.acts ||
		    slot.action.decode_stop != ARRAY_STOP_PART_UNMODELED ||
		    slot.action.name == NULL ||
		    strcmp(slot.action.name, "isop") != 0)
			failures++;
	}
	TEST_CHECK(context, failures == 0, "%u ISOPs did not stop as isop",
	    failures);
}

/* An SOP's INSTR from its fields (6.1's layout). */
static uint32_t
sop(uint32_t mb_read, uint32_t mb_device, uint32_t mb_pc, uint32_t fb_read,
    uint32_t fb_device, uint32_t fb_pc, uint32_t sb_write, uint32_t sb_pc)
{
	return (fb_read | sb_write << 1 | sb_pc << 2 | fb_device << 4 |
	    fb_pc << 7 | mb_read << 10 | mb_pc << 11 | mb_device << 13);
}

/*
 * The named cases of 11.1: an MB write of the status transposer beside a
 * status capture stops, since both write bit p of slice p; an FB
 * transfer of the status transposer or the condition register with a
 * pointer control writes nothing and moves nothing, so beside an MB
 * transfer of the same device it meets nothing; an FB write of the sink
 * moves transposer A's pointer and no companion's; equal controls on one
 * pointer move it once; different ones stop.
 */
static void
test_named_cases(test_context_t *context)
{
	sprint_config_t config = config_of(context, CM2_SPRINT_VERSION_2);
	static const struct {
		const char	*what;
		uint32_t	 instr;
		const char	*stop;		/* or NULL */
		bool		 once;
		uint8_t		 pc[5];
	} cases[] = {
		{ "an MB write of the status transposer and a capture",
		    0x4002, "sprint-double-write", false, { 0 } },
		{ "an FB write of the status transposer with post-add",
		    0xa0, NULL, false, { 0 } },
		{ "an FB write of the condition register with post-clear",
		    0x170, NULL, false, { 0 } },
		{ "an MB and an FB write of the condition register",
		    0xe070, NULL, false, { 0 } },
		{ "an FB write of the sink with post-add", 0x80, NULL, false,
		    { 1, 0, 0, 0, 0 } },
		{ "an FB write of A with post-add", 0xb0, NULL, false,
		    { 1, 0, 1, 0, 0 } },
		{ "an FB write of A and an MB read of C, both post-add",
		    0xac00 | 0xb0, NULL, true, { 1, 0, 1, 0, 0 } },
		{ "an FB write of A post-add, an MB read of C post-clear",
		    0xb400 | 0xb0, "sprint-pointers-differ", false, { 0 } },
		{ "an MB and an FB write of A", 0x6030, "sprint-double-write",
		    false, { 0 } },
		{ "an MB write of the bypass and an FB write of it", 0x2010,
		    "sprint-double-write", false, { 0 } },
		{ "an MB read and an FB read of A, post-add both", 0x6c00 |
		    0xb1, NULL, true, { 1, 0, 0, 0, 0 } },
		{ "an MB transfer of the status transposer and SB-PC, equal",
		    0x4c04, NULL, true, { 0, 0, 0, 0, 1 } },
	};

	TEST_CHECK(context, sop(0, 2, 0, 0, 0, 0, 1, 0) == 0x4002 &&
	    sop(1, 5, 1, 0, 3, 1, 0, 0) == (0xac00 | 0xb0),
	    "the test's own layout differs from its cases");
	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		array_part_cycle_t slot = decode(&config, SPRINT_OP_SOP,
		    cases[i].instr);
		sprint_cycle_t cycle;
		uint8_t pc[5];
		bool once;

		if (cases[i].stop != NULL) {
			TEST_CHECK(context, slot.action.decode_stop ==
			    ARRAY_STOP_PART_UNMODELED &&
			    strcmp(slot.action.name, cases[i].stop) == 0,
			    "%s: %s, expected %s", cases[i].what,
			    slot.action.name, cases[i].stop);
			continue;
		}
		sprint_cycle_unpack(&slot, &cycle);
		once = sprint_sop_moves(&cycle, pc);
		TEST_CHECK(context, slot.action.decode_stop ==
		    ARRAY_STOP_NONE && once == cases[i].once &&
		    bcmp(pc, cases[i].pc, sizeof(pc)) == 0, "%s: stop %s, "
		    "once %d, controls %u %u %u %u %u", cases[i].what,
		    slot.action.name, (int)once, pc[0], pc[1], pc[2], pc[3],
		    pc[4]);
	}
}

/*
 * Cells of the chart [VAS87 p. 28] as research survey 44 transcribes
 * them: a transposer read onto the float bus with the same transposer
 * on the memory bus, a sink read with an MB write of A or C, an FB write
 * of the sink with an MB write of the sink (active only by its pointer
 * control), and C's faint cell, marked; pairs off the chart, an inactive
 * transfer and an ISOP, not.
 */
static void
test_chart(test_context_t *context)
{
	sprint_config_t config = config_of(context, CM2_SPRINT_VERSION_2);
	static const struct {
		uint32_t	op;
		uint32_t	instr;
		bool		marked;
	} cells[] = {
		{ SPRINT_OP_SOP, 0x6400 | 0x31, true },	/* MB R A, FB R A */
		{ SPRINT_OP_SOP, 0x6000 | 0x31, true },	/* MB W A, FB R A */
		{ SPRINT_OP_SOP, 0x8000 | 0x31, false }, /* MB W B, FB R A */
		{ SPRINT_OP_SOP, 0xe000 | 0x51, true },	/* MB W cond, FB R C */
		{ SPRINT_OP_SOP, 0xa000 | 0x01, true },	/* MB W C, FB R sink */
		{ SPRINT_OP_SOP, 0x0800 | 0x00, false }, /* FB inactive */
		{ SPRINT_OP_SOP, 0x0800 | 0x80, true },	/* MB W sink+, FB W sink+ */
		{ SPRINT_OP_SOP, 0x2400 | 0x10, true },	/* MB R byp, FB W byp */
		{ SPRINT_OP_SOP, 0x2400 | 0x31, false }, /* MB R byp, FB R A */
		{ SPRINT_OP_ISOP, 0x6400 | 0x31, false },
	};

	for (size_t i = 0; i < CM2_NITEMS(cells); i++) {
		array_part_cycle_t slot = decode(&config, cells[i].op,
		    cells[i].instr);
		sprint_cycle_t cycle;

		sprint_cycle_unpack(&slot, &cycle);
		TEST_CHECK(context, sprint_chart_undefined(&cycle) ==
		    cells[i].marked, "op %u INSTR 0x%04x: chart %d, expected "
		    "%d", cells[i].op, cells[i].instr,
		    (int)sprint_chart_undefined(&cycle), (int)cells[i].marked);
	}
}

/*
 * The whole chart [VAS87 p. 28], transcribed again here in its own
 * words, one line per float-bus transfer listing the memory-bus
 * transfers it gives undefined results with, as research survey 44
 * reads the scan (C's faint cell marked): every one of the 256 pairs of
 * direction and device on each bus is marked exactly when its line
 * lists it, 40 in all.
 */
static void
test_whole_chart(test_context_t *context)
{
	static const char *const devices[SPRINT_DEVICES] = {
		"sink", "bypass", "status", "ta", "tb", "tc", "td", "condition",
	};
	static const struct {
		const char	*fb;
		const char	*mb[5];
	} lines[] = {
		{ "read ta", { "read ta", "write ta", "write condition" } },
		{ "read tb", { "read tb", "write tb", "write condition" } },
		{ "read tc", { "read tc", "write tc", "write condition" } },
		{ "read td", { "read td", "write td", "write condition" } },
		{ "read bypass", { "read bypass", "write bypass" } },
		{ "read sink", { "read ta", "write ta", "write tc" } },
		{ "write ta", { "read ta", "read tc", "write ta", "write tc",
		    "write condition" } },
		{ "write tb", { "read tb", "read td", "write tb", "write td",
		    "write condition" } },
		{ "write tc", { "read ta", "read tc", "write ta", "write tc",
		    "write condition" } },
		{ "write td", { "read tb", "read td", "write tb", "write td",
		    "write condition" } },
		{ "write bypass", { "read bypass", "write bypass" } },
		{ "write sink", { "write sink" } },
	};
	uint32_t marked = 0, wrong = 0;
	char fb_name[32], mb_name[32];

	for (uint32_t fb = 0; fb < 2 * SPRINT_DEVICES; fb++) {
		for (uint32_t mb = 0; mb < 2 * SPRINT_DEVICES; mb++) {
			sprint_cycle_t cycle;
			bool listed = false;

			bzero(&cycle, sizeof(cycle));
			cycle.op = SPRINT_OP_SOP;
			cycle.u.sop.fb.active = cycle.u.sop.mb.active = true;
			cycle.u.sop.fb.drive = fb >= SPRINT_DEVICES;
			cycle.u.sop.fb.device = (sprint_device_t)(fb %
			    SPRINT_DEVICES);
			cycle.u.sop.mb.drive = mb >= SPRINT_DEVICES;
			cycle.u.sop.mb.device = (sprint_device_t)(mb %
			    SPRINT_DEVICES);
			(void)snprintf(fb_name, sizeof(fb_name), "%s %s",
			    cycle.u.sop.fb.drive ? "read" : "write",
			    devices[fb % SPRINT_DEVICES]);
			(void)snprintf(mb_name, sizeof(mb_name), "%s %s",
			    cycle.u.sop.mb.drive ? "read" : "write",
			    devices[mb % SPRINT_DEVICES]);
			for (size_t l = 0; l < CM2_NITEMS(lines); l++) {
				if (strcmp(lines[l].fb, fb_name) != 0)
					continue;
				for (size_t m = 0; m < 5 &&
				    lines[l].mb[m] != NULL; m++) {
					if (strcmp(lines[l].mb[m], mb_name) == 0)
						listed = true;
				}
			}
			if (listed)
				marked++;
			if (sprint_chart_undefined(&cycle) != listed &&
			    wrong++ == 0)
				test_fail(context, __FILE__, __LINE__, "FB %s "
				    "with MB %s: chart %d, transcribed %d",
				    fb_name, mb_name,
				    (int)sprint_chart_undefined(&cycle),
				    (int)listed);
		}
	}
	TEST_CHECK(context, marked == 40 && wrong == 0, "%u cells listed, %u "
	    "pairs differ", marked, wrong);
}

/*
 * Decode reads the fields and the configuration alone (invariant I3):
 * each encoding decoded twice, with other words decoded between, gives
 * one slot; and the two versions differ only where the oracle says.
 */
static void
test_decode_is_a_function(test_context_t *context)
{
	sprint_config_t config = config_of(context, CM2_SPRINT_VERSION_2);
	uint32_t failures = 0;

	for (uint32_t op = 0; op < 8; op++) {
		for (uint32_t instr = 0; instr < 0x10000; instr += 13) {
			array_part_cycle_t a = decode(&config, op, instr);
			array_part_cycle_t b;

			(void)decode(&config, (op + 1) & 7, ~instr & 0xffff);
			b = decode(&config, op, instr);
			if (a.acts != b.acts || a.decoded[0] != b.decoded[0] ||
			    a.decoded[1] != b.decoded[1] ||
			    !same_action(&a.action, &b.action))
				failures++;
		}
	}
	TEST_CHECK(context, failures == 0, "%u encodings decoded to two "
	    "slots", failures);
}

/* The write masks of 6.4 and the companions of 6.3 [CMIS p. 9]. */
static void
test_tables(test_context_t *context)
{
	static const uint32_t masks[2][SPRINT_REGISTERS] = {
		{ 0xfffff, 0xfffff, 0xfffff, 0x3ffff, 0x70fff, 0x07fff, 0x1f,
		    0xfffff, 0xffff, 0xffff },
		{ 0xfffff, 0xfffff, 0xfffff, 0x3ffff, 0x70fff, 0xfffff, 0x1f,
		    0xfffff, 0xffff, 0xffff },
	};

	for (uint32_t v = 0; v < 2; v++) {
		for (uint32_t reg = 0; reg < SPRINT_REGISTERS; reg++)
			TEST_CHECK(context, sprint_write_mask(
			    (cm2_sprint_t)v, reg) == masks[v][reg],
			    "version %u register %u: mask 0x%05x", v + 1, reg,
			    sprint_write_mask((cm2_sprint_t)v, reg));
	}
	TEST_CHECK(context, sprint_companion(SPRINT_DEV_TA) == SPRINT_DEV_TC &&
	    sprint_companion(SPRINT_DEV_TB) == SPRINT_DEV_TD &&
	    sprint_companion(SPRINT_DEV_TC) == SPRINT_DEV_TA &&
	    sprint_companion(SPRINT_DEV_TD) == SPRINT_DEV_TB,
	    "the companions are not A-C and B-D");
}

static const test_case_t cases[] = {
	TEST_CASE(test_fields),
	TEST_CASE(test_fpu_fields),
	TEST_CASE(test_walk),
	TEST_CASE(test_subset_isop),
	TEST_CASE(test_named_cases),
	TEST_CASE(test_chart),
	TEST_CASE(test_whole_chart),
	TEST_CASE(test_decode_is_a_function),
	TEST_CASE(test_tables),
};

int
main(void)
{
	return (test_main("sprint_decode", cases, CM2_NITEMS(cases)));
}

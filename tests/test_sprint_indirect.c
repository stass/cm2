/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * SPRINT's address formation and its RAS/CAS pipeline
 * (docs/design-sprint-fpu.md 6.5), under each fast-path set:
 * - rules 1 to 4 at their edges [ARC61 tape 2, cm-optional
 *   diagnostics/sprint/f6100/indirect-address-tests.sbin4, the
 *   comparator, adder and conditional tests]: offsets VP-SIZE - 1 and
 *   VP-SIZE, a carry out of bit 19, a 0 condition bit with configuration
 *   bit 16 set and clear;
 * - each memory-size setting's rearrangement, against the rule of 6.5;
 * - through the array: an address formed by an FB read lands at the end
 *   of the next cycle, so a SPRINT-RUG read of register 7 sees it two
 *   words later and not one; two addresses in flight; a register-7 write
 *   under a landing address; the flags each landed address keeps; and
 *   the sink's offset, transposer A's pointer. The ISOP, which uses the
 *   landed address, is test_sprint_isop.c's.
 */

#include <stdbool.h>
#include <stdint.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/inference.h>

#include "array/array_types.h"
#include "array/part.h"
#include "sprint/sprint_impl.h"
#include "support/sprint_rig.h"

#include "harness.h"

#define NODES		2

/* The flags in bits 22:20 of a formed address (6.5). */
#define FLAGS(word)	((word) >> 20)
#define SETTING_1M	2	/* configuration bits 8:7 of the 1M setting */

/*
 * Rules 1 to 4 of address formation (6.5) at their edges [ARC61 tape 2,
 * cm-optional diagnostics/sprint/f6100/indirect-address-tests.sbin4, the
 * comparator, adder and conditional tests; CMIS p. 38].
 */
static void
test_formation_rules(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint32_t	 offset;
		bool		 condition;
		uint32_t	 base, size, scratch, config;
		uint32_t	 address;
		uint32_t	 flags;
	} cases[] = {
		{ "VP-SIZE - 1", 0x0ff, true, 0x1000, 0x100, 0x777, 0,
		    0x10ff, 0 },
		{ "VP-SIZE", 0x100, true, 0x1000, 0x100, 0x777, 0, 0x777,
		    SPRINT_IA_BAD | SPRINT_IA_BOUND_EQUAL },
		{ "beyond VP-SIZE", 0x101, true, 0x1000, 0x100, 0x777, 0,
		    0x777, SPRINT_IA_BAD },
		{ "a carry out of bit 19", 0x800, true, 0xff800, 0xfffff,
		    0x55, 0, 0x55, SPRINT_IA_BAD },
		{ "no carry at the top", 0x7ff, true, 0xff800, 0xfffff, 0x55,
		    0, 0xfffff, 0 },
		{ "bit 16, condition 0", 0x10, false, 0x1000, 0x100, 0x777,
		    0x10000, 0x777, 0 },
		{ "bit 16, condition 1", 0x10, true, 0x1000, 0x100, 0x777,
		    0x10000, 0x1010, 0 },
		{ "condition 0 without bit 16", 0x10, false, 0x1000, 0x100,
		    0x777, 0, 0x1010, 0 },
		{ "bit 16 before the bound", 0x200, false, 0x1000, 0x100,
		    0x777, 0x10000, 0x777, 0 },
		{ "offset bits 31:20 ignored", 0xfff00010, true, 0x1000,
		    0x100, 0x777, 0, 0x1010, 0 },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		uint32_t formed = sprint_form_address(cases[i].offset,
		    cases[i].condition, cases[i].base, cases[i].size,
		    cases[i].scratch, cases[i].config);

		TEST_CHECK(context, (formed & 0xfffff) == cases[i].address &&
		    FLAGS(formed) == cases[i].flags, "%s: 0x%05x flags %u, "
		    "expected 0x%05x flags %u", cases[i].what,
		    formed & 0xfffff, FLAGS(formed), cases[i].address,
		    cases[i].flags);
	}
}

/*
 * The rearrangement (6.5): the column in bits 9:0 and the row in 19:10,
 * row bits 18:10 from address bits 16:8, 17:9 or 18:10 under the 64K,
 * 256K and 1M settings, bit 19 from bit 19; setting 3 forms nothing
 * [indirect-address-tests.sbin4; manual 5.3].
 */
static void
test_rearrangement(test_context_t *context)
{
	static const uint32_t low[3] = { 8, 9, 10 };
	uint32_t failures = 0, ras_cas;

	for (uint32_t setting = 0; setting < 3; setting++) {
		for (uint32_t p = 0; p < 0x100000; p += 0x3f1) {
			uint32_t expected = (p & 0x3ff) | (p & 0x80000) |
			    ((p >> low[setting]) & 0x1ff) << 10;

			if (!memory_sprint_ras_cas(setting, p, &ras_cas) ||
			    ras_cas != expected)
				failures++;
		}
	}
	TEST_CHECK(context, failures == 0 && !memory_sprint_ras_cas(3, 0x1234,
	    &ras_cas), "%u addresses rearranged otherwise than 6.5",
	    failures);
}

static bool
open_rig(test_context_t *context, sprint_rig_t *rig)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_open(rig, 64, 64, 1,
	    CM2_SPRINT_VERSION_2, context->fastpaths, &error), CM2_OK,
	    &error));
}

static bool
word(test_context_t *context, sprint_rig_t *rig, uint32_t op, uint32_t instr)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_word(rig, op, instr, 0,
	    0, &error), CM2_OK, &error));
}

static bool
write_register(test_context_t *context, sprint_rig_t *rig, uint32_t reg,
    uint32_t value)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_write_register(rig, reg,
	    value, &error), CM2_OK, &error));
}

static bool
load_bypass(test_context_t *context, sprint_rig_t *rig, uint32_t value)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_load_bypass(rig, value,
	    &error), CM2_OK, &error));
}

static uint32_t
bypass_of(sprint_rig_t *rig, uint32_t n)
{
	sprint_node_t node;

	(void)sprint_rig_node(rig, n, &node);
	return (node.bypass);
}

/* The FB read of the bypass: its word is the offset (6.5). */
static uint16_t
fb_read_bypass(void)
{
	return (SPRINT_RIG_SOP_FIELDS(.fb_read = 1,
	    .fb_device = SPRINT_RIG_BYPASS));
}

static uint16_t
read_register_7(void)
{
	return (sprint_rig_rug(true, 7, false));
}

/* The base, bound and scratch of these cases, and the 1M setting. */
static bool
set_up(test_context_t *context, sprint_rig_t *rig, uint32_t setting)
{
	return (write_register(context, rig, 0, 0x40000) &&
	    write_register(context, rig, 1, 0x80000) &&
	    write_register(context, rig, 2, 0x00777) &&
	    write_register(context, rig, 4, setting << 7));
}

/* What an offset forms under set_up(), rearranged by the setting. */
static uint32_t
formed(uint32_t offset, uint32_t setting)
{
	uint32_t ras_cas = 0;

	(void)memory_sprint_ras_cas(setting, (offset & 0xfffff) + 0x40000,
	    &ras_cas);
	return (ras_cas);
}

/*
 * The pipeline [indirect-address-tests.sbin4, the pin test; VAS87
 * p. 13]: an address formed at c lands at the end of c + 1, so register
 * 7 read at c + 1 gives the old value and read at c + 2 the new one,
 * under each memory-size setting.
 */
static void
test_pipeline(test_context_t *context)
{
	for (uint32_t setting = 0; setting < 3; setting++) {
		sprint_rig_t rig;
		const uint32_t offset = 0x2b5a3;

		if (!open_rig(context, &rig))
			return;
		if (!set_up(context, &rig, setting) ||
		    !load_bypass(context, &rig, offset) ||
		    !word(context, &rig, SPRINT_RIG_SOP, fb_read_bypass()) ||
		    !word(context, &rig, SPRINT_RIG_RUG, read_register_7())) {
			sprint_rig_close(&rig);
			return;
		}
		TEST_CHECK(context, bypass_of(&rig, 1) == 0, "setting %u: "
		    "register 7 read at c + 1 gave 0x%05x", setting,
		    bypass_of(&rig, 1));
		(void)word(context, &rig, SPRINT_RIG_RUG, read_register_7());
		TEST_CHECK(context, bypass_of(&rig, 1) == formed(offset,
		    setting), "setting %u: register 7 read at c + 2 gave "
		    "0x%05x, expected 0x%05x", setting, bypass_of(&rig, 1),
		    formed(offset, setting));
		sprint_rig_close(&rig);
	}
}

/* A section's count of clocked bundles. */
static uint64_t
clocked_of(sprint_rig_t *rig, uint32_t section)
{
	cm2_array_item_t item;
	cm2_array_view_t view;
	uint64_t clocked = UINT64_MAX;

	bzero(&item, sizeof(item));
	item.kind = CM2_ARRAY_ITEM_PIPELINE;
	item.field = CM2_ARRAY_PIPELINE_CLOCKED;
	item.section = section;
	item.entry = CM2_ARRAY_PIPELINE_CLOCKED_ENTRY;
	if (cm2_array_observe(rig->machine.array, CM2_ARRAY_NOW, &view,
	    NULL) == CM2_OK)
		(void)cm2_array_read(&view, &item, &clocked, NULL);
	return (clocked);
}

/*
 * Whether node 0's landed address and the address in flight are as
 * given, the latter landing at the end of the section's next word.
 */
static bool
pipeline_is(sprint_rig_t *rig, uint32_t landed, uint32_t in_flight)
{
	sprint_control_t control;
	sprint_node_t node;

	if (!sprint_rig_node(rig, 0, &node) ||
	    !sprint_rig_control(rig, 0, &control))
		return (false);
	return (node.ras_cas == landed && node.ia_addr == in_flight &&
	    control.ia_clock == clocked_of(rig, 0));
}

/*
 * Two addresses in flight within a word (6.5), from the pipeline's
 * one-word latency [indirect-address-tests.sbin4, the pin test; VAS87
 * p. 13]: FB reads in back-to-back words c and c + 1, the first of the
 * bypass and the second of the sink. In word c + 1 the first address
 * lands, at the word's end, and the second enters behind it, so after
 * the pair the canonical state holds the first in RAS/CAS and the
 * second in flight, landing at the end of the next word; a register-7
 * read in that word gives the first, one a word later the second. The
 * sink's offset is transposer A's pointer, here 0.
 */
static void
test_two_in_flight(test_context_t *context)
{
	const uint32_t first = formed(0x333, SETTING_1M);
	const uint32_t second = formed(0, SETTING_1M);
	sprint_rig_t rig;

	if (!open_rig(context, &rig))
		return;
	if (!set_up(context, &rig, SETTING_1M) ||
	    !load_bypass(context, &rig, 0x333) ||
	    !word(context, &rig, SPRINT_RIG_SOP, fb_read_bypass()) ||
	    !word(context, &rig, SPRINT_RIG_SOP, SPRINT_RIG_SOP_FIELDS(
	    .fb_read = 1, .fb_device = SPRINT_RIG_SINK))) {
		sprint_rig_close(&rig);
		return;
	}
	TEST_CHECK(context, pipeline_is(&rig, first, second), "after the "
	    "pair: expected 0x%05x landed and 0x%05x in flight", first,
	    second);
	(void)word(context, &rig, SPRINT_RIG_RUG, read_register_7());
	{
		sprint_control_t control;
		sprint_node_t node;

		(void)sprint_rig_node(&rig, 0, &node);
		(void)sprint_rig_control(&rig, 0, &control);
		TEST_CHECK(context, node.bypass == first &&
		    node.ras_cas == second && node.ia_addr == 0 &&
		    control.ia_clock == 0, "register 7 in the next word gave "
		    "0x%05x, expected 0x%05x; then RAS/CAS 0x%05x, 0x%05x in "
		    "flight landing at %llu", node.bypass, first, node.ras_cas,
		    node.ia_addr, (unsigned long long)control.ia_clock);
	}
	(void)word(context, &rig, SPRINT_RIG_RUG, read_register_7());
	TEST_CHECK(context, bypass_of(&rig, 0) == second, "register 7 a word "
	    "later gave 0x%05x, expected 0x%05x", bypass_of(&rig, 0), second);
	sprint_rig_close(&rig);
}

/*
 * A register-7 write sets RAS/CAS and clears its flags; an address
 * landing at the end of its word lands over it (6.4,
 * sprint-ras-cas-order: no source orders the two). Written in the word
 * after the FB read, while the address is in flight, the landed address
 * wins with its flags and the mark of the order, and the register-7
 * read that uses it records sprint-ras-cas-order, which nothing records
 * before; written a word later, after the landing, the write wins, and
 * the read records nothing of the order.
 */
static void
test_register_7_write(test_context_t *context)
{
	uint32_t scratch = 0;
	sprint_rig_t rig;
	sprint_node_t node;

	(void)memory_sprint_ras_cas(2, 0x777, &scratch);
	for (uint32_t later = 0; later < 2; later++) {
		if (!open_rig(context, &rig))
			return;
		(void)set_up(context, &rig, 2);
		(void)load_bypass(context, &rig, 0x80000);	/* VP-SIZE */
		(void)word(context, &rig, SPRINT_RIG_SOP, fb_read_bypass());
		(void)sprint_rig_node(&rig, 1, &node);
		TEST_CHECK(context, node.ras_cas == 0 &&
		    node.ia_flags == (SPRINT_IA_BAD | SPRINT_IA_BOUND_EQUAL),
		    "in flight: RAS/CAS 0x%05x, flags %u", node.ras_cas,
		    node.ia_flags);
		if (later != 0)
			(void)word(context, &rig, SPRINT_RIG_NOP, 0);
		(void)word(context, &rig, SPRINT_RIG_RUG, sprint_rig_rug(false,
		    7, false));
		(void)word(context, &rig, SPRINT_RIG_NOP, 0);
		(void)sprint_rig_node(&rig, 1, &node);
		if (later == 0)
			TEST_CHECK(context, node.ras_cas == scratch &&
			    node.ras_cas_flags == (SPRINT_IA_BAD |
			    SPRINT_IA_BOUND_EQUAL | SPRINT_RAS_CAS_OVER_WRITE),
			    "a write while the address is in flight: 0x%05x "
			    "flags %u, expected 0x%05x", node.ras_cas,
			    node.ras_cas_flags, scratch);
		else
			TEST_CHECK(context, node.ras_cas == 0x80000 &&
			    node.ras_cas_flags == 0, "a write after the "
			    "landing: 0x%05x flags %u", node.ras_cas,
			    node.ras_cas_flags);
		TEST_CHECK(context, !sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_RAS_CAS_ORDER), "the order was "
		    "recorded before a word used the landed address");
		(void)word(context, &rig, SPRINT_RIG_RUG, read_register_7());
		TEST_CHECK(context, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_RAS_CAS_ORDER) == (later == 0),
		    "the register-7 read %s sprint-ras-cas-order",
		    later == 0 ? "did not record" : "recorded");
		sprint_rig_close(&rig);
	}
}

/*
 * The sink's offset is transposer A's pointer, zero-extended, and its
 * condition bit A's too; an offset with bits 31:20 set, and the bypass's
 * under configuration bit 16, form flagged sprint-offset-source (6.5).
 */
static void
test_offset_sources(test_context_t *context)
{
	sprint_rig_t rig;
	sprint_node_t node;

	if (!open_rig(context, &rig))
		return;
	(void)set_up(context, &rig, 2);
	(void)write_register(context, &rig, 5, 21);
	(void)word(context, &rig, SPRINT_RIG_SOP,
	    SPRINT_RIG_SOP_FIELDS(.fb_read = 1, .fb_device = SPRINT_RIG_SINK));
	(void)word(context, &rig, SPRINT_RIG_NOP, 0);
	(void)sprint_rig_node(&rig, 0, &node);
	TEST_CHECK(context, node.ras_cas == formed(21, 2) &&
	    node.ras_cas_flags == 0 && sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_SINK_DEVICE), "the sink's offset: 0x%05x "
	    "flags %u", node.ras_cas, node.ras_cas_flags);
	(void)load_bypass(context, &rig, 0xfff00005);
	(void)word(context, &rig, SPRINT_RIG_SOP, fb_read_bypass());
	(void)word(context, &rig, SPRINT_RIG_NOP, 0);
	(void)sprint_rig_node(&rig, 0, &node);
	TEST_CHECK(context, node.ras_cas == formed(5, 2) &&
	    node.ras_cas_flags == SPRINT_IA_OFFSET_SOURCE, "bits 31:20 "
	    "set: 0x%05x flags %u", node.ras_cas, node.ras_cas_flags);
	sprint_rig_close(&rig);
}

/*
 * A SPRINT-RUG read of register 7 hands the landed address to the
 * bypass, and from there to memory, so it records the readings the
 * address was formed under (D7): an offset equal to VP-SIZE gives
 * VP-SCRATCH under sprint-bound-compare, where a strictly-greater bound
 * would give the offset; an offset with bits 31:20 set forms under
 * sprint-offset-source. Neither is recorded before the read, nor for an
 * address formed under neither.
 */
static void
test_register_7_records(test_context_t *context)
{
	sprint_rig_t rig;

	if (!open_rig(context, &rig))
		return;
	if (write_register(context, &rig, 0, 0) &&
	    write_register(context, &rig, 1, 5) &&
	    write_register(context, &rig, 2, 0x777) &&
	    write_register(context, &rig, 4, SETTING_1M << 7) &&
	    load_bypass(context, &rig, 5) &&
	    word(context, &rig, SPRINT_RIG_SOP, fb_read_bypass()) &&
	    word(context, &rig, SPRINT_RIG_NOP, 0)) {
		TEST_CHECK(context, !sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_BOUND_COMPARE), "recorded before "
		    "anything read the address");
		(void)word(context, &rig, SPRINT_RIG_RUG, read_register_7());
		TEST_CHECK(context, bypass_of(&rig, 0) == 0x777 &&
		    sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_BOUND_COMPARE) &&
		    !sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_OFFSET_SOURCE), "the bound: bypass "
		    "0x%05x, records %d %d", bypass_of(&rig, 0),
		    (int)sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_BOUND_COMPARE),
		    (int)sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_OFFSET_SOURCE));
	}
	sprint_rig_close(&rig);

	if (!open_rig(context, &rig))
		return;
	if (set_up(context, &rig, SETTING_1M) &&
	    load_bypass(context, &rig, 0x00005) &&
	    word(context, &rig, SPRINT_RIG_SOP, fb_read_bypass()) &&
	    word(context, &rig, SPRINT_RIG_NOP, 0) &&
	    word(context, &rig, SPRINT_RIG_RUG, read_register_7()))
		TEST_CHECK(context, !sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_BOUND_COMPARE) &&
		    !sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_OFFSET_SOURCE), "an address formed "
		    "under neither reading recorded one");
	if (load_bypass(context, &rig, 0xfff00005) &&
	    word(context, &rig, SPRINT_RIG_SOP, fb_read_bypass()) &&
	    word(context, &rig, SPRINT_RIG_NOP, 0)) {
		TEST_CHECK(context, !sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_OFFSET_SOURCE), "recorded before "
		    "anything read the address");
		(void)word(context, &rig, SPRINT_RIG_RUG, read_register_7());
		TEST_CHECK(context, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_OFFSET_SOURCE), "bits 31:20 set: "
		    "the read recorded nothing");
	}
	sprint_rig_close(&rig);
}

/* Restore section 0's count of clocked bundles, as a test program may. */
static cm2_status_t
restore_clocked(sprint_rig_t *rig, uint64_t value, cm2_error_t *error)
{
	cm2_array_item_t item;

	bzero(&item, sizeof(item));
	item.kind = CM2_ARRAY_ITEM_PIPELINE;
	item.field = CM2_ARRAY_PIPELINE_CLOCKED;
	item.section = 0;
	item.entry = CM2_ARRAY_PIPELINE_CLOCKED_ENTRY;
	return (cm2_array_restore(rig->machine.array, &item, value, error));
}

/*
 * The section clock only runs forward under a part that settles
 * (design-array.md 7.1): with an address in flight, a restore that takes
 * the count of clocked bundles back is refused, and the words after it
 * keep one address in flight and land each in turn. A restore that takes
 * the count forward is accepted, and lands the address it passes.
 */
static void
test_clock_rollback(test_context_t *context)
{
	sprint_rig_t rig;
	sprint_node_t node;
	cm2_error_t error;
	cm2_status_t status;

	if (!open_rig(context, &rig))
		return;
	for (uint32_t i = 0; i < 50; i++) {
		if (!word(context, &rig, SPRINT_RIG_NOP, 0)) {
			sprint_rig_close(&rig);
			return;
		}
	}
	if (!set_up(context, &rig, SETTING_1M) ||
	    !load_bypass(context, &rig, 0x123) ||
	    !word(context, &rig, SPRINT_RIG_SOP, fb_read_bypass())) {
		sprint_rig_close(&rig);
		return;
	}
	cm2_error_clear(&error);
	status = restore_clocked(&rig, 0, &error);
	TEST_CHECK(context, status == CM2_ERR_INVALID &&
	    error.message[0] != '\0', "a backward restore of the count: "
	    "status %d (%s)", (int)status, error.message);
	for (uint32_t i = 0; i < 12; i++) {
		cm2_error_clear(&error);
		status = sprint_rig_word(&rig, SPRINT_RIG_SOP,
		    fb_read_bypass(), 0, 0, &error);
		if (status != CM2_OK)
			break;
	}
	(void)sprint_rig_node(&rig, 0, &node);
	TEST_CHECK(context, status == CM2_OK &&
	    cm2_array_run_state(rig.machine.array) == CM2_ARRAY_RUNNING &&
	    node.ras_cas == formed(0x123, SETTING_1M) &&
	    node.ia_addr == formed(0x123, SETTING_1M),
	    "the words after the refusal: status %d (%s), RAS/CAS 0x%05x, "
	    "in flight 0x%05x", (int)status, error.message, node.ras_cas,
	    node.ia_addr);

	/* Forward, after the cycle count that bounds it: the address lands. */
	(void)load_bypass(context, &rig, 0x456);
	(void)word(context, &rig, SPRINT_RIG_SOP, fb_read_bypass());
	{
		cm2_array_item_t cycle;
		uint64_t clocked = clocked_of(&rig, 0);

		bzero(&cycle, sizeof(cycle));
		cycle.kind = CM2_ARRAY_ITEM_COUNTER;
		cycle.field = CM2_ARRAY_COUNTER_CYCLE;
		cm2_error_clear(&error);
		status = cm2_array_restore(rig.machine.array, &cycle,
		    cm2_array_next_cycle(rig.machine.array) + 1, &error);
		if (status == CM2_OK)
			status = restore_clocked(&rig, clocked + 1, &error);
	}
	(void)sprint_rig_node(&rig, 0, &node);
	TEST_CHECK(context, status == CM2_OK &&
	    node.ras_cas == formed(0x456, SETTING_1M), "a forward restore: "
	    "status %d (%s), RAS/CAS 0x%05x", (int)status, error.message,
	    node.ras_cas);
	sprint_rig_close(&rig);
}

/*
 * A bundle that clocks some sections only (design-array.md 5.6): each
 * section keeps time by its own count of clocked bundles, so an address
 * an FB read forms in section 0 stays in flight through words that clock
 * section 1 alone, lands at the end of section 0's next word, and
 * section 1, which formed none, holds none.
 */
static void
test_partial_clocking(test_context_t *context)
{
	const uint32_t address = formed(0x123, SETTING_1M);
	const uint32_t far = 32;	/* section 1's first node */
	sprint_control_t control[2];
	sprint_node_t near_node, far_node;
	sprint_rig_t rig;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, sprint_rig_open(&rig, 2048, 64, 2,
	    CM2_SPRINT_VERSION_2, context->fastpaths, &error), CM2_OK,
	    &error))
		return;
	if (!set_up(context, &rig, SETTING_1M) ||
	    !load_bypass(context, &rig, 0x123)) {
		sprint_rig_close(&rig);
		return;
	}
	rig.clocked = 0x1;
	(void)word(context, &rig, SPRINT_RIG_SOP, fb_read_bypass());
	rig.clocked = 0x2;
	for (uint32_t i = 0; i < 3; i++)
		(void)word(context, &rig, SPRINT_RIG_NOP, 0);
	(void)sprint_rig_control(&rig, 0, &control[0]);
	(void)sprint_rig_control(&rig, 1, &control[1]);
	(void)sprint_rig_node(&rig, 0, &near_node);
	(void)sprint_rig_node(&rig, far, &far_node);
	TEST_CHECK(context, clocked_of(&rig, 0) + 2 == clocked_of(&rig, 1) &&
	    control[0].ia_clock == clocked_of(&rig, 0) &&
	    near_node.ia_addr == address && control[1].ia_clock == 0 &&
	    far_node.ia_addr == 0 && control[1].settled ==
	    clocked_of(&rig, 1), "after section 1's words: clocks %llu and "
	    "%llu, in flight at %llu (0x%05x) and %llu (0x%05x)",
	    (unsigned long long)clocked_of(&rig, 0),
	    (unsigned long long)clocked_of(&rig, 1),
	    (unsigned long long)control[0].ia_clock, near_node.ia_addr,
	    (unsigned long long)control[1].ia_clock, far_node.ia_addr);

	rig.clocked = 0x1;
	(void)word(context, &rig, SPRINT_RIG_RUG, read_register_7());
	TEST_CHECK(context, bypass_of(&rig, 0) == 0, "section 0's next word "
	    "read 0x%05x", bypass_of(&rig, 0));
	(void)word(context, &rig, SPRINT_RIG_RUG, read_register_7());
	TEST_CHECK(context, bypass_of(&rig, 0) == address &&
	    bypass_of(&rig, far) == 0x123, "a word later: section 0 read "
	    "0x%05x, section 1's bypass 0x%08x", bypass_of(&rig, 0),
	    bypass_of(&rig, far));
	sprint_rig_close(&rig);
}

static const test_case_t cases[] = {
	TEST_CASE(test_formation_rules),
	TEST_CASE(test_rearrangement),
	TEST_CASE(test_pipeline),
	TEST_CASE(test_two_in_flight),
	TEST_CASE(test_register_7_write),
	TEST_CASE(test_offset_sources),
	TEST_CASE(test_register_7_records),
	TEST_CASE(test_clock_rollback),
	TEST_CASE(test_partial_clocking),
};

int
main(void)
{
	return (test_main("sprint_indirect", cases, CM2_NITEMS(cases)));
}

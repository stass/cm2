/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * SPRINT's ISOP (docs/design-sprint-fpu.md 6.5, 6.7), through the array,
 * under each fast-path set, so the lazy settling of sprint-lazy meets the
 * eager model and the packed engine the reference one:
 * - TMC's indirect-address pin test [ARC61 tape 2, cm-optional
 *   diagnostics/sprint/f6100/indirect-address-tests.sbin4;
 *   paris/hardware/sprint/f6100/indirect-address.lisp]: under the 64K
 *   setting each of its addresses in turn, held in the bypass, which an
 *   ISOP two words later writes to memory at itself; then, after it,
 *   every node at its own address in one ISOP;
 * - the pipeline: an ISOP the word after the formation uses the address
 *   landed before it, and an ISOP's own offset read forms the next;
 * - an indirect read into the bypass, then written out by an SOP, as
 *   TMC's read-from-bypass macro does, with the load check at each
 *   node's own row;
 * - TMC's ISOP error test [same files; VAS87 pp. 10, 11, 13]: of two
 *   offsets, the one beyond VP-SIZE sets VP-ERROR whatever the enables
 *   and reaches memory at VP-SCRATCH; the error output follows ERROR-EN
 *   and ERR-ON-VP, and the global output GLOBAL-EN;
 * - selection both ways [VAS87 p. 13]: a deselected SPRINT drives the
 *   bypass for an MB read, latches and checks nothing for an MB write,
 *   ignores the MB pointer control and sets no VP-ERROR, but forms its
 *   next address and moves the offset's pointer; sprint-even-odd;
 * - equal controls on one pointer, which move it once in every node;
 * - an MB write of the status transposer, which checks the word but
 *   leaves the transposer and the status pointer alone (6.5, step 5);
 * - the decode-time stops through the array, an ISOP beside a chip
 *   action that reaches memory at the cycle's row among them;
 * - the records the rows and the landed address rest on:
 *   memory-address-alias where the cycle reaches memory, power-up-zero
 *   for a read at rows no step wrote, the landed address's readings and
 *   sprint-turnaround after a SPRINT-RUG write;
 * - the written bits of memory under per-node rows.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/inference.h>

#include "array/array_tables.h"
#include "array/array_types.h"
#include "sprint/sprint_impl.h"
#include "support/sprint_rig.h"

#include "harness.h"

#define PROCESSORS	256
#define NODES		(PROCESSORS / 32)
#define MEMORY_BITS	65536
#define WE_BOTH		1

/*
 * Register 4's bits (6.4): the enables and EVEN-ODD; bits 8:7 clear
 * select the 64K setting, which every case uses.
 */
#define CONFIG_ERROR_EN		UINT32_C(0x001)
#define CONFIG_GLOBAL_EN	UINT32_C(0x002)
#define CONFIG_ERR_VP		UINT32_C(0x010)
#define CONFIG_ODD		UINT32_C(0x800)
#define STATUS_SBE_LOW		UINT32_C(0x01)
#define STATUS_VP		UINT32_C(0x20)

/* Rows the cases stage words in, away from every address they form. */
#define BYPASS_ROW	0x8000
#define CONFIG_ROW	0x8001
#define COLUMN_ROWS	0x9000

/* --- The rig ------------------------------------------------------------ */

static bool
open_rig(test_context_t *context, sprint_rig_t *rig, cm2_sprint_t version)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_open(rig, PROCESSORS,
	    MEMORY_BITS, 1, version, context->fastpaths, &error), CM2_OK,
	    &error));
}

static bool
word(test_context_t *context, sprint_rig_t *rig, uint32_t op, uint32_t instr,
    uint32_t maddr, uint8_t we_cntl)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_word(rig, op, instr,
	    maddr, we_cntl, &error), CM2_OK, &error));
}

static bool
nop(test_context_t *context, sprint_rig_t *rig)
{
	return (word(context, rig, SPRINT_RIG_NOP, 0, 0, 0));
}

static bool
write_register(test_context_t *context, sprint_rig_t *rig, uint32_t reg,
    uint32_t value)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_write_register(rig, reg,
	    value, &error), CM2_OK, &error));
}

/* The same bypass in every node, by LBL and LBH. */
static bool
load_bypass(test_context_t *context, sprint_rig_t *rig, uint32_t value)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_load_bypass(rig, value,
	    &error), CM2_OK, &error));
}

/* Registers 0 to 2, the base, bound and scratch, in every node. */
static bool
set_vp(test_context_t *context, sprint_rig_t *rig, uint32_t base,
    uint32_t size, uint32_t scratch)
{
	if (!write_register(context, rig, 0, base))
		return (false);
	if (!write_register(context, rig, 1, size))
		return (false);
	return (write_register(context, rig, 2, scratch));
}

/* Store one word per node at a row, each with its ECC check bits. */
static bool
store_nodes(test_context_t *context, sprint_rig_t *rig, uint32_t row,
    const uint32_t words[NODES])
{
	for (uint32_t n = 0; n < NODES; n++) {
		if (!TEST_REQUIRE(context, sprint_rig_store(rig, n, row,
		    words[n], 0, 0), "a store at row 0x%x was refused", row))
			return (false);
	}
	return (true);
}

/* Each node's bypass from its word at a row: an SOP's MB write. */
static bool
load_bypass_from(test_context_t *context, sprint_rig_t *rig, uint32_t row)
{
	return (word(context, rig, SPRINT_RIG_SOP, SPRINT_RIG_SOP_FIELDS(
	    .mb_device = SPRINT_RIG_BYPASS), row, 0));
}

/* Each node's bypass, one word per node, through memory. */
static bool
set_bypass(test_context_t *context, sprint_rig_t *rig,
    const uint32_t words[NODES])
{
	if (!store_nodes(context, rig, BYPASS_ROW, words))
		return (false);
	return (load_bypass_from(context, rig, BYPASS_ROW));
}

/*
 * A register per node, as TMC's status tests set register 4: a
 * SPRINT-RUG write with MB-ENABLE latches each node's word into the
 * bypass, and a write of the register stores it. The first write also
 * stores the old bypass in register 1, which set_vp() writes after.
 */
static bool
write_register_nodes(test_context_t *context, sprint_rig_t *rig,
    uint32_t reg, const uint32_t values[NODES])
{
	if (!store_nodes(context, rig, CONFIG_ROW, values))
		return (false);
	if (!word(context, rig, SPRINT_RIG_RUG, sprint_rig_rug(false, 1, true),
	    CONFIG_ROW, 0))
		return (false);
	return (word(context, rig, SPRINT_RIG_RUG, sprint_rig_rug(false, reg,
	    false), 0, 0));
}

/* Register 4 per node. */
static bool
configure_nodes(test_context_t *context, sprint_rig_t *rig,
    const uint32_t config[NODES])
{
	return (write_register_nodes(context, rig, 4, config));
}

/* The same configuration in every node. */
static bool
configure(test_context_t *context, sprint_rig_t *rig, uint32_t value)
{
	return (write_register(context, rig, 4, value));
}

/*
 * Column 0 of transposer `device` in each node from one word per node:
 * a column read takes bit p of each of the 32 rows (6.3), so row r
 * takes bit r of the word, by 32 MB writes with post-add, after which
 * the pointer is back at 0.
 */
static bool
fill_column(test_context_t *context, sprint_rig_t *rig, uint32_t device,
    const uint32_t words[NODES])
{
	for (uint32_t r = 0; r < SPRINT_ROWS; r++) {
		uint32_t bits[NODES];

		for (uint32_t n = 0; n < NODES; n++)
			bits[n] = words[n] >> r & 1;
		if (!store_nodes(context, rig, COLUMN_ROWS + r, bits))
			return (false);
		if (!word(context, rig, SPRINT_RIG_SOP, SPRINT_RIG_SOP_FIELDS(
		    .mb_device = device, .mb_pc = SPRINT_RIG_PC_ADD),
		    COLUMN_ROWS + r, 0))
			return (false);
	}
	return (true);
}

/* An SOP whose FB read of the bypass offers each node's offset (6.5). */
static bool
form_from_bypass(test_context_t *context, sprint_rig_t *rig)
{
	return (word(context, rig, SPRINT_RIG_SOP, SPRINT_RIG_SOP_FIELDS(
	    .fb_read = 1, .fb_device = SPRINT_RIG_BYPASS), 0, 0));
}

static sprint_node_t
node_of(sprint_rig_t *rig, uint32_t n)
{
	sprint_node_t node;

	(void)sprint_rig_node(rig, n, &node);
	return (node);
}

/* Whether a stored half carries the ECC check bits of its data. */
static bool
checked(sprint_rig_t *rig, uint32_t n, uint32_t row)
{
	uint32_t word = sprint_rig_memory(rig, n, row);

	return (sprint_rig_check(rig, 2 * n, row) ==
	    (ecc_check_bits((uint16_t)word) & ECC_CHECK_MASK) &&
	    sprint_rig_check(rig, 2 * n + 1, row) ==
	    (ecc_check_bits((uint16_t)(word >> 16)) & ECC_CHECK_MASK));
}

static bool
stopped(sprint_rig_t *rig)
{
	return (strcmp(sprint_rig_stop(rig), "none") != 0);
}

/* --- Cases -------------------------------------------------------------- */

/*
 * The addresses of TMC's pin test [indirect-address-tests.sbin4, the
 * pin test], each of a single address pin but 768, which sets two.
 * Under the 64K setting, with VP-BASE 0, an address below 65,536 is its
 * own row of a 64K-bit memory (6.5; design-array.md 5.5): the row takes
 * column bits 7:0 and RAS/CAS row bits 17:10, address bits 15:8, while
 * column bits 9:8, on lines the memory ignores, alias.
 */
static const uint32_t pin_addresses[NODES] = {
	0, 2, 4, 8, 256, 512, 768, 1024,
};

/*
 * TMC's pin test as its macro runs it [indirect-address-tests.sbin4;
 * indirect-address.lisp, the macro that reads the bypass through an
 * address formed from the bypass]: one address at a time, in every
 * node, the bypass holding the address. An SOP's FB read of the bypass
 * forms it, an empty word follows, and an odd ISOP's MB read of the
 * bypass writes it to memory at itself, both controls post-add, which
 * on the bypass move nothing (sprint-pointerless-pc). Each row starts
 * with another word, so the write shows at address 0 too; the SPRINT
 * drives the check lanes the array derives (sprint-check-bits) and
 * VP-ERROR stays clear.
 */
static void
test_pin(test_context_t *context)
{
	const uint16_t form = SPRINT_RIG_SOP_FIELDS(.fb_read = 1,
	    .fb_device = SPRINT_RIG_BYPASS, .fb_pc = SPRINT_RIG_PC_ADD);
	const uint16_t isop = SPRINT_RIG_ISOP_FIELDS(.odd = 1, .mb_read = 1,
	    .mb_device = SPRINT_RIG_BYPASS, .mb_pc = SPRINT_RIG_PC_ADD);
	sprint_rig_t rig;

	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
		return;
	if (!set_vp(context, &rig, 0, 0x10000, 0xfff0) ||
	    !configure(context, &rig, CONFIG_ODD)) {
		sprint_rig_close(&rig);
		return;
	}
	for (uint32_t i = 0; i < NODES; i++) {
		uint32_t address = pin_addresses[i];

		for (uint32_t n = 0; n < NODES; n++)
			(void)sprint_rig_store(&rig, n, address,
			    UINT32_C(0xdead0000) | n, 0, 0);
		if (!load_bypass(context, &rig, address) ||
		    !word(context, &rig, SPRINT_RIG_SOP, form, 0, 0) ||
		    !nop(context, &rig) ||
		    !word(context, &rig, SPRINT_RIG_ISOP, isop, 0, WE_BOTH))
			break;
		for (uint32_t n = 0; n < NODES; n++)
			TEST_CHECK(context, sprint_rig_memory(&rig, n,
			    address) == address && checked(&rig, n, address) &&
			    (node_of(&rig, n).status & STATUS_VP) == 0,
			    "address %u, node %u: 0x%08x; check bits %s; "
			    "status 0x%05x", address, n,
			    sprint_rig_memory(&rig, n, address),
			    checked(&rig, n, address) ? "right" : "wrong",
			    node_of(&rig, n).status);
	}
	TEST_CHECK(context, !stopped(&rig) && sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_CHECK_BITS) && sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_POINTERLESS_PC), "stop %s",
	    sprint_rig_stop(&rig));
	sprint_rig_close(&rig);
}

/*
 * After TMC's pin test: each node forms its own of the pin test's
 * addresses, so one ISOP reaches eight rows, and writes its column of
 * transposer B there; no other row of a node changes, and every node,
 * odd, is selected.
 */
static void
test_rows_per_node(test_context_t *context)
{
	const uint32_t *addresses = pin_addresses;
	uint32_t data[NODES];
	sprint_rig_t rig;

	for (uint32_t n = 0; n < NODES; n++)
		data[n] = UINT32_C(0x13570000) | (n + 1) * 0x111;
	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
		return;
	if (!set_vp(context, &rig, 0, 0x10000, 0xfff0) ||
	    !configure(context, &rig, CONFIG_ODD) ||
	    !set_bypass(context, &rig, addresses) ||
	    !fill_column(context, &rig, SPRINT_RIG_TB, data) ||
	    !form_from_bypass(context, &rig) || !nop(context, &rig) ||
	    !word(context, &rig, SPRINT_RIG_ISOP, SPRINT_RIG_ISOP_FIELDS(
	    .odd = 1, .mb_read = 1, .mb_device = SPRINT_RIG_TB), 0,
	    WE_BOTH)) {
		sprint_rig_close(&rig);
		return;
	}
	for (uint32_t n = 0; n < NODES; n++) {
		uint32_t strays = 0;

		for (uint32_t m = 0; m < NODES; m++) {
			if (m != n && sprint_rig_memory(&rig, n,
			    addresses[m]) != 0)
				strays++;
		}
		TEST_CHECK(context, sprint_rig_memory(&rig, n, addresses[n]) ==
		    data[n] && checked(&rig, n, addresses[n]) && strays == 0,
		    "node %u, address %u: 0x%08x, expected 0x%08x; check bits "
		    "%s; %u other rows written", n, addresses[n],
		    sprint_rig_memory(&rig, n, addresses[n]), data[n],
		    checked(&rig, n, addresses[n]) ? "right" : "wrong",
		    strays);
	}
	TEST_CHECK(context, !stopped(&rig) && sprint_rig_recorded(&rig,
	    CM2_INFERENCE_MEMORY_ADDRESS_ALIAS) && sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_CHECK_BITS) && !sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_EVEN_ODD), "stop %s; alias %d, check bits "
	    "%d, even-odd %d", sprint_rig_stop(&rig),
	    (int)sprint_rig_recorded(&rig, CM2_INFERENCE_MEMORY_ADDRESS_ALIAS),
	    (int)sprint_rig_recorded(&rig, CM2_INFERENCE_SPRINT_CHECK_BITS),
	    (int)sprint_rig_recorded(&rig, CM2_INFERENCE_SPRINT_EVEN_ODD));
	sprint_rig_close(&rig);
}

/*
 * The pipeline (6.5) [indirect-address-tests.sbin4, the pin test; VAS87
 * p. 13]: an address formed at c lands at the end of c + 1, so an ISOP
 * at c + 1 reaches memory at the address landed before, and one at
 * c + 2 at the new one. The ISOP's own offset read, of the sink, forms
 * VP-BASE plus transposer A's pointer, 0x100, which a register-7 read
 * two words later sees as RAS/CAS: under the 64K setting, column 0x100
 * and row bits 18:10 from address bits 16:8, 0x500.
 */
static void
test_pipeline(test_context_t *context)
{
	const uint32_t base = 0x100, old_offset = 0x200, base_ras_cas = 0x500;
	uint32_t offsets[NODES];
	sprint_rig_t rig;
	const uint16_t isop = SPRINT_RIG_ISOP_FIELDS(.odd = 1, .mb_read = 1,
	    .mb_device = SPRINT_RIG_BYPASS);

	for (uint32_t n = 0; n < NODES; n++)
		offsets[n] = 0x40 + 0x10 * n;
	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
		return;
	if (!set_vp(context, &rig, base, 0x10000, 0xfff0) ||
	    !configure(context, &rig, CONFIG_ODD) ||
	    !load_bypass(context, &rig, old_offset) ||
	    !form_from_bypass(context, &rig) || !nop(context, &rig) ||
	    !nop(context, &rig) || !set_bypass(context, &rig, offsets) ||
	    !form_from_bypass(context, &rig) ||
	    !word(context, &rig, SPRINT_RIG_ISOP, isop, 0, WE_BOTH)) {
		sprint_rig_close(&rig);
		return;
	}
	for (uint32_t n = 0; n < NODES; n++)
		TEST_CHECK(context, sprint_rig_memory(&rig, n, base +
		    old_offset) == offsets[n] && sprint_rig_memory(&rig, n,
		    base + offsets[n]) == 0, "node %u: the ISOP at c + 1 wrote "
		    "0x%08x at the old address and 0x%08x at the new", n,
		    sprint_rig_memory(&rig, n, base + old_offset),
		    sprint_rig_memory(&rig, n, base + offsets[n]));
	(void)word(context, &rig, SPRINT_RIG_ISOP, isop, 0, WE_BOTH);
	for (uint32_t n = 0; n < NODES; n++)
		TEST_CHECK(context, sprint_rig_memory(&rig, n, base +
		    offsets[n]) == offsets[n], "node %u: the ISOP at c + 2 "
		    "wrote 0x%08x at the new address", n,
		    sprint_rig_memory(&rig, n, base + offsets[n]));
	(void)nop(context, &rig);
	(void)word(context, &rig, SPRINT_RIG_RUG, sprint_rig_rug(true, 7,
	    false), 0, 0);
	for (uint32_t n = 0; n < NODES; n++)
		TEST_CHECK(context, node_of(&rig, n).bypass == base_ras_cas,
		    "node %u: the ISOP's offset formed 0x%05x, expected "
		    "0x%05x", n, node_of(&rig, n).bypass, base_ras_cas);
	sprint_rig_close(&rig);
}

/*
 * An indirect read [indirect-address.lisp, the macro that reads
 * indirectly into the bypass]: an ISOP's MB write of the bypass latches
 * each node's word at its own address, with the load check of that row:
 * node 1's word has a check bit off, so its status takes a single-bit
 * error in the low half and its bypass the corrected word. Its pointer
 * control names the bypass, which has no pointer
 * (sprint-pointerless-pc).
 *
 * The same ISOP's offset read of the bypass forms the next address from
 * the bypass before the word (6.2, the two phases): from second offsets
 * loaded after the formation, not from the words it latches. The formed
 * address is in flight after the ISOP and has landed after the next
 * word, an SOP that writes the bypass to memory at MADDR's row; an ISOP
 * the word after reaches memory there, writing the latched words at the
 * second offsets and nothing at the words' own.
 */
static void
test_indirect_read(test_context_t *context)
{
	const uint32_t base = 0x1000, out_row = 0x7000;
	uint32_t offsets[NODES], second[NODES], words[NODES];
	uint32_t formed[NODES];
	sprint_rig_t rig;

	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
		return;
	for (uint32_t n = 0; n < NODES; n++) {
		offsets[n] = 0x10 * n + 3;
		second[n] = 0x700 + 0x40 * n;
		words[n] = UINT32_C(0xa5000000) | n << 8 | 0x5a;
		(void)sprint_rig_store(&rig, n, base + offsets[n], words[n],
		    n == 1 ? 0x01 : 0, 0);
	}
	if (!set_vp(context, &rig, base, 0x8000, 0xfff0) ||
	    !configure(context, &rig, CONFIG_ODD) ||
	    !set_bypass(context, &rig, offsets) ||
	    !form_from_bypass(context, &rig) ||
	    !set_bypass(context, &rig, second) ||
	    !word(context, &rig, SPRINT_RIG_ISOP, SPRINT_RIG_ISOP_FIELDS(
	    .odd = 1, .mb_device = SPRINT_RIG_BYPASS,
	    .mb_pc = SPRINT_RIG_PC_CLEAR, .offset_device = SPRINT_RIG_BYPASS),
	    0, 0)) {
		sprint_rig_close(&rig);
		return;
	}
	for (uint32_t n = 0; n < NODES; n++) {
		sprint_node_t node = node_of(&rig, n);

		formed[n] = node.ia_addr;
		TEST_CHECK(context, node.bypass == words[n] &&
		    (node.status & STATUS_SBE_LOW) == (n == 1 ?
		    STATUS_SBE_LOW : 0) && node.ia_addr != node.ras_cas,
		    "node %u: bypass 0x%08x, expected 0x%08x; status 0x%05x; "
		    "formed 0x%05x over the landed 0x%05x", n, node.bypass,
		    words[n], node.status, node.ia_addr, node.ras_cas);
	}
	TEST_CHECK(context, sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_POINTERLESS_PC), "the bypass's pointer "
	    "control recorded nothing");
	(void)word(context, &rig, SPRINT_RIG_SOP, SPRINT_RIG_SOP_FIELDS(
	    .mb_read = 1, .mb_device = SPRINT_RIG_BYPASS), out_row, WE_BOTH);
	for (uint32_t n = 0; n < NODES; n++)
		TEST_CHECK(context, sprint_rig_memory(&rig, n, out_row) ==
		    words[n] && node_of(&rig, n).ras_cas == formed[n], "node "
		    "%u: the SOP wrote 0x%08x; RAS/CAS 0x%05x, formed 0x%05x",
		    n, sprint_rig_memory(&rig, n, out_row),
		    node_of(&rig, n).ras_cas, formed[n]);
	(void)word(context, &rig, SPRINT_RIG_ISOP, SPRINT_RIG_ISOP_FIELDS(
	    .odd = 1, .mb_read = 1, .mb_device = SPRINT_RIG_BYPASS,
	    .offset_device = SPRINT_RIG_BYPASS), 0, WE_BOTH);
	for (uint32_t n = 0; n < NODES; n++) {
		uint32_t at_second = sprint_rig_memory(&rig, n,
		    base + second[n]);
		uint32_t at_word = sprint_rig_memory(&rig, n,
		    base + (words[n] & 0xfffff));

		TEST_CHECK(context, at_second == words[n] && at_word == 0,
		    "node %u: 0x%08x at the second offset, 0x%08x at the "
		    "word's own", n, at_second, at_word);
	}
	sprint_rig_close(&rig);
}

/*
 * TMC's ISOP error test [indirect-address-tests.sbin4, the ISOP error
 * test; indirect-address.lisp, the macro that reads a device through
 * RAS/CAS; VAS87 pp. 10, 11, 13]: even nodes offer 0xaaaaa and odd ones
 * 0x55555, the test's two data words, against a VP-SIZE of 0x80000. In
 * the even nodes the address is VP-SCRATCH, flagged bad, so the ISOP
 * reaches memory there and sets VP-ERROR whatever the enables; the odd
 * nodes reach their offset's row and set nothing. The error output,
 * sampled three cycles after the ISOP, is asserted only with ERROR-EN
 * and ERR-ON-VP; the late global, taken a cycle later than a STORE's,
 * only with GLOBAL-EN. A VP-SIZE above both offsets sets nothing.
 */
static void
test_error_pin(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint32_t	 enables;
		uint32_t	 size;
		bool		 error, global;
	} cases[] = {
		{ "ERROR-EN and ERR-ON-VP", CONFIG_ERROR_EN | CONFIG_ERR_VP,
		    0x80000, true, false },
		{ "ERR-ON-VP without ERROR-EN", CONFIG_ERR_VP, 0x80000, false,
		    false },
		{ "ERROR-EN without ERR-ON-VP", CONFIG_ERROR_EN, 0x80000,
		    false, false },
		{ "GLOBAL-EN", CONFIG_GLOBAL_EN, 0x80000, false, true },
		{ "no enables", 0, 0x80000, false, false },
		{ "every enable, both offsets in range", CONFIG_ERROR_EN |
		    CONFIG_ERR_VP | CONFIG_GLOBAL_EN, 0xc0000, false, false },
	};
	const uint32_t scratch = 0x0abc, bad = 0xaaaaa, good = 0x55555;
	const uint32_t good_row = good & 0xffff;

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		bool all_good = cases[i].size > bad;
		uint32_t offsets[NODES];
		uint16_t early, global, error;
		sprint_rig_t rig;

		for (uint32_t n = 0; n < NODES; n++)
			offsets[n] = n % 2 == 0 ? bad : good;
		if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
			return;
		if (!set_vp(context, &rig, 0, cases[i].size, scratch) ||
		    !configure(context, &rig, CONFIG_ODD | cases[i].enables) ||
		    !set_bypass(context, &rig, offsets) ||
		    !form_from_bypass(context, &rig) || !nop(context, &rig) ||
		    !word(context, &rig, SPRINT_RIG_ISOP,
		    SPRINT_RIG_ISOP_FIELDS(.odd = 1, .mb_read = 1,
		    .mb_device = SPRINT_RIG_BYPASS), 0, WE_BOTH) ||
		    !nop(context, &rig)) {
			sprint_rig_close(&rig);
			return;
		}
		early = sprint_rig_sample(&rig, CM2_ARRAY_OUTPUT_GLOBAL, 0);
		(void)nop(context, &rig);
		global = sprint_rig_sample(&rig, CM2_ARRAY_OUTPUT_GLOBAL, 0);
		error = sprint_rig_sample(&rig, CM2_ARRAY_OUTPUT_ERROR, 0);
		TEST_CHECK(context, early == 0 && (global != 0) ==
		    cases[i].global && (error != 0) == cases[i].error &&
		    !stopped(&rig), "%s: global 0x%x then 0x%x, error 0x%x, "
		    "stop %s", cases[i].what, early, global, error,
		    sprint_rig_stop(&rig));
		for (uint32_t n = 0; n < NODES; n++) {
			bool flagged = n % 2 == 0 && !all_good;
			uint32_t row = flagged ? scratch : offsets[n] & 0xffff;
			sprint_node_t node = node_of(&rig, n);

			TEST_CHECK(context, (node.status & STATUS_VP) ==
			    (flagged ? STATUS_VP : 0) &&
			    sprint_rig_memory(&rig, n, row) == offsets[n],
			    "%s, node %u: status 0x%05x; row 0x%04x holds "
			    "0x%08x, expected 0x%08x", cases[i].what, n,
			    node.status, row, sprint_rig_memory(&rig, n, row),
			    offsets[n]);
		}
		TEST_CHECK(context, sprint_rig_memory(&rig, 1, scratch) == 0 &&
		    (all_good || sprint_rig_memory(&rig, 0, good_row) == 0),
		    "%s: a node reached the other kind's row", cases[i].what);
		sprint_rig_close(&rig);
	}
}

/*
 * Selection, both ways [VAS87 p. 13]: even nodes clear configuration
 * bit 11 and odd nodes set it, and an even ISOP selects the even nodes.
 * - An MB read of transposer B: a selected node writes its column at
 *   its address, a deselected one its bypass. The offset read of
 *   transposer C with post-add moves C's pointer in every node.
 * - An MB write of transposer A with post-add, from words whose low
 *   check bit is off: a selected node latches the corrected word into
 *   row 0, moves A's pointer and takes the single-bit error; a
 *   deselected one changes none of these, its row 0 keeping the word an
 *   odd ISOP wrote there first.
 * - Addresses beyond VP-SIZE: VP-ERROR in the selected nodes only.
 * Each records sprint-even-odd.
 */
static void
test_selection(test_context_t *context)
{
	uint32_t config[NODES], offsets[NODES], data[NODES], seeds[NODES];
	sprint_rig_t rig;
	const uint16_t even_read = SPRINT_RIG_ISOP_FIELDS(.mb_read = 1,
	    .mb_device = SPRINT_RIG_TB, .offset_device = SPRINT_RIG_TC,
	    .offset_pc = SPRINT_RIG_PC_ADD);
	const uint16_t even_write = SPRINT_RIG_ISOP_FIELDS(
	    .mb_device = SPRINT_RIG_TA, .mb_pc = SPRINT_RIG_PC_ADD);
	const uint16_t odd_seed = SPRINT_RIG_ISOP_FIELDS(.odd = 1,
	    .mb_device = SPRINT_RIG_TA);

	for (uint32_t n = 0; n < NODES; n++) {
		config[n] = n % 2 == 0 ? 0 : CONFIG_ODD;
		offsets[n] = 0x100 + n;
		data[n] = UINT32_C(0x0bad0000) | n;
		seeds[n] = UINT32_C(0x5eed0000) | (n + 1) * 0x101;
	}
	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
		return;
	if (!configure_nodes(context, &rig, config) ||
	    !set_vp(context, &rig, 0, 0x10000, 0xfff0) ||
	    !set_bypass(context, &rig, offsets) ||
	    !fill_column(context, &rig, SPRINT_RIG_TB, data) ||
	    !form_from_bypass(context, &rig) || !nop(context, &rig) ||
	    !TEST_REQUIRE(context, !sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_EVEN_ODD), "even-odd before any ISOP") ||
	    !word(context, &rig, SPRINT_RIG_ISOP, even_read, 0, WE_BOTH)) {
		sprint_rig_close(&rig);
		return;
	}
	for (uint32_t n = 0; n < NODES; n++) {
		bool selected = n % 2 == 0;
		uint32_t expected = selected ? data[n] : offsets[n];

		TEST_CHECK(context, sprint_rig_memory(&rig, n, offsets[n]) ==
		    expected && node_of(&rig, n).ptr[2] == 1, "the MB read, "
		    "node %u: 0x%08x, expected 0x%08x; C's pointer %u", n,
		    sprint_rig_memory(&rig, n, offsets[n]), expected,
		    node_of(&rig, n).ptr[2]);
	}
	TEST_CHECK(context, sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_EVEN_ODD), "an ISOP that deselects recorded "
	    "nothing");

	for (uint32_t n = 0; n < NODES; n++)
		(void)sprint_rig_store(&rig, n, offsets[n], seeds[n], 0, 0);
	if (!form_from_bypass(context, &rig) || !nop(context, &rig) ||
	    !word(context, &rig, SPRINT_RIG_ISOP, odd_seed, 0, 0)) {
		sprint_rig_close(&rig);
		return;
	}
	for (uint32_t n = 0; n < NODES; n++)
		(void)sprint_rig_store(&rig, n, offsets[n], data[n], 0x01, 0);
	if (!form_from_bypass(context, &rig) || !nop(context, &rig) ||
	    !word(context, &rig, SPRINT_RIG_ISOP, even_write, 0, 0)) {
		sprint_rig_close(&rig);
		return;
	}
	for (uint32_t n = 0; n < NODES; n++) {
		bool selected = n % 2 == 0;
		sprint_node_t node = node_of(&rig, n);

		TEST_CHECK(context, node.rows[0] == (selected ? data[n] :
		    seeds[n]) &&
		    node.ptr[0] == (selected ? 1 : 0) &&
		    (node.status & STATUS_SBE_LOW) == (selected ?
		    STATUS_SBE_LOW : 0), "the MB write, node %u: row 0 "
		    "0x%08x, A's pointer %u, status 0x%05x", n, node.rows[0],
		    node.ptr[0], node.status);
	}

	if (!write_register(context, &rig, 1, 0x80) ||
	    !form_from_bypass(context, &rig) || !nop(context, &rig) ||
	    !word(context, &rig, SPRINT_RIG_ISOP, SPRINT_RIG_ISOP_FIELDS(
	    .odd = 0), 0, 0)) {
		sprint_rig_close(&rig);
		return;
	}
	for (uint32_t n = 0; n < NODES; n++)
		TEST_CHECK(context, (node_of(&rig, n).status & STATUS_VP) ==
		    (n % 2 == 0 ? STATUS_VP : 0), "a bad address, node %u: "
		    "status 0x%05x", n, node_of(&rig, n).status);
	TEST_CHECK(context, !stopped(&rig), "stop %s", sprint_rig_stop(&rig));
	sprint_rig_close(&rig);
}

/*
 * Ready a rig for an ISOP that reads nothing at power-up: the bypass,
 * the status, the base, bound and scratch, and RAS/CAS written in every
 * node, so the only classes left unwritten are those a case names;
 * register 4 and the status pointer per node; and the address 0x40
 * landed by the ISOP's word.
 */
static bool
ready_isop(test_context_t *context, sprint_rig_t *rig,
    const uint32_t config[NODES], const uint32_t status_ptr[NODES])
{
	if (!load_bypass(context, rig, 0))
		return (false);
	if (!write_register(context, rig, 3, 0))
		return (false);
	if (!configure(context, rig, 0))
		return (false);
	if (!write_register_nodes(context, rig, 6, status_ptr))
		return (false);
	if (!configure_nodes(context, rig, config))
		return (false);
	if (!set_vp(context, rig, 0, 0x10000, 0xfff0))
		return (false);
	if (!load_bypass(context, rig, 0x40))
		return (false);
	if (!form_from_bypass(context, rig))
		return (false);
	return (nop(context, rig));
}

/* One configuration and status pointer in every node, or two by parity. */
static void
fill_by_parity(uint32_t values[NODES], uint32_t even, uint32_t odd)
{
	for (uint32_t n = 0; n < NODES; n++)
		values[n] = n % 2 == 0 ? even : odd;
}

/*
 * The scope of an ISOP's records (6.5; 16.2): its memory-bus transfer
 * acts only where a node is selected, so what the transfer reads, and
 * the records resting on it, come from the selected nodes alone. A
 * deselected SPRINT drives its bypass for an MB read and reads nothing
 * else of the transfer's device.
 * - Every node deselected, an MB read of the status transposer with the
 *   status pointer at 31: every node writes its bypass, and nothing
 *   records sprint-status-slices.
 * - Half the nodes deselected with the pointer at 31 and the selected
 *   half at 3: nothing records sprint-status-slices; with the selected
 *   half at 31 too, it is recorded.
 * - Every node deselected, an MB read of transposer A in the word after
 *   an SOP's MB write of it: no sprint-turnaround; selected, it is
 *   recorded.
 * - Every node deselected, an MB write of transposer B with post-add,
 *   B's pointer never written: no sprint-power-up-zero; selected, the
 *   same word records it.
 */
static void
test_isop_scope(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint32_t	 odd_config, even_config;
		uint32_t	 odd_ptr, even_ptr;
		uint32_t	 odd;		/* the ISOP's EVEN-ODD */
		bool		 recorded;
	} slices[] = {
		{ "every node deselected", CONFIG_ODD, CONFIG_ODD, 31, 31, 0,
		    false },
		{ "the selected half at 3", CONFIG_ODD, 0, 31, 3, 0, false },
		{ "the selected half at 31", CONFIG_ODD, 0, 31, 31, 0, true },
	};
	uint32_t config[NODES], status_ptr[NODES], rows[NODES];
	sprint_rig_t rig;

	for (size_t i = 0; i < CM2_NITEMS(slices); i++) {
		fill_by_parity(config, slices[i].even_config,
		    slices[i].odd_config);
		fill_by_parity(status_ptr, slices[i].even_ptr,
		    slices[i].odd_ptr);
		if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
			return;
		if (!ready_isop(context, &rig, config, status_ptr) ||
		    !word(context, &rig, SPRINT_RIG_ISOP,
		    SPRINT_RIG_ISOP_FIELDS(.odd = slices[i].odd, .mb_read = 1,
		    .mb_device = SPRINT_RIG_STATUS,
		    .offset_device = SPRINT_RIG_BYPASS), 0, WE_BOTH)) {
			sprint_rig_close(&rig);
			return;
		}
		TEST_CHECK(context, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_STATUS_SLICES) == slices[i].recorded,
		    "%s: sprint-status-slices %srecorded", slices[i].what,
		    slices[i].recorded ? "not " : "");
		for (uint32_t n = 0; n < NODES; n++) {
			bool selected = (config[n] & CONFIG_ODD) == 0;

			TEST_CHECK(context, selected ||
			    sprint_rig_memory(&rig, n, 0x40) == 0x40,
			    "%s, node %u: a deselected node wrote 0x%08x",
			    slices[i].what, n, sprint_rig_memory(&rig, n,
			    0x40));
		}
		sprint_rig_close(&rig);
	}

	fill_by_parity(config, CONFIG_ODD, CONFIG_ODD);
	fill_by_parity(status_ptr, 0, 0);
	fill_by_parity(rows, 0x1234, 0x5678);
	for (uint32_t odd = 0; odd < 2; odd++) {
		bool selected = odd == 1;

		if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
			return;
		if (!ready_isop(context, &rig, config, status_ptr) ||
		    !store_nodes(context, &rig, COLUMN_ROWS, rows) ||
		    !word(context, &rig, SPRINT_RIG_SOP, SPRINT_RIG_SOP_FIELDS(
		    .mb_device = SPRINT_RIG_TA), COLUMN_ROWS, 0) ||
		    !TEST_REQUIRE(context, !sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_TURNAROUND), "turnaround before the "
		    "ISOP") || !word(context, &rig, SPRINT_RIG_ISOP,
		    SPRINT_RIG_ISOP_FIELDS(.odd = odd, .mb_read = 1,
		    .mb_device = SPRINT_RIG_TA,
		    .offset_device = SPRINT_RIG_BYPASS), 0, WE_BOTH)) {
			sprint_rig_close(&rig);
			return;
		}
		TEST_CHECK(context, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_TURNAROUND) == selected, "an MB read "
		    "of A after its MB write, %s: sprint-turnaround %d",
		    selected ? "selected" : "deselected",
		    (int)sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_TURNAROUND));
		sprint_rig_close(&rig);

		if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
			return;
		if (!ready_isop(context, &rig, config, status_ptr) ||
		    !TEST_REQUIRE(context, !sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_POWER_UP_ZERO), "power-up-zero "
		    "before the ISOP") || !word(context, &rig,
		    SPRINT_RIG_ISOP, SPRINT_RIG_ISOP_FIELDS(.odd = odd,
		    .mb_device = SPRINT_RIG_TB, .mb_pc = SPRINT_RIG_PC_ADD,
		    .offset_device = SPRINT_RIG_BYPASS), 0, 0)) {
			sprint_rig_close(&rig);
			return;
		}
		TEST_CHECK(context, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_POWER_UP_ZERO) == selected, "an MB "
		    "write of B with post-add, %s: sprint-power-up-zero %d",
		    selected ? "selected" : "deselected",
		    (int)sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_POWER_UP_ZERO));
		sprint_rig_close(&rig);
	}
}

/*
 * The state the queued-execution case starts both machines from: odd
 * nodes selected by an odd ISOP, each node's bypass its own offset and
 * a word in memory at each offset.
 */
static bool
queued_setup(test_context_t *context, sprint_rig_t *rig)
{
	uint32_t config[NODES], offsets[NODES], words[NODES];

	fill_by_parity(config, 0, CONFIG_ODD);
	for (uint32_t n = 0; n < NODES; n++) {
		offsets[n] = 0x300 + 0x21 * n;
		words[n] = UINT32_C(0x3c000000) | (n + 1) * 0x10101;
	}
	if (!configure_nodes(context, rig, config))
		return (false);
	if (!set_vp(context, rig, 0, 0x10000, 0xfff0))
		return (false);
	for (uint32_t n = 0; n < NODES; n++) {
		if (!TEST_REQUIRE(context, sprint_rig_store(rig, n, offsets[n],
		    words[n], 0, 0), "node %u's word was refused", n))
			return (false);
	}
	return (set_bypass(context, rig, offsets));
}

/*
 * Queued execution (design-array.md 6.1, 7.1): an ISOP program issued
 * word by word, observing after each, and issued whole with one
 * observation at the end leaves the same machine, memory, SPRINT's
 * state and the inference record included. Behind the issue, each
 * ISOP's step settles the part and its rows hook reads the RAS/CAS the
 * words before it landed, as it does when each word runs at once. The
 * program forms addresses, reads into the bypass and transposer A at
 * them in the selected nodes, forms again from what it read, and writes
 * back at the new addresses.
 */
static void
test_queued(test_context_t *context)
{
	const uint16_t form = SPRINT_RIG_SOP_FIELDS(.fb_read = 1,
	    .fb_device = SPRINT_RIG_BYPASS);
	const struct {
		uint32_t	op;
		uint16_t	instr;
		uint32_t	maddr;
		uint8_t		we_cntl;
	} program[] = {
		{ SPRINT_RIG_SOP, form, 0, 0 },
		{ SPRINT_RIG_NOP, 0, 0, 0 },
		{ SPRINT_RIG_ISOP, SPRINT_RIG_ISOP_FIELDS(.odd = 1,
		    .mb_device = SPRINT_RIG_TA, .mb_pc = SPRINT_RIG_PC_ADD,
		    .offset_device = SPRINT_RIG_BYPASS), 0, 0 },
		{ SPRINT_RIG_ISOP, SPRINT_RIG_ISOP_FIELDS(.odd = 1,
		    .mb_device = SPRINT_RIG_BYPASS,
		    .offset_device = SPRINT_RIG_BYPASS), 0, 0 },
		{ SPRINT_RIG_SOP, form, 0, 0 },
		{ SPRINT_RIG_NOP, 0, 0, 0 },
		{ SPRINT_RIG_ISOP, SPRINT_RIG_ISOP_FIELDS(.odd = 1,
		    .mb_read = 1, .mb_device = SPRINT_RIG_TA,
		    .offset_device = SPRINT_RIG_TA,
		    .offset_pc = SPRINT_RIG_PC_ADD), 0, WE_BOTH },
		{ SPRINT_RIG_ISOP, SPRINT_RIG_ISOP_FIELDS(.mb_read = 1,
		    .mb_device = SPRINT_RIG_BYPASS,
		    .offset_device = SPRINT_RIG_BYPASS), 0, WE_BOTH },
		{ SPRINT_RIG_RUG, sprint_rig_rug(true, 7, false), 0, 0 },
	};
	sprint_rig_t stepped, queued;
	array_gen_rows_t rows;
	cm2_array_issued_t issued;
	cm2_array_view_t view;
	cm2_error_t error;
	char difference[256];

	if (!open_rig(context, &stepped, CM2_SPRINT_VERSION_2))
		return;
	if (!open_rig(context, &queued, CM2_SPRINT_VERSION_2)) {
		sprint_rig_close(&stepped);
		return;
	}
	if (!queued_setup(context, &stepped) ||
	    !queued_setup(context, &queued)) {
		sprint_rig_close(&stepped);
		sprint_rig_close(&queued);
		return;
	}
	for (size_t i = 0; i < CM2_NITEMS(program); i++) {
		cm2_bundle_t bundle = sprint_rig_bundle(&stepped,
		    program[i].op, program[i].instr, program[i].maddr,
		    program[i].we_cntl);

		TEST_CHECK_STATUS(context, sprint_rig_run(&stepped, &bundle,
		    &error), CM2_OK, &error);
		TEST_CHECK_STATUS(context, cm2_array_issue(
		    queued.machine.array, &bundle, &issued, &error), CM2_OK,
		    &error);
	}
	TEST_CHECK_STATUS(context, cm2_array_observe(queued.machine.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error);
	bzero(&rows, sizeof(rows));
	TEST_CHECK(context, !stopped(&stepped) && !array_gen_differ(
	    &queued.machine, &stepped.machine, true, &rows, difference,
	    sizeof(difference)), "stop %s; queued and stepped differ: %s",
	    sprint_rig_stop(&stepped), difference);
	sprint_rig_close(&stepped);
	sprint_rig_close(&queued);
}

/*
 * The two readings of 6.5 an ISOP's fields decide, each branch of each
 * pinned against a word that rests on neither, on rigs readied by
 * ready_isop() with every node odd:
 * - sprint-isop-status [VAS87 p. 13]: recorded for a selected MB write
 *   of the status transposer and for a selected MB read of it with a
 *   pointer control; not for a selected MB read without one, nor for an
 *   MB write when no node is selected;
 * - sprint-fb-no-path for an offset read [VAS87 p. 14]: an offset read
 *   of the status transposer or the condition register records it and
 *   forms no address, so with the bypass changed to 0x80 after the
 *   formation, RAS/CAS still holds 0x40's value a word later; an offset
 *   read of the bypass records nothing and lands 0x80's.
 */
static void
test_isop_readings(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint32_t	 odd, mb_read, mb_pc;
		bool		 recorded;
	} status_cases[] = {
		{ "a selected MB write", 1, 0, 0, true },
		{ "a selected MB read with post-add", 1, 1, SPRINT_RIG_PC_ADD,
		    true },
		{ "a selected MB read without a control", 1, 1, 0, false },
		{ "an MB write with no node selected", 0, 0, 0, false },
	};
	static const struct {
		const char	*what;
		uint32_t	 device;
		bool		 no_path;
	} offset_cases[] = {
		{ "the status transposer", SPRINT_RIG_STATUS, true },
		{ "the condition register", SPRINT_RIG_CONDITION, true },
		{ "the bypass", SPRINT_RIG_BYPASS, false },
	};
	uint32_t config[NODES], status_ptr[NODES];
	sprint_rig_t rig;

	fill_by_parity(config, CONFIG_ODD, CONFIG_ODD);
	fill_by_parity(status_ptr, 0, 0);
	for (size_t i = 0; i < CM2_NITEMS(status_cases); i++) {
		if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
			return;
		if (!ready_isop(context, &rig, config, status_ptr) ||
		    !word(context, &rig, SPRINT_RIG_ISOP,
		    SPRINT_RIG_ISOP_FIELDS(.odd = status_cases[i].odd,
		    .mb_read = status_cases[i].mb_read,
		    .mb_device = SPRINT_RIG_STATUS,
		    .mb_pc = status_cases[i].mb_pc,
		    .offset_device = SPRINT_RIG_BYPASS), 0, 0)) {
			sprint_rig_close(&rig);
			return;
		}
		TEST_CHECK(context, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_ISOP_STATUS) ==
		    status_cases[i].recorded, "%s: sprint-isop-status %d",
		    status_cases[i].what, (int)sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_ISOP_STATUS));
		sprint_rig_close(&rig);
	}

	for (size_t i = 0; i < CM2_NITEMS(offset_cases); i++) {
		uint32_t landed[NODES];

		if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
			return;
		if (!ready_isop(context, &rig, config, status_ptr) ||
		    !load_bypass(context, &rig, 0x80) ||
		    !TEST_REQUIRE(context, !sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_FB_NO_PATH), "fb-no-path before the "
		    "ISOP")) {
			sprint_rig_close(&rig);
			return;
		}
		for (uint32_t n = 0; n < NODES; n++)
			landed[n] = node_of(&rig, n).ras_cas;
		if (!word(context, &rig, SPRINT_RIG_ISOP,
		    SPRINT_RIG_ISOP_FIELDS(.odd = 1,
		    .offset_device = offset_cases[i].device), 0, 0) ||
		    !nop(context, &rig)) {
			sprint_rig_close(&rig);
			return;
		}
		TEST_CHECK(context, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_FB_NO_PATH) == offset_cases[i].no_path,
		    "an offset read of %s: sprint-fb-no-path %d",
		    offset_cases[i].what, (int)sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_FB_NO_PATH));
		for (uint32_t n = 0; n < NODES; n++) {
			uint32_t ras_cas = node_of(&rig, n).ras_cas;

			TEST_CHECK(context, (ras_cas == landed[n]) ==
			    offset_cases[i].no_path, "an offset read of %s, "
			    "node %u: RAS/CAS 0x%05x after, 0x%05x before",
			    offset_cases[i].what, n, ras_cas, landed[n]);
		}
		sprint_rig_close(&rig);
	}
}

/* Whether block 0 holds a class of SPRINT state as written. */
static bool
class_written(sprint_rig_t *rig, uint32_t class)
{
	sprint_block_t block;

	return (sprint_rig_block(rig, 0, &block) &&
	    sprint_class_written(&block, 0, class));
}

/*
 * The selected-only writes and their written bits (invariant I12; 6.5):
 * an ISOP's MB write acts only in the nodes it selects, and loads its
 * class whole in a block only where it selects every node of the block.
 * With configuration bit 11 set in the odd nodes of the one block, each
 * write is seeded first by an odd ISOP, which leaves an old value in the
 * odd nodes alone, from words in memory that differ by node and from
 * the even ISOP's:
 * - an even MB write of the condition register leaves the even nodes
 *   the new words and the odd nodes the old, and the class unwritten,
 *   so an SOP's read of it records sprint-power-up-zero;
 * - even MB writes of transposer B, with post-add and then post-clear,
 *   leave the even nodes the new words in rows 0 and 1 and the pointer
 *   back at 0, the odd nodes the old row 0 and the pointer at 1 their
 *   own move left, and B's row 0 and pointer unwritten.
 * With every node selected the odd ISOPs select none, the even ones
 * write every node, the classes are written and the read records
 * nothing. Every class the words read besides is written first.
 */
static void
test_selected_written(test_context_t *context)
{
	const uint16_t odd_condition = SPRINT_RIG_ISOP_FIELDS(.odd = 1,
	    .mb_device = SPRINT_RIG_CONDITION,
	    .offset_device = SPRINT_RIG_BYPASS);
	const uint16_t even_condition = SPRINT_RIG_ISOP_FIELDS(
	    .mb_device = SPRINT_RIG_CONDITION,
	    .offset_device = SPRINT_RIG_BYPASS);
	const uint16_t odd_tb_add = SPRINT_RIG_ISOP_FIELDS(.odd = 1,
	    .mb_device = SPRINT_RIG_TB, .mb_pc = SPRINT_RIG_PC_ADD,
	    .offset_device = SPRINT_RIG_BYPASS);
	const uint16_t even_tb_add = SPRINT_RIG_ISOP_FIELDS(
	    .mb_device = SPRINT_RIG_TB, .mb_pc = SPRINT_RIG_PC_ADD,
	    .offset_device = SPRINT_RIG_BYPASS);
	const uint16_t even_tb_clear = SPRINT_RIG_ISOP_FIELDS(
	    .mb_device = SPRINT_RIG_TB, .mb_pc = SPRINT_RIG_PC_CLEAR,
	    .offset_device = SPRINT_RIG_BYPASS);
	const uint32_t landed = 0x40;
	uint32_t old_words[NODES], new_words[NODES], next_words[NODES];

	for (uint32_t n = 0; n < NODES; n++) {
		old_words[n] = UINT32_C(0x0dd00000) | (n + 1) * 0x101;
		new_words[n] = UINT32_C(0x0e0e0000) | (n + 1) * 0x011;
		next_words[n] = UINT32_C(0x0f0f0000) | (n + 1) * 0x110;
	}
	for (uint32_t mixed = 0; mixed < 2; mixed++) {
		uint32_t config[NODES], status_ptr[NODES];
		bool whole = mixed == 0;
		sprint_rig_t rig;

		fill_by_parity(config, 0, mixed ? CONFIG_ODD : 0);
		fill_by_parity(status_ptr, 0, 0);
		if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
			return;
		if (!ready_isop(context, &rig, config, status_ptr) ||
		    !store_nodes(context, &rig, landed, old_words) ||
		    !word(context, &rig, SPRINT_RIG_ISOP, odd_condition, 0, 0) ||
		    !store_nodes(context, &rig, landed, new_words) ||
		    !word(context, &rig, SPRINT_RIG_ISOP, even_condition, 0,
		    0) || !TEST_REQUIRE(context, !sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_POWER_UP_ZERO), "mixed %u: a word "
		    "before the read rested on a power-up value", mixed)) {
			sprint_rig_close(&rig);
			return;
		}
		for (uint32_t n = 0; n < NODES; n++) {
			bool selected = (config[n] & CONFIG_ODD) == 0;
			uint32_t expected = selected ? new_words[n] :
			    old_words[n];

			TEST_CHECK(context, node_of(&rig, n).condition ==
			    expected, "mixed %u, node %u: condition 0x%08x, "
			    "expected 0x%08x", mixed, n,
			    node_of(&rig, n).condition, expected);
		}
		TEST_CHECK(context, class_written(&rig,
		    SPRINT_CLASS_CONDITION) == whole, "mixed %u: the "
		    "condition register is %swritten", mixed,
		    class_written(&rig, SPRINT_CLASS_CONDITION) ? "" : "not ");
		(void)word(context, &rig, SPRINT_RIG_SOP, SPRINT_RIG_SOP_FIELDS(
		    .mb_read = 1, .mb_device = SPRINT_RIG_CONDITION), 0, 0);
		TEST_CHECK(context, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_SPRINT_POWER_UP_ZERO) == !whole, "mixed %u: "
		    "the read of the condition register %s "
		    "sprint-power-up-zero", mixed, whole ? "recorded" :
		    "did not record");

		if (!store_nodes(context, &rig, landed, old_words) ||
		    !word(context, &rig, SPRINT_RIG_ISOP, odd_tb_add, 0, 0) ||
		    !store_nodes(context, &rig, landed, new_words) ||
		    !word(context, &rig, SPRINT_RIG_ISOP, even_tb_add, 0, 0) ||
		    !store_nodes(context, &rig, landed, next_words) ||
		    !word(context, &rig, SPRINT_RIG_ISOP, even_tb_clear, 0,
		    0)) {
			sprint_rig_close(&rig);
			return;
		}
		for (uint32_t n = 0; n < NODES; n++) {
			bool selected = (config[n] & CONFIG_ODD) == 0;
			sprint_node_t node = node_of(&rig, n);
			uint32_t row0 = selected ? new_words[n] : old_words[n];
			uint32_t row1 = selected ? next_words[n] : 0;
			uint32_t ptr = selected ? 0 : 1;

			TEST_CHECK(context, node.rows[SPRINT_ROWS] == row0 &&
			    node.rows[SPRINT_ROWS + 1] == row1 &&
			    node.ptr[1] == ptr, "mixed %u, node %u: B's rows "
			    "0x%08x 0x%08x, pointer %u; expected 0x%08x "
			    "0x%08x, %u", mixed, n, node.rows[SPRINT_ROWS],
			    node.rows[SPRINT_ROWS + 1], node.ptr[1], row0,
			    row1, ptr);
		}
		TEST_CHECK(context, class_written(&rig, SPRINT_CLASS_ROW +
		    SPRINT_ROWS) == whole && class_written(&rig,
		    SPRINT_CLASS_POINTER + 1) == whole, "mixed %u: B's row 0 "
		    "written %d, B's pointer written %d", mixed,
		    (int)class_written(&rig, SPRINT_CLASS_ROW + SPRINT_ROWS),
		    (int)class_written(&rig, SPRINT_CLASS_POINTER + 1));
		sprint_rig_close(&rig);
	}
}

/*
 * Equal controls on one pointer, the MB transfer's and the offset
 * read's, move it once in every node (sprint-pointer-once), selected or
 * not: in a deselected node the offset read's move alone. Different
 * controls stop at decode.
 */
static void
test_pointer_once(test_context_t *context)
{
	uint32_t config[NODES];
	sprint_rig_t rig;

	for (uint32_t n = 0; n < NODES; n++)
		config[n] = n % 2 == 0 ? 0 : CONFIG_ODD;
	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
		return;
	if (!configure_nodes(context, &rig, config) ||
	    !set_vp(context, &rig, 0, 0x10000, 0xfff0) ||
	    !word(context, &rig, SPRINT_RIG_ISOP, SPRINT_RIG_ISOP_FIELDS(
	    .odd = 1, .mb_read = 1, .mb_device = SPRINT_RIG_TA,
	    .mb_pc = SPRINT_RIG_PC_ADD, .offset_device = SPRINT_RIG_TA,
	    .offset_pc = SPRINT_RIG_PC_ADD), 0, 0)) {
		sprint_rig_close(&rig);
		return;
	}
	for (uint32_t n = 0; n < NODES; n++)
		TEST_CHECK(context, node_of(&rig, n).ptr[0] == 1, "node %u: "
		    "A's pointer %u", n, node_of(&rig, n).ptr[0]);
	TEST_CHECK(context, sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_POINTER_ONCE), "equal controls recorded "
	    "nothing");
	sprint_rig_close(&rig);
}

/*
 * An MB write of the status transposer with post-add (6.5, steps 2, 3
 * and 5), over slices seeded with words that differ by slice and node
 * and the status pointer at 5: the ISOP checks the word, so a check bit
 * off sets the single-bit flag, but writes no slice and leaves the
 * status pointer at 5, the reading sprint-isop-status records.
 */
static void
test_status_transposer(test_context_t *context)
{
	const uint32_t seeded = 3, ptr = 5, seed_row = 0x50;
	uint32_t config[NODES], status_ptr[NODES], slices[3][NODES];
	sprint_rig_t rig;

	fill_by_parity(config, CONFIG_ODD, CONFIG_ODD);
	fill_by_parity(status_ptr, 0, 0);
	for (uint32_t j = 0; j < seeded; j++) {
		for (uint32_t n = 0; n < NODES; n++)
			slices[j][n] = UINT32_C(0x51000000) | j << 16 |
			    (n + 1) * 0x0101;
	}
	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
		return;
	if (!ready_isop(context, &rig, config, status_ptr)) {
		sprint_rig_close(&rig);
		return;
	}
	/* Slices 0 to 2 by SOP MB writes, the pointer by register 6. */
	for (uint32_t j = 0; j < seeded; j++) {
		if (!store_nodes(context, &rig, seed_row, slices[j]) ||
		    !word(context, &rig, SPRINT_RIG_SOP, SPRINT_RIG_SOP_FIELDS(
		    .mb_device = SPRINT_RIG_STATUS, .mb_pc = SPRINT_RIG_PC_ADD),
		    seed_row, 0)) {
			sprint_rig_close(&rig);
			return;
		}
	}
	for (uint32_t n = 0; n < NODES; n++)
		(void)sprint_rig_store(&rig, n, 0x40, 0x12345678, 0x01, 0);
	if (!write_register(context, &rig, 6, ptr) ||
	    !write_register(context, &rig, 3, 0) || !nop(context, &rig) ||
	    !TEST_REQUIRE(context, !sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_ISOP_STATUS), "recorded before the ISOP") ||
	    !word(context, &rig, SPRINT_RIG_ISOP, SPRINT_RIG_ISOP_FIELDS(
	    .odd = 1, .mb_device = SPRINT_RIG_STATUS,
	    .mb_pc = SPRINT_RIG_PC_ADD, .offset_device = SPRINT_RIG_BYPASS),
	    0, 0)) {
		sprint_rig_close(&rig);
		return;
	}
	TEST_CHECK(context, sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_ISOP_STATUS), "the ISOP recorded nothing");
	for (uint32_t n = 0; n < NODES; n++) {
		sprint_node_t node = node_of(&rig, n);
		uint32_t changed = 0;

		for (uint32_t j = 0; j < SPRINT_SLICES; j++) {
			uint32_t expected = j < seeded ? slices[j][n] : 0;

			if (node.slices[j] != expected)
				changed++;
		}
		TEST_CHECK(context, (node.status & STATUS_SBE_LOW) != 0 &&
		    node.status_ptr == ptr && changed == 0, "node %u: "
		    "status 0x%05x, status pointer %u, %u slices changed", n,
		    node.status, node.status_ptr, changed);
	}
	sprint_rig_close(&rig);
}

/*
 * Issue one ISOP beside the chips' opcode cm_op and require the
 * part-unmodeled stop naming action.
 */
static void
stop_case(test_context_t *context, cm2_sprint_t version, uint8_t cm_op,
    uint16_t instr, const char *what, const char *action)
{
	sprint_rig_t rig;
	cm2_bundle_t bundle;
	cm2_error_t error;

	if (!open_rig(context, &rig, version))
		return;
	bundle = sprint_rig_bundle(&rig, SPRINT_RIG_ISOP, instr, 0x40, 0);
	bundle.section[0].fields.cm_op = cm_op;
	(void)sprint_rig_run(&rig, &bundle, &error);
	TEST_CHECK(context, strcmp(sprint_rig_stop(&rig), "part-unmodeled") ==
	    0 && strcmp(sprint_rig_stop_action(&rig), action) == 0,
	    "%s: stop %s, action %s; expected %s", what,
	    sprint_rig_stop(&rig), sprint_rig_stop_action(&rig), action);
	sprint_rig_close(&rig);
}

/*
 * The decode-time stops (6.1), through the array: pointer control 3,
 * transposer D on version 1, different controls on one pointer, and an
 * ISOP beside a chip action that reads memory at the cycle's row, which
 * the memory port cannot serve beside the ISOP's per-node rows
 * (design-array.md 5.5), named by the ISOP's action. A write-enabled
 * NOP, the chips' write of the lanes, runs (test_pin()).
 */
static void
test_stops(test_context_t *context)
{
	stop_case(context, CM2_SPRINT_VERSION_2, ARRAY_OP_NOP,
	    SPRINT_RIG_ISOP_FIELDS(.mb_read = 1, .mb_device = SPRINT_RIG_TA,
	    .mb_pc = 3), "MB-PC 3", "sprint-pointer-control-3");
	stop_case(context, CM2_SPRINT_VERSION_2, ARRAY_OP_NOP,
	    SPRINT_RIG_ISOP_FIELDS(.offset_pc = 3), "offset PC 3",
	    "sprint-pointer-control-3");
	stop_case(context, CM2_SPRINT_VERSION_1, ARRAY_OP_NOP,
	    SPRINT_RIG_ISOP_FIELDS(.offset_device = SPRINT_RIG_TD),
	    "an offset read of D on version 1", "sprint-transposer-d");
	stop_case(context, CM2_SPRINT_VERSION_2, ARRAY_OP_NOP,
	    SPRINT_RIG_ISOP_FIELDS(.mb_read = 1, .mb_device = SPRINT_RIG_TA,
	    .mb_pc = SPRINT_RIG_PC_ADD, .offset_device = SPRINT_RIG_TA,
	    .offset_pc = SPRINT_RIG_PC_CLEAR), "post-add and post-clear on "
	    "A", "sprint-pointers-differ");
	stop_case(context, CM2_SPRINT_VERSION_2, ARRAY_OP_LOADA,
	    SPRINT_RIG_ISOP_FIELDS(.odd = 1), "a LOADA beside an ISOP",
	    "sprint-isop");
	stop_case(context, CM2_SPRINT_VERSION_2, ARRAY_OP_STORE,
	    SPRINT_RIG_ISOP_FIELDS(.odd = 1), "a STORE beside an ISOP",
	    "sprint-isop");
}

/*
 * The records of the rows: an address whose lines the memory ignores
 * records memory-address-alias only in an ISOP that reaches memory
 * (design-array.md 5.5); a load from rows no step has written records
 * power-up-zero, and from a row an SOP wrote across the section does
 * not.
 */
static void
test_row_records(test_context_t *context)
{
	const uint16_t no_transfer = SPRINT_RIG_ISOP_FIELDS(.odd = 1);
	const uint16_t load = SPRINT_RIG_ISOP_FIELDS(.odd = 1,
	    .mb_device = SPRINT_RIG_BYPASS);
	sprint_rig_t rig;

	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
		return;
	if (!set_vp(context, &rig, 0, 0x10000, 0xfff0) ||
	    !configure(context, &rig, CONFIG_ODD) ||
	    !load_bypass(context, &rig, 0x340) ||
	    !form_from_bypass(context, &rig) || !nop(context, &rig) ||
	    !word(context, &rig, SPRINT_RIG_ISOP, no_transfer, 0, 0)) {
		sprint_rig_close(&rig);
		return;
	}
	TEST_CHECK(context, !sprint_rig_recorded(&rig,
	    CM2_INFERENCE_MEMORY_ADDRESS_ALIAS) && !sprint_rig_recorded(&rig,
	    CM2_INFERENCE_POWER_UP_ZERO), "an ISOP without a transfer: alias "
	    "%d, power-up-zero %d", (int)sprint_rig_recorded(&rig,
	    CM2_INFERENCE_MEMORY_ADDRESS_ALIAS), (int)sprint_rig_recorded(&rig,
	    CM2_INFERENCE_POWER_UP_ZERO));
	(void)form_from_bypass(context, &rig);
	(void)nop(context, &rig);
	(void)word(context, &rig, SPRINT_RIG_ISOP, load, 0, 0);
	TEST_CHECK(context, sprint_rig_recorded(&rig,
	    CM2_INFERENCE_MEMORY_ADDRESS_ALIAS) && sprint_rig_recorded(&rig,
	    CM2_INFERENCE_POWER_UP_ZERO), "a load at unwritten aliased rows: "
	    "alias %d, power-up-zero %d", (int)sprint_rig_recorded(&rig,
	    CM2_INFERENCE_MEMORY_ADDRESS_ALIAS), (int)sprint_rig_recorded(&rig,
	    CM2_INFERENCE_POWER_UP_ZERO));
	sprint_rig_close(&rig);

	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
		return;
	if (set_vp(context, &rig, 0, 0x10000, 0xfff0) &&
	    configure(context, &rig, CONFIG_ODD) &&
	    load_bypass(context, &rig, 0x40) &&
	    word(context, &rig, SPRINT_RIG_SOP, SPRINT_RIG_SOP_FIELDS(
	    .mb_read = 1, .mb_device = SPRINT_RIG_BYPASS), 0x40, WE_BOTH) &&
	    form_from_bypass(context, &rig) && nop(context, &rig) &&
	    word(context, &rig, SPRINT_RIG_ISOP, load, 0, 0))
		TEST_CHECK(context, !sprint_rig_recorded(&rig,
		    CM2_INFERENCE_POWER_UP_ZERO) && node_of(&rig, 3).bypass ==
		    0x40, "a load at a written row: power-up-zero %d, bypass "
		    "0x%08x", (int)sprint_rig_recorded(&rig,
		    CM2_INFERENCE_POWER_UP_ZERO), node_of(&rig, 3).bypass);
	sprint_rig_close(&rig);
}

/* Whether section 0 holds memory row `row` as written. */
static bool
row_written(sprint_rig_t *rig, uint32_t row)
{
	cm2_array_item_t item;
	cm2_array_view_t view;
	uint64_t value = 0;

	bzero(&item, sizeof(item));
	item.kind = CM2_ARRAY_ITEM_WRITTEN;
	item.field = CM2_ARRAY_WRITTEN_MEMORY;
	item.section = 0;
	item.row = row;
	if (cm2_array_observe(rig->machine.array, CM2_ARRAY_NOW, &view,
	    NULL) == CM2_OK)
		(void)cm2_array_read(&view, &item, &value, NULL);
	return (value != 0);
}

/*
 * The written bits of memory (design-array.md 5.4): an ISOP's MB read
 * whose rows are one row in every node writes that row in every chip,
 * so the row is written; rows that differ from node to node complete
 * none.
 */
static void
test_written_rows(test_context_t *context)
{
	const uint16_t store = SPRINT_RIG_ISOP_FIELDS(.odd = 1, .mb_read = 1,
	    .mb_device = SPRINT_RIG_BYPASS);
	uint32_t offsets[NODES];
	sprint_rig_t rig;

	for (uint32_t n = 0; n < NODES; n++)
		offsets[n] = 0x200 + n;
	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
		return;
	if (set_vp(context, &rig, 0, 0x10000, 0xfff0) &&
	    configure(context, &rig, CONFIG_ODD) &&
	    load_bypass(context, &rig, 0x40) &&
	    form_from_bypass(context, &rig) && nop(context, &rig) &&
	    word(context, &rig, SPRINT_RIG_ISOP, store, 0, WE_BOTH))
		TEST_CHECK(context, row_written(&rig, 0x40) &&
		    sprint_rig_memory(&rig, 5, 0x40) == 0x40, "one row in "
		    "every node: written %d, node 5 holds 0x%08x",
		    (int)row_written(&rig, 0x40), sprint_rig_memory(&rig, 5,
		    0x40));
	if (set_bypass(context, &rig, offsets) &&
	    form_from_bypass(context, &rig) && nop(context, &rig) &&
	    word(context, &rig, SPRINT_RIG_ISOP, store, 0, WE_BOTH)) {
		for (uint32_t n = 0; n < NODES; n++)
			TEST_CHECK(context, !row_written(&rig, offsets[n]) &&
			    sprint_rig_memory(&rig, n, offsets[n]) ==
			    offsets[n], "a row of its own, node %u: written "
			    "%d, holds 0x%08x", n, (int)row_written(&rig,
			    offsets[n]), sprint_rig_memory(&rig, n,
			    offsets[n]));
	}
	sprint_rig_close(&rig);
}

/*
 * The landed address's readings (6.5), which an ISOP uses and so
 * records, as a register-7 read does: an offset equal to VP-SIZE
 * (sprint-bound-compare, here also VP-ERROR) and offset bits 31:20 set
 * (sprint-offset-source), neither before the ISOP. An ISOP in the word
 * after a SPRINT-RUG write records sprint-turnaround (6.4).
 */
static void
test_landing_records(test_context_t *context)
{
	sprint_rig_t rig;

	if (!open_rig(context, &rig, CM2_SPRINT_VERSION_2))
		return;
	if (!set_vp(context, &rig, 0, 0x100, 0xfff0) ||
	    !configure(context, &rig, CONFIG_ODD) ||
	    !load_bypass(context, &rig, 0xfff00100) ||
	    !form_from_bypass(context, &rig) || !nop(context, &rig)) {
		sprint_rig_close(&rig);
		return;
	}
	TEST_CHECK(context, !sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_BOUND_COMPARE) && !sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_OFFSET_SOURCE) && !sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_TURNAROUND), "recorded before the ISOP");
	(void)word(context, &rig, SPRINT_RIG_ISOP, SPRINT_RIG_ISOP_FIELDS(
	    .odd = 1), 0, 0);
	TEST_CHECK(context, sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_BOUND_COMPARE) && sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_OFFSET_SOURCE) &&
	    (node_of(&rig, 0).status & STATUS_VP) != 0 &&
	    !sprint_rig_recorded(&rig, CM2_INFERENCE_SPRINT_TURNAROUND),
	    "the ISOP: bound %d, offset source %d, status 0x%05x",
	    (int)sprint_rig_recorded(&rig, CM2_INFERENCE_SPRINT_BOUND_COMPARE),
	    (int)sprint_rig_recorded(&rig, CM2_INFERENCE_SPRINT_OFFSET_SOURCE),
	    node_of(&rig, 0).status);
	(void)write_register(context, &rig, 2, 0x123);
	(void)word(context, &rig, SPRINT_RIG_ISOP, SPRINT_RIG_ISOP_FIELDS(
	    .odd = 1), 0, 0);
	TEST_CHECK(context, sprint_rig_recorded(&rig,
	    CM2_INFERENCE_SPRINT_TURNAROUND), "an ISOP after a SPRINT-RUG "
	    "write recorded nothing");
	sprint_rig_close(&rig);
}

static const test_case_t cases[] = {
	TEST_CASE(test_pin),
	TEST_CASE(test_rows_per_node),
	TEST_CASE(test_pipeline),
	TEST_CASE(test_indirect_read),
	TEST_CASE(test_error_pin),
	TEST_CASE(test_selection),
	TEST_CASE(test_isop_scope),
	TEST_CASE(test_queued),
	TEST_CASE(test_isop_readings),
	TEST_CASE(test_selected_written),
	TEST_CASE(test_pointer_once),
	TEST_CASE(test_status_transposer),
	TEST_CASE(test_stops),
	TEST_CASE(test_row_records),
	TEST_CASE(test_written_rows),
	TEST_CASE(test_landing_records),
};

int
main(void)
{
	return (test_main("sprint_isop", cases, CM2_NITEMS(cases)));
}

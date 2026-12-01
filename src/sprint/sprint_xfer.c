/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * SPRINT's words on node state (docs/design-sprint-fpu.md 6.3 to 6.7):
 * SOP, SPRINT-RUG, LBL and LBH, run on one range through the receive's
 * view (sprint_receive_t); the effects they leave for commit and the
 * table of 5.3 that bounds them; and SPRINT-RUG's registers, with their
 * one reader and one writer.
 *
 * A word reads the state before the step, which the view holds
 * read-only, and writes only effects: each names one per-node field and
 * gives the range's next values for it in the work's buffer, which
 * commit (sprint.c) applies (invariant I2). Where a result rests on a
 * labelled reading, the word records its entry (invariant I9).
 */

#include <stdbool.h>
#include <stdint.h>

#include <cm2/array.h>
#include <cm2/config.h>
#include <cm2/inference.h>

#include "array/array_types.h"
#include "array/part.h"
#include "core/internal.h"
#include "sprint/sprint.h"
#include "sprint/sprint_impl.h"

/* The bits of the float bus nothing drives (float-bus-undriven-ones). */
#define FLOAT_BUS_UNDRIVEN	FPU_BUS_UNDRIVEN_WORD

/* The status line that carries FPEX (6.6). */
#define LINE_FPEX		0x01

/* --- The effects -------------------------------------------------------- */

/*
 * The most effects each operation makes (5.3):
 * - SOP: its two bus transfers, each a device write or, for an FB read,
 *   the formed address; four pointers, the MB transfer's, the FB
 *   transfer's, the companion's under an FB write and the status
 *   pointer, since decode stops two controls that differ on one pointer
 *   and moves a pointer equal controls reach once; one status capture;
 *   one status register;
 * - ISOP: one device write, two pointers (the MB transfer's and the
 *   offset's), one status register, one formed address;
 * - SPRINT-RUG: a write's register, its bypass under MB-ENABLE and its
 *   status register; a read's bypass;
 * - LBL and LBH: the bypass; NOP: none.
 */
enum {
	SOP_EFFECTS = 2 + 4 + 1 + 1,
	ISOP_EFFECTS = 1 + 2 + 1 + 1,
	RUG_EFFECTS = 1 + 1 + 1,
	LOAD_BYPASS_EFFECTS = 1
};

_Static_assert(SPRINT_EFFECTS_MAX == SOP_EFFECTS &&
    SOP_EFFECTS >= ISOP_EFFECTS && SOP_EFFECTS >= RUG_EFFECTS &&
    SOP_EFFECTS >= LOAD_BYPASS_EFFECTS,
    "SPRINT_EFFECTS_MAX is the largest row of the table of 5.3");

/* An effect index for a word that makes no such effect. */
#define NO_EFFECT	UINT32_MAX

/* The row of the table of 5.3 for the word's operation. */
static uint32_t
effects_max(const sprint_cycle_t *cycle)
{
	switch (cycle->op) {
	case SPRINT_OP_SOP:
		return (SOP_EFFECTS);
	case SPRINT_OP_ISOP:
		return (ISOP_EFFECTS);
	case SPRINT_OP_RUG:
		return (RUG_EFFECTS);
	case SPRINT_OP_LBL:
	case SPRINT_OP_LBH:
		return (LOAD_BYPASS_EFFECTS);
	case SPRINT_OP_NOP:
	default:
		return (0);
	}
}

/*
 * Add an effect to the word's list and return its index. The list never
 * outgrows the operation's row of the table, which a word that did would
 * show to be wrong: that is a bug in this file, never a guest's doing,
 * and it stops before the buffer overflows. An effect added while the
 * receive's scope is the selected nodes acts only there (selected_only);
 * the deselected scope only reads.
 */
static uint32_t
add_effect(sprint_receive_t *r, sprint_effect_kind_t kind, uint32_t arg,
    sprint_pc_t pc)
{
	sprint_pending_t *pending = r->pending;
	uint32_t k = pending->count;

	if (k >= effects_max(&r->cycle))
		cm2_fatal("sprint: operation %d made more effects than its "
		    "row of the table of 5.3", (int)r->cycle.op);
	if (r->scope == SPRINT_SCOPE_DESELECTED)
		cm2_fatal("sprint: an effect in the deselected scope");
	pending->effect[k].kind = (uint8_t)kind;
	pending->effect[k].arg = (uint8_t)arg;
	pending->effect[k].pc = (uint8_t)pc;
	pending->effect[k].selected_only = r->scope == SPRINT_SCOPE_SELECTED;
	pending->count++;
	return (k);
}

/* Effect k's value for node n, as the receive computes it. */
static uint32_t *
effect_value(const sprint_receive_t *r, uint32_t k, uint32_t n)
{
	return (sprint_value_slot(r->work, k, n));
}

/* --- Node state --------------------------------------------------------- */

/* The even chip of node n, which names the node in records and raises. */
static uint32_t
node_chip(uint32_t n)
{
	return (2 * n);
}

uint32_t
sprint_column(const uint32_t rows[32], uint32_t p)
{
	uint32_t column = 0;

	p &= 31;
	for (uint32_t r = 0; r < SPRINT_ROWS; r++)
		column |= (rows[r] >> p & 1) << r;
	return (column);
}

void
sprint_gather_rows(const sprint_nodes_view_t *nodes, uint32_t n, uint32_t d,
    uint32_t rows[SPRINT_ROWS])
{
	for (uint32_t r = 0; r < SPRINT_ROWS; r++)
		rows[r] = nodes->rows[sprint_row_at(n, d, r)];
}

/* What a column read of transposer d at pointer p returns in node n. */
static uint32_t
column_of(const sprint_nodes_view_t *nodes, uint32_t n, uint32_t d, uint32_t p)
{
	uint32_t rows[SPRINT_ROWS];

	sprint_gather_rows(nodes, n, d, rows);
	return (sprint_column(rows, p));
}

static bool
condition_bit(const sprint_nodes_view_t *nodes, uint32_t n, uint32_t p)
{
	return ((nodes->condition[n] >> (p & 31) & 1) != 0);
}

static uint32_t
transposer_index(sprint_device_t device)
{
	return ((uint32_t)(device - SPRINT_DEV_TA));
}

static bool
is_transposer(sprint_device_t device)
{
	return (device >= SPRINT_DEV_TA && device <= SPRINT_DEV_TD);
}

/*
 * The word a read of a device gives in node n, before the step:
 * the sink drives transposer A's pointer, zero-extended
 * (sprint-sink-device); the status transposer slice p, 0 for p of 13 or
 * more (sprint-status-slices); a transposer column p. The float bus has
 * no path to the status transposer or the condition register, so only
 * the memory bus reads them.
 */
static uint32_t
device_word(const sprint_nodes_view_t *nodes, uint32_t n, sprint_device_t device)
{
	uint32_t p;

	switch (device) {
	case SPRINT_DEV_SINK:
		return (sprint_pointer(nodes->ptr, n, 0));
	case SPRINT_DEV_BYPASS:
		return (nodes->bypass[n]);
	case SPRINT_DEV_STATUS:
		p = nodes->status_ptr[n];
		return (p < SPRINT_SLICES ?
		    nodes->slices[sprint_at(n, SPRINT_SLICES, p)] : 0);
	case SPRINT_DEV_TA:
	case SPRINT_DEV_TB:
	case SPRINT_DEV_TC:
	case SPRINT_DEV_TD:
		return (column_of(nodes, n, transposer_index(device),
		    sprint_pointer(nodes->ptr, n, transposer_index(device))));
	case SPRINT_DEV_CONDITION:
		return (nodes->condition[n]);
	}
	cm2_fatal("sprint: device %d", (int)device);
}

/*
 * An SOP's MB read drives its device's word; so does a selected ISOP's,
 * while a deselected SPRINT drives the bypass whatever the ISOP names
 * [VAS87 p. 13]; a SPRINT-RUG read drives the old bypass.
 */
uint32_t
sprint_drive_word(const sprint_nodes_view_t *nodes, const sprint_cycle_t *cycle,
    uint32_t n)
{
	if (cycle->op == SPRINT_OP_SOP)
		return (device_word(nodes, n, cycle->u.sop.mb.device));
	if (cycle->op == SPRINT_OP_ISOP &&
	    sprint_isop_selects(cycle->u.isop.odd, nodes->config[n]))
		return (device_word(nodes, n, cycle->u.isop.mb.device));
	return (nodes->bypass[n]);
}

/* --- SPRINT-RUG's registers ------------------------------------------- */

/*
 * Registers 0 to 9 (6.4): the written class each loads whole, -1 for
 * register 5, which loads the class of each pointer, and the bits a
 * write stores by version, those the definitions do not type as status,
 * error or spy [ARC61 tape 2, cm-optional
 * defs/beta/f6101/interpret-rug.lisp; sprint-chip-specification.sbin4].
 * Register 5 holds a pointer per transposer in 5-bit fields, so version
 * 1, which has no transposer D, stores bits 14:0 only. register_value()
 * and sprint_store_register() are the one reader and the one writer of
 * the registers' values.
 */
static const struct sprint_register {
	int		class;
	uint32_t	mask[2];	/* by cm2_sprint_t */
} registers[SPRINT_REGISTERS] = {
	{ SPRINT_CLASS_VP_BASE, { 0xfffff, 0xfffff } },
	{ SPRINT_CLASS_VP_SIZE, { 0xfffff, 0xfffff } },
	{ SPRINT_CLASS_VP_SCRATCH, { 0xfffff, 0xfffff } },
	{ SPRINT_CLASS_STATUS, { 0x3ffff, 0x3ffff } },
	{ SPRINT_CLASS_CONFIG, { 0x70fff, 0x70fff } },
	{ -1, { 0x07fff, 0xfffff } },
	{ SPRINT_CLASS_STATUS_POINTER, { 0x0001f, 0x0001f } },
	{ SPRINT_CLASS_RAS_CAS, { 0xfffff, 0xfffff } },
	{ SPRINT_CLASS_FB_LOW, { 0x0ffff, 0x0ffff } },
	{ SPRINT_CLASS_FB_HIGH, { 0x0ffff, 0x0ffff } },
};

_Static_assert(CM2_SPRINT_VERSION_1 == 0 && CM2_SPRINT_VERSION_2 == 1,
    "registers[].mask is indexed by the version");

static const struct sprint_register *
register_of(uint32_t reg)
{
	if (reg >= SPRINT_REGISTERS)
		cm2_fatal("sprint: register %u", reg);
	return (&registers[reg]);
}

int
sprint_register_class(uint32_t reg)
{
	return (register_of(reg)->class);
}

uint32_t
sprint_write_mask(cm2_sprint_t version, uint32_t reg)
{
	return (register_of(reg)->mask[version == CM2_SPRINT_VERSION_2 ?
	    1 : 0]);
}

/* The pointers of register 5, A in bits 4:0 to D in bits 19:15. */
static uint32_t
pointers_word(const sprint_nodes_view_t *nodes, uint32_t n)
{
	uint32_t word = 0;

	for (uint32_t d = 0; d < SPRINT_TRANSPOSERS; d++)
		word |= sprint_pointer(nodes->ptr, n, d) << (5 * d);
	return (word);
}

/*
 * The value a SPRINT-RUG read of register reg gives in node n:
 * register 4 reads the serial number in bits 15:12, 0 on version 1 and 1
 * on version 2 (sprint-serial-number); register 7 the RAS/CAS value as
 * landed.
 */
static uint32_t
register_value(const sprint_receive_t *r, uint32_t n, uint32_t reg)
{
	const sprint_nodes_view_t *nodes = r->nodes;
	uint32_t serial;

	switch (reg) {
	case 0:
		return (nodes->vp_base[n]);
	case 1:
		return (nodes->vp_size[n]);
	case 2:
		return (nodes->vp_scratch[n]);
	case 3:
		return (nodes->status[n]);
	case 4:
		serial = r->config->version == CM2_SPRINT_VERSION_2 ? 1 : 0;
		return (nodes->config[n] | serial << SPRINT_CONFIG_SERIAL_SHIFT);
	case 5:
		return (pointers_word(nodes, n));
	case 6:
		return (nodes->status_ptr[n]);
	case 7:
		return (nodes->ras_cas[n]);
	case 8:
		return (nodes->fb_low[n]);
	case 9:
		return (nodes->fb_high[n]);
	default:
		break;
	}
	cm2_fatal("sprint: register %u", reg);
}

/*
 * A write of register 7 sets RAS/CAS and clears its flags (6.4); one of
 * register 4 goes through the configuration's one writer.
 */
void
sprint_store_register(const sprint_store_t *store, uint32_t n, uint32_t reg,
    uint32_t value)
{
	sprint_nodes_t *nodes = store->nodes;

	switch (reg) {
	case 0:
		nodes->vp_base[n] = value;
		return;
	case 1:
		nodes->vp_size[n] = value;
		return;
	case 2:
		nodes->vp_scratch[n] = value;
		return;
	case 3:
		nodes->status[n] = value;
		return;
	case 4:
		sprint_store_config(store, n, value);
		return;
	case 5:
		for (uint32_t d = 0; d < SPRINT_TRANSPOSERS; d++)
			nodes->ptr[sprint_at(n, SPRINT_TRANSPOSERS, d)] =
			    (uint8_t)(value >> (5 * d) & 0x1f);
		return;
	case 6:
		nodes->status_ptr[n] = (uint8_t)(value & 0x1f);
		return;
	case 7:
		nodes->ras_cas[n] = value;
		nodes->ras_cas_flags[n] = 0;
		return;
	case 8:
		nodes->fb_low[n] = (uint16_t)value;
		return;
	case 9:
		nodes->fb_high[n] = (uint16_t)value;
		return;
	default:
		break;
	}
	cm2_fatal("sprint: a write of register %u", reg);
}

/* --- What a word reads and records ------------------------------------ */

static void
record(sprint_receive_t *r, cm2_inference_t inference, uint32_t chip)
{
	array_record(r->step, inference, chip);
}

/* The resolved lanes of the range's nodes, read once per receive. */
static void
read_words(sprint_receive_t *r)
{
	sprint_work_t *work = r->work;

	if (r->words)
		return;
	array_step_node_words(r->step, r->range, &work->words[r->first],
	    &work->syndromes[2 * r->first]);
	r->words = true;
}

/*
 * Whether node n is in the receive's scope (sprint_scope_t). Every read
 * and record of node state below goes through it, so a transfer that
 * acts only in the selected nodes records nothing a deselected node
 * would have read.
 */
static bool
in_scope(const sprint_receive_t *r, uint32_t n)
{
	switch (r->scope) {
	case SPRINT_SCOPE_ALL:
		return (true);
	case SPRINT_SCOPE_SELECTED:
		return (r->work->selected[n]);
	case SPRINT_SCOPE_DESELECTED:
		return (!r->work->selected[n]);
	}
	cm2_fatal("sprint: scope %d", (int)r->scope);
}

/*
 * The first node in scope from node `from` up to `end`, or the range's
 * end, r->end, when there is none.
 */
static uint32_t
next_in_scope(const sprint_receive_t *r, uint32_t from, uint32_t end)
{
	for (uint32_t n = from; n < end; n++) {
		if (in_scope(r, n))
			return (n);
	}
	return (r->end);
}

/* Whether some node of the range is in scope. */
static bool
scope_occupied(const sprint_receive_t *r)
{
	return (next_in_scope(r, r->first, r->end) < r->end);
}

/*
 * Note that the receive reads a class of SPRINT state in the nodes in
 * scope. Where a block holding such a node has not written the class,
 * what the read gives rests on its power-up value: record
 * sprint-power-up-zero, naming the block's first node in scope. Reads
 * no state itself.
 */
static void
note_class_read(sprint_receive_t *r, uint32_t class)
{
	for (uint32_t b = r->range.first_block; b < r->range.end_block; b++) {
		uint32_t block_first = b * SPRINT_BLOCK_NODES;
		uint32_t block_end = block_first + SPRINT_BLOCK_NODES;
		uint32_t n;

		if (sprint_class_written(r->blocks, b, class))
			continue;
		if (block_first < r->first)
			block_first = r->first;
		if (block_end > r->end)
			block_end = r->end;
		n = next_in_scope(r, block_first, block_end);
		if (n < r->end) {
			record(r, CM2_INFERENCE_SPRINT_POWER_UP_ZERO,
			    node_chip(n));
			return;
		}
	}
}

/* A read of a transposer's column reads its pointer and its 32 rows. */
static void
read_transposer(sprint_receive_t *r, uint32_t d)
{
	note_class_read(r, SPRINT_CLASS_POINTER + d);
	for (uint32_t row = 0; row < SPRINT_ROWS; row++)
		note_class_read(r, SPRINT_CLASS_ROW + d * SPRINT_ROWS + row);
}

/*
 * Whether a slice read after a capture rests on a reading, and which,
 * by the board's wiring of status line p (6.6): lines 5 to 12 read 0
 * for every FPU (sprint-decoded-status); without an FPU lines 0 to 4
 * read 0 (fpu-absent-inputs); on a WTL3132 board line 0 carries FPEX
 * uninverted and lines 1 to 4 Zero, FPCN and two 0s
 * (wtl3132-status-wiring). The WTL3164's FPEX and S0 to S3 on lines 0 to
 * 4 are sourced.
 */
static bool
slice_reading(cm2_fpu_t fpu, uint32_t p, cm2_inference_t *reading)
{
	if (p >= 5) {
		*reading = CM2_INFERENCE_SPRINT_DECODED_STATUS;
		return (true);
	}
	switch (fpu) {
	case CM2_FPU_NONE:
		*reading = CM2_INFERENCE_FPU_ABSENT_INPUTS;
		return (true);
	case CM2_FPU_WTL3132:
		*reading = CM2_INFERENCE_WTL3132_STATUS_WIRING;
		return (true);
	case CM2_FPU_WTL3164:
		break;
	}
	return (false);
}

/*
 * A read of the status transposer reads the status pointer and, in each
 * node in scope, the slice at it. A slice of 13 or more reads 0
 * (sprint-status-slices). A slice read after the section's first capture
 * rests on the lines the captures took, by slice_reading(): the FPU's
 * lines 0 to 4 and the decoded lines 5 to 12 each record their reading
 * once, naming the first node that read one.
 */
static void
read_status_transposer(sprint_receive_t *r)
{
	const sprint_nodes_view_t *nodes = r->nodes;
	bool past = false, fpu_lines_recorded = false;
	bool decoded_recorded = false;

	note_class_read(r, SPRINT_CLASS_STATUS_POINTER);
	for (uint32_t n = r->first; n < r->end; n++) {
		uint32_t p = nodes->status_ptr[n];
		bool *recorded;
		cm2_inference_t reading;

		if (!in_scope(r, n))
			continue;
		if (p >= SPRINT_SLICES) {
			if (!past)
				record(r, CM2_INFERENCE_SPRINT_STATUS_SLICES,
				    node_chip(n));
			past = true;
			continue;
		}
		if (!sprint_class_written(r->blocks, n / SPRINT_BLOCK_NODES,
		    SPRINT_CLASS_SLICE + p))
			record(r, CM2_INFERENCE_SPRINT_POWER_UP_ZERO,
			    node_chip(n));
		if (!r->control.captured ||
		    !slice_reading(r->config->fpu, p, &reading))
			continue;
		recorded = p < 5 ? &fpu_lines_recorded : &decoded_recorded;
		if (!*recorded) {
			record(r, reading, node_chip(n));
			*recorded = true;
		}
	}
}

/* The classes a read of a device onto a bus reads. */
static void
read_device(sprint_receive_t *r, sprint_device_t device)
{
	switch (device) {
	case SPRINT_DEV_SINK:
		note_class_read(r, SPRINT_CLASS_POINTER);
		break;
	case SPRINT_DEV_BYPASS:
		note_class_read(r, SPRINT_CLASS_BYPASS_LOW);
		note_class_read(r, SPRINT_CLASS_BYPASS_HIGH);
		break;
	case SPRINT_DEV_STATUS:
		read_status_transposer(r);
		break;
	case SPRINT_DEV_TA:
	case SPRINT_DEV_TB:
	case SPRINT_DEV_TC:
	case SPRINT_DEV_TD:
		read_transposer(r, transposer_index(device));
		break;
	case SPRINT_DEV_CONDITION:
		note_class_read(r, SPRINT_CLASS_CONDITION);
		break;
	}
}

/*
 * Whether the word follows an earlier SPRINT word whose facts include
 * any of bits, the adjacent-word rule's test.
 */
static bool
follows(const sprint_receive_t *r, uint8_t bits)
{
	return ((r->last_facts & bits) != 0);
}

/* The first node in scope whose configuration has a bit, or end. */
static uint32_t
node_with_config(const sprint_receive_t *r, uint32_t bit)
{
	const sprint_nodes_view_t *nodes = r->nodes;

	for (uint32_t n = r->first; n < r->end; n++) {
		if (in_scope(r, n) && (nodes->config[n] & bit) != 0)
			return (n);
	}
	return (r->end);
}

/*
 * A use of the condition bit under configuration bit `bit`, in the word
 * after an MB write of the condition register, records
 * sprint-turnaround; the use reads the condition register.
 */
static void
use_condition(sprint_receive_t *r, uint32_t bit)
{
	uint32_t n = node_with_config(r, bit);

	if (n == r->end)
		return;
	note_class_read(r, SPRINT_CLASS_CONDITION);
	if (follows(r, SPRINT_LAST_MB_COND))
		record(r, CM2_INFERENCE_SPRINT_TURNAROUND, node_chip(n));
}

/* A read of transposer d in the word after an MB write of it. */
static void
check_transposer_turnaround(sprint_receive_t *r, sprint_device_t device)
{
	if (is_transposer(device) &&
	    follows(r, (uint8_t)(SPRINT_LAST_MB_TA << transposer_index(device))))
		record(r, CM2_INFERENCE_SPRINT_TURNAROUND, CM2_ARRAY_NO_CHIP);
}

/* --- Loads from the memory lanes -------------------------------------- */

/*
 * Check node n's word on the lanes, per half, and return the word the
 * load uses; *check takes what the check adds to register 3.
 */
static uint32_t
load_word(const sprint_receive_t *r, uint32_t n, sprint_lane_check_t *check)
{
	const sprint_work_t *work = r->work;
	uint32_t word = work->words[n];
	uint32_t data = 0;

	check->set = 0;
	check->syndromes = 0;
	for (uint32_t half = 0; half < 2; half++) {
		sprint_check_t half_check = sprint_load_check(
		    (uint16_t)(word >> (16 * half)),
		    work->syndromes[2 * n + half], half);

		data |= (uint32_t)half_check.data << (16 * half);
		check->set |= half_check.set;
		check->syndromes |= half_check.syndrome;
	}
	return (data);
}

/*
 * Register 3 after a load check: flags are sticky and a later error
 * replaces its half's syndrome (sprint-load-check), over `base`, the
 * status the word leaves otherwise.
 */
static uint32_t
checked_status(uint32_t base, const sprint_lane_check_t *check)
{
	for (uint32_t half = 0; half < 2; half++) {
		if ((check->set & SPRINT_STATUS_SBE(half)) != 0)
			base &= ~SPRINT_STATUS_SYNDROME_MASK(half);
	}
	return (base | check->set | check->syndromes);
}

/*
 * Whether a detection rests on sprint-load-check: an error landing over
 * a nonzero syndrome, or in one half only.
 */
static bool
load_check_reading(uint32_t old_status, uint32_t set)
{
	bool low = (set & SPRINT_STATUS_SBE(0)) != 0;
	bool high = (set & SPRINT_STATUS_SBE(1)) != 0;

	if (low != high)
		return (true);
	return ((low && (old_status & SPRINT_STATUS_SYNDROME_MASK(0)) != 0) ||
	    (high && (old_status & SPRINT_STATUS_SYNDROME_MASK(1)) != 0));
}

/* --- Outputs ---------------------------------------------------------- */

/*
 * Raise node n's outputs: the error output for the conditions the word
 * detected under the configuration after the word, and in an SOP or ISOP
 * the global output from the sticky status after it. sprint-outputs is
 * recorded where its readings matter: an asserted error, or an SOP or
 * ISOP in a node whose status holds an enabled error, where a level held
 * in such words would differ from the strobe.
 */
static void
raise_outputs(sprint_receive_t *r, uint32_t n, uint32_t config_after,
    uint32_t status_after, uint8_t detected)
{
	bool sop_or_isop = r->cycle.op == SPRINT_OP_SOP ||
	    r->cycle.op == SPRINT_OP_ISOP;

	if (sprint_error_output(config_after, detected)) {
		record(r, CM2_INFERENCE_SPRINT_OUTPUTS, node_chip(n));
		(void)array_raise_error(r->step, r->action, ARRAY_ERROR_PART,
		    node_chip(n));
	} else if (sop_or_isop && (sprint_armed(config_after) &
	    sprint_detected(status_after)) != 0) {
		record(r, CM2_INFERENCE_SPRINT_OUTPUTS, node_chip(n));
	}
	if (sop_or_isop && sprint_global_output(config_after, status_after))
		array_part_late_global(r->step, r->action, node_chip(n));
}

/* --- SOP -------------------------------------------------------------- */

/*
 * The records an SOP's fields alone decide: unused bits, the chart's
 * pairs, pointers equal controls reach, pointer controls on pointerless
 * devices, float-bus transfers without a path, and an SOP in the word
 * after a SPRINT-RUG write.
 */
static void
record_sop_fields(sprint_receive_t *r, bool pointer_once)
{
	const sprint_transfer_t *mb = &r->cycle.u.sop.mb;
	const sprint_transfer_t *fb = &r->cycle.u.sop.fb;

	if (r->cycle.unused_set)
		record(r, CM2_INFERENCE_SPRINT_UNUSED_BITS_IGNORED,
		    CM2_ARRAY_NO_CHIP);
	if (sprint_chart_undefined(&r->cycle))
		record(r, CM2_INFERENCE_SPRINT_CHART_UNDEFINED,
		    CM2_ARRAY_NO_CHIP);
	if (pointer_once)
		record(r, CM2_INFERENCE_SPRINT_POINTER_ONCE,
		    CM2_ARRAY_NO_CHIP);
	if ((mb->pc != SPRINT_PC_NOP && (mb->device == SPRINT_DEV_BYPASS ||
	    mb->device == SPRINT_DEV_CONDITION)) ||
	    (fb->pc != SPRINT_PC_NOP && (fb->device == SPRINT_DEV_BYPASS ||
	    fb->device == SPRINT_DEV_CONDITION)))
		record(r, CM2_INFERENCE_SPRINT_POINTERLESS_PC,
		    CM2_ARRAY_NO_CHIP);
	if (fb->active && !sprint_float_bus_path(fb->device))
		record(r, CM2_INFERENCE_SPRINT_FB_NO_PATH, CM2_ARRAY_NO_CHIP);
	if (follows(r, SPRINT_LAST_RUG_WRITE))
		record(r, CM2_INFERENCE_SPRINT_TURNAROUND, CM2_ARRAY_NO_CHIP);
}

/*
 * The memory-bus transfer of an SOP or ISOP, which the two share
 * (6.3, 6.5). It acts in the nodes in scope: every node in an SOP, the
 * selected ones in an ISOP (isop_mb_transfer()).
 */
static const sprint_transfer_t *
mb_transfer(const sprint_receive_t *r)
{
	if (r->cycle.op == SPRINT_OP_ISOP)
		return (&r->cycle.u.isop.mb);
	return (&r->cycle.u.sop.mb);
}

/*
 * Add the effect an MB write latches the lanes' word into and return its
 * index, or NO_EFFECT: an ISOP latches nothing into the status
 * transposer, which it leaves alone (sprint-isop-status). Notes the
 * classes the latch reads.
 */
static uint32_t
add_mb_latch_effect(sprint_receive_t *r)
{
	const sprint_transfer_t *mb = mb_transfer(r);
	bool isop = r->cycle.op == SPRINT_OP_ISOP;
	sprint_effect_kind_t kind = SPRINT_EFFECT_BYPASS;
	uint32_t arg = 0;

	switch (mb->device) {
	case SPRINT_DEV_BYPASS:
		kind = SPRINT_EFFECT_BYPASS;
		arg = SPRINT_BYPASS_WHOLE;
		break;
	case SPRINT_DEV_STATUS:
		if (isop)
			return (NO_EFFECT);
		kind = SPRINT_EFFECT_SLICE;
		note_class_read(r, SPRINT_CLASS_STATUS_POINTER);
		break;
	case SPRINT_DEV_CONDITION:
		kind = SPRINT_EFFECT_CONDITION;
		break;
	case SPRINT_DEV_TA:
	case SPRINT_DEV_TB:
	case SPRINT_DEV_TC:
	case SPRINT_DEV_TD:
		kind = SPRINT_EFFECT_ROW;
		arg = transposer_index(mb->device);
		note_class_read(r, SPRINT_CLASS_POINTER + arg);
		break;
	case SPRINT_DEV_SINK:
		cm2_fatal("sprint: a load into the sink");
	}
	return (add_effect(r, kind, arg, SPRINT_PC_NOP));
}

/*
 * The memory-bus transfer that latches the lanes, in each node in
 * scope: the corrected word into the latch effect, the load check into
 * the status effect over the old status, and the check into the work's
 * checks, for the outputs. Out of scope, the status effect and the
 * checks keep the values the caller gave; the latch effect's slot is
 * left as it is, which the commit never reads, since an effect added in
 * the selected scope is selected_only (commit_writes() in sprint.c).
 */
static void
mb_load(sprint_receive_t *r, uint32_t status_effect)
{
	const sprint_nodes_view_t *nodes = r->nodes;
	uint32_t k = add_mb_latch_effect(r);
	bool reading = false;

	read_words(r);
	for (uint32_t n = r->first; n < r->end; n++) {
		sprint_lane_check_t *check = &r->work->checks[n];
		uint32_t word;

		if (!in_scope(r, n))
			continue;
		word = load_word(r, n, check);
		if (k != NO_EFFECT)
			*effect_value(r, k, n) = word;
		*effect_value(r, status_effect, n) = checked_status(
		    nodes->status[n], check);
		if (check->set != 0 && !reading &&
		    load_check_reading(nodes->status[n], check->set)) {
			record(r, CM2_INFERENCE_SPRINT_LOAD_CHECK,
			    node_chip(n));
			reading = true;
		}
	}
}

/*
 * An MB write of the sink latches and checks nothing
 * (sprint-sink-device), which a result rests on only where the lanes
 * fail their check in a node in scope.
 */
static void
mb_sink_write(sprint_receive_t *r)
{
	const sprint_work_t *work = r->work;

	read_words(r);
	for (uint32_t n = r->first; n < r->end; n++) {
		if (in_scope(r, n) && (work->syndromes[2 * n] |
		    work->syndromes[2 * n + 1]) != 0) {
			record(r, CM2_INFERENCE_SPRINT_SINK_DEVICE,
			    node_chip(n));
			return;
		}
	}
}

/*
 * An MB read: the drive hook drives a word in every node, with the
 * check lanes the array derives (sprint-check-bits), the device's in
 * the nodes in scope; the receive records what that word rests on
 * where some node is in scope.
 */
static void
mb_read(sprint_receive_t *r)
{
	sprint_device_t device = mb_transfer(r)->device;

	record(r, CM2_INFERENCE_SPRINT_CHECK_BITS, CM2_ARRAY_NO_CHIP);
	if (!scope_occupied(r))
		return;
	if (device == SPRINT_DEV_SINK)
		record(r, CM2_INFERENCE_SPRINT_SINK_DEVICE, CM2_ARRAY_NO_CHIP);
	read_device(r, device);
	check_transposer_turnaround(r, device);
}

/*
 * An FB write latches the float bus (sprint_float_bus()): the FPU's
 * store word, or all ones where nothing drives it
 * (float-bus-undriven-ones). Into a transposer with configuration bit 17
 * set and a 0 condition bit at its pointer, the row takes the
 * companion's column at the companion's pointer instead.
 */
static void
sop_fb_write(sprint_receive_t *r)
{
	const sprint_nodes_view_t *nodes = r->nodes;
	const uint32_t *bus = r->work->float_bus;
	sprint_device_t device = r->cycle.u.sop.fb.device;
	bool undriven = r->float_source == FPU_BUS_UNDRIVEN;
	uint32_t d, companion, k;
	bool latched = false;

	switch (device) {
	case SPRINT_DEV_BYPASS:
		if (undriven)
			record(r, CM2_INFERENCE_FLOAT_BUS_UNDRIVEN_ONES,
			    CM2_ARRAY_NO_CHIP);
		k = add_effect(r, SPRINT_EFFECT_BYPASS, SPRINT_BYPASS_WHOLE,
		    SPRINT_PC_NOP);
		for (uint32_t n = r->first; n < r->end; n++)
			*effect_value(r, k, n) = bus[n];
		return;
	case SPRINT_DEV_TA:
	case SPRINT_DEV_TB:
	case SPRINT_DEV_TC:
	case SPRINT_DEV_TD:
		break;
	case SPRINT_DEV_SINK:
	case SPRINT_DEV_STATUS:
	case SPRINT_DEV_CONDITION:
		return;
	}
	d = transposer_index(device);
	companion = transposer_index(sprint_companion(device));
	note_class_read(r, SPRINT_CLASS_POINTER + d);
	note_class_read(r, SPRINT_CLASS_CONFIG);
	if (node_with_config(r, SPRINT_CONFIG_FB_WRITE_COND) < r->end) {
		use_condition(r, SPRINT_CONFIG_FB_WRITE_COND);
		read_transposer(r, companion);
	}
	k = add_effect(r, SPRINT_EFFECT_ROW, d, SPRINT_PC_NOP);
	for (uint32_t n = r->first; n < r->end; n++) {
		uint32_t p = sprint_pointer(nodes->ptr, n, d);

		if ((nodes->config[n] & SPRINT_CONFIG_FB_WRITE_COND) != 0 &&
		    !condition_bit(nodes, n, p)) {
			*effect_value(r, k, n) = column_of(nodes, n, companion,
			    sprint_pointer(nodes->ptr, n, companion));
		} else {
			*effect_value(r, k, n) = bus[n];
			latched = true;
		}
	}
	if (latched && undriven)
		record(r, CM2_INFERENCE_FLOAT_BUS_UNDRIVEN_ONES,
		    CM2_ARRAY_NO_CHIP);
}

/*
 * Whether an address a node forms from device's word rests on one of the
 * readings sprint-offset-source names: the offset has bits above 19,
 * which formation ignores; the sink or the bypass, under
 * AB-CONDITIONAL-SCRATCH, takes its condition bit from transposer A's
 * pointer; or a transposer read conditionally, its condition bit 0,
 * offers its own word as the offset though the bus carries the bypass.
 */
static bool
offset_source_reading(sprint_device_t device, uint32_t offset,
    uint32_t config, bool condition)
{
	if ((offset & ~SPRINT_ADDRESS_MASK) != 0)
		return (true);
	if (!is_transposer(device))
		return ((config & SPRINT_CONFIG_AB_SCRATCH) != 0);
	return ((config & SPRINT_CONFIG_FB_READ_COND) != 0 && !condition);
}

/*
 * Drive device's word onto the offset bus, from which every node forms
 * an address (6.5): an SOP's FB read, which drives it on the float bus
 * too, and every ISOP's offset read, which drives the offset bus alone.
 * The caller passes only a device with a path (sprint_float_bus_path()).
 * sprint_float_bus() gathers the word into the work's offset_word, once
 * for both buses. The offset is the device's
 * own word even where a conditional read drives the bypass on the float
 * bus, its bits 31:20 are ignored, and for the sink and the bypass the
 * condition bit comes from transposer A's pointer: the flag
 * SPRINT_IA_OFFSET_SOURCE marks an address formed under one of these
 * readings (sprint-offset-source), which a word that uses the address
 * records.
 */
static void
form_from_offset(sprint_receive_t *r, sprint_device_t device)
{
	const sprint_nodes_view_t *nodes = r->nodes;
	uint32_t k, source;

	if (device == SPRINT_DEV_SINK)
		record(r, CM2_INFERENCE_SPRINT_SINK_DEVICE, CM2_ARRAY_NO_CHIP);
	read_device(r, device);
	check_transposer_turnaround(r, device);
	if (is_transposer(device))
		use_condition(r, SPRINT_CONFIG_FB_READ_COND);
	use_condition(r, SPRINT_CONFIG_AB_SCRATCH);
	note_class_read(r, SPRINT_CLASS_VP_BASE);
	note_class_read(r, SPRINT_CLASS_VP_SIZE);
	note_class_read(r, SPRINT_CLASS_VP_SCRATCH);
	note_class_read(r, SPRINT_CLASS_CONFIG);

	/*
	 * The condition bit at the source's pointer, which formation uses
	 * under AB-CONDITIONAL-SCRATCH: the sink and the bypass take
	 * transposer A's.
	 */
	source = is_transposer(device) ? transposer_index(device) : 0;
	if (!is_transposer(device) &&
	    node_with_config(r, SPRINT_CONFIG_AB_SCRATCH) != r->end)
		note_class_read(r, SPRINT_CLASS_POINTER + source);
	k = add_effect(r, SPRINT_EFFECT_FORMED, 0, SPRINT_PC_NOP);
	for (uint32_t n = r->first; n < r->end; n++) {
		uint32_t offset = r->work->offset_word[n];
		uint32_t config = nodes->config[n];
		bool condition = condition_bit(nodes, n,
		    sprint_pointer(nodes->ptr, n, source));
		uint32_t formed, ras_cas, flags;

		formed = sprint_form_address(offset, condition,
		    nodes->vp_base[n], nodes->vp_size[n],
		    nodes->vp_scratch[n], config);
		flags = formed >> SPRINT_IA_FLAGS_SHIFT;
		if (offset_source_reading(device, offset, config, condition))
			flags |= SPRINT_IA_OFFSET_SOURCE;
		if (!memory_sprint_ras_cas((config &
		    SPRINT_CONFIG_MEMORY_MASK) >> SPRINT_CONFIG_MEMORY_SHIFT,
		    formed & SPRINT_ADDRESS_MASK, &ras_cas)) {
			array_fail(r->step, "sprint: node %u formed an address "
			    "under the reserved memory size", n);
			return;
		}
		*effect_value(r, k, n) = ras_cas |
		    flags << SPRINT_IA_FLAGS_SHIFT;
	}
}

/* Node n's status lines in the word: the FPU's lines 0 to 4, or 0. */
static uint32_t
status_lines(const sprint_receive_t *r, uint32_t n)
{
	return (r->config->fpu == CM2_FPU_NONE ? 0 : r->work->fpu_lines[n]);
}

/*
 * Whether a status capture detects a floating-point exception in node
 * n: line 0, FPEX, captured under SIGNAL-FLOAT-EXCEPTION (6.7). It is the
 * one path from a captured line 0 to FLOAT-EXCEPTION, so it records the
 * reading line 0 rests on wherever SIGNAL-FLOAT-EXCEPTION makes the line
 * decide the flag, set or not: fpu-absent-inputs without an FPU,
 * wtl3132-status-wiring on a WTL3132 board (slice_reading()). A node
 * out of the receive's scope captures nothing and records nothing.
 */
static bool
capture_detects_fe(sprint_receive_t *r, uint32_t n)
{
	cm2_inference_t reading;

	if (!in_scope(r, n) ||
	    (r->nodes->config[n] & SPRINT_CONFIG_SIGNAL_FE) == 0)
		return (false);
	if (slice_reading(r->config->fpu, 0, &reading))
		record(r, reading, node_chip(n));
	return ((status_lines(r, n) & LINE_FPEX) != 0);
}

/*
 * An FB read drives the device's word on the float bus, where the FPU
 * may load it (sprint_float_bus()), and onto the offset bus. A read of a
 * device without a float-bus path forms no address
 * (sprint_float_bus_path()).
 */
static void
sop_fb_read(sprint_receive_t *r)
{
	sprint_device_t device = r->cycle.u.sop.fb.device;

	if (sprint_float_bus_path(device))
		form_from_offset(r, device);
}

/*
 * A status capture sets bit p of slice j, p the status pointer, to
 * status line j, as the lines stand at the end of the previous cycle:
 * the FPU's lines 0 to 4 and 0 on lines 5 to 12, which the slices'
 * readers record (slice_reading()). The FPU's lines rest on its power-up
 * state where a line reads a class its section has not written, and a
 * WTL3164's on wtl3164-status-lines where the code is held or FPEX is
 * taken.
 */
static void
sop_capture(sprint_receive_t *r)
{
	uint32_t k;

	note_class_read(r, SPRINT_CLASS_STATUS_POINTER);
	k = add_effect(r, SPRINT_EFFECT_CAPTURE, 0, SPRINT_PC_NOP);
	for (uint32_t n = r->first; n < r->end; n++)
		*effect_value(r, k, n) = status_lines(r, n);
	if ((r->fpu_lines_facts & FPU_LINES_UNWRITTEN) != 0)
		record(r, CM2_INFERENCE_FPU_POWER_UP_ZERO, CM2_ARRAY_NO_CHIP);
	if ((r->fpu_lines_facts & FPU_LINES_HELD) != 0)
		record(r, CM2_INFERENCE_WTL3164_STATUS_LINES,
		    CM2_ARRAY_NO_CHIP);
}

/* The pointer moves of an SOP, each pointer once. */
static void
sop_pointers(sprint_receive_t *r, const uint8_t pc[SPRINT_TRANSPOSERS + 1])
{
	for (uint32_t i = 0; i <= SPRINT_TRANSPOSERS; i++) {
		if (pc[i] == SPRINT_PC_NOP)
			continue;
		if (pc[i] == SPRINT_PC_POST_ADD)
			note_class_read(r, i == SPRINT_POINTER_STATUS ?
			    SPRINT_CLASS_STATUS_POINTER :
			    SPRINT_CLASS_POINTER + i);
		(void)add_effect(r, SPRINT_EFFECT_POINTER, i,
		    (sprint_pc_t)pc[i]);
	}
}

static void
receive_sop(sprint_receive_t *r, uint8_t *facts)
{
	const sprint_nodes_view_t *nodes = r->nodes;
	const sprint_transfer_t *mb = &r->cycle.u.sop.mb;
	const sprint_transfer_t *fb = &r->cycle.u.sop.fb;
	uint8_t pc[SPRINT_TRANSPOSERS + 1];
	uint32_t status_effect = NO_EFFECT;
	bool loads, captures, pointer_once, captures_fe = false;

	pointer_once = sprint_sop_moves(&r->cycle, pc);
	record_sop_fields(r, pointer_once);
	*facts = SPRINT_LAST_SOP;

	/*
	 * The word writes register 3 where it loads, by the load check, or
	 * where a capture sets FLOAT-EXCEPTION. The status effect is one
	 * for the range, added before any node's value, so whether some
	 * node captures FPEX is decided first; a word that does neither
	 * adds no effect and leaves the register, and its class, untouched.
	 */
	loads = sprint_loads_lanes(&r->cycle);
	captures = r->cycle.u.sop.sb_write;
	for (uint32_t n = r->first; n < r->end && captures && !captures_fe;
	    n++)
		captures_fe = capture_detects_fe(r, n);
	if (loads || captures_fe)
		status_effect = add_effect(r, SPRINT_EFFECT_STATUS,
		    SPRINT_STATUS_MERGE, SPRINT_PC_NOP);
	if (loads) {
		mb_load(r, status_effect);
		if (is_transposer(mb->device))
			*facts |= (uint8_t)(SPRINT_LAST_MB_TA <<
			    transposer_index(mb->device));
		else if (mb->device == SPRINT_DEV_CONDITION)
			*facts |= SPRINT_LAST_MB_COND;
	} else if (sprint_mb_sink_write(&r->cycle)) {
		mb_sink_write(r);
	} else if (mb->active && mb->drive) {
		mb_read(r);
	}
	if (fb->active && fb->drive)
		sop_fb_read(r);
	else if (fb->active)
		sop_fb_write(r);
	if (captures)
		sop_capture(r);
	sop_pointers(r, pc);

	/*
	 * Each node's status after the word: the load check over the
	 * status where the word loads, which mb_load() put in the status
	 * effect, then FLOAT-EXCEPTION, sticky, where a capture of FPEX
	 * under SIGNAL-FLOAT-EXCEPTION detects the condition (6.7). The
	 * outputs read it and the enables.
	 */
	note_class_read(r, SPRINT_CLASS_STATUS);
	note_class_read(r, SPRINT_CLASS_CONFIG);
	for (uint32_t n = r->first; n < r->end; n++) {
		uint32_t status_after = nodes->status[n];
		uint8_t detected = 0;

		if (loads) {
			status_after = *effect_value(r, status_effect, n);
			detected = sprint_detected(r->work->checks[n].set);
		}
		if (captures && capture_detects_fe(r, n)) {
			status_after |= SPRINT_STATUS_FLOAT_EXCEPTION;
			detected |= SPRINT_ARMED_FE;
		}
		if (status_effect != NO_EFFECT)
			*effect_value(r, status_effect, n) = status_after;
		raise_outputs(r, n, nodes->config[n], status_after, detected);
	}
}

/*
 * The readings the landed addresses of the range rest on, for a word
 * that uses them: sprint-bound-compare where some node's offset equalled
 * VP-SIZE, sprint-offset-source where one rests on that entry's readings
 * of the offset (sprint_form_address() and form_from_offset() set the
 * flags), and sprint-ras-cas-order where one landed over a register-7
 * write (commit_pipeline() in sprint.c sets the flag).
 */
static void
record_landing_readings(sprint_receive_t *r)
{
	uint8_t flags = 0;

	for (uint32_t n = r->first; n < r->end; n++)
		flags |= r->nodes->ras_cas_flags[n];
	if ((flags & SPRINT_IA_BOUND_EQUAL) != 0)
		record(r, CM2_INFERENCE_SPRINT_BOUND_COMPARE, CM2_ARRAY_NO_CHIP);
	if ((flags & SPRINT_IA_OFFSET_SOURCE) != 0)
		record(r, CM2_INFERENCE_SPRINT_OFFSET_SOURCE, CM2_ARRAY_NO_CHIP);
	if ((flags & SPRINT_RAS_CAS_OVER_WRITE) != 0)
		record(r, CM2_INFERENCE_SPRINT_RAS_CAS_ORDER, CM2_ARRAY_NO_CHIP);
}

/* --- ISOP ------------------------------------------------------------- */

/*
 * Note in the work's selected[] whether each node's SPRINT is selected:
 * the ISOP's EVEN-ODD bit equals configuration bit 11 [VAS87 p. 13].
 * Where the ISOP deselects some node the model follows the 1987 manual
 * (sprint-even-odd), recorded naming the first such node.
 */
static void
isop_select(sprint_receive_t *r)
{
	bool deselects = false;

	note_class_read(r, SPRINT_CLASS_CONFIG);
	for (uint32_t n = r->first; n < r->end; n++) {
		bool selected = sprint_isop_selects(r->cycle.u.isop.odd,
		    r->nodes->config[n]);

		r->work->selected[n] = selected;
		if (!selected && !deselects) {
			record(r, CM2_INFERENCE_SPRINT_EVEN_ODD, node_chip(n));
			deselects = true;
		}
	}
}

/*
 * The records an ISOP's fields decide for every node: unused bits, a
 * pointer control on the bypass by the offset read, an offset read of a
 * device the offset bus has no path from, and an ISOP in the word after
 * a SPRINT-RUG write. The memory-bus transfer's own are
 * isop_mb_transfer()'s. The chart describes SOPs only (6.1).
 */
static void
record_isop_fields(sprint_receive_t *r)
{
	const sprint_transfer_t *offset = &r->cycle.u.isop.offset;

	if (r->cycle.unused_set)
		record(r, CM2_INFERENCE_SPRINT_UNUSED_BITS_IGNORED,
		    CM2_ARRAY_NO_CHIP);
	if (offset->pc != SPRINT_PC_NOP && offset->device == SPRINT_DEV_BYPASS)
		record(r, CM2_INFERENCE_SPRINT_POINTERLESS_PC,
		    CM2_ARRAY_NO_CHIP);
	if (!sprint_float_bus_path(offset->device))
		record(r, CM2_INFERENCE_SPRINT_FB_NO_PATH, CM2_ARRAY_NO_CHIP);
	if (follows(r, SPRINT_LAST_RUG_WRITE))
		record(r, CM2_INFERENCE_SPRINT_TURNAROUND, CM2_ARRAY_NO_CHIP);
}

/*
 * An ISOP's memory-bus transfer and its pointer control, in the selected
 * nodes, which the caller has made the receive's scope; nodes out of
 * scope keep the status effect's values [VAS87 p. 13]:
 * - the transfer runs as an SOP's, except that an MB write of the status
 *   transposer checks the word but writes no slice, and a pointer
 *   control on it moves nothing (sprint-isop-status);
 * - for an MB read, a deselected SPRINT drives its bypass instead
 *   (sprint_drive_word()), which is read in the deselected scope;
 * - the pointer control moves its pointer once, unless the offset
 *   read's equal control does that in every node
 *   (sprint-pointer-once).
 * The records rest on the selected nodes: none where none is selected.
 */
static void
isop_mb_transfer(sprint_receive_t *r, uint32_t status_effect, uint8_t *facts)
{
	const sprint_transfer_t *mb = &r->cycle.u.isop.mb;
	int pointer = sprint_isop_transfer_pointer(mb);
	int offset_pointer = sprint_isop_transfer_pointer(
	    &r->cycle.u.isop.offset);
	bool occupied = scope_occupied(r);
	/* An MB write of the status transposer, or a pointer control on it. */
	bool touches_status = mb->active && mb->device == SPRINT_DEV_STATUS &&
	    (!mb->drive || mb->pc != SPRINT_PC_NOP);

	if (occupied && mb->pc != SPRINT_PC_NOP &&
	    (mb->device == SPRINT_DEV_BYPASS ||
	    mb->device == SPRINT_DEV_CONDITION))
		record(r, CM2_INFERENCE_SPRINT_POINTERLESS_PC,
		    CM2_ARRAY_NO_CHIP);
	if (occupied && touches_status)
		record(r, CM2_INFERENCE_SPRINT_ISOP_STATUS, CM2_ARRAY_NO_CHIP);

	if (sprint_loads_lanes(&r->cycle)) {
		mb_load(r, status_effect);
		if (occupied && is_transposer(mb->device))
			*facts |= (uint8_t)(SPRINT_LAST_MB_TA <<
			    transposer_index(mb->device));
		else if (occupied && mb->device == SPRINT_DEV_CONDITION)
			*facts |= SPRINT_LAST_MB_COND;
	} else if (sprint_mb_sink_write(&r->cycle)) {
		mb_sink_write(r);
	} else if (mb->active && mb->drive) {
		mb_read(r);
		r->scope = SPRINT_SCOPE_DESELECTED;
		read_device(r, SPRINT_DEV_BYPASS);
		r->scope = SPRINT_SCOPE_SELECTED;
	}

	if (pointer < 0)
		return;
	if (pointer == offset_pointer) {
		if (occupied)
			record(r, CM2_INFERENCE_SPRINT_POINTER_ONCE,
			    CM2_ARRAY_NO_CHIP);
		return;
	}
	if (mb->pc == SPRINT_PC_POST_ADD)
		note_class_read(r, SPRINT_CLASS_POINTER + (uint32_t)pointer);
	(void)add_effect(r, SPRINT_EFFECT_POINTER, (uint32_t)pointer, mb->pc);
}

/*
 * The offset read and its pointer control, in every node: the read
 * forms the next address from a device with a path
 * (sprint_float_bus_path()) [VAS87 p. 14], and the control moves its
 * pointer, the move an equal MB control shares (isop_mb_transfer()).
 */
static void
isop_offset(sprint_receive_t *r)
{
	const sprint_transfer_t *offset = &r->cycle.u.isop.offset;
	int pointer = sprint_isop_transfer_pointer(offset);

	if (sprint_float_bus_path(offset->device))
		form_from_offset(r, offset->device);
	if (pointer < 0)
		return;
	if (offset->pc == SPRINT_PC_POST_ADD)
		note_class_read(r, SPRINT_CLASS_POINTER + (uint32_t)pointer);
	(void)add_effect(r, SPRINT_EFFECT_POINTER, (uint32_t)pointer,
	    offset->pc);
}

/*
 * An ISOP at clock c (6.5). The array has reached memory at the rows the
 * rows hook gave from the RAS/CAS value landed by the end of c - 1. In
 * order:
 * 1. which nodes are selected;
 * 2. the records of the fields and of the landed address, which every
 *    node uses;
 * 3. the status, from every node's old status with no check;
 * 4. the memory-bus transfer and its pointer control, in the selected
 *    nodes alone, the receive's scope while it runs; it adds the load
 *    check of an MB write there;
 * 5. VP-ERROR where a selected node's landed address is flagged bad,
 *    whatever the enables [ARC61 tape 2, cm-optional
 *    diagnostics/sprint/f6100/indirect-address-tests.sbin4, the ISOP
 *    error test; VAS87 pp. 11, 13];
 * 6. the offset read and its pointer control, in every node; the status
 *    pointer never moves;
 * 7. the outputs, from the status after the word.
 */
static void
receive_isop(sprint_receive_t *r, uint8_t *facts)
{
	const sprint_nodes_view_t *nodes = r->nodes;
	uint32_t status_effect;

	/* 1. Selection. */
	isop_select(r);

	/* 2. What every node's part of the word rests on. */
	record_isop_fields(r);
	note_class_read(r, SPRINT_CLASS_RAS_CAS);
	record_landing_readings(r);
	*facts = SPRINT_LAST_SOP;

	/* 3. The status before any check. */
	note_class_read(r, SPRINT_CLASS_STATUS);
	status_effect = add_effect(r, SPRINT_EFFECT_STATUS,
	    SPRINT_STATUS_MERGE, SPRINT_PC_NOP);
	for (uint32_t n = r->first; n < r->end; n++) {
		r->work->checks[n].set = 0;
		r->work->checks[n].syndromes = 0;
		*effect_value(r, status_effect, n) = nodes->status[n];
	}

	/* 4. The memory-bus transfer, in the selected nodes. */
	r->scope = SPRINT_SCOPE_SELECTED;
	isop_mb_transfer(r, status_effect, facts);
	r->scope = SPRINT_SCOPE_ALL;

	/* 5. VP-ERROR from a bad landed address, in selected nodes. */
	for (uint32_t n = r->first; n < r->end; n++) {
		if (r->work->selected[n] &&
		    (nodes->ras_cas_flags[n] & SPRINT_IA_BAD) != 0) {
			*effect_value(r, status_effect, n) |=
			    SPRINT_STATUS_VP_ERROR;
			r->work->checks[n].set |= SPRINT_STATUS_VP_ERROR;
		}
	}

	/* 6. The next address and the offset's pointer. */
	isop_offset(r);

	/* 7. The outputs. */
	for (uint32_t n = r->first; n < r->end; n++)
		raise_outputs(r, n, nodes->config[n],
		    *effect_value(r, status_effect, n),
		    sprint_detected(r->work->checks[n].set));
}

/*
 * The word an FB read drives on the float bus in node n (6.3), from the
 * device's own word: the bypass instead for a transposer under
 * configuration bit 18 and a 0 condition bit at its pointer.
 */
static uint32_t
fb_bus_word(const sprint_receive_t *r, uint32_t n, sprint_device_t device,
    uint32_t device_own)
{
	const sprint_nodes_view_t *nodes = r->nodes;

	if (is_transposer(device) &&
	    (nodes->config[n] & SPRINT_CONFIG_FB_READ_COND) != 0 &&
	    !condition_bit(nodes, n, sprint_pointer(nodes->ptr, n,
	    transposer_index(device))))
		return (nodes->bypass[n]);
	return (device_own);
}

/*
 * The read a word drives onto the offset bus (6.5), or NULL: an SOP's
 * FB read, which drives the float bus too, or an ISOP's offset read,
 * which drives the offset bus alone, of a device with a path
 * (sprint_float_bus_path()).
 */
static const sprint_transfer_t *
offset_bus_read(const sprint_cycle_t *cycle)
{
	const sprint_transfer_t *read;

	switch (cycle->op) {
	case SPRINT_OP_SOP:
		read = &cycle->u.sop.fb;
		break;
	case SPRINT_OP_ISOP:
		read = &cycle->u.isop.offset;
		break;
	case SPRINT_OP_NOP:
	case SPRINT_OP_LBL:
	case SPRINT_OP_LBH:
	case SPRINT_OP_RUG:
	default:			/* 6 and 7 stop at decode */
		return (NULL);
	}
	if (!read->active || !read->drive ||
	    !sprint_float_bus_path(read->device))
		return (NULL);
	return (read);
}

/*
 * The buses of the word (6.5, 6.6). The offset bus first: the read that
 * drives it, if any, puts its device's word in the work's offset_word,
 * gathered once for form_from_offset() and the float bus. Then the
 * float bus: who drives it, then each node's word where something reads
 * it, the FPU on a machine with FPUs or SPRINT's FB write. An SOP's FB
 * read drives its device's word; the FPU drives its store's word; with
 * neither, the bus reads all ones; with both, SPRINT's word
 * (float-bus-conflict, recorded by the bus's readers).
 */
void
sprint_float_bus(sprint_receive_t *r)
{
	const sprint_transfer_t *offset_read = offset_bus_read(&r->cycle);
	const sprint_transfer_t *fb = &r->cycle.u.sop.fb;
	uint32_t *bus = r->work->float_bus;
	bool sop = r->cycle.op == SPRINT_OP_SOP && fb->active;
	bool sprint_drives = sop && offset_read != NULL;
	bool bus_read = r->config->fpu != CM2_FPU_NONE || (sop && !fb->drive);

	if (sprint_drives)
		r->float_source = r->fpu_drives ? FPU_BUS_CONFLICT :
		    FPU_BUS_SPRINT;
	else if (r->fpu_drives)
		r->float_source = FPU_BUS_FPU;
	else
		r->float_source = FPU_BUS_UNDRIVEN;

	if (offset_read != NULL) {
		for (uint32_t n = r->first; n < r->end; n++)
			r->work->offset_word[n] = device_word(r->nodes, n,
			    offset_read->device);
	}
	if (!bus_read)
		return;
	switch (r->float_source) {
	case FPU_BUS_SPRINT:
	case FPU_BUS_CONFLICT:
		for (uint32_t n = r->first; n < r->end; n++)
			bus[n] = fb_bus_word(r, n, fb->device,
			    r->work->offset_word[n]);
		break;
	case FPU_BUS_FPU:
		for (uint32_t n = r->first; n < r->end; n++)
			bus[n] = r->work->fpu_drive[n];
		break;
	case FPU_BUS_UNDRIVEN:
		for (uint32_t n = r->first; n < r->end; n++)
			bus[n] = FLOAT_BUS_UNDRIVEN;
		break;
	}
}

/* --- SPRINT-RUG write ----------------------------------------------- */

/* What a SPRINT-RUG write stores in node n: bypass bits under the mask. */
static uint32_t
rug_value(const sprint_receive_t *r, uint32_t n)
{
	return (r->nodes->bypass[n] & sprint_write_mask(r->config->version,
	    r->cycle.u.rug.reg));
}

/*
 * The records a SPRINT-RUG write's fields decide, and its read of the
 * bypass: unused bits; a register-4 write in the word after an SOP or
 * ISOP; the halves of the bypass its mask takes.
 */
static void
record_rug_write(sprint_receive_t *r)
{
	if (r->cycle.unused_set)
		record(r, CM2_INFERENCE_SPRINT_UNUSED_BITS_IGNORED,
		    CM2_ARRAY_NO_CHIP);
	if (r->cycle.u.rug.reg == 4 && follows(r, SPRINT_LAST_SOP))
		record(r, CM2_INFERENCE_SPRINT_TURNAROUND, CM2_ARRAY_NO_CHIP);
	note_class_read(r, SPRINT_CLASS_BYPASS_LOW);
	if ((sprint_write_mask(r->config->version, r->cycle.u.rug.reg) >>
	    16) != 0)
		note_class_read(r, SPRINT_CLASS_BYPASS_HIGH);
}

/*
 * A register-4 value that sets a test mode or the reserved memory size
 * stops, naming the register, in each node where it would land.
 */
static void
stop_on_config(sprint_receive_t *r)
{
	for (uint32_t n = r->first; n < r->end; n++) {
		uint32_t value = rug_value(r, n);

		if ((value & (SPRINT_CONFIG_FUNCTIONAL_TEST |
		    SPRINT_CONFIG_PARAMETRIC_TEST)) != 0 ||
		    (value & SPRINT_CONFIG_MEMORY_MASK) >>
		    SPRINT_CONFIG_MEMORY_SHIFT == SPRINT_CONFIG_MEMORY_RESERVED)
			array_raise(r->step, r->action,
			    ARRAY_STOP_PART_UNMODELED, node_chip(n));
	}
}

/*
 * With MB-ENABLE the bypass latches each node's memory word, checked as
 * an MB write's (sprint-load-check); the work's checks take each node's,
 * for the status and the outputs.
 */
static void
rug_load_bypass(sprint_receive_t *r)
{
	uint32_t k = add_effect(r, SPRINT_EFFECT_BYPASS, SPRINT_BYPASS_WHOLE,
	    SPRINT_PC_NOP);
	bool reading = false;

	read_words(r);
	for (uint32_t n = r->first; n < r->end; n++) {
		sprint_lane_check_t *check = &r->work->checks[n];

		*effect_value(r, k, n) = load_word(r, n, check);
		if (check->set != 0 && !reading) {
			record(r, CM2_INFERENCE_SPRINT_LOAD_CHECK,
			    node_chip(n));
			reading = true;
		}
	}
}

/* Any register but 3, the status itself, takes the written value. */
static void
rug_register(sprint_receive_t *r)
{
	uint32_t k = add_effect(r, SPRINT_EFFECT_REGISTER, r->cycle.u.rug.reg,
	    SPRINT_PC_NOP);

	for (uint32_t n = r->first; n < r->end; n++)
		*effect_value(r, k, n) = rug_value(r, n);
}

/*
 * The status a SPRINT-RUG write leaves, made once: a register-3 write
 * replaces it with the written value, any other keeps it, and under
 * MB-ENABLE the load check's flags land over either. A nonzero write of
 * register 3 records sprint-status-write.
 */
static uint32_t
rug_status(sprint_receive_t *r)
{
	bool replace = r->cycle.u.rug.reg == 3;
	bool checked = r->cycle.u.rug.mb_enable;
	bool nonzero = false;
	uint32_t k;

	if (!replace)
		note_class_read(r, SPRINT_CLASS_STATUS);
	k = add_effect(r, SPRINT_EFFECT_STATUS, replace ?
	    SPRINT_STATUS_REPLACE : SPRINT_STATUS_MERGE, SPRINT_PC_NOP);
	for (uint32_t n = r->first; n < r->end; n++) {
		uint32_t status = replace ? rug_value(r, n) :
		    r->nodes->status[n];

		if (replace && status != 0)
			nonzero = true;
		if (checked)
			status = checked_status(status, &r->work->checks[n]);
		*effect_value(r, k, n) = status;
	}
	if (nonzero)
		record(r, CM2_INFERENCE_SPRINT_STATUS_WRITE, CM2_ARRAY_NO_CHIP);
	return (k);
}

/*
 * The error output of a SPRINT-RUG write: only an MB-ENABLE load can
 * detect a condition, under the enables as they stand after the word,
 * which a register-4 write sets.
 */
static void
rug_outputs(sprint_receive_t *r, uint32_t status_effect)
{
	bool config_written = r->cycle.u.rug.reg == 4;

	if (!r->cycle.u.rug.mb_enable)
		return;
	if (!config_written)
		note_class_read(r, SPRINT_CLASS_CONFIG);
	for (uint32_t n = r->first; n < r->end; n++)
		raise_outputs(r, n, config_written ? rug_value(r, n) :
		    r->nodes->config[n], *effect_value(r, status_effect, n),
		    sprint_detected(r->work->checks[n].set));
}

/*
 * A SPRINT-RUG write: register reg takes bypass bits 19:0 under its
 * write mask; with MB-ENABLE the bypass latches the memory word in the
 * same word. Each step below is one of the word's effects or checks, in
 * the order their inputs need: the load before the status it merges
 * into, the status before the outputs that read it.
 */
static void
receive_rug_write(sprint_receive_t *r, uint8_t *facts)
{
	uint32_t reg = r->cycle.u.rug.reg;
	bool mb_enable = r->cycle.u.rug.mb_enable;
	uint32_t status_effect = NO_EFFECT;

	*facts = SPRINT_LAST_RUG_WRITE;
	record_rug_write(r);
	if (reg == 4)
		stop_on_config(r);
	if (mb_enable)
		rug_load_bypass(r);
	if (reg != 3)
		rug_register(r);
	if (reg == 3 || mb_enable)
		status_effect = rug_status(r);
	rug_outputs(r, status_effect);
}

/* --- SPRINT-RUG read, LBL and LBH ------------------------------------- */

/*
 * A SPRINT-RUG read: the bypass takes the register's value, bits 31:20
 * cleared (sprint-rug-read-high); with MB-ENABLE SPRINT also drives the
 * old bypass onto the memory lanes, which the drive hook does. A read of
 * register 7 hands on the landed address, so it records the readings the
 * address was formed under.
 */
static void
receive_rug_read(sprint_receive_t *r)
{
	uint32_t reg = r->cycle.u.rug.reg;
	bool high = false;
	uint32_t k;
	int class;

	if (r->cycle.unused_set)
		record(r, CM2_INFERENCE_SPRINT_UNUSED_BITS_IGNORED,
		    CM2_ARRAY_NO_CHIP);
	if (reg == 4)
		record(r, CM2_INFERENCE_SPRINT_SERIAL_NUMBER,
		    CM2_ARRAY_NO_CHIP);
	if (reg == 5 && r->config->version == CM2_SPRINT_VERSION_1)
		record(r, CM2_INFERENCE_SPRINT_VERSION_1, CM2_ARRAY_NO_CHIP);
	if (reg == 8 || reg == 9)
		record(r, CM2_INFERENCE_SPRINT_FB_REGISTERS,
		    CM2_ARRAY_NO_CHIP);
	if (reg == SPRINT_REG_RAS_CAS)
		record_landing_readings(r);
	class = sprint_register_class(reg);
	if (class >= 0) {
		note_class_read(r, (uint32_t)class);
	} else {
		for (uint32_t d = 0; d < sprint_transposers(r->config->version);
		    d++)
			note_class_read(r, SPRINT_CLASS_POINTER + d);
	}
	if (r->cycle.u.rug.mb_enable) {
		record(r, CM2_INFERENCE_SPRINT_CHECK_BITS, CM2_ARRAY_NO_CHIP);
		note_class_read(r, SPRINT_CLASS_BYPASS_LOW);
		note_class_read(r, SPRINT_CLASS_BYPASS_HIGH);
	}

	k = add_effect(r, SPRINT_EFFECT_BYPASS, SPRINT_BYPASS_WHOLE,
	    SPRINT_PC_NOP);
	for (uint32_t n = r->first; n < r->end; n++) {
		*effect_value(r, k, n) = register_value(r, n, reg);
		if (!high &&
		    (r->nodes->bypass[n] & UINT32_C(0xfff00000)) != 0) {
			record(r, CM2_INFERENCE_SPRINT_RUG_READ_HIGH,
			    node_chip(n));
			high = true;
		}
	}
}

/* LBL and LBH load the bypass's low or high half from INSTR<15:0>. */
static void
receive_load_bypass(sprint_receive_t *r)
{
	bool high = r->cycle.op == SPRINT_OP_LBH;
	uint32_t data = r->cycle.u.data;
	uint32_t k = add_effect(r, SPRINT_EFFECT_BYPASS, high ?
	    SPRINT_BYPASS_HIGH : SPRINT_BYPASS_LOW, SPRINT_PC_NOP);

	for (uint32_t n = r->first; n < r->end; n++)
		*effect_value(r, k, n) = high ?
		    (r->nodes->bypass[n] & UINT32_C(0x0000ffff)) | data << 16 :
		    (r->nodes->bypass[n] & UINT32_C(0xffff0000)) | data;
}

/* --- The word --------------------------------------------------------- */

void
sprint_receive_word(sprint_receive_t *r, uint8_t *facts)
{
	*facts = 0;
	switch (r->cycle.op) {
	case SPRINT_OP_SOP:
		receive_sop(r, facts);
		return;
	case SPRINT_OP_RUG:
		if (r->cycle.u.rug.read)
			receive_rug_read(r);
		else
			receive_rug_write(r, facts);
		return;
	case SPRINT_OP_LBL:
	case SPRINT_OP_LBH:
		receive_load_bypass(r);
		return;
	case SPRINT_OP_ISOP:
		receive_isop(r, facts);
		return;
	case SPRINT_OP_NOP:
		return;
	default:
		break;
	}
	array_fail(r->step, "sprint: operation %d reached the receive",
	    (int)r->cycle.op);
}

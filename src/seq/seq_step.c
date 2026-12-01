/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * One core's slot: seq_compute(), the pure function from committed state,
 * the decoded word and the slot's array samples to a delta of the core's
 * registers and an effects record of everything else.
 *
 * The board is a pipeline of registers around standard parts: the
 * pipeline register holds the word, the 2910 picks the next address, the
 * 2901 slices compute, and registered PALs capture what leaves the board
 * at the edge that ends the cycle [companion 2.5]. The computation follows
 * that structure. It copies the committed core into the delta and then
 * runs one helper per functional unit, in the order in which the board's
 * values become available within a cycle: faults, same-word conflicts,
 * the end of a CONTINUE's release, trap substitution, D bus, ALU, Y bus,
 * condition, branch-address bus, next address, Y destination, MADDR,
 * encoded controls, holding register, scratch RAM, performance monitor,
 * trap decision, error latches, pipeline, formation and lines. Every
 * helper reads committed state, the memories, the samples or a value an
 * earlier helper computed, and writes only the delta, the effects record
 * and the slot's working values.
 *
 * A word whose execution no source describes raises a modeled stop: the
 * helper that finds it fills the effects record with the stop alone and
 * the computation ends, so a stopping slot carries nothing to commit.
 * The helper also writes the stop's message, but only into a text sink
 * the caller supplies: seq_compute() passes none, so a slot that stops
 * formats nothing, and the scheduler reruns the one stopping core's
 * computation through seq_compute_stop() to write the message of the
 * stop it raises. No stop and no FIFO effect depends on a sample: each
 * reads only the word, committed state, the memories and the
 * configuration, so the decision pass, which computes with every sample
 * absent, decides them as the sampling pass does.
 *
 * Every effect outside the core's registers leaves through the effects
 * record, and each kind of effect sets its SEQ_FX_ bit in the one
 * seq_effects_ helper that produces it (invariant S3). Every reading the
 * execution rests on is a bit of the section record's seq_marks, set
 * where the reading is applied; the array records the marks when it
 * executes the bundle, and the sequencer records nothing itself.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <strings.h>

#include <cm2/bundle_gen.h>

#include "core/internal.h"
#include "seq/microword.h"
#include "seq/microword_form_gen.h"
#include "seq/seq.h"
#include "seq/seq_units.h"

#define MASK_6		UINT32_C(0x3f)
#define MASK_10		UINT32_C(0x3ff)
#define MASK_13		UINT32_C(0x1fff)
#define MASK_16		UINT32_C(0xffff)
#define MASK_20		UINT32_C(0xfffff)
#define MASK_40		((UINT64_C(1) << 40) - 1)
#define LOW_WORD	UINT64_C(0xffffffff)
#define PM_HIGH_SHIFT	32
#define PM_HIGH_BITS	UINT32_C(0xff)
#define BANK_SHIFT	16
#define BANK_TRAP	3	/* UA<17:16> on a trap [companion 2.4, 4.7] */
#define MAX_SLOTS_RUNNING	3

/* D-bus source 2: the head word's bits 31:20 in bits 11:0. */
#define IFIFO_UPPER_SHIFT	20
#define IFIFO_UPPER_BITS	UINT32_C(0xfff)
/*
 * D-bus source 4's layout: chip select in bits 12:0, I/O select bits 1:0
 * in bits 14:13, and the CLK-CNTL, REF-CNTL and SYNC-CNTL that time the
 * slot in bits 29:26, 30 and 31 (reading seq-dbus-layouts) [rev-4-uwdefs,
 * DBUS SRC SEL; DEF5 p. 6].
 */
#define CHIP_SEL_IO_SHIFT	13
#define CHIP_SEL_IO_BITS	UINT32_C(3)
#define CHIP_SEL_CLK_SHIFT	26
#define CHIP_SEL_REF_SHIFT	30
#define CHIP_SEL_SYNC_SHIFT	31
/*
 * D-bus source 12's layout: the latched FP static field in bits 25:6 and
 * the OP field of the bundle the array executes in this slot in bits 5:0
 * (reading seq-dbus-layouts) [companion 3.12].
 */
#define OP_STATIC_SHIFT		6
#define TIME_SHARE_BITS		UINT32_C(7)
#define TIME_SHARE_SUSPEND	4

/* The working values of one core's slot; see the file comment. */
typedef struct slot {
	/* The inputs, all read only. */
	const seq_environment_view_t	*env;
	const seq_memories_view_t	*mem;
	const seq_core_t		*core;		/* committed */
	const microword_t		*w;
	bool				 own_idle;	/* the word sends nothing */
	const seq_samples_t		*samples;
	uint32_t			 index;		/* the core's number */
	uint32_t			 address;	/* 18-bit, executing */
	cm2_seq_lines_t			 lines;		/* committed lines */
	seq_nexus_in_t			 nexus;		/* the group's lines */

	/* The outputs. */
	seq_delta_t			*delta;
	seq_core_t			*next;		/* &delta->next */
	seq_effects_t			*fx;
	microword_datapath_t		 view;		/* for formation */
	char				*stop_text;	/* a stop's, or NULL */
	size_t				 stop_text_size;

	/* Values one unit hands to the next. */
	seq_alu_out_t			 alu;
	uint32_t			 ucsr1_found;	/* UCSR1 bits to latch */
	uint32_t			 dbus;
	uint32_t			 ybus;
	uint32_t			 branch_bus;	/* the 2910's D */
	uint32_t			 ififo_count;	/* chips after */
	uint32_t			 ofifo_count;	/* chips after */
	uint8_t				 seq_i;		/* after the trap */
	uint8_t				 br_bus_src_sel;	/* after the trap */
	bool				 trapped;	/* a trap is taken */
	bool				 trap_disables;	/* it is 0 or 3 */
	bool				 parity_error;	/* even parity */
	bool				 forced_trap;	/* FORCE-TRAP */
	bool				 test_passes;	/* the branch test */
} slot_t;

/* The reset word: every field 0, no faults. */
static const microword_t	reset_word;

static void	seq_effects_bundle(seq_effects_t *fx);
static void	seq_effects_ififo_pop(seq_effects_t *fx);
static void	seq_effects_ififo_refill(seq_effects_t *fx);
static void	seq_effects_ofifo_push(seq_effects_t *fx, uint32_t word,
		    bool parity_ok, uint8_t quarter);
static void	seq_effects_scratch_write(seq_effects_t *fx, uint32_t address,
		    uint32_t data);
static void	seq_effects_sample(seq_effects_t *fx);
static void	seq_effects_trap(seq_effects_t *fx);
static void	seq_effects_error_latch(seq_effects_t *fx);
static void	seq_effects_hold(seq_effects_t *fx);
static void	seq_effects_macro(seq_effects_t *fx, uint16_t code);
static void	seq_effects_lines(seq_effects_t *fx,
		    const cm2_seq_lines_t *after, const cm2_seq_lines_t *before);

static void	slot_begin(slot_t *slot, const seq_environment_view_t *env,
		    uint32_t core, const seq_memories_view_t *mem,
		    const microword_t *w, const seq_samples_t *samples,
		    seq_delta_t *delta, seq_effects_t *fx);
static void	compute(const seq_environment_view_t *env, uint32_t core,
		    const seq_memories_view_t *mem, const microword_t *w,
		    bool own_idle, const seq_samples_t *samples,
		    seq_delta_t *delta, seq_effects_t *fx, char *stop_text,
		    size_t stop_text_size);
static void	raise_stop(slot_t *slot, cm2_seq_stop_reason_t reason,
		    const char *format, ...) CM2_PRINTFLIKE(3, 4);
static void	mark(slot_t *slot, uint32_t marks);
static uint8_t	group_of(const seq_environment_view_t *env, uint32_t core);
static void	form_nexus_in(slot_t *slot);
static bool	global_sample_taken(const slot_t *slot, uint32_t member);

static void	execute_reset_word(slot_t *slot);
static bool	check_faults(slot_t *slot);
static bool	check_diagnostic_mode(slot_t *slot);
static bool	check_conflicts(slot_t *slot);
static void	end_breakpoint_release(slot_t *slot);
static void	substitute_trap(slot_t *slot);
static bool	drive_dbus(slot_t *slot);
static void	run_alu(slot_t *slot);
static void	drive_ybus(slot_t *slot);
static void	mark_ififo_read(slot_t *slot);
static bool	test_condition(slot_t *slot);
static void	drive_branch_bus(slot_t *slot);
static bool	sequence_next_address(slot_t *slot);
static void	note_macroinstruction(slot_t *slot,
		    seq_next_source_t source);
static bool	uses_literal_path(const slot_t *slot);
static uint8_t	next_bank(const slot_t *slot, seq_next_source_t source);
static void	note_next_address(slot_t *slot, const seq_2910_out_t *out);
static void	check_breakpoint_hold(slot_t *slot, uint16_t address);
static void	load_y_destination(slot_t *slot);
static void	load_output_fifo(slot_t *slot);
static void	push_output_word(slot_t *slot, uint32_t word);
static void	push_to_full_output_fifo(slot_t *slot, uint32_t word,
		    bool parity_ok, uint8_t quarter);
static bool	load_maddr(slot_t *slot);
static void	apply_enc_fld_a(slot_t *slot);
static void	step_scratch_counter(slot_t *slot, bool up);
static void	apply_enc_fld_b(slot_t *slot);
static void	use_returned_global(slot_t *slot);
static void	move_holding_register(slot_t *slot);
static void	write_scratch(slot_t *slot);
static void	set_performance_monitor(slot_t *slot);
static void	decide_trap(slot_t *slot);
static void	latch_errors(slot_t *slot);
static void	advance_pipeline(slot_t *slot, uint8_t op);
static void	fill_datapath_view(slot_t *slot);
static void	finish_slot(slot_t *slot, const microword_t *formed);

static bool	instruction_tests(uint8_t instruction);
static uint8_t	page_mode_after(const seq_core_t *core, const microword_t *w);
static bool	new_page_signal(uint8_t page_mode, bool rows_differ);
static uint32_t	swap_halves(uint32_t value);
static uint32_t	scratch_mask(const seq_memories_view_t *mem);

void
seq_compute(const seq_environment_view_t *env, uint32_t core,
    const seq_memories_view_t *mem, const microword_t *w, bool own_idle,
    const seq_samples_t *samples, seq_delta_t *delta, seq_effects_t *fx)
{
	compute(env, core, mem, w, own_idle, samples, delta, fx, NULL, 0);
}

void
seq_compute_stop(const seq_environment_view_t *env, uint32_t core,
    const seq_memories_view_t *mem, const microword_t *w, bool own_idle,
    const seq_samples_t *samples, seq_delta_t *delta, seq_effects_t *fx,
    char *text, size_t size)
{
	if (text == NULL || size == 0)
		cm2_fatal("a stop's message without room for it");
	text[0] = '\0';
	compute(env, core, mem, w, own_idle, samples, delta, fx, text, size);
}

/*
 * One core's slot, for seq_compute() and seq_compute_stop(): a stop's
 * raise_stop() also writes its message into stop_text, a buffer of
 * stop_text_size bytes, when stop_text is not NULL.
 */
static void
compute(const seq_environment_view_t *env, uint32_t core,
    const seq_memories_view_t *mem, const microword_t *w, bool own_idle,
    const seq_samples_t *samples, seq_delta_t *delta, seq_effects_t *fx,
    char *stop_text, size_t stop_text_size)
{
	slot_t slot;

	if (core >= CM2_ARRAY_MAX_SECTIONS)
		cm2_fatal("sequencer %u out of range", (unsigned int)core);
	if (env->core[core].reset_word_next)
		w = &reset_word;
	slot_begin(&slot, env, core, mem, w, samples, delta, fx);
	slot.own_idle = own_idle;
	slot.stop_text = stop_text;
	slot.stop_text_size = stop_text_size;

	if (slot.core->reset_word_next) {
		/* The reset word has no faults; its own record is idle. */
		slot.own_idle = true;
		if (!check_diagnostic_mode(&slot))
			return;
		execute_reset_word(&slot);
		finish_slot(&slot, &reset_word);
		return;
	}

	if (!check_faults(&slot))
		return;
	if (!check_conflicts(&slot))
		return;
	end_breakpoint_release(&slot);
	substitute_trap(&slot);
	if (!drive_dbus(&slot))
		return;
	run_alu(&slot);
	drive_ybus(&slot);
	mark_ififo_read(&slot);
	if (!test_condition(&slot))
		return;
	drive_branch_bus(&slot);
	if (!sequence_next_address(&slot))
		return;
	load_y_destination(&slot);
	if (!load_maddr(&slot))
		return;
	apply_enc_fld_a(&slot);
	apply_enc_fld_b(&slot);
	move_holding_register(&slot);
	write_scratch(&slot);
	set_performance_monitor(&slot);
	decide_trap(&slot);
	latch_errors(&slot);
	advance_pipeline(&slot, w->op);
	fill_datapath_view(&slot);
	finish_slot(&slot, w);
}

uint32_t
seq_samples_needed(const seq_environment_view_t *env, uint32_t core,
    const microword_t *w)
{
	uint32_t needed = 0;

	if (core >= CM2_ARRAY_MAX_SECTIONS)
		cm2_fatal("sequencer %u out of range", (unsigned int)core);
	if (env->core[core].reset_word_next || !microword_defined(w))
		return (0);

	if (w->dbus_src_sel == MICROWORD_DBUS_SRC_SEL_RDATA ||
	    w->dbus_src_sel == MICROWORD_DBUS_SRC_SEL_RDATA_SWAP)
		needed |= SEQ_SAMPLE_READ_DATA;
	if (w->enc_fld_a == MICROWORD_ENC_FLD_A_SAVE_GLOBAL ||
	    w->enc_fld_b == MICROWORD_ENC_FLD_B_SHIFT)
		needed |= SEQ_SAMPLE_GLOBAL;
	return (needed);
}

uint8_t
seq_global_sample_cores(const seq_environment_view_t *env, uint32_t core)
{
	uint8_t group, members = 0;

	if (core >= CM2_ARRAY_MAX_SECTIONS)
		cm2_fatal("sequencer %u out of range", (unsigned int)core);
	group = group_of(env, core);

	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if ((group & (1u << x)) != 0 && !env->core[x].global_from_sr)
			members |= (uint8_t)(1u << x);
	}
	return (members);
}

/*
 * The performance monitor counts, in its sticky mode, the events the cost
 * model reports for each slot: LS edges in real-time mode, slots in cycle
 * mode, the section's page faults in page-fault mode, refreshes in
 * refresh mode; and the one-slot count (pm_next) counts one more slot,
 * or the slot's page fault [rev-4-uwdefs, PERF MON; manual 9.4; reading
 * seq-pm-model]. The count is 40 bits; unsigned arithmetic wraps modulo
 * 2^64, a multiple of 2^40, so masking the sum gives the count modulo
 * 2^40.
 */
uint64_t
seq_pm_advance(const seq_core_t *core, const cm2_timing_events_t *events,
    uint32_t section)
{
	uint64_t count = core->pm_count;

	if (section >= CM2_ARRAY_MAX_SECTIONS)
		cm2_fatal("section %u out of range", (unsigned int)section);
	if (core->pm_next != SEQ_PM_NEXT_NONE && events->slots > 1)
		cm2_fatal("a one-slot monitor count over %llu slots",
		    (unsigned long long)events->slots);

	switch (core->pm_mode) {
	case SEQ_PM_NONE:
		break;
	case SEQ_PM_REAL_TIME:
		count += events->ls_edges;
		break;
	case SEQ_PM_CYCLES:
		count += events->slots;
		break;
	case SEQ_PM_PAGE_FAULTS:
		count += events->page_faults[section];
		break;
	case SEQ_PM_REFRESHES:
		count += events->refreshes;
		break;
	default:
		cm2_fatal("monitor mode %d out of range", (int)core->pm_mode);
	}
	switch (core->pm_next) {
	case SEQ_PM_NEXT_NONE:
		break;
	case SEQ_PM_NEXT_SLOT:
		count += events->slots;
		break;
	case SEQ_PM_NEXT_FAULT:
		count += events->page_faults[section];
		break;
	default:
		cm2_fatal("one-slot monitor count %d out of range",
		    (int)core->pm_next);
	}
	return (count & MASK_40);
}

/*
 * The effects. Each sets its SEQ_FX_ bit and fills the record's members
 * for it; nothing else sets the bits.
 */
static void
seq_effects_bundle(seq_effects_t *fx)
{
	fx->kinds |= SEQ_FX_BUNDLE;
}

static void
seq_effects_ififo_pop(seq_effects_t *fx)
{
	fx->kinds |= SEQ_FX_IFIFO_POP;
}

static void
seq_effects_ififo_refill(seq_effects_t *fx)
{
	fx->kinds |= SEQ_FX_IFIFO_REFILL;
}

static void
seq_effects_ofifo_push(seq_effects_t *fx, uint32_t word, bool parity_ok,
    uint8_t quarter)
{
	fx->kinds |= SEQ_FX_OFIFO_PUSH;
	fx->ofifo_word = word;
	fx->ofifo_parity_ok = parity_ok;
	fx->ofifo_quarter = quarter;
}

static void
seq_effects_scratch_write(seq_effects_t *fx, uint32_t address, uint32_t data)
{
	fx->kinds |= SEQ_FX_SCRATCH_WRITE;
	fx->scratch_address = address;
	fx->scratch_word.data = data;
	fx->scratch_word.parity_ok = true;
}

static void
seq_effects_sample(seq_effects_t *fx)
{
	fx->kinds |= SEQ_FX_SAMPLE;
}

static void
seq_effects_trap(seq_effects_t *fx)
{
	fx->kinds |= SEQ_FX_TRAP;
}

static void
seq_effects_error_latch(seq_effects_t *fx)
{
	fx->kinds |= SEQ_FX_ERROR_LATCH;
}

static void
seq_effects_hold(seq_effects_t *fx)
{
	fx->kinds |= SEQ_FX_HOLD;
}

static void
seq_effects_macro(seq_effects_t *fx, uint16_t code)
{
	fx->kinds |= SEQ_FX_MACRO;
	fx->macro_code = code;
}

static void
seq_effects_lines(seq_effects_t *fx, const cm2_seq_lines_t *after,
    const cm2_seq_lines_t *before)
{
	fx->lines = *after;
	if (!seq_lines_equal(after, before))
		fx->kinds |= SEQ_FX_LINES;
}

/*
 * Prepare the slot: the delta starts as a copy of the committed core and
 * the effects record empty, both zeroed first so that equal inputs give
 * byte-identical outputs, padding included. The committed lines and the
 * lines the Nexus returns to the core's group are formed here, from the
 * environment and the samples.
 */
static void
slot_begin(slot_t *slot, const seq_environment_view_t *env, uint32_t core,
    const seq_memories_view_t *mem, const microword_t *w,
    const seq_samples_t *samples, seq_delta_t *delta, seq_effects_t *fx)
{
	if (!seq_core_running(&env->core[core]))
		cm2_fatal("sequencer %u computes a slot while not running",
		    (unsigned int)core);

	bzero(slot, sizeof(*slot));
	slot->env = env;
	slot->mem = mem;
	slot->core = &env->core[core];
	slot->w = w;
	slot->samples = samples;
	slot->index = core;
	slot->address = ((uint32_t)slot->core->bank << BANK_SHIFT) |
	    slot->core->next_address;
	slot->delta = delta;
	slot->next = &delta->next;
	slot->fx = fx;

	bzero(delta, sizeof(*delta));
	delta->next = *slot->core;
	bzero(fx, sizeof(*fx));

	slot->ififo_count = seq_fifo_count(mem->ififo);
	slot->ofifo_count = seq_ofifo_count(mem->ofifo);
	seq_lines_form(slot->core, slot->ififo_count, slot->ofifo_count,
	    &slot->lines);
	form_nexus_in(slot);
	if (samples->taken != 0)
		seq_effects_sample(fx);
}

/*
 * End the slot with a modeled stop: the delta returns to the committed
 * core and the effects record holds the stop alone. The stop names the
 * executing address and its raw word; the scheduler fills in the slot's
 * cycle. The one-line message is formatted only when the slot carries a
 * text sink, so a computation that stops on the scheduler's normal path
 * formats nothing.
 */
static void
raise_stop(slot_t *slot, cm2_seq_stop_reason_t reason, const char *format,
    ...)
{
	seq_effects_t *fx = slot->fx;
	va_list ap;

	bzero(slot->delta, sizeof(*slot->delta));
	slot->delta->next = *slot->core;
	bzero(fx, sizeof(*fx));

	fx->kinds = SEQ_FX_STOP;
	fx->stop.word = slot->mem->raw[slot->core->next_address];
	fx->stop.address = slot->address;
	fx->stop.core = slot->index;
	fx->stop.host = -1;
	fx->stop.reason = reason;
	if (slot->stop_text == NULL)
		return;
	va_start(ap, format);
	(void)vsnprintf(slot->stop_text, slot->stop_text_size, format, ap);
	va_end(ap);
}

static void
mark(slot_t *slot, uint32_t marks)
{
	slot->view.seq_marks |= marks;
}

/* Core's group by the route; it always holds the core itself. */
static uint8_t
group_of(const seq_environment_view_t *env, uint32_t core)
{
	uint32_t all = (1u << CM2_ARRAY_MAX_SECTIONS) - 1;

	return ((uint8_t)((env->route->group[core] | (1u << core)) & all));
}

/*
 * The lines the Nexus returns to the core's group (design-partitions.md
 * 5.3). NEXUS ERROR is the OR of the members' composite errors committed
 * before the slot. The returned global is the OR of the members' global
 * outputs: bit 0 of a member's shift register when its source latch
 * selects the shift register, and otherwise the OR of its section's two
 * global lines, sampled in this slot (readings seq-global-path and
 * nexus-signal-path) [manual 7.6]. A member that does not run still sends
 * its output; global_halted says that only such members set the OR.
 */
static void
form_nexus_in(slot_t *slot)
{
	const seq_core_t *cores = slot->env->core;
	uint8_t group = group_of(slot->env, slot->index);
	bool running_output = false, halted_output = false;

	slot->nexus.error = seq_group_error(cores, group,
	    &slot->nexus.error_differs);

	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		bool output;

		if ((group & (1u << x)) == 0)
			continue;
		if (cores[x].global_from_sr)
			output = (cores[x].sr & 1u) != 0;
		else
			output = global_sample_taken(slot, x);
		if (seq_core_running(&cores[x]))
			running_output = running_output || output;
		else
			halted_output = halted_output || output;
	}
	slot->nexus.global = running_output || halted_output;
	slot->nexus.global_halted = halted_output && !running_output;
}

/* Member's sampled global lines, ORed; 0 while the slot took no sample. */
static bool
global_sample_taken(const slot_t *slot, uint32_t member)
{
	if ((slot->samples->taken & SEQ_SAMPLE_GLOBAL) == 0)
		return (false);
	return ((slot->samples->global_lines[member] & 3u) != 0);
}

/*
 * The reset word, the pipeline register as reset leaves it. Reset clears
 * the registers of SEQ-I and BR-BUS-SRC-SEL, the encoded controls, the
 * loads and writes, OP, the timing codes and BREAKPOINT [companion 4.8],
 * so the word is a JZ, which goes to 0 and empties the stack [IDT410
 * p. 6], with the trap logic passing it with no trap pending (reading
 * seq-start-at-zero). Choosing address 0 is a transfer like any other, so
 * a breakpoint there holds the core.
 *
 * What the reset word does like every slot: the holding register refills
 * (it pops nothing, its ENC-FLD-A being 0), the trap logic decides (reset
 * has cleared the trap enable, and the word forces no trap, so only a
 * host request can be decided), the section's sampled error lines latch
 * (RESET ERROR holding them clear as in any slot), and OP and
 * slots_running advance.
 *
 * What it deliberately does not do, and why: it takes no parity check,
 * since reset clears VAL UW PE [companion 4.8]; it loads no register from
 * the Y bus or MADDR, writes no scratch word and moves no output word,
 * all of whose fields reset clears. The registers of BR-CNTL, the
 * literal, PERF-MON and the ALU fields have no clear [companion 4.8], and
 * no source says what they hold after a reset; each takes the value that
 * changes nothing, an inference (reading seq-start-at-zero): the ALU
 * writes no register, Q or status, so status keeps its committed value;
 * JZ tests no condition; the section receives the idle record, every
 * field 0; and PERF-MON leaves the monitor's sticky mode and one-slot
 * count as they were, as the last executed word's code would, acting
 * again. A kept one-slot count makes the slot's count rest on that
 * choice, so it marks seq-pm-model.
 */
static void
execute_reset_word(slot_t *slot)
{
	seq_core_t *next = slot->next;

	mark(slot, CM2_SEQ_MARKS_SEQ_START_AT_ZERO |
	    CM2_SEQ_MARKS_SEQ_BRANCH_TIMING);
	if (slot->core->pm_next != SEQ_PM_NEXT_NONE)
		mark(slot, CM2_SEQ_MARKS_SEQ_PM_MODEL);
	next->next_address = 0;
	next->stack_depth = 0;
	next->bank = 0;
	next->reset_word_next = false;
	/* The word a CONTINUE released is not the one that executes. */
	next->breakpoint_released = false;
	check_breakpoint_hold(slot, 0);
	move_holding_register(slot);
	decide_trap(slot);
	latch_errors(slot);
	advance_pipeline(slot, reset_word.op);
}

/*
 * Faults [design-microword.md 6.3]. An undefined word raises the modeled
 * stop undefined-microword before it changes anything. Even parity is the
 * microword parity error, a trap source of this slot; the word executes.
 * A defined word then passes the diagnostic-mode check.
 */
static bool
check_faults(slot_t *slot)
{
	const microword_t *w = slot->w;

	if (!microword_defined(w)) {
		/* The stop's text is the explanation of the word's faults. */
		raise_stop(slot, CM2_SEQ_STOP_UNDEFINED_MICROWORD,
		    "undefined microword");
		if (slot->stop_text != NULL)
			(void)microword_explain(w, slot->stop_text,
			    slot->stop_text_size);
		return (false);
	}
	if (w->faults.even_parity) {
		slot->parity_error = true;
		slot->ucsr1_found |= SEQ_UCSR1_MICROWORD_PARITY;
	}

	/* The spare bits have no known function (reading seq-spare-bits). */
	if ((w->wcs_sp_1 | w->wcs_sp_2 | w->wcs_sp_3 | w->wcs_sp_4 |
	    w->wcs_sp_5 | w->wcs_sp_6 | w->wcs_sp_7 | w->wcs_sp_8 |
	    w->wcs_sp_9) != 0)
		mark(slot, CM2_SEQ_MARKS_SEQ_SPARE_BITS);
	return (check_diagnostic_mode(slot));
}

/*
 * Diagnostic mode. The March 1987 definition forces the opcodes and
 * controls sent to the boards to no-operations in this mode [DEF5 p. 14];
 * nothing says what the 1991 board does, and the loader sets the bit only
 * while the sequencer is halted [manual 10.3]. TMC's 1991 sequencer
 * diagnostics run with the bit set and expect the sequencer's own units
 * to work (research survey 33, finding 12), so a word whose own record
 * sends the array side no action executes and marks seq-diagnostic-mode,
 * an inference. A word that would itself send it one raises
 * diagnostic-mode.
 *
 * Whether the word sends the array anything by itself is own_idle, which
 * the slot's first phase asks of the array's one idle test
 * (seq_own_idle()): a word that acts only on the sequencer, such as
 * ENC-FLD-A's performance-monitor clear, sends nothing. The decision
 * reads only the word, committed UCSR0 and the array's configuration, so
 * the decision pass decides it as the sampling pass does.
 */
static bool
check_diagnostic_mode(slot_t *slot)
{
	if ((slot->core->ucsr0_written & SEQ_UCSR0_DIAGNOSTIC) == 0)
		return (true);
	if (!slot->own_idle) {
		raise_stop(slot, CM2_SEQ_STOP_DIAGNOSTIC_MODE,
		    "sequencer %u would send a bundle in diagnostic mode at "
		    "0x%05x", (unsigned int)slot->index,
		    (unsigned int)slot->address);
		return (false);
	}
	mark(slot, CM2_SEQ_MARKS_SEQ_DIAGNOSTIC_MODE);
	return (true);
}

/*
 * Words whose two controls no source orders raise a modeled stop, as
 * counter-conflict does: a word that loads the scratch counter from the
 * Y bus and steps it; one that loads the shift register from the Y bus
 * and shifts it (ENC-FLD-B SHIFT); and one that loads the performance
 * monitor from the Y bus and clears it. No word of the 6.1.04 or 6.1.1
 * image does any of them, in either layout (counted with
 * research/ucdecode.rb over every address).
 *
 * A word that loads the output FIFO's registers (YBUS-DEST-SEL OFIFO,
 * OFIFO-LO or OFIFO-HI) while a word pushed to full chips is pending
 * raises ofifo-overrun: no source says what the load does to the pending
 * word, and TMC's 1991 diagnostics never load while one waits (research
 * survey 31, finding 4). The check reads committed state only, so the
 * decision pass decides it.
 */
static bool
check_conflicts(slot_t *slot)
{
	const microword_t *w = slot->w;
	bool loads_pm = w->ybus_dest_sel == MICROWORD_YBUS_DEST_SEL_PM_LOW ||
	    w->ybus_dest_sel == MICROWORD_YBUS_DEST_SEL_PM_HI;
	bool loads_output = w->ybus_dest_sel == MICROWORD_YBUS_DEST_SEL_OFIFO ||
	    w->ybus_dest_sel == MICROWORD_YBUS_DEST_SEL_OFIFO_LO ||
	    w->ybus_dest_sel == MICROWORD_YBUS_DEST_SEL_OFIFO_HI;

	if (w->ybus_dest_sel == MICROWORD_YBUS_DEST_SEL_COUNTER &&
	    (w->enc_fld_a == MICROWORD_ENC_FLD_A_INC_COUNTER ||
	    w->enc_fld_a == MICROWORD_ENC_FLD_A_DEC_COUNTER)) {
		raise_stop(slot, CM2_SEQ_STOP_COUNTER_CONFLICT,
		    "sequencer %u loads and steps the scratch counter at "
		    "0x%05x", (unsigned int)slot->index,
		    (unsigned int)slot->address);
		return (false);
	}
	if (w->ybus_dest_sel == MICROWORD_YBUS_DEST_SEL_SR &&
	    w->enc_fld_b == MICROWORD_ENC_FLD_B_SHIFT) {
		raise_stop(slot, CM2_SEQ_STOP_SHIFT_CONFLICT,
		    "sequencer %u loads and shifts the shift register at "
		    "0x%05x", (unsigned int)slot->index,
		    (unsigned int)slot->address);
		return (false);
	}
	if (loads_pm && w->enc_fld_a ==
	    MICROWORD_ENC_FLD_A_CLEAR_PERFORMANCE_MONITOR) {
		raise_stop(slot, CM2_SEQ_STOP_MONITOR_CONFLICT,
		    "sequencer %u loads and clears the performance monitor at "
		    "0x%05x", (unsigned int)slot->index,
		    (unsigned int)slot->address);
		return (false);
	}
	if (loads_output && slot->core->ofifo_pending_valid) {
		raise_stop(slot, CM2_SEQ_STOP_OFIFO_OVERRUN,
		    "sequencer %u loads the output FIFO's registers at 0x%05x "
		    "while a word is pending", (unsigned int)slot->index,
		    (unsigned int)slot->address);
		return (false);
	}
	return (true);
}

/*
 * A CONTINUE releases the held word to execute once: the slot that
 * executes it marks the reading and ends the release (reading
 * seq-breakpoint-hold).
 */
static void
end_breakpoint_release(slot_t *slot)
{
	if (slot->core->breakpoint_released)
		mark(slot, CM2_SEQ_MARKS_SEQ_BREAKPOINT_HOLD);
	slot->next->breakpoint_released = false;
}

/*
 * A trap decided in the previous slot replaces this word's SEQ-I and
 * BR-BUS-SRC-SEL with an unconditional jump through the literal path, on
 * which the trap logic puts the vector's address; the word's other fields
 * execute [companion 3.7, 4.7] (reading seq-trap-model). Taking vector 0
 * or 3 disables traps: the vector words at 0 to 3 loop without enabling
 * them, and the front-end handlers re-enable them [companion 4.7]. The
 * disable takes effect in this slot's own trap decision, which is how a
 * forced trap's composite error, arriving a slot later, finds traps
 * already disabled. Taking vector 0 or 3 also saves the trap image, the
 * address and raw word of the word that decided the trap, read through
 * the store; saving it here, not at the decision, keeps a breakpoint
 * hold in the deciding slot from having its image overwritten.
 */
static void
substitute_trap(slot_t *slot)
{
	const seq_core_t *core = slot->core;

	slot->seq_i = slot->w->seq_i;
	slot->br_bus_src_sel = slot->w->br_bus_src_sel;
	if (!core->trap_pending)
		return;

	slot->trapped = true;
	slot->seq_i = MICROWORD_SEQ_I_JMAP;
	slot->br_bus_src_sel = MICROWORD_BR_BUS_SRC_SEL_NA_TA;
	if (core->trap_vector == SEQ_TRAP_VECTOR_ERROR ||
	    core->trap_vector == SEQ_TRAP_VECTOR_FORCED) {
		slot->trap_disables = true;
		slot->next->trap_enable = false;
		slot->next->saved_address = core->trap_address;
		slot->next->saved_word =
		    slot->mem->raw[core->trap_address & MASK_16];
	}
	slot->next->trap_pending = false;
	slot->next->trap_vector = 0;
	slot->next->trap_address = 0;
	mark(slot, CM2_SEQ_MARKS_SEQ_TRAP_MODEL);
	seq_effects_trap(slot->fx);
}

/* The D bus by DBUS-SRC-SEL [companion 3.5; rev-4-uwdefs]. */
static bool
drive_dbus(slot_t *slot)
{
	const seq_core_t *core = slot->core;
	const microword_t *w = slot->w;
	const cm2_timing_record_t *pending = &slot->env->pending[slot->index];
	const seq_scratch_word_t *scratch;
	uint32_t read_data = 0;

	switch (w->dbus_src_sel) {
	case MICROWORD_DBUS_SRC_SEL_IFIFO_SWAP:
	case MICROWORD_DBUS_SRC_SEL_IFIFO:
		/*
		 * The holding register, which keeps its last word when it
		 * empties; the dispatch wait loop reads it on every pass
		 * (reading seq-ififo-model).
		 */
		slot->dbus = core->ififo_head;
		if (w->dbus_src_sel == MICROWORD_DBUS_SRC_SEL_IFIFO_SWAP)
			slot->dbus = swap_halves(slot->dbus);
		break;
	case MICROWORD_DBUS_SRC_SEL_IFIFO_UPPER:
		slot->dbus = (core->ififo_head >> IFIFO_UPPER_SHIFT) &
		    IFIFO_UPPER_BITS;
		break;
	case MICROWORD_DBUS_SRC_SEL_MADDR_REGISTER:
		slot->dbus = core->maddr_lines;
		break;
	case MICROWORD_DBUS_SRC_SEL_CHIP_SEL:
		/*
		 * The timing codes are the pending record of the core's
		 * section, the codes that time this slot.
		 */
		slot->dbus = core->chip_select |
		    ((core->io_select & CHIP_SEL_IO_BITS) << CHIP_SEL_IO_SHIFT) |
		    ((uint32_t)pending->clk_cntl << CHIP_SEL_CLK_SHIFT) |
		    ((uint32_t)(pending->ref_cntl ? 1 : 0) <<
		    CHIP_SEL_REF_SHIFT) |
		    ((uint32_t)(pending->sync_cntl ? 1 : 0) <<
		    CHIP_SEL_SYNC_SHIFT);
		mark(slot, CM2_SEQ_MARKS_SEQ_DBUS_LAYOUTS);
		break;
	case MICROWORD_DBUS_SRC_SEL_RDATA_SWAP:
	case MICROWORD_DBUS_SRC_SEL_RDATA:
		/*
		 * The section's read data, sampled in this slot, or 0 in the
		 * decision pass. No source says when the read-data parity
		 * check fires; a sample of a bus nothing drove rests on its
		 * reading, which every read-data sample marks, since the
		 * sample does not say what drove the bus (seq-rdata-parity).
		 */
		if ((slot->samples->taken & SEQ_SAMPLE_READ_DATA) != 0)
			read_data = slot->samples->read_data;
		slot->dbus = read_data;
		if (w->dbus_src_sel == MICROWORD_DBUS_SRC_SEL_RDATA_SWAP)
			slot->dbus = swap_halves(slot->dbus);
		mark(slot, CM2_SEQ_MARKS_SEQ_RDATA_PARITY);
		if (core->slots_running < MAX_SLOTS_RUNNING)
			mark(slot, CM2_SEQ_MARKS_HALTED_SECTION_UNCLOCKED);
		break;
	case MICROWORD_DBUS_SRC_SEL_SCRATCH_RAM_ADDR:
		slot->dbus = core->scratch_counter;
		break;
	case MICROWORD_DBUS_SRC_SEL_SCRATCH_RAM_SWAP:
	case MICROWORD_DBUS_SRC_SEL_SCRATCH_RAM:
		/* A word with bad parity latches the scratch parity error. */
		scratch = &slot->mem->scratch[core->scratch_counter &
		    scratch_mask(slot->mem)];
		slot->dbus = scratch->data;
		if (w->dbus_src_sel == MICROWORD_DBUS_SRC_SEL_SCRATCH_RAM_SWAP)
			slot->dbus = swap_halves(slot->dbus);
		if (!scratch->parity_ok)
			slot->ucsr1_found |= SEQ_UCSR1_SCRATCH_PARITY;
		break;
	case MICROWORD_DBUS_SRC_SEL_SR:
		slot->dbus = core->sr;
		break;
	case MICROWORD_DBUS_SRC_SEL_LIT:
		/*
		 * The literal in its format, zero-extended; the field table's
		 * requires rule makes every other format undefined.
		 */
		if (w->lit_vert == MICROWORD_LIT_VERT_LIT_20)
			slot->dbus = w->lit_20_sf;
		else if (w->lit_vert == MICROWORD_LIT_VERT_LIT_16)
			slot->dbus = w->lit_16_sf;
		else
			slot->dbus = w->lit;
		break;
	case MICROWORD_DBUS_SRC_SEL_OP:
		slot->dbus = (core->static_fp << OP_STATIC_SHIFT) |
		    (core->pipe_op & MASK_6);
		mark(slot, CM2_SEQ_MARKS_SEQ_DBUS_LAYOUTS);
		break;
	case MICROWORD_DBUS_SRC_SEL_DIAGNOSTICS:
		raise_stop(slot, CM2_SEQ_STOP_DIAGNOSTICS_REGISTER,
		    "sequencer %u reads the diagnostics register at 0x%05x",
		    (unsigned int)slot->index, (unsigned int)slot->address);
		return (false);
	case MICROWORD_DBUS_SRC_SEL_PM_LOW:
		slot->dbus = (uint32_t)(core->pm_count & LOW_WORD);
		break;
	case MICROWORD_DBUS_SRC_SEL_PM_HI:
		slot->dbus = (uint32_t)(core->pm_count >> PM_HIGH_SHIFT) &
		    PM_HIGH_BITS;
		break;
	default:
		cm2_fatal("DBUS-SRC-SEL code %u out of range",
		    (unsigned int)w->dbus_src_sel);
	}

	return (true);
}

/*
 * The ALU, and its writes into the register file and Q. The status the
 * word computes is latched for the next word's conditions.
 */
static void
run_alu(slot_t *slot)
{
	seq_core_t *next = slot->next;

	seq_alu(slot->w, slot->core, slot->dbus, &slot->alu);
	if (slot->alu.reg_write)
		next->reg[microword_written_register(slot->w) %
		    SEQ_REGISTERS] = slot->alu.reg_value;
	if (slot->alu.q_write)
		next->q = slot->alu.q_value;
	next->status = slot->alu.status;
	if (slot->alu.shifts)
		mark(slot, CM2_SEQ_MARKS_SEQ_ALU_SHIFT_ENDS);
}

/* The Y bus: the 2901 output, or the D bus through the bypass. */
static void
drive_ybus(slot_t *slot)
{
	if (slot->w->ybus_src_sel == MICROWORD_YBUS_SRC_SEL_BYPASS)
		slot->ybus = slot->dbus;
	else
		slot->ybus = slot->alu.output;
}

/*
 * A word whose ALU or Y bus takes an input-FIFO D source reads the
 * holding register, whose prefetching model is a reading
 * (seq-ififo-model).
 */
static void
mark_ififo_read(slot_t *slot)
{
	const microword_t *w = slot->w;
	bool dbus_used = slot->alu.dbus_used ||
	    w->ybus_src_sel == MICROWORD_YBUS_SRC_SEL_BYPASS;

	if (w->dbus_src_sel <= MICROWORD_DBUS_SRC_SEL_IFIFO_UPPER && dbus_used)
		mark(slot, CM2_SEQ_MARKS_SEQ_IFIFO_MODEL);
}

/*
 * The branch test, for an instruction that has one. An instruction that
 * ignores the test, the trap's substituted jump among them, selects no
 * condition that could stop or be marked.
 */
static bool
test_condition(slot_t *slot)
{
	const microword_t *w = slot->w;
	seq_test_t test;

	if (!instruction_tests(slot->seq_i))
		return (true);

	test = seq_branch_test(slot->core, &slot->lines, w->br_cntl,
	    w->invt_br != 0);
	if (test.stops) {
		raise_stop(slot, test.stop,
		    "sequencer %u tests branch condition %u at 0x%05x",
		    (unsigned int)slot->index, (unsigned int)w->br_cntl,
		    (unsigned int)slot->address);
		return (false);
	}
	slot->test_passes = test.passes;

	switch (w->br_cntl) {
	case MICROWORD_BR_CNTL_IFOR:
		mark(slot, CM2_SEQ_MARKS_SEQ_IFIFO_MODEL);
		break;
	case MICROWORD_BR_CNTL_NOT_OFIR:
		mark(slot, CM2_SEQ_MARKS_SEQ_FIFO_LINES |
		    CM2_SEQ_MARKS_NEXUS_SIGNAL_PATH);
		break;
	case MICROWORD_BR_CNTL_OF_EMPTY:
		mark(slot, CM2_SEQ_MARKS_NEXUS_SIGNAL_PATH);
		break;
	case MICROWORD_BR_CNTL_ADDR_CO:
		if (slot->core->status.carry_from_logic)
			mark(slot, CM2_SEQ_MARKS_SEQ_ALU_LOGIC_CARRY);
		break;
	case MICROWORD_BR_CNTL_RAM31:
	case MICROWORD_BR_CNTL_RAM0:
		mark(slot, CM2_SEQ_MARKS_SEQ_ALU_SHIFT_ENDS);
		break;
	case MICROWORD_BR_CNTL_IO_READY:
	case MICROWORD_BR_CNTL_IFOR_AND_NOT_IO_READY:
		mark(slot, CM2_SEQ_MARKS_IO_READY_ALWAYS);
		break;
	default:
		break;
	}
	return (true);
}

/*
 * The branch-address bus: the trap's address, the dispatch register, or
 * the literal's LIT<17:0> [companion 2.4, 3.7].
 */
static void
drive_branch_bus(slot_t *slot)
{
	if (slot->trapped)
		slot->branch_bus = SEQ_TRAP_ADDRESS | slot->core->trap_vector;
	else if (slot->br_bus_src_sel == MICROWORD_BR_BUS_SRC_SEL_DISPATCH)
		slot->branch_bus = slot->core->dispatch;
	else
		slot->branch_bus = slot->w->na_sf;
}

/*
 * The next address: the 2910 instruction with the test, D (the bus's bits
 * 15:0), the micro-PC, the stack and the counter. There is no delay slot:
 * the next address is the word of the next slot (reading
 * seq-branch-timing) [companion 2.5]. The 2910's result is installed,
 * then the bank bits are chosen, then the start of a macroinstruction
 * and the result's latch and marks are noted, and last the word the
 * address chooses may hold the core.
 */
static bool
sequence_next_address(slot_t *slot)
{
	seq_core_t *next = slot->next;
	uint16_t micro_pc = (uint16_t)(slot->core->next_address + 1);
	seq_2910_state_t state;
	seq_2910_out_t out;

	for (uint32_t i = 0; i < SEQ_STACK_DEPTH; i++)
		state.stack[i] = next->stack[i];
	state.depth = next->stack_depth;
	state.counter = next->counter;

	seq_2910(slot->seq_i, slot->test_passes,
	    (uint16_t)(slot->branch_bus & MASK_16), micro_pc, &state, &out);
	if (out.empty_top) {
		raise_stop(slot, CM2_SEQ_STOP_STACK_EMPTY,
		    "sequencer %u takes the top of an empty stack at 0x%05x",
		    (unsigned int)slot->index, (unsigned int)slot->address);
		return (false);
	}

	for (uint32_t i = 0; i < SEQ_STACK_DEPTH; i++)
		next->stack[i] = state.stack[i];
	next->stack_depth = state.depth;
	next->counter = state.counter;
	next->next_address = out.next;
	next->bank = next_bank(slot, out.source);
	note_macroinstruction(slot, out.source);
	note_next_address(slot, &out);
	check_breakpoint_hold(slot, out.next);
	return (true);
}

/*
 * Whether the slot starts a macroinstruction: its word carries WCS-SP-4,
 * the branch-address bus carries the dispatch register, and the 2910
 * takes the next address from the bus. The code is the bus's 16 bits.
 * A trapped slot never qualifies, since substitute_trap() gave it the
 * literal path. That the marked words are TMC's dispatch calls, one per
 * front-end request, is the images' convention, not the hardware's: the
 * sequencer is not known to read the bit (companion 3.12; reading
 * seq-spare-bits; research survey 71, findings 1, 2 and 5); that each
 * request starts exactly one is an inference for a run, which the
 * cold-boot replay tests.
 */
static void
note_macroinstruction(slot_t *slot, seq_next_source_t source)
{
	if (slot->w->wcs_sp_4 == 0)
		return;
	if (slot->br_bus_src_sel == MICROWORD_BR_BUS_SRC_SEL_DISPATCH &&
	    source == SEQ_NEXT_BUS)
		seq_effects_macro(slot->fx, (uint16_t)(slot->branch_bus &
		    MASK_16));
}

/* Whether the bus carries the word's literal: no trap, the NA-TA source. */
static bool
uses_literal_path(const slot_t *slot)
{
	return (!slot->trapped &&
	    slot->br_bus_src_sel == MICROWORD_BR_BUS_SRC_SEL_NA_TA);
}

/*
 * The bank bits UA<17:16> after the slot: ones on a trap, LIT<17:16> on
 * a transfer to the bus through the literal path, 0 on one through the
 * dispatch register and on JZ, and the committed value otherwise; they
 * select no word [companion 2.4, 4.7].
 */
static uint8_t
next_bank(const slot_t *slot, seq_next_source_t source)
{
	if (slot->trapped)
		return (BANK_TRAP);
	if (source == SEQ_NEXT_BUS && uses_literal_path(slot))
		return ((uint8_t)((slot->branch_bus >> BANK_SHIFT) & 3u));
	if (source == SEQ_NEXT_BUS || source == SEQ_NEXT_ZERO)
		return (0);
	return (slot->core->bank);
}

/*
 * What the 2910's result says beyond the address: a push onto a full
 * stack latches STACK FULL, and the readings the result rests on are
 * marked. Any departure from the micro-PC rests on the branch timing; a
 * literal the bus carries under a format other than NA rests on its
 * next-address and count fields being present in every format.
 */
static void
note_next_address(slot_t *slot, const seq_2910_out_t *out)
{
	if (out->stack_full) {
		slot->ucsr1_found |= SEQ_UCSR1_STACK_FULL;
		mark(slot, CM2_SEQ_MARKS_SEQ_STACK_MODEL);
	}
	if (out->source != SEQ_NEXT_MICRO_PC)
		mark(slot, CM2_SEQ_MARKS_SEQ_BRANCH_TIMING);
	if (uses_literal_path(slot) &&
	    slot->w->lit_vert != MICROWORD_LIT_VERT_NA) {
		if (out->source == SEQ_NEXT_BUS)
			mark(slot, CM2_SEQ_MARKS_NEXT_ADDRESS_EVERY_FORMAT);
		if (out->counter_loaded)
			mark(slot, CM2_SEQ_MARKS_COUNT_EVERY_FORMAT);
	}
}

/*
 * The slot that chooses the word at address decides the hold, reading
 * the raw word's BREAKPOINT bit through the const store, so the decoded
 * copy plays no part and the predecode fast path cannot change the
 * decision. A slot that takes vector 0 or 3 has saved the trapped word's
 * image (substitute_trap()); a hold on the vector word keeps that image,
 * saves none of its own and marks the reading [design-sequencer.md 6.5]
 * (reading seq-breakpoint-hold).
 */
static void
check_breakpoint_hold(slot_t *slot, uint16_t address)
{
	bool keeps_trap_image = slot->trap_disables;

	if (!seq_breakpoint_hold(slot->next, &slot->mem->raw[address], address,
	    !keeps_trap_image))
		return;
	seq_effects_hold(slot->fx);
	if (keeps_trap_image)
		mark(slot, CM2_SEQ_MARKS_SEQ_BREAKPOINT_HOLD);
}

/*
 * A word with BREAKPOINT set holds the core before it executes, until the
 * host continues [rev-4-uwdefs]; the trap image then shows the held
 * word's micro-address and raw word, as TMC's host-trap diagnostic reads
 * them back [companion 4.7] (reading seq-breakpoint-hold). A caller that
 * holds the core in the slot taking vector 0 or 3 passes save_image false,
 * so the image the trap saved survives.
 */
bool
seq_breakpoint_hold(seq_core_t *core, const cm2_microword_t *raw,
    uint16_t address, bool save_image)
{
	uint8_t bit = microword_fields[MICROWORD_FIELD_BREAKPOINT].bit;

	if (((raw->word[bit / 32] >> (bit % 32)) & 1u) == 0)
		return (false);
	core->breakpoint_held = true;
	if (save_image) {
		core->saved_address =
		    ((uint32_t)core->bank << BANK_SHIFT) | address;
		core->saved_word = *raw;
	}
	return (true);
}

/*
 * The register YBUS-DEST-SEL loads from the Y bus [companion 3.5]. A load
 * that the same word's encoded control would also change has been
 * stopped by check_conflicts().
 */
static void
load_y_destination(slot_t *slot)
{
	const microword_t *w = slot->w;
	seq_core_t *next = slot->next;
	uint32_t y = slot->ybus;

	switch (w->ybus_dest_sel) {
	case MICROWORD_YBUS_DEST_SEL_NOP:
		break;
	case MICROWORD_YBUS_DEST_SEL_OFIFO_LO:
	case MICROWORD_YBUS_DEST_SEL_OFIFO_HI:
	case MICROWORD_YBUS_DEST_SEL_OFIFO:
		load_output_fifo(slot);
		break;
	case MICROWORD_YBUS_DEST_SEL_CHIP_SEL:
		next->chip_select = (uint16_t)(y & MASK_13);
		slot->view.loads |= CM2_PROVENANCE_CHIP_SELECT;
		break;
	case MICROWORD_YBUS_DEST_SEL_DISPATCH:
		next->dispatch = (uint16_t)(y & MASK_16);
		break;
	case MICROWORD_YBUS_DEST_SEL_COUNTER:
		next->scratch_counter = (uint16_t)(y & scratch_mask(slot->mem));
		break;
	case MICROWORD_YBUS_DEST_SEL_IO_SEL:
		next->io_select = (uint16_t)(y & MASK_16);
		slot->view.loads |= CM2_PROVENANCE_IO_SELECT;
		break;
	case MICROWORD_YBUS_DEST_SEL_SR:
		next->sr = y;
		break;
	case MICROWORD_YBUS_DEST_SEL_TIME_SHARE:
		/*
		 * The documentation loads the register from the Y bus and the
		 * drawing from D-bus bits 2:0; the model takes the Y bus,
		 * from the image's use (reading seq-time-share-from-y)
		 * [companion 2.10; research survey 27, finding 5].
		 */
		next->time_share = (uint8_t)(y & TIME_SHARE_BITS);
		if (((slot->dbus ^ y) & TIME_SHARE_BITS) != 0)
			mark(slot, CM2_SEQ_MARKS_SEQ_TIME_SHARE_FROM_Y);
		break;
	case MICROWORD_YBUS_DEST_SEL_PM_LOW:
		next->pm_count = (next->pm_count & ~LOW_WORD) | y;
		slot->delta->pm_replaced = true;
		break;
	case MICROWORD_YBUS_DEST_SEL_PM_HI:
		next->pm_count = (next->pm_count & LOW_WORD) |
		    ((uint64_t)(y & PM_HIGH_BITS) << PM_HIGH_SHIFT);
		slot->delta->pm_replaced = true;
		break;
	default:
		cm2_fatal("YBUS-DEST-SEL code %u reached execution",
		    (unsigned int)w->ybus_dest_sel);
	}
}

/*
 * The output FIFO's half registers (reading seq-ofifo-model) [companion
 * 2.10; rev-4-uwdefs]. OFIFO pushes the whole Y bus; OFIFO-LO loads the
 * low half from Y<15:0> and OFIFO-HI the high half from Y<31:16>, each
 * pushing when its partner is already loaded. A push clears both halves,
 * and a half loaded twice before its partner keeps the second value.
 */
static void
load_output_fifo(slot_t *slot)
{
	const seq_core_t *core = slot->core;
	seq_core_t *next = slot->next;
	uint32_t y = slot->ybus;

	switch (slot->w->ybus_dest_sel) {
	case MICROWORD_YBUS_DEST_SEL_OFIFO:
		if (core->ofifo_held != SEQ_OFIFO_HELD_NONE)
			mark(slot, CM2_SEQ_MARKS_SEQ_OFIFO_MODEL);
		push_output_word(slot, y);
		break;
	case MICROWORD_YBUS_DEST_SEL_OFIFO_LO:
		mark(slot, CM2_SEQ_MARKS_SEQ_OFIFO_MODEL);
		next->ofifo_lo = (uint16_t)(y & MASK_16);
		if (core->ofifo_held == SEQ_OFIFO_HELD_HIGH)
			push_output_word(slot, ((uint32_t)core->ofifo_hi << 16) |
			    next->ofifo_lo);
		else
			next->ofifo_held = SEQ_OFIFO_HELD_LOW;
		break;
	case MICROWORD_YBUS_DEST_SEL_OFIFO_HI:
		mark(slot, CM2_SEQ_MARKS_SEQ_OFIFO_MODEL);
		next->ofifo_hi = (uint16_t)(y >> 16);
		if (core->ofifo_held == SEQ_OFIFO_HELD_LOW)
			push_output_word(slot, ((uint32_t)next->ofifo_hi << 16) |
			    core->ofifo_lo);
		else
			next->ofifo_held = SEQ_OFIFO_HELD_HIGH;
		break;
	default:
		cm2_fatal("YBUS-DEST-SEL code %u is no output FIFO",
		    (unsigned int)slot->w->ybus_dest_sel);
	}
}

/*
 * Push one word to the output chips at commit, clearing both half
 * registers. The computation decides from the chips' committed count
 * whether they take the word, so the commit never has to. The word's
 * parity is good unless the word sets ENC-FLD-B OFIFO-PARITY-ERROR.
 * check_conflicts() has stopped a word that would push while a word is
 * pending, so at most one word is ever pending.
 *
 * The word's quarter tag names the section that holds the chip or board
 * the chip-select register addressed as committed before the slot, not
 * as this word loads it. The board latches its QTR value with the word's
 * upper half, and its QTR PAL takes chip-select bits 11:8 delayed by two
 * clock stages [SEQSCH sheets 3, 34]; the two agree unless the chip
 * select's section changes within the two words before that load or
 * between it and the push (reading nexus-read-arbitration).
 */
static void
push_output_word(slot_t *slot, uint32_t word)
{
	bool parity_ok = slot->w->enc_fld_b !=
	    MICROWORD_ENC_FLD_B_OFIFO_PARITY_ERROR;
	uint8_t quarter = seq_quarter_tag(slot->core->chip_select,
	    slot->mem->section_shift);

	slot->next->ofifo_held = SEQ_OFIFO_HELD_NONE;
	if (slot->ofifo_count >= SEQ_FIFO_DEPTH) {
		push_to_full_output_fifo(slot, word, parity_ok, quarter);
		return;
	}
	seq_effects_ofifo_push(slot->fx, word, parity_ok, quarter);
	slot->ofifo_count++;
}

/*
 * The one place that decides what a push to full output chips does: the
 * word waits in the pending registers of the delta, and the commit of
 * the next host pop writes it to the chips after the pop. TMC's 1991
 * diagnostics expect it delivered after the 512 words before it
 * (research survey 31, finding 4); the board's write PAL U216 is not
 * drawn [companion 2.10], so the holding place is the reading
 * seq-ofifo-model. The chips do not change, so the push sets no effect.
 */
static void
push_to_full_output_fifo(slot_t *slot, uint32_t word, bool parity_ok,
    uint8_t quarter)
{
	slot->next->ofifo_pending = word;
	slot->next->ofifo_pending_valid = true;
	slot->next->ofifo_pending_parity_ok = parity_ok;
	slot->next->ofifo_pending_quarter = quarter;
	mark(slot, CM2_SEQ_MARKS_SEQ_OFIFO_MODEL);
}

/*
 * MADDR, the bound registers, the bounds check and NEW PAGE.
 *
 * LD-MADDR loads MADDR's lines or a bound register from the 2901 output,
 * not the Y bus [companion 2.1, 2.8; SEQSCH sheet 30]. Code 3 of register
 * 2's memory-size code has no source and raises the modeled stop
 * maddr-code-3 at a load. BOUND-CHK 0 latches a failing comparison of
 * the output with the bound registers [manual 5.6; SEQSCH sheets 22,
 * 30], and the view's bound_error reports one whatever BOUND-CHK says,
 * as the opcode PAL receives it. The sources describe the check for a
 * word that loads MADDR. In every other word the model compares the same
 * way, inclusively and with the bound registers as committed, so a word
 * that loads a bound is checked against the bound it replaces: the
 * reading seq-bounds-model, marked by every checked word that does not
 * load MADDR. TMC's MADDR diagnostic expects otherwise of its checked
 * bound loads [research survey 38, finding 6].
 *
 * NEW PAGE is set for a word that loads MADDR when the page mode is
 * "fault always", or "normal" with a row line changed; never in "fault
 * never" [manual 5.4]. The page mode is the one after the word's own
 * ENC-FLD-A (reading page-mode-same-word).
 */
static bool
load_maddr(slot_t *slot)
{
	const seq_core_t *core = slot->core;
	const microword_t *w = slot->w;
	seq_core_t *next = slot->next;
	uint32_t output = slot->alu.output;
	uint32_t p = output & MASK_20;
	uint16_t bound_bits = (uint16_t)((output >> 4) & MASK_16);
	uint32_t code = (core->reg2 >> SEQ_REG2_MEMORY_CODE_SHIFT) & 3u;
	seq_bounds_t bounds;
	uint8_t mode_after;
	bool rows_differ, new_page;

	switch (w->ld_maddr) {
	case MICROWORD_LD_MADDR_NOP:
		break;
	case MICROWORD_LD_MADDR_LOWER_BOUND:
		next->bound[0] = bound_bits;
		break;
	case MICROWORD_LD_MADDR_UPPER_BOUND:
		next->bound[1] = bound_bits;
		break;
	case MICROWORD_LD_MADDR_LOWER_BOUND_SCRATCH:
		next->bound[2] = bound_bits;
		break;
	case MICROWORD_LD_MADDR_UPPER_BOUND_SCRATCH:
		next->bound[3] = bound_bits;
		break;
	case MICROWORD_LD_MADDR_MADDR:
		if (code == 3) {
			raise_stop(slot, CM2_SEQ_STOP_MADDR_CODE_3,
			    "sequencer %u loads MADDR under memory-size code 3 "
			    "at 0x%05x", (unsigned int)slot->index,
			    (unsigned int)slot->address);
			return (false);
		}
		next->maddr_lines = seq_maddr_lines(p, code);
		slot->view.loads |= CM2_PROVENANCE_MADDR;
		if (code == 1 && ((p >> 9) & 1u) != ((p >> 18) & 1u))
			mark(slot, CM2_SEQ_MARKS_SEQ_MADDR_LINE_18);

		mode_after = page_mode_after(core, w);
		rows_differ = seq_maddr_rows_differ(core->maddr_lines,
		    next->maddr_lines);
		new_page = new_page_signal(mode_after, rows_differ);
		if (mode_after != core->page_mode &&
		    new_page != new_page_signal(core->page_mode, rows_differ))
			mark(slot, CM2_SEQ_MARKS_PAGE_MODE_SAME_WORD);
		if (new_page)
			mark(slot, CM2_SEQ_MARKS_SEQ_NEW_PAGE_ROWS);
		slot->view.new_page = new_page;
		break;
	default:
		cm2_fatal("LD-MADDR code %u reached execution",
		    (unsigned int)w->ld_maddr);
	}

	bounds = seq_bounds_check(output, core->bound);
	slot->view.bound_error = bounds.error;
	if (w->bound_chk == MICROWORD_BOUND_CHK_CHECK_BOUNDS) {
		slot->ucsr1_found |= bounds.latch;
		if (w->ld_maddr != MICROWORD_LD_MADDR_MADDR)
			mark(slot, CM2_SEQ_MARKS_SEQ_BOUNDS_MODEL);
	}
	return (true);
}

/*
 * ENC-FLD-A's actions on the core [companion 3.9]. POP-IFIFO acts in the
 * holding register's step; LATCH-LED and CM-PARITY-ERROR act only through
 * formation.
 */
static void
apply_enc_fld_a(slot_t *slot)
{
	seq_core_t *next = slot->next;

	switch (slot->w->enc_fld_a) {
	case MICROWORD_ENC_FLD_A_NOP:
	case MICROWORD_ENC_FLD_A_POP_IFIFO:
	case MICROWORD_ENC_FLD_A_LATCH_LED:
	case MICROWORD_ENC_FLD_A_CM_PARITY_ERROR:
		break;
	case MICROWORD_ENC_FLD_A_SAVE_GLOBAL:
		next->saved_global = slot->nexus.global;
		use_returned_global(slot);
		break;
	case MICROWORD_ENC_FLD_A_TRAP_ENABLE:
	case MICROWORD_ENC_FLD_A_TRAP_DISABLE:
		/*
		 * The enable acts from the next slot's decision. A trap taken
		 * in this slot to vector 0 or 3, which disables traps, wins
		 * over the word's own enable: an inference, since no source
		 * orders the two (reading seq-trap-model).
		 */
		if (!slot->trap_disables)
			next->trap_enable = slot->w->enc_fld_a ==
			    MICROWORD_ENC_FLD_A_TRAP_ENABLE;
		break;
	case MICROWORD_ENC_FLD_A_PAGE_MODE_NORMAL:
	case MICROWORD_ENC_FLD_A_PAGE_MODE_FAULT_ALWAYS:
	case MICROWORD_ENC_FLD_A_PAGE_MODE_FAULT_NEVER:
		next->page_mode = page_mode_after(slot->core, slot->w);
		break;
	case MICROWORD_ENC_FLD_A_INC_COUNTER:
		step_scratch_counter(slot, true);
		break;
	case MICROWORD_ENC_FLD_A_DEC_COUNTER:
		step_scratch_counter(slot, false);
		break;
	case MICROWORD_ENC_FLD_A_RESET_ODD:
	case MICROWORD_ENC_FLD_A_TOGGLE_ODD:
		/*
		 * The flip-flop changes from the next word; the word itself
		 * sees the old value, which the load bit makes formation
		 * carry as provenance (odd-before-change).
		 */
		next->odd = slot->w->enc_fld_a ==
		    MICROWORD_ENC_FLD_A_TOGGLE_ODD && !slot->core->odd;
		slot->view.loads |= CM2_PROVENANCE_ODD;
		break;
	case MICROWORD_ENC_FLD_A_FORCE_TRAP:
		slot->forced_trap = true;
		slot->ucsr1_found |= SEQ_UCSR1_FORCED_TRAP;
		break;
	case MICROWORD_ENC_FLD_A_CLEAR_PERFORMANCE_MONITOR:
		/*
		 * The clear replaces the count, the slot's own events
		 * included, as a loadable counter's load takes precedence
		 * over its count (reading seq-pm-model).
		 */
		next->pm_count = 0;
		slot->delta->pm_replaced = true;
		break;
	default:
		cm2_fatal("ENC-FLD-A code %u out of range",
		    (unsigned int)slot->w->enc_fld_a);
	}
}

/*
 * INC-COUNTER and DEC-COUNTER step the scratch counter by one, wrapping
 * at the RAM's size and latching overflow or underflow (reading
 * seq-scratch-model) [IMP p. 21; SEQSCH sheet 13].
 */
static void
step_scratch_counter(slot_t *slot, bool up)
{
	uint32_t mask = scratch_mask(slot->mem);
	uint32_t counter = slot->core->scratch_counter & mask;

	if (up && counter == mask) {
		slot->ucsr1_found |= SEQ_UCSR1_SCRATCH_OVERFLOW;
		mark(slot, CM2_SEQ_MARKS_SEQ_SCRATCH_MODEL);
	}
	if (!up && counter == 0) {
		slot->ucsr1_found |= SEQ_UCSR1_SCRATCH_UNDERFLOW;
		mark(slot, CM2_SEQ_MARKS_SEQ_SCRATCH_MODEL);
	}
	counter = up ? counter + 1 : counter - 1;
	slot->next->scratch_counter = (uint16_t)(counter & mask);
}

/*
 * ENC-FLD-B's actions on the core [companion 3.9]. MATRIX-PARITY-ERROR
 * and CM-RW act only through formation; OFIFO-PARITY-ERROR acts on this
 * slot's push.
 */
static void
apply_enc_fld_b(slot_t *slot)
{
	seq_core_t *next = slot->next;

	switch (slot->w->enc_fld_b) {
	case MICROWORD_ENC_FLD_B_NOP:
	case MICROWORD_ENC_FLD_B_MATRIX_PARITY_ERROR:
	case MICROWORD_ENC_FLD_B_CM_RW:
		break;
	case MICROWORD_ENC_FLD_B_SHIFT:
		/*
		 * The shift register takes the returned global into bit 31
		 * [companion 2.11; SEQSCH sheet 16]. A word that also loads
		 * it from the Y bus has been stopped by check_conflicts().
		 */
		next->sr = (next->sr >> 1) |
		    ((slot->nexus.global ? UINT32_C(1) : 0) << 31);
		use_returned_global(slot);
		break;
	case MICROWORD_ENC_FLD_B_GLOBAL_OUT_CM:
	case MICROWORD_ENC_FLD_B_GLOBAL_OUT_SR:
		/* The source latch acts from the next slot (seq-global-path). */
		next->global_from_sr = slot->w->enc_fld_b ==
		    MICROWORD_ENC_FLD_B_GLOBAL_OUT_SR;
		break;
	case MICROWORD_ENC_FLD_B_OFIFO_PARITY_ERROR:
		mark(slot, CM2_SEQ_MARKS_SEQ_OFIFO_MODEL);
		break;
	case MICROWORD_ENC_FLD_B_IFIFO_PARITY_ERROR:
		slot->ucsr1_found |= SEQ_UCSR1_SCRATCH_PARITY |
		    SEQ_UCSR1_IFIFO_PARITY;
		mark(slot, CM2_SEQ_MARKS_SEQ_SCRATCH_MODEL);
		break;
	default:
		cm2_fatal("ENC-FLD-B code %u out of range",
		    (unsigned int)slot->w->enc_fld_b);
	}
}

/*
 * The marks of a word that takes the returned global: the global path,
 * the Nexus's combination, and the halted-section reading when the slot
 * samples the global lines of a member's section in that member's first
 * slots after a gap, or when only members that do not run set the OR.
 */
static void
use_returned_global(slot_t *slot)
{
	uint8_t sampled = seq_global_sample_cores(slot->env, slot->index);
	bool after_gap = false;

	mark(slot, CM2_SEQ_MARKS_SEQ_GLOBAL_PATH |
	    CM2_SEQ_MARKS_NEXUS_SIGNAL_PATH);
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if ((sampled & (1u << x)) != 0 &&
		    slot->env->core[x].slots_running < MAX_SLOTS_RUNNING)
			after_gap = true;
	}
	if (after_gap || slot->nexus.global_halted)
		mark(slot, CM2_SEQ_MARKS_HALTED_SECTION_UNCLOCKED);
}

/*
 * The holding register (reading seq-ififo-model) [companion 2.10;
 * IDT7201 pp. 4, 10]. POP-IFIFO empties it; a pop of an empty register
 * does nothing. Then, when it is empty and the chips hold a word, the
 * oldest word moves in, read through the memories view, and a word whose
 * parity flag is false latches the input-FIFO parity error. The move is
 * the effect SEQ_FX_IFIFO_REFILL, which the commit applies to the chips;
 * the register's new value is in the delta.
 */
static void
move_holding_register(slot_t *slot)
{
	seq_core_t *next = slot->next;
	cm2_seq_word_t word;
	bool full = slot->core->ififo_head_full;

	if (slot->w->enc_fld_a == MICROWORD_ENC_FLD_A_POP_IFIFO) {
		mark(slot, CM2_SEQ_MARKS_SEQ_IFIFO_MODEL);
		if (full) {
			next->ififo_head_full = false;
			full = false;
			seq_effects_ififo_pop(slot->fx);
		}
	}

	if (full || !seq_fifo_peek(slot->mem->ififo, 0, &word))
		return;
	next->ififo_head = word.data;
	next->ififo_head_full = true;
	next->ififo_head_parity_ok = word.parity_ok;
	slot->ififo_count--;
	seq_effects_ififo_refill(slot->fx);
	if (!word.parity_ok) {
		slot->ucsr1_found |= SEQ_UCSR1_IFIFO_PARITY;
		mark(slot, CM2_SEQ_MARKS_SEQ_IFIFO_MODEL);
	}
}

/*
 * SRAM-W writes the Y bus into the scratch RAM, with good parity, at the
 * counter as it stands during the word: the counter drives the RAM's
 * address through the cycle, and an INC-COUNTER or DEC-COUNTER of the
 * same word changes it only at the edge that ends the cycle (reading
 * seq-scratch-model) [SEQSCH sheets 13-14].
 */
static void
write_scratch(slot_t *slot)
{
	uint32_t address;

	if (slot->w->sram_w != MICROWORD_SRAM_W_WRITE)
		return;
	address = slot->core->scratch_counter & scratch_mask(slot->mem);
	seq_effects_scratch_write(slot->fx, address, slot->ybus);
	mark(slot, CM2_SEQ_MARKS_SEQ_SCRATCH_MODEL);
}

/*
 * PERF-MON sets the monitor's sticky mode and its one-slot count. Like
 * the other registered timing fields, a word's code acts on the slot in
 * which its bundle executes, the next one, so the delta's mode and
 * one-slot count apply to the next slot's events (reading seq-pm-model)
 * [rev-4-uwdefs, PERF MON].
 */
static void
set_performance_monitor(slot_t *slot)
{
	seq_core_t *next = slot->next;
	uint8_t code = slot->w->perf_mon;

	switch (code) {
	case MICROWORD_PERF_MON_NIL:
	case MICROWORD_PERF_MON_INCREMENT_COUNTER:
	case MICROWORD_PERF_MON_COUNT_PAGE_FAULTS:
		break;
	case MICROWORD_PERF_MON_STICKY_COUNT_REAL_TIME:
		next->pm_mode = SEQ_PM_REAL_TIME;
		break;
	case MICROWORD_PERF_MON_STICKY_INCREMENT_COUNTER:
		next->pm_mode = SEQ_PM_CYCLES;
		break;
	case MICROWORD_PERF_MON_STICKY_COUNT_PAGE_FAULTS:
		next->pm_mode = SEQ_PM_PAGE_FAULTS;
		break;
	case MICROWORD_PERF_MON_STICKY_COUNT_REFRESH:
		next->pm_mode = SEQ_PM_REFRESHES;
		break;
	case MICROWORD_PERF_MON_CLEAR_STICKY_MODE:
		next->pm_mode = SEQ_PM_NONE;
		break;
	default:
		cm2_fatal("PERF-MON code %u out of range", (unsigned int)code);
	}
	if (code == MICROWORD_PERF_MON_INCREMENT_COUNTER)
		next->pm_next = SEQ_PM_NEXT_SLOT;
	else if (code == MICROWORD_PERF_MON_COUNT_PAGE_FAULTS)
		next->pm_next = SEQ_PM_NEXT_FAULT;
	else
		next->pm_next = SEQ_PM_NEXT_NONE;

	if (code != MICROWORD_PERF_MON_NIL ||
	    slot->w->dbus_src_sel == MICROWORD_DBUS_SRC_SEL_PM_LOW ||
	    slot->w->dbus_src_sel == MICROWORD_DBUS_SRC_SEL_PM_HI)
		mark(slot, CM2_SEQ_MARKS_SEQ_PM_MODEL);
}

/*
 * The trap decision for the next slot, in priority order (reading
 * seq-trap-model) [companion 4.7; DEF5 p. 18; SEQSCH sheet 22]:
 *
 * 1. vector 0 when traps are enabled and either this word has even
 *    parity with UCSR0 bit 6 clear, or NEXUS ERROR, the OR over the
 *    core's group of the composite errors committed before this slot, is
 *    true; every error but the parity error reaches the trap logic only
 *    through the Nexus, so it traps a slot after it latches;
 * 2. vector 3 when the word issues FORCE-TRAP, whatever the enable and the
 *    masks;
 * 3. vector n, 4 to 7, when the host's request register holds n, whatever
 *    the enable and the masks; deciding it clears the request.
 *
 * A trap taken in this slot to vector 0 or 3 has disabled traps, so this
 * decision counts traps as disabled. Vectors 0 and 3 keep this slot's
 * address in trap_address, from which taking the trap saves the image;
 * host vectors save nothing. A vector 0 from NEXUS ERROR while the
 * group's composite errors differ rests on nexus-error-combine.
 */
static void
decide_trap(slot_t *slot)
{
	const seq_core_t *core = slot->core;
	seq_core_t *next = slot->next;
	bool enabled = core->trap_enable && !slot->trap_disables;
	bool parity = slot->parity_error &&
	    (core->ucsr0_written & SEQ_UCSR0_MASK_SEQ) == 0;
	bool saves_image = true;
	uint8_t vector;

	if (enabled && (parity || slot->nexus.error)) {
		vector = SEQ_TRAP_VECTOR_ERROR;
		if (slot->nexus.error && slot->nexus.error_differs)
			mark(slot, CM2_SEQ_MARKS_NEXUS_ERROR_COMBINE);
	} else if (slot->forced_trap) {
		vector = SEQ_TRAP_VECTOR_FORCED;
	} else if (core->host_trap >= SEQ_TRAP_VECTOR_HOST) {
		vector = core->host_trap;
		next->host_trap = 0;
		saves_image = false;
	} else {
		return;
	}

	next->trap_pending = true;
	next->trap_vector = vector;
	next->trap_address = saves_image ? slot->address : 0;
	mark(slot, CM2_SEQ_MARKS_SEQ_TRAP_MODEL);
	seq_effects_trap(slot->fx);
}

/*
 * Status register 1 latches at commit [manual 8.5; companion 4.7]: the
 * bits this slot's units found, and its section's CM error lines when
 * the slot sampled them, half 0 into bit 1 and half 1 into bit 2 (reading
 * seq-cm-error-halves). The latch consults neither the masks nor the trap
 * enable. RESET ERROR, UCSR0 bit 2, holds every latch clear while it is
 * set.
 */
static void
latch_errors(slot_t *slot)
{
	seq_core_t *next = slot->next;
	uint32_t cm_lines = 0;

	if ((slot->samples->taken & SEQ_SAMPLE_ERRORS) != 0)
		cm_lines = (uint32_t)slot->samples->cm_errors & 3u;

	if ((slot->core->ucsr0_written & SEQ_UCSR0_RESET_ERROR) != 0) {
		next->ucsr1_latched = 0;
		return;
	}

	if (cm_lines != 0) {
		slot->ucsr1_found |= cm_lines << 1;
		mark(slot, CM2_SEQ_MARKS_SEQ_CM_ERROR_HALVES);
	}
	if (slot->ucsr1_found == 0)
		return;
	next->ucsr1_latched |= slot->ucsr1_found;
	seq_effects_error_latch(slot->fx);
	if ((slot->ucsr1_found & seq_counted_errors(slot->core) &
	    ~SEQ_UCSR1_DIAGNOSED) != 0)
		mark(slot, CM2_SEQ_MARKS_SEQ_COMPOSITE_ERROR);
}

/*
 * The pipeline: OP is latched for the next slot, whose D bus reads it as
 * the bundle the array then executes; slots_running counts the slots
 * since the core last ran no slot, up to 3. A slot that holds the core
 * steps it too: the stop transition at the end of the commit sets it to
 * 0, as for every other way a core stops.
 */
static void
advance_pipeline(slot_t *slot, uint8_t op)
{
	seq_core_t *next = slot->next;

	next->pipe_op = (uint8_t)(op & MASK_6);
	if (slot->core->slots_running < MAX_SLOTS_RUNNING)
		next->slots_running = (uint8_t)(slot->core->slots_running + 1);
}

/*
 * The datapath view of an executed word: MADDR, the chip select and the
 * I/O select's bits 9:0 after the word's own loads, the odd flip-flop as
 * it stands during the word, and the Y bus; the load bits, NEW PAGE,
 * bound_error and the marks were set where each was decided. The reset
 * word's view stays zero but for its marks, so its record is the idle
 * record.
 */
static void
fill_datapath_view(slot_t *slot)
{
	slot->view.ybus = slot->ybus;
	slot->view.maddr = slot->next->maddr_lines;
	slot->view.chip_select = slot->next->chip_select;
	slot->view.io_select = (uint16_t)(slot->next->io_select & MASK_10);
	slot->view.odd = slot->core->odd;
}

/*
 * Formation and lines: microword_form() fills the section and timing
 * records from the word and the view. A format-4 word latches the FPU
 * instruction's bits 19:0, after the Y-bus merge, as the op and FP
 * register's static field. The lines after the slot come from the delta
 * and the chips' counts its effects leave, by the function that forms the
 * committed lines.
 */
static void
finish_slot(slot_t *slot, const microword_t *formed)
{
	seq_core_t *next = slot->next;
	seq_effects_t *fx = slot->fx;
	cm2_seq_lines_t after;

	microword_form(formed, &slot->view, &fx->record, &fx->timing);
	seq_effects_bundle(fx);

	if (formed->lit_vert == MICROWORD_LIT_VERT_FP_STATIC)
		next->static_fp = fx->record.fields.fp_instr & MASK_20;

	seq_lines_form(next, slot->ififo_count, slot->ofifo_count, &after);
	seq_effects_lines(fx, &after, &slot->lines);
}

/*
 * Whether a 2910 instruction uses the test: the data sheet's JZ, JMAP,
 * RFCT, RPCT, LDCT and CONT ignore it [IDT410 p. 6; companion 2.2].
 */
static bool
instruction_tests(uint8_t instruction)
{
	switch (instruction) {
	case MICROWORD_SEQ_I_JZ:
	case MICROWORD_SEQ_I_JMAP:
	case MICROWORD_SEQ_I_RFCT:
	case MICROWORD_SEQ_I_RPCT:
	case MICROWORD_SEQ_I_LDCT:
	case MICROWORD_SEQ_I_CONT:
		return (false);
	default:
		return (true);
	}
}

/* The page mode after the word's ENC-FLD-A. */
static uint8_t
page_mode_after(const seq_core_t *core, const microword_t *w)
{
	switch (w->enc_fld_a) {
	case MICROWORD_ENC_FLD_A_PAGE_MODE_NORMAL:
		return (SEQ_PAGE_MODE_NORMAL);
	case MICROWORD_ENC_FLD_A_PAGE_MODE_FAULT_ALWAYS:
		return (SEQ_PAGE_MODE_FAULT_ALWAYS);
	case MICROWORD_ENC_FLD_A_PAGE_MODE_FAULT_NEVER:
		return (SEQ_PAGE_MODE_FAULT_NEVER);
	default:
		return (core->page_mode);
	}
}

/* NEW PAGE for a MADDR load under page_mode. */
static bool
new_page_signal(uint8_t page_mode, bool rows_differ)
{
	switch (page_mode) {
	case SEQ_PAGE_MODE_FAULT_ALWAYS:
		return (true);
	case SEQ_PAGE_MODE_FAULT_NEVER:
		return (false);
	default:
		return (rows_differ);
	}
}

/* Exchange a word's 16-bit halves, as the SWAP sources do. */
static uint32_t
swap_halves(uint32_t value)
{
	return ((value << 16) | (value >> 16));
}

/* The scratch counter's mask: the RAM's size is a power of two. */
static uint32_t
scratch_mask(const seq_memories_view_t *mem)
{
	return (mem->scratch_words - 1);
}

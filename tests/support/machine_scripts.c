/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Random scripts for the machine-level pairs (see machine_scripts.h).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <strings.h>

#include "seq/microword.h"
#include "support/machine_drive.h"
#include "support/machine_scripts.h"
#include "support/seq_fixture.h"
#include "support/seq_loops.h"

#define FIELD		SEQ_LOOPS_FIELD
#define PUT		SEQ_LOOPS_PUT

/* The loader's UCSR0 pulses (machine_drive.c): halting and starting. */
#define PULSE_WRITES		4
static const uint32_t halting_pulse[PULSE_WRITES] = { 0x1ce, 0x1cf, 0x1ce,
    0x1c8 };
static const uint32_t starting_pulse[PULSE_WRITES] = { 0x1ce, 0x1cf, 0x1ce,
    0x1c1 };

/*
 * How the sequencers of a script's machine are grouped and regrouped:
 * the count, and how the pair brings them up, which also tells how they
 * are regrouped: MACHINE_PAIR_APART, each core alone, for programs of
 * their own; MACHINE_PAIR_EACH, one gang, for copies of one program;
 * MACHINE_PAIR_SHARED on a machine of one sequencer, never regrouped.
 */
typedef struct grouping {
	uint32_t		sequencers;
	machine_pair_bring_up_t	bring_up;
} grouping_t;

/*
 * The truth table (ALU-SF) of the LOADB that each core's copy of a gang
 * workload issues, one per core, so that the members' section records
 * differ while their control flow and FIFO traffic agree. No waiting
 * word issues it, so a gang's wait stays idle for idle skipping.
 */
static const uint32_t section_truth_table[CM2_ARRAY_MAX_SECTIONS] = {
	0xcc, 0xaa, 0xf0, 0x96
};

void
machine_script_copy_loop(seq_loops_program_t *program)
{
	bzero(program, sizeof(*program));
	PUT(program, 0, 0, FIELD(SEQ_I, MICROWORD_SEQ_I_CJP),
	    FIELD(INVT_BR, 1), FIELD(BR_CNTL, MICROWORD_BR_CNTL_IFOR),
	    FIELD(NA_SF, 0));
	PUT(program, 0, 1,
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_IFIFO),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_OFIFO),
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_POP_IFIFO),
	    SEQ_LOOPS_JUMP(0));
}

/*
 * The copy loop of machine_script_copy_loop() in each core's store of a
 * gang of sequencers, the word that moves an input word to the output
 * FIFO issuing the core's LOADB.
 */
static void
gang_copy_loops(seq_loops_program_t *program, uint32_t sequencers)
{
	bzero(program, sizeof(*program));
	for (uint32_t core = 0; core < sequencers; core++) {
		PUT(program, core, 0, FIELD(SEQ_I, MICROWORD_SEQ_I_CJP),
		    FIELD(INVT_BR, 1), FIELD(BR_CNTL, MICROWORD_BR_CNTL_IFOR),
		    FIELD(NA_SF, 0));
		PUT(program, core, 1,
		    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_IFIFO),
		    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
		    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_OFIFO),
		    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_POP_IFIFO),
		    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADB),
		    FIELD(ALU_SF, section_truth_table[core]),
		    SEQ_LOOPS_JUMP(0));
	}
}

/*
 * A loop that writes memory, in each core's store: it waits for an
 * input word (address 0), loads MADDR with it through the 2901, D plus
 * zero (1), loads a value of the core's own into A with a LOADI formed
 * from FLAG and ALU-SF (2) and stores it at MADDR (3), so that the
 * memory a pair compares holds what each section wrote where the host
 * said. The words follow test_machine.c's probe routine, which pins
 * them on every board.
 */
static void
store_loops(seq_loops_program_t *program, uint32_t sequencers)
{
	bzero(program, sizeof(*program));
	for (uint32_t core = 0; core < sequencers; core++) {
		uint32_t value = section_truth_table[core];

		PUT(program, core, 0, FIELD(SEQ_I, MICROWORD_SEQ_I_CJP),
		    FIELD(INVT_BR, 1), FIELD(BR_CNTL, MICROWORD_BR_CNTL_IFOR),
		    FIELD(NA_SF, 0));
		PUT(program, core, 1,
		    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_IFIFO),
		    FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_DZ),
		    FIELD(DP_ALU, MICROWORD_DP_ALU_ADD),
		    FIELD(LD_MADDR, MICROWORD_LD_MADDR_MADDR),
		    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_POP_IFIFO));
		PUT(program, core, 2,
		    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADI),
		    FIELD(FLAG, value & 0xfu), FIELD(ALU_SF, value >> 4));
		PUT(program, core, 3,
		    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_STORE), FIELD(FLAG, 7),
		    FIELD(WE_CNTL, MICROWORD_WE_CNTL_HI_LO),
		    FIELD(CLK_CNTL, MICROWORD_CLK_CNTL_7_TICK),
		    SEQ_LOOPS_JUMP(0));
	}
}

/* The dispatch loop's words in core's store, marked as given. */
static void
put_dispatch_loop(seq_loops_program_t *program, uint32_t core,
    bool marked)
{
	PUT(program, core, 0, FIELD(SEQ_I, MICROWORD_SEQ_I_CJP),
	    FIELD(INVT_BR, 1), FIELD(BR_CNTL, MICROWORD_BR_CNTL_IFOR),
	    FIELD(NA_SF, 0),
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_IFIFO_UPPER),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_DISPATCH));
	PUT(program, core, 1, FIELD(SEQ_I, MICROWORD_SEQ_I_CJS),
	    FIELD(INVT_BR, 1),
	    FIELD(BR_BUS_SRC_SEL, MICROWORD_BR_BUS_SRC_SEL_DISPATCH),
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_POP_IFIFO),
	    FIELD(WCS_SP_4, marked ? 1 : 0));
	PUT(program, core, 2, SEQ_LOOPS_JUMP(0));
	for (uint32_t i = 0; i < MACHINE_SCRIPT_MACRO_ROUTINES; i++)
		PUT(program, core, (uint16_t)(MACHINE_SCRIPT_MACRO_FIRST + i),
		    FIELD(SEQ_I, MICROWORD_SEQ_I_CRTN), FIELD(INVT_BR, 1));
}

void
machine_script_dispatch_loop(seq_loops_program_t *program, bool marked)
{
	bzero(program, sizeof(*program));
	put_dispatch_loop(program, 0, marked);
}

/* The marked dispatch loop in each core's store of a gang. */
static void
dispatch_loops(seq_loops_program_t *program, uint32_t sequencers)
{
	bzero(program, sizeof(*program));
	for (uint32_t core = 0; core < sequencers; core++)
		put_dispatch_loop(program, core, true);
}

/*
 * Make each push of a built script a request for one of the dispatch
 * loop's routines, keeping its low 20 bits, so that every call the loop
 * makes lands on a routine that returns.
 */
static void
make_requests(machine_script_t *script)
{
	for (size_t i = 0; i < script->pair.count; i++) {
		machine_pair_step_t *step = &script->steps[i];

		if (step->kind != MACHINE_PAIR_PUSH)
			continue;
		step->value = MACHINE_SCRIPT_REQUEST(
		    MACHINE_SCRIPT_MACRO_FIRST + (step->value >> 20) %
		    MACHINE_SCRIPT_MACRO_ROUTINES) | (step->value & 0xfffffu);
	}
}

/*
 * A core that jumps to itself and leaves the input FIFO alone: core 0's
 * at address 0 on a machine of one sequencer; on a gang each core's at
 * address 1, after a word at address 0 that issues the core's LOADB
 * whenever a start pulse releases the core.
 */
static void
pop_nothing(seq_loops_program_t *program, uint32_t sequencers)
{
	bzero(program, sizeof(*program));
	if (sequencers == 1) {
		PUT(program, 0, 0, SEQ_LOOPS_JUMP(0));
		return;
	}
	for (uint32_t core = 0; core < sequencers; core++) {
		PUT(program, core, 0,
		    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADB),
		    FIELD(ALU_SF, section_truth_table[core]));
		PUT(program, core, 1, SEQ_LOOPS_JUMP(1));
	}
}

/*
 * A random loop program for each core, entered through a jump at address
 * 0, where the start pulse releases the core; the program's starting
 * registers are not installed on a machine, so the outer code's own load
 * sets the count.
 */
static void
random_loops(uint64_t *rng, seq_loops_program_t *program,
    uint32_t sequencers)
{
	bzero(program, sizeof(*program));
	for (uint32_t core = 0; core < sequencers; core++) {
		seq_loops_random_program(rng, core, program);
		PUT(program, core, 0,
		    SEQ_LOOPS_JUMP(program->registers[core].next_address));
	}
}

/*
 * The address scan's shape over rows that hold zero, one loop for every
 * core so that a gang runs it together: at ACTIVE_HEAD count register
 * reg up, compare it with bound and leave when they are equal, LOADB and
 * LOADA the row it addresses, address ACTIVE_STORE_ROW and STORE flag 7
 * there, save the global line and jump back; the exit loads reg with 0
 * and enters the loop again. Address 0, where the start pulse releases a
 * core, enters it. Every pass after a core's first leaves the array as
 * it found it, so the loop is eligible for an active summary with reg
 * varying; reg and bound are drawn.
 */
#define ACTIVE_HEAD		0x40
#define ACTIVE_EXIT		0x60
#define ACTIVE_STORE_ROW	0x173

static void
active_loops(uint64_t *rng, seq_loops_program_t *program,
    uint32_t sequencers)
{
	static const uint32_t regs[] = { 37, 39, 40, 45 };
	uint32_t reg = regs[seq_fixture_random(rng) % CM2_NITEMS(regs)];
	uint32_t bound = 64 + (uint32_t)(seq_fixture_random(rng) % 4000);

	bzero(program, sizeof(*program));
	for (uint32_t core = 0; core < sequencers; core++) {
		PUT(program, core, 0, SEQ_LOOPS_JUMP(ACTIVE_HEAD));
		PUT(program, core, ACTIVE_HEAD, SEQ_LOOPS_COUNT_UP(reg));
		PUT(program, core, ACTIVE_HEAD + 1,
		    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32),
		    FIELD(LIT, bound),
		    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
		    FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_DA),
		    FIELD(DP_ALU, MICROWORD_DP_ALU_EXOR), FIELD(DP_A, reg),
		    FIELD(DP_DESTINATION, MICROWORD_DP_DESTINATION_NOP));
		PUT(program, core, ACTIVE_HEAD + 2,
		    SEQ_LOOPS_BRANCH(MICROWORD_BR_CNTL_ADDR_ZERO, 0,
		    ACTIVE_EXIT));
		PUT(program, core, ACTIVE_HEAD + 3,
		    FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_ZA),
		    FIELD(DP_ALU, MICROWORD_DP_ALU_OR), FIELD(DP_A, reg),
		    FIELD(DP_DESTINATION, MICROWORD_DP_DESTINATION_NOP),
		    FIELD(LD_MADDR, MICROWORD_LD_MADDR_MADDR),
		    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADB));
		PUT(program, core, ACTIVE_HEAD + 4,
		    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADA));
		PUT(program, core, ACTIVE_HEAD + 5,
		    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_20),
		    FIELD(LIT_20_SF, ACTIVE_STORE_ROW),
		    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
		    FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_DZ),
		    FIELD(DP_ALU, MICROWORD_DP_ALU_ADD),
		    FIELD(LD_MADDR, MICROWORD_LD_MADDR_MADDR));
		PUT(program, core, ACTIVE_HEAD + 6,
		    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_STORE), FIELD(FLAG, 7),
		    FIELD(WE_CNTL, MICROWORD_WE_CNTL_HI_LO),
		    FIELD(CLK_CNTL, MICROWORD_CLK_CNTL_7_TICK));
		PUT(program, core, ACTIVE_HEAD + 7,
		    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_SAVE_GLOBAL),
		    SEQ_LOOPS_JUMP(ACTIVE_HEAD));
		PUT(program, core, ACTIVE_EXIT, SEQ_LOOPS_LOAD(reg, 0));
		PUT(program, core, ACTIVE_EXIT + 1,
		    SEQ_LOOPS_JUMP(ACTIVE_HEAD));
	}
}

void
machine_script_append(machine_script_t *script, machine_pair_kind_t kind,
    uint32_t offset, uint32_t value, uint64_t amount)
{
	machine_pair_step_t *step;

	if (script->pair.count == MACHINE_SCRIPT_STEPS_MAX)
		return;
	step = &script->steps[script->pair.count++];
	step->kind = kind;
	step->offset = offset;
	step->value = value;
	step->amount = amount;
}

/*
 * Whether a script pulses resets, and whether pushes come inside a
 * pulse, where they meet a core in reset and stop the run with
 * push-in-reset.
 */
typedef enum resets {
	NO_RESETS,
	RESETS,
	RESETS_WITH_PUSHES
} resets_t;

/*
 * A pulse's four writes; with pushes, half the time one to three pushes
 * follow its first write, which holds the core in reset, so that pushes
 * meet a core in reset.
 */
static void
append_pulse(uint64_t *rng, machine_script_t *script,
    const uint32_t pulse[PULSE_WRITES], resets_t resets)
{
	uint64_t pushes = 0;

	if (resets == RESETS_WITH_PUSHES && seq_fixture_random(rng) % 2 != 0)
		pushes = 1 + seq_fixture_random(rng) % 3;

	for (size_t i = 0; i < PULSE_WRITES; i++) {
		machine_script_append(script, MACHINE_PAIR_WRITE,
		    MACHINE_DRIVE_UCSR0, pulse[i], 0);
		for (uint64_t k = 0; i == 0 && k < pushes; k++)
			machine_script_append(script, MACHINE_PAIR_PUSH, 0,
			    (uint32_t)seq_fixture_random(rng), 0);
	}
}

/*
 * A run of up to extent->run_ns, and one time in eight of up to
 * extent->long_run_ns, long enough for idle skipping to cross many
 * periods.
 */
static uint64_t
random_run_ns(uint64_t *rng, const machine_script_extent_t *extent)
{
	uint64_t longest = seq_fixture_random(rng) % 8 == 0 ?
	    extent->long_run_ns : extent->run_ns;

	return (1 + seq_fixture_random(rng) % longest);
}

/*
 * How long after the last completion the posting pair stamps an access:
 * half the time at once, otherwise up to 3 us later.
 */
static uint64_t
random_delay_ns(uint64_t *rng)
{
	if (seq_fixture_random(rng) % 2 == 0)
		return (0);
	return (seq_fixture_random(rng) % 3000);
}

/*
 * A push of a random word at a random delay. The word is drawn before
 * the delay, in statements of their own, so that every compiler draws a
 * script the same way.
 */
static void
append_push(uint64_t *rng, machine_script_t *script)
{
	uint32_t word = (uint32_t)seq_fixture_random(rng);
	uint64_t delay_ns = random_delay_ns(rng);

	machine_script_append(script, MACHINE_PAIR_PUSH, 0, word, delay_ns);
}

/*
 * One of the nine plain steps, by pick below 9: an output-FIFO read
 * (picks 0 and 1), an HSTAT read (2), a CSR read (3), a run (4 to 6) or
 * a slot step (7 and 8). Picks 2 to 8 leave the FIFOs alone.
 */
#define PLAIN_STEPS		9
#define FIRST_QUIET_STEP	2

static void
append_plain_step(uint64_t *rng, machine_script_t *script,
    const machine_script_extent_t *extent, unsigned int pick)
{
	switch (pick) {
	case 0:
	case 1:
		machine_script_append(script, MACHINE_PAIR_READ,
		    MACHINE_DRIVE_FIFO, 0, random_delay_ns(rng));
		break;
	case 2:
		machine_script_append(script, MACHINE_PAIR_READ,
		    MACHINE_DRIVE_HSTAT, 0, random_delay_ns(rng));
		break;
	case 3:
		machine_script_append(script, MACHINE_PAIR_READ,
		    MACHINE_DRIVE_CSR, 0, random_delay_ns(rng));
		break;
	case 4:
	case 5:
	case 6:
		machine_script_append(script, MACHINE_PAIR_RUN, 0, 0,
		    random_run_ns(rng, extent));
		break;
	default:
		machine_script_append(script, MACHINE_PAIR_STEP, 0, 0,
		    1 + seq_fixture_random(rng) % 64);
		break;
	}
}

/* An R0 write that parks the sequencers of parked, at a random delay. */
static void
append_r0(uint64_t *rng, machine_script_t *script, uint32_t parked)
{
	machine_script_append(script, MACHINE_PAIR_WRITE, MACHINE_DRIVE_R0,
	    machine_drive_r0_parked(parked), random_delay_ns(rng));
}

/*
 * The shapes of a regrouping. Cores apart are left alone in turn, one
 * chosen at random in host 0's write group and every other parked; one
 * time in eight a random set is parked instead, which may join cores
 * that run programs of their own.
 *
 * A gang mostly has a window: a split, one member left alone or a
 * random set parked; one to three steps that leave the FIFOs alone, so
 * that the parked members run on as the others do; and a rejoin, which
 * finds the gang in step. One window in three also pushes a word, which
 * reaches the members in host 0's write group alone, so that its rejoin
 * joins cores out of step and stops with gang-skew, unless the split
 * parked no member. One time in four the regrouping is a lone R0 write
 * instead, a rejoin or a split, after which the script's traffic may
 * reach some members only until a later rejoin.
 */
typedef enum regrouping {
	APART_ONE_ALONE,	/* cores apart: one left alone */
	APART_SOME_PARKED,	/* cores apart: a random set parked */
	GANG_REJOIN,		/* a gang's lone rejoin */
	GANG_SPLIT,		/* a gang's lone split */
	GANG_WINDOW_PUSH,	/* a gang's window, pushing inside */
	GANG_WINDOW		/* a gang's window, quiet */
} regrouping_t;

/* The shape a draw of form below 8 picks, at the odds above. */
static regrouping_t
regrouping_shape(const grouping_t *grouping, uint64_t form)
{
	if (grouping->bring_up == MACHINE_PAIR_APART)
		return (form == 0 ? APART_SOME_PARKED : APART_ONE_ALONE);
	if (form == 0)
		return (GANG_REJOIN);
	if (form == 1)
		return (GANG_SPLIT);
	if (form < 4)
		return (GANG_WINDOW_PUSH);
	return (GANG_WINDOW);
}

/*
 * A gang's window: the R0 write that parks the members of split, the
 * quiet steps with a push before one of them if push, and the rejoin.
 */
static void
append_window(uint64_t *rng, machine_script_t *script,
    const machine_script_extent_t *extent, uint32_t split, bool push)
{
	uint64_t quiet_steps, push_at;

	append_r0(rng, script, split);
	quiet_steps = 1 + seq_fixture_random(rng) % 3;
	/* The quiet step before which the window pushes, or none. */
	push_at = push ? seq_fixture_random(rng) % quiet_steps : UINT64_MAX;
	for (uint64_t k = 0; k < quiet_steps; k++) {
		unsigned int quiet_pick;

		if (k == push_at)
			append_push(rng, script);
		quiet_pick = FIRST_QUIET_STEP + (unsigned int)
		    (seq_fixture_random(rng) % (PLAIN_STEPS - FIRST_QUIET_STEP));
		append_plain_step(rng, script, extent, quiet_pick);
	}
	append_r0(rng, script, 0);
}

/*
 * A regrouping of the sequencers of grouping, of a random shape. Its
 * parameters are drawn for every regrouping, whichever of them its
 * shape uses, and the shape last.
 */
static void
append_regrouping(uint64_t *rng, machine_script_t *script,
    const machine_script_extent_t *extent, const grouping_t *grouping)
{
	uint32_t every = (UINT32_C(1) << grouping->sequencers) - 1;
	uint32_t alone = (uint32_t)(seq_fixture_random(rng) %
	    grouping->sequencers);
	uint32_t all_but_alone = every & ~(UINT32_C(1) << alone);
	/* Some sequencers, never all, maybe none. */
	uint32_t some = (uint32_t)(seq_fixture_random(rng) % every);
	/* A gang's split: all members but one, or some. */
	uint32_t split = seq_fixture_random(rng) % 2 == 0 ? all_but_alone :
	    some;
	regrouping_t shape = regrouping_shape(grouping,
	    seq_fixture_random(rng) % 8);

	switch (shape) {
	case APART_ONE_ALONE:
		append_r0(rng, script, all_but_alone);
		break;
	case APART_SOME_PARKED:
		append_r0(rng, script, some);
		break;
	case GANG_REJOIN:
		append_r0(rng, script, 0);
		break;
	case GANG_SPLIT:
		append_r0(rng, script, split);
		break;
	case GANG_WINDOW_PUSH:
	case GANG_WINDOW:
		append_window(rng, script, extent, split,
		    shape == GANG_WINDOW_PUSH);
		break;
	}
}

/*
 * A script of count random steps for the script's program. Each step is
 * drawn by weight: a push push_weight, each of the nine plain steps 1,
 * with resets a halting pulse or the starting pulse that follows it 1,
 * and on several sequencers a regrouping 1. The script ends running.
 */
static void
random_script(uint64_t *rng, machine_script_t *script,
    const machine_script_extent_t *extent, size_t count,
    unsigned int push_weight, resets_t resets, const grouping_t *grouping)
{
	unsigned int reset_weight = resets != NO_RESETS ? 1 : 0;
	unsigned int regroup_weight = grouping->sequencers > 1 ? 1 : 0;
	unsigned int weights = push_weight + PLAIN_STEPS + reset_weight +
	    regroup_weight;
	bool halted = false;

	script->pair.program = &script->program;
	script->pair.steps = script->steps;
	script->pair.count = 0;
	while (script->pair.count < count) {
		unsigned int pick = (unsigned int)(seq_fixture_random(rng) %
		    weights);

		if (pick < push_weight) {
			append_push(rng, script);
			continue;
		}
		pick -= push_weight;
		if (pick < PLAIN_STEPS) {
			append_plain_step(rng, script, extent, pick);
			continue;
		}
		pick -= PLAIN_STEPS;
		if (pick < reset_weight) {
			append_pulse(rng, script, halted ? starting_pulse :
			    halting_pulse, resets);
			halted = !halted;
			continue;
		}
		append_regrouping(rng, script, extent, grouping);
	}
	if (halted)
		append_pulse(rng, script, starting_pulse, resets);
}

/*
 * On a machine of one sequencer each workload is core 0's program,
 * brought up shared, with resets for the copy loop alone; on several
 * every workload pulses resets and regroups the sequencers, as
 * machine_scripts.h describes. Only the copy loop pushes inside a
 * pulse. The store loop draws its traffic at the copy loop's odds.
 */
void
machine_script_build(uint64_t *rng, machine_script_t *script,
    const machine_script_extent_t *extent,
    machine_script_workload_t workload, const cm2_partition_t *partition,
    size_t count, uint64_t microcycles, bool memory_at_end)
{
	grouping_t grouping = { .sequencers = partition != NULL ?
	    partition->sequencers : 1 };
	bool several = grouping.sequencers > 1;
	resets_t resets = several ? RESETS : NO_RESETS;

	if (!several)
		grouping.bring_up = MACHINE_PAIR_SHARED;
	else if (workload == MACHINE_SCRIPT_LOOPS)
		grouping.bring_up = MACHINE_PAIR_APART;
	else
		grouping.bring_up = MACHINE_PAIR_EACH;

	bzero(&script->pair, sizeof(script->pair));
	switch (workload) {
	case MACHINE_SCRIPT_COPY:
		if (several)
			gang_copy_loops(&script->program, grouping.sequencers);
		else
			machine_script_copy_loop(&script->program);
		random_script(rng, script, extent, count, 4,
		    RESETS_WITH_PUSHES, &grouping);
		break;
	case MACHINE_SCRIPT_POP_NOTHING:
		pop_nothing(&script->program, grouping.sequencers);
		random_script(rng, script, extent, count, 40, resets,
		    &grouping);
		break;
	case MACHINE_SCRIPT_LOOPS:
		random_loops(rng, &script->program, grouping.sequencers);
		random_script(rng, script, extent, count, 2, resets,
		    &grouping);
		break;
	case MACHINE_SCRIPT_STORES:
		store_loops(&script->program, grouping.sequencers);
		random_script(rng, script, extent, count, 4, resets,
		    &grouping);
		break;
	case MACHINE_SCRIPT_ACTIVE_LOOPS:
		active_loops(rng, &script->program, grouping.sequencers);
		random_script(rng, script, extent, count, 4, resets,
		    &grouping);
		break;
	case MACHINE_SCRIPT_DISPATCH:
		dispatch_loops(&script->program, grouping.sequencers);
		random_script(rng, script, extent, count, 4, resets,
		    &grouping);
		make_requests(script);
		break;
	}

	script->pair.partition = partition;
	script->pair.bring_up = grouping.bring_up;
	script->pair.microcycles = microcycles;
	script->pair.memory_at_end = memory_at_end;
}

/*
 * Whether a pulse's write of ucsr0 leaves the core in reset: every write
 * of a pulse but its last does.
 */
static bool
holds_reset(uint32_t ucsr0)
{
	return (ucsr0 != halting_pulse[PULSE_WRITES - 1] &&
	    ucsr0 != starting_pulse[PULSE_WRITES - 1]);
}

void
machine_script_end_at_budget(machine_script_t *script, uint64_t microcycles,
    uint64_t closing_run_ns)
{
	bool in_reset = false;
	size_t kept = 0;

	for (size_t i = 0; i < script->pair.count; i++) {
		const machine_pair_step_t *step = &script->steps[i];
		bool ucsr0 = step->kind == MACHINE_PAIR_WRITE &&
		    step->offset == MACHINE_DRIVE_UCSR0;

		if (ucsr0)
			in_reset = holds_reset(step->value);
		if (step->kind == MACHINE_PAIR_WRITE &&
		    step->offset == MACHINE_DRIVE_R0)
			continue;
		if (step->kind == MACHINE_PAIR_PUSH && in_reset)
			continue;
		script->steps[kept++] = *step;
	}
	script->pair.count = kept;
	script->pair.microcycles = microcycles;
	machine_script_append(script, MACHINE_PAIR_RUN, 0, 0, closing_run_ns);
}

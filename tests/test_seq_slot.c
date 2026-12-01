/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The sequencer's slot: seq_compute() and the slot's batch on words
 * planted in the control store, through the slot driver of
 * tests/support/seq_fixture.c, which computes every running core from the
 * same committed state, takes the samples a test hands in, counts the
 * monitor and commits.
 *
 * The cases follow design-sequencer.md section 11.2 for what a slot
 * decides alone: the reset word and the start, a halt and a resume, each
 * D source, Y destination and encoded control, the stops, the bank bits,
 * MADDR, bounds and NEW PAGE, traps and the trap image, breakpoints, the
 * FIFOs (with the copy loop of IF-TO-OF-FOREVER), the effects record, the
 * start of a macroinstruction, the performance monitor and the pipeline
 * registers. Three property tests close the file: compute is pure, its
 * result does not depend on what the word's read set leaves out, and
 * every committed state is canonical. The commit batches are tested in
 * test_seq_batch.c and the scheduler around the slot in test_seq_sched.c.
 */

#include <sys/types.h>
#include <sys/wait.h>

#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/bundle_gen.h>
#include <cm2/machine.h>
#include <cm2/microcode.h>

#include "harness.h"
#include "seq/microword.h"
#include "seq/seq.h"
#include "seq/seq_state_gen.h"
#include "seq/seq_units.h"
#include "support/schema_random.h"
#include "support/seq_fixture.h"

#define FIELD(name, value)	{ MICROWORD_FIELD_##name, (value) }
/*
 * Put a word whose fields are the arguments at addr of core. Every word
 * starts as CONT, NO-BOUNDS, LIT-VERT NA and DP-DESTINATION NOP, a word
 * that changes nothing but the next address; the arguments override.
 */
#define PUT(f, core, addr, ...)						\
	put_word((f), (core), (addr),					\
	    (const seq_field_value_t[]){ __VA_ARGS__ },			\
	    sizeof((const seq_field_value_t[]){ __VA_ARGS__ }) /	\
	    sizeof(seq_field_value_t))
/* An unconditional jump: CJP with condition 0 inverted. */
#define JUMP(target)							\
	FIELD(SEQ_I, MICROWORD_SEQ_I_CJP), FIELD(INVT_BR, 1),		\
	FIELD(NA_SF, (target))
#define MAX_FIELDS	32

/*
 * Where the tests plant the two-word copy loop of IF-TO-OF-FOREVER
 * (companion 4.5): a synthetic address, apart from every other word they
 * plant; the loop's behavior does not depend on it.
 */
#define COPY_LOOP	UINT32_C(0x3000)

static void
put_word(seq_fixture_t *f, uint32_t core, uint16_t addr,
    const seq_field_value_t *fields, size_t n)
{
	seq_field_value_t all[MAX_FIELDS] = {
		FIELD(SEQ_I, MICROWORD_SEQ_I_CONT),
		FIELD(BOUND_CHK, MICROWORD_BOUND_CHK_NO_BOUNDS),
		FIELD(LIT_VERT, MICROWORD_LIT_VERT_NA),
		FIELD(DP_DESTINATION, MICROWORD_DP_DESTINATION_NOP),
	};
	size_t defaults = 4;

	if (n > MAX_FIELDS - defaults)
		n = MAX_FIELDS - defaults;
	memcpy(all + defaults, fields, n * sizeof(*fields));
	seq_fixture_put(f, core, addr, all, defaults + n);
}

/* A word as put_word() builds it, raw, with even parity. */
static void
put_word_even_parity(seq_fixture_t *f, uint32_t core, uint16_t addr,
    const seq_field_value_t *fields, size_t n)
{
	uint8_t bit = microword_fields[MICROWORD_FIELD_ODD_PARITY].bit;
	cm2_microword_t raw;

	put_word(f, core, addr, fields, n);
	raw = seq_fixture_memories(f, core).raw[addr];
	raw.word[bit / 32] ^= UINT32_C(1) << (bit % 32);
	seq_fixture_put_raw(f, core, addr, &raw);
}

static bool
open_fixture(test_context_t *context, seq_fixture_t *f, uint32_t cores)
{
	cm2_error_t error = { 0 };

	return (TEST_REQUIRE_STATUS(context, seq_fixture_init(f, cores,
	    context->fastpaths, &error), CM2_OK, &error));
}

/* One slot without samples; returns whether it committed. */
static bool
slot(seq_fixture_t *f, seq_fixture_slot_t *r)
{
	return (seq_fixture_slot(f, NULL, r));
}

/*
 * Change one core's registers as a host write does, ending in the stop
 * transition; returns the transition's halt samples.
 */
static uint8_t
edit_core(seq_fixture_t *f, uint32_t core,
    void (*edit)(seq_core_t *, void *), void *arg)
{
	seq_core_t c = seq_fixture_core(f, core);

	edit(&c, arg);
	return (seq_fixture_host_write(f, core, &c));
}

/*
 * Change one core's registers as a restore does, slots_running
 * included, which no host write reaches; returns the restore's halt
 * samples.
 */
static uint8_t
restore_core_edit(seq_fixture_t *f, uint32_t core,
    void (*edit)(seq_core_t *, void *), void *arg)
{
	seq_core_t c = seq_fixture_core(f, core);

	edit(&c, arg);
	return (seq_fixture_set_core(f, core, &c));
}

static seq_core_t
core_of(const seq_fixture_t *f, uint32_t core)
{
	return (seq_fixture_core(f, core));
}

static bool
marked(const seq_fixture_slot_t *r, uint32_t core, uint32_t marks)
{
	return ((r->fx[core].record.seq_marks & marks) == marks);
}

/*
 * The reset word and the start at 0 [companion 4.8; IDT410 p. 6]: a core
 * made halted with reset_word_next set runs the reset word in its first
 * slot (jump to 0, the stack emptied, nothing written, nothing latched,
 * the idle record with seq-start-at-zero) and address 0 in its second.
 * slots_running counts 1, 2, 3 and stays at 3.
 */
static void
test_reset_word_start(test_context_t *context)
{
	seq_fixture_t f;
	seq_fixture_slot_t r;
	seq_core_t c;
	cm2_cycle_fields_t zero_fields;

	if (!open_fixture(context, &f, 1))
		return;
	c = core_of(&f, 0);
	TEST_CHECK(context, c.reset_word_next && !seq_core_running(&c),
	    "a created core is halted with the reset word pending");
	TEST_CHECK(context, !slot(&f, &r) && r.executed == 0,
	    "a halted core runs no slot");

	PUT(&f, 0, 0, FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32), FIELD(LIT, 0x55),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_SR));
	c.ucsr0_written |= SEQ_UCSR0_RUN;
	c.next_address = 0x1234;
	c.bank = 2;
	c.stack_depth = 5;
	c.reg[0] = 0xdeadbeef;
	c.ucsr1_latched = SEQ_UCSR1_STACK_FULL;
	(void)seq_fixture_set_core(&f, 0, &c);

	TEST_REQUIRE(context, slot(&f, &r), "the reset word's slot commits");
	bzero(&zero_fields, sizeof(zero_fields));
	c = core_of(&f, 0);
	TEST_CHECK(context, c.next_address == 0 && c.bank == 0 &&
	    c.stack_depth == 0 && !c.reset_word_next && c.reg[0] == 0xdeadbeef
	    && c.sr == 0 && c.ucsr1_latched == SEQ_UCSR1_STACK_FULL &&
	    c.slots_running == 1, "the reset word jumps to 0, empties the "
	    "stack and writes nothing");
	TEST_CHECK(context, r.fx[0].kinds == SEQ_FX_BUNDLE,
	    "the reset word has no effect but its bundle: 0x%x",
	    r.fx[0].kinds);
	TEST_CHECK(context, cm2_cycle_fields_equal(&r.fx[0].record.fields,
	    &zero_fields) && r.fx[0].record.chip_select == 0 &&
	    r.fx[0].record.provenance == 0 && r.fx[0].record.inferred == 0 &&
	    r.fx[0].record.seq_marks == (CM2_SEQ_MARKS_SEQ_START_AT_ZERO |
	    CM2_SEQ_MARKS_SEQ_BRANCH_TIMING), "the idle record, marked "
	    "seq-start-at-zero: marks 0x%x", r.fx[0].record.seq_marks);
	TEST_CHECK(context, r.fx[0].timing.clk_cntl == 0 &&
	    !r.fx[0].timing.ref_cntl && !r.fx[0].timing.sync_cntl &&
	    !r.fx[0].timing.new_page, "the reset word's timing record is 0");

	TEST_REQUIRE(context, slot(&f, &r), "address 0's slot commits");
	c = core_of(&f, 0);
	TEST_CHECK(context, c.next_address == 1 && c.sr == 0x55 &&
	    c.slots_running == 2, "address 0 executes in the second slot");
	(void)slot(&f, &r);
	(void)slot(&f, &r);
	c = core_of(&f, 0);
	TEST_CHECK(context, c.slots_running == 3, "slots_running stops at 3");
	seq_fixture_fini(&f);
}

static void
clear_run(seq_core_t *c, void *arg CM2_UNUSED)
{
	c->ucsr0_written &= ~SEQ_UCSR0_RUN;
}

static void
set_run(seq_core_t *c, void *arg CM2_UNUSED)
{
	c->ucsr0_written |= SEQ_UCSR0_RUN;
}

/*
 * Make core 0 halted with the reset word pending and RUN set, as reset
 * leaves it: no trap pending and traps disabled.
 */
static void
arm_reset_word(seq_fixture_t *f, seq_core_t *c)
{
	*c = core_of(f, 0);
	c->ucsr0_written |= SEQ_UCSR0_RUN;
	c->reset_word_next = true;
	c->slots_running = 0;
	c->trap_enable = false;
	c->trap_pending = false;
	c->trap_vector = 0;
	c->trap_address = 0;
	(void)seq_fixture_set_core(f, 0, c);
}

/*
 * The steps the reset word shares with every slot (reading
 * seq-start-at-zero) [companion 4.8]: the holding register refills and,
 * its ENC-FLD-A being 0, pops nothing; the trap logic decides a host
 * request, the only trap reset leaves possible; the sampled CM error
 * lines latch, and RESET ERROR holds them clear. Status keeps its
 * committed value, and PERF-MON, which reset does not clear, keeps the
 * monitor's one-slot count: after a last word with PERF-MON 2 the reset
 * word's slot and the slot after it both count, and the reset word marks
 * seq-pm-model.
 */
static void
test_reset_word_steps(test_context_t *context)
{
	seq_fixture_t f;
	seq_fixture_slot_t r;
	seq_samples_t samples;
	seq_core_t c;

	if (!open_fixture(context, &f, 1))
		return;
	PUT(&f, 0, 0, FIELD(SEQ_I, MICROWORD_SEQ_I_CONT));
	PUT(&f, 0, 1, FIELD(SEQ_I, MICROWORD_SEQ_I_CONT));

	/* Refill and status. */
	arm_reset_word(&f, &c);
	c.status.carry = true;
	c.status.negative = true;
	(void)seq_fixture_set_core(&f, 0, &c);
	TEST_REQUIRE(context, seq_fixture_push(&f, 0, 0x5150, true), "push");
	TEST_REQUIRE(context, slot(&f, &r), "the reset word commits");
	c = core_of(&f, 0);
	TEST_CHECK(context, c.ififo_head_full && c.ififo_head == 0x5150 &&
	    (r.fx[0].kinds & SEQ_FX_IFIFO_REFILL) != 0 &&
	    seq_fixture_ififo_count(&f, 0) == 0,
	    "the reset word refills the holding register");
	TEST_CHECK(context, c.status.carry && c.status.negative &&
	    !c.status.zero, "the reset word keeps status");

	/* A full holding register: nothing pops. */
	arm_reset_word(&f, &c);
	TEST_REQUIRE(context, seq_fixture_push(&f, 0, 0x6160, true), "push");
	TEST_REQUIRE(context, slot(&f, &r), "the reset word commits");
	c = core_of(&f, 0);
	TEST_CHECK(context, c.ififo_head_full && c.ififo_head == 0x5150 &&
	    (r.fx[0].kinds & (SEQ_FX_IFIFO_POP | SEQ_FX_IFIFO_REFILL)) == 0 &&
	    seq_fixture_ififo_count(&f, 0) == 1,
	    "the reset word pops nothing");

	/* A host request is decided, and taken by address 0's slot. */
	arm_reset_word(&f, &c);
	c.host_trap = 5;
	(void)seq_fixture_set_core(&f, 0, &c);
	TEST_REQUIRE(context, slot(&f, &r), "the reset word commits");
	c = core_of(&f, 0);
	TEST_CHECK(context, c.trap_pending && c.trap_vector == 5 &&
	    c.host_trap == 0 && c.trap_address == 0 &&
	    (r.fx[0].kinds & SEQ_FX_TRAP) != 0,
	    "the reset word decides the host's request");
	TEST_REQUIRE(context, slot(&f, &r), "address 0 commits");
	c = core_of(&f, 0);
	TEST_CHECK(context, c.next_address == 0xfff5 && c.bank == 3,
	    "address 0's slot takes vector 5: next 0x%x bank %u",
	    c.next_address, c.bank);

	/* The sampled error lines latch, unless RESET ERROR is set. */
	bzero(&samples, sizeof(samples));
	samples.taken = SEQ_SAMPLE_ERRORS;
	samples.cm_errors = 2;
	arm_reset_word(&f, &c);
	c.ucsr1_latched = 0;
	(void)seq_fixture_set_core(&f, 0, &c);
	TEST_REQUIRE(context, seq_fixture_slot(&f, &samples, &r),
	    "the reset word commits");
	TEST_CHECK(context, core_of(&f, 0).ucsr1_latched ==
	    SEQ_UCSR1_CM_UPPER && (r.fx[0].kinds & SEQ_FX_ERROR_LATCH) != 0 &&
	    marked(&r, 0, CM2_SEQ_MARKS_SEQ_CM_ERROR_HALVES),
	    "the reset word latches the half-1 line: 0x%x",
	    core_of(&f, 0).ucsr1_latched);
	arm_reset_word(&f, &c);
	c.ucsr1_latched = 0;
	c.ucsr0_written |= SEQ_UCSR0_RESET_ERROR;
	(void)seq_fixture_set_core(&f, 0, &c);
	TEST_REQUIRE(context, seq_fixture_slot(&f, &samples, &r),
	    "the reset word commits");
	TEST_CHECK(context, core_of(&f, 0).ucsr1_latched == 0 &&
	    (r.fx[0].kinds & SEQ_FX_ERROR_LATCH) == 0,
	    "RESET ERROR holds the latches clear in the reset word's slot");

	/* The monitor's one-slot count survives the reset word. */
	PUT(&f, 0, 100, FIELD(PERF_MON,
	    MICROWORD_PERF_MON_INCREMENT_COUNTER));
	seq_fixture_run_at(&f, 0, 100);
	TEST_REQUIRE(context, slot(&f, &r), "the PERF-MON 2 word commits");
	arm_reset_word(&f, &c);
	c.ucsr0_written &= ~SEQ_UCSR0_RESET_ERROR;
	c.pm_count = 40;
	(void)seq_fixture_set_core(&f, 0, &c);
	TEST_REQUIRE(context, slot(&f, &r), "the reset word commits");
	c = core_of(&f, 0);
	TEST_CHECK(context, c.pm_count == 41 && c.pm_next == SEQ_PM_NEXT_SLOT &&
	    marked(&r, 0, CM2_SEQ_MARKS_SEQ_PM_MODEL),
	    "the reset word's slot counts, keeps the flag and marks it: "
	    "count %llu", (unsigned long long)c.pm_count);
	TEST_REQUIRE(context, slot(&f, &r), "address 0 commits");
	TEST_REQUIRE(context, slot(&f, &r), "address 1 commits");
	c = core_of(&f, 0);
	TEST_CHECK(context, c.pm_count == 42 && c.pm_next == SEQ_PM_NEXT_NONE,
	    "the slot after the reset word counts once more: count %llu",
	    (unsigned long long)c.pm_count);
	seq_fixture_fini(&f);
}

/*
 * A halt and a resume run on at next_address, without the reset word.
 * The host write that halts keeps the core's slots_running, which the
 * stop transition then clears.
 */
static void
test_halt_resume(test_context_t *context)
{
	seq_fixture_t f;
	seq_fixture_slot_t r;

	if (!open_fixture(context, &f, 1))
		return;
	PUT(&f, 0, 10, FIELD(SEQ_I, MICROWORD_SEQ_I_CONT));
	PUT(&f, 0, 11, FIELD(SEQ_I, MICROWORD_SEQ_I_CONT));
	seq_fixture_run_at(&f, 0, 10);
	(void)slot(&f, &r);
	TEST_REQUIRE(context, core_of(&f, 0).slots_running == 1,
	    "one slot ran: %u", core_of(&f, 0).slots_running);
	TEST_CHECK(context, edit_core(&f, 0, clear_run, NULL) == 0x1 &&
	    core_of(&f, 0).slots_running == 0,
	    "the halt takes a halt sample and clears slots_running: %u",
	    core_of(&f, 0).slots_running);
	TEST_CHECK(context, !slot(&f, &r) && r.executed == 0,
	    "a halted core runs no slot");
	(void)edit_core(&f, 0, set_run, NULL);
	TEST_REQUIRE(context, slot(&f, &r), "the resumed slot commits");
	TEST_CHECK(context, core_of(&f, 0).next_address == 12 &&
	    r.fx[0].record.seq_marks == 0,
	    "the resume executes 11, not the reset word: next 0x%x marks "
	    "0x%x", core_of(&f, 0).next_address, r.fx[0].record.seq_marks);
	seq_fixture_fini(&f);
}

/*
 * Each D-bus source, seen through the bypass in the shift register
 * [companion 3.5; rev-4-uwdefs, DBUS SRC SEL]. The holding register is
 * empty and still returns its last word.
 */
static void
test_dbus_sources(test_context_t *context)
{
	static const struct {
		uint8_t		source;
		uint32_t	lit_vert;
		uint32_t	expected;
		uint32_t	marks;
	} table[] = {
		{ MICROWORD_DBUS_SRC_SEL_IFIFO_SWAP, 3, 0x56781234,
		    CM2_SEQ_MARKS_SEQ_IFIFO_MODEL },
		{ MICROWORD_DBUS_SRC_SEL_IFIFO, 3, 0x12345678,
		    CM2_SEQ_MARKS_SEQ_IFIFO_MODEL },
		{ MICROWORD_DBUS_SRC_SEL_IFIFO_UPPER, 3, 0x123,
		    CM2_SEQ_MARKS_SEQ_IFIFO_MODEL },
		{ MICROWORD_DBUS_SRC_SEL_MADDR_REGISTER, 3, 0xabcde, 0 },
		/* chip select, I/O select 1:0, CLK 5, REF 1, SYNC 0 */
		{ MICROWORD_DBUS_SRC_SEL_CHIP_SEL, 3,
		    0x1abc | (3u << 13) | (5u << 26) | (1u << 30),
		    CM2_SEQ_MARKS_SEQ_DBUS_LAYOUTS },
		{ MICROWORD_DBUS_SRC_SEL_RDATA_SWAP, 3, 0x5a5a0000,
		    CM2_SEQ_MARKS_SEQ_RDATA_PARITY },
		{ MICROWORD_DBUS_SRC_SEL_RDATA, 3, 0x5a5a,
		    CM2_SEQ_MARKS_SEQ_RDATA_PARITY },
		{ MICROWORD_DBUS_SRC_SEL_SCRATCH_RAM_ADDR, 3, 7, 0 },
		{ MICROWORD_DBUS_SRC_SEL_SCRATCH_RAM_SWAP, 3, 0xbabecafe, 0 },
		{ MICROWORD_DBUS_SRC_SEL_SCRATCH_RAM, 3, 0xcafebabe, 0 },
		{ MICROWORD_DBUS_SRC_SEL_SR, 3, 0x0f0f0f0f, 0 },
		{ MICROWORD_DBUS_SRC_SEL_LIT, MICROWORD_LIT_VERT_LIT_32,
		    0xdeadbeef, 0 },
		{ MICROWORD_DBUS_SRC_SEL_LIT, MICROWORD_LIT_VERT_LIT_20,
		    0xdbeef, 0 },
		{ MICROWORD_DBUS_SRC_SEL_LIT, MICROWORD_LIT_VERT_LIT_16,
		    0xbeef, 0 },
		{ MICROWORD_DBUS_SRC_SEL_OP, 3, (0x12345u << 6) | 0x2a,
		    CM2_SEQ_MARKS_SEQ_DBUS_LAYOUTS },
		{ MICROWORD_DBUS_SRC_SEL_PM_LOW, 3, 0x12345678,
		    CM2_SEQ_MARKS_SEQ_PM_MODEL },
		{ MICROWORD_DBUS_SRC_SEL_PM_HI, 3, 0xab,
		    CM2_SEQ_MARKS_SEQ_PM_MODEL },
	};
	seq_fixture_t f;
	seq_fixture_slot_t r;
	seq_samples_t samples;
	seq_core_t c;

	if (!open_fixture(context, &f, 1))
		return;
	f.timing.pending[0].clk_cntl = 5;
	f.timing.pending[0].ref_cntl = true;
	seq_fixture_scratch_write(&f, 0, 7, 0xcafebabe, true);
	bzero(&samples, sizeof(samples));
	samples.taken = SEQ_SAMPLE_READ_DATA;
	samples.read_data = 0x5a5a;

	for (size_t i = 0; i < CM2_NITEMS(table); i++) {
		uint32_t lit = table[i].lit_vert == MICROWORD_LIT_VERT_LIT_32 ?
		    0xdeadbeef : table[i].lit_vert == MICROWORD_LIT_VERT_LIT_20 ?
		    0xdbeef : 0xbeef;

		PUT(&f, 0, 100, FIELD(DBUS_SRC_SEL, table[i].source),
		    FIELD(LIT_VERT, table[i].lit_vert),
		    FIELD(LIT, table[i].lit_vert == 3 ? 0 : lit),
		    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
		    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_SR));
		c = core_of(&f, 0);
		c.ififo_head = 0x12345678;
		c.ififo_head_full = false;
		c.maddr_lines = 0xabcde;
		c.chip_select = 0x1abc;
		c.io_select = 0xfff3;
		c.scratch_counter = 7;
		c.sr = 0x0f0f0f0f;
		c.static_fp = 0x12345;
		c.pipe_op = 0x2a;
		c.pm_count = UINT64_C(0xab12345678);
		c.ucsr0_written |= SEQ_UCSR0_RUN;
		c.reset_word_next = false;
		c.slots_running = 3;
		(void)seq_fixture_set_core(&f, 0, &c);
		seq_fixture_run_at(&f, 0, 100);

		TEST_REQUIRE(context, seq_fixture_slot(&f, &samples, &r),
		    "source %u commits", table[i].source);
		TEST_CHECK(context, core_of(&f, 0).sr == table[i].expected,
		    "source %u (format %u): D 0x%08x, expected 0x%08x",
		    table[i].source, table[i].lit_vert, core_of(&f, 0).sr,
		    table[i].expected);
		TEST_CHECK(context, marked(&r, 0, table[i].marks),
		    "source %u's marks 0x%x", table[i].source,
		    r.fx[0].record.seq_marks);
		TEST_CHECK(context, (r.needed[0] == SEQ_SAMPLE_READ_DATA) ==
		    (table[i].source == MICROWORD_DBUS_SRC_SEL_RDATA ||
		    table[i].source == MICROWORD_DBUS_SRC_SEL_RDATA_SWAP),
		    "only the read-data sources need the sample");
	}

	PUT(&f, 0, 100,
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_DIAGNOSTICS));
	seq_fixture_run_at(&f, 0, 100);
	TEST_CHECK(context, !slot(&f, &r) &&
	    r.fx[0].stop.reason == CM2_SEQ_STOP_DIAGNOSTICS_REGISTER,
	    "the diagnostics register stops");
	TEST_CHECK(context, strcmp(r.stop_text,
	    "sequencer 0 reads the diagnostics register at 0x00064") == 0,
	    "the diagnostics register's message: %s", r.stop_text);
	seq_fixture_fini(&f);
}

/* A scratch word with bad parity read on the D bus latches bit 15. */
static void
test_scratch_parity(test_context_t *context)
{
	seq_fixture_t f;
	seq_fixture_slot_t r;

	if (!open_fixture(context, &f, 1))
		return;
	seq_fixture_scratch_write(&f, 0, 0, 0, false);
	PUT(&f, 0, 100,
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_SCRATCH_RAM));
	seq_fixture_run_at(&f, 0, 100);
	TEST_REQUIRE(context, slot(&f, &r), "the read commits");
	TEST_CHECK(context, core_of(&f, 0).ucsr1_latched ==
	    SEQ_UCSR1_SCRATCH_PARITY && (r.fx[0].kinds &
	    SEQ_FX_ERROR_LATCH) != 0, "scratch parity latched");
	seq_fixture_fini(&f);
}

/*
 * Each Y destination from the bypassed literal 0x89abcdef [companion
 * 3.5], and the time-sharing load's mark only when D and Y bits 2:0
 * differ [research survey 27, finding 5].
 */
static void
test_ybus_destinations(test_context_t *context)
{
	const uint32_t v = 0x89abcdef;
	seq_fixture_t f;
	seq_fixture_slot_t r;
	seq_core_t c;

	if (!open_fixture(context, &f, 1))
		return;
	for (uint8_t dest = 4; dest < 16; dest++) {
		bool defined = dest <= MICROWORD_YBUS_DEST_SEL_TIME_SHARE ||
		    dest >= MICROWORD_YBUS_DEST_SEL_PM_LOW;

		PUT(&f, 0, 100,
		    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
		    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32), FIELD(LIT, v),
		    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
		    FIELD(YBUS_DEST_SEL, dest));
		c = core_of(&f, 0);
		c.pm_count = UINT64_C(0x5500000000) | 0x11111111;
		(void)seq_fixture_set_core(&f, 0, &c);
		seq_fixture_run_at(&f, 0, 100);
		if (!defined) {
			TEST_CHECK(context, !slot(&f, &r) &&
			    r.fx[0].stop.reason ==
			    CM2_SEQ_STOP_UNDEFINED_MICROWORD &&
			    strstr(r.stop_text, "YBUS-DEST-SEL") != NULL,
			    "undefined destination %u stops, explained: %s",
			    dest, r.stop_text);
			continue;
		}
		TEST_REQUIRE(context, slot(&f, &r), "destination %u", dest);
		c = core_of(&f, 0);
		switch (dest) {
		case MICROWORD_YBUS_DEST_SEL_CHIP_SEL:
			TEST_CHECK(context, c.chip_select == (v & 0x1fff) &&
			    r.fx[0].record.chip_select == (v & 0x1fff) &&
			    (r.fx[0].record.provenance &
			    CM2_PROVENANCE_CHIP_SELECT) != 0, "CHIP-SEL");
			break;
		case MICROWORD_YBUS_DEST_SEL_DISPATCH:
			TEST_CHECK(context, c.dispatch == (v & 0xffff),
			    "DISPATCH");
			break;
		case MICROWORD_YBUS_DEST_SEL_COUNTER:
			TEST_CHECK(context, c.scratch_counter == (v &
			    (SEQ_FIXTURE_SCRATCH_WORDS - 1)), "COUNTER");
			break;
		case MICROWORD_YBUS_DEST_SEL_IO_SEL:
			TEST_CHECK(context, c.io_select == (v & 0xffff),
			    "IO-SEL");
			break;
		case MICROWORD_YBUS_DEST_SEL_SR:
			TEST_CHECK(context, c.sr == v, "SR");
			break;
		case MICROWORD_YBUS_DEST_SEL_TIME_SHARE:
			TEST_CHECK(context, c.time_share == (v & 7) &&
			    !marked(&r, 0,
			    CM2_SEQ_MARKS_SEQ_TIME_SHARE_FROM_Y),
			    "TIME-SHARE with equal D and Y bits");
			break;
		case MICROWORD_YBUS_DEST_SEL_PM_LOW:
			TEST_CHECK(context, c.pm_count ==
			    (UINT64_C(0x5500000000) | v) &&
			    r.delta[0].pm_replaced, "PM-LOW 0x%llx",
			    (unsigned long long)c.pm_count);
			break;
		case MICROWORD_YBUS_DEST_SEL_PM_HI:
			TEST_CHECK(context, c.pm_count ==
			    (((uint64_t)(v & 0xff) << 32) | 0x11111111) &&
			    r.delta[0].pm_replaced, "PM-HI 0x%llx",
			    (unsigned long long)c.pm_count);
			break;
		default:
			break;
		}
	}

	/* Y from the ALU (register 4, ...6) while D carries ...7. */
	PUT(&f, 0, 100, FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32), FIELD(LIT, 7),
	    FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_ZA),
	    FIELD(DP_ALU, MICROWORD_DP_ALU_OR), FIELD(DP_A, 4),
	    FIELD(DP_DESTINATION, MICROWORD_DP_DESTINATION_NOP),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_TIME_SHARE));
	c = core_of(&f, 0);
	c.reg[4] = 6;
	(void)seq_fixture_set_core(&f, 0, &c);
	seq_fixture_run_at(&f, 0, 100);
	TEST_REQUIRE(context, slot(&f, &r), "the time-sharing load commits");
	TEST_CHECK(context, core_of(&f, 0).time_share == 6 &&
	    marked(&r, 0, CM2_SEQ_MARKS_SEQ_TIME_SHARE_FROM_Y),
	    "Y loads the register; D's different bits mark the reading");
	seq_fixture_fini(&f);
}

/*
 * Run one word at 100 on a core edited by edit, as a restore does, after
 * it is made to run there; returns whether the slot committed.
 */
static bool
run_word(seq_fixture_t *f, const seq_field_value_t *fields, size_t n,
    void (*edit)(seq_core_t *, void *), void *arg,
    const seq_samples_t *samples, seq_fixture_slot_t *r)
{
	put_word(f, 0, 100, fields, n);
	seq_fixture_run_at(f, 0, 100);
	if (edit != NULL)
		(void)restore_core_edit(f, 0, edit, arg);
	return (seq_fixture_slot(f, samples, r));
}

#define RUN_WORD(f, edit, arg, samples, r, ...)				\
	run_word((f), (const seq_field_value_t[]){ __VA_ARGS__ },	\
	    sizeof((const seq_field_value_t[]){ __VA_ARGS__ }) /	\
	    sizeof(seq_field_value_t), (edit), (arg), (samples), (r))

static void
set_counter(seq_core_t *c, void *arg)
{
	c->scratch_counter = *(const uint16_t *)arg;
}

static void
set_odd(seq_core_t *c, void *arg)
{
	c->odd = *(const bool *)arg;
}

/* Make the core run with slots_running at *arg. */
static void
set_slots_running(seq_core_t *c, void *arg)
{
	c->ucsr0_written |= SEQ_UCSR0_RUN;
	c->reset_word_next = false;
	c->slots_running = *(const uint8_t *)arg;
}

/* Each ENC-FLD-A code's action on the core [companion 3.9]. */
static void
test_enc_fld_a(test_context_t *context)
{
	seq_fixture_t f;
	seq_fixture_slot_t r;
	seq_samples_t samples;
	uint16_t counter;
	uint8_t count;
	bool odd;

	if (!open_fixture(context, &f, 1))
		return;

	for (uint8_t code = 0; code < 16; code++) {
		TEST_REQUIRE(context, RUN_WORD(&f, NULL, NULL, NULL, &r,
		    FIELD(ENC_FLD_A, code)) || code ==
		    MICROWORD_ENC_FLD_A_SAVE_GLOBAL, "code %u commits", code);
		TEST_CHECK(context, r.fx[0].record.fields.enc_a == code,
		    "code %u reaches the record", code);
	}

	bzero(&samples, sizeof(samples));
	samples.taken = SEQ_SAMPLE_GLOBAL;
	samples.global_lines[0] = 2;
	count = 1;
	TEST_REQUIRE(context, RUN_WORD(&f, set_slots_running, &count, &samples,
	    &r, FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_SAVE_GLOBAL)),
	    "SAVE-GLOBAL commits");
	TEST_CHECK(context, core_of(&f, 0).saved_global &&
	    r.needed[0] == SEQ_SAMPLE_GLOBAL && marked(&r, 0,
	    CM2_SEQ_MARKS_SEQ_GLOBAL_PATH | CM2_SEQ_MARKS_NEXUS_SIGNAL_PATH |
	    CM2_SEQ_MARKS_HALTED_SECTION_UNCLOCKED),
	    "SAVE-GLOBAL latches the sampled global in a first slot");
	count = 3;
	samples.global_lines[0] = 0;
	TEST_REQUIRE(context, RUN_WORD(&f, set_slots_running, &count, &samples,
	    &r, FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_SAVE_GLOBAL)),
	    "SAVE-GLOBAL commits");
	TEST_CHECK(context, !core_of(&f, 0).saved_global && !marked(&r, 0,
	    CM2_SEQ_MARKS_HALTED_SECTION_UNCLOCKED),
	    "a later slot's sample is no halted-section reading");

	(void)RUN_WORD(&f, NULL, NULL, NULL, &r,
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_TRAP_ENABLE));
	TEST_CHECK(context, core_of(&f, 0).trap_enable, "TRAP-ENABLE");
	(void)RUN_WORD(&f, NULL, NULL, NULL, &r,
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_TRAP_DISABLE));
	TEST_CHECK(context, !core_of(&f, 0).trap_enable, "TRAP-DISABLE");
	(void)RUN_WORD(&f, NULL, NULL, NULL, &r,
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_PAGE_MODE_FAULT_ALWAYS));
	TEST_CHECK(context, core_of(&f, 0).page_mode ==
	    SEQ_PAGE_MODE_FAULT_ALWAYS, "PAGE-MODE-FAULT-ALWAYS");
	(void)RUN_WORD(&f, NULL, NULL, NULL, &r,
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_PAGE_MODE_FAULT_NEVER));
	TEST_CHECK(context, core_of(&f, 0).page_mode ==
	    SEQ_PAGE_MODE_FAULT_NEVER, "PAGE-MODE-FAULT-NEVER");
	(void)RUN_WORD(&f, NULL, NULL, NULL, &r,
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_PAGE_MODE_NORMAL));
	TEST_CHECK(context, core_of(&f, 0).page_mode == SEQ_PAGE_MODE_NORMAL,
	    "PAGE-MODE-NORMAL");

	/* The counter steps and wraps at the RAM's size [IMP p. 21]. */
	counter = 5;
	(void)RUN_WORD(&f, set_counter, &counter, NULL, &r,
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_INC_COUNTER));
	TEST_CHECK(context, core_of(&f, 0).scratch_counter == 6 &&
	    (r.fx[0].kinds & SEQ_FX_ERROR_LATCH) == 0, "INC-COUNTER");
	counter = SEQ_FIXTURE_SCRATCH_WORDS - 1;
	(void)RUN_WORD(&f, set_counter, &counter, NULL, &r,
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_INC_COUNTER));
	TEST_CHECK(context, core_of(&f, 0).scratch_counter == 0 &&
	    (core_of(&f, 0).ucsr1_latched & SEQ_UCSR1_SCRATCH_OVERFLOW) != 0 &&
	    marked(&r, 0, CM2_SEQ_MARKS_SEQ_SCRATCH_MODEL),
	    "INC-COUNTER wraps and latches overflow");
	counter = 0;
	(void)RUN_WORD(&f, set_counter, &counter, NULL, &r,
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_DEC_COUNTER));
	TEST_CHECK(context, core_of(&f, 0).scratch_counter ==
	    SEQ_FIXTURE_SCRATCH_WORDS - 1 && (core_of(&f, 0).ucsr1_latched &
	    SEQ_UCSR1_SCRATCH_UNDERFLOW) != 0,
	    "DEC-COUNTER wraps and latches underflow");

	odd = true;
	(void)RUN_WORD(&f, set_odd, &odd, NULL, &r,
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_TOGGLE_ODD));
	TEST_CHECK(context, !core_of(&f, 0).odd && r.fx[0].record.fields.odd &&
	    (r.fx[0].record.provenance & CM2_PROVENANCE_ODD) != 0,
	    "TOGGLE-ODD: the word sees the old value, the next the new");
	odd = true;
	(void)RUN_WORD(&f, set_odd, &odd, NULL, &r,
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_RESET_ODD));
	TEST_CHECK(context, !core_of(&f, 0).odd, "RESET-ODD");

	(void)RUN_WORD(&f, NULL, NULL, NULL, &r,
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_FORCE_TRAP));
	TEST_CHECK(context, core_of(&f, 0).trap_pending &&
	    core_of(&f, 0).trap_vector == SEQ_TRAP_VECTOR_FORCED &&
	    (core_of(&f, 0).ucsr1_latched & SEQ_UCSR1_FORCED_TRAP) != 0,
	    "FORCE-TRAP latches bit 18 and decides vector 3");
	seq_fixture_fini(&f);
}

static void
set_sr(seq_core_t *c, void *arg)
{
	c->sr = *(const uint32_t *)arg;
}

/* Each ENC-FLD-B code's action on the core [companion 2.11, 3.9]. */
static void
test_enc_fld_b(test_context_t *context)
{
	seq_fixture_t f;
	seq_fixture_slot_t r;
	seq_samples_t samples;
	uint32_t sr;

	if (!open_fixture(context, &f, 1))
		return;
	for (uint8_t code = 0; code < 8; code++) {
		(void)RUN_WORD(&f, NULL, NULL, NULL, &r,
		    FIELD(ENC_FLD_B, code));
		TEST_CHECK(context, r.committed &&
		    r.fx[0].record.fields.enc_b == code,
		    "code %u commits and reaches the record", code);
	}
	(void)RUN_WORD(&f, NULL, NULL, NULL, &r,
	    FIELD(ENC_FLD_B, MICROWORD_ENC_FLD_B_GLOBAL_OUT_CM));

	bzero(&samples, sizeof(samples));
	samples.taken = SEQ_SAMPLE_GLOBAL;
	samples.global_lines[0] = 1;
	sr = 0x80000003;
	(void)RUN_WORD(&f, set_sr, &sr, &samples, &r,
	    FIELD(ENC_FLD_B, MICROWORD_ENC_FLD_B_SHIFT));
	TEST_CHECK(context, core_of(&f, 0).sr == 0xc0000001 &&
	    r.needed[0] == SEQ_SAMPLE_GLOBAL, "SHIFT takes the global into "
	    "bit 31: 0x%08x", core_of(&f, 0).sr);

	(void)RUN_WORD(&f, NULL, NULL, NULL, &r,
	    FIELD(ENC_FLD_B, MICROWORD_ENC_FLD_B_GLOBAL_OUT_SR));
	TEST_CHECK(context, core_of(&f, 0).global_from_sr, "GLOBAL-OUT-SR");
	(void)RUN_WORD(&f, NULL, NULL, NULL, &r,
	    FIELD(ENC_FLD_B, MICROWORD_ENC_FLD_B_GLOBAL_OUT_CM));
	TEST_CHECK(context, !core_of(&f, 0).global_from_sr, "GLOBAL-OUT-CM");

	(void)RUN_WORD(&f, NULL, NULL, NULL, &r,
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_OFIFO),
	    FIELD(ENC_FLD_B, MICROWORD_ENC_FLD_B_OFIFO_PARITY_ERROR));
	TEST_CHECK(context, (r.fx[0].kinds & SEQ_FX_OFIFO_PUSH) != 0 &&
	    !r.fx[0].ofifo_parity_ok && marked(&r, 0,
	    CM2_SEQ_MARKS_SEQ_OFIFO_MODEL), "OFIFO-PARITY-ERROR");
	(void)RUN_WORD(&f, NULL, NULL, NULL, &r,
	    FIELD(ENC_FLD_B, MICROWORD_ENC_FLD_B_IFIFO_PARITY_ERROR));
	TEST_CHECK(context, (core_of(&f, 0).ucsr1_latched &
	    (SEQ_UCSR1_SCRATCH_PARITY | SEQ_UCSR1_IFIFO_PARITY)) ==
	    (SEQ_UCSR1_SCRATCH_PARITY | SEQ_UCSR1_IFIFO_PARITY),
	    "IFIFO-PARITY-ERROR latches bits 15 and 6");
	seq_fixture_fini(&f);
}

static void
set_reg2_code(seq_core_t *c, void *arg)
{
	c->reg2 = *(const uint32_t *)arg << SEQ_REG2_MEMORY_CODE_SHIFT;
}

static void
make_diagnostic(seq_core_t *c, void *arg CM2_UNUSED)
{
	c->ucsr0_written |= SEQ_UCSR0_DIAGNOSTIC;
}

/*
 * Check that a slot stopped with reason and changed nothing, and that
 * its stop's message is message.
 */
static void
check_stop(test_context_t *context, seq_fixture_t *f,
    const seq_core_t *before, const seq_fixture_slot_t *r,
    cm2_seq_stop_reason_t reason, const char *message, const char *what)
{
	seq_core_t after = core_of(f, 0);

	TEST_CHECK(context, !r->committed && r->stopped_core == 0 &&
	    r->fx[0].kinds == SEQ_FX_STOP && r->fx[0].stop.reason == reason &&
	    r->fx[0].stop.host == -1 && r->fx[0].stop.core == 0 &&
	    r->fx[0].stop.address == 100, "%s: stop %s, kinds 0x%x", what,
	    cm2_seq_stop_name(r->fx[0].stop.reason), r->fx[0].kinds);
	TEST_CHECK(context, strcmp(r->stop_text, message) == 0,
	    "%s: the message is \"%s\", not \"%s\"", what, r->stop_text,
	    message);
	TEST_CHECK(context, memcmp(&after, before, sizeof(after)) == 0 &&
	    memcmp(&r->delta[0].next, before, sizeof(after)) == 0,
	    "%s changes nothing", what);
}

/*
 * The modeled stops a word raises: each leaves the core as it was and an
 * effects record holding the stop alone, and has its message: the
 * explanation of an undefined word's faults, and otherwise one line
 * naming the core, what the word does and its address, 100 (0x00064).
 * The three conflicts are words whose two controls no source orders.
 */
static void
test_stops(test_context_t *context)
{
	char explanation[CM2_MICROWORD_TEXT_MAX];
	char message[CM2_MICROWORD_TEXT_MAX];
	seq_fixture_t f;
	seq_fixture_slot_t r;
	seq_core_t before;
	microword_t decoded;
	uint32_t code;

	if (!open_fixture(context, &f, 1))
		return;

	PUT(&f, 0, 100, FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_COUNTER),
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_INC_COUNTER));
	seq_fixture_run_at(&f, 0, 100);
	before = core_of(&f, 0);
	(void)slot(&f, &r);
	check_stop(context, &f, &before, &r, CM2_SEQ_STOP_COUNTER_CONFLICT,
	    "sequencer 0 loads and steps the scratch counter at 0x00064",
	    "load and step the counter");

	PUT(&f, 0, 100, FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_SR),
	    FIELD(ENC_FLD_B, MICROWORD_ENC_FLD_B_SHIFT));
	before = core_of(&f, 0);
	(void)slot(&f, &r);
	check_stop(context, &f, &before, &r, CM2_SEQ_STOP_SHIFT_CONFLICT,
	    "sequencer 0 loads and shifts the shift register at 0x00064",
	    "load and shift the shift register");

	for (uint8_t dest = MICROWORD_YBUS_DEST_SEL_PM_LOW;
	    dest <= MICROWORD_YBUS_DEST_SEL_PM_HI; dest++) {
		PUT(&f, 0, 100, FIELD(YBUS_DEST_SEL, dest),
		    FIELD(ENC_FLD_A,
		    MICROWORD_ENC_FLD_A_CLEAR_PERFORMANCE_MONITOR));
		before = core_of(&f, 0);
		(void)slot(&f, &r);
		check_stop(context, &f, &before, &r,
		    CM2_SEQ_STOP_MONITOR_CONFLICT, "sequencer 0 loads and "
		    "clears the performance monitor at 0x00064",
		    "load and clear the performance monitor");
	}

	PUT(&f, 0, 100, FIELD(YBUS_DEST_SEL, 11));
	microword_decode(&seq_fixture_memories(&f, 0).raw[100], &decoded);
	(void)microword_explain(&decoded, explanation, sizeof(explanation));
	before = core_of(&f, 0);
	(void)slot(&f, &r);
	check_stop(context, &f, &before, &r, CM2_SEQ_STOP_UNDEFINED_MICROWORD,
	    explanation, "an undefined word");
	TEST_CHECK(context, memcmp(&r.fx[0].stop.word,
	    &seq_fixture_memories(&f, 0).raw[100], sizeof(cm2_microword_t))
	    == 0, "the stop carries the raw word");

	PUT(&f, 0, 100, FIELD(LD_MADDR, MICROWORD_LD_MADDR_MADDR));
	code = 3;
	(void)edit_core(&f, 0, set_reg2_code, &code);
	before = core_of(&f, 0);
	(void)slot(&f, &r);
	check_stop(context, &f, &before, &r, CM2_SEQ_STOP_MADDR_CODE_3,
	    "sequencer 0 loads MADDR under memory-size code 3 at 0x00064",
	    "a MADDR load under code 3");
	code = 0;
	(void)edit_core(&f, 0, set_reg2_code, &code);

	/* The I/O ready line reads 1 on every machine (io-ready-always). */
	TEST_CHECK(context, RUN_WORD(&f, NULL, NULL, NULL, &r,
	    FIELD(SEQ_I, MICROWORD_SEQ_I_CJP),
	    FIELD(BR_CNTL, MICROWORD_BR_CNTL_IO_READY), FIELD(NA_SF, 0x50)) &&
	    r.stopped_core < 0 &&
	    marked(&r, 0, CM2_SEQ_MARKS_IO_READY_ALWAYS),
	    "a test of the I/O ready line commits and marks io-ready-always");
	seq_fixture_run_at(&f, 0, 100);

	PUT(&f, 0, 100, FIELD(SEQ_I, MICROWORD_SEQ_I_CJP),
	    FIELD(BR_CNTL, MICROWORD_BR_CNTL_RAM0));
	(void)snprintf(message, sizeof(message), "sequencer 0 tests branch "
	    "condition %u at 0x00064", (unsigned int)MICROWORD_BR_CNTL_RAM0);
	before = core_of(&f, 0);
	(void)slot(&f, &r);
	check_stop(context, &f, &before, &r, CM2_SEQ_STOP_RAM_END_UNDEFINED,
	    message, "RAM0 after a word that did not shift");

	PUT(&f, 0, 100, FIELD(SEQ_I, MICROWORD_SEQ_I_CRTN), FIELD(INVT_BR, 1));
	before = core_of(&f, 0);
	(void)slot(&f, &r);
	check_stop(context, &f, &before, &r, CM2_SEQ_STOP_STACK_EMPTY,
	    "sequencer 0 takes the top of an empty stack at 0x00064",
	    "a return from an empty stack");

	PUT(&f, 0, 100, FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADA));
	(void)edit_core(&f, 0, make_diagnostic, NULL);
	before = core_of(&f, 0);
	(void)slot(&f, &r);
	check_stop(context, &f, &before, &r, CM2_SEQ_STOP_DIAGNOSTIC_MODE,
	    "sequencer 0 would send a bundle in diagnostic mode at 0x00064",
	    "a LOADA in diagnostic mode");

	PUT(&f, 0, 100, FIELD(WE_CNTL, MICROWORD_WE_CNTL_HI_LO));
	before = core_of(&f, 0);
	(void)slot(&f, &r);
	check_stop(context, &f, &before, &r, CM2_SEQ_STOP_DIAGNOSTIC_MODE,
	    "sequencer 0 would send a bundle in diagnostic mode at 0x00064",
	    "a write enable in diagnostic mode");
	seq_fixture_fini(&f);
}

/*
 * Diagnostic mode: a word whose own record sends the array side no action
 * executes as with the bit clear and marks seq-diagnostic-mode: a word
 * that loads MADDR, since its own record holds no datapath value, and one
 * that clears the performance monitor, a code the field table leaves to
 * the sequencer. A word whose own record acts is the stop (test_stops).
 */
static void
test_diagnostic_mode(test_context_t *context)
{
	static const struct {
		const char		*name;
		seq_field_value_t	 field;
	} words[] = {
		{ "a CONT", FIELD(LD_MADDR, MICROWORD_LD_MADDR_NOP) },
		{ "a MADDR load", FIELD(LD_MADDR, MICROWORD_LD_MADDR_MADDR) },
		{ "a monitor clear", FIELD(ENC_FLD_A,
		    MICROWORD_ENC_FLD_A_CLEAR_PERFORMANCE_MONITOR) },
	};
	seq_fixture_t f;
	seq_fixture_slot_t r;
	seq_core_t c;
	bool committed;

	for (size_t i = 0; i < CM2_NITEMS(words); i++) {
		if (!open_fixture(context, &f, 1))
			return;
		PUT(&f, 0, 100, FIELD(SEQ_I, MICROWORD_SEQ_I_CONT),
		    words[i].field);
		seq_fixture_run_at(&f, 0, 100);
		(void)edit_core(&f, 0, make_diagnostic, NULL);
		committed = slot(&f, &r);
		TEST_CHECK(context, committed && core_of(&f, 0).next_address ==
		    101, "%s executes in diagnostic mode", words[i].name);
		TEST_CHECK(context, marked(&r, 0,
		    CM2_SEQ_MARKS_SEQ_DIAGNOSTIC_MODE), "%s marks "
		    "seq-diagnostic-mode", words[i].name);
		seq_fixture_fini(&f);
	}
	if (!open_fixture(context, &f, 1))
		return;
	PUT(&f, 0, 100, FIELD(SEQ_I, MICROWORD_SEQ_I_CONT));
	seq_fixture_run_at(&f, 0, 100);
	committed = slot(&f, &r);
	TEST_CHECK(context, committed && !marked(&r, 0,
	    CM2_SEQ_MARKS_SEQ_DIAGNOSTIC_MODE), "without the bit, no mark");
	seq_fixture_fini(&f);

	/* The reset word's own record is idle: it executes, marked. */
	if (!open_fixture(context, &f, 1))
		return;
	arm_reset_word(&f, &c);
	(void)edit_core(&f, 0, make_diagnostic, NULL);
	committed = slot(&f, &r);
	c = core_of(&f, 0);
	TEST_CHECK(context, committed && !c.reset_word_next &&
	    c.next_address == 0 && marked(&r, 0,
	    CM2_SEQ_MARKS_SEQ_DIAGNOSTIC_MODE), "the reset word executes in "
	    "diagnostic mode, marked");
	seq_fixture_fini(&f);
}

static void
pend_trap(seq_core_t *c, void *arg)
{
	c->trap_pending = true;
	c->trap_vector = *(const uint8_t *)arg;
	c->trap_address = 0;
	c->trap_enable = false;
	c->scratch_counter = 5;
	c->pm_count = 77;
}

/* One counter value and one stack entry, so no instruction stops. */
static void
set_counter_stack(seq_core_t *c, void *arg CM2_UNUSED)
{
	c->counter = 0;
	c->stack_depth = 1;
	c->stack[0] = 0x40;
}

/*
 * A condition is tested only under an instruction that uses the test
 * [IDT410 pp. 3-8]: under JZ, JMAP, RFCT, RPCT, LDCT and CONT, and under
 * the jump a trap substitutes, a word that selects I/O ready, or a shift
 * end after a word that did not shift, raises no stop and marks nothing
 * for the condition.
 */
static void
test_untested_conditions(test_context_t *context)
{
	static const uint8_t instructions[] = {
		MICROWORD_SEQ_I_JZ, MICROWORD_SEQ_I_JMAP, MICROWORD_SEQ_I_RFCT,
		MICROWORD_SEQ_I_RPCT, MICROWORD_SEQ_I_LDCT, MICROWORD_SEQ_I_CONT,
	};
	static const uint8_t conditions[] = {
		MICROWORD_BR_CNTL_IO_READY,
		MICROWORD_BR_CNTL_IFOR_AND_NOT_IO_READY,
		MICROWORD_BR_CNTL_RAM31, MICROWORD_BR_CNTL_RAM0,
	};
	seq_fixture_t f;
	seq_fixture_slot_t r;
	uint8_t vector = 6;

	if (!open_fixture(context, &f, 1))
		return;
	for (size_t i = 0; i < CM2_NITEMS(instructions); i++) {
		for (size_t k = 0; k < CM2_NITEMS(conditions); k++) {
			TEST_CHECK(context, RUN_WORD(&f, set_counter_stack,
			    NULL, NULL, &r, FIELD(SEQ_I, instructions[i]),
			    FIELD(BR_CNTL, conditions[k]),
			    FIELD(NA_SF, 0x50)) && !marked(&r, 0,
			    CM2_SEQ_MARKS_SEQ_ALU_SHIFT_ENDS) &&
			    !marked(&r, 0, CM2_SEQ_MARKS_IO_READY_ALWAYS),
			    "instruction %u with condition %u: no stop, no "
			    "mark", instructions[i], conditions[k]);
		}
	}
	for (size_t k = 0; k < CM2_NITEMS(conditions); k++) {
		TEST_CHECK(context, RUN_WORD(&f, pend_trap, &vector, NULL, &r,
		    FIELD(SEQ_I, MICROWORD_SEQ_I_CJP),
		    FIELD(BR_CNTL, conditions[k])) && !marked(&r, 0,
		    CM2_SEQ_MARKS_SEQ_ALU_SHIFT_ENDS) &&
		    !marked(&r, 0, CM2_SEQ_MARKS_IO_READY_ALWAYS),
		    "a trapped word with condition %u: no stop, no mark",
		    conditions[k]);
	}
	seq_fixture_fini(&f);
}

/*
 * seq-alu-logic-carry: a word that tests the carry after a logic
 * function marks the reading, and after an arithmetic one does not; the
 * latched flag crosses a snapshot taken between the two words.
 */
static void
test_logic_carry_mark(test_context_t *context)
{
	static const uint8_t functions[] = {
		MICROWORD_DP_ALU_OR, MICROWORD_DP_ALU_ADD,
	};
	seq_fixture_t f, g;
	seq_fixture_slot_t r;
	seq_core_t saved;

	for (size_t i = 0; i < CM2_NITEMS(functions); i++) {
		bool logic = functions[i] == MICROWORD_DP_ALU_OR;

		if (!open_fixture(context, &f, 1))
			return;
		PUT(&f, 0, 100, FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_ZA),
		    FIELD(DP_ALU, functions[i]), FIELD(DP_A, 1));
		PUT(&f, 0, 101, FIELD(SEQ_I, MICROWORD_SEQ_I_CJP),
		    FIELD(BR_CNTL, MICROWORD_BR_CNTL_ADDR_CO),
		    FIELD(NA_SF, 0x200));
		seq_fixture_run_at(&f, 0, 100);
		TEST_REQUIRE(context, slot(&f, &r), "the ALU word commits");
		saved = core_of(&f, 0);
		TEST_REQUIRE(context, slot(&f, &r), "the test commits");
		TEST_CHECK(context, marked(&r, 0,
		    CM2_SEQ_MARKS_SEQ_ALU_LOGIC_CARRY) == logic,
		    "function %u: the carry test's mark", functions[i]);

		if (!open_fixture(context, &g, 1)) {
			seq_fixture_fini(&f);
			return;
		}
		seq_fixture_put_raw(&g, 0, 101,
		    &seq_fixture_memories(&f, 0).raw[101]);
		(void)seq_fixture_set_core(&g, 0, &saved);
		TEST_REQUIRE(context, slot(&g, &r), "the restored test commits");
		TEST_CHECK(context, marked(&r, 0,
		    CM2_SEQ_MARKS_SEQ_ALU_LOGIC_CARRY) == logic,
		    "function %u: the mark after a restore", functions[i]);
		seq_fixture_fini(&g);
		seq_fixture_fini(&f);
	}
}

static void
set_bank_dispatch(seq_core_t *c, void *arg CM2_UNUSED)
{
	c->bank = 2;
	c->dispatch = 0x4567;
	c->stack_depth = 33;
}

/*
 * The bank bits [companion 2.4, 4.7]: LIT<17:16> after a literal
 * transfer, 0 after a dispatch transfer and JZ, unchanged after CONT; a
 * push at 33 entries latches stack-full [IDT410 p. 5].
 */
static void
test_bank_bits(test_context_t *context)
{
	seq_fixture_t f;
	seq_fixture_slot_t r;

	if (!open_fixture(context, &f, 1))
		return;
	(void)RUN_WORD(&f, set_bank_dispatch, NULL, NULL, &r, JUMP(0x20123));
	TEST_CHECK(context, core_of(&f, 0).next_address == 0x0123 &&
	    core_of(&f, 0).bank == 2 && marked(&r, 0,
	    CM2_SEQ_MARKS_SEQ_BRANCH_TIMING), "a literal transfer");
	(void)RUN_WORD(&f, set_bank_dispatch, NULL, NULL, &r,
	    FIELD(SEQ_I, MICROWORD_SEQ_I_CJP), FIELD(INVT_BR, 1),
	    FIELD(BR_BUS_SRC_SEL, MICROWORD_BR_BUS_SRC_SEL_DISPATCH));
	TEST_CHECK(context, core_of(&f, 0).next_address == 0x4567 &&
	    core_of(&f, 0).bank == 0, "a dispatch transfer");
	(void)RUN_WORD(&f, set_bank_dispatch, NULL, NULL, &r,
	    FIELD(SEQ_I, MICROWORD_SEQ_I_JZ));
	TEST_CHECK(context, core_of(&f, 0).next_address == 0 &&
	    core_of(&f, 0).bank == 0 && core_of(&f, 0).stack_depth == 0,
	    "JZ");
	(void)RUN_WORD(&f, set_bank_dispatch, NULL, NULL, &r,
	    FIELD(SEQ_I, MICROWORD_SEQ_I_CONT));
	TEST_CHECK(context, core_of(&f, 0).next_address == 101 &&
	    core_of(&f, 0).bank == 2 && !marked(&r, 0,
	    CM2_SEQ_MARKS_SEQ_BRANCH_TIMING), "CONT keeps the bank");
	(void)RUN_WORD(&f, set_bank_dispatch, NULL, NULL, &r,
	    FIELD(SEQ_I, MICROWORD_SEQ_I_PUSH));
	TEST_CHECK(context, core_of(&f, 0).stack_depth == 33 &&
	    core_of(&f, 0).stack[32] == 101 && (core_of(&f, 0).ucsr1_latched &
	    SEQ_UCSR1_STACK_FULL) != 0 && (r.fx[0].kinds &
	    SEQ_FX_ERROR_LATCH) != 0 && marked(&r, 0,
	    CM2_SEQ_MARKS_SEQ_STACK_MODEL), "a push at 33 entries");
	(void)RUN_WORD(&f, set_bank_dispatch, NULL, NULL, &r,
	    FIELD(SEQ_I, MICROWORD_SEQ_I_CJP), FIELD(INVT_BR, 1),
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32), FIELD(NA_SF, 0x10));
	TEST_CHECK(context, core_of(&f, 0).next_address == 0x10 && marked(&r,
	    0, CM2_SEQ_MARKS_NEXT_ADDRESS_EVERY_FORMAT),
	    "a transfer through a literal in another format");
	seq_fixture_fini(&f);
}

/* The registers a MADDR word's test sets. */
typedef struct maddr_state {
	uint32_t	output;		/* reg[1], the ALU's output */
	uint32_t	code;		/* the memory-size code */
	uint32_t	old_lines;	/* MADDR before the word */
	uint8_t		page_mode;
} maddr_state_t;

static void
set_maddr_state(seq_core_t *c, void *arg)
{
	const maddr_state_t *state = arg;

	c->reg[1] = state->output;
	c->reg2 = state->code << SEQ_REG2_MEMORY_CODE_SHIFT;
	c->maddr_lines = state->old_lines;
	c->page_mode = state->page_mode;
	c->bound[0] = 0x10;
	c->bound[1] = 0x20;
	c->bound[2] = 0x40;
	c->bound[3] = 0x60;
	/* Each run starts with no error latched, so its own latch shows. */
	c->ucsr1_latched = 0;
}

/* Run a word at 100 whose ALU output is reg[1] with the given state. */
static bool
run_maddr(seq_fixture_t *f, uint32_t output, uint32_t code,
    uint32_t old_lines, uint32_t page_mode, uint32_t ld_maddr,
    uint32_t bound_chk, uint32_t enc_fld_a, seq_fixture_slot_t *r)
{
	maddr_state_t state = {
		.output = output,
		.code = code,
		.old_lines = old_lines,
		.page_mode = (uint8_t)page_mode,
	};

	return (RUN_WORD(f, set_maddr_state, &state, NULL, r,
	    FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_ZA),
	    FIELD(DP_ALU, MICROWORD_DP_ALU_OR), FIELD(DP_A, 1),
	    FIELD(DP_DESTINATION, MICROWORD_DP_DESTINATION_NOP),
	    FIELD(LD_MADDR, ld_maddr), FIELD(BOUND_CHK, bound_chk),
	    FIELD(ENC_FLD_A, enc_fld_a)));
}

/*
 * MADDR in a slot (manual 5.3-5.6): the lines under the memory-size
 * code, the line-18 mark only when p9 and p18 differ under code 1, the
 * bound loads, the bounds latch under BOUND-CHK, and NEW PAGE in each
 * page mode, with a page-mode change in the same word.
 */
static void
test_maddr_slot(test_context_t *context)
{
	const uint32_t check = MICROWORD_BOUND_CHK_CHECK_BOUNDS;
	const uint32_t none = MICROWORD_BOUND_CHK_NO_BOUNDS;
	const uint32_t load = MICROWORD_LD_MADDR_MADDR;
	seq_fixture_t f;
	seq_fixture_slot_t r;

	if (!open_fixture(context, &f, 1))
		return;

	(void)run_maddr(&f, 0xe0000, 2, 0, SEQ_PAGE_MODE_NORMAL, load, none,
	    0, &r);
	TEST_CHECK(context, core_of(&f, 0).maddr_lines == 0xa8000 &&
	    r.fx[0].record.fields.maddr == 0xa8000 &&
	    (r.fx[0].record.provenance & CM2_PROVENANCE_MADDR) != 0,
	    "the probe's 0xE0000 under code 2");
	(void)run_maddr(&f, 1u << 9, 1, 0, SEQ_PAGE_MODE_NORMAL, load, none,
	    0, &r);
	TEST_CHECK(context, marked(&r, 0, CM2_SEQ_MARKS_SEQ_MADDR_LINE_18),
	    "code 1 with p9 != p18 marks line 18");
	(void)run_maddr(&f, (1u << 9) | (1u << 18), 1, 0,
	    SEQ_PAGE_MODE_NORMAL, load, none, 0, &r);
	TEST_CHECK(context, !marked(&r, 0, CM2_SEQ_MARKS_SEQ_MADDR_LINE_18),
	    "code 1 with p9 == p18 does not");
	(void)run_maddr(&f, 0x12345, 0, 0, SEQ_PAGE_MODE_NORMAL,
	    MICROWORD_LD_MADDR_UPPER_BOUND_SCRATCH, none, 0, &r);
	TEST_CHECK(context, core_of(&f, 0).bound[3] == 0x1234,
	    "a bound loads output bits 19:4");

	/*
	 * Bounds: 0x15 is in the user window, 0x30 between the windows. A
	 * checked word that does not load MADDR compares under the reading
	 * seq-bounds-model, which every such word marks, latching or not.
	 */
	(void)run_maddr(&f, 0x150, 0, 0, SEQ_PAGE_MODE_NORMAL, 0, check, 0,
	    &r);
	TEST_CHECK(context, core_of(&f, 0).ucsr1_latched == 0 &&
	    marked(&r, 0, CM2_SEQ_MARKS_SEQ_BOUNDS_MODEL),
	    "an address in a window latches nothing, marked");
	(void)run_maddr(&f, 0x300, 0, 0, SEQ_PAGE_MODE_NORMAL, 0, none, 0, &r);
	TEST_CHECK(context, core_of(&f, 0).ucsr1_latched == 0 &&
	    !marked(&r, 0, CM2_SEQ_MARKS_SEQ_BOUNDS_MODEL),
	    "NO-BOUNDS latches nothing, unmarked");
	(void)run_maddr(&f, 0x300, 0, 0, SEQ_PAGE_MODE_NORMAL, 0, check, 0,
	    &r);
	TEST_CHECK(context, core_of(&f, 0).ucsr1_latched == SEQ_UCSR1_BETWEEN
	    && marked(&r, 0, CM2_SEQ_MARKS_SEQ_BOUNDS_MODEL),
	    "a failing check in a word that loads nothing");
	/*
	 * A checked word that loads a bound compares against the bounds as
	 * committed, not the one it loads, under the same reading.
	 */
	(void)run_maddr(&f, 0x300, 0, 0, SEQ_PAGE_MODE_NORMAL,
	    MICROWORD_LD_MADDR_UPPER_BOUND, check, 0, &r);
	TEST_CHECK(context, core_of(&f, 0).ucsr1_latched == SEQ_UCSR1_BETWEEN
	    && core_of(&f, 0).bound[1] == 0x30 &&
	    marked(&r, 0, CM2_SEQ_MARKS_SEQ_BOUNDS_MODEL),
	    "a checked bound load against the old bound, marked");
	(void)run_maddr(&f, 0x300, 0, 0, SEQ_PAGE_MODE_NORMAL,
	    MICROWORD_LD_MADDR_UPPER_BOUND, none, 0, &r);
	TEST_CHECK(context, core_of(&f, 0).ucsr1_latched == 0 &&
	    !marked(&r, 0, CM2_SEQ_MARKS_SEQ_BOUNDS_MODEL),
	    "an unchecked bound load, as the product's, unmarked");

	/*
	 * A word that loads MADDR: an upper bound admits its whole block and
	 * the next block is outside, on a documented rule that no reading
	 * marks [rev-4-uwdefs, LD MADDR; manual 5.6; research survey 38].
	 */
	(void)run_maddr(&f, 0x20f, 0, 0, SEQ_PAGE_MODE_NORMAL, load, check, 0,
	    &r);
	TEST_CHECK(context, core_of(&f, 0).ucsr1_latched == 0 &&
	    !marked(&r, 0, CM2_SEQ_MARKS_SEQ_BOUNDS_MODEL),
	    "the last address of the user upper bound's block");
	(void)run_maddr(&f, 0x210, 0, 0, SEQ_PAGE_MODE_NORMAL, load, check, 0,
	    &r);
	TEST_CHECK(context, core_of(&f, 0).ucsr1_latched == SEQ_UCSR1_BETWEEN
	    && !marked(&r, 0, CM2_SEQ_MARKS_SEQ_BOUNDS_MODEL),
	    "the block above the user upper bound");
	(void)run_maddr(&f, 0x600, 0, 0, SEQ_PAGE_MODE_NORMAL, load, check, 0,
	    &r);
	TEST_CHECK(context, core_of(&f, 0).ucsr1_latched == 0 &&
	    !marked(&r, 0, CM2_SEQ_MARKS_SEQ_BOUNDS_MODEL),
	    "the first address of the scratch upper bound's block");
	(void)run_maddr(&f, 0x610, 0, 0, SEQ_PAGE_MODE_NORMAL, load, check, 0,
	    &r);
	TEST_CHECK(context, core_of(&f, 0).ucsr1_latched == SEQ_UCSR1_ABOVE
	    && !marked(&r, 0, CM2_SEQ_MARKS_SEQ_BOUNDS_MODEL),
	    "the block above the scratch upper bound");

	/* NEW PAGE: rows differ from 0 at line 8. */
	(void)run_maddr(&f, 0x100, 0, 0, SEQ_PAGE_MODE_NORMAL, load, none, 0,
	    &r);
	TEST_CHECK(context, r.fx[0].timing.new_page && marked(&r, 0,
	    CM2_SEQ_MARKS_SEQ_NEW_PAGE_ROWS), "normal, a row line changed");
	(void)run_maddr(&f, 0xff, 0, 0, SEQ_PAGE_MODE_NORMAL, load, none, 0,
	    &r);
	TEST_CHECK(context, !r.fx[0].timing.new_page,
	    "normal, only column lines changed");
	(void)run_maddr(&f, 0, 0, 0, SEQ_PAGE_MODE_FAULT_ALWAYS, load, none,
	    0, &r);
	TEST_CHECK(context, r.fx[0].timing.new_page, "fault always");
	(void)run_maddr(&f, 0x100, 0, 0, SEQ_PAGE_MODE_FAULT_NEVER, load,
	    none, 0, &r);
	TEST_CHECK(context, !r.fx[0].timing.new_page, "fault never");
	(void)run_maddr(&f, 0x100, 0, 0, SEQ_PAGE_MODE_NORMAL, 0, none, 0, &r);
	TEST_CHECK(context, !r.fx[0].timing.new_page,
	    "no NEW PAGE without a load");
	(void)run_maddr(&f, 0x100, 0, 0, SEQ_PAGE_MODE_NORMAL, load, none,
	    MICROWORD_ENC_FLD_A_PAGE_MODE_FAULT_NEVER, &r);
	TEST_CHECK(context, !r.fx[0].timing.new_page && marked(&r, 0,
	    CM2_SEQ_MARKS_PAGE_MODE_SAME_WORD),
	    "the word's own page mode applies, marked");
	seq_fixture_fini(&f);
}

static void
enable_traps(seq_core_t *c, void *arg CM2_UNUSED)
{
	c->trap_enable = true;
}

/*
 * The forced trap [companion 4.7]: FORCE-TRAP at a in slot c latches bit
 * 18 and decides vector 3, keeping a as the trap address; in c+1 the word
 * at a + 1 executes with its sequencing replaced, the bank bits become
 * ones, traps are disabled and the image saves a and its word; in c+2
 * 0xFFF3 jumps to itself through its literal, and the bank returns to 0.
 * Bit 18 raised the composite error, but no vector 0 follows.
 */
static void
test_forced_trap_example(test_context_t *context)
{
	seq_fixture_t f;
	seq_fixture_slot_t r;
	seq_core_t c;

	if (!open_fixture(context, &f, 1))
		return;
	PUT(&f, 0, 0x200, FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_FORCE_TRAP));
	PUT(&f, 0, 0x201, FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32), FIELD(LIT, 0x77),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_SR));
	PUT(&f, 0, 0xfff3, JUMP(0xfff3));
	seq_fixture_run_at(&f, 0, 0x200);
	(void)edit_core(&f, 0, enable_traps, NULL);

	TEST_REQUIRE(context, slot(&f, &r), "slot c");
	c = core_of(&f, 0);
	TEST_CHECK(context, (c.ucsr1_latched & SEQ_UCSR1_FORCED_TRAP) != 0 &&
	    c.trap_pending && c.trap_vector == SEQ_TRAP_VECTOR_FORCED &&
	    c.trap_address == 0x200 && c.saved_address == 0 &&
	    seq_composite_error(&c) && marked(&r, 0,
	    CM2_SEQ_MARKS_SEQ_TRAP_MODEL), "c latches bit 18, decides vector "
	    "3 and keeps a; the image is not saved yet");

	TEST_REQUIRE(context, slot(&f, &r), "slot c+1");
	c = core_of(&f, 0);
	TEST_CHECK(context, c.next_address == 0xfff3 && c.bank == 3 &&
	    !c.trap_enable && !c.trap_pending && c.sr == 0x77 &&
	    seq_core_running(&c) && (r.fx[0].kinds & SEQ_FX_TRAP) != 0,
	    "c+1: a + 1 executes with its sequencing replaced: next 0x%x "
	    "bank %u", c.next_address, c.bank);
	TEST_CHECK(context, c.saved_address == 0x200 && c.trap_address == 0 &&
	    memcmp(&c.saved_word, &seq_fixture_memories(&f, 0).raw[0x200],
	    sizeof(c.saved_word)) == 0, "c+1 saves a and its word");

	TEST_REQUIRE(context, slot(&f, &r), "slot c+2");
	c = core_of(&f, 0);
	TEST_CHECK(context, c.next_address == 0xfff3 && c.bank == 0 &&
	    !c.trap_pending, "c+2: 0xFFF3 loops and reloads the bank with 0");
	(void)slot(&f, &r);
	TEST_CHECK(context, !core_of(&f, 0).trap_pending,
	    "no vector 0 follows: traps were disabled");
	seq_fixture_fini(&f);
}

/* The registers a trap-decision test sets; nothing is pending. */
typedef struct trap_state {
	bool		enable;
	uint8_t		host_trap;
	uint32_t	ucsr0;		/* written bits besides RUN */
	uint32_t	latched;
} trap_state_t;

static void
set_trap_state(seq_core_t *c, void *arg)
{
	const trap_state_t *state = arg;

	c->trap_enable = state->enable;
	c->host_trap = state->host_trap;
	c->ucsr0_written = (c->ucsr0_written & SEQ_UCSR0_RUN) | state->ucsr0;
	c->ucsr1_latched = state->latched;
	c->saved_address = 0x1234;
	c->bank = 0;
	c->trap_pending = false;
	c->trap_vector = 0;
	c->trap_address = 0;
}

/*
 * The trap decision's priority and sources [companion 4.7; DEF5 p. 18]:
 * the composite error before the forced trap before the host's request;
 * vectors 0 and 3 keep the deciding word's address for the image, and a
 * host trap clears its request and saves nothing; a parity error traps
 * the next slot unless masked, any other error a slot later; RESET ERROR
 * holds the latches clear.
 */
static void
test_trap_priority(test_context_t *context)
{
	static const seq_field_value_t force[] = {
		FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_FORCE_TRAP),
	};
	trap_state_t all_three = { .enable = true, .host_trap = 5 };
	trap_state_t masked = {
		.enable = true,
		.host_trap = 5,
		.ucsr0 = SEQ_UCSR0_MASK_SEQ,
	};
	trap_state_t host_alone = { .host_trap = 5 };
	trap_state_t enabled = { .enable = true };
	trap_state_t reset_error = { .ucsr0 = SEQ_UCSR0_RESET_ERROR };
	seq_fixture_t f;
	seq_fixture_slot_t r;
	seq_core_t c;

	if (!open_fixture(context, &f, 1))
		return;

	/* Parity, forced and host at once: vector 0. */
	put_word_even_parity(&f, 0, 100, force, CM2_NITEMS(force));
	seq_fixture_run_at(&f, 0, 100);
	(void)edit_core(&f, 0, set_trap_state, &all_three);
	TEST_REQUIRE(context, slot(&f, &r), "a word with even parity runs");
	c = core_of(&f, 0);
	TEST_CHECK(context, c.trap_pending && c.trap_vector == 0 &&
	    c.host_trap == 5 && c.trap_address == 100 &&
	    c.saved_address == 0x1234 &&
	    (c.ucsr1_latched & SEQ_UCSR1_MICROWORD_PARITY) != 0,
	    "the parity error wins: vector %u", c.trap_vector);

	/* Masked parity: the forced trap. */
	seq_fixture_run_at(&f, 0, 100);
	(void)edit_core(&f, 0, set_trap_state, &masked);
	(void)slot(&f, &r);
	c = core_of(&f, 0);
	TEST_CHECK(context, c.trap_pending && c.trap_vector == 3 &&
	    c.host_trap == 5, "a masked parity error: vector 3");

	/* The host's request alone: cleared, nothing saved. */
	PUT(&f, 0, 100, FIELD(SEQ_I, MICROWORD_SEQ_I_CONT));
	PUT(&f, 0, 101, FIELD(SEQ_I, MICROWORD_SEQ_I_CONT));
	seq_fixture_run_at(&f, 0, 100);
	(void)edit_core(&f, 0, set_trap_state, &host_alone);
	(void)slot(&f, &r);
	c = core_of(&f, 0);
	TEST_CHECK(context, c.trap_pending && c.trap_vector == 5 &&
	    c.host_trap == 0 && c.trap_address == 0,
	    "a host request: its vector, cleared");
	(void)slot(&f, &r);
	c = core_of(&f, 0);
	TEST_CHECK(context, c.next_address == 0xfff5 && c.bank == 3 &&
	    c.trap_enable == false && c.saved_address == 0x1234 &&
	    !c.trap_pending, "host vector 5 taken once, nothing saved");

	/* Another error traps a slot after it latches. */
	(void)edit_core(&f, 0, set_trap_state, &enabled);
	c = core_of(&f, 0);
	c.stack_depth = 33;
	(void)seq_fixture_set_core(&f, 0, &c);
	PUT(&f, 0, 100, FIELD(SEQ_I, MICROWORD_SEQ_I_PUSH));
	PUT(&f, 0, 101, FIELD(SEQ_I, MICROWORD_SEQ_I_CONT));
	seq_fixture_run_at(&f, 0, 100);
	(void)slot(&f, &r);
	c = core_of(&f, 0);
	TEST_CHECK(context, !c.trap_pending && seq_composite_error(&c) &&
	    marked(&r, 0, CM2_SEQ_MARKS_SEQ_COMPOSITE_ERROR),
	    "stack-full latches without a trap in its own slot");
	(void)slot(&f, &r);
	c = core_of(&f, 0);
	TEST_CHECK(context, c.trap_pending && c.trap_vector == 0 &&
	    c.trap_address == 101 && seq_core_running(&c),
	    "the next slot decides vector 0 from NEXUS ERROR and keeps RUN: "
	    "pending %d vector %u address 0x%x", c.trap_pending,
	    c.trap_vector, c.trap_address);

	/* RESET ERROR holds every latch clear. */
	PUT(&f, 0, 100, FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_FORCE_TRAP));
	seq_fixture_run_at(&f, 0, 100);
	(void)edit_core(&f, 0, set_trap_state, &reset_error);
	(void)slot(&f, &r);
	c = core_of(&f, 0);
	TEST_CHECK(context, c.ucsr1_latched == 0 && c.trap_vector == 3,
	    "RESET ERROR holds the latches clear; the forced trap still "
	    "decides");
	seq_fixture_fini(&f);
}

/*
 * Two controls in one word act in the order of the slot's steps: a trap
 * taken to vector 0 or 3 disables traps over the word's own TRAP-ENABLE,
 * while a host vector leaves the word's enable in force; a scratch write
 * lands at the counter as it stood during the word, before the word's
 * INC-COUNTER.
 */
static void
test_same_word_order(test_context_t *context)
{
	seq_fixture_t f;
	seq_fixture_slot_t r;
	uint8_t vector;

	if (!open_fixture(context, &f, 1))
		return;
	vector = SEQ_TRAP_VECTOR_FORCED;
	(void)RUN_WORD(&f, pend_trap, &vector, NULL, &r,
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_TRAP_ENABLE));
	TEST_CHECK(context, !core_of(&f, 0).trap_enable,
	    "vector 3 disables traps over the word's TRAP-ENABLE");
	vector = 6;
	(void)RUN_WORD(&f, pend_trap, &vector, NULL, &r,
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_TRAP_ENABLE));
	TEST_CHECK(context, core_of(&f, 0).trap_enable,
	    "a host vector leaves the word's TRAP-ENABLE in force");

	vector = 6;
	(void)RUN_WORD(&f, pend_trap, &vector, NULL, &r,
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32), FIELD(LIT, 0x1234),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(SRAM_W, MICROWORD_SRAM_W_WRITE),
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_INC_COUNTER));
	TEST_CHECK(context, r.fx[0].scratch_address == 5 &&
	    seq_fixture_memories(&f, 0).scratch[5].data == 0x1234 &&
	    core_of(&f, 0).scratch_counter == 6,
	    "the write lands at the counter before its step: address %u",
	    r.fx[0].scratch_address);
	seq_fixture_fini(&f);
}

/* Make cores 0 and 1 one group. */
static void
gang_of_two(seq_fixture_t *f)
{
	f->route.group[0] = 0x3;
	f->route.group[1] = 0x3;
}

static void
latch_stack_full(seq_core_t *c, void *arg CM2_UNUSED)
{
	c->ucsr1_latched = SEQ_UCSR1_STACK_FULL;
}

static void
hold_core(seq_core_t *c, void *arg CM2_UNUSED)
{
	c->ucsr0_written |= SEQ_UCSR0_RUN;
	c->breakpoint_held = true;
	c->trap_enable = true;
}

static void
continue_core(seq_core_t *c, void *arg CM2_UNUSED)
{
	c->breakpoint_held = false;
	c->breakpoint_released = true;
}

/*
 * NEXUS ERROR in a gang (manual 8.5): a member traps on another member's
 * error, marking nexus-error-combine, and status bit 31 reads the group's
 * OR. A member held at a breakpoint keeps its section's error out of the
 * running member's decisions, even with the error line sampled, until it
 * runs and latches the line; then the whole group traps.
 */
static void
test_gang_errors(test_context_t *context)
{
	seq_fixture_t f;
	seq_fixture_slot_t r;
	seq_samples_t samples[CM2_ARRAY_MAX_SECTIONS];
	seq_core_t c0, c1;
	bool differs;

	if (!open_fixture(context, &f, 2))
		return;
	gang_of_two(&f);
	for (uint32_t x = 0; x < 2; x++) {
		PUT(&f, x, 100, JUMP(100));
		seq_fixture_run_at(&f, x, 100);
		(void)edit_core(&f, x, enable_traps, NULL);
	}
	(void)edit_core(&f, 1, latch_stack_full, NULL);
	TEST_REQUIRE(context, slot(&f, &r), "the gang's slot commits");
	c0 = core_of(&f, 0);
	TEST_CHECK(context, c0.trap_pending && c0.trap_vector == 0 &&
	    marked(&r, 0, CM2_SEQ_MARKS_NEXUS_ERROR_COMBINE) &&
	    core_of(&f, 1).trap_vector == 0 && core_of(&f, 1).trap_pending,
	    "both members trap on member 1's error");
	TEST_CHECK(context, (seq_ucsr1_compose(&c0, seq_group_error(
	    f.env.core, 0x3, &differs)) &
	    SEQ_UCSR1_NEXUS_COMPOSITE) != 0 && differs,
	    "status bit 31 reads the group's OR");
	seq_fixture_fini(&f);

	/* Member 1 held; its section's line is not yet latched. */
	if (!open_fixture(context, &f, 2))
		return;
	gang_of_two(&f);
	for (uint32_t x = 0; x < 2; x++) {
		PUT(&f, x, 100, JUMP(100));
		seq_fixture_run_at(&f, x, 100);
		(void)edit_core(&f, x, enable_traps, NULL);
	}
	TEST_CHECK(context, edit_core(&f, 1, hold_core, NULL) == 0x2,
	    "the hold takes member 1's halt sample");
	bzero(samples, sizeof(samples));
	samples[1].taken = SEQ_SAMPLE_ERRORS;
	samples[1].cm_errors = 1;
	TEST_REQUIRE(context, seq_fixture_slot(&f, samples, &r) &&
	    r.executed == 0x1, "member 0 runs alone");
	TEST_CHECK(context, !core_of(&f, 0).trap_pending &&
	    (r.fx[0].record.seq_marks & (CM2_SEQ_MARKS_SEQ_TRAP_MODEL |
	    CM2_SEQ_MARKS_NEXUS_ERROR_COMBINE |
	    CM2_SEQ_MARKS_HALTED_SECTION_UNCLOCKED)) == 0 &&
	    r.halt_samples == 0 && core_of(&f, 1).ucsr1_latched == 0,
	    "member 0 takes no vector 0 and marks no error reading; the "
	    "held member latches nothing");

	(void)edit_core(&f, 1, continue_core, NULL);
	TEST_REQUIRE(context, seq_fixture_slot(&f, samples, &r) &&
	    r.executed == 0x3, "both run");
	c1 = core_of(&f, 1);
	TEST_CHECK(context, c1.ucsr1_latched == SEQ_UCSR1_CM_LOWER &&
	    marked(&r, 1, CM2_SEQ_MARKS_SEQ_CM_ERROR_HALVES |
	    CM2_SEQ_MARKS_SEQ_BREAKPOINT_HOLD) &&
	    (r.fx[1].kinds & SEQ_FX_SAMPLE) != 0,
	    "member 1 latches its half-0 line");
	(void)slot(&f, &r);
	TEST_CHECK(context, core_of(&f, 0).trap_pending &&
	    core_of(&f, 1).trap_pending, "then the whole group traps");
	seq_fixture_fini(&f);
}

/*
 * Breakpoints [companion 4.7]: the slot that chooses a word
 * with BREAKPOINT holds the core, with the image holding the word's
 * address and raw word; the stop transition counts a halt sample and sets
 * slots_running to 0. A continue runs the word once, marked; the reset
 * word's jump to 0 holds at a breakpoint there too.
 */
static void
test_breakpoint(test_context_t *context)
{
	seq_fixture_t f;
	seq_fixture_slot_t r;
	cm2_error_t error;
	uint64_t state;
	seq_core_t c;

	if (!open_fixture(context, &f, 1))
		return;
	PUT(&f, 0, 0x2ff, FIELD(SEQ_I, MICROWORD_SEQ_I_CONT));
	PUT(&f, 0, 0x300, JUMP(0x10301));
	PUT(&f, 0, 0x301, FIELD(BREAKPOINT, 1), JUMP(0x301));
	seq_fixture_run_at(&f, 0, 0x2ff);
	(void)slot(&f, &r);
	TEST_CHECK(context, r.halt_samples == 0, "no halt sample yet");
	TEST_REQUIRE(context, slot(&f, &r), "the holding slot commits");
	c = core_of(&f, 0);
	TEST_CHECK(context, (r.fx[0].kinds & SEQ_FX_HOLD) != 0 &&
	    c.breakpoint_held && !seq_core_running(&c) && c.next_address ==
	    0x301 && c.saved_address == 0x10301 && memcmp(&c.saved_word,
	    &seq_fixture_memories(&f, 0).raw[0x301], sizeof(c.saved_word))
	    == 0, "the hold, with the word's address and word in the image");
	TEST_CHECK(context, r.halt_samples == 0x1 && c.slots_running == 0,
	    "the stop transition: a halt sample and slots_running 0");
	TEST_CHECK_STATUS(context, seq_register_read(f.seq, 0, "run-state", 0,
	    &state, &error), CM2_OK, &error);
	TEST_CHECK(context, state == CM2_SEQ_RUN_HELD, "run-state %llu at "
	    "the hold", (unsigned long long)state);
	TEST_CHECK(context, !slot(&f, &r) && r.executed == 0,
	    "a held core runs no slot");

	(void)edit_core(&f, 0, continue_core, NULL);
	TEST_REQUIRE(context, slot(&f, &r), "the released word runs");
	c = core_of(&f, 0);
	TEST_CHECK(context, marked(&r, 0, CM2_SEQ_MARKS_SEQ_BREAKPOINT_HOLD) &&
	    c.breakpoint_held && !c.breakpoint_released &&
	    r.halt_samples == 0x1, "it runs once, marked, and holds at "
	    "itself again");

	/* The reset word holds at a breakpoint at 0. */
	PUT(&f, 0, 0, FIELD(BREAKPOINT, 1));
	c = core_of(&f, 0);
	c.breakpoint_held = false;
	c.reset_word_next = true;
	c.trap_enable = false;
	(void)seq_fixture_set_core(&f, 0, &c);
	TEST_REQUIRE(context, slot(&f, &r), "the reset word runs");
	c = core_of(&f, 0);
	TEST_CHECK(context, c.breakpoint_held && c.next_address == 0 &&
	    c.saved_address == 0 && r.halt_samples == 0x1,
	    "the reset word's jump to 0 holds");
	seq_fixture_fini(&f);
}

/*
 * The trap image is saved when the trap is taken, not when it is decided
 * [companion 4.7] (reading seq-trap-model): a word at a that decides a
 * trap while choosing a + 1, which has BREAKPOINT, holds the core with
 * the image of a + 1, and the decided trap leaves that image alone until
 * the released word takes it, saving a and its word. Both vectors that
 * save an image: 3 from FORCE-TRAP, and 0 from the word's even parity
 * with traps enabled.
 */
static void
test_trap_image_at_taking(test_context_t *context)
{
	static const seq_field_value_t plain[] = {
		FIELD(SEQ_I, MICROWORD_SEQ_I_CONT),
	};
	static const struct {
		uint16_t	a;
		uint8_t		vector;
	} cases[] = {
		{ 0x200, SEQ_TRAP_VECTOR_FORCED },
		{ 0x300, SEQ_TRAP_VECTOR_ERROR },
	};
	seq_fixture_t f;
	seq_fixture_slot_t r;
	seq_core_t c;

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		uint16_t a = cases[i].a;
		uint16_t vector_word = (uint16_t)(0xfff0 + cases[i].vector);

		if (!open_fixture(context, &f, 1))
			return;
		if (cases[i].vector == SEQ_TRAP_VECTOR_FORCED)
			PUT(&f, 0, a, FIELD(ENC_FLD_A,
			    MICROWORD_ENC_FLD_A_FORCE_TRAP));
		else
			put_word_even_parity(&f, 0, a, plain,
			    CM2_NITEMS(plain));
		PUT(&f, 0, (uint16_t)(a + 1), FIELD(BREAKPOINT, 1));
		PUT(&f, 0, vector_word, JUMP(vector_word));
		seq_fixture_run_at(&f, 0, a);
		(void)edit_core(&f, 0, enable_traps, NULL);

		TEST_REQUIRE(context, slot(&f, &r),
		    "vector %u: the deciding slot commits", cases[i].vector);
		c = core_of(&f, 0);
		TEST_CHECK(context, c.breakpoint_held && c.trap_pending &&
		    c.trap_vector == cases[i].vector && c.trap_address == a &&
		    c.saved_address == (uint32_t)a + 1 &&
		    memcmp(&c.saved_word,
		    &seq_fixture_memories(&f, 0).raw[a + 1],
		    sizeof(c.saved_word)) == 0, "vector %u: the hold's image "
		    "stands beside the decided trap: image 0x%x",
		    cases[i].vector, c.saved_address);

		(void)edit_core(&f, 0, continue_core, NULL);
		TEST_REQUIRE(context, slot(&f, &r),
		    "vector %u: the released word commits", cases[i].vector);
		c = core_of(&f, 0);
		TEST_CHECK(context, c.next_address == vector_word &&
		    c.bank == 3 && c.saved_address == a &&
		    memcmp(&c.saved_word, &seq_fixture_memories(&f, 0).raw[a],
		    sizeof(c.saved_word)) == 0, "vector %u: taking the trap "
		    "saves a and its word: image 0x%x", cases[i].vector,
		    c.saved_address);
		seq_fixture_fini(&f);
	}
}

/* Words of the input FIFO tests. */
static void
put_wait_on_ifor(seq_fixture_t *f, uint16_t addr)
{
	PUT(f, 0, addr, FIELD(SEQ_I, MICROWORD_SEQ_I_CJP), FIELD(INVT_BR, 1),
	    FIELD(BR_CNTL, MICROWORD_BR_CNTL_IFOR), FIELD(NA_SF, addr));
}

/*
 * The holding register [companion 2.10]: a pushed word is moved in by
 * the first slot and seen by condition 5 in the second; a pop of an
 * empty register is ignored; back-to-back pops; a word with a false
 * parity flag latches bit 6 at its refill; and the 513 words a core that
 * pops nothing holds, the holding register's place filled only by a
 * running slot's refill.
 */
static void
test_input_fifo(test_context_t *context)
{
	seq_fixture_t f;
	seq_fixture_slot_t r;
	cm2_seq_lines_t lines;
	seq_core_t c;

	if (!open_fixture(context, &f, 1))
		return;
	put_wait_on_ifor(&f, 0x400);
	seq_fixture_run_at(&f, 0, 0x400);
	(void)slot(&f, &r);
	TEST_CHECK(context, core_of(&f, 0).next_address == 0x400 &&
	    (r.fx[0].kinds & SEQ_FX_IFIFO_REFILL) == 0, "waiting, empty");
	TEST_REQUIRE(context, seq_fixture_push(&f, 0, 0xabc, true), "push");
	(void)slot(&f, &r);
	c = core_of(&f, 0);
	TEST_CHECK(context, c.next_address == 0x400 && c.ififo_head_full &&
	    c.ififo_head == 0xabc && (r.fx[0].kinds & SEQ_FX_IFIFO_REFILL) !=
	    0 && marked(&r, 0, CM2_SEQ_MARKS_SEQ_IFIFO_MODEL),
	    "the first slot moves the word in");
	(void)slot(&f, &r);
	TEST_CHECK(context, core_of(&f, 0).next_address == 0x401,
	    "the second slot sees IFOR");

	/* Pops: of an empty register, then back to back. */
	PUT(&f, 0, 0x500, FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_POP_IFIFO));
	PUT(&f, 0, 0x501, FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_POP_IFIFO));
	PUT(&f, 0, 0x502, FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_POP_IFIFO));
	c = core_of(&f, 0);
	c.ififo_head_full = false;
	(void)seq_fixture_set_core(&f, 0, &c);
	(void)seq_fixture_push(&f, 0, 1, true);
	(void)seq_fixture_push(&f, 0, 2, false);
	seq_fixture_run_at(&f, 0, 0x500);
	(void)slot(&f, &r);
	c = core_of(&f, 0);
	TEST_CHECK(context, (r.fx[0].kinds & SEQ_FX_IFIFO_POP) == 0 &&
	    c.ififo_head == 1 && c.ififo_head_full,
	    "a pop of an empty register is ignored; the refill follows");
	(void)slot(&f, &r);
	c = core_of(&f, 0);
	TEST_CHECK(context, (r.fx[0].kinds & (SEQ_FX_IFIFO_POP |
	    SEQ_FX_IFIFO_REFILL)) == (SEQ_FX_IFIFO_POP | SEQ_FX_IFIFO_REFILL) &&
	    c.ififo_head == 2 && !c.ififo_head_parity_ok &&
	    (c.ucsr1_latched & SEQ_UCSR1_IFIFO_PARITY) != 0,
	    "a pop and a refill in one slot; the false flag latches bit 6");
	(void)slot(&f, &r);
	c = core_of(&f, 0);
	TEST_CHECK(context, !c.ififo_head_full && c.ififo_head == 2 &&
	    (r.fx[0].kinds & SEQ_FX_IFIFO_REFILL) == 0,
	    "the last pop empties the register, which keeps its word");

	/*
	 * 513 words in a core that pops nothing: the first push is moved
	 * into the holding register by a running slot, after which the
	 * chips are empty and say so; 512 more fill the chips, and the next
	 * push is refused, changing nothing (research survey 31, finding 2).
	 */
	PUT(&f, 0, 0x600, JUMP(0x600));
	c = core_of(&f, 0);
	c.ififo_head_full = false;
	(void)seq_fixture_set_core(&f, 0, &c);
	seq_fixture_run_at(&f, 0, 0x600);
	TEST_REQUIRE(context, seq_fixture_push(&f, 0, 1000, true), "push 1");
	(void)slot(&f, &r);
	cm2_seq_lines(f.seq, 0, &lines);
	TEST_CHECK(context, core_of(&f, 0).ififo_head_full &&
	    lines.ififo_empty && lines.ififo_capacity == SEQ_FIFO_DEPTH,
	    "one word in the holding register: the chips empty, capacity 512");
	for (uint32_t i = 1; i <= SEQ_FIFO_DEPTH; i++) {
		if (!seq_fixture_push(&f, 0, 1000 + i, true))
			break;
	}
	cm2_seq_lines(f.seq, 0, &lines);
	TEST_CHECK(context, lines.ififo_full && lines.ififo_capacity == 0 &&
	    !lines.ififo_empty &&
	    seq_fixture_ififo_count(&f, 0) == SEQ_FIFO_DEPTH,
	    "513 words held: full, capacity 0");
	TEST_CHECK(context, !seq_fixture_push(&f, 0, 2000, true) &&
	    seq_fixture_ififo_count(&f, 0) ==
	    SEQ_FIFO_DEPTH && core_of(&f, 0).ififo_head == 1000,
	    "the 514th push is refused, changing nothing");
	seq_fixture_fini(&f);
}

/* Fill core's output chips with 512 words, 0 to 511, good parity. */
static void
fill_output_chips(seq_fixture_t *f, uint32_t core)
{
	seq_fixture_fill(f, core, SEQ_FIFO_OUTPUT, SEQ_FIFO_DEPTH, 0);
}

/* Run a Y-bus load of value into the output FIFO destination dest. */
static void
output_load(seq_fixture_t *f, uint32_t dest, uint32_t value,
    seq_fixture_slot_t *r)
{
	(void)RUN_WORD(f, NULL, NULL, NULL, r,
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32), FIELD(LIT, value),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, dest));
}

/*
 * The output half registers in both orders and a half loaded twice
 * (reading seq-ofifo-model). A push to full output chips becomes the
 * pending word, with no effect on the chips; the next host pop moves it
 * in behind the 511 words left, and it comes out last (research survey
 * 31, finding 4).
 */
static void
test_output_fifo(test_context_t *context)
{
	const uint32_t lo = MICROWORD_YBUS_DEST_SEL_OFIFO_LO;
	const uint32_t hi = MICROWORD_YBUS_DEST_SEL_OFIFO_HI;
	seq_fixture_t f;
	seq_fixture_slot_t r;
	cm2_seq_word_t word;

	if (!open_fixture(context, &f, 1))
		return;
	output_load(&f, lo, 0x1111aaaa, &r);
	TEST_CHECK(context, (r.fx[0].kinds & SEQ_FX_OFIFO_PUSH) == 0 &&
	    core_of(&f, 0).ofifo_held == SEQ_OFIFO_HELD_LOW,
	    "the low half alone waits");
	output_load(&f, hi, 0x2222bbbb, &r);
	TEST_CHECK(context, (r.fx[0].kinds & SEQ_FX_OFIFO_PUSH) != 0 &&
	    seq_fixture_pop(&f, 0, &word) && word.data == 0x2222aaaa &&
	    core_of(&f, 0).ofifo_held == SEQ_OFIFO_HELD_NONE,
	    "low then high pushes 0x%08x",
	    word.data);
	output_load(&f, hi, 0x3333cccc, &r);
	output_load(&f, lo, 0x4444dddd, &r);
	TEST_CHECK(context, seq_fixture_pop(&f, 0, &word) &&
	    word.data == 0x3333dddd, "high then low pushes 0x%08x",
	    word.data);
	output_load(&f, lo, 0x0000aaaa, &r);
	output_load(&f, lo, 0x0000eeee, &r);
	output_load(&f, hi, 0x5555ffff, &r);
	TEST_CHECK(context, seq_fixture_pop(&f, 0, &word) &&
	    word.data == 0x5555eeee && !seq_fixture_pop(&f, 0, &word),
	    "a half loaded twice keeps its second value");

	fill_output_chips(&f, 0);
	(void)RUN_WORD(&f, NULL, NULL, NULL, &r,
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32), FIELD(LIT, 0x77),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_OFIFO),
	    FIELD(ENC_FLD_B, MICROWORD_ENC_FLD_B_OFIFO_PARITY_ERROR));
	TEST_CHECK(context, r.committed && (r.fx[0].kinds &
	    SEQ_FX_OFIFO_PUSH) == 0 && marked(&r, 0,
	    CM2_SEQ_MARKS_SEQ_OFIFO_MODEL) && seq_ofifo_count(
	    seq_fixture_memories(&f, 0).ofifo) == SEQ_FIFO_DEPTH,
	    "a push to full output chips changes no chip, marked");
	TEST_CHECK(context, core_of(&f, 0).ofifo_pending_valid &&
	    core_of(&f, 0).ofifo_pending == 0x77 &&
	    !core_of(&f, 0).ofifo_pending_parity_ok,
	    "the word and its flag are pending");

	TEST_CHECK(context, seq_fixture_pop(&f, 0, &word) && word.data == 0 &&
	    !core_of(&f, 0).ofifo_pending_valid &&
	    core_of(&f, 0).ofifo_pending == 0 &&
	    !core_of(&f, 0).ofifo_pending_parity_ok && seq_ofifo_count(
	    seq_fixture_memories(&f, 0).ofifo) == SEQ_FIFO_DEPTH,
	    "a host pop takes the oldest word and moves the pending one in");
	for (uint32_t i = 1; i < SEQ_FIFO_DEPTH; i++) {
		if (!seq_fixture_pop(&f, 0, &word) || word.data != i)
			break;
	}
	TEST_CHECK(context, word.data == SEQ_FIFO_DEPTH - 1 &&
	    seq_fixture_pop(&f, 0, &word) && word.data == 0x77 &&
	    !word.parity_ok && !seq_fixture_pop(&f, 0, &word),
	    "the pending word comes out after the 512 before it");
	seq_fixture_fini(&f);
}

/* Set the committed chip-select register to *arg. */
static void
set_chip_select(seq_core_t *c, void *arg)
{
	c->chip_select = *(const uint16_t *)arg;
}

/* The quarter tag of core 0's output word offset places after the oldest. */
static int
output_tag(const seq_fixture_t *f, uint32_t offset)
{
	seq_ofifo_word_t word;

	if (!seq_ofifo_peek(seq_fixture_memories(f, 0).ofifo, offset, &word))
		return (-1);
	return (word.quarter);
}

/*
 * An output word's quarter tag is formed from the chip-select register
 * as committed before the pushing slot, in the fixture's array's
 * sections: a whole-word push takes it; a push
 * after a word that loads the register takes the loaded value; a word
 * assembled from halves takes the register as its push finds it, not as
 * its first half did (reading nexus-read-arbitration); a push to full
 * chips keeps its tag in the pending registers, and the host pop that
 * moves the word into the chips moves the tag with it.
 */
static void
test_output_quarter_tags(test_context_t *context)
{
	seq_fixture_slot_t r;
	cm2_seq_word_t word;
	uint32_t section;
	seq_fixture_t f;
	uint16_t cs;

	if (!open_fixture(context, &f, 1))
		return;
	section = cm2_array_section_chips(f.array);
	cs = (uint16_t)(3 * section + 5);
	(void)RUN_WORD(&f, set_chip_select, &cs, NULL, &r,
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32), FIELD(LIT, 0x11),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_OFIFO));
	TEST_CHECK(context, r.committed && r.fx[0].ofifo_quarter == 3 &&
	    output_tag(&f, 0) == 3, "a push under chip select 0x%x is "
	    "tagged %d", cs, output_tag(&f, 0));
	(void)seq_fixture_pop(&f, 0, &word);

	/* Word 100 loads the register; word 101 pushes. */
	cs = 0;
	PUT(&f, 0, 100, FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32),
	    FIELD(LIT, 2 * section),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_CHIP_SEL));
	PUT(&f, 0, 101, FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32), FIELD(LIT, 0x22),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_OFIFO));
	seq_fixture_run_at(&f, 0, 100);
	(void)restore_core_edit(&f, 0, set_chip_select, &cs);
	TEST_CHECK(context, slot(&f, &r) && slot(&f, &r) &&
	    r.fx[0].ofifo_quarter == 2 && output_tag(&f, 0) == 2, "a push "
	    "after the word that loaded chip select 0x%x is tagged %d",
	    2 * section, output_tag(&f, 0));
	(void)seq_fixture_pop(&f, 0, &word);

	/* The high half under one section, the push under another. */
	cs = (uint16_t)section;
	(void)RUN_WORD(&f, set_chip_select, &cs, NULL, &r,
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32),
	    FIELD(LIT, 0x3333cccc),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_OFIFO_HI));
	cs = (uint16_t)(3 * section);
	(void)RUN_WORD(&f, set_chip_select, &cs, NULL, &r,
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32),
	    FIELD(LIT, 0x4444dddd),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_OFIFO_LO));
	TEST_CHECK(context, (r.fx[0].kinds & SEQ_FX_OFIFO_PUSH) != 0 &&
	    output_tag(&f, 0) == 3, "a word assembled from halves takes "
	    "the tag its push finds, %d", output_tag(&f, 0));
	(void)seq_fixture_pop(&f, 0, &word);

	/*
	 * A pending word keeps its tag through the pop that moves it in,
	 * the chip select having moved to another section in between.
	 */
	fill_output_chips(&f, 0);
	cs = (uint16_t)(section + 1);
	(void)RUN_WORD(&f, set_chip_select, &cs, NULL, &r,
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32), FIELD(LIT, 0x77),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_OFIFO));
	TEST_CHECK(context, r.committed && core_of(&f, 0).ofifo_pending_valid &&
	    core_of(&f, 0).ofifo_pending_quarter == 1 &&
	    output_tag(&f, SEQ_FIFO_DEPTH - 1) == 0, "the pending word's "
	    "tag %u waits beside the chips",
	    core_of(&f, 0).ofifo_pending_quarter);
	cs = (uint16_t)(3 * section);
	(void)restore_core_edit(&f, 0, set_chip_select, &cs);
	TEST_CHECK(context, seq_fixture_pop(&f, 0, &word) &&
	    !core_of(&f, 0).ofifo_pending_valid &&
	    core_of(&f, 0).ofifo_pending_quarter == 0 &&
	    output_tag(&f, SEQ_FIFO_DEPTH - 1) == 1, "the pop under chip "
	    "select 0x%x moves the pending word in with its tag, %d", cs,
	    output_tag(&f, SEQ_FIFO_DEPTH - 1));
	seq_fixture_fini(&f);
}

/*
 * One overrun of test_ofifo_overrun: the slot stopped at 100 with
 * ofifo-overrun and nothing else, and nothing of it committed: the core
 * equals before, its pending word is kept and its output chips are
 * still full.
 */
static void
check_overrun(test_context_t *context, seq_fixture_t *f,
    const seq_fixture_slot_t *r, const seq_core_t *before, const char *what)
{
	seq_core_t after = core_of(f, 0);

	TEST_CHECK(context, !r->committed && r->stopped_core == 0 &&
	    r->fx[0].kinds == SEQ_FX_STOP &&
	    r->fx[0].stop.reason == CM2_SEQ_STOP_OFIFO_OVERRUN &&
	    r->fx[0].stop.address == 100, "%s: stop %s", what,
	    cm2_seq_stop_name(r->fx[0].stop.reason));
	TEST_CHECK(context, strcmp(r->stop_text,
	    "sequencer 0 loads the output FIFO's registers at 0x00064 while "
	    "a word is pending") == 0, "%s: the message is \"%s\"", what,
	    r->stop_text);
	TEST_CHECK(context, memcmp(&after, before, sizeof(after)) == 0 &&
	    after.ofifo_pending_valid && after.ofifo_pending == 0x5150 &&
	    seq_fixture_ofifo_count(f, 0) ==
	    SEQ_FIFO_DEPTH, "%s: nothing of the slot committed, the pending "
	    "word kept", what);
}

/* Make core 0's pending output word 0x5150, its chips full. */
static void
pend_output_word(seq_core_t *c, void *arg CM2_UNUSED)
{
	c->ofifo_pending = 0x5150;
	c->ofifo_pending_valid = true;
	c->ofifo_pending_parity_ok = true;
	c->ofifo_held = SEQ_OFIFO_HELD_NONE;
}

/*
 * ofifo-overrun: a whole-word push, an OFIFO-LO and an OFIFO-HI while a
 * word is pending stop the slot, decided from committed state, with
 * nothing of the slot committed and the pending word kept. The pending
 * word is restored beside full chips, as a run leaves it.
 */
static void
test_ofifo_overrun(test_context_t *context)
{
	static const uint8_t loads[] = {
		MICROWORD_YBUS_DEST_SEL_OFIFO,
		MICROWORD_YBUS_DEST_SEL_OFIFO_LO,
		MICROWORD_YBUS_DEST_SEL_OFIFO_HI,
	};
	static const char *const names[] = { "OFIFO", "OFIFO-LO", "OFIFO-HI" };
	seq_fixture_t f;
	seq_fixture_slot_t r;
	seq_core_t before, pending;

	if (!open_fixture(context, &f, 1))
		return;
	fill_output_chips(&f, 0);
	for (size_t i = 0; i < CM2_NITEMS(loads); i++) {
		PUT(&f, 0, 100, FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
		    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32),
		    FIELD(LIT, 0x99), FIELD(YBUS_SRC_SEL,
		    MICROWORD_YBUS_SRC_SEL_BYPASS), FIELD(YBUS_DEST_SEL,
		    loads[i]), FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_INC_COUNTER),
		    FIELD(SRAM_W, MICROWORD_SRAM_W_WRITE));
		seq_fixture_run_at(&f, 0, 100);
		pending = core_of(&f, 0);
		pend_output_word(&pending, NULL);
		(void)seq_fixture_set_core(&f, 0, &pending);
		before = core_of(&f, 0);
		(void)slot(&f, &r);
		check_overrun(context, &f, &r, &before, names[i]);
		TEST_CHECK(context, seq_fixture_memories(&f, 0).scratch[0].data
		    == 0, "%s: no scratch write", names[i]);
	}

	/* Any other destination runs while the word waits. */
	PUT(&f, 0, 100, FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_SR));
	seq_fixture_run_at(&f, 0, 100);
	TEST_CHECK(context, slot(&f, &r) && core_of(&f, 0).ofifo_pending_valid,
	    "a load of another register commits, the word still pending");
	seq_fixture_fini(&f);
}

#define DELIVERY_STEPS	3000

/*
 * One delivery run's reference: the words the input FIFO accepted, in
 * order, those the host popped, and how many pending words a host pop
 * moved into the output chips.
 */
typedef struct delivery {
	cm2_seq_word_t	accepted[DELIVERY_STEPS];
	cm2_seq_word_t	popped[DELIVERY_STEPS];
	size_t		naccepted;
	size_t		npopped;
	uint32_t	next_data;
	uint32_t	moved_in;
} delivery_t;

/*
 * The words a delivery run still holds, in the order they will reach
 * the host: those the host popped, then the output chips', the pending
 * word, the holding register's and the input chips'. Returns the count,
 * at most max; *output_side is how many of them crossed to the output.
 */
static size_t
words_in_order(const seq_fixture_t *f, const delivery_t *d,
    cm2_seq_word_t *out, size_t max, size_t *output_side)
{
	const seq_memories_view_t mem = seq_fixture_memories(f, 0);
	const seq_core_t *c = seq_core(f->seq, 0);
	seq_ofifo_word_t output;
	cm2_seq_word_t word;
	size_t n = 0;

#define APPEND(value)							\
	do {								\
		if (n < max)						\
			out[n] = (value);				\
		n++;							\
	} while (0)
	for (size_t i = 0; i < d->npopped; i++)
		APPEND(d->popped[i]);
	for (uint32_t i = 0; seq_ofifo_peek(mem.ofifo, i, &output); i++) {
		word.data = output.data;
		word.parity_ok = output.parity_ok;
		APPEND(word);
	}
	if (c->ofifo_pending_valid) {
		word.data = c->ofifo_pending;
		word.parity_ok = c->ofifo_pending_parity_ok;
		APPEND(word);
	}
	*output_side = n;
	if (c->ififo_head_full) {
		word.data = c->ififo_head;
		word.parity_ok = c->ififo_head_parity_ok;
		APPEND(word);
	}
	for (uint32_t i = 0; seq_fifo_peek(mem.ififo, i, &word); i++)
		APPEND(word);
#undef APPEND
	return (n);
}

/*
 * Whether the words held are exactly the accepted ones in order, none
 * lost, duplicated or replaced. A word keeps its data end to end and its
 * pushed parity while on the input side; the copy loop pushes it to the
 * output with good parity, since its word sets no OFIFO-PARITY-ERROR.
 */
static bool
held_in_order(const seq_fixture_t *f, const delivery_t *d)
{
	static cm2_seq_word_t held[DELIVERY_STEPS];
	size_t n, output_side;

	n = words_in_order(f, d, held, CM2_NITEMS(held), &output_side);
	if (n != d->naccepted)
		return (false);
	for (size_t i = 0; i < n; i++) {
		bool parity_ok = i < output_side || d->accepted[i].parity_ok;

		if (held[i].data != d->accepted[i].data ||
		    held[i].parity_ok != parity_ok)
			return (false);
	}
	return (true);
}

/*
 * One step's host traffic: a push of the next word half the time, which
 * the reference records when the chips take it, and a pop one time in
 * pop_odds * 3, counting the pending words it moves in.
 */
static void
host_traffic(test_context_t *context, seq_fixture_t *f, uint64_t *rng,
    uint64_t pop_odds, delivery_t *d)
{
	cm2_seq_word_t word;
	uint32_t in_before;
	bool pending_before;

	if (seq_fixture_random(rng) % 2 == 0) {
		word.data = d->next_data++;
		word.parity_ok = seq_fixture_random(rng) % 8 != 0;
		in_before = seq_fixture_ififo_count(f, 0);
		if (seq_fixture_push(f, 0, word.data, word.parity_ok))
			d->accepted[d->naccepted++] = word;
		else
			TEST_CHECK(context, in_before == SEQ_FIFO_DEPTH,
			    "a push refused below full chips");
	}
	if (seq_fixture_random(rng) % (pop_odds * 3) != 0)
		return;
	pending_before = seq_core(f->seq, 0)->ofifo_pending_valid;
	if (seq_fixture_pop(f, 0, &word)) {
		d->popped[d->npopped++] = word;
		if (pending_before)
			d->moved_in++;
	}
}

/*
 * FIFO delivery (S9) at the compute level: random interleavings of host
 * pushes and pops with the copy loop of IF-TO-OF-FOREVER, against a
 * reference queue of the words the input FIFO accepted. After every
 * slot and host operation the words still held, with those popped, are
 * exactly the accepted words in order, data and parity. A host push to
 * full input chips changes nothing. A run whose host pops too slowly
 * ends in ofifo-overrun, with that slot's effects absent; in others a
 * pop moves the pending word in.
 */
static void
test_fifo_delivery(test_context_t *context)
{
	static delivery_t d;
	uint64_t rng = 0x452821e638d01377;
	uint32_t moved_in = 0;
	int overruns = 0;

	for (int trial = 0; trial < 24; trial++) {
		/* The host pops one time in pop_odds * 3; 1 keeps up best. */
		uint64_t pop_odds = 1 + seq_fixture_random(&rng) % 6;
		seq_fixture_t f;
		seq_fixture_slot_t r;

		if (!open_fixture(context, &f, 1))
			return;
		bzero(&d, sizeof(d));
		d.next_data = 1;
		put_wait_on_ifor(&f, COPY_LOOP);
		PUT(&f, 0, COPY_LOOP + 1, FIELD(DBUS_SRC_SEL,
		    MICROWORD_DBUS_SRC_SEL_IFIFO),
		    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
		    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_OFIFO),
		    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_POP_IFIFO),
		    JUMP(COPY_LOOP));
		seq_fixture_run_at(&f, 0, COPY_LOOP);

		for (int step = 0; step < DELIVERY_STEPS; step++) {
			seq_core_t before;
			bool stopped, in_order;

			host_traffic(context, &f, &rng, pop_odds, &d);
			before = core_of(&f, 0);
			stopped = !slot(&f, &r);
			if (stopped) {
				TEST_CHECK(context, r.stopped_core == 0 &&
				    r.fx[0].stop.reason ==
				    CM2_SEQ_STOP_OFIFO_OVERRUN &&
				    before.ofifo_pending_valid &&
				    !seq_core_differs(&before,
				    seq_core(f.seq, 0), NULL,
				    CM2_SCHEMA_COMPARED, NULL), "trial %d: the "
				    "run ends in ofifo-overrun, changing "
				    "nothing", trial);
				overruns++;
			}
			in_order = held_in_order(&f, &d);
			TEST_CHECK(context, in_order, "trial %d step %d: the "
			    "words held are not the %zu accepted, in order",
			    trial, step, d.naccepted);
			if (stopped || !in_order)
				break;
		}
		moved_in += d.moved_in;
		seq_fixture_fini(&f);
	}
	TEST_CHECK(context, overruns > 0 && overruns < 24,
	    "some runs and not all end in ofifo-overrun: %d", overruns);
	TEST_CHECK(context, moved_in > 0,
	    "host pops moved %u pending words in", moved_in);
}

static void
request_host_trap_6(seq_core_t *c, void *arg CM2_UNUSED)
{
	c->host_trap = 6;
}

/*
 * IF-TO-OF-FOREVER, on words planted from the description of the decoded
 * image's vector 6 and the routine's two words [companion 3.5, 4.5,
 * 4.7], the routine at COPY_LOOP: host trap 6 reaches the routine
 * through 0xFFF6; a word pushed while the core waits is
 * moved in by the first slot, seen by the second and copied to the
 * output FIFO and popped by the third. Every word comes back in order
 * and unchanged.
 */
static void
test_if_to_of_forever(test_context_t *context)
{
	static const uint32_t words[] = { 0xc0ffee00, 0x12345678, 0 };
	seq_fixture_t f;
	seq_fixture_slot_t r;
	cm2_seq_word_t word;
	seq_core_t c;
	size_t popped = 0;

	if (!open_fixture(context, &f, 1))
		return;
	PUT(&f, 0, 0xfff6, JUMP(COPY_LOOP));
	put_wait_on_ifor(&f, COPY_LOOP);
	PUT(&f, 0, COPY_LOOP + 1, FIELD(DBUS_SRC_SEL,
	    MICROWORD_DBUS_SRC_SEL_IFIFO),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_OFIFO),
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_POP_IFIFO), JUMP(COPY_LOOP));
	PUT(&f, 0, 0x10, FIELD(SEQ_I, MICROWORD_SEQ_I_CONT));
	PUT(&f, 0, 0x11, FIELD(SEQ_I, MICROWORD_SEQ_I_CONT));
	(void)edit_core(&f, 0, request_host_trap_6, NULL);
	seq_fixture_run_at(&f, 0, 0x10);

	(void)slot(&f, &r);
	(void)slot(&f, &r);
	c = core_of(&f, 0);
	TEST_CHECK(context, c.next_address == 0xfff6 && c.bank == 3,
	    "host trap 6 goes to 0xFFF6");
	(void)slot(&f, &r);
	(void)slot(&f, &r);
	TEST_CHECK(context, core_of(&f, 0).next_address == COPY_LOOP,
	    "waiting at the copy loop");

	(void)seq_fixture_push(&f, 0, words[0], true);
	(void)slot(&f, &r);
	TEST_CHECK(context, core_of(&f, 0).next_address == COPY_LOOP &&
	    core_of(&f, 0).ififo_head_full, "the first slot moves it in");
	(void)slot(&f, &r);
	TEST_CHECK(context, core_of(&f, 0).next_address == COPY_LOOP + 1,
	    "the second sees IFOR");
	(void)slot(&f, &r);
	TEST_CHECK(context, (r.fx[0].kinds & SEQ_FX_OFIFO_PUSH) != 0 &&
	    r.fx[0].ofifo_word == words[0] && !core_of(&f, 0).ififo_head_full,
	    "the third copies and pops it");

	for (size_t i = 1; i < CM2_NITEMS(words); i++)
		(void)seq_fixture_push(&f, 0, words[i], true);
	for (int i = 0; i < 12; i++)
		(void)slot(&f, &r);
	while (seq_fixture_pop(&f, 0, &word)) {
		TEST_CHECK(context, popped < CM2_NITEMS(words) &&
		    word.data == words[popped] && word.parity_ok,
		    "word %zu back in order: 0x%08x", popped, word.data);
		popped++;
	}
	TEST_CHECK(context, popped == CM2_NITEMS(words),
	    "every word returned: %zu", popped);
	seq_fixture_fini(&f);
}

/*
 * A breakpoint on a trap vector's word [design-sequencer.md 6.5]: the
 * slot that takes vector 0 or 3 saves the trapped word's image and,
 * choosing a vector word with BREAKPOINT, holds the core there, keeping
 * that image, saving none of its own and marking seq-breakpoint-hold;
 * a host vector saves no image, so the hold on its word saves that word.
 */
static void
test_breakpoint_on_vector(test_context_t *context)
{
	static const struct {
		uint8_t	vector;
		bool	keeps_trapped;	/* the image stays the trapped word's */
	} cases[] = {
		{ SEQ_TRAP_VECTOR_FORCED, true },
		{ 6, false },
	};
	seq_fixture_t f;
	seq_fixture_slot_t r;
	seq_core_t c;

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		uint16_t vector_word = (uint16_t)(0xfff0 + cases[i].vector);
		uint32_t expected_address;
		uint16_t expected_word;

		if (!open_fixture(context, &f, 1))
			return;
		if (cases[i].vector == SEQ_TRAP_VECTOR_FORCED)
			PUT(&f, 0, 0x200, FIELD(ENC_FLD_A,
			    MICROWORD_ENC_FLD_A_FORCE_TRAP));
		else
			PUT(&f, 0, 0x200, FIELD(SEQ_I, MICROWORD_SEQ_I_CONT));
		PUT(&f, 0, 0x201, FIELD(SEQ_I, MICROWORD_SEQ_I_CONT));
		PUT(&f, 0, vector_word, FIELD(BREAKPOINT, 1),
		    JUMP(vector_word));
		seq_fixture_run_at(&f, 0, 0x200);
		if (cases[i].vector == SEQ_TRAP_VECTOR_FORCED)
			(void)edit_core(&f, 0, enable_traps, NULL);
		else
			(void)edit_core(&f, 0, request_host_trap_6, NULL);

		TEST_REQUIRE(context, slot(&f, &r), "vector %u: the deciding "
		    "slot commits", cases[i].vector);
		TEST_REQUIRE(context, slot(&f, &r), "vector %u: the taking "
		    "slot commits", cases[i].vector);
		c = core_of(&f, 0);
		expected_address = cases[i].keeps_trapped ? 0x200 :
		    (0x30000u | vector_word);
		expected_word = cases[i].keeps_trapped ? 0x200 : vector_word;
		TEST_CHECK(context, c.breakpoint_held &&
		    (r.fx[0].kinds & SEQ_FX_HOLD) != 0 &&
		    c.next_address == vector_word &&
		    c.saved_address == expected_address &&
		    memcmp(&c.saved_word,
		    &seq_fixture_memories(&f, 0).raw[expected_word],
		    sizeof(c.saved_word)) == 0, "vector %u: held at its word, "
		    "image 0x%x", cases[i].vector, c.saved_address);
		TEST_CHECK(context, marked(&r, 0,
		    CM2_SEQ_MARKS_SEQ_BREAKPOINT_HOLD) ==
		    cases[i].keeps_trapped, "vector %u: seq-breakpoint-hold "
		    "marked only where the trap's image is kept",
		    cases[i].vector);
		seq_fixture_fini(&f);
	}
}

static void
clear_trap(seq_core_t *c, void *arg CM2_UNUSED)
{
	c->trap_pending = false;
	c->trap_vector = 0;
	c->trap_address = 0;
}

static void
set_effect_state(seq_core_t *c, void *arg CM2_UNUSED)
{
	c->ififo_head_full = true;
	c->stack_depth = 33;
}

/*
 * The effects record (invariant S3): each SEQ_FX_ bit is set by a word
 * planted to produce it and by no word that does not; SEQ_FX_LINES is set
 * exactly when the lines after the slot differ from those before, and
 * the record's lines equal the committed lines after the commit.
 */
static void
test_effects(test_context_t *context)
{
	seq_fixture_t f;
	seq_fixture_slot_t r;
	seq_samples_t samples;
	cm2_seq_lines_t lines;

	if (!open_fixture(context, &f, 1))
		return;
	(void)RUN_WORD(&f, NULL, NULL, NULL, &r, FIELD(SEQ_I,
	    MICROWORD_SEQ_I_CONT));
	TEST_CHECK(context, r.fx[0].kinds == SEQ_FX_BUNDLE,
	    "a plain word: the bundle alone, 0x%x", r.fx[0].kinds);

	(void)RUN_WORD(&f, set_effect_state, NULL, NULL, &r,
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_POP_IFIFO));
	TEST_CHECK(context, r.fx[0].kinds == (SEQ_FX_BUNDLE |
	    SEQ_FX_IFIFO_POP | SEQ_FX_LINES), "a pop: 0x%x", r.fx[0].kinds);
	cm2_seq_lines(f.seq, 0, &lines);
	TEST_CHECK(context, seq_lines_equal(&lines, &r.fx[0].lines),
	    "the record's lines are the committed lines");

	(void)seq_fixture_push(&f, 0, 9, true);
	(void)RUN_WORD(&f, NULL, NULL, NULL, &r, FIELD(SEQ_I,
	    MICROWORD_SEQ_I_CONT));
	TEST_CHECK(context, r.fx[0].kinds == (SEQ_FX_BUNDLE |
	    SEQ_FX_IFIFO_REFILL | SEQ_FX_LINES), "a refill: 0x%x",
	    r.fx[0].kinds);
	cm2_seq_lines(f.seq, 0, &lines);
	TEST_CHECK(context, seq_lines_equal(&lines, &r.fx[0].lines),
	    "the record's lines after a refill");

	(void)RUN_WORD(&f, NULL, NULL, NULL, &r,
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_OFIFO));
	TEST_CHECK(context, r.fx[0].kinds == (SEQ_FX_BUNDLE |
	    SEQ_FX_OFIFO_PUSH | SEQ_FX_LINES), "a push: 0x%x", r.fx[0].kinds);

	(void)RUN_WORD(&f, NULL, NULL, NULL, &r,
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32), FIELD(LIT, 0x99),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(SRAM_W, MICROWORD_SRAM_W_WRITE));
	TEST_CHECK(context, r.fx[0].kinds == (SEQ_FX_BUNDLE |
	    SEQ_FX_SCRATCH_WRITE) &&
	    seq_fixture_memories(&f, 0).scratch[0].data == 0x99 &&
	    seq_fixture_memories(&f, 0).scratch[0].parity_ok,
	    "a scratch write: 0x%x", r.fx[0].kinds);

	bzero(&samples, sizeof(samples));
	samples.taken = SEQ_SAMPLE_READ_DATA;
	(void)RUN_WORD(&f, NULL, NULL, &samples, &r,
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_RDATA));
	TEST_CHECK(context, r.fx[0].kinds == (SEQ_FX_BUNDLE | SEQ_FX_SAMPLE),
	    "a sample: 0x%x", r.fx[0].kinds);

	(void)RUN_WORD(&f, NULL, NULL, NULL, &r,
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_FORCE_TRAP));
	TEST_CHECK(context, r.fx[0].kinds == (SEQ_FX_BUNDLE | SEQ_FX_TRAP |
	    SEQ_FX_ERROR_LATCH | SEQ_FX_LINES), "a forced trap: 0x%x",
	    r.fx[0].kinds);

	PUT(&f, 0, 101, FIELD(BREAKPOINT, 1));
	(void)RUN_WORD(&f, clear_trap, NULL, NULL, &r, FIELD(SEQ_I,
	    MICROWORD_SEQ_I_CONT));
	TEST_CHECK(context, r.fx[0].kinds == (SEQ_FX_BUNDLE | SEQ_FX_HOLD),
	    "a hold: 0x%x", r.fx[0].kinds);
	seq_fixture_fini(&f);
}

/* The code the macroinstruction cases load into the dispatch register. */
#define MACRO_CODE	UINT16_C(0x123)

static void
set_dispatch(seq_core_t *c, void *arg CM2_UNUSED)
{
	c->dispatch = MACRO_CODE;
}

/* The dispatch register loaded, and the host's trap pending. */
static void
set_dispatch_trapped(seq_core_t *c, void *arg CM2_UNUSED)
{
	c->dispatch = MACRO_CODE;
	c->trap_pending = true;
	c->trap_vector = SEQ_TRAP_VECTOR_HOST;
	c->trap_address = 0;
}

/* Whether the slot recorded the start of MACRO_CODE. */
static bool
started_macro(const seq_fixture_slot_t *r)
{
	return ((r->fx[0].kinds & SEQ_FX_MACRO) != 0 &&
	    r->fx[0].macro_code == MACRO_CODE);
}

/*
 * Core 0's count of macroinstructions. Each case restores the core into
 * a fresh sequencer (restore_core_edit()), whose count starts at 0, so
 * the count after a case is that case's.
 */
static uint64_t
macros_counted(const seq_fixture_t *f)
{
	return (seq_core_observed(f->seq, 0)->macros);
}

/*
 * The start of a macroinstruction: a word with WCS-SP-4 whose
 * branch-address bus carries the dispatch register and whose 2910 takes
 * the bus records SEQ_FX_MACRO with the register's code, which the
 * commit counts and keeps; the same call without WCS-SP-4, a marked word
 * whose bus carries the literal, a marked call whose slot takes a trap,
 * one whose 2910 continues to the micro-PC, and one whose slot stops
 * each record nothing and count nothing.
 */
static void
test_macroinstruction_start(test_context_t *context)
{
	seq_fixture_t f;
	seq_fixture_slot_t r;

	if (!open_fixture(context, &f, 1))
		return;

	TEST_CHECK(context, RUN_WORD(&f, set_dispatch, NULL, NULL, &r,
	    FIELD(SEQ_I, MICROWORD_SEQ_I_CJS), FIELD(INVT_BR, 1),
	    FIELD(BR_BUS_SRC_SEL, MICROWORD_BR_BUS_SRC_SEL_DISPATCH),
	    FIELD(WCS_SP_4, 1)) && started_macro(&r) &&
	    core_of(&f, 0).next_address == MACRO_CODE &&
	    macros_counted(&f) == 1 &&
	    seq_core_observed(f.seq, 0)->macro_code[0] == MACRO_CODE,
	    "a marked call: kinds 0x%x, code 0x%x, %llu counted",
	    r.fx[0].kinds, r.fx[0].macro_code,
	    (unsigned long long)macros_counted(&f));

	TEST_CHECK(context, RUN_WORD(&f, set_dispatch, NULL, NULL, &r,
	    FIELD(SEQ_I, MICROWORD_SEQ_I_CJS), FIELD(INVT_BR, 1),
	    FIELD(BR_BUS_SRC_SEL, MICROWORD_BR_BUS_SRC_SEL_DISPATCH)) &&
	    (r.fx[0].kinds & SEQ_FX_MACRO) == 0 && macros_counted(&f) == 0 &&
	    core_of(&f, 0).next_address == MACRO_CODE,
	    "an unmarked call: kinds 0x%x", r.fx[0].kinds);

	TEST_CHECK(context, RUN_WORD(&f, set_dispatch, NULL, NULL, &r,
	    FIELD(SEQ_I, MICROWORD_SEQ_I_CJS), FIELD(INVT_BR, 1),
	    FIELD(NA_SF, 0x55), FIELD(WCS_SP_4, 1)) &&
	    (r.fx[0].kinds & SEQ_FX_MACRO) == 0 && macros_counted(&f) == 0 &&
	    core_of(&f, 0).next_address == 0x55,
	    "a marked call through the literal: kinds 0x%x", r.fx[0].kinds);

	TEST_CHECK(context, RUN_WORD(&f, set_dispatch_trapped, NULL, NULL, &r,
	    FIELD(SEQ_I, MICROWORD_SEQ_I_CJS), FIELD(INVT_BR, 1),
	    FIELD(BR_BUS_SRC_SEL, MICROWORD_BR_BUS_SRC_SEL_DISPATCH),
	    FIELD(WCS_SP_4, 1)) && (r.fx[0].kinds & SEQ_FX_TRAP) != 0 &&
	    (r.fx[0].kinds & SEQ_FX_MACRO) == 0 && macros_counted(&f) == 0 &&
	    core_of(&f, 0).next_address == (SEQ_TRAP_ADDRESS & 0xffffu) +
	    SEQ_TRAP_VECTOR_HOST, "a trapped marked call: kinds 0x%x, next "
	    "0x%x", r.fx[0].kinds, core_of(&f, 0).next_address);

	/* Condition 0 never passes, so CJP continues to the micro-PC. */
	TEST_CHECK(context, RUN_WORD(&f, set_dispatch, NULL, NULL, &r,
	    FIELD(SEQ_I, MICROWORD_SEQ_I_CJP),
	    FIELD(BR_BUS_SRC_SEL, MICROWORD_BR_BUS_SRC_SEL_DISPATCH),
	    FIELD(WCS_SP_4, 1)) && (r.fx[0].kinds & SEQ_FX_MACRO) == 0 &&
	    macros_counted(&f) == 0 &&
	    core_of(&f, 0).next_address == 101,
	    "a marked jump not taken: kinds 0x%x, next 0x%x", r.fx[0].kinds,
	    core_of(&f, 0).next_address);

	(void)RUN_WORD(&f, set_dispatch, NULL, NULL, &r,
	    FIELD(SEQ_I, MICROWORD_SEQ_I_CJS), FIELD(INVT_BR, 1),
	    FIELD(BR_BUS_SRC_SEL, MICROWORD_BR_BUS_SRC_SEL_DISPATCH),
	    FIELD(WCS_SP_4, 1),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_COUNTER),
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_INC_COUNTER));
	TEST_CHECK(context, r.stopped_core == 0 &&
	    r.fx[0].kinds == SEQ_FX_STOP && macros_counted(&f) == 0,
	    "a marked call that stops: kinds 0x%x", r.fx[0].kinds);
	seq_fixture_fini(&f);
}

/* The monitor's count and sticky mode before a word. */
typedef struct pm_state {
	uint64_t	count;
	seq_pm_mode_t	mode;
} pm_state_t;

static void
set_pm(seq_core_t *c, void *arg)
{
	const pm_state_t *state = arg;

	c->pm_count = state->count;
	c->pm_mode = state->mode;
}

/*
 * The performance monitor [rev-4-uwdefs, PERF MON; manual 9.4; reading
 * seq-pm-model]: a sticky mode counts the next slots' events, a
 * one-slot code counts the next slot only, a clear replaces the slot's
 * own count, and the count wraps at 2^40.
 */
static void
test_performance_monitor(test_context_t *context)
{
	seq_fixture_t f;
	seq_fixture_slot_t r;
	pm_state_t pm;

	if (!open_fixture(context, &f, 1))
		return;
	pm = (pm_state_t){ .count = 10, .mode = SEQ_PM_NONE };
	(void)RUN_WORD(&f, set_pm, &pm, NULL, &r, FIELD(PERF_MON,
	    MICROWORD_PERF_MON_STICKY_INCREMENT_COUNTER));
	TEST_CHECK(context, core_of(&f, 0).pm_count == 10 &&
	    core_of(&f, 0).pm_mode == SEQ_PM_CYCLES && marked(&r, 0,
	    CM2_SEQ_MARKS_SEQ_PM_MODEL), "the mode acts from the next slot");
	(void)slot(&f, &r);
	(void)slot(&f, &r);
	TEST_CHECK(context, core_of(&f, 0).pm_count == 12,
	    "cycle mode counts each slot: %llu",
	    (unsigned long long)core_of(&f, 0).pm_count);

	pm = (pm_state_t){ .count = 0, .mode = SEQ_PM_NONE };
	(void)RUN_WORD(&f, set_pm, &pm, NULL, &r, FIELD(PERF_MON,
	    MICROWORD_PERF_MON_INCREMENT_COUNTER));
	(void)slot(&f, &r);
	(void)slot(&f, &r);
	TEST_CHECK(context, core_of(&f, 0).pm_count == 1,
	    "INCREMENT-COUNTER counts the next slot only");

	f.events.ls_edges = 3;
	pm = (pm_state_t){ .count = 0, .mode = SEQ_PM_REAL_TIME };
	(void)RUN_WORD(&f, set_pm, &pm, NULL, &r, FIELD(SEQ_I,
	    MICROWORD_SEQ_I_CONT));
	TEST_CHECK(context, core_of(&f, 0).pm_count == 3,
	    "real-time mode counts LS edges");
	f.events.ls_edges = 0;
	f.events.page_faults[0] = 2;
	pm = (pm_state_t){ .count = 0, .mode = SEQ_PM_PAGE_FAULTS };
	(void)RUN_WORD(&f, set_pm, &pm, NULL, &r, FIELD(SEQ_I,
	    MICROWORD_SEQ_I_CONT));
	TEST_CHECK(context, core_of(&f, 0).pm_count == 2,
	    "page-fault mode counts the section's faults");
	f.events.page_faults[0] = 0;

	pm = (pm_state_t){ .count = 100, .mode = SEQ_PM_CYCLES };
	(void)RUN_WORD(&f, set_pm, &pm, NULL, &r, FIELD(ENC_FLD_A,
	    MICROWORD_ENC_FLD_A_CLEAR_PERFORMANCE_MONITOR));
	TEST_CHECK(context, core_of(&f, 0).pm_count == 0 &&
	    r.delta[0].pm_replaced, "a clear replaces the slot's own count");
	pm = (pm_state_t){ .count = (UINT64_C(1) << 40) - 1, .mode = SEQ_PM_CYCLES };
	(void)RUN_WORD(&f, set_pm, &pm, NULL, &r, FIELD(SEQ_I,
	    MICROWORD_SEQ_I_CONT));
	TEST_CHECK(context, core_of(&f, 0).pm_count == 0,
	    "the count wraps at 2^40");
	pm = (pm_state_t){ .count = 5, .mode = SEQ_PM_CYCLES };
	(void)RUN_WORD(&f, set_pm, &pm, NULL, &r, FIELD(PERF_MON,
	    MICROWORD_PERF_MON_CLEAR_STICKY_MODE));
	(void)slot(&f, &r);
	TEST_CHECK(context, core_of(&f, 0).pm_count == 6 &&
	    core_of(&f, 0).pm_mode == SEQ_PM_NONE,
	    "the clearing word's own slot still counts");
	seq_fixture_fini(&f);
}

/*
 * The pipeline registers: D-bus source 12 reads the
 * previous word's OP and the latched FP static field, across a halt and
 * across a snapshot taken between the two words and restored in a new
 * machine; a reset word returns OP to the reset word's 0 [companion
 * 3.12].
 */
static void
test_pipeline_registers(test_context_t *context)
{
	seq_fixture_t f, g;
	seq_fixture_slot_t r;
	seq_core_t saved;

	if (!open_fixture(context, &f, 1))
		return;
	PUT(&f, 0, 0x600, FIELD(OP, 0x2a),
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_FP_STATIC),
	    FIELD(FP_S_SF, 0x12345));
	PUT(&f, 0, 0x601, FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_OP),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_SR));
	seq_fixture_run_at(&f, 0, 0x600);
	(void)slot(&f, &r);
	saved = core_of(&f, 0);
	TEST_CHECK(context, saved.pipe_op == 0x2a && saved.static_fp ==
	    0x12345, "OP and the static field latched");

	(void)edit_core(&f, 0, clear_run, NULL);
	(void)edit_core(&f, 0, set_run, NULL);
	(void)slot(&f, &r);
	TEST_CHECK(context, core_of(&f, 0).sr == ((0x12345u << 6) | 0x2a),
	    "read after a halt: 0x%08x", core_of(&f, 0).sr);

	if (!open_fixture(context, &g, 1)) {
		seq_fixture_fini(&f);
		return;
	}
	seq_fixture_put_raw(&g, 0, 0x601,
	    &seq_fixture_memories(&f, 0).raw[0x601]);
	(void)seq_fixture_set_core(&g, 0, &saved);
	(void)slot(&g, &r);
	TEST_CHECK(context, core_of(&g, 0).sr == ((0x12345u << 6) | 0x2a),
	    "read after a restore: 0x%08x", core_of(&g, 0).sr);
	seq_fixture_fini(&g);

	saved = core_of(&f, 0);
	saved.reset_word_next = true;
	saved.trap_enable = false;
	(void)seq_fixture_set_core(&f, 0, &saved);
	(void)slot(&f, &r);
	TEST_CHECK(context, core_of(&f, 0).pipe_op == 0,
	    "the reset word's OP is 0");
	seq_fixture_fini(&f);
}

/*
 * The returned global in a gang: a member whose source latch selects the
 * shift register sends SR bit 0 and needs no sample; a member that does
 * not run still sends its output, and a global that only such members set
 * marks halted-section-unclocked. So does a sample of a member's section
 * in that member's first slots after a gap, whichever member reads it.
 */
static void
test_global_in_gang(test_context_t *context)
{
	seq_fixture_t f;
	seq_fixture_slot_t r;
	seq_samples_t samples[CM2_ARRAY_MAX_SECTIONS];
	seq_core_t c;
	uint8_t count = 3;

	if (!open_fixture(context, &f, 2))
		return;
	gang_of_two(&f);
	c = core_of(&f, 1);
	c.global_from_sr = true;
	c.sr = 1;
	c.ucsr0_written = 0;
	(void)seq_fixture_set_core(&f, 1, &c);
	TEST_CHECK(context, seq_global_sample_cores(&f.env, 0) == 0x1,
	    "only member 0's section is sampled for the global");

	PUT(&f, 0, 100, FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_SAVE_GLOBAL));
	(void)restore_core_edit(&f, 0, set_slots_running, &count);
	seq_fixture_run_at(&f, 0, 100);
	bzero(samples, sizeof(samples));
	samples[0].taken = SEQ_SAMPLE_GLOBAL;
	TEST_REQUIRE(context, seq_fixture_slot(&f, samples, &r),
	    "member 0 runs");
	TEST_CHECK(context, core_of(&f, 0).saved_global && marked(&r, 0,
	    CM2_SEQ_MARKS_HALTED_SECTION_UNCLOCKED),
	    "the halted member's SR bit sets the global, marked");
	seq_fixture_fini(&f);

	/* Member 1 in its first slot, member 0 in its fourth. */
	if (!open_fixture(context, &f, 2))
		return;
	gang_of_two(&f);
	for (uint32_t x = 0; x < 2; x++) {
		PUT(&f, x, 100, FIELD(ENC_FLD_A,
		    MICROWORD_ENC_FLD_A_SAVE_GLOBAL), JUMP(100));
		seq_fixture_run_at(&f, x, 100);
	}
	count = 3;
	(void)restore_core_edit(&f, 0, set_slots_running, &count);
	bzero(samples, sizeof(samples));
	for (uint32_t x = 0; x < 2; x++) {
		samples[x].taken = SEQ_SAMPLE_GLOBAL;
		samples[x].global_lines[1] = 1;
	}
	TEST_REQUIRE(context, seq_fixture_slot(&f, samples, &r) &&
	    r.executed == 0x3, "both members run");
	TEST_CHECK(context, core_of(&f, 0).saved_global && marked(&r, 0,
	    CM2_SEQ_MARKS_HALTED_SECTION_UNCLOCKED),
	    "member 0 reads member 1's section in member 1's first slot, "
	    "marked");
	for (int s = 0; s < 2; s++)
		TEST_REQUIRE(context, seq_fixture_slot(&f, samples, &r),
		    "slot %d commits", s + 2);
	TEST_REQUIRE(context, core_of(&f, 1).slots_running == 3,
	    "member 1 has run three slots");
	TEST_REQUIRE(context, seq_fixture_slot(&f, samples, &r),
	    "the fourth slot commits");
	TEST_CHECK(context, !marked(&r, 0,
	    CM2_SEQ_MARKS_HALTED_SECTION_UNCLOCKED),
	    "once both have run three slots, the reading is not marked");
	seq_fixture_fini(&f);
}

/* Random fixture shapes for the property tests. */
static uint32_t
random_cores(uint64_t *rng)
{
	static const uint32_t counts[] = { 1, 2, 4 };

	return (counts[seq_fixture_random(rng) % CM2_NITEMS(counts)]);
}

static void
random_route(seq_fixture_t *f, uint64_t *rng)
{
	uint32_t shape = (uint32_t)(seq_fixture_random(rng) % 3);

	for (uint32_t x = 0; x < f->cores; x++) {
		if (shape == 0 || f->cores == 1)
			f->route.group[x] = (uint8_t)(1u << x);
		else if (shape == 1)
			f->route.group[x] = (uint8_t)(3u << (x & ~1u));
		else
			f->route.group[x] = (uint8_t)((1u << f->cores) - 1);
	}
}

static void
random_samples(uint64_t *rng, seq_samples_t *samples)
{
	bzero(samples, sizeof(*samples));
	samples->taken = (uint32_t)(seq_fixture_random(rng) & 7);
	samples->read_data = (uint16_t)seq_fixture_random(rng);
	samples->cm_errors = (uint8_t)(seq_fixture_random(rng) & 3);
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++)
		samples->global_lines[x] =
		    (uint8_t)(seq_fixture_random(rng) & 3);
}

/* Compute core x's slot as the fixture would, with samples. */
static void
compute_core(seq_fixture_t *f, uint32_t x, const seq_samples_t *samples,
    seq_delta_t *delta, seq_effects_t *fx)
{
	const seq_core_t *core = seq_core(f->seq, x);
	seq_memories_view_t mem = seq_fixture_memories(f, x);
	microword_t scratch;
	const microword_t *w;

	w = seq_fetch(&mem, core->next_address, f->fastpaths, &scratch);
	seq_compute(&f->env, x, &mem, w, seq_own_idle(f->array, core, w),
	    samples, delta, fx);
}

/*
 * A copy of what a slot's computation could reach in one core's
 * memories: both FIFO rings, the scratch RAM and the control store, raw
 * and decoded. Copied byte for byte, so a comparison sees any change.
 */
typedef struct memories_copy {
	seq_fifo_copy_t		ififo;
	seq_ofifo_copy_t	ofifo;
	seq_scratch_word_t	*scratch;
	cm2_microword_t		*raw;
	microword_t		*decoded;
} memories_copy_t;

static bool
copy_memories(const seq_memories_view_t *mem, memories_copy_t *copy)
{
	size_t scratch_bytes = mem->scratch_words * sizeof(*mem->scratch);
	size_t raw_bytes = CM2_CONTROL_STORE_WORDS * sizeof(*mem->raw);
	size_t decoded_bytes = CM2_CONTROL_STORE_WORDS * sizeof(*mem->decoded);

	seq_fixture_fifo_copy(mem->ififo, &copy->ififo);
	seq_fixture_ofifo_copy(mem->ofifo, &copy->ofifo);
	copy->scratch = malloc(scratch_bytes);
	copy->raw = malloc(raw_bytes);
	copy->decoded = malloc(decoded_bytes);
	if (copy->scratch == NULL || copy->raw == NULL ||
	    copy->decoded == NULL)
		return (false);
	memcpy(copy->scratch, mem->scratch, scratch_bytes);
	memcpy(copy->raw, mem->raw, raw_bytes);
	memcpy(copy->decoded, mem->decoded, decoded_bytes);
	return (true);
}

static bool
memories_unchanged(const seq_memories_view_t *mem,
    const memories_copy_t *copy)
{
	return (seq_fixture_fifo_same(mem->ififo, &copy->ififo) &&
	    seq_fixture_ofifo_same(mem->ofifo, &copy->ofifo) &&
	    memcmp(copy->scratch, mem->scratch,
	    mem->scratch_words * sizeof(*mem->scratch)) == 0 &&
	    memcmp(copy->raw, mem->raw,
	    CM2_CONTROL_STORE_WORDS * sizeof(*mem->raw)) == 0 &&
	    memcmp(copy->decoded, mem->decoded,
	    CM2_CONTROL_STORE_WORDS * sizeof(*mem->decoded)) == 0);
}

static void
free_memories_copy(memories_copy_t *copy)
{
	free(copy->scratch);
	free(copy->raw);
	free(copy->decoded);
}

/*
 * What a slot's computation reads through the environment view beside
 * the cores, which test_purity compares itself, and its samples: the
 * pending timing records, the route and the host generation, copied
 * from where the view points.
 */
typedef struct inputs_copy {
	seq_samples_t		samples;
	cm2_timing_record_t	pending[CM2_ARRAY_MAX_SECTIONS];
	cm2_nexus_route_t	route;
	uint64_t		host_generation;
} inputs_copy_t;

static void
copy_inputs(const seq_fixture_t *f, const seq_samples_t *samples,
    inputs_copy_t *copy)
{
	memcpy(&copy->samples, samples, sizeof(copy->samples));
	memcpy(copy->pending, f->env.pending, sizeof(copy->pending));
	memcpy(&copy->route, f->env.route, sizeof(copy->route));
	copy->host_generation = *f->env.host_generation;
}

static bool
inputs_unchanged(const seq_fixture_t *f, const seq_samples_t *samples,
    const inputs_copy_t *copy)
{
	return (memcmp(&copy->samples, samples, sizeof(copy->samples)) == 0 &&
	    memcmp(copy->pending, f->env.pending, sizeof(copy->pending)) == 0 &&
	    memcmp(&copy->route, f->env.route, sizeof(copy->route)) == 0 &&
	    copy->host_generation == *f->env.host_generation);
}

/*
 * Purity: equal inputs give byte-identical deltas and effects records,
 * and the computation changes none of its inputs: the cores, the FIFO
 * rings, the scratch RAM, the control store, the samples, and the
 * pending timing records, route and host generation the environment
 * view points to.
 */
static void
test_purity(test_context_t *context)
{
	uint64_t rng = 0x243f6a8885a308d3;

	for (int trial = 0; trial < 60; trial++) {
		seq_core_t cores_before[CM2_ARRAY_MAX_SECTIONS];
		seq_fixture_t f;

		if (!open_fixture(context, &f, random_cores(&rng)))
			return;
		random_route(&f, &rng);
		seq_fixture_randomize(&f, &rng);
		for (uint32_t x = 0; x < f.cores; x++)
			cores_before[x] = core_of(&f, x);

		for (uint32_t x = 0; x < f.cores; x++) {
			const seq_memories_view_t mem_view =
			    seq_fixture_memories(&f, x);
			const seq_memories_view_t *mem = &mem_view;
			memories_copy_t before;
			inputs_copy_t inputs_before;
			seq_delta_t d1, d2;
			seq_effects_t fx1, fx2;
			seq_samples_t samples;

			if (!seq_core_running(seq_core(f.seq, x)))
				continue;
			random_samples(&rng, &samples);
			if (!TEST_REQUIRE(context, copy_memories(mem, &before),
			    "trial %d: copy the memories", trial)) {
				free_memories_copy(&before);
				break;
			}
			copy_inputs(&f, &samples, &inputs_before);
			memset(&d2, 0xa5, sizeof(d2));
			memset(&fx2, 0x5a, sizeof(fx2));
			compute_core(&f, x, &samples, &d1, &fx1);
			compute_core(&f, x, &samples, &d2, &fx2);
			TEST_CHECK(context, memcmp(&d1, &d2, sizeof(d1)) == 0 &&
			    memcmp(&fx1, &fx2, sizeof(fx1)) == 0,
			    "trial %d core %u: two computations differ",
			    trial, x);
			TEST_CHECK(context, memories_unchanged(mem, &before),
			    "trial %d core %u: the computation changed its "
			    "memories", trial, x);
			TEST_CHECK(context, inputs_unchanged(&f, &samples,
			    &inputs_before), "trial %d core %u: the "
			    "computation changed its samples, timing records, "
			    "route or host generation", trial, x);
			free_memories_copy(&before);
		}
		for (uint32_t x = 0; x < f.cores; x++)
			TEST_CHECK(context, !seq_core_differs(&cores_before[x],
			    seq_core(f.seq, x), NULL, CM2_SCHEMA_COMPARED,
			    NULL), "trial %d: the computation changed core %u",
			    trial, x);
		seq_fixture_fini(&f);
	}
}

/*
 * Read sets: a word's result does not change
 * when a register its read set does not name changes, nor the status
 * when it reads none, nor the monitor's count when it does not use it;
 * the delta differs only in the changed value itself.
 */
static void
test_read_sets(test_context_t *context)
{
	uint64_t rng = 0x13198a2e03707344;

	for (int trial = 0; trial < 400; trial++) {
		seq_fixture_t f;
		seq_delta_t d1, d2;
		seq_effects_t fx1, fx2;
		seq_samples_t samples;
		microword_reads_t reads;
		microword_t scratch;
		seq_memories_view_t mem;
		seq_core_t c, changed;
		uint32_t x;

		if (!open_fixture(context, &f, 1))
			return;
		seq_fixture_randomize(&f, &rng);
		c = core_of(&f, 0);
		if (!seq_core_running(&c) || c.reset_word_next) {
			seq_fixture_fini(&f);
			continue;
		}
		mem = seq_fixture_memories(&f, 0);
		microword_reads(seq_fetch(&mem, c.next_address, f.fastpaths,
		    &scratch), &reads);
		random_samples(&rng, &samples);
		compute_core(&f, 0, &samples, &d1, &fx1);

		changed = c;
		do {
			x = (uint32_t)(seq_fixture_random(&rng) %
			    SEQ_REGISTERS);
		} while ((reads.registers & (UINT64_C(1) << x)) != 0);
		changed.reg[x] = ~c.reg[x];
		if (!reads.status) {
			/*
			 * The status changed as far as an ALU's can be: the
			 * result's sign moves on from zero to negative to
			 * positive, so zero or negative changes, every other
			 * flag flips, and the shift ends stay canonical.
			 */
			for (uint32_t k = 0; k < SEQ_ALU_STATUS_FIELD_COUNT;
			    k++) {
				const cm2_schema_field_t *flag =
				    &seq_alu_status_fields[k];

				schema_set_integer(flag, &changed.status, 0,
				    schema_get_integer(flag, &c.status, 0) ^ 1);
			}
			changed.status.zero = !c.status.zero &&
			    !c.status.negative;
			changed.status.negative = c.status.zero;
			if (!changed.status.ram_ends_valid) {
				changed.status.ram0 = false;
				changed.status.ram31 = false;
			}
		}
		if (!reads.perf_monitor)
			changed.pm_count = (c.pm_count + 12345) &
			    ((UINT64_C(1) << 40) - 1);
		(void)seq_fixture_set_core(&f, 0, &changed);
		compute_core(&f, 0, &samples, &d2, &fx2);

		/*
		 * The changed values pass through the delta unchanged; a
		 * stop's delta is the committed core, status included.
		 */
		if ((fx1.kinds & SEQ_FX_STOP) != 0)
			d2.next.status = d1.next.status;
		if (d2.next.reg[x] == changed.reg[x])
			d2.next.reg[x] = d1.next.reg[x];
		if (!reads.perf_monitor && d2.next.pm_count == changed.pm_count)
			d2.next.pm_count = d1.next.pm_count;
		TEST_CHECK(context, memcmp(&d1, &d2, sizeof(d1)) == 0 &&
		    memcmp(&fx1, &fx2, sizeof(fx1)) == 0,
		    "trial %d: register %u, status or the count outside the "
		    "read set changed the result", trial, x);
		seq_fixture_fini(&f);
	}
}

/*
 * Canonicality: random words on random canonical states
 * leave every core canonical after each commit and stop transition; the
 * record's lines equal the committed lines, and SEQ_FX_LINES is set
 * exactly when they differ from the lines before the slot (S3).
 */
static void
test_canonicality(test_context_t *context)
{
	uint64_t rng = 0xa4093822299f31d0;

	for (int trial = 0; trial < 60; trial++) {
		seq_fixture_t f;
		seq_fixture_slot_t r;
		seq_samples_t samples[CM2_ARRAY_MAX_SECTIONS];

		if (!open_fixture(context, &f, random_cores(&rng)))
			return;
		random_route(&f, &rng);
		seq_fixture_randomize(&f, &rng);
		for (int s = 0; s < 16; s++) {
			cm2_seq_lines_t before[CM2_ARRAY_MAX_SECTIONS];

			for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++)
				random_samples(&rng, &samples[x]);
			for (uint32_t x = 0; x < f.cores; x++)
				cm2_seq_lines(f.seq, x, &before[x]);
			if (!seq_fixture_slot(&f, samples, &r))
				break;
			for (uint32_t x = 0; x < f.cores; x++) {
				cm2_error_t bad = { 0 };
				cm2_seq_lines_t lines;

				TEST_CHECK(context, seq_core_check(seq_core(
				    f.seq, x), seq_params_of(f.seq), &bad) ==
				    CM2_OK, "trial %d slot %d core %u not "
				    "canonical: %s", trial, s, x, bad.message);
				if ((r.executed & (1u << x)) == 0)
					continue;
				cm2_seq_lines(f.seq, x, &lines);
				TEST_CHECK(context, seq_lines_equal(&lines,
				    &r.fx[x].lines), "trial %d slot %d: the "
				    "record's lines differ", trial, s);
				TEST_CHECK(context, ((r.fx[x].kinds &
				    SEQ_FX_LINES) != 0) ==
				    !seq_lines_equal(&before[x], &lines),
				    "trial %d slot %d: SEQ_FX_LINES 0x%x "
				    "against the lines", trial, s,
				    r.fx[x].kinds);
			}
		}
		seq_fixture_fini(&f);
	}
}

static const test_case_t cases[] = {
	TEST_CASE(test_reset_word_start),
	TEST_CASE(test_reset_word_steps),
	TEST_CASE(test_halt_resume),
	TEST_CASE(test_dbus_sources),
	TEST_CASE(test_scratch_parity),
	TEST_CASE(test_ybus_destinations),
	TEST_CASE(test_enc_fld_a),
	TEST_CASE(test_enc_fld_b),
	TEST_CASE(test_stops),
	TEST_CASE(test_diagnostic_mode),
	TEST_CASE(test_untested_conditions),
	TEST_CASE(test_logic_carry_mark),
	TEST_CASE(test_bank_bits),
	TEST_CASE(test_maddr_slot),
	TEST_CASE(test_forced_trap_example),
	TEST_CASE(test_trap_priority),
	TEST_CASE(test_trap_image_at_taking),
	TEST_CASE(test_breakpoint_on_vector),
	TEST_CASE(test_same_word_order),
	TEST_CASE(test_gang_errors),
	TEST_CASE(test_breakpoint),
	TEST_CASE(test_input_fifo),
	TEST_CASE(test_output_fifo),
	TEST_CASE(test_output_quarter_tags),
	TEST_CASE(test_ofifo_overrun),
	TEST_CASE(test_fifo_delivery),
	TEST_CASE(test_if_to_of_forever),
	TEST_CASE(test_effects),
	TEST_CASE(test_macroinstruction_start),
	TEST_CASE(test_performance_monitor),
	TEST_CASE(test_pipeline_registers),
	TEST_CASE(test_global_in_gang),
	TEST_CASE(test_purity),
	TEST_CASE(test_read_sets),
	TEST_CASE(test_canonicality),
};

int
main(void)
{
	return (test_main("seq_slot", cases, CM2_NITEMS(cases)));
}

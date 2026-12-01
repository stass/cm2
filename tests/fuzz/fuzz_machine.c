/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Fuzz target for the machine: a machine of one, two or four sequencers,
 * a program brought up through FEBI unit 0's registers and a script of
 * host operations, R0 writes that regroup the sequencers among them, run
 * by the engine pairs of tests/support/machine_pairs.h.
 *
 * Input layout (missing bytes are zero):
 *	byte 0		bits 1:0 the program: 0 the copy loop, 1 a core that
 *			jumps to itself, 2 a random loop program drawn from
 *			the seed, 3 raw words from the input; bit 2 also runs
 *			the posted-and-synchronous pair; bits 5:3 the
 *			machine, an index into cm2_partitions[]
 *			(machine_sizes.h) modulo its length; bits 7:6 the
 *			bring-up, modulo 3: 0 every core core 0's words,
 *			started together; 1 each core its own words, started
 *			together; 2 each core its own words, each started
 *			alone (machine_pairs.h)
 *	bytes 1-8	the seed, little-endian
 *	byte 9		options: bit 0 quiet loops, which replace the
 *			program of bits 1:0: a loop of
 *			seq_loops_quiet_program() for every core drawn from
 *			the seed, bit 1 with the same loop in every core;
 *			bit 7 a seed whose skipping runs must apply an
 *			active period
 *	then, for raw words only, a count byte (at most RAW_WORDS_MAX are
 *			kept) and that many records of 19 bytes: the core,
 *			modulo the machine's sequencers, a 16-bit
 *			control-store address and the word's four 32-bit
 *			parts, little-endian
 *	then		steps of 8 bytes, at most STEPS_MAX:
 *			byte 0 the kind, modulo 9: 0 an input-FIFO write of
 *			  the value, 1 an output-FIFO read, 2 an HSTAT read,
 *			  3 a CSR read, 4 a write of the value to the
 *			  register byte 1 picks, R0 among them, 5 a run, 6 a
 *			  slot step, 7 a register read of the register byte
 *			  1 picks, 8 an R0 write that parks the sequencers
 *			  of the value's bits 3:0 and routes the others to
 *			  host 0 (machine_drive_r0_parked());
 *			bytes 1-3 the amount, little-endian: ns for a run,
 *			  slots (modulo 256) for a step, and for an input-FIFO
 *			  write, an output-FIFO, HSTAT or CSR read and a
 *			  regrouping the ns after the last completion its
 *			  stamp lies in the posting pair;
 *			bytes 4-7 the value, little-endian
 *
 * The copy loop and the self-loop are written into every core's store,
 * and a random loop program or quiet loop is drawn for each core, so
 * that every bring-up finds words for every core. A quiet loop runs over
 * memory that holds zero, so that the array's audit, the evaluation and
 * the row match meet its passes, and the input's raw words cannot reach
 * it; the steps' register writes can.
 *
 * The properties:
 * - no host crash and no sanitizer report, whatever the words, the
 *   register writes and the routes: a guest's misbehavior becomes a
 *   modeled stop, gang-skew among them, a bus error or a timeout;
 * - the machine with every fast path and the machine without
 *   seq-run-ahead, seq-idle-skip and seq-active-skip, which steps every
 *   slot, agree at every step: every reply, the time, the stop record,
 *   the inference record, the warning count and the state digest,
 *   memory included at the end on machines of up to
 *   MEMORY_PROCESSORS_MAX processors;
 * - where the machine with every fast path applied an active period,
 *   the machine without array-quiet-repeat, which issues every copy of a
 *   skipped window under an audit, and the machine without
 *   seq-active-skip agree as those two do;
 * - in the replay of the corpus, a seed with bit 7 of byte 9 applies an
 *   active period in both machines that skip actively. Under libFuzzer,
 *   which calls LLVMFuzzerInitialize() and keeps the bit in the inputs
 *   it mutates, the bit is ignored;
 * - with bit 2, the posted and the synchronous run agree at every
 *   access, and run A's recording replays synchronously without a
 *   divergence unless it ended in the posting stop, and alike under
 *   the panel's observer, leaving the same machine, memory compared
 *   as above.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#include <cm2/cdefs.h>
#include <cm2/fastpath.h>
#include <cm2/microcode.h>

#include "core/machine_sizes.h"
#include "fuzz.h"
#include "support/machine_drive.h"
#include "support/machine_pairs.h"
#include "support/seq_loops.h"

#define HEADER_BYTES	10
#define RAW_RECORD_BYTES 19
#define RAW_WORDS_MAX	32
#define STEP_BYTES	8
#define STEPS_MAX	64
#define STEP_KINDS	9

/* A budget that bounds every input's slots. */
#define MICROCYCLES	UINT64_C(300000)

/*
 * The largest machine whose memory the pairs compare at the end. Larger
 * memories take seconds to compare, which every build's replay of the
 * corpus would pay: gang4-skew.bin, on 32,768 processors, replays in
 * 9.4 s with the comparison and 0.4 s without, gang64-loops-apart.bin,
 * on 65,536, in 8 s and 0.3 s (default build, the primary host at
 * one-minute load averages of 20 to 170).
 */
#define MEMORY_PROCESSORS_MAX	16384u

/* Header bits. */
#define PROGRAM_MASK	0x03u
#define POSTING_PAIR	0x04u
#define MACHINE_SHIFT	3
#define MACHINE_MASK	0x07u
#define BRING_UP_SHIFT	6

/* Option bits of byte 9. */
#define QUIET_LOOPS	0x01u	/* quiet loops replace the program */
#define SAME_LOOPS	0x02u	/* every core core 0's quiet loop */
#define MUST_SKIP	0x80u	/* the replay requires an active period */

enum { PROGRAM_COPY, PROGRAM_SELF_LOOP, PROGRAM_LOOPS, PROGRAM_RAW };

/* libFuzzer calls LLVMFuzzerInitialize(); the corpus replay never does. */
static bool	under_libfuzzer;

/* The bring-ups header bits 7:6 choose, in their order. */
static const machine_pair_bring_up_t bring_ups[] = {
	MACHINE_PAIR_SHARED, MACHINE_PAIR_EACH, MACHINE_PAIR_APART
};

/* The registers a register step picks from (manual 10.2). */
static const uint32_t registers[] = {
	MACHINE_DRIVE_CSR, MACHINE_DRIVE_HSTAT, MACHINE_DRIVE_R0,
	MACHINE_DRIVE_UCSR0, MACHINE_DRIVE_UCSR1, MACHINE_DRIVE_UCCSA,
	MACHINE_DRIVE_UCCSD, MACHINE_DRIVE_FIFO,
};

/* The input, parsed. */
typedef struct input {
	seq_loops_program_t	program;
	machine_pair_step_t	steps[STEPS_MAX];
	machine_pair_script_t	script;
	bool			posting_pair;
	bool			must_skip;
} input_t;

static uint32_t
read_le(const uint8_t *bytes, size_t count)
{
	uint32_t value = 0;

	for (size_t i = 0; i < count; i++)
		value |= (uint32_t)bytes[i] << (8 * i);
	return (value);
}

/* The bytes at offset, zero past the input's end. */
static void
take(const uint8_t *data, size_t size, size_t offset, uint8_t *out,
    size_t count)
{
	for (size_t i = 0; i < count; i++)
		out[i] = offset + i < size ? data[offset + i] : 0;
}

static void
copy_loop(seq_loops_program_t *program, uint32_t core)
{
	SEQ_LOOPS_PUT(program, core, 0, SEQ_LOOPS_FIELD(SEQ_I,
	    MICROWORD_SEQ_I_CJP), SEQ_LOOPS_FIELD(INVT_BR, 1),
	    SEQ_LOOPS_FIELD(BR_CNTL, MICROWORD_BR_CNTL_IFOR),
	    SEQ_LOOPS_FIELD(NA_SF, 0));
	SEQ_LOOPS_PUT(program, core, 1,
	    SEQ_LOOPS_FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_IFIFO),
	    SEQ_LOOPS_FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    SEQ_LOOPS_FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_OFIFO),
	    SEQ_LOOPS_FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_POP_IFIFO),
	    SEQ_LOOPS_JUMP(0));
}

/*
 * The raw words at *offset, which advances past them, each for the core
 * its record names among the machine's sequencers.
 */
static void
raw_words(const uint8_t *data, size_t size, size_t *offset,
    uint32_t sequencers, seq_loops_program_t *program)
{
	uint8_t count, record[RAW_RECORD_BYTES];
	seq_loops_word_t *word;

	take(data, size, *offset, &count, 1);
	(*offset)++;
	for (unsigned int i = 0; i < count && *offset < size; i++) {
		take(data, size, *offset, record, sizeof(record));
		*offset += sizeof(record);
		if (i >= RAW_WORDS_MAX)
			continue;
		word = &program->words[program->count++];
		word->core = (uint8_t)(record[0] % sequencers);
		word->address = (uint16_t)read_le(record + 1, 2);
		for (int k = 0; k < 4; k++)
			word->raw.word[k] = read_le(record + 3 + 4 * k, 4);
	}
}

/*
 * A quiet loop for every core, drawn from seed, each core's own or, with
 * same, core 0's; each core's word at 0 jumps to its loop. The cores
 * start with every register zero.
 */
static void
quiet_loops(uint64_t seed, bool same, uint32_t sequencers,
    seq_loops_program_t *program)
{
	/* The generator's xorshift state must not be 0. */
	uint64_t rng = seed != 0 ? seed : 1, again;

	for (uint32_t core = 0; core < sequencers; core++) {
		if (same) {
			again = seed != 0 ? seed : 1;
			(void)seq_loops_quiet_program(&again, core, program);
		} else {
			(void)seq_loops_quiet_program(&rng, core, program);
		}
		SEQ_LOOPS_PUT(program, core, 0, SEQ_LOOPS_JUMP(
		    program->registers[core].next_address));
	}
}

/*
 * The program header bits 1:0 choose, or the quiet loops option bit 0
 * chooses instead, for every core of the machine.
 */
static void
parse_program(const uint8_t *data, size_t size, size_t *offset,
    uint8_t choice, uint8_t options, uint64_t seed, uint32_t sequencers,
    seq_loops_program_t *program)
{
	if ((options & QUIET_LOOPS) != 0) {
		quiet_loops(seed, (options & SAME_LOOPS) != 0, sequencers,
		    program);
		return;
	}
	switch (choice) {
	case PROGRAM_COPY:
		for (uint32_t core = 0; core < sequencers; core++)
			copy_loop(program, core);
		break;
	case PROGRAM_SELF_LOOP:
		for (uint32_t core = 0; core < sequencers; core++)
			SEQ_LOOPS_PUT(program, core, 0, SEQ_LOOPS_JUMP(0));
		break;
	case PROGRAM_LOOPS:
		/* The generator's xorshift state must not be 0. */
		seed = seed != 0 ? seed : 1;
		for (uint32_t core = 0; core < sequencers; core++) {
			seq_loops_random_program(&seed, core, program);
			SEQ_LOOPS_PUT(program, core, 0, SEQ_LOOPS_JUMP(
			    program->registers[core].next_address));
		}
		break;
	default:
		raw_words(data, size, offset, sequencers, program);
		break;
	}
}

/* The step of 8 bytes at step_bytes. */
static void
parse_step(const uint8_t step_bytes[STEP_BYTES], machine_pair_step_t *s)
{
	uint32_t amount = read_le(step_bytes + 1, 3);

	s->value = read_le(step_bytes + 4, 4);
	s->amount = amount;
	switch (step_bytes[0] % STEP_KINDS) {
	case 0:
		s->kind = MACHINE_PAIR_PUSH;
		break;
	case 1:
		s->kind = MACHINE_PAIR_READ;
		s->offset = MACHINE_DRIVE_FIFO;
		break;
	case 2:
		s->kind = MACHINE_PAIR_READ;
		s->offset = MACHINE_DRIVE_HSTAT;
		break;
	case 3:
		s->kind = MACHINE_PAIR_READ;
		s->offset = MACHINE_DRIVE_CSR;
		break;
	case 4:
		s->kind = MACHINE_PAIR_WRITE;
		s->offset = registers[step_bytes[1] % CM2_NITEMS(registers)];
		s->amount = 0;
		break;
	case 5:
		s->kind = MACHINE_PAIR_RUN;
		break;
	case 6:
		s->kind = MACHINE_PAIR_STEP;
		s->amount = amount % 256;
		break;
	case 7:
		s->kind = MACHINE_PAIR_READ;
		s->offset = registers[step_bytes[1] % CM2_NITEMS(registers)];
		s->amount = 0;
		break;
	case 8:
		s->kind = MACHINE_PAIR_WRITE;
		s->offset = MACHINE_DRIVE_R0;
		s->value = machine_drive_r0_parked(s->value &
		    MACHINE_DRIVE_EVERY_SEQUENCER);
		break;
	}
}

static void
parse(const uint8_t *data, size_t size, input_t *input)
{
	uint8_t header[HEADER_BYTES], step[STEP_BYTES];
	const cm2_partition_t *partition;
	size_t offset = HEADER_BYTES;
	uint64_t seed;

	bzero(input, sizeof(*input));
	take(data, size, 0, header, sizeof(header));
	seed = (uint64_t)read_le(header + 1, 4) |
	    (uint64_t)read_le(header + 5, 4) << 32;
	partition = &cm2_partitions[((header[0] >> MACHINE_SHIFT) &
	    MACHINE_MASK) % CM2_NITEMS(cm2_partitions)];
	input->posting_pair = (header[0] & POSTING_PAIR) != 0;
	input->must_skip = (header[9] & MUST_SKIP) != 0;
	parse_program(data, size, &offset, header[0] & PROGRAM_MASK, header[9],
	    seed, partition->sequencers, &input->program);

	for (; offset < size && input->script.count < STEPS_MAX;
	    offset += STEP_BYTES) {
		take(data, size, offset, step, sizeof(step));
		parse_step(step, &input->steps[input->script.count++]);
	}
	input->script.program = &input->program;
	input->script.steps = input->steps;
	input->script.microcycles = MICROCYCLES;
	input->script.partition = partition;
	input->script.bring_up = bring_ups[(header[0] >> BRING_UP_SHIFT) %
	    CM2_NITEMS(bring_ups)];
	input->script.memory_at_end = partition->processors <=
	    MEMORY_PROCESSORS_MAX;
}

int
LLVMFuzzerInitialize(int *argc CM2_UNUSED, char ***argv CM2_UNUSED)
{
	under_libfuzzer = true;
	return (0);
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	cm2_fastpath_set_t all = cm2_fastpath_set_default(), plain;
	cm2_fastpath_set_t copies, no_active;
	machine_pair_tally_t tally;
	uint64_t active_all, active_copies = 0;
	const char *difference;
	char why[512];
	input_t *input;

	input = malloc(sizeof(*input));
	if (input == NULL)
		return (0);
	parse(data, size, input);

	plain = cm2_fastpath_set_without(cm2_fastpath_set_without(
	    cm2_fastpath_set_without(all, CM2_FASTPATH_SEQ_RUN_AHEAD),
	    CM2_FASTPATH_SEQ_IDLE_SKIP), CM2_FASTPATH_SEQ_ACTIVE_SKIP);
	copies = cm2_fastpath_set_without(all,
	    CM2_FASTPATH_ARRAY_QUIET_REPEAT);
	no_active = cm2_fastpath_set_without(all,
	    CM2_FASTPATH_SEQ_ACTIVE_SKIP);
	difference = machine_pair_run(&input->script, all, plain, &tally,
	    why, sizeof(why));
	active_all = tally.active_skipped;
	/*
	 * A machine that applied no active period would issue no copy
	 * under an audit either, so only one that did runs the second pair.
	 */
	if (difference == NULL && active_all > 0) {
		difference = machine_pair_run(&input->script, copies,
		    no_active, &tally, why, sizeof(why));
		active_copies = tally.active_skipped;
	}
	if (difference == NULL && input->posting_pair)
		difference = machine_posting_pair_run(&input->script, all,
		    &tally, why, sizeof(why));
	if (difference == NULL && input->must_skip && !under_libfuzzer &&
	    (active_all == 0 || active_copies == 0)) {
		(void)snprintf(why, sizeof(why), "a seed that must skip "
		    "applied %llu and %llu active periods",
		    (unsigned long long)active_all,
		    (unsigned long long)active_copies);
		difference = why;
	}
	free(input);
	if (difference != NULL) {
		(void)fprintf(stderr, "fuzz_machine: %s\n", difference);
		abort();
	}
	return (0);
}

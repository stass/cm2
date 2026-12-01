/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Fuzz target for the sequencer's slot and its skipping: seq_compute()
 * and the commit, driven by the slot driver of
 * tests/support/seq_fixture.c, which calls the slot's batch directly; and
 * the same cores on the rig of tests/support/seq_rig.c, driven through
 * the advance loop of tests/support/seq_loops.c, whose slots pass the
 * loop watcher and whose advance calls seq_skip_apply(), as the
 * machine's advance does.
 *
 * Input layout (missing bytes are zero):
 *	byte 0		bits 1:0 the number of cores (1, 2, 4, 4), bits 3:2
 *			the groups (each core alone, pairs, all one gang),
 *			bit 4 quiet loops on the rig, bit 5 the same loop
 *			in every core, bit 6 a seed whose skipping rigs
 *			must refuse a period and apply no active one, bit
 *			7 a seed whose skipping rigs must apply an active
 *			period
 *	byte 1		the slot limit, 1 to 64; the rig's limit is
 *			RIG_TICKS ticks for each slot of it
 *	bytes 2-9	the seed of the random machine, little-endian
 *	then		records of 18 bytes: a 16-bit offset, little-endian,
 *			and a raw word (words 0 to 3, little-endian), written
 *			into every core at its next address plus the offset
 *
 * The seed draws every core's registers (canonical, most cores running),
 * its FIFOs, scratch RAM and the words at its next sixteen addresses, and
 * each slot's samples. The machine then runs slot after slot until a
 * stop, until no core runs or until the limit.
 *
 * The rig takes the same random cores or, with bit 4, a loop of
 * seq_loops_quiet_program() for each core drawn from the seed, over the
 * rig's memory, which holds zero; with bit 5 every core runs core 0's
 * loop, its address register starting at core 0's first value plus the
 * core's number, as a gang's members scan rows apart. Either way the
 * records are then written at each core's start address plus their
 * offsets, so that random words land in the loops. It advances to its
 * limit in RIG_ADVANCES advances, with a host push drawn from the seed
 * between them, four times: with every fast path; with seq-active-skip
 * off; with array-quiet-repeat off; and stepping every slot, with
 * seq-run-ahead, seq-idle-skip and seq-active-skip off, the reference.
 * The properties:
 * - no host crash and no sanitizer report: a word, however undefined,
 *   becomes a modeled stop;
 * - a stop is one of the modeled reasons, with a terminated, nonempty
 *   message, and the stopping slot leaves every core, FIFO and scratch
 *   word as it found them; an ofifo-overrun stops a core whose output
 *   word is pending; an undefined-microword stop's message is
 *   microword_explain() of its raw word decoded apart from the slot;
 * - computing a core's slot twice gives byte-identical results;
 * - after every commit every core is canonical and every executed core's
 *   record holds its committed lines;
 * - the run with every fast path and the run with none (microword-predecode
 *   against decoding at the fetch) execute the same cores in every slot,
 *   with byte-identical effects records, end with the same stop message,
 *   and end in equal states: every register, every FIFO word and the
 *   scratch RAM;
 * - every advance of a rig ends without a failure, and each skipping rig
 *   ends each advance in the reference's machine (seq_loops_differ()):
 *   registers, memories, time, budget, array state and inference record;
 * - in the replay of the corpus, a seed with bit 7 applies an active
 *   period in the rigs with every fast path and with array-quiet-repeat
 *   off, and a seed with bit 6 refuses a period and applies no active
 *   one in either. Under libFuzzer, which calls LLVMFuzzerInitialize()
 *   and keeps bits 6 and 7 in the inputs it mutates, they are ignored.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/budget.h>
#include <cm2/cdefs.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/microcode.h>

#include "fuzz.h"
#include "seq/microword.h"
#include "seq/seq.h"
#include "seq/seq_state_gen.h"
#include "seq/seq_units.h"
#include "support/seq_fixture.h"
#include "support/seq_form.h"
#include "support/seq_loops.h"
#include "support/seq_rig.h"

#define HEADER_BYTES	10
#define RECORD_BYTES	18
#define MAX_SLOTS	64

/* Header byte 0's bits beside the cores and the groups. */
#define QUIET_LOOPS	0x10	/* the rig runs quiet loops */
#define SAME_LOOPS	0x20	/* every core runs core 0's loop */
#define MUST_NOT_SKIP	0x40	/* the replay requires a refusal, no skip */
#define MUST_SKIP	0x80	/* the replay requires an active period */

/* The rig's limit: ticks per slot of the slot limit, in advances. */
#define RIG_TICKS	500
#define RIG_ADVANCES	4

/* The rigs of one input: the skipping ones, then the reference. */
enum {
	RIG_EVERY,		/* every fast path */
	RIG_NO_ACTIVE,		/* without seq-active-skip */
	RIG_NO_QUIET_REPEAT,	/* without array-quiet-repeat */
	RIG_STEPPING,		/* stepping every slot, in lockstep */
	RIG_COUNT
};

/* What a stopping slot must leave as it found it. */
typedef struct seq_fixture_snapshot {
	seq_core_t	core[CM2_ARRAY_MAX_SECTIONS];
	seq_fifo_copy_t	ififo[CM2_ARRAY_MAX_SECTIONS];
	seq_ofifo_copy_t ofifo[CM2_ARRAY_MAX_SECTIONS];
	uint64_t	scratch_hash[CM2_ARRAY_MAX_SECTIONS];
} seq_fixture_snapshot_t;

/*
 * How a run went: each slot's executed cores and their effects records,
 * the stopping slot's included, and how it ended, with the stop's
 * message, which the effects records do not hold.
 */
typedef struct run_end {
	int			slots;		/* slots committed */
	bool			stopped;
	cm2_seq_stop_reason_t	reason;
	uint32_t		address;
	char			stop_text[CM2_MICROWORD_TEXT_MAX];
	uint8_t			executed[MAX_SLOTS + 1];
	seq_effects_t		fx[MAX_SLOTS + 1][CM2_ARRAY_MAX_SECTIONS];
} run_end_t;

static uint32_t	read_le32(const uint8_t *bytes);
static uint64_t	read_le64(const uint8_t *bytes);
static void	run(const uint8_t *data, size_t size,
		    cm2_fastpath_set_t fastpaths, seq_fixture_t *f,
		    run_end_t *end);
static void	set_route(seq_fixture_t *f, uint32_t shape);
static void	random_samples(uint64_t *rng, seq_samples_t *samples);
static void	check_purity(seq_fixture_t *f, uint64_t *rng);
static void	check_committed(seq_fixture_t *f,
		    const seq_fixture_slot_t *r);
static void	check_stop(const seq_fixture_slot_t *r);
static void	snapshot_machine(seq_fixture_t *f, seq_fixture_snapshot_t *m);
static bool	machine_unchanged(seq_fixture_t *f,
		    const seq_fixture_snapshot_t *m);
static bool	runs_equal(const run_end_t *a, const run_end_t *b);
static bool	fifos_equal(const seq_fifo_t *a, const seq_fifo_t *b);
static bool	ofifos_equal(const seq_ofifo_t *a, const seq_ofifo_t *b);
static bool	machines_equal(seq_fixture_t *a, seq_fixture_t *b);
static void	run_rigs(const uint8_t *data, size_t size);

/* libFuzzer calls LLVMFuzzerInitialize(); the corpus replay never does. */
static bool	under_libfuzzer;

int
LLVMFuzzerInitialize(int *argc CM2_UNUSED, char ***argv CM2_UNUSED)
{
	under_libfuzzer = true;
	return (0);
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	/* Static: the records are too large for the stack. */
	static run_end_t end_with, end_without;
	seq_fixture_t with, without;

	run(data, size, cm2_fastpath_set_default(), &with, &end_with);
	run(data, size, cm2_fastpath_set_none(), &without, &end_without);
	if (!runs_equal(&end_with, &end_without) ||
	    !machines_equal(&with, &without))
		abort();
	seq_fixture_fini(&with);
	seq_fixture_fini(&without);
	run_rigs(data, size);
	return (0);
}

static void
run(const uint8_t *data, size_t size, cm2_fastpath_set_t fastpaths,
    seq_fixture_t *f, run_end_t *end)
{
	static const uint32_t core_counts[] = { 1, 2, 4, 4 };
	uint8_t header[HEADER_BYTES] = { 0 };
	cm2_error_t error = { 0 };
	uint64_t rng;
	int limit;

	memcpy(header, data, size < sizeof(header) ? size : sizeof(header));
	if (seq_fixture_init(f, core_counts[header[0] & 3], fastpaths,
	    &error) != CM2_OK)
		abort();
	set_route(f, (header[0] >> 2) & 3);
	limit = 1 + header[1] % MAX_SLOTS;
	rng = read_le64(header + 2);
	if (rng == 0)
		rng = 0x9e3779b97f4a7c15;

	seq_fixture_restore_open(f);
	for (uint32_t x = 0; x < f->cores; x++)
		seq_fixture_random_form(f->form, x, &rng);
	for (size_t at = HEADER_BYTES; at + RECORD_BYTES <= size;
	    at += RECORD_BYTES) {
		uint16_t offset = (uint16_t)(data[at] | (data[at + 1] << 8));
		cm2_microword_t raw;

		for (int k = 0; k < 4; k++)
			raw.word[k] = read_le32(data + at + 2 + 4 * k);
		for (uint32_t x = 0; x < f->cores; x++)
			seq_form_put(f->form, x,
			    (uint16_t)(f->form->core[x].next_address + offset),
			    &raw);
	}
	(void)seq_fixture_restore_close(f);

	bzero(end, sizeof(*end));
	for (int s = 0; s < limit; s++) {
		/* Static: the FIFO rings are too large for the stack. */
		static seq_fixture_snapshot_t before;
		seq_samples_t samples[CM2_ARRAY_MAX_SECTIONS];
		seq_fixture_slot_t r;
		bool committed;

		check_purity(f, &rng);
		for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++)
			random_samples(&rng, &samples[x]);
		snapshot_machine(f, &before);
		committed = seq_fixture_slot(f, samples, &r);
		end->executed[s] = r.executed;
		for (uint32_t x = 0; x < f->cores; x++) {
			if ((r.executed & (1u << x)) != 0)
				end->fx[s][x] = r.fx[x];
		}
		if (!committed) {
			if (r.stopped_core >= 0) {
				check_stop(&r);
				if (!machine_unchanged(f, &before) ||
				    (r.fx[r.stopped_core].stop.reason ==
				    CM2_SEQ_STOP_OFIFO_OVERRUN &&
				    !before.core[r.stopped_core]
				    .ofifo_pending_valid))
					abort();
				end->stopped = true;
				end->reason = r.fx[r.stopped_core].stop.reason;
				end->address = r.fx[r.stopped_core].stop.address;
				memcpy(end->stop_text, r.stop_text,
				    sizeof(end->stop_text));
			}
			return;
		}
		check_committed(f, &r);
		end->slots++;
	}
}

static uint32_t
read_le32(const uint8_t *bytes)
{
	return ((uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
	    ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24));
}

static uint64_t
read_le64(const uint8_t *bytes)
{
	return ((uint64_t)read_le32(bytes) |
	    ((uint64_t)read_le32(bytes + 4) << 32));
}

/* Each core alone, pairs or one gang; a group always holds its core. */
static void
set_route(seq_fixture_t *f, uint32_t shape)
{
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

/*
 * Compute every running core's slot twice with the same samples, the
 * second time with a text sink, which must change no output and holds a
 * message exactly when the slot stops.
 */
static void
check_purity(seq_fixture_t *f, uint64_t *rng)
{
	for (uint32_t x = 0; x < f->cores; x++) {
		const seq_core_t *core = seq_core(f->seq, x);
		const seq_memories_view_t mem_view =
		    seq_fixture_memories(f, x);
		const seq_memories_view_t *mem = &mem_view;
		seq_delta_t d1, d2;
		seq_effects_t fx1, fx2;
		seq_samples_t samples;
		microword_t scratch;
		const microword_t *w;
		char text[CM2_MICROWORD_TEXT_MAX];
		bool own_idle;

		if (!seq_core_running(core))
			continue;
		random_samples(rng, &samples);
		w = seq_fetch(mem, core->next_address, f->fastpaths, &scratch);
		own_idle = seq_own_idle(f->array, core, w);
		seq_compute(&f->env, x, mem, w, own_idle, &samples, &d1, &fx1);
		seq_compute_stop(&f->env, x, mem, w, own_idle, &samples, &d2,
		    &fx2, text, sizeof(text));
		if (memcmp(&d1, &d2, sizeof(d1)) != 0 ||
		    memcmp(&fx1, &fx2, sizeof(fx1)) != 0 ||
		    memchr(text, '\0', sizeof(text)) == NULL ||
		    (text[0] != '\0') != ((fx1.kinds & SEQ_FX_STOP) != 0))
			abort();
	}
}

static void
check_committed(seq_fixture_t *f, const seq_fixture_slot_t *r)
{
	for (uint32_t x = 0; x < f->cores; x++) {
		cm2_seq_lines_t lines;

		cm2_error_t error = { 0 };

		if (seq_core_check(seq_core(f->seq, x), seq_params_of(f->seq),
		    &error) != CM2_OK)
			abort();
		if ((r->executed & (1u << x)) == 0)
			continue;
		cm2_seq_lines(f->seq, x, &lines);
		if (!seq_lines_equal(&lines, &r->fx[x].lines))
			abort();
	}
}

static void
check_stop(const seq_fixture_slot_t *r)
{
	const cm2_seq_stop_t *stop = &r->fx[r->stopped_core].stop;
	char explained[CM2_MICROWORD_TEXT_MAX];
	microword_t w;

	if (cm2_seq_stop_name_lookup((uint32_t)stop->reason) == NULL ||
	    r->fx[r->stopped_core].kinds != SEQ_FX_STOP)
		abort();
	if (memchr(r->stop_text, '\0', sizeof(r->stop_text)) == NULL ||
	    r->stop_text[0] == '\0')
		abort();
	if (stop->reason != CM2_SEQ_STOP_UNDEFINED_MICROWORD)
		return;
	microword_decode(&stop->word, &w);
	(void)microword_explain(&w, explained, sizeof(explained));
	if (strcmp(explained, r->stop_text) != 0)
		abort();
}

/* FNV-1a over a core's scratch RAM, data and flag. */
static uint64_t
scratch_hash(const seq_memories_view_t *mem)
{
	uint64_t h = UINT64_C(0xcbf29ce484222325);

	for (uint32_t i = 0; i < mem->scratch_words; i++) {
		h = (h ^ mem->scratch[i].data) * UINT64_C(0x100000001b3);
		h = (h ^ (mem->scratch[i].parity_ok ? 1u : 0u)) *
		    UINT64_C(0x100000001b3);
	}
	return (h);
}

static void
snapshot_machine(seq_fixture_t *f, seq_fixture_snapshot_t *m)
{
	for (uint32_t x = 0; x < f->cores; x++) {
		const seq_memories_view_t mem_view =
		    seq_fixture_memories(f, x);
		const seq_memories_view_t *mem = &mem_view;

		m->core[x] = *seq_core(f->seq, x);
		seq_fixture_fifo_copy(mem->ififo, &m->ififo[x]);
		seq_fixture_ofifo_copy(mem->ofifo, &m->ofifo[x]);
		m->scratch_hash[x] = scratch_hash(mem);
	}
}

static bool
machine_unchanged(seq_fixture_t *f, const seq_fixture_snapshot_t *m)
{
	for (uint32_t x = 0; x < f->cores; x++) {
		const seq_memories_view_t mem_view =
		    seq_fixture_memories(f, x);
		const seq_memories_view_t *mem = &mem_view;

		if (seq_core_differs(&m->core[x], seq_core(f->seq, x), NULL,
		    CM2_SCHEMA_COMPARED, NULL) ||
		    !seq_fixture_fifo_same(mem->ififo, &m->ififo[x]) ||
		    !seq_fixture_ofifo_same(mem->ofifo, &m->ofifo[x]) ||
		    m->scratch_hash[x] != scratch_hash(mem))
			return (false);
	}
	return (true);
}

/*
 * Two runs went alike: the same end and stop message, the same cores
 * executed in every slot, and byte-identical effects records. Every
 * record starts zeroed, padding included, so bytes compare.
 */
static bool
runs_equal(const run_end_t *a, const run_end_t *b)
{
	if (a->slots != b->slots || a->stopped != b->stopped ||
	    (a->stopped && (a->reason != b->reason ||
	    a->address != b->address ||
	    strcmp(a->stop_text, b->stop_text) != 0)))
		return (false);
	for (int s = 0; s <= a->slots && s <= MAX_SLOTS; s++) {
		if (a->executed[s] != b->executed[s])
			return (false);
		for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
			if ((a->executed[s] & (1u << x)) != 0 &&
			    memcmp(&a->fx[s][x], &b->fx[s][x],
			    sizeof(seq_effects_t)) != 0)
				return (false);
		}
	}
	return (true);
}

/* Two FIFOs hold the same words, oldest first, with the same flags. */
static bool
fifos_equal(const seq_fifo_t *a, const seq_fifo_t *b)
{
	uint32_t count = seq_fifo_count(a);
	cm2_seq_word_t wa, wb;

	if (count != seq_fifo_count(b))
		return (false);
	for (uint32_t i = 0; i < count; i++) {
		if (!seq_fifo_peek(a, i, &wa) || !seq_fifo_peek(b, i, &wb) ||
		    wa.data != wb.data || wa.parity_ok != wb.parity_ok)
			return (false);
	}
	return (true);
}

/* Two output FIFOs hold the same words, flags and tags, oldest first. */
static bool
ofifos_equal(const seq_ofifo_t *a, const seq_ofifo_t *b)
{
	static seq_ofifo_copy_t copy;

	seq_fixture_ofifo_copy(a, &copy);
	return (seq_fixture_ofifo_same(b, &copy));
}

/* Two machines' cores, by the schema's comparison, FIFOs and scratch. */
static bool
machines_equal(seq_fixture_t *a, seq_fixture_t *b)
{
	for (uint32_t x = 0; x < a->cores; x++) {
		const seq_core_t *ca = seq_core(a->seq, x);
		const seq_core_t *cb = seq_core(b->seq, x);
		const seq_memories_view_t ma_view =
		    seq_fixture_memories(a, x);
		const seq_memories_view_t *ma = &ma_view;
		const seq_memories_view_t mb_view =
		    seq_fixture_memories(b, x);
		const seq_memories_view_t *mb = &mb_view;

		if (seq_core_differs(ca, cb, NULL, CM2_SCHEMA_COMPARED, NULL))
			return (false);
		if (!fifos_equal(ma->ififo, mb->ififo) ||
		    !ofifos_equal(ma->ofifo, mb->ofifo))
			return (false);
		for (uint32_t i = 0; i < ma->scratch_words; i++) {
			if (ma->scratch[i].data != mb->scratch[i].data ||
			    ma->scratch[i].parity_ok != mb->scratch[i].parity_ok)
				return (false);
		}
	}
	return (true);
}

/* The rigs. */

/* Each core alone, pairs or one gang, as set_route() groups them. */
static void
set_rig_route(seq_rig_t *rig, uint32_t shape)
{
	for (uint32_t x = 0; x < rig->cores; x++) {
		if (shape == 0 || rig->cores == 1)
			rig->route.group[x] = (uint8_t)(1u << x);
		else if (shape == 1)
			rig->route.group[x] = (uint8_t)(3u << (x & ~1u));
		else
			rig->route.group[x] = (uint8_t)((1u << rig->cores) - 1);
	}
}

/* The records' words, each written into every core at start + offset. */
static void
put_records(seq_form_t *form, uint32_t cores, const uint16_t *start,
    const uint8_t *data, size_t size)
{
	for (size_t at = HEADER_BYTES; at + RECORD_BYTES <= size;
	    at += RECORD_BYTES) {
		uint16_t offset = (uint16_t)(data[at] | (data[at + 1] << 8));
		cm2_microword_t raw;

		for (int k = 0; k < 4; k++)
			raw.word[k] = read_le32(data + at + 2 + 4 * k);
		for (uint32_t x = 0; x < cores; x++)
			seq_form_put(form, x, (uint16_t)(start[x] + offset),
			    &raw);
	}
}

/*
 * Install the input's machine in a fresh run: quiet loops drawn from the
 * seed with QUIET_LOOPS, the slot fixture's random cores without; then
 * the records over them. *rng is left where the program's draws end, for
 * the host pushes.
 */
static void
install_rig(seq_loops_run_t *run, const uint8_t *header, const uint8_t *data,
    size_t size, uint64_t *rng)
{
	/* Static: too large for the stack. */
	static seq_loops_program_t program;
	seq_rig_t *rig = &run->rig;
	uint16_t start[CM2_ARRAY_MAX_SECTIONS];
	uint64_t shape = *rng, again;
	uint32_t reg;

	set_rig_route(rig, (header[0] >> 2) & 3);
	if ((header[0] & QUIET_LOOPS) != 0) {
		bzero(&program, sizeof(program));
		(void)seq_loops_quiet_program(rng, 0, &program);
		for (uint32_t x = 1; x < rig->cores; x++) {
			if ((header[0] & SAME_LOOPS) == 0) {
				(void)seq_loops_quiet_program(rng, x, &program);
				continue;
			}
			again = shape;
			reg = seq_loops_quiet_program(&again, x, &program);
			program.registers[x].reg[reg] += x;
		}
		seq_loops_install(run, &program);
		/* A second restore writes the records over the loops. */
		seq_rig_restore_open(rig);
		for (uint32_t x = 0; x < rig->cores; x++)
			start[x] = program.registers[x].next_address;
	} else {
		seq_rig_restore_open(rig);
		for (uint32_t x = 0; x < rig->cores; x++) {
			seq_fixture_random_form(rig->form, x, rng);
			start[x] = rig->form->core[x].next_address;
		}
	}
	put_records(rig->form, rig->cores, start, data, size);
	(void)seq_rig_restore_close(rig);
}

/*
 * One advance of a rig to limit_tick, after a host push drawn from *rng
 * when it is not the first. Returns whether it ended without a failure.
 */
static bool
advance_rig(seq_loops_run_t *run, uint32_t advance, uint64_t limit_tick,
    uint64_t *rng)
{
	cm2_error_t error = { 0 };
	seq_rig_end_t end;

	if (advance > 0 && (seq_fixture_random(rng) & 1) != 0)
		(void)seq_loops_host_push(run, 0,
		    (uint32_t)seq_fixture_random(rng));
	if (seq_loops_advance(run, limit_tick, &end, &error) != CM2_OK) {
		(void)fprintf(stderr, "fuzz_seq: the rig failed: %s\n",
		    error.message);
		return (false);
	}
	return (true);
}

/*
 * The input on the four rigs, advance by advance, each skipping rig
 * compared with the reference after each advance.
 */
static void
run_rigs(const uint8_t *data, size_t size)
{
	/* Static: a run holds a rig, whose observer points into it. */
	static seq_loops_run_t runs[RIG_COUNT];
	static const uint32_t core_counts[] = { 1, 2, 4, 4 };
	cm2_fastpath_set_t every = cm2_fastpath_set_default();
	cm2_fastpath_set_t sets[RIG_COUNT];
	uint8_t header[HEADER_BYTES] = { 0 };
	uint64_t seed, rng[RIG_COUNT], limit_tick;
	cm2_error_t error = { 0 };
	const char *differs;

	memcpy(header, data, size < sizeof(header) ? size : sizeof(header));
	seed = read_le64(header + 2);
	if (seed == 0)
		seed = 0x9e3779b97f4a7c15;
	limit_tick = (uint64_t)RIG_TICKS * (1 + header[1] % MAX_SLOTS);
	sets[RIG_EVERY] = every;
	sets[RIG_NO_ACTIVE] = cm2_fastpath_set_without(every,
	    CM2_FASTPATH_SEQ_ACTIVE_SKIP);
	sets[RIG_NO_QUIET_REPEAT] = cm2_fastpath_set_without(every,
	    CM2_FASTPATH_ARRAY_QUIET_REPEAT);
	sets[RIG_STEPPING] = cm2_fastpath_set_without(
	    cm2_fastpath_set_without(cm2_fastpath_set_without(every,
	    CM2_FASTPATH_SEQ_RUN_AHEAD), CM2_FASTPATH_SEQ_IDLE_SKIP),
	    CM2_FASTPATH_SEQ_ACTIVE_SKIP);

	for (int r = 0; r < RIG_COUNT; r++) {
		seq_rig_params_t params = {
			.fastpaths = sets[r],
			.cores = core_counts[header[0] & 3],
			.microcycles = CM2_BUDGET_UNLIMITED,
		};

		if (seq_loops_open(&runs[r], &params, &error) != CM2_OK)
			abort();
		rng[r] = seed;
		install_rig(&runs[r], header, data, size, &rng[r]);
	}
	for (uint32_t a = 0; a < RIG_ADVANCES; a++) {
		uint64_t limit = limit_tick * (a + 1) / RIG_ADVANCES;

		if (!advance_rig(&runs[RIG_STEPPING], a, limit,
		    &rng[RIG_STEPPING]))
			abort();
		for (int r = 0; r < RIG_STEPPING; r++) {
			if (!advance_rig(&runs[r], a, limit, &rng[r]))
				abort();
			differs = seq_loops_differ(&runs[r],
			    &runs[RIG_STEPPING]);
			if (differs != NULL) {
				(void)fprintf(stderr, "fuzz_seq: rig %d, "
				    "advance %u: it and the reference differ "
				    "in %s\n", r, a, differs);
				abort();
			}
		}
	}
	if ((header[0] & MUST_SKIP) != 0 && !under_libfuzzer &&
	    (runs[RIG_EVERY].tally.active_periods == 0 ||
	    runs[RIG_NO_QUIET_REPEAT].tally.active_periods == 0)) {
		(void)fprintf(stderr, "fuzz_seq: a seed that must skip applied "
		    "%llu and %llu active periods\n",
		    (unsigned long long)runs[RIG_EVERY].tally.active_periods,
		    (unsigned long long)
		    runs[RIG_NO_QUIET_REPEAT].tally.active_periods);
		abort();
	}
	if ((header[0] & MUST_NOT_SKIP) != 0 && !under_libfuzzer &&
	    (runs[RIG_EVERY].tally.active_periods != 0 ||
	    runs[RIG_NO_QUIET_REPEAT].tally.active_periods != 0 ||
	    runs[RIG_EVERY].tally.refused == 0)) {
		(void)fprintf(stderr, "fuzz_seq: a seed that must not skip "
		    "applied %llu and %llu active periods and refused %llu "
		    "periods\n",
		    (unsigned long long)runs[RIG_EVERY].tally.active_periods,
		    (unsigned long long)
		    runs[RIG_NO_QUIET_REPEAT].tally.active_periods,
		    (unsigned long long)runs[RIG_EVERY].tally.refused);
		abort();
	}
	for (int r = 0; r < RIG_COUNT; r++)
		seq_loops_close(&runs[r]);
}

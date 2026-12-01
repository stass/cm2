/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Scratch probe for active skipping, outside the build and make check:
 * the blinking display's address scan on memory that holds nothing, the
 * shapes of its passes and the host cost of its stepped slots. Research
 * survey section 65 records what it measured. It builds against a build
 * directory's library and the tree's internal headers, from the tree's
 * root:
 *
 *	cc -std=c17 -O2 -g -Wall -Wextra -Iinclude -Isrc \
 *	    -o /tmp/scanprobe research/activeskip/scanprobe.c \
 *	    build/default/libcm2.a build/default/libsoftfloat.a
 *	/tmp/scanprobe [-c] [-n] [-k] [-g gang] [-b count] [-d cycle] \
 *	    [-t ms] image symbols
 *
 * image and symbols are the user's microcode image and its symbol file,
 * given at run time; the probe reads them as data and builds in no path.
 *
 * The machine is a CM-2 at 7 MHz with 65,536 bits of memory per
 * processor, the beta chip kind, SPRINT version 1, no FPU and no I/O:
 * 8,192 processors on one sequencer, or with -g 2 or -g 4 a gang of
 * 32,768 or 65,536. It boots the image with the native loader into
 * dispatch cycle 15 (-d chooses another), the variant whose wait calls
 * the blinking routine when no FIFO word arrives (cm2-manual-microcode.md
 * section 4.4), runs 1 modeled ms, and writes three scratch words as cold
 * boot does (research survey section 22): 939, the blink routine's wait
 * count (-b, 120,000 by default); 944, the physical memory limit, 65,536;
 * and 945, the length of a processor's cube address, the cube dimensions
 * above the chip plus 4. Nothing else writes processor memory, so every
 * row reads zero, the scan never finds a row to show, and the routine
 * scans for ever. After 100 modeled ms more it runs -t modeled ms (100 by
 * default) in steps of 1 ms and prints the slots, the periods idle
 * skipping skipped, and the host time a slot. -n turns idle skipping
 * off, -k run-ahead off.
 *
 * With -c the timed run also counts, for core 0, through a slot
 * observer: the slots whose effects record holds more than a bundle and
 * a sample, the global samples, the section records and how many of them
 * are distinct with and without their MADDR lines, and the records that
 * are active, open a page, synchronize or latch the lights. Counts do not
 * depend on the host's load; the host time of a counting run is not a
 * measurement. Each set of record hashes holds 2^20; a set that fills
 * stops counting, and the output says so, its distinct count then a lower
 * bound.
 */

#include <err.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/assets.h>
#include <cm2/budget.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/machine.h>
#include <cm2/microcode.h>

#include "core/machine_impl.h"
#include "platform/platform.h"
#include "seq/seq.h"

/* The counting pass's tallies, for core 0. */
typedef struct counts {
	uint64_t	samples;		/* slots with a global sample */
	uint64_t	other_effects;		/* effects beyond the two */
	uint64_t	records;		/* section records issued */
	uint64_t	distinct;		/* records not seen before */
	uint64_t	distinct_no_maddr;	/* the same without MADDR */
	uint64_t	active;			/* records with an opcode */
	uint64_t	new_page;		/* records that open a page */
	uint64_t	sync;			/* records that synchronize */
	uint64_t	latch_led;		/* records that latch the lights */
	bool		set_full;		/* a set had no room for a hash */
} counts_t;

/* A small open-addressing set of 64-bit hashes, never resized. */
#define SET_BITS	20
#define SET_SIZE	(1u << SET_BITS)
typedef struct hset {
	uint64_t	key[SET_SIZE];
	bool		used[SET_SIZE];
	uint64_t	count;
} hset_t;

/* What adding a hash did. */
typedef enum hset_result {
	HSET_ADDED,			/* absent before, held after */
	HSET_PRESENT,			/* held before */
	HSET_FULL			/* absent, and no room for it */
} hset_result_t;

/* ENC-FLD-A's LATCH-LED code. */
#define ENC_A_LATCH_LED	2

static counts_t counts;
static hset_t *records, *records_no_maddr;

static uint64_t
mix(uint64_t h, uint64_t v)
{
	return ((h ^ v) * UINT64_C(0x100000001b3));
}

/*
 * Add key to the set. Linear probing visits each slot at most once, so a
 * full set that lacks the key answers HSET_FULL instead of probing for
 * ever.
 */
static hset_result_t
hset_add(hset_t *s, uint64_t key)
{
	uint32_t i = (uint32_t)(key >> (64 - SET_BITS));

	for (uint32_t probes = 0; probes < SET_SIZE; probes++) {
		if (!s->used[i]) {
			s->used[i] = true;
			s->key[i] = key;
			s->count++;
			return (HSET_ADDED);
		}
		if (s->key[i] == key)
			return (HSET_PRESENT);
		i = (i + 1) & (SET_SIZE - 1);
	}
	return (HSET_FULL);
}

/* Count key as distinct when the set did not hold it; note a full set. */
static void
count_distinct(hset_t *s, uint64_t key, uint64_t *distinct)
{
	hset_result_t result = hset_add(s, key);

	if (result == HSET_ADDED)
		(*distinct)++;
	else if (result == HSET_FULL)
		counts.set_full = true;
}

/* An FNV-1a style hash of a record, with or without its MADDR lines. */
static uint64_t
record_hash(const cm2_section_record_t *r, bool with_maddr)
{
	const cm2_cycle_fields_t *f = &r->fields;
	uint64_t h = UINT64_C(0xcbf29ce484222325);

	if (with_maddr)
		h = mix(h, f->maddr);
	h = mix(h, f->fp_instr);
	h = mix(h, f->instr);
	h = mix(h, f->cm_op);
	h = mix(h, f->we_cntl);
	h = mix(h, f->enc_a);
	h = mix(h, f->enc_b);
	h = mix(h, f->cube_cntl);
	h = mix(h, f->io_cntl);
	h = mix(h, f->sprint_op);
	h = mix(h, f->odd);
	h = mix(h, f->fp_ld_stat);
	h = mix(h, f->fp_dynamic);
	h = mix(h, r->chip_select);
	h = mix(h, r->provenance);
	h = mix(h, r->inferred);
	h = mix(h, r->seq_marks);
	return (h);
}

static void
count_slot(void *self, uint32_t core, const seq_samples_t *samples,
    const seq_delta_t *delta, const seq_effects_t *fx)
{
	(void)self;
	(void)samples;
	(void)delta;
	if (core != 0)
		return;
	if (fx->kinds & ~(SEQ_FX_BUNDLE | SEQ_FX_SAMPLE))
		counts.other_effects++;
	if (fx->kinds & SEQ_FX_SAMPLE)
		counts.samples++;
	counts.records++;
	count_distinct(records, record_hash(&fx->record, true),
	    &counts.distinct);
	count_distinct(records_no_maddr, record_hash(&fx->record, false),
	    &counts.distinct_no_maddr);
	if (fx->record.fields.cm_op != 0)
		counts.active++;
	if (fx->timing.new_page)
		counts.new_page++;
	if (fx->timing.sync_cntl)
		counts.sync++;
	if (fx->record.fields.enc_a == ENC_A_LATCH_LED)
		counts.latch_led++;
}

static void
usage(void)
{
	fprintf(stderr, "usage: scanprobe [-c] [-n] [-k] [-g gang] "
	    "[-b count] [-d cycle] [-t ms] image symbols\n");
	exit(1);
}

static cm2_symbols_t *
load_symbols(const char *path)
{
	cm2_input_request_t request = {
		.role = CM2_INPUT_SYMBOL_FILE,
		.max_bytes = CM2_SYMBOLS_MAX_BYTES,
		.fastpaths = cm2_fastpath_set_default(),
	};
	cm2_error_t error;
	cm2_input_t input;
	cm2_symbols_t *symbols;

	cm2_error_clear(&error);
	if (cm2_input_load(path, &request, &input, &error) != CM2_OK)
		errx(1, "symbols: %s", error.message);
	if (cm2_symbols_parse(input.bytes, input.identity.size, &symbols,
	    &error) != CM2_OK)
		errx(1, "symbols: %s", error.message);
	cm2_input_free(&input);
	return (symbols);
}

/* Write one scratch word through the routine cold boot uses for it. */
static void
scratch_write(cm2_machine_t *m, const cm2_symbols_t *symbols,
    uint32_t location, uint32_t value)
{
	uint32_t args[2] = { location, value };
	cm2_machine_reply_t reply;
	cm2_error_t error;
	size_t pushed;
	bool dropped;

	cm2_error_clear(&error);
	if (cm2_machine_issue(m, 0, symbols,
	    "WRITE-TO-UC-SCRATCH-RAM-INTERNAL", args, 2, &pushed, &dropped,
	    &reply, &error) != CM2_OK || pushed != 2)
		errx(1, "scratch write %u: %s", location, error.message);
}

int
main(int argc, char *argv[])
{
	cm2_fastpath_set_t fastpaths = cm2_fastpath_set_default();
	uint32_t gang = 1, count = 120000, ms = 100, rd, dispatch = 15;
	bool counting = false;
	/*
	 * The machine keeps a pointer to its observer, so the observer lives
	 * as long as main() and is removed before the machine goes.
	 */
	const seq_slot_observer_t observer = { .self = NULL,
	    .core_slot = count_slot };
	cm2_machine_params_t params;
	cm2_boot_options_t options;
	cm2_seq_identity_t identity;
	cm2_machine_run_t run;
	cm2_config_t config;
	cm2_machine_t *m;
	cm2_error_t error;
	cm2_symbols_t *symbols;
	uint64_t start, spent, first, skipped0, slots;
	int ch;

	while ((ch = getopt(argc, argv, "b:cd:g:knt:")) != -1) {
		switch (ch) {
		case 'b':
			count = (uint32_t)strtoul(optarg, NULL, 0);
			break;
		case 'c':
			counting = true;
			break;
		case 'd':
			dispatch = (uint32_t)strtoul(optarg, NULL, 0);
			break;
		case 'g':
			gang = (uint32_t)strtoul(optarg, NULL, 0);
			break;
		case 'k':
			fastpaths = cm2_fastpath_set_without(fastpaths,
			    CM2_FASTPATH_SEQ_RUN_AHEAD);
			break;
		case 'n':
			fastpaths = cm2_fastpath_set_without(fastpaths,
			    CM2_FASTPATH_SEQ_IDLE_SKIP);
			break;
		case 't':
			ms = (uint32_t)strtoul(optarg, NULL, 0);
			break;
		default:
			usage();
		}
	}
	argc -= optind;
	argv += optind;
	if (argc != 2 || (gang != 1 && gang != 2 && gang != 4))
		usage();
	symbols = load_symbols(argv[1]);

	bzero(&config, sizeof(config));
	config.model = CM2_MODEL_CM2;
	config.clock_hz = 7000000;
	config.processors = gang == 1 ? 8192 : gang * 16384;
	config.sequencers = gang;
	config.memory_bits = 65536;
	config.chip = CM2_CHIP_BETA;
	config.sprint = CM2_SPRINT_VERSION_1;
	config.fpu = CM2_FPU_NONE;
	config.io.framebuffer = false;	/* io none */
	config.microcontroller = CM2_MICROCONTROLLER_REV_4;
	config.nexus = CM2_NEXUS_REV_3;
	config.febi = CM2_FEBI_SUN_VME_REV_2;
	config.febi_units = 1;
	config.febi_vme_base = 8388608;
	config.febi_vme_am = 61;
	bzero(&params, sizeof(params));
	for (int r = 0; r < CM2_RESOURCE_COUNT; r++)
		params.limits.limit[r] = CM2_BUDGET_UNLIMITED;
	params.fastpaths = fastpaths;
	cm2_error_clear(&error);
	if (cm2_machine_create(&config, &params, &m, &error) != CM2_OK)
		errx(1, "create: %s", error.message);
	options.image_path = argv[0];
	options.dispatch = (uint16_t)dispatch;
	if (cm2_machine_boot(m, &options, &identity, &error) != CM2_OK)
		errx(1, "boot: %s", error.message);
	if (cm2_machine_run(m, 1000000, &run, &error) != CM2_OK ||
	    run != CM2_MACHINE_REACHED)
		errx(1, "settle failed");

	/* The cube dimensions above the chip: 16 processors a chip. */
	rd = 0;
	while ((1u << rd) < config.processors / 16)
		rd++;
	scratch_write(m, symbols, 939, count);
	scratch_write(m, symbols, 944, 65536);
	scratch_write(m, symbols, 945, rd + 4);
	if (cm2_machine_run(m, 100000000, &run, &error) != CM2_OK ||
	    run != CM2_MACHINE_REACHED)
		errx(1, "warm-up failed");

	if (counting) {
		records = calloc(1, sizeof(*records));
		records_no_maddr = calloc(1, sizeof(*records_no_maddr));
		if (records == NULL || records_no_maddr == NULL)
			errx(1, "out of memory");
		machine_observe_slots(m, &observer);
	}
	first = machine_microcycles(m);
	skipped0 = machine_periods_skipped(m);
	start = cm2_host_monotonic_ns();
	for (uint32_t i = 0; i < ms; i++) {
		if (cm2_machine_run(m, 1000000, &run, &error) != CM2_OK ||
		    run != CM2_MACHINE_REACHED)
			errx(1, "run stopped at %u ms: %s", i, error.message);
	}
	spent = cm2_host_monotonic_ns() - start;
	if (counting)
		machine_observe_slots(m, NULL);
	slots = machine_microcycles(m) - first;
	printf("gang %u count %u ms %u idle-skip %s run-ahead %s: "
	    "slots %" PRIu64 " periods-skipped %" PRIu64
	    " host %.3f ms, %.1f ns/slot\n", gang, count, ms,
	    cm2_fastpath_enabled(fastpaths, CM2_FASTPATH_SEQ_IDLE_SKIP) ?
	    "on" : "off",
	    cm2_fastpath_enabled(fastpaths, CM2_FASTPATH_SEQ_RUN_AHEAD) ?
	    "on" : "off",
	    slots, machine_periods_skipped(m) - skipped0,
	    (double)spent / 1e6, (double)spent / (double)slots);
	if (counting) {
		printf("samples %" PRIu64 " other-effects %" PRIu64
		    " records %" PRIu64 " distinct %" PRIu64
		    " distinct-without-maddr %" PRIu64 " active %" PRIu64
		    " new-page %" PRIu64 " sync %" PRIu64 " latch-led %" PRIu64
		    "\n", counts.samples, counts.other_effects, counts.records,
		    counts.distinct, counts.distinct_no_maddr, counts.active,
		    counts.new_page, counts.sync, counts.latch_led);
		if (counts.set_full)
			printf("a set of %u hashes filled: the distinct counts "
			    "are lower bounds\n", SET_SIZE);
	}
	cm2_machine_destroy(m);
	free(records);
	free(records_no_maddr);
	return (0);
}

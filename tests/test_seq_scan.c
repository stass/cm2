/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The blinking display's address scan on the recovered control store,
 * with active skipping and without. With CM2_RUNTIME_DIR naming the
 * cm-runtime-6104 directory of CMOST 6.1.1, a machine of 8,192
 * processors on one sequencer boots microcode-cm2/paris-ucode.cs into
 * dispatch cycle 15, the variant whose wait calls the blinking routine
 * (cm2-manual-microcode.md section 4.4), and receives the scratch words
 * cold boot writes through WRITE-TO-UC-SCRATCH-RAM-INTERNAL, named in
 * microcode-cm2/paris-ucode.mis (research survey section 22): the
 * blinking routine's wait count, the physical memory limit and the
 * length of a processor's cube address. Nothing writes processor memory,
 * so every row reads zero and the routine scans for ever (research
 * survey section 65). The test is skipped, with a message, when the
 * variable is unset; nothing of the image is written into this file.
 *
 * test_scan_rig moves the booted sequencer, after a warm-up, into a pair
 * of rigs through the restore, one skipping, one stepping every slot, and
 * reads the skip results the rig's loop receives: periods of 25 slots,
 * 8 of them computed for each period applied, register 39, the address
 * being examined, advanced by one a pass, and no light changed (research
 * survey section 65, findings 2 to 4). test_scan_machine runs the scan on
 * two machines, skipping and stepping, and compares their state, time and
 * lights after every modeled millisecond.
 */

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/assets.h>
#include <cm2/budget.h>
#include <cm2/config.h>
#include <cm2/fastpath.h>
#include <cm2/machine.h>
#include <cm2/microcode.h>
#include <cm2/timing.h>

#include "core/machine_impl.h"
#include "harness.h"
#include "seq/seq.h"
#include "support/seq_form.h"
#include "support/seq_loops.h"
#include "support/seq_rig.h"

/* The image and symbol file below CM2_RUNTIME_DIR. */
#define IMAGE_FILE		"microcode-cm2/paris-ucode.cs"
#define SYMBOLS_FILE		"microcode-cm2/paris-ucode.mis"

#define SCAN_PROCESSORS		8192
#define SCAN_MEMORY_BITS	65536
#define SCAN_DISPATCH		15
/* The scratch words cold boot writes (research survey section 22). */
#define SCRATCH_WAIT_COUNT	939	/* the blinking routine's wait */
#define SCRATCH_MEMORY_LIMIT	944	/* the physical memory limit */
#define SCRATCH_CUBE_LENGTH	945	/* a cube address's length */
#define WAIT_COUNT		120000
/* Settling after the boot, then the warm-up before the scan is read. */
#define SETTLE_NS		UINT64_C(1000000)
#define WARM_UP_NS		UINT64_C(100000000)
/* The scan's run: 50 modeled ms in yields of a millisecond. */
#define SCAN_NS			UINT64_C(50000000)
#define YIELD_NS		UINT64_C(1000000)
/* The rig's ticks a modeled millisecond, four a CM clock period. */
#define TICKS_PER_MS		((uint64_t)SEQ_RIG_CLOCK_HZ / 1000 *	\
				    CM2_TICKS_PER_LS_PERIOD)
#define SCAN_MS			50
/* How often the pairs compare their lights, and the machines' digests. */
#define COMPARE_MS		5

/* The scan's register and its pass over a zero row (survey section 65). */
#define ADDRESS_REGISTER	39
#define PASS_SLOTS		25
#define PASS_COMPUTED		8

/* The directory, or NULL, with a message the first time, when unset. */
static const char *
runtime_directory(void)
{
	static bool reported;
	const char *directory = getenv("CM2_RUNTIME_DIR");

	if (directory != NULL && directory[0] != '\0')
		return (directory);
	if (!reported)
		printf("seq_scan: the blinking display's scan skipped: "
		    "CM2_RUNTIME_DIR is not set\n");
	reported = true;
	return (NULL);
}

/* directory/file into path; false, with a check failed, when too long. */
static bool
runtime_path(test_context_t *context, const char *directory,
    const char *file, char *path, size_t size)
{
	int length = snprintf(path, size, "%s/%s", directory, file);

	return (TEST_REQUIRE(context, length > 0 && (size_t)length < size,
	    "CM2_RUNTIME_DIR: path too long"));
}

static cm2_symbols_t *
load_symbols(test_context_t *context, const char *directory)
{
	cm2_input_request_t request = {
		.role = CM2_INPUT_SYMBOL_FILE,
		.max_bytes = CM2_SYMBOLS_MAX_BYTES,
		.fastpaths = context->fastpaths,
	};
	cm2_symbols_t *symbols = NULL;
	char path[PATH_MAX];
	cm2_error_t error;
	cm2_input_t input;

	if (!runtime_path(context, directory, SYMBOLS_FILE, path,
	    sizeof(path)))
		return (NULL);
	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, cm2_input_load(path, &request,
	    &input, &error), CM2_OK, &error))
		return (NULL);
	(void)TEST_REQUIRE_STATUS(context, cm2_symbols_parse(input.bytes,
	    input.identity.size, &symbols, &error), CM2_OK, &error);
	cm2_input_free(&input);
	return (symbols);
}

/* The scan's machine: a CM-2 at 7 MHz as research survey section 65's. */
static void
scan_config(cm2_config_t *config)
{
	bzero(config, sizeof(*config));
	config->model = CM2_MODEL_CM2;
	config->clock_hz = SEQ_RIG_CLOCK_HZ;
	config->processors = SCAN_PROCESSORS;
	config->sequencers = 1;
	config->memory_bits = SCAN_MEMORY_BITS;
	config->chip = CM2_CHIP_BETA;
	config->sprint = CM2_SPRINT_VERSION_1;
	config->fpu = CM2_FPU_NONE;
	config->io.framebuffer = false;	/* io none */
	config->microcontroller = CM2_MICROCONTROLLER_REV_4;
	config->nexus = CM2_NEXUS_REV_3;
	config->febi = CM2_FEBI_SUN_VME_REV_2;
	config->febi_units = 1;
	config->febi_vme_base = 8388608;
	config->febi_vme_am = 61;
}

/* Run m for ns of modeled time, which must be reached. */
static bool
run_for(test_context_t *context, cm2_machine_t *m, uint64_t ns,
    const char *what)
{
	cm2_machine_run_t run;
	cm2_error_t error;

	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_run(m, ns, &run,
	    &error), CM2_OK, &error))
		return (false);
	return (TEST_REQUIRE(context, run == CM2_MACHINE_REACHED, "%s: the "
	    "run stopped", what));
}

/* One scratch word through the routine cold boot uses for it. */
static bool
scratch_write(test_context_t *context, cm2_machine_t *m,
    const cm2_symbols_t *symbols, uint32_t location, uint32_t value)
{
	uint32_t args[2] = { location, value };
	cm2_machine_reply_t reply;
	cm2_error_t error;
	size_t pushed;
	bool dropped;

	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_issue(m, 0, symbols,
	    "WRITE-TO-UC-SCRATCH-RAM-INTERNAL", args, CM2_NITEMS(args),
	    &pushed, &dropped, &reply, &error), CM2_OK, &error))
		return (false);
	return (TEST_REQUIRE(context, pushed == CM2_NITEMS(args), "scratch "
	    "word %u: %zu of its words pushed", location, pushed));
}

/*
 * A machine with fastpaths booted into the scan and warmed up: the boot
 * into dispatch cycle 15, a modeled millisecond to settle, the scratch
 * words, and WARM_UP_NS more. NULL, with a check failed, otherwise.
 */
static cm2_machine_t *
scan_machine(test_context_t *context, const char *directory,
    const cm2_symbols_t *symbols, cm2_fastpath_set_t fastpaths)
{
	cm2_machine_params_t params;
	cm2_boot_options_t options;
	cm2_seq_identity_t identity;
	char image[PATH_MAX];
	cm2_config_t config;
	cm2_machine_t *m;
	cm2_error_t error;
	uint32_t cube_bits = 0;

	if (!runtime_path(context, directory, IMAGE_FILE, image,
	    sizeof(image)))
		return (NULL);
	scan_config(&config);
	bzero(&params, sizeof(params));
	for (int r = 0; r < CM2_RESOURCE_COUNT; r++)
		params.limits.limit[r] = CM2_BUDGET_UNLIMITED;
	params.fastpaths = fastpaths;
	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_create(&config, &params,
	    &m, &error), CM2_OK, &error))
		return (NULL);
	bzero(&options, sizeof(options));
	options.image_path = image;
	options.dispatch = SCAN_DISPATCH;
	/* The cube dimensions above the chip, of 16 processors. */
	while ((1u << cube_bits) < SCAN_PROCESSORS / 16)
		cube_bits++;
	if (TEST_REQUIRE_STATUS(context, cm2_machine_boot(m, &options,
	    &identity, &error), CM2_OK, &error) &&
	    run_for(context, m, SETTLE_NS, "settling") &&
	    scratch_write(context, m, symbols, SCRATCH_WAIT_COUNT,
	    WAIT_COUNT) &&
	    scratch_write(context, m, symbols, SCRATCH_MEMORY_LIMIT,
	    SCAN_MEMORY_BITS) &&
	    scratch_write(context, m, symbols, SCRATCH_CUBE_LENGTH,
	    cube_bits + 4) &&
	    run_for(context, m, WARM_UP_NS, "the warm-up"))
		return (m);
	cm2_machine_destroy(m);
	return (NULL);
}

/* The stepping set: the case's without either skipping fast path. */
static cm2_fastpath_set_t
stepping_set(cm2_fastpath_set_t set)
{
	return (cm2_fastpath_set_without(cm2_fastpath_set_without(set,
	    CM2_FASTPATH_SEQ_IDLE_SKIP), CM2_FASTPATH_SEQ_ACTIVE_SKIP));
}

/*
 * Every light of array at its cycle into out[], of chips entries;
 * false, with a check failed, when the view or the reading fails.
 */
static bool
read_lights(test_context_t *context, cm2_array_t *array, uint32_t chips,
    cm2_light_reading_t *out)
{
	cm2_array_view_t view;
	cm2_error_t error;

	cm2_error_clear(&error);
	return (TEST_REQUIRE_STATUS(context, cm2_array_observe(array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error) &&
	    TEST_REQUIRE_STATUS(context, cm2_array_read_lights(&view, 0, chips,
	    out, &error), CM2_OK, &error));
}

/* Whether two readings of chips lights agree in every latch and total. */
static bool
lights_equal(const cm2_light_reading_t *a, const cm2_light_reading_t *b,
    uint32_t chips)
{
	for (uint32_t c = 0; c < chips; c++) {
		if (a[c].lit != b[c].lit || a[c].lit_cycles != b[c].lit_cycles)
			return (false);
	}
	return (true);
}

/* Whether any of chips lights is lit or has been. */
static bool
any_light(const cm2_light_reading_t *readings, uint32_t chips)
{
	for (uint32_t c = 0; c < chips; c++) {
		if (readings[c].lit || readings[c].lit_cycles != 0)
			return (true);
	}
	return (false);
}

/* A rig of one core, 65,536 bits a processor, under fastpaths. */
static bool
rig_open(test_context_t *context, seq_loops_run_t *run,
    cm2_fastpath_set_t fastpaths)
{
	seq_rig_params_t params = {
		.fastpaths = fastpaths,
		.cores = 1,
		.microcycles = CM2_BUDGET_UNLIMITED,
		.memory_bits = SCAN_MEMORY_BITS,
	};
	cm2_error_t error = { 0 };

	return (TEST_REQUIRE_STATUS(context, seq_loops_open(run, &params,
	    &error), CM2_OK, &error));
}

/* Restore the booted sequencer's saved state into run's fresh rig. */
static void
rig_take(seq_loops_run_t *run, const cm2_machine_t *booted)
{
	run->rig.form = seq_form_take(machine_seq(booted));
	(void)seq_rig_restore_close(&run->rig);
}

/*
 * Advance both rigs to limit_tick and require the same end and the same
 * lights, none of them lit, and with compare_state the same machine,
 * whose array walk reads all 64 chips' 65,536 rows. Returns whether they
 * agree.
 */
static bool
rigs_advance(test_context_t *context, seq_loops_run_t *skipping,
    seq_loops_run_t *stepping, uint64_t limit_tick, bool compare_state)
{
	cm2_light_reading_t lights_a[SEQ_RIG_SECTION_CHIPS];
	cm2_light_reading_t lights_b[SEQ_RIG_SECTION_CHIPS];
	cm2_error_t error_a = { 0 }, error_b = { 0 };
	seq_rig_end_t end_a, end_b;
	const char *differs;

	if (!TEST_REQUIRE_STATUS(context, seq_loops_advance(skipping,
	    limit_tick, &end_a, &error_a), CM2_OK, &error_a) ||
	    !TEST_REQUIRE_STATUS(context, seq_loops_advance(stepping,
	    limit_tick, &end_b, &error_b), CM2_OK, &error_b))
		return (false);
	differs = compare_state ? seq_loops_differ(skipping, stepping) :
	    NULL;
	if (!TEST_REQUIRE(context, end_a == end_b && differs == NULL,
	    "the scan, at tick %llu: the runs end %d and %d; they differ in "
	    "%s", (unsigned long long)limit_tick, (int)end_a, (int)end_b,
	    differs != NULL ? differs : "nothing"))
		return (false);
	if (!read_lights(context, skipping->rig.array, SEQ_RIG_SECTION_CHIPS,
	    lights_a) ||
	    !read_lights(context, stepping->rig.array, SEQ_RIG_SECTION_CHIPS,
	    lights_b))
		return (false);
	return (TEST_REQUIRE(context, lights_equal(lights_a, lights_b,
	    SEQ_RIG_SECTION_CHIPS) && !any_light(lights_a,
	    SEQ_RIG_SECTION_CHIPS), "the scan, at tick %llu: the lights "
	    "differ or one has lit", (unsigned long long)limit_tick));
}

/*
 * The scan on a pair of rigs, from the booted machine's sequencer: the
 * lights compared after every COMPARE_MS of SCAN_MS modeled ms, the
 * machines at the end, then the skip results. Every applied period is a pass over a zero row from 0x600 up,
 * since the warm-up leaves the address there and 50 ms of passes stay
 * below the memory limit, so each applied period is 25 slots with 8
 * computed; register 39 advances by one a pass, so by the slots run over
 * 25, give or take the pass a limit cuts.
 */
static void
test_scan_rig(test_context_t *context)
{
	const char *directory = runtime_directory();
	seq_loops_run_t skipping, stepping;
	const seq_loops_tally_t *tally;
	cm2_symbols_t *symbols;
	cm2_machine_t *booted;
	uint64_t slots, passes;
	uint32_t first, last;

	if (directory == NULL ||
	    !cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_SEQ_ACTIVE_SKIP))
		return;
	symbols = load_symbols(context, directory);
	if (symbols == NULL)
		return;
	booted = scan_machine(context, directory, symbols,
	    cm2_fastpath_set_default());
	cm2_symbols_free(symbols);
	if (booted == NULL)
		return;
	if (!rig_open(context, &skipping, context->fastpaths)) {
		cm2_machine_destroy(booted);
		return;
	}
	if (!rig_open(context, &stepping, stepping_set(context->fastpaths))) {
		seq_loops_close(&skipping);
		cm2_machine_destroy(booted);
		return;
	}
	rig_take(&skipping, booted);
	rig_take(&stepping, booted);
	cm2_machine_destroy(booted);

	first = seq_core(skipping.rig.seq, 0)->reg[ADDRESS_REGISTER];
	for (uint64_t ms = COMPARE_MS; ms <= SCAN_MS; ms += COMPARE_MS) {
		if (!rigs_advance(context, &skipping, &stepping,
		    ms * TICKS_PER_MS, ms == SCAN_MS))
			goto out;
	}
	tally = &skipping.tally;
	last = seq_core(skipping.rig.seq, 0)->reg[ADDRESS_REGISTER];
	slots = tally->slots + tally->skipped_slots;
	passes = last - first;
	TEST_CHECK(context, tally->active_periods > 0 &&
	    tally->active_periods == tally->periods &&
	    tally->skipped_slots == PASS_SLOTS * tally->active_periods &&
	    tally->computed == PASS_COMPUTED * tally->active_periods,
	    "every applied period a pass of %u slots, %u computed: %llu "
	    "periods, %llu active, %llu slots skipped, %llu computed",
	    PASS_SLOTS, PASS_COMPUTED, (unsigned long long)tally->periods,
	    (unsigned long long)tally->active_periods,
	    (unsigned long long)tally->skipped_slots,
	    (unsigned long long)tally->computed);
	TEST_CHECK(context, passes >= slots / PASS_SLOTS - 1 &&
	    passes <= slots / PASS_SLOTS + 1 &&
	    tally->active_periods < passes, "register %u advanced by one a "
	    "pass: by %llu over %llu slots, %llu periods skipped",
	    ADDRESS_REGISTER, (unsigned long long)passes,
	    (unsigned long long)slots,
	    (unsigned long long)tally->active_periods);
	TEST_CHECK(context, tally->skipped_slots > 9 * tally->slots,
	    "the scan is mostly skipped: %llu slots stepped, %llu skipped",
	    (unsigned long long)tally->slots,
	    (unsigned long long)tally->skipped_slots);
out:
	seq_loops_close(&skipping);
	seq_loops_close(&stepping);
}

/* How the machines are compared after a yield. */
typedef enum machine_compare {
	COMPARE_LIGHTS,		/* time, microcycles and lights */
	COMPARE_STATE,		/* and the state digest without memory */
	COMPARE_MEMORY		/* and the state digest with memory */
} machine_compare_t;

/*
 * Compare the two machines after a yield: the time, the microcycles and
 * the lights, and as compare says the state digest. Returns whether they
 * agree.
 */
static bool
machines_agree(test_context_t *context, cm2_machine_t *a, cm2_machine_t *b,
    machine_compare_t compare, uint64_t elapsed_ns)
{
	static cm2_light_reading_t lights_a[SCAN_PROCESSORS / 16];
	static cm2_light_reading_t lights_b[SCAN_PROCESSORS / 16];
	bool with_memory = compare == COMPARE_MEMORY;
	uint64_t digest_a = 0, digest_b = 0;
	cm2_error_t error;

	cm2_error_clear(&error);
	if (compare != COMPARE_LIGHTS &&
	    (!TEST_REQUIRE_STATUS(context, machine_state_digest(a, with_memory,
	    &digest_a, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, machine_state_digest(b, with_memory,
	    &digest_b, &error), CM2_OK, &error)))
		return (false);
	if (!TEST_REQUIRE(context, cm2_machine_now_ns(a) ==
	    cm2_machine_now_ns(b) && machine_microcycles(a) ==
	    machine_microcycles(b) && digest_a == digest_b, "the scan's "
	    "machines after %llu ns: times %llu and %llu, microcycles %llu "
	    "and %llu, digests %s", (unsigned long long)elapsed_ns,
	    (unsigned long long)cm2_machine_now_ns(a),
	    (unsigned long long)cm2_machine_now_ns(b),
	    (unsigned long long)machine_microcycles(a),
	    (unsigned long long)machine_microcycles(b),
	    digest_a == digest_b ? "equal" : "differ"))
		return (false);
	if (!read_lights(context, machine_array(a), CM2_NITEMS(lights_a),
	    lights_a) ||
	    !read_lights(context, machine_array(b), CM2_NITEMS(lights_b),
	    lights_b))
		return (false);
	return (TEST_REQUIRE(context, lights_equal(lights_a, lights_b,
	    CM2_NITEMS(lights_a)), "the scan's machines after %llu ns: the "
	    "lights differ", (unsigned long long)elapsed_ns));
}

/*
 * The scan on two machines, one with the case's fast paths, one stepping
 * every slot, compared after every modeled millisecond, their digests
 * after every COMPARE_MS and, with memory, at the end; the skipping
 * machine must have applied active periods. Only in the sets where
 * active skipping applies to the scan at a cost the suite affords: with
 * the packed array, since the scalar engine steps the 8,192 processors'
 * slots about a hundred times slower, and with sprint-lazy, without
 * which SPRINT acts in every bundle, a modeled part's use that the
 * array's audit refuses, so the scan is stepped.
 */
static void
test_scan_machine(test_context_t *context)
{
	const char *directory = runtime_directory();
	cm2_machine_t *skipping, *stepping;
	cm2_symbols_t *symbols;
	uint64_t active_before;

	if (directory == NULL ||
	    !cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_SEQ_ACTIVE_SKIP) ||
	    !cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_ARRAY_PACKED) ||
	    !cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_SPRINT_LAZY))
		return;
	symbols = load_symbols(context, directory);
	if (symbols == NULL)
		return;
	skipping = scan_machine(context, directory, symbols,
	    context->fastpaths);
	stepping = skipping == NULL ? NULL : scan_machine(context, directory,
	    symbols, stepping_set(context->fastpaths));
	cm2_symbols_free(symbols);
	if (stepping == NULL)
		goto out;
	if (!machines_agree(context, skipping, stepping, COMPARE_STATE, 0))
		goto out;
	active_before = machine_active_periods_skipped(skipping);
	for (uint64_t t = YIELD_NS; t <= SCAN_NS; t += YIELD_NS) {
		machine_compare_t compare = t == SCAN_NS ? COMPARE_MEMORY :
		    t % (COMPARE_MS * YIELD_NS) == 0 ? COMPARE_STATE :
		    COMPARE_LIGHTS;

		if (!run_for(context, skipping, YIELD_NS, "the skipping run") ||
		    !run_for(context, stepping, YIELD_NS, "the stepping run") ||
		    !machines_agree(context, skipping, stepping, compare, t))
			goto out;
	}
	TEST_CHECK(context, machine_active_periods_skipped(skipping) >
	    active_before && machine_active_periods_skipped(stepping) == 0,
	    "the skipping machine applied %llu active periods, the stepping "
	    "one %llu",
	    (unsigned long long)(machine_active_periods_skipped(skipping) -
	    active_before),
	    (unsigned long long)machine_active_periods_skipped(stepping));
out:
	if (stepping != NULL)
		cm2_machine_destroy(stepping);
	if (skipping != NULL)
		cm2_machine_destroy(skipping);
}

static const test_case_t cases[] = {
	TEST_CASE(test_scan_rig),
	TEST_CASE(test_scan_machine),
};

int
main(void)
{
	return (test_main("seq_scan", cases, CM2_NITEMS(cases)));
}

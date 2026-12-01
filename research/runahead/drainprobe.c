/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Scratch probe for the run-ahead queue, outside the build and make
 * check: how often host accesses drain the array's bundle queue, by
 * which access. It builds against a build directory's library and the
 * tree's internal headers, from the tree's root:
 *
 *	cc -std=c17 -O2 -g -Wall -Wextra -Iinclude -Isrc \
 *	    -o /tmp/drainprobe research/runahead/drainprobe.c \
 *	    build/default/libcm2.a build/default/libsoftfloat.a
 *	/tmp/drainprobe [-g 1|2|4] [-t turns] image.cs
 *
 * To count another recorder, compile that variant of src/array/array.c
 * with the Makefile's flags into an object and name the object before
 * the library: the linker then takes every array function from it.
 *
 * The machine is cm2-bench's booted one (tools/cm2-bench.c): 8,192
 * processors on one sequencer, or with -g 2 or -g 4 a gang of 32,768 or
 * 65,536, booted from the image with the native loader and trapped into
 * the copy loop of IF-TO-OF-FOREVER, run with every fast path but
 * seq-idle-skip, so run-ahead is on and every slot issues a bundle.
 * Each of -t host turns (200 by default) pops every word the output
 * FIFO holds, pushes 256 words when the input FIFO is empty, makes the
 * variant's extra access, and then runs 100 us of modeled time, as
 * cm2-bench's seq-runahead-depth does. The variants:
 *
 *	baseline	nothing more
 *	hstat		one HSTAT read per turn
 *	ucsr0		one UCSR0 read per turn
 *	irq-enable	the CSR written once, before the turns, with the
 *			driver's set-up word and the access-error enable,
 *			so every reply's interrupt collection reads an
 *			enabled condition; no access error ever latches
 *
 * For each variant it prints the bundles the array executed in the
 * turns, the drains of its queue that executed at least one, and the
 * bundles per drain, from the array's drains and cycle counters read
 * before and after the turns. Counts, not times: they do not depend on
 * the host's load.
 */

#include <err.h>
#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/array.h>
#include <cm2/budget.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/machine.h>

#include "core/machine_impl.h"

#define SETTLE_NS	UINT64_C(1000000)
#define CHUNK_NS	UINT64_C(100000)
#define COPY_WORDS	256u

#define CSR_OFFSET	UINT32_C(0x0000)
#define HSTAT_OFFSET	UINT32_C(0x0c00)
#define UCSR0_OFFSET	UINT32_C(0x1800)
#define FIFO_OFFSET	UINT32_C(0x4000)

/* The driver's set-up word (sys/cmreg.h), and the access-error enable. */
#define CSR_SETUP	UINT32_C(0x001a00b2)
#define CSR_ENABLE_ACCESS UINT32_C(0x00001000)

/* cm2-bench's trap into the copy loop: halt, then RUN with trap 6. */
#define UCSR0_TRAP_HALT	UINT32_C(0x1c4)
#define UCSR0_TRAP_6	(UINT32_C(6) << 10 | UINT32_C(0x1c1))

typedef enum variant {
	VARIANT_BASELINE,
	VARIANT_HSTAT,
	VARIANT_UCSR0,
	VARIANT_IRQ_ENABLE,
	VARIANT_COUNT
} variant_t;

static const char *const variant_names[VARIANT_COUNT] = {
	[VARIANT_BASELINE] = "baseline",
	[VARIANT_HSTAT] = "hstat",
	[VARIANT_UCSR0] = "ucsr0",
	[VARIANT_IRQ_ENABLE] = "irq-enable",
};

static void	check_ran(const cm2_machine_t *m, const char *what,
		    cm2_status_t status, cm2_machine_run_t run,
		    const cm2_error_t *error);
static cm2_machine_t *open_machine(const char *image, uint32_t sequencers);
static uint32_t	parse_count(const char *text, unsigned long max);
static void	read_counters(cm2_machine_t *m, uint64_t *drains,
		    uint64_t *cycles);
static uint32_t	reg_access(cm2_machine_t *m, const char *what, bool write,
		    uint32_t offset, uint32_t value);
static void	run_variant(const char *image, uint32_t sequencers,
		    uint32_t turns, variant_t variant);
static void	turn(cm2_machine_t *m, variant_t variant,
		    uint32_t *next_word);
static void	usage(void) CM2_NORETURN;

int
main(int argc, char *argv[])
{
	uint32_t sequencers = 1, turns = 200;
	int option;

	while ((option = getopt(argc, argv, "g:t:")) != -1) {
		switch (option) {
		case 'g':
			sequencers = parse_count(optarg, 4);
			break;
		case 't':
			turns = parse_count(optarg, UINT32_MAX);
			break;
		default:
			usage();
		}
	}
	argc -= optind;
	argv += optind;
	if (argc != 1 || (sequencers != 1 && sequencers != 2 &&
	    sequencers != 4) || turns == 0)
		usage();

	printf("# %u sequencer%s, %u turns of %" PRIu64 " ns\n", sequencers,
	    sequencers == 1 ? "" : "s", turns, CHUNK_NS);
	printf("# %-12s %14s %14s %14s\n", "variant", "bundles", "drains",
	    "bundles/drain");
	for (int v = 0; v < VARIANT_COUNT; v++)
		run_variant(argv[0], sequencers, turns, (variant_t)v);
	return (0);
}

static void
usage(void)
{
	errx(1, "usage: drainprobe [-g 1|2|4] [-t turns] image.cs");
}

/*
 * A decimal count from 0 to max, the whole argument: no sign, no
 * trailing characters, no overflow.
 */
static uint32_t
parse_count(const char *text, unsigned long max)
{
	unsigned long value;
	char *end;

	if (text[0] < '0' || text[0] > '9')
		usage();
	errno = 0;
	value = strtoul(text, &end, 10);
	if (errno != 0 || *end != '\0' || value > max)
		usage();
	return ((uint32_t)value);
}

/*
 * One variant on a fresh machine: the counters across its turns. The
 * words the host pushes start again from the first in every variant.
 */
static void
run_variant(const char *image, uint32_t sequencers, uint32_t turns,
    variant_t variant)
{
	uint64_t drains_before, cycles_before, drains, cycles;
	uint32_t next_word = 0;
	cm2_machine_t *m;

	m = open_machine(image, sequencers);
	if (variant == VARIANT_IRQ_ENABLE)
		(void)reg_access(m, "the CSR write", true, CSR_OFFSET,
		    CSR_SETUP | CSR_ENABLE_ACCESS);
	read_counters(m, &drains_before, &cycles_before);
	for (uint32_t t = 0; t < turns; t++)
		turn(m, variant, &next_word);
	read_counters(m, &drains, &cycles);
	drains -= drains_before;
	cycles -= cycles_before;
	printf("%-14s %14" PRIu64 " %14" PRIu64 " %14.1f\n",
	    variant_names[variant], cycles, drains,
	    drains == 0 ? 0.0 : (double)cycles / (double)drains);
	cm2_machine_destroy(m);
}

/*
 * The host's turn: pop what the copy loop answered, feed it when its
 * input FIFO is empty, make the variant's access, then run a chunk.
 * *next_word counts the words pushed so far, which number the next.
 */
static void
turn(cm2_machine_t *m, variant_t variant, uint32_t *next_word)
{
	cm2_machine_run_t run;
	cm2_status_t status;
	cm2_error_t error;
	uint64_t count = 0;

	for (;;) {
		cm2_error_clear(&error);
		status = cm2_machine_seq_read(m, 0, "ofifo-count", 0, &count,
		    &error);
		if (status != CM2_OK)
			errx(1, "ofifo-count: %s: %s", cm2_status_name(status),
			    error.message);
		if (count == 0)
			break;
		(void)reg_access(m, "a pop", false, FIFO_OFFSET, 0);
	}
	cm2_error_clear(&error);
	status = cm2_machine_seq_read(m, 0, "ififo-count", 0, &count, &error);
	if (status != CM2_OK)
		errx(1, "ififo-count: %s: %s", cm2_status_name(status),
		    error.message);
	if (count == 0) {
		for (uint32_t i = 0; i < COPY_WORDS; i++)
			(void)reg_access(m, "a push", true, FIFO_OFFSET,
			    0x9e3779b9u * ++*next_word);
	}

	switch (variant) {
	case VARIANT_HSTAT:
		(void)reg_access(m, "the HSTAT read", false, HSTAT_OFFSET, 0);
		break;
	case VARIANT_UCSR0:
		(void)reg_access(m, "the UCSR0 read", false, UCSR0_OFFSET, 0);
		break;
	case VARIANT_BASELINE:
	case VARIANT_IRQ_ENABLE:
	case VARIANT_COUNT:
		break;
	}

	cm2_error_clear(&error);
	run = CM2_MACHINE_STOPPED;
	status = cm2_machine_run(m, CHUNK_NS, &run, &error);
	check_ran(m, "a turn's run", status, run, &error);
}

/*
 * cm2-bench's booted machine: the partition of the full-system
 * configuration with that many sequencers, no FPU, unlimited budget,
 * every fast path but idle skipping; booted, settled and trapped into
 * the copy loop.
 */
static cm2_machine_t *
open_machine(const char *image, uint32_t sequencers)
{
	cm2_boot_options_t options = { .image_path = image };
	cm2_machine_params_t params;
	cm2_seq_identity_t identity;
	cm2_machine_run_t run;
	cm2_config_t config;
	cm2_status_t status;
	cm2_machine_t *m;
	cm2_error_t error;

	bzero(&config, sizeof(config));
	config.model = CM2_MODEL_CM2;
	config.clock_hz = 7000000;
	config.processors = sequencers == 1 ? 8192 : 16384 * sequencers;
	config.sequencers = sequencers;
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
	params.fastpaths = cm2_fastpath_set_without(
	    cm2_fastpath_set_default(), CM2_FASTPATH_SEQ_IDLE_SKIP);

	cm2_error_clear(&error);
	status = cm2_machine_create(&config, &params, &m, &error);
	if (status != CM2_OK)
		errx(1, "create: %s: %s", cm2_status_name(status),
		    error.message);
	/*
	 * The machine is not strict, and a boot without strict fails when
	 * the machine stops, so a boot that returns CM2_OK has not stopped.
	 */
	status = cm2_machine_boot(m, &options, &identity, &error);
	if (status != CM2_OK)
		errx(1, "boot: %s: %s", cm2_status_name(status), error.message);
	run = CM2_MACHINE_STOPPED;
	status = cm2_machine_run(m, SETTLE_NS, &run, &error);
	check_ran(m, "settling after the boot", status, run, &error);
	(void)reg_access(m, "the trap's halt", true, UCSR0_OFFSET,
	    UCSR0_TRAP_HALT);
	(void)reg_access(m, "the trap's run", true, UCSR0_OFFSET,
	    UCSR0_TRAP_6);
	return (m);
}

/*
 * Exit unless a call that runs the machine returned CM2_OK and reached
 * what it was asked for. A modeled stop returns CM2_OK and fills no
 * error, so the machine's stop record names it.
 */
static void
check_ran(const cm2_machine_t *m, const char *what, cm2_status_t status,
    cm2_machine_run_t run, const cm2_error_t *error)
{
	cm2_machine_stop_t stop;
	cm2_error_t stop_error;

	if (status != CM2_OK)
		errx(1, "%s: %s: %s", what, cm2_status_name(status),
		    error->message);
	if (run == CM2_MACHINE_REACHED)
		return;
	cm2_error_clear(&stop_error);
	if (cm2_machine_stop(m, &stop, &stop_error) != CM2_OK)
		errx(1, "%s: the run stopped, and its stop record cannot be "
		    "read: %s", what, stop_error.message);
	errx(1, "%s: the run stopped at cycle %" PRIu64 ", code 0x%08" PRIx32
	    ": %s", what, stop.cycle, cm2_machine_stop_code(&stop),
	    stop.explanation.message);
}

/*
 * One register access of unit 0, which must run to its reply and
 * complete with FE_OK; the word a read returns.
 */
static uint32_t
reg_access(cm2_machine_t *m, const char *what, bool write, uint32_t offset,
    uint32_t value)
{
	cm2_machine_reply_t reply;
	cm2_error_t error;
	cm2_status_t status;

	bzero(&reply, sizeof(reply));
	reply.run = CM2_MACHINE_STOPPED;
	cm2_error_clear(&error);
	if (write)
		status = cm2_machine_write(m, 0, offset, value, &reply,
		    &error);
	else
		status = cm2_machine_read(m, 0, offset, &reply, &error);
	check_ran(m, what, status, reply.run, &error);
	if (reply.bus != CM2_MACHINE_BUS_OK)
		errx(1, "%s: the access to 0x%04" PRIx32 " ended with %s", what,
		    offset, reply.bus == CM2_MACHINE_BUS_BERR ? "a bus error" :
		    "a bus timeout");
	return (reply.value);
}

/*
 * The array's drains and cycle counters through one fresh view, whose
 * observation adds at most one drain.
 */
static void
read_counters(cm2_machine_t *m, uint64_t *drains, uint64_t *cycles)
{
	cm2_array_item_t item = { .kind = CM2_ARRAY_ITEM_COUNTER };
	cm2_array_view_t view;
	cm2_error_t error;

	cm2_error_clear(&error);
	if (machine_array_view(m, &view, &error) != CM2_OK)
		errx(1, "view: %s", error.message);
	item.field = CM2_ARRAY_COUNTER_DRAINS;
	if (cm2_array_read(&view, &item, drains, &error) != CM2_OK)
		errx(1, "drains: %s", error.message);
	item.field = CM2_ARRAY_COUNTER_CYCLE;
	if (cm2_array_read(&view, &item, cycles, &error) != CM2_OK)
		errx(1, "cycles: %s", error.message);
}

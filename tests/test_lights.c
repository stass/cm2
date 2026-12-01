/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The front-panel lights in the array, under each fast-path set:
 * - decode: the lights act exactly under ENC-FLD-A code 2, with an
 *   action that loads the lights and declares nothing else;
 * - the readings of what a strobe latches, named by the manual's labels
 *   (manual 11.4), in test programs that run on both engines;
 * - a ROUTE strobe, with the router's message-present terms set in its
 *   state;
 * - a worked example of three strobes and two reads, through the items
 *   and through cm2_array_read_lights();
 * - restore: refusals, order, the strobe cycle of every block, and reads
 *   of inconsistent restored states;
 * - the integral oracle: random strobes and idle runs against a
 *   simulation that steps every cycle and shares no code with lights.c;
 * - the sense-output property: a random stream with LATCH-LED removed
 *   runs alike but for the lights, which no result reads;
 * - both of the packed engine's steps: the test programs run again
 *   without array-chips-alone, random streams leave the same lights,
 *   state and record on the one-pass step as bus by bus, and the
 *   chips-alone counter shows which step ran a strobing STORE.
 * The expected values are worked out here, not taken from lights.c.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/testprog.h>

#include "array/array_impl.h"
#include "array/array_tables.h"
#include "array/array_types.h"
#include "array/generator.h"
#include "net/net.h"
#include "net/router_impl.h"

#include "harness.h"

#define HEADER		"cm2-array-test 1\n"
#define MACHINE_32	HEADER						\
	"machine processors 32 memory-bits 64 chip beta\n"
#define MACHINE_2X1024	HEADER						\
	"machine processors 2048 memory-bits 64 sections 2 chip beta\n"

/* The largest lit-cycle total and strobe cycle, 2^63 - 1. */
#define LIT_MAX		(CM2_ARRAY_CYCLE_LIMIT - 1)

/* FLAGW 7 writes no flag (program_syntax.c, flag "zero"). */
#define FLAGW_NONE	7

/* --- Test programs ------------------------------------------------- */

typedef struct program_site {
	test_context_t	*context;
	const char	*file;
	int		 line;
} program_site_t;

static void
report_failure(void *self, uint32_t line, const char *message)
{
	program_site_t *site = self;

	test_fail(site->context, site->file, site->line, "program line %u: %s",
	    line, message);
}

/* Whether a fast-path set runs the packed engine's one-pass step. */
static bool
one_pass_runs(cm2_fastpath_set_t fastpaths)
{
	return (cm2_fastpath_enabled(fastpaths, CM2_FASTPATH_ARRAY_PACKED) &&
	    cm2_fastpath_enabled(fastpaths, CM2_FASTPATH_ARRAY_CHIPS_ALONE));
}

/*
 * Parse and run a program on the reference engine and differentially,
 * under the harness's fast-path set and, where that set runs the
 * one-pass step, again without array-chips-alone, so that a bundle the
 * one-pass step takes runs once on it and once bus by bus; every
 * expectation must hold in every run.
 */
static void
run_program(test_context_t *context, const char *file, int line,
    const char *text)
{
	program_site_t site = { context, file, line };
	cm2_fastpath_set_t sets[2];
	const char *labels[2];
	cm2_testprog_options_t options;
	cm2_testprog_result_t result;
	cm2_testprog_t *program;
	cm2_error_t error;
	uint32_t error_line;
	int runs = 1;

	if (cm2_testprog_parse(text, strlen(text), &program, &error_line,
	    &error) != CM2_OK) {
		test_fail(context, file, line, "program line %u does not "
		    "parse: %s", error_line, error.message);
		return;
	}
	sets[0] = context->fastpaths;
	labels[0] = context->fastpath_label;
	if (one_pass_runs(context->fastpaths)) {
		sets[1] = cm2_fastpath_set_without(context->fastpaths,
		    CM2_FASTPATH_ARRAY_CHIPS_ALONE);
		labels[1] = "without array-chips-alone";
		runs = 2;
	}
	for (int r = 0; r < runs; r++) {
		bzero(&options, sizeof(options));
		options.fastpaths = sets[r];
		options.fastpath_label = labels[r];
		options.differential = true;
		options.report = report_failure;
		options.report_self = &site;
		bzero(&result, sizeof(result));
		(void)test_check_status(context, file, line,
		    cm2_testprog_run(program, &options, &result, &error),
		    CM2_OK, &error);
		if (result.expectations == 0)
			test_fail(context, file, line, "the program checked "
			    "nothing");
	}
	cm2_testprog_free(program);
}

#define RUN(context, text)						\
	run_program((context), __FILE__, __LINE__, (text))

/* --- Machines and bundles ------------------------------------------ */

static bool
open_machine_with(test_context_t *context, array_gen_machine_t *machine,
    uint32_t processors, uint32_t sections, cm2_fastpath_set_t fastpaths)
{
	array_gen_shape_t shape = {
		.processors = processors, .memory_bits = 64,
		.sections = sections, .chip_kind = CM2_CHIP_BETA,
	};
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, array_gen_machine_create(machine,
	    &shape, fastpaths, &error), CM2_OK, &error));
}

static bool
open_machine(test_context_t *context, array_gen_machine_t *machine,
    uint32_t processors, uint32_t sections)
{
	return (open_machine_with(context, machine, processors, sections,
	    context->fastpaths));
}

/*
 * A bundle clocking the sections of clocked, each with op and instr; the
 * sections of strobing also with LATCH-LED in ENC-FLD-A.
 */
static cm2_bundle_t
bundle_of(uint8_t clocked, uint8_t op, uint16_t instr, uint8_t strobing)
{
	cm2_bundle_t bundle;

	bzero(&bundle, sizeof(bundle));
	bundle.clocked = clocked;
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++) {
		if ((clocked & (1U << s)) == 0)
			continue;
		bundle.section[s].fields.cm_op = op;
		bundle.section[s].fields.instr = instr;
		if ((strobing & (1U << s)) != 0)
			bundle.section[s].fields.enc_a = ENC_A_LATCH_LED;
	}
	cm2_bundle_set_one_group(&bundle);
	return (bundle);
}

/* A STORE that writes no flag and no memory. */
static uint16_t
quiet_store(void)
{
	return (instr_put(0, INSTR_STORE_FLAGW, FLAGW_NONE));
}

static bool
issue(test_context_t *context, array_gen_machine_t *machine,
    const cm2_bundle_t *bundle)
{
	cm2_array_issued_t issued;
	cm2_array_view_t view;
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, cm2_array_issue(machine->array,
	    bundle, &issued, &error), CM2_OK, &error) &&
	    TEST_REQUIRE_STATUS(context, cm2_array_observe(machine->array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error));
}

/* Issue count NOPs clocking every section, through cm2_array_repeat(). */
static bool
idle_run(test_context_t *context, array_gen_machine_t *machine,
    uint8_t clocked, uint64_t count)
{
	cm2_bundle_t nop = bundle_of(clocked, ARRAY_OP_NOP, 0, 0);
	cm2_array_issued_t issued;
	cm2_array_view_t view;
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, cm2_array_repeat(machine->array,
	    &nop, 1, count, &issued, &error), CM2_OK, &error) &&
	    TEST_REQUIRE_STATUS(context, cm2_array_observe(machine->array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error));
}

static cm2_status_t
restore(array_gen_machine_t *machine, cm2_array_item_kind_t kind,
    uint32_t field, uint32_t index, uint64_t value, cm2_error_t *error)
{
	cm2_array_item_t item = { .kind = kind, .field = field };

	if (kind == CM2_ARRAY_ITEM_SECTION)
		item.section = index;
	else
		item.chip = index;
	return (cm2_array_restore(machine->array, &item, value, error));
}

static bool
restore_ok(test_context_t *context, array_gen_machine_t *machine,
    cm2_array_item_kind_t kind, uint32_t field, uint32_t index,
    uint64_t value)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, restore(machine, kind, field,
	    index, value, &error), CM2_OK, &error));
}

/* An element through the observation read; UINT64_MAX if it fails. */
static uint64_t
observe_item(array_gen_machine_t *machine, cm2_array_item_kind_t kind,
    uint32_t field, uint32_t index)
{
	cm2_array_item_t item = { .kind = kind, .field = field };
	cm2_array_view_t view;
	uint64_t value = UINT64_MAX;

	if (kind == CM2_ARRAY_ITEM_SECTION)
		item.section = index;
	else
		item.chip = index;
	if (cm2_array_observe(machine->array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK || cm2_array_read_observation(&view, &item,
	    &value, NULL) != CM2_OK)
		return (UINT64_MAX);
	return (value);
}

/* One light at the present cycle; lit_cycles UINT64_MAX if it fails. */
static cm2_light_reading_t
light(array_gen_machine_t *machine, uint32_t chip)
{
	cm2_light_reading_t reading = { .lit_cycles = UINT64_MAX };
	cm2_array_view_t view;

	if (cm2_array_observe(machine->array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK || cm2_array_read_lights(&view, chip, 1,
	    &reading, NULL) != CM2_OK)
		reading.lit_cycles = UINT64_MAX;
	return (reading);
}

static uint64_t
cycle_now(array_gen_machine_t *machine)
{
	cm2_array_view_t view;

	if (cm2_array_observe(machine->array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK)
		return (UINT64_MAX);
	return (view.cycle);
}

/* --- Decode -------------------------------------------------------- */

/*
 * The lights act exactly when enc_a is 2, for all 16 codes, in a STORE
 * and in a NOP; their action loads the lights and declares no bus, no
 * stop, no error and no part, node-local, so a strobing cycle can run on
 * the parallel path and never stops for the lights' sake. A NOP record
 * with LATCH-LED is not idle, one without it is.
 */
static void
test_decode(test_context_t *context)
{
	static const uint8_t ops[] = { ARRAY_OP_STORE, ARRAY_OP_NOP };
	array_gen_machine_t machine;

	if (!open_machine(context, &machine, 32, 1))
		return;
	for (size_t o = 0; o < CM2_NITEMS(ops); o++) {
		for (uint8_t code = 0; code < 16; code++) {
			cm2_cycle_fields_t fields;
			array_cycle_t cycle;
			array_stop_t stop;
			const array_action_t *lights;

			bzero(&fields, sizeof(fields));
			fields.cm_op = ops[o];
			fields.enc_a = code;
			array_decode(&machine.params, &fields, &cycle, &stop);
			lights = cycle.lights;
			TEST_CHECK(context, (lights != NULL) ==
			    (code == ENC_A_LATCH_LED), "op %u, enc_a %u: "
			    "the lights %s", ops[o], code, lights != NULL ?
			    "act" : "do not act");
			if (lights == NULL)
				continue;
			TEST_CHECK(context, lights->loads_lights &&
			    lights->node_local && lights->drives == 0 &&
			    lights->may_drive == 0 && lights->stops == 0 &&
			    lights->errors == 0 && lights->decode_stop ==
			    ARRAY_STOP_NONE && lights->use ==
			    ARRAY_PART_USE_NONE && lights->value_parts == 0 &&
			    lights->reads == 0 && lights->writes == 0,
			    "op %u: the lights' action declares more than "
			    "loading the lights", ops[o]);
		}
	}
	for (uint8_t code = 0; code < 16; code++) {
		cm2_section_record_t record;

		bzero(&record, sizeof(record));
		record.fields.cm_op = ARRAY_OP_NOP;
		record.fields.enc_a = code;
		if (code != 0 && code != ENC_A_LATCH_LED)
			continue;
		TEST_CHECK(context, cm2_array_record_idle(machine.array,
		    &record) == (code != ENC_A_LATCH_LED), "a NOP with "
		    "enc_a %u is %sidle", code, code == ENC_A_LATCH_LED ?
		    "" : "not ");
	}
	array_gen_machine_destroy(&machine);
}

/* --- The strobe in test programs ----------------------------------- */

/*
 * The readings light-capture (an inference) and light-lit in a STORE
 * (manual 11.4): a strobe in a STORE latches, with Led-Enable set, "lit"
 * for a chip none of whose
 * processors has condition and carry both 1, and "dark" for one where a
 * processor has. LED-CS carries the Global-latch's output gated by
 * Led-Enable [BETA pp. 8, 16, 29; manual 11.4], and a light is lit when
 * every processor of its chip holds 0 [PARIS60 p. 307]. With the carry
 * table all ones, COND decides: chip 1's processor 8 has the context
 * flag. Global-Enable does not gate the light (an inference of
 * light-lit): clear and set give the same latches. The strobe's cycle is
 * its bundle's.
 */
static void
test_store_strobe(test_context_t *context)
{
	static const char *const enables[] = {
		"",
		"init chip chip=0 global-enable=1\n"
		"init chip chip=1 global-enable=1\n",
	};

	for (size_t e = 0; e < CM2_NITEMS(enables); e++) {
		char text[1024];

		(void)snprintf(text, sizeof(text), MACHINE_32
		    "cite BETA pp. 8, 16, 29; PARIS60 p. 307; manual 11.4 "
		    "light-capture, light-lit\n"
		    "%s"
		    "init chip chip=0 led-enable=1\n"
		    "init chip chip=1 led-enable=1\n"
		    "init plane flag1 chip=1 value=0x0100\n"
		    "loadb cond=context\n"
		    "loada aluc=0xff\n"
		    "store flagw=zero enc=latch-led\n"
		    "expect chip chip=0 light-latch=1 light-lit-before=0\n"
		    "expect chip chip=1 light-latch=0 light-lit-before=0\n"
		    "expect machine light-latched-at=2\n", enables[e]);
		RUN(context, text);
	}
}

/*
 * A strobe records nothing: the lights' inputs are observations outside
 * the chips' declared reads, so a strobe adds no inference to the run's
 * record, power-up-zero for a never-written Led-Enable or Global-latch
 * included, and so cannot stop a strict run. A NOP strobe on a fresh
 * machine records nothing; a STORE strobe whose chips never wrote
 * Led-Enable records nothing beyond what the STORE alone records, in
 * strict mode too.
 */
static void
test_strobe_records_nothing(test_context_t *context)
{
	RUN(context, MACHINE_32
	    "nop enc=latch-led\n"
	    "expect machine light-latched-at=0\n"
	    "expect inferences none\n");
	RUN(context, MACHINE_32
	    "strict on\n"
	    "nop enc=latch-led\n"
	    "expect machine light-latched-at=0\n"
	    "expect inferences none\n");
	RUN(context, MACHINE_32
	    "init written all\n"
	    "init written chip led-enable section=0 value=0\n"
	    "init written chip global-latch section=0 value=0\n"
	    "store flagw=zero enc=latch-led\n"
	    "expect machine light-latched-at=0\n"
	    "expect inferences none\n");
	RUN(context, MACHINE_32
	    "strict on\n"
	    "init written all\n"
	    "init written chip led-enable section=0 value=0\n"
	    "init written chip global-latch section=0 value=0\n"
	    "nop\n"
	    "store flagw=zero enc=latch-led\n"
	    "expect machine light-latched-at=1\n"
	    "expect inferences none\n");
}

/*
 * A step that stops discards the strobe it carried: a strict STORE strobe
 * that records power-up-zero for the planes it reads leaves every latch,
 * total and the section's strobe cycle as they were.
 */
static void
test_stopped_strobe_is_discarded(test_context_t *context)
{
	RUN(context, MACHINE_32
	    "strict on\n"
	    "init chip chip=0 led-enable=1 light-latch=1 light-lit-before=7\n"
	    "repeat 4 nop\n"
	    "store flagw=zero enc=latch-led\n"
	    "expect stop strict-inference inference power-up-zero\n"
	    "expect chip chip=0 light-latch=1 light-lit-before=7\n"
	    "expect chip chip=1 light-latch=0 light-lit-before=0\n"
	    "expect machine light-latched-at=0\n");
}

/*
 * The reading light-undriven (manual 11.4, an unknown): with Led-Enable
 * clear the latch takes "dark"; so does a strobe in a LOADA, READ,
 * LOADI, RUG or NOP, whatever Led-Enable. Every latch starts lit.
 */
static void
test_undriven_strobe(test_context_t *context)
{
	static const char *const cycles[] = {
		"loada enc=latch-led\n",
		"read enc=latch-led\n",
		"loadi enc=latch-led\n",
		"rug-r-a reg=flip0 enc=latch-led\n",
		"nop enc=latch-led\n",
	};

	RUN(context, MACHINE_32
	    "cite BETA pp. 8-9, 16, 28-29; manual 11.4 light-undriven\n"
	    "init chip chip=0 light-latch=1\n"
	    "init chip chip=1 light-latch=1 led-enable=1\n"
	    "loadb cond=zero\n"
	    "store flagw=zero enc=latch-led\n"
	    "expect chip chip=0 light-latch=0\n"
	    "expect chip chip=1 light-latch=1\n");
	for (size_t c = 0; c < CM2_NITEMS(cycles); c++) {
		char text[1024];

		(void)snprintf(text, sizeof(text), MACHINE_32
		    "cite BETA pp. 8-9, 16, 28-29; manual 11.4 light-undriven\n"
		    "init chip chip=0 light-latch=1 led-enable=1\n"
		    "init chip chip=1 light-latch=1 led-enable=1\n"
		    "%s"
		    "expect chip chip=0 light-latch=0\n"
		    "expect chip chip=1 light-latch=0\n"
		    "expect machine light-latched-at=0\n", cycles[c]);
		RUN(context, text);
	}
}

/*
 * The reading light-power-up (manual 11.4, an unknown): every latch
 * powers up dark, every total and strobe cycle 0. A bundle without
 * LATCH-LED changes no light; a strobe folds the cycles since the last
 * one under the old latch: lit at cycle 2, dark at cycle 14, 12 cycles
 * lit.
 */
static void
test_power_up_and_fold(test_context_t *context)
{
	RUN(context, MACHINE_32
	    "cite manual 11.4 light-power-up\n"
	    "expect chip chip=0 light-latch=0 light-lit-before=0\n"
	    "expect chip chip=1 light-latch=0 light-lit-before=0\n"
	    "expect machine light-latched-at=0\n"
	    "init chip chip=0 led-enable=1\n"
	    "loadb cond=zero\n"
	    "loada aluc=0xff\n"
	    "store flagw=zero enc=latch-led\n"
	    "expect chip chip=0 light-latch=1 light-lit-before=0\n"
	    "repeat 10 nop\n"
	    "store flagw=zero\n"
	    "expect chip chip=0 light-latch=1 light-lit-before=0\n"
	    "expect machine light-latched-at=2\n"
	    "init chip chip=0 led-enable=0\n"
	    "store flagw=zero enc=latch-led\n"
	    "expect chip chip=0 light-latch=0 light-lit-before=12\n"
	    "expect chip chip=1 light-latch=0 light-lit-before=0\n"
	    "expect machine light-latched-at=14\n");
}

/*
 * The reading light-strobe-section (manual 11.4; the latch per chip an
 * inference): each sequencer's strobe latches its own section's lights
 * [SEQSCH sheets 36, 41; DEF5 pp. 8, 12]. A strobe in section 0's record
 * leaves section 1's latches and strobe cycle alone, and the reverse;
 * so does a strobe in a bundle that clocks section 0 alone.
 */
static void
test_sections_strobe_alone(test_context_t *context)
{
	RUN(context, MACHINE_2X1024
	    "cite SEQSCH sheets 36, 41; DEF5 pp. 8, 12\n"
	    "init chip chip=0 led-enable=1\n"
	    "init chip chip=64 led-enable=1\n"
	    "init chip chip=127 led-enable=1\n"
	    "loadb cond=zero\n"
	    "loada aluc=0xff\n"
	    "store flagw=zero enc.0=latch-led\n"
	    "expect chip chip=0 light-latch=1\n"
	    "expect chip chip=64 light-latch=0\n"
	    "expect machine section=0 light-latched-at=2\n"
	    "expect machine section=1 light-latched-at=0\n"
	    "store flagw=zero enc.1=latch-led\n"
	    "expect chip chip=0 light-latch=1 light-lit-before=0\n"
	    "expect chip chip=64 light-latch=1 light-lit-before=0\n"
	    "expect chip chip=127 light-latch=1\n"
	    "expect machine section=0 light-latched-at=2\n"
	    "expect machine section=1 light-latched-at=3\n"
	    "init chip chip=64 led-enable=0\n"
	    "store flagw=zero enc=latch-led clocked=1\n"
	    "expect chip chip=0 light-latch=1 light-lit-before=2\n"
	    "expect chip chip=64 light-latch=1 light-lit-before=0\n"
	    "expect machine section=0 light-latched-at=4\n"
	    "expect machine section=1 light-latched-at=3\n");
}

/*
 * The reading light-lit in a ROUTE (manual 11.4, an unknown): a light is
 * lit when Led-Enable is set and the OR of its chip's message-present
 * latches is 1 [BETA pp. 9, 29]. The router's state gives chip 1 a
 * message present and chip 0 none. Global-Enable gates only the pin
 * [BETA pp. 16, 28-29], so the lights take the term whatever it says;
 * the inference router-message-present, on which driving the term onto
 * the pin rests, is recorded only where a chip drives its pin.
 */
static void
test_route_strobe(test_context_t *context)
{
	for (int enabled = 0; enabled < 2; enabled++) {
		array_gen_machine_t machine;
		uint16_t instr = 0;
		cm2_bundle_t route;

		if (!open_machine(context, &machine, 32, 1))
			return;
		for (uint32_t chip = 0; chip < 2; chip++) {
			router_live_t *live = &router_current(
			    machine.net.router)->chip[chip].live;

			/* No column valves or merges; the idle cycle 62. */
			for (uint32_t d = 0; d < 12; d++)
				live->dimension[d] = 0x3ff;
			live->last_cycle = 62;
			live->fwd_msgp = chip == 1 ? 1 : 0;
			(void)restore_ok(context, &machine,
			    CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_LED_ENABLE,
			    chip, 1);
			(void)restore_ok(context, &machine,
			    CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_GLOBAL_ENABLE,
			    chip, (uint64_t)enabled);
		}
		instr = instr_put(instr, INSTR_ROUTE_CYCLE, 62);
		instr = instr_put(instr, INSTR_ROUTE_CHECK, 3);
		route = bundle_of(1, ARRAY_OP_ROUTE, instr, 1);
		if (issue(context, &machine, &route)) {
			TEST_CHECK(context, observe_item(&machine,
			    CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_LIGHT_LATCH,
			    0) == 0, "Global-Enable %d: chip 0, with no "
			    "message, is lit", enabled);
			TEST_CHECK(context, observe_item(&machine,
			    CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_LIGHT_LATCH,
			    1) == 1, "Global-Enable %d: chip 1, with a "
			    "message, is dark", enabled);
			TEST_CHECK(context, array_gen_exercised(&machine,
			    CM2_INFERENCE_ROUTER_MESSAGE_PRESENT, NULL) ==
			    (enabled != 0), "Global-Enable %d: "
			    "router-message-present is %srecorded", enabled,
			    enabled != 0 ? "not " : "");
		}
		array_gen_machine_destroy(&machine);
	}
}

/* --- The worked example -------------------------------------------- */

/* A STORE strobing every section of a one-section machine. */
static bool
strobe(test_context_t *context, array_gen_machine_t *machine)
{
	cm2_bundle_t store = bundle_of(1, ARRAY_OP_STORE, quiet_store(), 1);

	return (issue(context, machine, &store));
}

/* Idle NOPs up to cycle target. */
static bool
idle_to(test_context_t *context, array_gen_machine_t *machine,
    uint64_t target)
{
	uint64_t now = cycle_now(machine);

	if (!TEST_REQUIRE(context, now <= target, "at cycle %llu, past %llu",
	    (unsigned long long)now, (unsigned long long)target))
		return (false);
	return (now == target || idle_run(context, machine, 1, target - now));
}

/* Light chip's total and latch at the present cycle, and its items. */
static void
check_light(test_context_t *context, array_gen_machine_t *machine,
    uint32_t chip, uint64_t lit_cycles, bool lit, uint64_t lit_before,
    const char *when)
{
	cm2_light_reading_t reading = light(machine, chip);
	uint64_t before = observe_item(machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_LIGHT_LIT_BEFORE, chip);
	uint64_t latch = observe_item(machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_LIGHT_LATCH, chip);

	TEST_CHECK(context, reading.lit_cycles == lit_cycles &&
	    reading.lit == lit && before == lit_before && latch == lit,
	    "%s: light %c reads %llu cycles, %s, lit-before %llu, latch "
	    "%llu; expected %llu, %s, %llu", when, chip == 0 ? 'A' : 'B',
	    (unsigned long long)reading.lit_cycles, reading.lit ? "lit" :
	    "dark", (unsigned long long)before, (unsigned long long)latch,
	    (unsigned long long)lit_cycles, lit ? "lit" : "dark",
	    (unsigned long long)lit_before);
}

/*
 * A worked example: one section, lights A (chip 0) and B (chip 1),
 * strobes at cycles 100 (A lit, B dark), 160 (A dark, B lit) and 400
 * (both lit), reads at 300 and 600. COND and the carry table are 0, so
 * Led-Enable alone decides each light.
 */
static void
test_worked_example(test_context_t *context)
{
	array_gen_machine_t machine;

	if (!open_machine(context, &machine, 32, 1))
		return;
	check_light(context, &machine, 0, 0, false, 0, "power-up");
	check_light(context, &machine, 1, 0, false, 0, "power-up");

	if (!restore_ok(context, &machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_LED_ENABLE, 0, 1) || !idle_to(context, &machine,
	    100) || !strobe(context, &machine))
		goto out;
	check_light(context, &machine, 0, 1, true, 0, "after cycle 100");
	check_light(context, &machine, 1, 0, false, 0, "after cycle 100");

	if (!restore_ok(context, &machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_LED_ENABLE, 0, 0) || !restore_ok(context,
	    &machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_LED_ENABLE, 1, 1) ||
	    !idle_to(context, &machine, 160) || !strobe(context, &machine))
		goto out;
	TEST_CHECK(context, observe_item(&machine, CM2_ARRAY_ITEM_SECTION,
	    CM2_ARRAY_SECTION_LIGHT_LATCHED_AT, 0) == 160, "the strobe at "
	    "160 left light-latched-at %llu", (unsigned long long)
	    observe_item(&machine, CM2_ARRAY_ITEM_SECTION,
	    CM2_ARRAY_SECTION_LIGHT_LATCHED_AT, 0));

	if (!idle_to(context, &machine, 300))
		goto out;
	check_light(context, &machine, 0, 60, false, 60, "read at 300");
	check_light(context, &machine, 1, 140, true, 0, "read at 300");

	if (!restore_ok(context, &machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_LED_ENABLE, 0, 1) || !idle_to(context, &machine,
	    400) || !strobe(context, &machine))
		goto out;
	check_light(context, &machine, 0, 61, true, 60, "after cycle 400");
	check_light(context, &machine, 1, 241, true, 240, "after cycle 400");

	if (!idle_to(context, &machine, 600))
		goto out;
	check_light(context, &machine, 0, 260, true, 60, "read at 600");
	check_light(context, &machine, 1, 440, true, 240, "read at 600");
out:
	array_gen_machine_destroy(&machine);
}

/* --- Restore ------------------------------------------------------- */

/*
 * Out-of-range values and indices are refused with the element named:
 * light-latch takes 0 or 1, the others values below 2^63.
 */
static void
test_restore_refusals(test_context_t *context)
{
	static const struct {
		cm2_array_item_kind_t	kind;
		uint32_t		field;
		uint32_t		index;
		uint64_t		value;
		const char		*named;
	} refused[] = {
		{ CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_LIGHT_LATCH, 0, 2,
		    "light-latch" },
		{ CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_LIGHT_LIT_BEFORE, 1,
		    CM2_ARRAY_CYCLE_LIMIT, "light-lit-before" },
		{ CM2_ARRAY_ITEM_SECTION, CM2_ARRAY_SECTION_LIGHT_LATCHED_AT,
		    0, CM2_ARRAY_CYCLE_LIMIT, "light-latched-at" },
		{ CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_LIGHT_LATCH, 2, 1,
		    "light-latch" },
		{ CM2_ARRAY_ITEM_SECTION, CM2_ARRAY_SECTION_LIGHT_LATCHED_AT,
		    1, 1, "light-latched-at" },
	};
	array_gen_machine_t machine;
	cm2_error_t error;

	if (!open_machine(context, &machine, 32, 1))
		return;
	for (size_t r = 0; r < CM2_NITEMS(refused); r++) {
		cm2_status_t status = restore(&machine, refused[r].kind,
		    refused[r].field, refused[r].index, refused[r].value,
		    &error);

		TEST_CHECK(context, status == CM2_ERR_INVALID &&
		    strstr(error.message, refused[r].named) != NULL,
		    "%s index %u value 0x%llx: status %d, \"%s\"",
		    refused[r].named, refused[r].index,
		    (unsigned long long)refused[r].value, (int)status,
		    status == CM2_OK ? "" : error.message);
	}
	TEST_CHECK(context, restore(&machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_LIGHT_LIT_BEFORE, 1, LIT_MAX, &error) == CM2_OK &&
	    restore(&machine, CM2_ARRAY_ITEM_SECTION,
	    CM2_ARRAY_SECTION_LIGHT_LATCHED_AT, 0, LIT_MAX, &error) ==
	    CM2_OK, "2^63 - 1 is refused: %s", error.message);
	array_gen_machine_destroy(&machine);
}

/*
 * Each lights element restores alone, whatever the others hold: the three
 * elements of one light restored in each of the six orders give the same
 * state digest and the same reading.
 */
static void
test_restore_any_order(test_context_t *context)
{
	static const uint32_t orders[6][3] = {
		{ 0, 1, 2 }, { 0, 2, 1 }, { 1, 0, 2 },
		{ 1, 2, 0 }, { 2, 0, 1 }, { 2, 1, 0 },
	};
	static const struct {
		cm2_array_item_kind_t	kind;
		uint32_t		field;
		uint32_t		index;
		uint64_t		value;
	} elements[3] = {
		{ CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_LIGHT_LATCH, 1, 1 },
		{ CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_LIGHT_LIT_BEFORE, 1,
		    12345 },
		{ CM2_ARRAY_ITEM_SECTION, CM2_ARRAY_SECTION_LIGHT_LATCHED_AT,
		    0, 77 },
	};
	uint64_t first_digest = 0;

	for (size_t o = 0; o < CM2_NITEMS(orders); o++) {
		array_gen_machine_t machine;
		cm2_light_reading_t reading;
		uint64_t digest = 0;
		cm2_error_t error;

		if (!open_machine(context, &machine, 32, 1))
			return;
		(void)restore_ok(context, &machine, CM2_ARRAY_ITEM_COUNTER,
		    CM2_ARRAY_COUNTER_CYCLE, 0, 100);
		for (uint32_t e = 0; e < 3; e++) {
			uint32_t pick = orders[o][e];

			(void)restore_ok(context, &machine,
			    elements[pick].kind, elements[pick].field,
			    elements[pick].index, elements[pick].value);
		}
		(void)TEST_CHECK_STATUS(context, cm2_array_state_digest(
		    machine.array, false, &digest, &error), CM2_OK, &error);
		if (o == 0)
			first_digest = digest;
		reading = light(&machine, 1);
		TEST_CHECK(context, digest == first_digest &&
		    reading.lit_cycles == 12345 + 100 - 77 && reading.lit,
		    "order %zu: digest 0x%llx (first 0x%llx), %llu cycles", o,
		    (unsigned long long)digest,
		    (unsigned long long)first_digest,
		    (unsigned long long)reading.lit_cycles);
		array_gen_machine_destroy(&machine);
	}
}

/*
 * light-latched-at restores every block of its section: in a section of
 * two blocks, a light of each block counts from the restored cycle.
 * Reads of an inconsistent state are defined: a strobe cycle above the
 * view's counts nothing, and a total near 2^63 is capped at 2^63 - 1.
 */
static void
test_restore_reads(test_context_t *context)
{
	array_gen_machine_t machine;
	cm2_light_reading_t readings[128];
	cm2_array_view_t view;
	cm2_error_t error;

	if (!open_machine(context, &machine, 2048, 1))
		return;
	(void)restore_ok(context, &machine, CM2_ARRAY_ITEM_COUNTER,
	    CM2_ARRAY_COUNTER_CYCLE, 0, 10);
	(void)restore_ok(context, &machine, CM2_ARRAY_ITEM_SECTION,
	    CM2_ARRAY_SECTION_LIGHT_LATCHED_AT, 0, 5);
	(void)restore_ok(context, &machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_LIGHT_LATCH, 0, 1);
	(void)restore_ok(context, &machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_LIGHT_LATCH, 64, 1);
	(void)restore_ok(context, &machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_LIGHT_LATCH, 127, 1);
	(void)restore_ok(context, &machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_LIGHT_LIT_BEFORE, 127, LIT_MAX - 2);
	(void)restore_ok(context, &machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_LIGHT_LIT_BEFORE, 3, 7);
	if (!TEST_REQUIRE_STATUS(context, cm2_array_observe(machine.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, cm2_array_read_lights(&view, 0,
	    128, readings, &error), CM2_OK, &error)) {
		array_gen_machine_destroy(&machine);
		return;
	}
	TEST_CHECK(context, readings[0].lit_cycles == 5 && readings[0].lit &&
	    readings[64].lit_cycles == 5 && readings[64].lit,
	    "blocks 0 and 1 count %llu and %llu cycles from cycle 5",
	    (unsigned long long)readings[0].lit_cycles,
	    (unsigned long long)readings[64].lit_cycles);
	TEST_CHECK(context, readings[127].lit_cycles == LIT_MAX,
	    "a total near 2^63 reads %llu",
	    (unsigned long long)readings[127].lit_cycles);
	TEST_CHECK(context, readings[3].lit_cycles == 7 && !readings[3].lit &&
	    readings[1].lit_cycles == 0, "a dark light counts nothing");
	TEST_CHECK_STATUS(context, cm2_array_read_lights(&view, 120, 9,
	    readings, &error), CM2_ERR_INVALID, &error);

	/* A strobe cycle above the view's: elapsed is 0. */
	(void)restore_ok(context, &machine, CM2_ARRAY_ITEM_SECTION,
	    CM2_ARRAY_SECTION_LIGHT_LATCHED_AT, 0, 1000);
	(void)restore_ok(context, &machine, CM2_ARRAY_ITEM_CHIP,
	    CM2_ARRAY_CHIP_LIGHT_LIT_BEFORE, 0, 9);
	TEST_CHECK(context, light(&machine, 0).lit_cycles == 9,
	    "a strobe cycle above the view's reads %llu",
	    (unsigned long long)light(&machine, 0).lit_cycles);
	/* The next strobe folds nothing for it either, and caps chip 127. */
	if (strobe(context, &machine)) {
		TEST_CHECK(context, observe_item(&machine, CM2_ARRAY_ITEM_CHIP,
		    CM2_ARRAY_CHIP_LIGHT_LIT_BEFORE, 0) == 9 &&
		    observe_item(&machine, CM2_ARRAY_ITEM_CHIP,
		    CM2_ARRAY_CHIP_LIGHT_LIT_BEFORE, 127) == LIT_MAX - 2,
		    "the strobe folded the inconsistent state");
		TEST_CHECK(context, observe_item(&machine,
		    CM2_ARRAY_ITEM_SECTION, CM2_ARRAY_SECTION_LIGHT_LATCHED_AT,
		    0) == 10, "the strobe at cycle 10 left light-latched-at "
		    "%llu", (unsigned long long)observe_item(&machine,
		    CM2_ARRAY_ITEM_SECTION,
		    CM2_ARRAY_SECTION_LIGHT_LATCHED_AT, 0));
	}
	array_gen_machine_destroy(&machine);
}

/* --- The integral oracle ------------------------------------------- */

/* The most chips of an oracle machine: four sections of 2,048. */
#define ORACLE_CHIPS	512

/*
 * The oracle: per light its latch and the cycles it was lit, and the
 * levels that decide a STORE strobe, Led-Enable and whether COND is set
 * anywhere on the chip. It steps every cycle.
 */
typedef struct oracle {
	uint32_t	chips;
	uint32_t	sections;
	bool		latch[ORACLE_CHIPS];
	uint64_t	lit[ORACLE_CHIPS];
	bool		led_enable[ORACLE_CHIPS];
	bool		cond[ORACLE_CHIPS];
} oracle_t;

/* One cycle: the strobing sections' lights latch, then every lit one counts. */
static void
oracle_cycle(oracle_t *oracle, uint8_t strobing, bool store)
{
	uint32_t per_section = oracle->chips / oracle->sections;

	for (uint32_t c = 0; c < oracle->chips; c++) {
		if ((strobing & (1U << (c / per_section))) != 0)
			oracle->latch[c] = store && oracle->led_enable[c] &&
			    !oracle->cond[c];
		oracle->lit[c] += oracle->latch[c] ? 1 : 0;
	}
}

/* Every light against the oracle at the present cycle. */
static bool
oracle_agrees(test_context_t *context, array_gen_machine_t *machine,
    const oracle_t *oracle, uint64_t seed)
{
	cm2_light_reading_t readings[ORACLE_CHIPS];
	cm2_array_view_t view;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, cm2_array_observe(machine->array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, cm2_array_read_lights(&view, 0,
	    oracle->chips, readings, &error), CM2_OK, &error))
		return (false);
	for (uint32_t c = 0; c < oracle->chips; c++) {
		if (readings[c].lit_cycles != oracle->lit[c] ||
		    readings[c].lit != oracle->latch[c]) {
			test_fail(context, __FILE__, __LINE__, "seed 0x%llx, "
			    "cycle %llu: light %u reads %llu cycles, %s; the "
			    "oracle %llu, %s", (unsigned long long)seed,
			    (unsigned long long)view.cycle, c,
			    (unsigned long long)readings[c].lit_cycles,
			    readings[c].lit ? "lit" : "dark",
			    (unsigned long long)oracle->lit[c],
			    oracle->latch[c] ? "lit" : "dark");
			return (false);
		}
	}
	return (true);
}

/* Set a few chips' Led-Enable and COND at random, in both. */
static bool
oracle_levels(test_context_t *context, array_gen_machine_t *machine,
    oracle_t *oracle, array_gen_random_t *random)
{
	uint32_t changes = array_gen_below(random, 9);

	for (uint32_t k = 0; k < changes; k++) {
		uint32_t c = array_gen_below(random, oracle->chips);
		bool enable = array_gen_one_in(random, 2);
		uint16_t cond = array_gen_one_in(random, 2) ? 0 :
		    (uint16_t)(1U << array_gen_below(random, 16));

		if (!restore_ok(context, machine, CM2_ARRAY_ITEM_CHIP,
		    CM2_ARRAY_CHIP_LED_ENABLE, c, enable) ||
		    !restore_ok(context, machine, CM2_ARRAY_ITEM_PLANE,
		    CM2_ARRAY_PLANE_COND, c, cond))
			return (false);
		oracle->led_enable[c] = enable;
		oracle->cond[c] = cond != 0;
	}
	return (true);
}

/* One oracle run from a seed; false when it failed. */
static bool
oracle_run(test_context_t *context, uint64_t seed)
{
	array_gen_random_t random;
	array_gen_machine_t machine;
	oracle_t *oracle;
	uint32_t sections, processors;
	uint8_t all;
	bool ok = true;

	array_gen_seed(&random, seed);
	sections = 1 + array_gen_below(&random, 4);
	processors = sections == 1 ? 32 * (1 + array_gen_below(&random, 128)) :
	    sections * 1024 * (1 + array_gen_below(&random, 2));
	all = (uint8_t)((1U << sections) - 1);
	oracle = calloc(1, sizeof(*oracle));
	if (!TEST_REQUIRE(context, oracle != NULL, "no memory"))
		return (false);
	oracle->chips = processors / 16;
	oracle->sections = sections;
	if (!open_machine(context, &machine, processors, sections)) {
		free(oracle);
		return (false);
	}
	/* The carry table all ones: a STORE's term is COND alone. */
	for (uint32_t s = 0; s < sections && ok; s++)
		ok = restore_ok(context, &machine, CM2_ARRAY_ITEM_SECTION,
		    CM2_ARRAY_SECTION_ALU_CARRY, s, 0xff);

	for (uint32_t step = 0; step < 160 && ok; step++) {
		uint32_t pick = array_gen_below(&random, 8);

		if (pick < 2) {
			uint64_t count = 1 + array_gen_below(&random, 3000);

			ok = idle_run(context, &machine, all, count);
			for (uint64_t k = 0; k < count && ok; k++)
				oracle_cycle(oracle, 0, false);
		} else if (pick < 7) {
			uint8_t clocked = array_gen_one_in(&random, 2) ? all :
			    (uint8_t)(1 + array_gen_below(&random, all));
			uint8_t strobing = (uint8_t)(array_gen_below(&random,
			    all + 1U) & clocked);
			bool store = !array_gen_one_in(&random, 4);
			cm2_bundle_t bundle = bundle_of(clocked, store ?
			    ARRAY_OP_STORE : ARRAY_OP_NOP, store ?
			    quiet_store() : 0, strobing);

			ok = oracle_levels(context, &machine, oracle, &random)
			    && issue(context, &machine, &bundle);
			oracle_cycle(oracle, strobing, store);
		} else {
			ok = oracle_agrees(context, &machine, oracle, seed);
		}
	}
	if (ok)
		ok = oracle_agrees(context, &machine, oracle, seed);
	array_gen_machine_destroy(&machine);
	free(oracle);
	return (ok);
}

/*
 * Random strobe schedules over random levels, with
 * idle runs through cm2_array_repeat(), on machines of one to four
 * sections; at random cycles every light's total and latch equal the
 * oracle's. The harness runs it with idle skipping on and off.
 */
static void
test_integral_oracle(test_context_t *context)
{
	for (uint64_t run = 0; run < 12; run++) {
		if (!oracle_run(context, UINT64_C(0x11675eed00000000) + run))
			return;
	}
}

/* --- The sense-output property ------------------------------------- */

/* Where the initial state's restores go: both machines. */
static void
restore_both(void *self, const cm2_array_item_t *item, uint64_t value)
{
	array_gen_machine_t *machines = self;

	(void)cm2_array_restore(machines[0].array, item, value, NULL);
	(void)cm2_array_restore(machines[1].array, item, value, NULL);
}

/*
 * Every sense output of every section in both machines' present cycle;
 * true when they agree.
 */
static bool
same_samples(test_context_t *context, array_gen_machine_t *machines,
    uint32_t sections, uint64_t seed, uint32_t bundle)
{
	static const cm2_array_output_t outputs[] = {
		CM2_ARRAY_OUTPUT_GLOBAL, CM2_ARRAY_OUTPUT_READ_DATA,
		CM2_ARRAY_OUTPUT_ERROR, CM2_ARRAY_OUTPUT_HALT,
	};
	cm2_array_view_t views[2];

	for (int m = 0; m < 2; m++) {
		if (cm2_array_observe(machines[m].array, CM2_ARRAY_NOW,
		    &views[m], NULL) != CM2_OK)
			return (TEST_REQUIRE(context, false, "seed 0x%llx: "
			    "machine %d failed", (unsigned long long)seed, m));
	}
	for (uint32_t s = 0; s < sections; s++) {
		for (size_t o = 0; o < CM2_NITEMS(outputs); o++) {
			uint16_t value[2] = { 0, 0 };
			cm2_status_t status[2];

			for (int m = 0; m < 2; m++)
				status[m] = cm2_array_sample(machines[m].array,
				    &views[m], outputs[o], s, &value[m], NULL);
			if (status[0] != status[1] || value[0] != value[1])
				return (TEST_REQUIRE(context, false, "seed "
				    "0x%llx, bundle %u, section %u: output %d "
				    "is 0x%x (status %d) with LATCH-LED, 0x%x "
				    "(status %d) without",
				    (unsigned long long)seed, bundle, s,
				    (int)outputs[o], value[0], (int)status[0],
				    value[1], (int)status[1]));
		}
	}
	return (true);
}

/* Copy the lights' elements of machines[0] into machines[1]. */
static void
copy_lights(array_gen_machine_t *machines, uint32_t chips,
    uint32_t sections)
{
	for (uint32_t c = 0; c < chips; c++) {
		(void)restore(&machines[1], CM2_ARRAY_ITEM_CHIP,
		    CM2_ARRAY_CHIP_LIGHT_LATCH, c, observe_item(&machines[0],
		    CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_LIGHT_LATCH, c), NULL);
		(void)restore(&machines[1], CM2_ARRAY_ITEM_CHIP,
		    CM2_ARRAY_CHIP_LIGHT_LIT_BEFORE, c,
		    observe_item(&machines[0], CM2_ARRAY_ITEM_CHIP,
		    CM2_ARRAY_CHIP_LIGHT_LIT_BEFORE, c), NULL);
	}
	for (uint32_t s = 0; s < sections; s++)
		(void)restore(&machines[1], CM2_ARRAY_ITEM_SECTION,
		    CM2_ARRAY_SECTION_LIGHT_LATCHED_AT, s,
		    observe_item(&machines[0], CM2_ARRAY_ITEM_SECTION,
		    CM2_ARRAY_SECTION_LIGHT_LATCHED_AT, s), NULL);
}

/* Whether any light of the two machines differs. */
static bool
lights_differ(array_gen_machine_t *machines, uint32_t chips)
{
	for (uint32_t c = 0; c < chips; c++) {
		if (observe_item(&machines[0], CM2_ARRAY_ITEM_CHIP,
		    CM2_ARRAY_CHIP_LIGHT_LIT_BEFORE, c) != observe_item(
		    &machines[1], CM2_ARRAY_ITEM_CHIP,
		    CM2_ARRAY_CHIP_LIGHT_LIT_BEFORE, c) ||
		    observe_item(&machines[0], CM2_ARRAY_ITEM_CHIP,
		    CM2_ARRAY_CHIP_LIGHT_LATCH, c) != observe_item(
		    &machines[1], CM2_ARRAY_ITEM_CHIP,
		    CM2_ARRAY_CHIP_LIGHT_LATCH, c))
			return (true);
	}
	return (false);
}

/*
 * One stream on two machines, the second with LATCH-LED removed from
 * every record; whether the lights came to differ, through *strobed.
 */
static void
sense_run(test_context_t *context, uint64_t seed, bool *strobed)
{
	array_gen_machine_t machines[2];
	array_gen_random_t random;
	array_gen_stream_t stream;
	array_gen_shape_t shape;
	array_gen_rows_t rows;
	uint32_t bundles = 300;
	char difference[512];
	cm2_error_t error;

	array_gen_seed(&random, seed);
	array_gen_shape(&random, &shape);
	if (shape.processors >= 16384 && bundles >
	    ARRAY_GEN_FULL_SECTION_BUNDLES)
		bundles = ARRAY_GEN_FULL_SECTION_BUNDLES;
	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create(
	    &machines[0], &shape, context->fastpaths, &error), CM2_OK, &error))
		return;
	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create(
	    &machines[1], &shape, context->fastpaths, &error), CM2_OK,
	    &error)) {
		array_gen_machine_destroy(&machines[0]);
		return;
	}
	array_gen_stream_init(&stream, &shape, seed, true);
	array_gen_initial_state(&stream, restore_both, machines);

	for (uint32_t b = 0; b < bundles; b++) {
		cm2_bundle_t with, without;
		cm2_array_issued_t issued;

		array_gen_bundle(&stream, &with);
		without = with;
		for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++) {
			if (without.section[s].fields.enc_a == ENC_A_LATCH_LED)
				without.section[s].fields.enc_a = 0;
		}
		if (cm2_array_issue(machines[0].array, &with, &issued,
		    NULL) != CM2_OK || cm2_array_issue(machines[1].array,
		    &without, &issued, NULL) != CM2_OK) {
			test_fail(context, __FILE__, __LINE__, "seed 0x%llx, "
			    "bundle %u: an issue failed",
			    (unsigned long long)seed, b);
			break;
		}
		if (!same_samples(context, machines, shape.sections, seed, b))
			break;
	}
	*strobed = *strobed || lights_differ(machines, shape.processors / 16);
	copy_lights(machines, shape.processors / 16, shape.sections);
	bzero(&rows, sizeof(rows));
	TEST_CHECK(context, !array_gen_differ(&machines[0], &machines[1], true,
	    &rows, difference, sizeof(difference)), "seed 0x%llx: apart "
	    "from the lights, %s", (unsigned long long)seed, difference);
	array_gen_machine_destroy(&machines[1]);
	array_gen_machine_destroy(&machines[0]);
}

/*
 * The lights change no result: the same random stream with LATCH-LED
 * removed from every record gives the same sense outputs at every
 * bundle, the same state apart from the lights' items, and the same
 * inference record. Some run must have changed a light, or the test
 * proved nothing.
 */
static void
test_sense_outputs_ignore_lights(test_context_t *context)
{
	bool strobed = false;

	for (uint64_t run = 0; run < 8; run++)
		sense_run(context, UINT64_C(0x5e75e000000000) + run, &strobed);
	TEST_CHECK(context, strobed, "no run changed a light");
}

/* --- Both steps ---------------------------------------------------- */

/* A path counter of a machine. */
static uint64_t
counter(const array_gen_machine_t *machine, cm2_array_counter_t field)
{
	cm2_array_item_t item = {
		.kind = CM2_ARRAY_ITEM_COUNTER, .field = field,
	};

	return (array_read_item(machine->array, &item));
}

/* Whether the two machines' strobe cycles differ in any section. */
static bool
latched_at_differ(array_gen_machine_t *machines, uint32_t sections)
{
	for (uint32_t s = 0; s < sections; s++) {
		if (observe_item(&machines[0], CM2_ARRAY_ITEM_SECTION,
		    CM2_ARRAY_SECTION_LIGHT_LATCHED_AT, s) != observe_item(
		    &machines[1], CM2_ARRAY_ITEM_SECTION,
		    CM2_ARRAY_SECTION_LIGHT_LATCHED_AT, s))
			return (true);
	}
	return (false);
}

/*
 * The lights on both of the packed engine's steps: one stream on two
 * machines, the first under the harness's set and the second without
 * array-chips-alone, gives each bundle the same issue marks, and leaves
 * the same lights' items, canonical state and inference record; with
 * every chip's Led-Enable set, so that strobes light chips. The stream's
 * LATCH-LED cycles, in every opcode, run on the one-pass step where the
 * admission takes them; the chips-alone counter of the second machine
 * stays 0. Whether a light was latched is returned through *strobed.
 */
static void
steps_run(test_context_t *context, uint64_t seed, bool *strobed)
{
	cm2_fastpath_set_t off = cm2_fastpath_set_without(context->fastpaths,
	    CM2_FASTPATH_ARRAY_CHIPS_ALONE);
	array_gen_machine_t machines[2];
	array_gen_random_t random;
	array_gen_stream_t stream;
	array_gen_shape_t shape;
	array_gen_rows_t rows;
	uint32_t bundles = 300;
	char difference[512];
	cm2_error_t error;

	array_gen_seed(&random, seed);
	array_gen_shape(&random, &shape);
	if (shape.processors >= 16384 && bundles >
	    ARRAY_GEN_FULL_SECTION_BUNDLES)
		bundles = ARRAY_GEN_FULL_SECTION_BUNDLES;
	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create(
	    &machines[0], &shape, context->fastpaths, &error), CM2_OK, &error))
		return;
	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create(
	    &machines[1], &shape, off, &error), CM2_OK, &error)) {
		array_gen_machine_destroy(&machines[0]);
		return;
	}
	array_gen_stream_init(&stream, &shape, seed, true);
	array_gen_initial_state(&stream, restore_both, machines);
	for (uint32_t c = 0; c < shape.processors / 16; c++) {
		cm2_array_item_t item = {
			.kind = CM2_ARRAY_ITEM_CHIP,
			.field = CM2_ARRAY_CHIP_LED_ENABLE, .chip = c,
		};

		restore_both(machines, &item, 1);
	}

	for (uint32_t b = 0; b < bundles; b++) {
		cm2_array_issued_t issued[2];
		cm2_bundle_t bundle;

		array_gen_bundle(&stream, &bundle);
		if (cm2_array_issue(machines[0].array, &bundle, &issued[0],
		    NULL) != CM2_OK || cm2_array_issue(machines[1].array,
		    &bundle, &issued[1], NULL) != CM2_OK) {
			test_fail(context, __FILE__, __LINE__, "seed 0x%llx, "
			    "bundle %u: an issue failed",
			    (unsigned long long)seed, b);
			break;
		}
		if (!TEST_REQUIRE(context, issued[0].may_stop ==
		    issued[1].may_stop && issued[0].may_raise_error ==
		    issued[1].may_raise_error && issued[0].idle ==
		    issued[1].idle, "seed 0x%llx, bundle %u: the issue marks "
		    "differ", (unsigned long long)seed, b))
			break;
	}
	*strobed = *strobed || latched_at_differ(machines, 1) ||
	    observe_item(&machines[0], CM2_ARRAY_ITEM_SECTION,
	    CM2_ARRAY_SECTION_LIGHT_LATCHED_AT, 0) != 0;
	TEST_CHECK(context, !lights_differ(machines, shape.processors / 16) &&
	    !latched_at_differ(machines, shape.sections), "seed 0x%llx: the "
	    "lights differ between the steps", (unsigned long long)seed);
	bzero(&rows, sizeof(rows));
	TEST_CHECK(context, !array_gen_differ(&machines[0], &machines[1], true,
	    &rows, difference, sizeof(difference)), "seed 0x%llx: %s",
	    (unsigned long long)seed, difference);
	TEST_CHECK(context, counter(&machines[1],
	    CM2_ARRAY_COUNTER_CHIPS_ALONE_BUNDLES) == 0, "seed 0x%llx: "
	    "bundles took the one pass with it off", (unsigned long long)seed);
	array_gen_machine_destroy(&machines[1]);
	array_gen_machine_destroy(&machines[0]);
}

static void
test_strobes_on_both_steps(test_context_t *context)
{
	bool strobed = false;

	for (uint64_t run = 0; run < 8; run++)
		steps_run(context, UINT64_C(0x5e75b07000000000) + run,
		    &strobed);
	TEST_CHECK(context, strobed, "no run latched a light");
}

/*
 * A part that declares a bus beside every STORE and drives nothing: in
 * the direct path's slot, which the generator's machines leave
 * unmodeled, its action names the instruction bus in may_drive. It has
 * no drive hook, so its slot stays empty, but its declaration alone
 * keeps the bundle on the step bus by bus, which calls a declaring
 * part's drive hook.
 */
static const array_action_t	declaring_action = {
	.name = "a part declaring a bus", .use = ARRAY_PART_USE_OBSERVABLE,
	.part = CM2_ARRAY_PART_DIRECT_PATH, .may_drive = ARRAY_BUS_INSTR,
};

static void
declaring_decode(const void *config CM2_UNUSED,
    const cm2_cycle_fields_t *fields, array_part_cycle_t *slot)
{
	if (fields->cm_op != ARRAY_OP_STORE)
		return;
	slot->acts = true;
	slot->action = declaring_action;
}

static bool
declaring_idle(const void *self CM2_UNUSED)
{
	return (true);
}

static const cm2_array_part_ops_t	declaring_ops = {
	.reach = CM2_ARRAY_REACH_OWN_SECTION,
	.decode = declaring_decode,
	.idle = declaring_idle,
};

/*
 * Run store after a NOP on a fresh 64-processor machine of a fast-path
 * set whose every chip has Led-Enable set, with the declaring part
 * installed where declaring says; *one_pass is whether store took the
 * one-pass step, by the chips-alone counter.
 */
static bool
strobe_after_nop(test_context_t *context, array_gen_machine_t *machine,
    cm2_fastpath_set_t fastpaths, const cm2_bundle_t *store, bool declaring,
    bool *one_pass)
{
	cm2_bundle_t nop = bundle_of(1, ARRAY_OP_NOP, 0, 0);
	cm2_array_params_t *params = &machine->params;
	const int slot = CM2_ARRAY_PART_DIRECT_PATH;
	cm2_error_t error;
	uint64_t before;

	if (!open_machine_with(context, machine, 64, 1, fastpaths))
		return (false);
	if (declaring) {
		cm2_array_destroy(machine->array);
		machine->array = NULL;
		params->part_state[slot] = CM2_ARRAY_PART_MODELED;
		params->part_ops[slot] = &declaring_ops;
		if (!TEST_REQUIRE_STATUS(context, cm2_array_create(params,
		    &machine->array, &error), CM2_OK, &error))
			return (false);
	}
	for (uint32_t chip = 0; chip < 4; chip++) {
		if (!restore_ok(context, machine, CM2_ARRAY_ITEM_CHIP,
		    CM2_ARRAY_CHIP_LED_ENABLE, chip, 1))
			return (false);
	}
	if (!issue(context, machine, &nop))
		return (false);
	before = counter(machine, CM2_ARRAY_COUNTER_CHIPS_ALONE_BUNDLES);
	if (!issue(context, machine, store))
		return (false);
	*one_pass = counter(machine, CM2_ARRAY_COUNTER_CHIPS_ALONE_BUNDLES) !=
	    before;
	return (true);
}

/*
 * The chips-alone counter shows which step ran a strobing STORE: with
 * every chip's Led-Enable set, a strobing STORE under CUBE-CNTL 0 and one
 * under code 7, which latches and takes the one pass beside its cube
 * bus, take the one-pass step where the set runs it; under code 0 beside
 * a part whose action declares a bus in may_drive, the step bus by bus.
 * Each strobes at its cycle, 1, latching each chip's light as a machine
 * without array-chips-alone does.
 */
static void
test_strobe_counter(test_context_t *context)
{
	static const struct {
		uint8_t	code;
		bool	declaring;
	} cases[] = {
		{ 0, false }, { 7, false }, { 0, true },
	};
	cm2_fastpath_set_t off = cm2_fastpath_set_without(context->fastpaths,
	    CM2_FASTPATH_ARRAY_CHIPS_ALONE);

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		cm2_bundle_t store = bundle_of(1, ARRAY_OP_STORE, quiet_store(),
		    1);
		bool expected = !cases[i].declaring &&
		    one_pass_runs(context->fastpaths);
		array_gen_machine_t machines[2];
		bool one_pass[2];

		/* Destroying a machine that was never created is a no-op. */
		bzero(machines, sizeof(machines));
		store.section[0].fields.cube_cntl = cases[i].code;
		if (strobe_after_nop(context, &machines[0], context->fastpaths,
		    &store, cases[i].declaring, &one_pass[0]) &&
		    strobe_after_nop(context, &machines[1], off, &store,
		    cases[i].declaring, &one_pass[1])) {
			TEST_CHECK(context, one_pass[0] == expected &&
			    !one_pass[1], "code %u%s: the one pass ran %d "
			    "with the set and %d without it", cases[i].code,
			    cases[i].declaring ? " beside a declaring part" :
			    "", (int)one_pass[0], (int)one_pass[1]);
			TEST_CHECK(context, observe_item(&machines[0],
			    CM2_ARRAY_ITEM_SECTION,
			    CM2_ARRAY_SECTION_LIGHT_LATCHED_AT, 0) == 1 &&
			    !latched_at_differ(machines, 1) &&
			    !lights_differ(machines, 4), "code %u%s: the strobe "
			    "differs between the steps", cases[i].code,
			    cases[i].declaring ? " beside a declaring part" :
			    "");
		}
		array_gen_machine_destroy(&machines[0]);
		array_gen_machine_destroy(&machines[1]);
	}
}

static const test_case_t cases[] = {
	TEST_CASE(test_decode),
	TEST_CASE(test_store_strobe),
	TEST_CASE(test_strobe_records_nothing),
	TEST_CASE(test_stopped_strobe_is_discarded),
	TEST_CASE(test_undriven_strobe),
	TEST_CASE(test_power_up_and_fold),
	TEST_CASE(test_sections_strobe_alone),
	TEST_CASE(test_route_strobe),
	TEST_CASE(test_worked_example),
	TEST_CASE(test_restore_refusals),
	TEST_CASE(test_restore_any_order),
	TEST_CASE(test_restore_reads),
	TEST_CASE(test_integral_oracle),
	TEST_CASE(test_sense_outputs_ignore_lights),
	TEST_CASE(test_strobes_on_both_steps),
	TEST_CASE(test_strobe_counter),
};

int
main(void)
{
	return (test_main("lights", cases, CM2_NITEMS(cases)));
}

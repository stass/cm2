/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * SPRINT in test programs and text traces (docs/design-sprint-fpu.md
 * 7.5, 7.6; docs/design-array.md 5.8, 5.9): the machine line's sprint and
 * fpu keys, the names of SPRINT's operations and INSTR fields on bundle
 * lines and the FPU fields', init and expect sprint with the part's
 * creation and reader behind them (sprint_create_initialized(),
 * sprint_read()), and the text trace of a machine with SPRINT, which
 * writes the part's variant on its machine line, refuses a part off its
 * power-up state and replays random SPRINT streams to the state they ran
 * to.
 *
 * The oracles are independent of the code under test where the case
 * builds a value: INSTR words come from the rig's own packing of SPRINT's
 * fields (sprint_rig_sop(), sprint_rig_rug()), elements read by path are
 * compared with the struct members the element readers fill, and a
 * replay is compared with the run that wrote it by the runner's digests.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/budget.h>
#include <cm2/fastpath.h>
#include <cm2/testprog.h>

#include "array/array_types.h"
#include "array/program_syntax.h"
#include "array/testprog_impl.h"
#include "core/config_keys.h"
#include "sprint/sprint.h"
#include "sprint/sprint_impl.h"
#include "sprint/sprint_state_gen.h"
#include "support/sprint_rig.h"

#include "harness.h"

#define HEADER		"cm2-array-test 1\n"
#define MACHINE		"machine processors 32 memory-bits 64 chip beta"
#define SPRINT_2	HEADER MACHINE " sprint version-2\n"
#define SPRINT_1	HEADER MACHINE " sprint version-1\n"

/* The random streams: words per stream, and streams per fast-path set. */
#define STREAM_WORDS		200
#define STREAMS			12
#define MEMORY_BITS		64

/* Where a program came from, for its failure reports. */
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

/* What a run reported: how often, and the first report's line and text. */
typedef struct run_reports {
	uint32_t	count;
	uint32_t	line;
	char		first[512];
} run_reports_t;

static void
collect_report(void *self, uint32_t line, const char *message)
{
	run_reports_t *reports = self;

	if (reports->count++ == 0) {
		reports->line = line;
		(void)snprintf(reports->first, sizeof(reports->first), "%s",
		    message);
	}
}

/* The options of a differential run under the case's fast paths. */
static cm2_testprog_options_t
run_options(test_context_t *context)
{
	cm2_testprog_options_t options;

	memset(&options, 0, sizeof(options));
	options.fastpaths = context->fastpaths;
	options.fastpath_label = context->fastpath_label;
	options.differential = true;
	return (options);
}

/*
 * Replay a trace with options and no trace: it must parse, meet every
 * expectation it wrote, execute the bundles the run executed and end in
 * the state and with the inference record the run ended with.
 */
static void
check_replay(test_context_t *context, const char *file, int line,
    const char *trace, size_t trace_size, cm2_testprog_options_t options,
    uint64_t bundles, uint64_t state_digest, uint64_t inference_digest)
{
	cm2_testprog_result_t replay;
	cm2_testprog_t *program;
	cm2_error_t error;
	uint32_t error_line;

	options.trace = NULL;
	options.report = NULL;
	if (cm2_testprog_parse(trace, trace_size, &program, &error_line,
	    &error) != CM2_OK) {
		test_fail(context, file, line, "trace line %u does not parse "
		    "(%s):\n%s", error_line, error.message, trace);
		return;
	}
	if (!test_check_status(context, file, line, cm2_testprog_run(program,
	    &options, &replay, &error), CM2_OK, &error)) {
		cm2_testprog_free(program);
		return;
	}
	cm2_testprog_free(program);
	if (replay.failures != 0 || replay.bundles != bundles)
		test_fail(context, file, line, "the replay failed %u "
		    "expectations and executed %llu of %llu bundles:\n%s",
		    replay.failures, (unsigned long long)replay.bundles,
		    (unsigned long long)bundles, trace);
	else if (replay.state_digest != state_digest ||
	    replay.inference_digest != inference_digest)
		test_fail(context, file, line, "the replay ends in another %s"
		    ":\n%s", replay.state_digest != state_digest ? "state" :
		    "inference record", trace);
}

/*
 * Parse and run a program that must pass, differentially, with a text
 * trace, and replay it; then again with the sense outputs in the trace,
 * which must change neither the run nor what its trace replays.
 */
static void
run_program(test_context_t *context, const char *file, int line,
    const char *text)
{
	program_site_t site = { context, file, line };
	cm2_testprog_options_t options = run_options(context);
	cm2_testprog_result_t result, plain;
	cm2_testprog_t *program;
	cm2_error_t error;
	uint32_t error_line;

	if (!test_check_status(context, file, line, cm2_testprog_parse(text,
	    strlen(text), &program, &error_line, &error), CM2_OK, &error))
		return;
	options.report = report_failure;
	options.report_self = &site;
	options.trace_max_bytes = CM2_TESTPROG_MAX_BYTES;
	for (int sense = 0; sense < 2; sense++) {
		char *trace = NULL;
		size_t trace_size = 0;

		options.trace_sense = sense != 0;
		options.trace = open_memstream(&trace, &trace_size);
		if (options.trace == NULL) {
			test_fail(context, file, line, "no memory stream");
			break;
		}
		(void)test_check_status(context, file, line,
		    cm2_testprog_run(program, &options, &result, &error),
		    CM2_OK, &error);
		(void)fclose(options.trace);
		if (result.expectations == 0)
			test_fail(context, file, line, "the program checked "
			    "nothing");
		if (sense == 0)
			plain = result;
		else if (result.state_digest != plain.state_digest ||
		    result.inference_digest != plain.inference_digest)
			test_fail(context, file, line, "tracing the sense "
			    "outputs changed the run");
		if (result.failures == 0 && !result.trace_cut)
			check_replay(context, file, line, trace, trace_size,
			    options, result.bundles, result.state_digest,
			    result.inference_digest);
		free(trace);
	}
	cm2_testprog_free(program);
}

#define RUN(context, text)						\
	run_program((context), __FILE__, __LINE__, (text))

/*
 * Parse and run a program that must pass, differentially, without a
 * trace: one whose init sprint lines leave the part off its power-up
 * state, which a text trace refuses (design-sprint-fpu.md 7.6).
 */
static void
run_untraced(test_context_t *context, const char *file, int line,
    const char *text)
{
	program_site_t site = { context, file, line };
	cm2_testprog_options_t options = run_options(context);
	cm2_testprog_result_t result;
	cm2_testprog_t *program;
	cm2_error_t error;
	uint32_t error_line;

	if (!test_check_status(context, file, line, cm2_testprog_parse(text,
	    strlen(text), &program, &error_line, &error), CM2_OK, &error))
		return;
	options.report = report_failure;
	options.report_self = &site;
	(void)test_check_status(context, file, line, cm2_testprog_run(program,
	    &options, &result, &error), CM2_OK, &error);
	if (result.expectations == 0)
		test_fail(context, file, line, "the program checked nothing");
	cm2_testprog_free(program);
}

#define RUN_UNTRACED(context, text)					\
	run_untraced((context), __FILE__, __LINE__, (text))

/* A program the parser refuses at a line, with a message holding text. */
static void
check_refused(test_context_t *context, const char *file, int line,
    const char *text, uint32_t expected_line, const char *message)
{
	cm2_testprog_t *program = NULL;
	uint32_t error_line;
	cm2_error_t error;

	if (!test_check_status(context, file, line, cm2_testprog_parse(text,
	    strlen(text), &program, &error_line, &error), CM2_ERR_INVALID,
	    &error)) {
		cm2_testprog_free(program);
		return;
	}
	if (error_line != expected_line || strstr(error.message, message) ==
	    NULL)
		test_fail(context, file, line, "line %u, message \"%s\"; "
		    "expected line %u and \"%s\"", error_line, error.message,
		    expected_line, message);
}

#define REFUSED(context, text, line, message)				\
	check_refused((context), __FILE__, __LINE__, (text), (line),	\
	    (message))

/* Parse a program the case expects to parse; NULL after a failure. */
static cm2_testprog_t *
parsed(test_context_t *context, const char *file, int line, const char *text)
{
	cm2_testprog_t *program = NULL;
	uint32_t error_line;
	cm2_error_t error;

	if (!test_check_status(context, file, line, cm2_testprog_parse(text,
	    strlen(text), &program, &error_line, &error), CM2_OK, &error)) {
		test_fail(context, file, line, "at line %u", error_line);
		return (NULL);
	}
	return (program);
}

#define PARSED(context, text)	parsed((context), __FILE__, __LINE__, (text))

/* Run a parsed program differentially, collecting its reports. */
static cm2_status_t
run_collecting(test_context_t *context, const char *text, FILE *trace,
    run_reports_t *reports, cm2_testprog_result_t *result,
    cm2_error_t *error)
{
	cm2_testprog_options_t options = run_options(context);
	cm2_testprog_t *program = PARSED(context, text);
	cm2_status_t status;

	memset(reports, 0, sizeof(*reports));
	if (program == NULL)
		return (cm2_error_set(error, CM2_ERR_INVALID, "no program"));
	options.report = collect_report;
	options.report_self = reports;
	options.trace = trace;
	status = cm2_testprog_run(program, &options, result, error);
	cm2_testprog_free(program);
	return (status);
}

/* --- The machine line ------------------------------------------------- */

/*
 * The keys sprint and fpu: sprint, spelled as the part is named and as
 * the configuration names its key, makes the part modeled with its
 * version; fpu needs it, defaults to none and names either FPU type,
 * which the runner builds with its model.
 */
static void
test_machine_keys(test_context_t *context)
{
	cm2_testprog_t *program;

	TEST_CHECK(context, strcmp(cm2_array_part_name(CM2_ARRAY_PART_SPRINT),
	    cm2_config_key_spec(CM2_CONFIG_KEY_SPRINT)->name) == 0,
	    "the part's key and the configuration's key differ");

	program = PARSED(context, SPRINT_1);
	if (program != NULL) {
		TEST_CHECK(context, program->parts[CM2_ARRAY_PART_SPRINT] ==
		    CM2_ARRAY_PART_MODELED && program->sprint ==
		    CM2_SPRINT_VERSION_1 && program->fpu == CM2_FPU_NONE,
		    "sprint version-1: part %d, version %d, fpu %d",
		    (int)program->parts[CM2_ARRAY_PART_SPRINT],
		    (int)program->sprint, (int)program->fpu);
		cm2_testprog_free(program);
	}
	program = PARSED(context,
	    HEADER MACHINE " fpu none sprint version-2\n");
	if (program != NULL) {
		TEST_CHECK(context, program->sprint == CM2_SPRINT_VERSION_2,
		    "fpu before sprint: version %d", (int)program->sprint);
		cm2_testprog_free(program);
	}
	program = PARSED(context, HEADER MACHINE "\n");
	if (program != NULL) {
		TEST_CHECK(context, program->parts[CM2_ARRAY_PART_SPRINT] ==
		    CM2_ARRAY_PART_ABSENT, "a line without sprint has it in "
		    "state %d", (int)program->parts[CM2_ARRAY_PART_SPRINT]);
		cm2_testprog_free(program);
	}

	REFUSED(context, HEADER MACHINE " fpu none\n", 2,
	    "fpu names the FPUs of SPRINT, and the line gives no sprint");
	REFUSED(context, HEADER MACHINE " sprint version-3\n", 2,
	    "sprint takes no value 'version-3'");
	REFUSED(context, HEADER MACHINE " sprint version-2 fpu wtl3165\n", 2,
	    "fpu takes no value 'wtl3165'");
	program = PARSED(context,
	    HEADER MACHINE " sprint version-2 fpu wtl3132\n");
	if (program != NULL) {
		TEST_CHECK(context, program->fpu == CM2_FPU_WTL3132,
		    "fpu wtl3132: fpu %d", (int)program->fpu);
		cm2_testprog_free(program);
	}
	program = PARSED(context,
	    HEADER MACHINE " sprint version-2 fpu wtl3164\n");
	if (program != NULL) {
		TEST_CHECK(context, program->fpu == CM2_FPU_WTL3164,
		    "fpu wtl3164: fpu %d", (int)program->fpu);
		cm2_testprog_free(program);
	}
	REFUSED(context, HEADER MACHINE " sprint version-2 sprint version-1\n",
	    2, "sprint given twice");
	REFUSED(context, HEADER MACHINE " sprint version-2 fpu none fpu none\n",
	    2, "fpu given twice");
	REFUSED(context, HEADER MACHINE " sprint absent\n", 2,
	    "sprint takes no value 'absent'");
	/*
	 * The array has three-section machines; SPRINT's sections are 1, 2
	 * or 4 (design-sprint-fpu.md 5.1), so the line is refused here, not
	 * when the runner creates the part.
	 */
	program = PARSED(context, HEADER "machine processors 3072 "
	    "memory-bits 64 sections 3 chip beta\n");
	cm2_testprog_free(program);
	REFUSED(context, HEADER "machine processors 3072 memory-bits 64 "
	    "sections 3 chip beta sprint version-2\nnop\n", 2,
	    "sprint: 96 nodes in 3 blocks and 3 sections is no machine's");
}

/*
 * sprint_config_of() refuses the sizes the parser refuses, with
 * sprint_create()'s message, so no configuration it gives reaches
 * sprint_create() with sizes no SPRINT has (design-sprint-fpu.md 5.1).
 */
static void
test_config_sizes(test_context_t *context)
{
	cm2_chip_kind_t kinds[3072 / 16];
	cm2_array_params_t params;
	sprint_config_t config;
	sprint_rig_t rig;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, sprint_rig_open(&rig, 32,
	    MEMORY_BITS, 1, CM2_SPRINT_VERSION_2, context->fastpaths, &error),
	    CM2_OK, &error))
		return;
	params = *cm2_array_parameters(rig.machine.array);
	for (size_t c = 0; c < CM2_NITEMS(kinds); c++)
		kinds[c] = params.chip_kinds[0];
	params.chip_kinds = kinds;
	params.processors = 3072;
	params.sections = 3;
	bzero(&error, sizeof(error));
	TEST_CHECK_STATUS(context, sprint_config_of(&params,
	    CM2_SPRINT_VERSION_2, CM2_FPU_NONE, &config, &error),
	    CM2_ERR_INVALID, &error);
	TEST_CHECK(context, strstr(error.message, "96 nodes in 3 blocks and "
	    "3 sections is no machine's") != NULL, "the refusal says \"%s\"",
	    error.message);
	params.sections = 1;
	TEST_CHECK_STATUS(context, sprint_config_of(&params,
	    CM2_SPRINT_VERSION_2, CM2_FPU_NONE, &config, &error), CM2_OK,
	    &error);
	sprint_rig_close(&rig);
}

/* --- Bundle lines ----------------------------------------------------- */

/* A program's first bundle statement's bundle, or NULL. */
static const cm2_bundle_t *
first_bundle(const cm2_testprog_t *program)
{
	for (size_t i = 0; i < program->statement_count; i++) {
		if (program->statements[i].kind == TESTPROG_BUNDLE)
			return (testprog_statement_records(program,
			    &program->statements[i]));
	}
	return (NULL);
}

/* Section 0's record of a program's first bundle, or NULL. */
static const cm2_section_record_t *
first_record(const cm2_testprog_t *program)
{
	const cm2_bundle_t *bundle = first_bundle(program);

	return (bundle != NULL ? &bundle->section[0] : NULL);
}

/*
 * A bundle line and the SPRINT-OP and INSTR its first record must hold,
 * and the chip opcode.
 */
typedef struct named_word {
	const char	*line;
	uint8_t		 cm_op;
	uint8_t		 sprint_op;
	uint16_t	 instr;
} named_word_t;

/*
 * Each SPRINT operation's INSTR names and the FPU fields' names set the
 * bits of the 1991 layouts (research survey 44, finding 1), which the rig
 * packs by its own code; a nop and a read line take them, the names of
 * devices, pointer controls and directions or their numbers.
 */
static void
test_bundle_names(test_context_t *context)
{
	const named_word_t words[] = {
		{ "nop sprint-op=sop mb-dev=bypass mb-rw=read mb-pc=post-add "
		    "fb-dev=condition fb-rw=write fb-pc=post-clear sb-we=1 "
		    "sb-pc=post-add", ARRAY_OP_NOP, SPRINT_RIG_SOP,
		    SPRINT_RIG_SOP_FIELDS(.mb_device = SPRINT_RIG_BYPASS,
		    .mb_read = 1, .mb_pc = SPRINT_RIG_PC_ADD,
		    .fb_device = SPRINT_RIG_CONDITION,
		    .fb_pc = SPRINT_RIG_PC_CLEAR, .sb_write = 1,
		    .sb_pc = SPRINT_RIG_PC_ADD) },
		{ "nop sprint-op=1 mb-dev=6 mb-rw=1 fb-dev=5 fb-rw=1",
		    ARRAY_OP_NOP, SPRINT_RIG_SOP,
		    SPRINT_RIG_SOP_FIELDS(.mb_device = SPRINT_RIG_TD,
		    .mb_read = 1, .fb_device = SPRINT_RIG_TC, .fb_read = 1) },
		{ "read sprint-op=sop mb-dev=ta mb-rw=read", ARRAY_OP_READ,
		    SPRINT_RIG_SOP, SPRINT_RIG_SOP_FIELDS(.mb_device =
		    SPRINT_RIG_TA, .mb_read = 1) },
		{ "nop sprint-op=rug rug-rw=read rug-reg=9 mb-enable=1",
		    ARRAY_OP_NOP, SPRINT_RIG_RUG,
		    sprint_rig_rug(true, 9, true) },
		{ "nop sprint-op=lbl data=0xbeef", ARRAY_OP_NOP, SPRINT_RIG_LBL,
		    0xbeef },
		{ "nop sprint-op=lbh data=7", ARRAY_OP_NOP, SPRINT_RIG_LBH, 7 },
		{ "nop sprint-op=isop even-odd=1 offset-dev=tb offset-pc=nop "
		    "mb-dev=sink mb-rw=write", ARRAY_OP_NOP, SPRINT_RIG_ISOP,
		    0x0001 | SPRINT_RIG_TB << 4 },
		/* With a chip opcode's INSTR, raw sets SPRINT's bits. */
		{ "raw opcode=1 instr=0x1234 sprint-op=sop", ARRAY_OP_LOADA,
		    SPRINT_RIG_SOP, 0x1234 },
		{ "nop sprint-op=6", ARRAY_OP_NOP, 6, 0 },
	};

	for (size_t i = 0; i < CM2_NITEMS(words); i++) {
		char text[512];
		cm2_testprog_t *program;
		const cm2_section_record_t *record;

		(void)snprintf(text, sizeof(text), SPRINT_2 "%s\n",
		    words[i].line);
		program = PARSED(context, text);
		if (program == NULL)
			continue;
		record = first_record(program);
		TEST_CHECK(context, record != NULL &&
		    record->fields.cm_op == words[i].cm_op &&
		    record->fields.sprint_op == words[i].sprint_op &&
		    record->fields.instr == words[i].instr, "%s: opcode %u, "
		    "sprint-op %u, instr 0x%04x; expected %u, %u, 0x%04x",
		    words[i].line, record != NULL ? record->fields.cm_op : 0,
		    record != NULL ? record->fields.sprint_op : 0,
		    record != NULL ? record->fields.instr : 0, words[i].cm_op,
		    words[i].sprint_op, words[i].instr);
		cm2_testprog_free(program);
	}

	/* The FPU fields, which SPRINT owns. */
	{
		cm2_testprog_t *program = PARSED(context, SPRINT_2
		    "nop fp-instr=0xabcdef fp-ld-stat=1 fp-dynamic=0\n");
		const cm2_section_record_t *record;

		if (program != NULL) {
			record = first_record(program);
			TEST_CHECK(context, record != NULL &&
			    record->fields.fp_instr == 0xabcdef &&
			    record->fields.fp_ld_stat &&
			    !record->fields.fp_dynamic, "the FPU fields did "
			    "not take their values");
			cm2_testprog_free(program);
		}
	}

	REFUSED(context, SPRINT_2 "nop mb-dev=ta\n", 3,
	    "nop takes no field 'mb-dev'");
	REFUSED(context, SPRINT_2 "nop sprint-op=lbl mb-dev=ta\n", 3,
	    "nop takes no field 'mb-dev'");
	REFUSED(context, SPRINT_2 "nop sprint-op.0=sop mb-dev=ta\n", 3,
	    "nop takes no field 'mb-dev'");
	REFUSED(context, SPRINT_2 "loada sprint-op=sop mb-dev=ta\n", 3,
	    "loada takes no field 'mb-dev'");
	REFUSED(context, SPRINT_2 "nop sprint-op=sopp\n", 3,
	    "'sopp' is not a number of 3 bits or a name");
	REFUSED(context, SPRINT_2 "nop sprint-op=sop mb-dev=te\n", 3,
	    "'te' is not a number of 3 bits or a name");
	REFUSED(context, SPRINT_2 "nop sprint-op=sop mb-pc=3 mb-pc=1\n", 3,
	    "'mb-pc' given twice");
	REFUSED(context, SPRINT_2 "nop sprint-op=rug rug-reg=16\n", 3,
	    "not a number of 4 bits");
	REFUSED(context, SPRINT_2 "nop fp-instr=0x1000000\n", 3,
	    "not a number of 24 bits");
}

/*
 * Render a bundle as its line and parse it back on a machine of sections
 * sections: the records must come back, and the line must hold text.
 */
static void
check_rendered(test_context_t *context, const cm2_bundle_t *bundle,
    uint32_t sections, const char *expected_text)
{
	char text[CM2_TESTPROG_MAX_LINE + 256], line[CM2_TESTPROG_MAX_LINE + 1];
	const cm2_bundle_t *parsed_bundle;
	cm2_testprog_t *program;
	FILE *stream;

	stream = fmemopen(line, sizeof(line), "w");
	if (!TEST_REQUIRE(context, stream != NULL, "no memory stream"))
		return;
	syntax_render_bundle(stream, bundle, sections);
	(void)fclose(stream);
	line[sizeof(line) - 1] = '\0';
	TEST_CHECK(context, strstr(line, expected_text) != NULL, "the line "
	    "\"%s\" does not hold \"%s\"", line, expected_text);
	(void)snprintf(text, sizeof(text), HEADER "machine processors %u "
	    "memory-bits 64 sections %u chip beta sprint version-2\n%s\n",
	    sections * 1024, sections, line);
	program = PARSED(context, text);
	if (program == NULL)
		return;
	parsed_bundle = first_bundle(program);
	TEST_CHECK(context, parsed_bundle != NULL, "\"%s\" is no bundle",
	    line);
	for (uint32_t s = 0; parsed_bundle != NULL && s < sections; s++) {
		TEST_CHECK(context, cm2_cycle_fields_equal(
		    &parsed_bundle->section[s].fields,
		    &bundle->section[s].fields), "section %u of \"%s\" does "
		    "not come back", s, line);
	}
	cm2_testprog_free(program);
}

/* A bundle of one SPRINT word in every one of sections sections. */
static cm2_bundle_t
word_bundle(uint32_t sections, uint8_t cm_op, uint8_t sprint_op,
    uint16_t instr)
{
	cm2_bundle_t bundle;

	bzero(&bundle, sizeof(bundle));
	bundle.clocked = (uint8_t)((1U << sections) - 1);
	for (uint32_t s = 0; s < sections; s++) {
		bundle.section[s].fields.cm_op = cm_op;
		bundle.section[s].fields.sprint_op = sprint_op;
		bundle.section[s].fields.instr = instr;
	}
	cm2_bundle_set_one_group(&bundle);
	return (bundle);
}

/*
 * The renderer names a word by its operation's layout, from the first
 * clocked section's SPRINT-OP, and the parser reads the line back to the
 * same records: words whose layout names every INSTR bit they set become
 * nop or read lines with SPRINT's names; a word with a layout's unused
 * bit set, or another section's SPRINT-OP whose INSTR bits the first
 * section's layout does not name, becomes a raw line.
 */
static void
test_rendered_names(test_context_t *context)
{
	uint16_t sop = SPRINT_RIG_SOP_FIELDS(.mb_device = SPRINT_RIG_BYPASS,
	    .mb_read = 1, .fb_device = SPRINT_RIG_TD, .fb_pc =
	    SPRINT_RIG_PC_CLEAR);
	cm2_bundle_t bundle;

	bundle = word_bundle(1, ARRAY_OP_NOP, SPRINT_RIG_SOP, sop);
	check_rendered(context, &bundle, 1, "nop fb-dev=td fb-pc=post-clear "
	    "mb-rw=read mb-dev=bypass sprint-op=sop");
	bundle = word_bundle(1, ARRAY_OP_READ, SPRINT_RIG_RUG,
	    sprint_rig_rug(false, 4, true));
	check_rendered(context, &bundle, 1, "read rug-reg=4 mb-enable=1 "
	    "sprint-op=rug");
	bundle = word_bundle(1, ARRAY_OP_NOP, SPRINT_RIG_LBH, 0xffff);
	check_rendered(context, &bundle, 1, "nop data=0xffff sprint-op=lbh");
	/* SOP's bit 9 is unused, so no name sets it. */
	bundle = word_bundle(1, ARRAY_OP_NOP, SPRINT_RIG_SOP, 0x0200);
	check_rendered(context, &bundle, 1, "raw instr=0x200 sprint-op=sop");
	/* An operation without a layout. */
	bundle = word_bundle(1, ARRAY_OP_NOP, 7, 0x0001);
	check_rendered(context, &bundle, 1, "raw instr=0x1 sprint-op=7");

	/* Sections whose words share the first section's layout's bits. */
	bundle = word_bundle(2, ARRAY_OP_NOP, SPRINT_RIG_LBL, 0x1234);
	bundle.section[1].fields.sprint_op = SPRINT_RIG_LBH;
	bundle.section[1].fields.instr = 0x5678;
	check_rendered(context, &bundle, 2, "nop data=0x1234 data.1=0x5678 "
	    "sprint-op=lbl sprint-op.1=lbh");
	/* A RUG word beside an LBL: bits 15:6 are no RUG name's. */
	bundle = word_bundle(2, ARRAY_OP_NOP, SPRINT_RIG_RUG, 0x0003);
	bundle.section[1].fields.sprint_op = SPRINT_RIG_LBL;
	bundle.section[1].fields.instr = 0xff00;
	check_rendered(context, &bundle, 2, "raw instr=0x3 instr.1=0xff00 "
	    "sprint-op=rug sprint-op.1=lbl");

	/* The FPU fields as numbers. */
	bundle = word_bundle(1, ARRAY_OP_NOP, 0, 0);
	bundle.section[0].fields.fp_instr = 0x123456;
	bundle.section[0].fields.fp_dynamic = true;
	check_rendered(context, &bundle, 1, "nop fp-instr=0x123456 "
	    "fp-dynamic=1");
}

/* --- Programs --------------------------------------------------------- */

/*
 * The core of the Paris constant on one node (design-sprint-fpu.md 6.13,
 * 7.5): LBL and LBH load the bypass register with the two halves, and an
 * SOP's memory-bus read of the bypass stores it, bits 15:0 to chip 0 and
 * 31:16 to chip 1, with the chips' check bits, so a LOADA in ECC mode
 * loads it with no error [research survey 34].
 */
static void
test_paris_constant(test_context_t *context)
{
	RUN(context, SPRINT_2
	    "cite research survey 34; design-sprint-fpu 6.4, 6.13\n"
	    "nop sprint-op=lbl data=0x5678\n"
	    "nop sprint-op=lbh data=0x1234\n"
	    "expect sprint node.bypass node=0 value=0x12345678\n"
	    "nop sprint-op=sop mb-dev=bypass mb-rw=read addr=10 "
	    "we-cntl=hi-lo\n"
	    "expect memory chip=0 row=10 data=0x5678\n"
	    "expect memory chip=1 row=10 data=0x1234\n"
	    "expect sprint control.last-word section=0 value=3\n");
}

/*
 * init sprint sets elements of the part at power-up before the first
 * bundle, a later line over an earlier, and the run starts from them;
 * expect sprint reads any element by path, the root element's key and
 * the index of the path's array of several elements.
 */
static void
test_init_expect(test_context_t *context)
{
	RUN_UNTRACED(context, HEADER "machine processors 2048 memory-bits 64 "
	    "sections 2 chip beta sprint version-2\n"
	    "init sprint node.bypass node=63 value=0x11111111\n"
	    "init sprint node.bypass node=63 value=0xcafef00d\n"
	    "init sprint node.rows node=5 index=127 value=0xffffffff\n"
	    "init sprint node.ptr node=5 index=3 value=31\n"
	    /* Memory size 1 (bits 8:7) and FB-READ-COND (bit 18). */
	    "init sprint node.config node=0 value=0x40080\n"
	    "init sprint control.captured section=1 value=1\n"
	    "init sprint block.written block=1 index=2 value=0x1\n"
	    "expect sprint node.bypass node=63 value=0xcafef00d\n"
	    "expect sprint node.rows node=5 index=127 value=0xffffffff\n"
	    "expect sprint node.rows node=5 index=126 value=0\n"
	    "expect sprint node.ptr node=5 index=3 value=31\n"
	    "expect sprint node.config node=0 value=0x40080\n"
	    "expect sprint control.captured section=1 value=1\n"
	    "expect sprint control.captured section=0 value=0\n"
	    "expect sprint block.written block=1 index=2 value=0x1\n"
	    "expect sprint control.fpu.mode section=0 value=0\n"
	    /* The memory-bus read of the bypass stores what init set. */
	    "nop sprint-op=sop mb-dev=bypass mb-rw=read addr=3 "
	    "we-cntl=hi-lo\n"
	    "expect memory chip=126 row=3 data=0xf00d\n"
	    "expect memory chip=127 row=3 data=0xcafe\n"
	    "expect sprint control.settled section=0 value=1\n");
}

/* The parser's refusals of init and expect sprint lines. */
static void
test_target_refusals(test_context_t *context)
{
	char long_path[SPRINT_PATH_MAX + 256];

	REFUSED(context, HEADER MACHINE "\n"
	    "expect sprint node.bypass node=0 value=0\n", 3,
	    "the machine line names no sprint");
	REFUSED(context, SPRINT_2 "nop\ninit sprint node.bypass node=0 "
	    "value=0\n", 4, "init sprint comes before every other init, "
	    "bundle and expect");
	REFUSED(context, SPRINT_2 "expect sprint node.bypass node=0 value=0\n"
	    "init sprint node.bypass node=0 value=0\n", 4,
	    "init sprint comes before every other init, bundle and expect");
	/*
	 * The lines apply at clock 0, before every other statement, so they
	 * may not follow lines that would seem to run first: here a clock
	 * of 5, which init sprint would otherwise settle to.
	 */
	REFUSED(context, SPRINT_2 "init counter cycle=5\n"
	    "init pipeline section=0 clocked=5\n"
	    "init sprint control.settled section=0 value=5\n", 5,
	    "init sprint comes before every other init, bundle and expect");
	REFUSED(context, SPRINT_2 "init sprint node.bypass node=0 value=1\n"
	    "strict on\n", 4, "strict comes before any init, bundle or "
	    "expect");
	/* Paths write each "_" of a schema name "-". */
	REFUSED(context, SPRINT_2 "expect sprint control.last_word section=0 "
	    "value=0\n", 3, "'last_word' is no field");
	/* A machine without FPUs has no FPU model's elements. */
	REFUSED(context, SPRINT_2 "expect sprint node.wtl3164.sr node=0 "
	    "index=2 value=0\n", 3, "the machine has no wtl3164");
	REFUSED(context, SPRINT_2 "init sprint node.wtl3132.flags node=0 "
	    "value=1\n", 3, "the machine has no wtl3132");
	REFUSED(context, SPRINT_2 "expect sprint\n", 3,
	    "expect sprint takes a field path");
	REFUSED(context, SPRINT_2 "expect sprint nodes.rows node=0 value=0\n",
	    3, "starts with 'nodes'");
	REFUSED(context, SPRINT_2 "expect sprint node.bogus node=0 value=0\n",
	    3, "'bogus' is no field");
	REFUSED(context, SPRINT_2 "expect sprint node..rows node=0 value=0\n",
	    3, "'' is no field");
	REFUSED(context, SPRINT_2 "expect sprint node.rows. node=0 value=0\n",
	    3, "'' follows a field that holds no fields");
	REFUSED(context, SPRINT_2 "expect sprint node.bypass.x node=0 "
	    "value=0\n", 3, "'x' follows a field that holds no fields");
	REFUSED(context, SPRINT_2 "expect sprint node node=0 value=0\n", 3,
	    "names an array of elements");
	REFUSED(context, SPRINT_2 "expect sprint node.wtl3164 node=0 "
	    "value=0\n", 3, "names an owner");
	REFUSED(context, SPRINT_2 "expect sprint control.fpu section=0 "
	    "value=0\n", 3, "names an owner");
	REFUSED(context, SPRINT_2 "expect sprint node.bypass node=1 value=0\n",
	    3, "node 1 is beyond the machine's 1");
	REFUSED(context, SPRINT_2 "expect sprint control.settled section=1 "
	    "value=0\n", 3, "section 1 is beyond the machine's 1");
	REFUSED(context, SPRINT_2 "expect sprint block.written block=0 "
	    "value=0\n", 3, "index= is required");
	REFUSED(context, SPRINT_2 "expect sprint node.rows node=0 index=128 "
	    "value=0\n", 3, "index 128 is beyond the array's 128 elements");
	REFUSED(context, SPRINT_2 "expect sprint node.bypass node=0 index=0 "
	    "value=0\n", 3, "takes no key 'index'");
	REFUSED(context, SPRINT_2 "expect sprint node.bypass value=0\n", 3,
	    "node= is required");
	REFUSED(context, SPRINT_2 "expect sprint node.bypass node=0\n", 3,
	    "value= is required");
	REFUSED(context, SPRINT_2 "expect sprint node.ptr node=0 index=0 "
	    "value=32\n", 3, "not a number of 5 bits");
	REFUSED(context, SPRINT_2 "expect sprint control.captured section=0 "
	    "value=2\n", 3, "not a number of 1 bits");
	REFUSED(context, SPRINT_2 "expect sprint node.bypass node=0 "
	    "section=0 value=0\n", 3, "takes no key 'section'");
	(void)snprintf(long_path, sizeof(long_path), SPRINT_2 "expect sprint "
	    "node.%0*d node=0 value=0\n", SPRINT_PATH_MAX, 0);
	REFUSED(context, long_path, 3, "longer than 63");
}

/*
 * What the parser cannot see, the run reports: init lines whose state
 * the checked restore refuses, at the first init sprint line, after
 * which the part is at power-up; and an expectation the part does not
 * meet.
 */
static void
test_run_refusals(test_context_t *context)
{
	static const struct {
		const char	*text;
		const char	*message;
	} refused[] = {
		/* Version 1 has no transposer D (design-sprint-fpu.md 5.5). */
		{ SPRINT_1 "init sprint node.bypass node=0 value=5\n"
		    "init sprint node.rows node=0 index=100 value=1\n",
		    "is a row of transposer D on a SPRINT without one" },
		{ SPRINT_1 "init sprint node.bypass node=0 value=5\n"
		    "init sprint node.ptr node=0 index=3 value=1\n",
		    "is transposer D's on a SPRINT without one" },
		/* A test mode no write leaves. */
		{ SPRINT_2 "init sprint node.bypass node=0 value=5\n"
		    "init sprint node.config node=0 value=0x200\n",
		    "sets a test mode" },
		/* Bits 15:12 of register 4 are never stored. */
		{ SPRINT_2 "init sprint node.bypass node=0 value=5\n"
		    "init sprint node.config node=0 value=0x1000\n",
		    "outside the field's values" },
		/* Every clock is 0 before the first bundle. */
		{ SPRINT_2 "init sprint node.bypass node=0 value=5\n"
		    "init sprint control.settled section=0 value=4\n",
		    "is settled to another clock than its section's" },
		{ SPRINT_2 "init sprint node.bypass node=0 value=5\n"
		    "init sprint node.ia-addr node=0 value=4\n",
		    "holds an address its section has not in flight" },
	};
	cm2_testprog_result_t result;
	run_reports_t reports;
	cm2_error_t error;
	char text[512];

	for (size_t i = 0; i < CM2_NITEMS(refused); i++) {
		(void)snprintf(text, sizeof(text), "%sexpect sprint "
		    "node.bypass node=0 value=0\n", refused[i].text);
		if (!TEST_REQUIRE_STATUS(context, run_collecting(context, text,
		    NULL, &reports, &result, &error), CM2_OK, &error))
			continue;
		TEST_CHECK(context, reports.count == 1 && reports.line == 3 &&
		    strstr(reports.first, "init sprint refused") != NULL &&
		    strstr(reports.first, refused[i].message) != NULL,
		    "case %zu: %u reports, the first at line %u: %s", i,
		    reports.count, reports.line, reports.first);
	}

	/*
	 * The refusal is reported at the first init sprint line, line 7
	 * after a blank line, a comment, a cite and strict on, though the
	 * line whose element the restore refuses is a later one.
	 */
	if (TEST_REQUIRE_STATUS(context, run_collecting(context, SPRINT_1
	    "\n"
	    "# transposer D on version 1\n"
	    "cite design-sprint-fpu.md 5.5\n"
	    "strict on\n"
	    "init sprint node.bypass node=0 value=5\n"
	    "init sprint node.ptr node=0 index=0 value=1\n"
	    "init sprint node.rows node=0 index=100 value=1\n"
	    "expect sprint node.bypass node=0 value=0\n", NULL, &reports,
	    &result, &error), CM2_OK, &error))
		TEST_CHECK(context, reports.count == 1 && reports.line == 7 &&
		    strstr(reports.first, "init sprint refused") != NULL &&
		    strstr(reports.first, "is a row of transposer D on a "
		    "SPRINT without one") != NULL, "%u reports, the first at "
		    "line %u: %s", reports.count, reports.line, reports.first);

	if (TEST_REQUIRE_STATUS(context, run_collecting(context, SPRINT_2
	    "expect sprint node.bypass node=0 value=1\n", NULL, &reports,
	    &result, &error), CM2_OK, &error))
		TEST_CHECK(context, reports.count == 1 && strstr(reports.first,
		    "expect sprint node.bypass node=0: expected 0x1, observed "
		    "0x0") != NULL, "%u reports: %s", reports.count,
		    reports.first);
}

/* --- Traces ----------------------------------------------------------- */

/*
 * The part enters the array with its init sprint lines applied, before
 * the first bundle; so a text trace of a program whose lines leave it
 * off its power-up state is refused (design-sprint-fpu.md 7.6), and the
 * run fails with that refusal before it issues anything. Init lines
 * that leave it at power-up trace as any program does.
 */
static void
test_trace_init_refused(test_context_t *context)
{
	cm2_testprog_result_t result;
	run_reports_t reports;
	cm2_error_t error;
	char *trace = NULL;
	size_t size = 0;
	FILE *stream;

	RUN_UNTRACED(context, SPRINT_2
	    "init sprint node.bypass node=0 value=1\n"
	    "expect sprint node.bypass node=0 value=1\n"
	    "nop\n");
	stream = open_memstream(&trace, &size);
	if (!TEST_REQUIRE(context, stream != NULL, "no memory stream"))
		return;
	TEST_CHECK_STATUS(context, run_collecting(context, SPRINT_2
	    "init sprint node.bypass node=0 value=1\nnop\n", stream, &reports,
	    &result, &error), CM2_ERR_UNSUPPORTED, &error);
	TEST_CHECK(context, strstr(error.message, "the init sprint lines "
	    "leave it off that state") != NULL, "the refusal says \"%s\"",
	    error.message);
	(void)fclose(stream);
	TEST_CHECK(context, size == 0, "a refused trace wrote:\n%s", trace);
	free(trace);

	RUN(context, SPRINT_2
	    "init sprint node.bypass node=0 value=0\n"
	    "nop sprint-op=lbl data=1\n"
	    "expect sprint node.bypass node=0 value=1\n");
}

/* Attach a text trace to a rig's array; false when it is refused. */
static bool
attach_trace(sprint_rig_t *rig, bool want_sense,
    cm2_array_text_trace_t *trace, FILE *stream, cm2_error_t *error)
{
	cm2_array_trace_sink_t sink;

	cm2_array_text_trace(trace, stream, want_sense, 0, &sink);
	return (cm2_array_trace_attach(rig->machine.array, &sink, error) ==
	    CM2_OK);
}

/*
 * The trace's machine line carries SPRINT's variant. A part that has
 * only settled, its clock moved by NOPs, is at power-up; one that ran a
 * word is not, even a word that left every register as it was (an LBL
 * of 0 still records its word for the adjacent-word rule).
 */
static void
test_trace_attach(test_context_t *context)
{
	cm2_array_text_trace_t trace;
	sprint_rig_t rig;
	cm2_error_t error;
	char *text = NULL;
	size_t size = 0;
	FILE *stream;

	if (!TEST_REQUIRE_STATUS(context, sprint_rig_open(&rig, 32,
	    MEMORY_BITS, 1, CM2_SPRINT_VERSION_1, context->fastpaths, &error),
	    CM2_OK, &error))
		return;
	for (int i = 0; i < 3; i++)
		TEST_CHECK_STATUS(context, sprint_rig_word(&rig,
		    SPRINT_RIG_NOP, 0, 0, 0, &error), CM2_OK, &error);
	TEST_CHECK(context, sprint_at_power_up(cm2_array_parameters(
	    rig.machine.array)), "NOPs moved SPRINT off power-up");
	stream = open_memstream(&text, &size);
	if (TEST_REQUIRE(context, stream != NULL, "no memory stream")) {
		TEST_CHECK(context, attach_trace(&rig, false, &trace, stream,
		    &error), "a settled part was refused: %s", error.message);
		TEST_CHECK_STATUS(context, cm2_array_trace_detach(
		    rig.machine.array, &error), CM2_OK, &error);
		(void)fclose(stream);
		TEST_CHECK(context, text != NULL && strstr(text, " sprint "
		    "version-1 fpu none\n") != NULL, "the machine line lacks "
		    "SPRINT's variant:\n%s", text);
		free(text);
	}

	TEST_CHECK_STATUS(context, sprint_rig_word(&rig, SPRINT_RIG_LBL, 0, 0,
	    0, &error), CM2_OK, &error);
	TEST_CHECK(context, !sprint_at_power_up(cm2_array_parameters(
	    rig.machine.array)), "an LBL left SPRINT at power-up");
	text = NULL;
	stream = open_memstream(&text, &size);
	if (TEST_REQUIRE(context, stream != NULL, "no memory stream")) {
		TEST_CHECK(context, !attach_trace(&rig, false, &trace, stream,
		    &error) && error.status == CM2_ERR_UNSUPPORTED &&
		    strstr(error.message, "sprint: off the power-up state, "
		    "the only state a machine line starts a part in") != NULL,
		    "a part off power-up was not refused: %s", error.message);
		(void)fclose(stream);
		TEST_CHECK(context, size == 0, "a refused trace wrote:\n%s",
		    text);
		free(text);
	}
	sprint_rig_close(&rig);
}

/* The shapes of the random streams' machines. */
static const struct {
	uint32_t	processors;
	uint32_t	sections;
} shapes[] = {
	{ 32, 1 }, { 96, 1 }, { 1024, 1 }, { 2048, 2 }, { 4096, 4 },
};

/* A random SOP that decode does not stop on this version. */
static uint16_t
random_sop(const sprint_rig_t *rig, array_gen_random_t *random)
{
	sprint_config_t config;
	cm2_cycle_fields_t fields;
	array_part_cycle_t slot;

	bzero(&config, sizeof(config));
	config.version = rig->version;
	config.fpu = CM2_FPU_NONE;
	config.fastpaths = cm2_fastpath_set_none();
	for (;;) {
		uint16_t instr = (uint16_t)array_gen_below(random, 0x10000);

		bzero(&fields, sizeof(fields));
		bzero(&slot, sizeof(slot));
		fields.sprint_op = SPRINT_RIG_SOP;
		fields.instr = instr;
		sprint_decode(&config, &fields, &slot);
		if (slot.action.decode_stop == ARRAY_STOP_NONE)
			return (instr);
	}
}

/*
 * One random bundle of a stream: SPRINT words of the operations the part
 * models, on a NOP or READ chip opcode; memory writes of MB reads; now
 * and then FPU fields, a NOP carrying INSTR bits, another section's word
 * or a mask of fewer sections. With any_word, the word is any SPRINT-OP
 * and INSTR, which may stop.
 */
/*
 * A stream word's kind, by a draw from 0 to KIND_DRAWS - 1: an SOP below
 * SOP_DRAWS_END, then the LBL draw, LBH up to LB_DRAWS_END, SPRINT-RUG up
 * to RUG_DRAWS_END, the NOP_INSTR_DRAW of a NOP carrying INSTR bits, and
 * a plain NOP above it.
 */
#define KIND_DRAWS		16
#define SOP_DRAWS_END		6
#define LBL_DRAW		6
#define LB_DRAWS_END		9
#define RUG_DRAWS_END		12
#define NOP_INSTR_DRAW		12

/*
 * An SOP whose MB transfer is a read of a device other than the sink
 * drives the memory bus (design-sprint-fpu.md 6.1: MB-RW bit 10, MB-DEV
 * bits 15:13), so a memory write of it stores what SPRINT drives.
 */
#define SOP_MB_READ		UINT16_C(0x0400)
#define SOP_MB_DEVICE		UINT16_C(0xe000)

static cm2_bundle_t
random_bundle(const sprint_rig_t *rig, array_gen_random_t *random,
    bool any_word)
{
	uint32_t kind = array_gen_below(random, KIND_DRAWS);
	uint32_t op = SPRINT_RIG_NOP, instr = 0, maddr, we_cntl = 0;
	cm2_bundle_t bundle;

	maddr = array_gen_below(random, MEMORY_BITS);
	if (any_word) {
		op = array_gen_below(random, 8);
		instr = array_gen_below(random, 0x10000);
	} else if (kind < SOP_DRAWS_END) {
		op = SPRINT_RIG_SOP;
		instr = random_sop(rig, random);
		if ((instr & SOP_MB_READ) != 0 &&
		    (instr & SOP_MB_DEVICE) != 0 &&
		    array_gen_one_in(random, 2))
			we_cntl = 1;
	} else if (kind < LB_DRAWS_END) {
		op = kind == LBL_DRAW ? SPRINT_RIG_LBL : SPRINT_RIG_LBH;
		instr = array_gen_below(random, 0x10000);
	} else if (kind < RUG_DRAWS_END) {
		bool read = array_gen_one_in(random, 2);
		uint32_t reg = array_gen_below(random, read ? 10 : 4);

		op = SPRINT_RIG_RUG;
		instr = sprint_rig_rug(read, reg, array_gen_one_in(random, 3));
	} else if (kind == NOP_INSTR_DRAW) {
		instr = array_gen_below(random, 0x10000);
	}
	bundle = sprint_rig_bundle(rig, op, instr, maddr, (uint8_t)we_cntl);
	if (array_gen_one_in(random, 4)) {
		for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
			bundle.section[s].fields.cm_op = ARRAY_OP_READ;
	}
	if (array_gen_one_in(random, 8)) {
		uint32_t fp_instr = array_gen_below(random, 0x1000000);
		bool ld_stat = array_gen_one_in(random, 4);
		bool dynamic = !ld_stat && array_gen_one_in(random, 4);

		for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++) {
			bundle.section[s].fields.fp_instr = fp_instr;
			bundle.section[s].fields.fp_ld_stat = ld_stat;
			bundle.section[s].fields.fp_dynamic = dynamic;
		}
	}
	if (rig->sections > 1 && array_gen_one_in(random, 6)) {
		uint32_t s = 1 + array_gen_below(random, rig->sections - 1);

		bundle.section[s].fields.sprint_op = (uint8_t)(
		    array_gen_one_in(random, 2) ? SPRINT_RIG_LBL :
		    SPRINT_RIG_LBH);
		bundle.section[s].fields.instr = (uint16_t)array_gen_below(
		    random, 0x10000);
		/* Its SPRINT drives no memory bus, so it writes no memory. */
		bundle.section[s].fields.we_cntl = 0;
	}
	if (rig->sections > 1 && array_gen_one_in(random, 8)) {
		bundle.clocked = (uint8_t)(1 + array_gen_below(random,
		    (1U << rig->sections) - 1));
		for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++) {
			if ((bundle.clocked >> s & 1) == 0)
				bzero(&bundle.section[s],
				    sizeof(bundle.section[s]));
		}
		cm2_bundle_set_one_group(&bundle);
	}
	return (bundle);
}

/*
 * Random SPRINT streams on a machine with the part, traced from a state
 * whose memory holds random words and whose clocks some NOPs have moved,
 * every other stream ending in any word, which may stop:
 * the trace replays, on the runner's own machine, to the bundles, the
 * state and the inference record the stream ran to, with the case's fast
 * paths and differentially.
 */
static void
test_traced_streams(test_context_t *context)
{
	array_gen_random_t random;

	for (uint32_t stream_index = 0; stream_index < STREAMS;
	    stream_index++) {
		size_t shape = stream_index % CM2_NITEMS(shapes);
		cm2_sprint_t version = stream_index / CM2_NITEMS(shapes) % 2 ==
		    0 ? CM2_SPRINT_VERSION_2 : CM2_SPRINT_VERSION_1;
		uint64_t seed = UINT64_C(0x7ace0000) + stream_index;
		uint64_t executed = 0, state_digest, inference_digest;
		cm2_array_text_trace_t trace;
		char *text = NULL;
		size_t size = 0;
		sprint_rig_t rig;
		cm2_error_t error;
		FILE *stream;

		array_gen_seed(&random, seed);
		if (!TEST_REQUIRE_STATUS(context, sprint_rig_open(&rig,
		    shapes[shape].processors, MEMORY_BITS,
		    shapes[shape].sections, version, context->fastpaths,
		    &error), CM2_OK, &error))
			return;
		for (uint32_t row = 0; row < 8; row++) {
			for (uint32_t n = 0; n < rig.processors / 32; n++)
				(void)sprint_rig_store(&rig, n, row,
				    (uint32_t)array_gen_next(&random),
				    array_gen_one_in(&random, 16) ? 1 : 0, 0);
		}
		for (uint32_t i = array_gen_below(&random, 3); i > 0; i--)
			(void)sprint_rig_word(&rig, SPRINT_RIG_NOP, 0, 0, 0,
			    &error);

		stream = open_memstream(&text, &size);
		if (!TEST_REQUIRE(context, stream != NULL, "no memory "
		    "stream")) {
			sprint_rig_close(&rig);
			return;
		}
		if (!attach_trace(&rig, stream_index % 2 == 1, &trace, stream,
		    &error)) {
			test_fail(context, __FILE__, __LINE__, "seed 0x%"
			    PRIx64 ": the trace was refused: %s", seed,
			    error.message);
			(void)fclose(stream);
			free(text);
			sprint_rig_close(&rig);
			continue;
		}
		for (uint32_t w = 0; w < STREAM_WORDS &&
		    cm2_array_run_state(rig.machine.array) ==
		    CM2_ARRAY_RUNNING; w++) {
			bool last = w == STREAM_WORDS - 1;
			cm2_bundle_t bundle = random_bundle(&rig, &random,
			    last && stream_index % 2 == 0);

			if (sprint_rig_run(&rig, &bundle, &error) != CM2_OK) {
				test_fail(context, __FILE__, __LINE__, "seed "
				    "0x%" PRIx64 ": %s", seed, error.message);
				break;
			}
			if (cm2_array_run_state(rig.machine.array) ==
			    CM2_ARRAY_RUNNING)
				executed++;
		}
		TEST_CHECK_STATUS(context, cm2_array_trace_detach(
		    rig.machine.array, &error), CM2_OK, &error);
		(void)fclose(stream);
		if (TEST_REQUIRE_STATUS(context, cm2_array_state_digest(
		    rig.machine.array, true, &state_digest, &error), CM2_OK,
		    &error)) {
			cm2_inference_record_t record;

			cm2_array_inferences(rig.machine.array, &record);
			inference_digest = testrun_inference_digest(&record);
			check_replay(context, __FILE__, __LINE__, text, size,
			    run_options(context), executed, state_digest,
			    inference_digest);
		}
		free(text);
		sprint_rig_close(&rig);
	}
}

/* --- The part's read path --------------------------------------------- */

/*
 * sprint_read() by path gives what the element readers give, compared
 * by struct member, after a stream that changed the part; every integer
 * and flag field of the node, control and block owners reads, and the
 * FPU model's elements, which a machine without FPUs does not have, are
 * refused.
 */
static void
test_read_by_path(test_context_t *context)
{
	array_gen_random_t random;
	sprint_control_t control;
	sprint_block_t block;
	sprint_node_t node;
	cm2_array_view_t view;
	sprint_rig_t rig;
	cm2_error_t error;
	uint64_t value;

	if (!TEST_REQUIRE_STATUS(context, sprint_rig_open(&rig, 1024,
	    MEMORY_BITS, 1, CM2_SPRINT_VERSION_2, context->fastpaths, &error),
	    CM2_OK, &error))
		return;
	array_gen_seed(&random, 0x5ead);
	for (int w = 0; w < 300 && cm2_array_run_state(rig.machine.array) ==
	    CM2_ARRAY_RUNNING; w++) {
		cm2_bundle_t bundle = random_bundle(&rig, &random, false);

		(void)sprint_rig_run(&rig, &bundle, &error);
	}
	/* The rig's readers observe, which leaves an earlier view stale. */
	if (!TEST_REQUIRE(context, sprint_rig_node(&rig, 17, &node) &&
	    sprint_rig_control(&rig, 0, &control) &&
	    sprint_rig_block(&rig, 0, &block), "the elements do not read") ||
	    !TEST_REQUIRE_STATUS(context, cm2_array_observe(rig.machine.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error)) {
		sprint_rig_close(&rig);
		return;
	}

	{
		const struct {
			const char	*path;
			uint32_t	 indices[SPRINT_PATH_INDICES];
			uint64_t	 expected;
		} reads[] = {
			{ "node.bypass", { 17 }, node.bypass },
			{ "node.condition", { 17 }, node.condition },
			{ "node.status", { 17 }, node.status },
			{ "node.config", { 17 }, node.config },
			{ "node.ras-cas", { 17 }, node.ras_cas },
			{ "node.ptr", { 17, 2 }, node.ptr[2] },
			{ "node.rows", { 17, 0 }, node.rows[0] },
			{ "node.rows", { 17, 99 }, node.rows[99] },
			{ "node.slices", { 17, 12 }, node.slices[12] },
			{ "control.settled", { 0 }, control.settled },
			{ "control.last-word", { 0 }, control.last_word },
			{ "control.last-facts", { 0 }, control.last_facts },
			{ "control.captured", { 0 }, control.captured },
			{ "control.fpu.result.clock", { 0, 1 },
			    control.fpu.result[1].clock },
			{ "block.written", { 0, 1 }, block.written[1] },
		};

		for (size_t i = 0; i < CM2_NITEMS(reads); i++) {
			value = UINT64_MAX;
			if (TEST_REQUIRE_STATUS(context, sprint_read(&view,
			    reads[i].path, reads[i].indices, &value, &error),
			    CM2_OK, &error))
				TEST_CHECK(context, value == reads[i].expected,
				    "%s: read 0x%llx, the element holds 0x%llx",
				    reads[i].path, (unsigned long long)value,
				    (unsigned long long)reads[i].expected);
		}
	}

	{
		const uint32_t indices[SPRINT_PATH_INDICES] = { 0, 0, 0 };

		TEST_CHECK_STATUS(context, sprint_read(&view,
		    "node.wtl3132.reg", indices, &value, &error),
		    CM2_ERR_INVALID, &error);
		TEST_CHECK_STATUS(context, sprint_read(&view, "node.bypass",
		    (const uint32_t[SPRINT_PATH_INDICES]){ 32 }, &value,
		    &error), CM2_ERR_INVALID, &error);
		TEST_CHECK_STATUS(context, sprint_read(&view, "node.rows",
		    (const uint32_t[SPRINT_PATH_INDICES]){ 0, 128 }, &value,
		    &error), CM2_ERR_INVALID, &error);
		TEST_CHECK_STATUS(context, sprint_read(&view, "node.nothing",
		    indices, &value, &error), CM2_ERR_INVALID, &error);
		TEST_CHECK_STATUS(context, sprint_read(&view, "node.ras_cas",
		    indices, &value, &error), CM2_ERR_INVALID, &error);
	}
	sprint_rig_close(&rig);
}

/* --- The tables behind the names -------------------------------------- */

/*
 * The INSTR layouts' table: each layout's fields are distinct bits and
 * distinct names, and every operation the part models has a layout.
 * (Each field's lying within INSTR is a static assertion in the table.)
 */
static void
test_layout_table(test_context_t *context)
{
	uint32_t fields_of[8] = { 0 };

	for (size_t i = 0; i < sprint_instr_field_count; i++) {
		const sprint_instr_field_t *a = &sprint_instr_fields[i];
		uint32_t a_bits = ((UINT32_C(1) << a->width) - 1) << a->shift;

		TEST_CHECK(context, a->op < 8 && a->width > 0, "field %s: "
		    "operation %u, width %u", a->name, a->op, a->width);
		if (a->op < 8)
			fields_of[a->op]++;
		for (size_t j = i + 1; j < sprint_instr_field_count; j++) {
			const sprint_instr_field_t *b = &sprint_instr_fields[j];
			uint32_t b_bits = ((UINT32_C(1) << b->width) - 1) <<
			    b->shift;

			if (a->op != b->op)
				continue;
			TEST_CHECK(context, (a_bits & b_bits) == 0 &&
			    strcmp(a->name, b->name) != 0, "operation %u: "
			    "fields %s and %s share bits or a name", a->op,
			    a->name, b->name);
		}
	}
	for (uint32_t op = SPRINT_RIG_SOP; op <= SPRINT_RIG_ISOP; op++)
		TEST_CHECK(context, fields_of[op] != 0, "operation %u has no "
		    "layout", op);
}

/* The FPU types, each giving a machine one FPU model's elements or none. */
static const cm2_fpu_t fpu_types[] = {
	CM2_FPU_NONE, CM2_FPU_WTL3132, CM2_FPU_WTL3164,
};

/* A walk of every path of the schema, on a machine without FPUs. */
typedef struct path_walk {
	test_context_t		*context;
	const cm2_array_view_t	*view;
	uint32_t		 processors;
	uint32_t		 sections;
	char			 path[SPRINT_PATH_MAX];
	uint32_t		 leaves;
} path_walk_t;

/* The FPU model whose owner a path passes through, or CM2_FPU_NONE. */
static cm2_fpu_t
fpu_model_of(const char *path)
{
	if (strstr(path, ".wtl3132.") != NULL)
		return (CM2_FPU_WTL3132);
	if (strstr(path, ".wtl3164.") != NULL)
		return (CM2_FPU_WTL3164);
	return (CM2_FPU_NONE);
}

/*
 * One leaf's path: its shape on a machine of each FPU type, which holds
 * the FPU model's elements on that type's machine only, and its read at
 * the last element of every array it passes on the walk's machine.
 */
static void
check_leaf(path_walk_t *walk, const cm2_schema_field_t *leaf)
{
	test_context_t *context = walk->context;
	uint32_t indices[SPRINT_PATH_INDICES] = { 0 };
	sprint_path_shape_t shape;
	cm2_fpu_t model = fpu_model_of(walk->path);
	cm2_status_t status;
	cm2_error_t error;
	uint64_t value;

	walk->leaves++;
	for (size_t f = 0; f < CM2_NITEMS(fpu_types); f++) {
		bool on_machine = model == CM2_FPU_NONE ||
		    model == fpu_types[f];

		status = sprint_path_shape(walk->path, strlen(walk->path),
		    walk->processors, walk->sections, fpu_types[f], &shape,
		    &error);
		TEST_CHECK(context, status == (on_machine ? CM2_OK :
		    CM2_ERR_INVALID), "%s with FPU type %d: %s", walk->path,
		    (int)fpu_types[f], cm2_status_name(status));
		if (status == CM2_OK)
			TEST_CHECK(context, shape.width == leaf->width,
			    "%s: width %u, the field's %u", walk->path,
			    shape.width, leaf->width);
	}
	if (model != CM2_FPU_NONE)
		return;
	if (sprint_path_shape(walk->path, strlen(walk->path),
	    walk->processors, walk->sections, CM2_FPU_NONE, &shape,
	    &error) != CM2_OK)
		return;
	indices[0] = shape.root_count - 1;
	for (uint32_t a = 0; a < shape.arrays; a++)
		indices[1 + a] = shape.count[a] - 1;
	TEST_CHECK_STATUS(context, sprint_read(walk->view, walk->path,
	    indices, &value, &error), CM2_OK, &error);
}

/*
 * Walk an owner's fields below the path of length bytes, each name with
 * "_" written "-"; the schema's nesting is shallow, and depth bounds it.
 */
static void
walk_owner(path_walk_t *walk, size_t length, const cm2_schema_field_t *fields,
    uint32_t count, uint32_t depth)
{
	if (!TEST_REQUIRE(walk->context, depth < 8, "%s nests deeper than 8",
	    walk->path))
		return;
	for (uint32_t f = 0; f < count; f++) {
		size_t name_length = strlen(fields[f].name), end;

		if (!TEST_REQUIRE(walk->context, length + 1 + name_length <
		    SPRINT_PATH_MAX, "%s.%s is longer than a path",
		    walk->path, fields[f].name))
			continue;
		walk->path[length] = '.';
		for (size_t c = 0; c < name_length; c++)
			walk->path[length + 1 + c] = fields[f].name[c] == '_' ?
			    '-' : fields[f].name[c];
		end = length + 1 + name_length;
		walk->path[end] = '\0';
		if (fields[f].kind == CM2_SCHEMA_OWNER)
			walk_owner(walk, end, fields[f].nested,
			    fields[f].nested_count, depth + 1);
		else if (fields[f].kind == CM2_SCHEMA_UINT ||
		    fields[f].kind == CM2_SCHEMA_BOOL)
			check_leaf(walk, &fields[f]);
		walk->path[length] = '\0';
	}
}

/*
 * Every integer and flag of the schema, by its path: the path resolver
 * and the reader take each, the FPU models' on their own machines only,
 * so a schema change the readers do not follow (a live field outside the
 * node owner, say) fails here rather than in a program's run.
 */
static void
test_every_path(test_context_t *context)
{
	static const struct {
		const char			*name;
		const cm2_schema_field_t	*fields;
		uint32_t			 count;
	} roots[] = {
		{ "control", sprint_control_fields,
		    SPRINT_CONTROL_FIELD_COUNT },
		{ "block", sprint_block_fields, SPRINT_BLOCK_FIELD_COUNT },
		{ "node", sprint_node_fields, SPRINT_NODE_FIELD_COUNT },
	};
	cm2_array_view_t view;
	path_walk_t walk;
	sprint_rig_t rig;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, sprint_rig_open(&rig, 2048,
	    MEMORY_BITS, 2, CM2_SPRINT_VERSION_2, context->fastpaths, &error),
	    CM2_OK, &error))
		return;
	if (!TEST_REQUIRE_STATUS(context, cm2_array_observe(rig.machine.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error)) {
		sprint_rig_close(&rig);
		return;
	}
	bzero(&walk, sizeof(walk));
	walk.context = context;
	walk.view = &view;
	walk.processors = rig.processors;
	walk.sections = rig.sections;
	for (size_t r = 0; r < CM2_NITEMS(roots); r++) {
		(void)snprintf(walk.path, sizeof(walk.path), "%s",
		    roots[r].name);
		walk_owner(&walk, strlen(walk.path), roots[r].fields,
		    roots[r].count, 0);
	}
	TEST_CHECK(context, walk.leaves > 30, "the walk found %u leaves",
	    walk.leaves);
	sprint_rig_close(&rig);
}

/*
 * The bytes of a fresh SPRINT_2 part and the bound of its saved form, as
 * the runner's machine has them: the part's charge to an unlimited
 * budget and sprint_saved_max_bytes(). False after a failure.
 */
static bool
sprint_2_charges(test_context_t *context, uint64_t *part_bytes,
    uint64_t *form_bytes)
{
	cm2_budget_limits_t limits;
	sprint_config_t config;
	cm2_budget_t budget;
	sprint_rig_t rig;
	sprint_t *sprint;
	cm2_error_t error;
	cm2_status_t status;

	if (!TEST_REQUIRE_STATUS(context, sprint_rig_open(&rig, 32,
	    MEMORY_BITS, 1, CM2_SPRINT_VERSION_2, context->fastpaths, &error),
	    CM2_OK, &error))
		return (false);
	status = sprint_config_of(cm2_array_parameters(rig.machine.array),
	    CM2_SPRINT_VERSION_2, CM2_FPU_NONE, &config, &error);
	sprint_rig_close(&rig);
	if (!TEST_REQUIRE_STATUS(context, status, CM2_OK, &error))
		return (false);

	bzero(&limits, sizeof(limits));
	limits.limit[CM2_RESOURCE_HOST_MEMORY] = CM2_BUDGET_UNLIMITED;
	cm2_budget_init(&budget, &limits);
	status = sprint_create(&config, &budget, &sprint, &error);
	if (!TEST_REQUIRE_STATUS(context, status, CM2_OK, &error))
		return (false);
	*part_bytes = cm2_budget_used(&budget, CM2_RESOURCE_HOST_MEMORY);
	*form_bytes = sprint_saved_max_bytes(sprint);
	sprint_destroy(sprint);
	return (true);
}

/*
 * The budget of a run with init sprint lines. The saved form they are
 * written through is charged while SPRINT is created, after the part's
 * own charge, so a budget with room for the part but not for the form
 * fails the run with CM2_ERR_BUDGET at the form's request, and reports
 * no refusal. The form is given back before the array is created; since
 * it is smaller than the array's own charge, the least budget a program
 * runs in is then the same with the lines and without them, which a
 * form whose charge stayed would break. One byte less fails at the
 * array's charge.
 */
static void
test_init_budget(test_context_t *context)
{
	static const char without[] = SPRINT_2
	    "expect sprint node.bypass node=0 value=0\n";
	static const char with[] = SPRINT_2
	    "init sprint node.bypass node=0 value=1\n"
	    "expect sprint node.bypass node=0 value=1\n";
	cm2_testprog_options_t options = run_options(context);
	cm2_testprog_t *bare = PARSED(context, without);
	cm2_testprog_t *initialized = PARSED(context, with);
	cm2_testprog_result_t result;
	uint64_t low = 1, high = UINT64_C(1) << 32;
	uint64_t part_bytes, form_bytes;
	run_reports_t reports;
	cm2_error_t error;
	char expected[160];

	if (bare == NULL || initialized == NULL ||
	    !sprint_2_charges(context, &part_bytes, &form_bytes)) {
		cm2_testprog_free(bare);
		cm2_testprog_free(initialized);
		return;
	}

	/* SPRINT is the machine's first charge, so the form's is second. */
	memset(&reports, 0, sizeof(reports));
	options.report = collect_report;
	options.report_self = &reports;
	options.budget_bytes = part_bytes + form_bytes - 1;
	(void)snprintf(expected, sizeof(expected), "%" PRIu64 " requested, "
	    "%" PRIu64 " of %" PRIu64 " in use", form_bytes, part_bytes,
	    options.budget_bytes);
	TEST_CHECK_STATUS(context, cm2_testprog_run(initialized, &options,
	    &result, &error), CM2_ERR_BUDGET, &error);
	TEST_CHECK(context, strstr(error.message, expected) != NULL,
	    "the run failed with \"%s\", not at the form's request (%s)",
	    error.message, expected);
	TEST_CHECK(context, reports.count == 0, "%u reports, the first: %s",
	    reports.count, reports.first);
	options = run_options(context);

	/* The least budget the program without init lines runs in. */
	while (low < high) {
		uint64_t middle = low + (high - low) / 2;

		options.budget_bytes = middle;
		if (cm2_testprog_run(bare, &options, &result, &error) ==
		    CM2_OK)
			high = middle;
		else
			low = middle + 1;
	}
	options.budget_bytes = low;
	if (TEST_REQUIRE_STATUS(context, cm2_testprog_run(initialized,
	    &options, &result, &error), CM2_OK, &error))
		TEST_CHECK(context, result.failures == 0, "%u failures in "
		    "the least budget", result.failures);
	options.budget_bytes = low - 1;
	TEST_CHECK_STATUS(context, cm2_testprog_run(initialized, &options,
	    &result, &error), CM2_ERR_BUDGET, &error);
	cm2_testprog_free(bare);
	cm2_testprog_free(initialized);
}

/* Whether a part, outside any array, holds its power-up state. */
static bool
part_at_power_up(const cm2_array_params_t *shape, sprint_t *sprint)
{
	cm2_array_params_t params = *shape;

	sprint_install(sprint, &params);
	return (sprint_at_power_up(&params));
}

/* What a budget holds before a creation that must leave it as it was. */
#define CREATE_PRECHARGE	UINT64_C(4096)

/* A budget with no limit, holding CREATE_PRECHARGE bytes; false on failure. */
static bool
precharged_budget(test_context_t *context, cm2_budget_t *budget)
{
	cm2_budget_limits_t limits;
	cm2_error_t error;

	bzero(&limits, sizeof(limits));
	limits.limit[CM2_RESOURCE_HOST_MEMORY] = CM2_BUDGET_UNLIMITED;
	cm2_budget_init(budget, &limits);
	return (TEST_REQUIRE_STATUS(context, cm2_budget_charge(budget,
	    CM2_RESOURCE_HOST_MEMORY, CREATE_PRECHARGE, &error), CM2_OK,
	    &error));
}

/*
 * sprint_create_initialized() of config and init into a budget holding
 * CREATE_PRECHARGE: CM2_ERR_INVALID with message in its text, no part
 * and the budget as it was.
 */
static void
check_refused_creation(test_context_t *context, int line,
    const sprint_config_t *config, const sprint_init_t *init,
    const char *message)
{
	cm2_budget_t budget;
	sprint_t *sprint = NULL;
	cm2_error_t error;

	if (!precharged_budget(context, &budget))
		return;
	bzero(&error, sizeof(error));
	(void)test_check_status(context, __FILE__, line,
	    sprint_create_initialized(config, &budget, init, &sprint, &error),
	    CM2_ERR_INVALID, &error);
	if (strstr(error.message, message) == NULL)
		test_fail(context, __FILE__, line, "the refusal says \"%s\", "
		    "not \"%s\"", error.message, message);
	if (sprint != NULL || cm2_budget_used(&budget,
	    CM2_RESOURCE_HOST_MEMORY) != CREATE_PRECHARGE)
		test_fail(context, __FILE__, line, "a refused creation left %s "
		    "part and %" PRIu64 " bytes in use, not %" PRIu64,
		    sprint != NULL ? "a" : "no", cm2_budget_used(&budget,
		    CM2_RESOURCE_HOST_MEMORY), CREATE_PRECHARGE);
	sprint_destroy(sprint);
}

#define REFUSED_CREATION(context, config, init, message)		\
	check_refused_creation((context), __LINE__, (config), (init),	\
	    (message))

/*
 * The element states of nodes 0 and 1 of a part outside any array, read
 * through sprint_node_state() from an array of shape made for the
 * purpose: the part installed, with its own budget. False after a
 * failure.
 */
static bool
read_nodes(test_context_t *context, const cm2_array_params_t *shape,
    sprint_t *sprint, sprint_node_t nodes[2])
{
	cm2_budget_limits_t limits;
	cm2_array_params_t params = *shape;
	cm2_array_view_t view;
	cm2_array_t *array;
	cm2_budget_t budget;
	cm2_error_t error;
	bool read;

	bzero(&limits, sizeof(limits));
	limits.limit[CM2_RESOURCE_HOST_MEMORY] = CM2_BUDGET_UNLIMITED;
	cm2_budget_init(&budget, &limits);
	params.budget = &budget;
	sprint_install(sprint, &params);
	if (!TEST_REQUIRE_STATUS(context, cm2_array_create(&params, &array,
	    &error), CM2_OK, &error))
		return (false);
	read = TEST_REQUIRE_STATUS(context, cm2_array_observe(array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error);
	for (uint32_t n = 0; read && n < 2; n++)
		read = TEST_REQUIRE_STATUS(context, sprint_node_state(&view, n,
		    &nodes[n], &error), CM2_OK, &error);
	cm2_array_destroy(array);
	return (read);
}

/*
 * SPRINT created with init lines applied, before it is in any array.
 * Applied, node 1's row 40 and node 0's status pointer read back exactly
 * through the node-state reader, every other row and pointer of both
 * nodes still 0, and the saved form's charge is given back. With no
 * assignments the part is at power-up. Each refusal creates nothing and
 * leaves a budget charged before it as it was: sizes no SPRINT has, a
 * malformed path, an index past its count, a value outside its field, a
 * state the restore's relations refuse, and a budget with room for the
 * part but not for the form.
 */
static void
test_create_initialized(test_context_t *context)
{
	sprint_assignment_t assignments[2];
	sprint_config_t config, three_sections;
	cm2_budget_limits_t limits;
	cm2_array_params_t shape;
	sprint_node_t nodes[2];
	cm2_budget_t budget;
	sprint_init_t init;
	sprint_rig_t rig;
	sprint_t *sprint;
	cm2_error_t error;
	uint64_t part_bytes;

	/* A version-1 machine's shape and configuration, from a rig. */
	if (!TEST_REQUIRE_STATUS(context, sprint_rig_open(&rig, 64,
	    MEMORY_BITS, 1, CM2_SPRINT_VERSION_1, context->fastpaths, &error),
	    CM2_OK, &error))
		return;
	shape = *cm2_array_parameters(rig.machine.array);
	if (!TEST_REQUIRE_STATUS(context, sprint_config_of(&shape,
	    CM2_SPRINT_VERSION_1, CM2_FPU_NONE, &config, &error), CM2_OK,
	    &error)) {
		sprint_rig_close(&rig);
		return;
	}
	if (!precharged_budget(context, &budget)) {
		sprint_rig_close(&rig);
		return;
	}
	if (!TEST_REQUIRE_STATUS(context, sprint_create(&config, &budget,
	    &sprint, &error), CM2_OK, &error)) {
		sprint_rig_close(&rig);
		return;
	}
	part_bytes = cm2_budget_used(&budget, CM2_RESOURCE_HOST_MEMORY) -
	    CREATE_PRECHARGE;
	sprint_destroy(sprint);

	bzero(assignments, sizeof(assignments));
	(void)snprintf(assignments[0].path, SPRINT_PATH_MAX, "node.rows");
	assignments[0].indices[0] = 1;
	assignments[0].indices[1] = 40;
	assignments[0].value = 0x01020304;
	(void)snprintf(assignments[1].path, SPRINT_PATH_MAX, "node.status-ptr");
	assignments[1].indices[0] = 0;
	assignments[1].value = 12;
	init.assignments = assignments;
	init.count = 2;

	/* Applied: exactly the assigned elements, the form's charge back. */
	if (TEST_REQUIRE_STATUS(context, sprint_create_initialized(&config,
	    &budget, &init, &sprint, &error), CM2_OK, &error)) {
		TEST_CHECK(context, cm2_budget_used(&budget,
		    CM2_RESOURCE_HOST_MEMORY) == CREATE_PRECHARGE + part_bytes,
		    "the saved form keeps a charge");
		if (read_nodes(context, &shape, sprint, nodes)) {
			TEST_CHECK(context, nodes[1].rows[40] == 0x01020304,
			    "node 1 row 40 reads 0x%08" PRIx32,
			    nodes[1].rows[40]);
			TEST_CHECK(context, nodes[0].status_ptr == 12,
			    "node 0's status pointer reads %u",
			    (unsigned int)nodes[0].status_ptr);
			TEST_CHECK(context, nodes[1].status_ptr == 0,
			    "node 1's status pointer reads %u",
			    (unsigned int)nodes[1].status_ptr);
			for (uint32_t n = 0; n < 2; n++) {
				for (uint32_t r = 0; r < 128; r++)
					TEST_CHECK(context, nodes[n].rows[r] ==
					    0 || (n == 1 && r == 40), "node %u "
					    "row %u reads 0x%08" PRIx32, n, r,
					    nodes[n].rows[r]);
				for (uint32_t t = 0; t < 4; t++)
					TEST_CHECK(context, nodes[n].ptr[t] ==
					    0, "node %u pointer %u reads %u", n,
					    t, (unsigned int)nodes[n].ptr[t]);
			}
		}
		sprint_destroy(sprint);
	}
	TEST_CHECK(context, cm2_budget_used(&budget,
	    CM2_RESOURCE_HOST_MEMORY) == CREATE_PRECHARGE, "destruction "
	    "keeps a charge");

	/* No assignments: the power-up part. */
	init.count = 0;
	if (TEST_REQUIRE_STATUS(context, sprint_create_initialized(&config,
	    &budget, &init, &sprint, &error), CM2_OK, &error)) {
		TEST_CHECK(context, part_at_power_up(&shape, sprint),
		    "a part with no assignments is off power-up");
		sprint_destroy(sprint);
	}
	init.count = 2;

	/* Sizes no SPRINT has: three sections. */
	three_sections = config;
	three_sections.sections = 3;
	REFUSED_CREATION(context, &three_sections, &init,
	    "2 nodes in 1 blocks and 3 sections is no machine's");

	/* Malformed paths. */
	(void)snprintf(assignments[1].path, SPRINT_PATH_MAX,
	    "node..status-ptr");
	REFUSED_CREATION(context, &config, &init, "node..status-ptr");
	(void)snprintf(assignments[1].path, SPRINT_PATH_MAX,
	    "nodes.status-ptr");
	REFUSED_CREATION(context, &config, &init, "nodes");
	(void)snprintf(assignments[1].path, SPRINT_PATH_MAX, "node");
	REFUSED_CREATION(context, &config, &init, "node");
	(void)snprintf(assignments[1].path, SPRINT_PATH_MAX, "node.status-ptr");

	/* Indices past their counts: node 2 of 2, row 128 of 128. */
	assignments[1].indices[0] = 2;
	REFUSED_CREATION(context, &config, &init, "node 2 of a machine of 2");
	assignments[1].indices[0] = 0;
	assignments[0].indices[1] = 128;
	REFUSED_CREATION(context, &config, &init, "rows[128] of 128");
	assignments[0].indices[1] = 40;

	/* A pointer is 5 bits. */
	assignments[1].value = 32;
	REFUSED_CREATION(context, &config, &init, "outside the field's values");
	assignments[1].value = 12;

	/* Transposer D's row on version 1: the relation refuses. */
	assignments[0].indices[1] = 96;
	REFUSED_CREATION(context, &config, &init, "transposer D");
	assignments[0].indices[1] = 40;

	/* Room for the part, none for its saved form. */
	bzero(&limits, sizeof(limits));
	limits.limit[CM2_RESOURCE_HOST_MEMORY] = part_bytes;
	cm2_budget_init(&budget, &limits);
	TEST_CHECK_STATUS(context, sprint_create_initialized(&config, &budget,
	    &init, &sprint, &error), CM2_ERR_BUDGET, &error);
	TEST_CHECK(context, sprint == NULL && cm2_budget_used(&budget,
	    CM2_RESOURCE_HOST_MEMORY) == 0, "a failed creation left a part "
	    "or a charge");
	sprint_rig_close(&rig);
}

/*
 * sprint_create_initialized() on a machine with WTL3132s: the FPU's node
 * arrays take assignments by their schema paths like SPRINT's own. R5 of
 * node 1 with its written bit applies, and R5 of node 0 stays 0; R5
 * without the written bit is refused by the unwritten-class relation
 * (fpu-power-up-zero), and the refusal creates nothing.
 */
static void
test_create_initialized_fpu(test_context_t *context)
{
	sprint_assignment_t assignments[2];
	cm2_array_params_t shape;
	sprint_config_t config;
	sprint_node_t nodes[2];
	cm2_budget_t budget;
	sprint_init_t init;
	sprint_rig_t rig;
	sprint_t *sprint;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, sprint_rig_open_fpu(&rig, 64,
	    MEMORY_BITS, 1, CM2_SPRINT_VERSION_2, CM2_FPU_WTL3132,
	    context->fastpaths, &error), CM2_OK, &error))
		return;
	shape = *cm2_array_parameters(rig.machine.array);
	if (!TEST_REQUIRE_STATUS(context, sprint_config_of(&shape,
	    CM2_SPRINT_VERSION_2, CM2_FPU_WTL3132, &config, &error), CM2_OK,
	    &error) || !precharged_budget(context, &budget)) {
		sprint_rig_close(&rig);
		return;
	}

	bzero(assignments, sizeof(assignments));
	(void)snprintf(assignments[0].path, SPRINT_PATH_MAX,
	    "control.fpu.written");
	assignments[0].value = UINT64_C(1) << (FPU_CLASS_W32_REG + 5);
	(void)snprintf(assignments[1].path, SPRINT_PATH_MAX,
	    "node.wtl3132.reg");
	assignments[1].indices[0] = 1;
	assignments[1].indices[2] = 5;
	assignments[1].value = 0x3f800000;
	init.assignments = assignments;
	init.count = 2;
	if (TEST_REQUIRE_STATUS(context, sprint_create_initialized(&config,
	    &budget, &init, &sprint, &error), CM2_OK, &error)) {
		if (read_nodes(context, &shape, sprint, nodes))
			TEST_CHECK(context, nodes[1].wtl3132[0].reg[5] ==
			    0x3f800000 && nodes[0].wtl3132[0].reg[5] == 0,
			    "R5 reads 0x%08" PRIx32 " in node 1 and 0x%08"
			    PRIx32 " in node 0", nodes[1].wtl3132[0].reg[5],
			    nodes[0].wtl3132[0].reg[5]);
		sprint_destroy(sprint);
	}

	/* The register without its written bit. */
	init.assignments = &assignments[1];
	init.count = 1;
	REFUSED_CREATION(context, &config, &init, "has not written");
	sprint_rig_close(&rig);
}

static const test_case_t cases[] = {
	TEST_CASE(test_machine_keys),
	TEST_CASE(test_config_sizes),
	TEST_CASE(test_bundle_names),
	TEST_CASE(test_rendered_names),
	TEST_CASE(test_paris_constant),
	TEST_CASE(test_init_expect),
	TEST_CASE(test_target_refusals),
	TEST_CASE(test_run_refusals),
	TEST_CASE(test_trace_init_refused),
	TEST_CASE(test_trace_attach),
	TEST_CASE(test_traced_streams),
	TEST_CASE(test_read_by_path),
	TEST_CASE(test_create_initialized),
	TEST_CASE(test_create_initialized_fpu),
	TEST_CASE(test_layout_table),
	TEST_CASE(test_every_path),
	TEST_CASE(test_init_budget),
};

int
main(void)
{
	return (test_main("sprint_programs", cases, CM2_NITEMS(cases)));
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The text trace: a trace sink that writes a run as a test program. It
 * starts with the header, the machine line and, in strict mode, "strict
 * on"; then the state at attachment as init lines, which the array hands
 * the sink as restores, and the inference record at attachment as init
 * inference lines, so that the replay starts from both. Then, in the
 * order they happen:
 * - each executed bundle as a bundle line, its cycle in a comment;
 * - the copies of a period a repeat skipped as repeat statements, split at
 *   the test-program limit of one repeat;
 * - each sample a microword took as the expect sense line that takes it,
 *   so the replay records the same sample-time inferences, and in strict
 *   mode stops at the same sample;
 * - each later restore, of the state or of the inference record, and each
 *   entry recorded for work outside the steps, as the init line that
 *   makes it;
 * - a stop as the bundle line of the stopping bundle, which executes
 *   nothing, then expect stop; after a stop the array takes no bundle and
 *   no restore of its state, so only entries of the inference record, as
 *   init inference lines, and expectations could follow it;
 * - when asked, the sense outputs after each bundle as comments. They are
 *   inspection, which records nothing, so they must not execute on replay:
 *   an expect sense line would take a sample, record the inferences it
 *   rests on and, in strict mode, stop.
 * The parser reads every line it writes, so the trace replays from the
 * traced state.
 *
 * Every line goes through finish_line(), which enforces the size bound.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <strings.h>
#include <sys/types.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/inference.h>
#include <cm2/testprog.h>

#include "array/program_syntax.h"
#include "array/testprog_impl.h"

static void	finish_line(cm2_array_text_trace_t *trace);
static cm2_status_t text_accept(void *self, const cm2_array_t *array,
		    cm2_error_t *error);
static void	text_begin(void *self, const cm2_array_t *array);
static void	text_bundle(void *self, uint64_t cycle, uint32_t sections,
		    const cm2_bundle_t *bundle);
static void	text_repeat(void *self, uint64_t cycle, uint64_t count,
		    uint32_t period, uint32_t sections,
		    const cm2_bundle_t *bundles);
static void	text_restore(void *self, const cm2_array_item_t *item,
		    uint64_t value);
static void	text_inference(void *self, cm2_inference_t inference,
		    uint64_t cycle);
static void	text_sample(void *self, uint64_t cycle, uint32_t section,
		    cm2_array_output_t output, uint16_t value);
static void	text_sense(void *self, uint64_t cycle, uint32_t section,
		    uint16_t global, uint16_t read_data, uint16_t error);
static void	text_stop(void *self, const cm2_array_stop_info_t *stop,
		    uint32_t sections, const cm2_bundle_t *bundle);

void
cm2_array_text_trace(cm2_array_text_trace_t *trace, FILE *stream,
    bool want_sense, uint64_t max_bytes, cm2_array_trace_sink_t *sink)
{
	bzero(trace, sizeof(*trace));
	trace->stream = stream;
	trace->max_bytes = max_bytes;
	bzero(sink, sizeof(*sink));
	sink->self = trace;
	sink->want_sense = want_sense;
	sink->accept = text_accept;
	sink->begin = text_begin;
	sink->restore = text_restore;
	sink->inference = text_inference;
	sink->bundle = text_bundle;
	sink->repeat = text_repeat;
	sink->sense = text_sense;
	sink->sample = text_sample;
	sink->stop = text_stop;
}

/*
 * The text trace replays on the engine-test machine its machine line
 * describes, so it takes only an array whose parts the runner builds the
 * same from that line (testprog_check_parts()): among them a SPRINT at
 * its power-up state, since the trace starts from the state at attach
 * only for the array's own items.
 */
static cm2_status_t
text_accept(void *self CM2_UNUSED, const cm2_array_t *array,
    cm2_error_t *error)
{
	cm2_error_t parts_error;

	if (testprog_check_parts(cm2_array_parameters(array), &parts_error) !=
	    CM2_OK)
		return (cm2_error_set(error, CM2_ERR_UNSUPPORTED,
		    "a text trace cannot replay this array: %s",
		    parts_error.message));
	return (CM2_OK);
}

/*
 * The header and the machine line, with every part key and SPRINT's
 * variant, so the replay machine has the traced array's parts. A machine
 * has one chip kind, which cm2_array_create() enforces, so chip 0's kind
 * is every chip's.
 */
static void
text_begin(void *self, const cm2_array_t *array)
{
	cm2_array_text_trace_t *trace = self;
	const cm2_array_params_t *params = cm2_array_parameters(array);
	const char *chip = syntax_name(&syntax_chip_kinds,
	    (uint32_t)params->chip_kinds[0]);

	trace->array = array;
	(void)fprintf(trace->stream, "cm2-array-test 1\n");
	(void)fprintf(trace->stream, "machine processors %" PRIu32
	    " memory-bits %" PRIu32 " sections %" PRIu32 " first-chip %" PRIu32
	    " chip %s", params->processors, params->memory_bits,
	    params->sections, params->first_chip,
	    chip != NULL ? chip : "unknown");
	testprog_write_part_keys(trace->stream, params);
	(void)fputc('\n', trace->stream);
	if (params->strict)
		(void)fprintf(trace->stream, "strict on\n");
	finish_line(trace);
}

/*
 * A restore as the init line that makes it. An init line for a memory
 * word sets both of its fields, taking the one not restored from the
 * array, so a word restored field by field appears as two lines; replayed
 * in order, they reach the same word.
 */
static void
text_restore(void *self, const cm2_array_item_t *item, uint64_t value)
{
	cm2_array_text_trace_t *trace = self;

	if (trace->cut)
		return;
	syntax_render_init(trace->stream, trace->array, item, value);
	finish_line(trace);
}

/* An entry of the inference record as the init line that restores it. */
static void
text_inference(void *self, cm2_inference_t inference, uint64_t cycle)
{
	cm2_array_text_trace_t *trace = self;

	if (trace->cut)
		return;
	(void)fprintf(trace->stream, "init " SYNTAX_INFERENCE_TARGET " %s "
	    SYNTAX_INFERENCE_CYCLE_KEY "=%" PRIu64 "\n",
	    cm2_inference_info(inference)->name, cycle);
	finish_line(trace);
}

static void
text_bundle(void *self, uint64_t cycle, uint32_t sections,
    const cm2_bundle_t *bundle)
{
	cm2_array_text_trace_t *trace = self;

	if (trace->cut)
		return;
	syntax_render_bundle(trace->stream, bundle, sections);
	(void)fprintf(trace->stream, "\t# cycle %" PRIu64 "\n", cycle);
	finish_line(trace);
}

/*
 * Skipped copies as repeat statements of at most the largest count one
 * takes: a period of one bundle as "repeat N bundle", a longer one as
 * "repeat N period=P" and its P bundle lines. A statement is written
 * whole before the size bound is checked, so a cut trace never ends
 * inside a period.
 */
static void
text_repeat(void *self, uint64_t cycle, uint64_t count, uint32_t period,
    uint32_t sections, const cm2_bundle_t *bundles)
{
	cm2_array_text_trace_t *trace = self;

	while (count != 0 && !trace->cut) {
		uint64_t chunk = count < CM2_TESTPROG_MAX_REPEAT ? count :
		    CM2_TESTPROG_MAX_REPEAT;
		uint64_t last_cycle = cycle + chunk * period - 1;

		if (period == 1) {
			(void)fprintf(trace->stream, "repeat %" PRIu64 " ",
			    chunk);
			syntax_render_bundle(trace->stream, &bundles[0],
			    sections);
		} else {
			(void)fprintf(trace->stream, "repeat %" PRIu64 " "
			    SYNTAX_PERIOD_KEY "=%" PRIu32, chunk, period);
		}
		(void)fprintf(trace->stream, "\t# cycles %" PRIu64 " to %"
		    PRIu64 "\n", cycle, last_cycle);
		for (uint32_t b = 0; period > 1 && b < period; b++) {
			syntax_render_bundle(trace->stream, &bundles[b],
			    sections);
			(void)fprintf(trace->stream, "\n");
		}
		finish_line(trace);
		cycle = last_cycle + 1;
		count -= chunk;
	}
}

/* The sense outputs as a comment, which the replay does not execute. */
static void
text_sense(void *self, uint64_t cycle, uint32_t section, uint16_t global,
    uint16_t read_data, uint16_t error)
{
	cm2_array_text_trace_t *trace = self;

	if (trace->cut)
		return;
	(void)fprintf(trace->stream, "# sense in cycle %" PRIu64 ": section=%"
	    PRIu32 " global=0x%x read=0x%x error=0x%x\n", cycle, section,
	    global, read_data, error);
	finish_line(trace);
}

static void
text_sample(void *self, uint64_t cycle, uint32_t section,
    cm2_array_output_t output, uint16_t value)
{
	cm2_array_text_trace_t *trace = self;

	if (trace->cut)
		return;
	(void)fprintf(trace->stream, "expect sense section=%" PRIu32
	    " %s=0x%x\t# sampled in cycle %" PRIu64 "\n", section,
	    syntax_output_names[output], value, cycle);
	finish_line(trace);
}

/*
 * A stop in a bundle: the stopping bundle's line, then expect stop. A stop
 * at a sample follows the sample's own expect sense line.
 */
static void
text_stop(void *self, const cm2_array_stop_info_t *stop, uint32_t sections,
    const cm2_bundle_t *bundle)
{
	cm2_array_text_trace_t *trace = self;

	if (trace->cut)
		return;
	if (bundle != NULL) {
		syntax_render_bundle(trace->stream, bundle, sections);
		(void)fprintf(trace->stream, "\t# cycle %" PRIu64 " stops\n",
		    stop->cycle);
	}
	(void)fprintf(trace->stream, "expect stop %s\t# cycle %" PRIu64 "\n",
	    stop->reason, stop->cycle);
	finish_line(trace);
}

/*
 * After each line: once the stream has passed max_bytes, or its position
 * cannot be told, write why the trace ends and write nothing more.
 */
static void
finish_line(cm2_array_text_trace_t *trace)
{
	off_t position;

	if (trace->max_bytes == 0 || trace->cut)
		return;
	position = ftello(trace->stream);
	if (position >= 0 && (uint64_t)position <= trace->max_bytes)
		return;
	trace->cut = true;
	if (position < 0)
		(void)fprintf(trace->stream, "# the trace ends here: its size "
		    "cannot be told\n");
	else
		(void)fprintf(trace->stream, "# the trace ends here: it "
		    "reached its %" PRIu64 "-byte limit\n", trace->max_bytes);
}

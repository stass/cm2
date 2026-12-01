/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The inspection functions (include/cm2/inspect.h): what an observer of a
 * run can learn of the machine. Each reads through the array's one
 * draining accessor, so it executes only bundles the run has issued and
 * would execute anyway, and records nothing; none can change a result.
 *
 * The import check lets this file reference cm2_array_read_lights(), one
 * of the array's restricted reads, and the picture's two readers
 * (tests/imports.txt); the include check admits the picture's header
 * here (tests/check-frontend-includes.rb).
 *
 * The statistics are the run as an observer sees it: a catalogue that
 * describes each statistic once, a function of the build alone, and
 * samples that read every value of the catalogue at one point. A glimpse
 * is one sequencer as an observer sees it: the word at its micro-address,
 * its store's last identification, its newest macroinstructions, and the
 * names of the routine and the macroinstructions from the user's symbol
 * file, reached only through the reader's lookups that return a name.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/assets.h>
#include <cm2/budget.h>
#include <cm2/error.h>
#include <cm2/inference.h>
#include <cm2/inspect.h>
#include <cm2/machine.h>
#include <cm2/microcode.h>

#include "array/array_types.h"
#include "array/part.h"
#include "core/config_keys.h"
#include "core/inspect_impl.h"
#include "core/internal.h"
#include "core/machine_impl.h"
#include "febi/febi_stops.h"
#include "frontend/frontend.h"
#include "io/fb_picture.h"
#include "seq/seq_limits.h"
#include "seq/seq_port.h"

/*
 * What a statistics sample reads from: the machine, a view of its array
 * with every queued bundle executed, and the inferences the run has
 * exercised, counted from the record read before the view was taken.
 */
typedef struct stats_source {
	cm2_machine_t		*machine;
	cm2_array_view_t	 view;
	uint64_t		 inferences;
} stats_source_t;

/* A statistic's value: of one sequencer, or of the machine (0). */
typedef cm2_status_t	stat_reader_t(const stats_source_t *source,
			    uint32_t sequencer, uint64_t *value,
			    cm2_error_t *error);

/* Where a row's value comes from. */
typedef enum stat_from {
	STAT_FROM_SEQ_REGISTER,		/* a sequencer pseudo-register */
	STAT_FROM_ARRAY_COUNTER,	/* one of the array's path counters */
	STAT_FROM_READER		/* a reader function of its own */
} stat_from_t;

/*
 * A row of the catalogue: its description and where its value comes
 * from, the one field of seq_register, array_counter and read that from
 * names.
 */
typedef struct stat_row {
	cm2_stat_info_t		 info;
	stat_from_t		 from;
	const char		*seq_register;
	cm2_array_counter_t	 array_counter;
	stat_reader_t		*read;
} stat_row_t;

static cm2_status_t	running_sequencers(const cm2_machine_t *m,
			    uint32_t *running, cm2_error_t *error);
static uint64_t		exercised_inferences(
			    const cm2_inference_record_t *record);
static cm2_status_t	read_stat(const stat_row_t *row,
			    const stats_source_t *source, uint32_t sequencer,
			    uint64_t *value, cm2_error_t *error);
static stat_reader_t	read_host_memory;
static stat_reader_t	read_inferences;
static stat_reader_t	read_warnings;
static stat_reader_t	read_macros;
static const char	*array_stop_name(uint32_t reason);
static const char	*febi_stop_name(uint32_t reason);
static const char	*funnel_stop_name(uint32_t code);
static const char	*model_name(cm2_model_t model);

/*
 * The statistics catalogue, in the order a sample gives the values. The
 * rows here are the machine's own state, read through the sequencer's
 * pseudo-registers; the modeled work cm2 counts where it commits, the
 * FIFO words each core's slots took and pushed, read the same way, and
 * the macroinstructions they started; and figures about cm2: the array's
 * path counters, the host memory the machine's budget charges, and the
 * evidence the run rests on. A FIFO level's full scale is the FIFO's
 * depth.
 */
static const stat_row_t stat_rows[] = {
	{ .info = { .name = "run-state", .title = "run state",
	    .unit = CM2_STAT_UNIT_STATE, .kind = CM2_STAT_LEVEL,
	    .origin = CM2_STAT_ORIGIN_MACHINE,
	    .group = CM2_STAT_GROUP_SEQUENCER, .per_sequencer = true },
	  .from = STAT_FROM_SEQ_REGISTER, .seq_register = "run-state" },
	{ .info = { .name = "ififo-level", .title = "input FIFO",
	    .unit = CM2_STAT_UNIT_WORDS, .kind = CM2_STAT_LEVEL,
	    .origin = CM2_STAT_ORIGIN_MACHINE,
	    .group = CM2_STAT_GROUP_SEQUENCER, .per_sequencer = true,
	    .full_scale = SEQ_FIFO_DEPTH },
	  .from = STAT_FROM_SEQ_REGISTER, .seq_register = "ififo-count" },
	{ .info = { .name = "ofifo-level", .title = "output FIFO",
	    .unit = CM2_STAT_UNIT_WORDS, .kind = CM2_STAT_LEVEL,
	    .origin = CM2_STAT_ORIGIN_MACHINE,
	    .group = CM2_STAT_GROUP_SEQUENCER, .per_sequencer = true,
	    .full_scale = SEQ_FIFO_DEPTH },
	  .from = STAT_FROM_SEQ_REGISTER, .seq_register = "ofifo-count" },
	{ .info = { .name = "ififo-words", .title = "words in",
	    .unit = CM2_STAT_UNIT_WORDS, .kind = CM2_STAT_TOTAL,
	    .origin = CM2_STAT_ORIGIN_COUNTED,
	    .group = CM2_STAT_GROUP_SEQUENCER, .per_sequencer = true },
	  .from = STAT_FROM_SEQ_REGISTER, .seq_register = "ififo-words" },
	{ .info = { .name = "ofifo-words", .title = "words to output chips",
	    .unit = CM2_STAT_UNIT_WORDS, .kind = CM2_STAT_TOTAL,
	    .origin = CM2_STAT_ORIGIN_COUNTED,
	    .group = CM2_STAT_GROUP_SEQUENCER, .per_sequencer = true },
	  .from = STAT_FROM_SEQ_REGISTER, .seq_register = "ofifo-words" },
	{ .info = { .name = "macroinstructions",
	    .title = "macroinstructions", .unit = CM2_STAT_UNIT_COUNT,
	    .kind = CM2_STAT_TOTAL, .origin = CM2_STAT_ORIGIN_COUNTED,
	    .group = CM2_STAT_GROUP_SEQUENCER, .per_sequencer = true },
	  .from = STAT_FROM_READER, .read = read_macros },
	{ .info = { .name = "cycles-skipped", .title = "cycles skipped",
	    .unit = CM2_STAT_UNIT_CYCLES, .kind = CM2_STAT_TOTAL,
	    .origin = CM2_STAT_ORIGIN_EMULATOR,
	    .group = CM2_STAT_GROUP_EMULATOR },
	  .from = STAT_FROM_ARRAY_COUNTER,
	  .array_counter = CM2_ARRAY_COUNTER_SKIPPED_CYCLES },
	{ .info = { .name = "chips-alone", .title = "one-pass bundles",
	    .unit = CM2_STAT_UNIT_CYCLES, .kind = CM2_STAT_TOTAL,
	    .origin = CM2_STAT_ORIGIN_EMULATOR,
	    .group = CM2_STAT_GROUP_EMULATOR },
	  .from = STAT_FROM_ARRAY_COUNTER,
	  .array_counter = CM2_ARRAY_COUNTER_CHIPS_ALONE_BUNDLES },
	{ .info = { .name = "drains", .title = "drains",
	    .unit = CM2_STAT_UNIT_COUNT, .kind = CM2_STAT_TOTAL,
	    .origin = CM2_STAT_ORIGIN_EMULATOR,
	    .group = CM2_STAT_GROUP_EMULATOR },
	  .from = STAT_FROM_ARRAY_COUNTER,
	  .array_counter = CM2_ARRAY_COUNTER_DRAINS },
	{ .info = { .name = "host-memory", .title = "host memory",
	    .unit = CM2_STAT_UNIT_BYTES, .kind = CM2_STAT_LEVEL,
	    .origin = CM2_STAT_ORIGIN_EMULATOR,
	    .group = CM2_STAT_GROUP_EMULATOR },
	  .from = STAT_FROM_READER, .read = read_host_memory },
	{ .info = { .name = "inferences", .title = "inferences exercised",
	    .unit = CM2_STAT_UNIT_COUNT, .kind = CM2_STAT_TOTAL,
	    .origin = CM2_STAT_ORIGIN_EMULATOR,
	    .group = CM2_STAT_GROUP_EVIDENCE },
	  .from = STAT_FROM_READER, .read = read_inferences },
	{ .info = { .name = "warnings", .title = "warnings",
	    .unit = CM2_STAT_UNIT_COUNT, .kind = CM2_STAT_TOTAL,
	    .origin = CM2_STAT_ORIGIN_EMULATOR,
	    .group = CM2_STAT_GROUP_EVIDENCE },
	  .from = STAT_FROM_READER, .read = read_warnings },
};

_Static_assert(CM2_NITEMS(stat_rows) <= CM2_STAT_ENTRIES_MAX,
    "the catalogue fits the channel's bound");

void
cm2_inspection_init(cm2_inspection_t *inspection, cm2_machine_t *machine)
{
	inspection->machine = machine;
}

uint64_t
cm2_inspect_time_ns(const cm2_inspection_t *inspection)
{
	if (inspection->machine == NULL)
		return (0);
	return (cm2_machine_now_ns(inspection->machine));
}

/*
 * The sample is taken at one view: the observe that drains the queue
 * fixes the cycle, and every light is read at that cycle in one pass;
 * the sequencers' run states are read at the same point, between two
 * advances of the machine.
 */
cm2_status_t
cm2_inspect_lights(cm2_inspection_t *inspection, cm2_lights_sample_t *sample,
    cm2_error_t *error)
{
	cm2_array_view_t view;
	cm2_status_t status;
	uint32_t chips;

	if (inspection->machine == NULL)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the handle inspects no machine"));
	status = machine_array_view(inspection->machine, &view, error);
	if (status != CM2_OK)
		return (status);
	chips = cm2_array_parameters(view.array)->processors / 16;
	if (sample->count != chips)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the sample holds %u lights, but the machine has %u",
		    sample->count, chips));
	status = cm2_array_read_lights(&view, 0, chips, sample->lights,
	    error);
	if (status != CM2_OK)
		return (status);
	status = running_sequencers(inspection->machine, &sample->running,
	    error);
	if (status != CM2_OK)
		return (status);
	sample->cycle = view.cycle;
	sample->time_ns = cm2_machine_now_ns(inspection->machine);
	return (CM2_OK);
}

/*
 * The sequencers that run: those whose run state is RUNNING, RUN set,
 * RESET clear and not held at a breakpoint, the state the machine itself
 * derives from UCSR0 (cm2_seq_run_state_t). A core halted, in reset or
 * held runs no microcode and does not count. This is the one definition
 * of a running sequencer the panel shows; that a Status panel lamp shows
 * it is an inference (the panel's reading status-lamps).
 */
static cm2_status_t
running_sequencers(const cm2_machine_t *m, uint32_t *running,
    cm2_error_t *error)
{
	uint32_t sequencers = machine_config(m)->sequencers;
	uint64_t state;
	cm2_status_t status;

	*running = 0;
	for (uint32_t x = 0; x < sequencers; x++) {
		status = cm2_machine_seq_read(m, x, "run-state", 0, &state,
		    error);
		if (status != CM2_OK)
			return (status);
		if (state == CM2_SEQ_RUN_RUNNING)
			*running |= UINT32_C(1) << x;
	}
	return (CM2_OK);
}

void
cm2_inspect_catalogue(cm2_stat_info_t *rows, uint32_t *count)
{
	for (size_t i = 0; i < CM2_NITEMS(stat_rows); i++)
		rows[i] = stat_rows[i].info;
	*count = (uint32_t)CM2_NITEMS(stat_rows);
}

uint32_t
cm2_inspect_stat_values(uint32_t sequencers)
{
	uint32_t values = 0;

	for (size_t i = 0; i < CM2_NITEMS(stat_rows); i++)
		values += stat_rows[i].info.per_sequencer ? sequencers : 1;
	return (values);
}

/*
 * One observation fixes the sample's point: the inference record's read
 * drains the queue, and the view taken after it finds the queue empty,
 * so every value is read at the view's cycle, between two advances of
 * the machine.
 */
cm2_status_t
cm2_inspect_stats(cm2_inspection_t *inspection, uint64_t *values,
    uint32_t count, cm2_stats_at_t *at, cm2_error_t *error)
{
	cm2_inference_record_t record;
	stats_source_t source;
	cm2_status_t status;
	uint32_t sequencers, expected, next;

	if (inspection->machine == NULL)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the handle inspects no machine"));
	sequencers = machine_config(inspection->machine)->sequencers;
	expected = cm2_inspect_stat_values(sequencers);
	if (count != expected)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the sample holds %u values, but the catalogue has %u on "
		    "this machine", count, expected));

	source.machine = inspection->machine;
	status = machine_inferences(source.machine, &record, error);
	if (status != CM2_OK)
		return (status);
	source.inferences = exercised_inferences(&record);
	status = machine_array_view(source.machine, &source.view, error);
	if (status != CM2_OK)
		return (status);

	next = 0;
	for (size_t i = 0; i < CM2_NITEMS(stat_rows); i++) {
		const stat_row_t *row = &stat_rows[i];
		uint32_t readings = row->info.per_sequencer ? sequencers : 1;

		for (uint32_t x = 0; x < readings; x++) {
			status = read_stat(row, &source, x, &values[next], error);
			if (status != CM2_OK)
				return (status);
			next++;
		}
	}
	at->cycle = source.view.cycle;
	at->time_ns = cm2_machine_now_ns(source.machine);
	return (CM2_OK);
}

static uint64_t
exercised_inferences(const cm2_inference_record_t *record)
{
	uint64_t exercised = 0;

	for (int i = CM2_INFERENCE_NONE + 1; i < CM2_INFERENCE_COUNT; i++) {
		if (cm2_inference_exercised(record, (cm2_inference_t)i, NULL))
			exercised++;
	}
	return (exercised);
}

/* Row row's value for sequencer sequencer, 0 for a row of the machine. */
static cm2_status_t
read_stat(const stat_row_t *row, const stats_source_t *source,
    uint32_t sequencer, uint64_t *value, cm2_error_t *error)
{
	cm2_array_item_t item;

	switch (row->from) {
	case STAT_FROM_SEQ_REGISTER:
		return (cm2_machine_seq_read(source->machine, sequencer,
		    row->seq_register, 0, value, error));
	case STAT_FROM_ARRAY_COUNTER:
		item = (cm2_array_item_t){ .kind = CM2_ARRAY_ITEM_COUNTER,
		    .field = row->array_counter };
		return (cm2_array_read(&source->view, &item, value, error));
	case STAT_FROM_READER:
		return (row->read(source, sequencer, value, error));
	}
	return (cm2_error_set(error, CM2_ERR_INTERNAL,
	    "statistic %s has no source", row->info.name));
}

static cm2_status_t
read_host_memory(const stats_source_t *source,
    uint32_t sequencer CM2_UNUSED, uint64_t *value,
    cm2_error_t *error CM2_UNUSED)
{
	*value = machine_budget_used(source->machine,
	    CM2_RESOURCE_HOST_MEMORY);
	return (CM2_OK);
}

static cm2_status_t
read_inferences(const stats_source_t *source, uint32_t sequencer CM2_UNUSED,
    uint64_t *value, cm2_error_t *error CM2_UNUSED)
{
	*value = source->inferences;
	return (CM2_OK);
}

static cm2_status_t
read_warnings(const stats_source_t *source, uint32_t sequencer CM2_UNUSED,
    uint64_t *value, cm2_error_t *error CM2_UNUSED)
{
	*value = cm2_machine_warning_count(source->machine);
	return (CM2_OK);
}

/*
 * The macroinstructions sequencer has started since built or restored.
 * cm2_machine_seq_macros() reads the count with the ring's codes, which
 * the row does not show, so codes and kept are read and left unused.
 */
static cm2_status_t
read_macros(const stats_source_t *source, uint32_t sequencer,
    uint64_t *value, cm2_error_t *error CM2_UNUSED)
{
	uint16_t codes[CM2_SEQ_MACROS_RECENT];
	uint32_t kept;

	cm2_machine_seq_macros(source->machine, sequencer, value, codes,
	    &kept);
	return (CM2_OK);
}

/*
 * The I/O part of a machine with a framebuffer, settled at a view taken
 * after every queued bundle has executed.
 */
static cm2_status_t
picture_part(cm2_inspection_t *inspection, const struct io_part **io,
    cm2_error_t *error)
{
	cm2_array_view_t view;
	const void *self;
	cm2_status_t status;

	if (inspection->machine == NULL)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the handle inspects no machine"));
	if (!machine_config(inspection->machine)->io.framebuffer)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the machine has no framebuffer"));
	status = machine_array_view(inspection->machine, &view, error);
	if (status != CM2_OK)
		return (status);
	status = array_part_settled_at(&view, CM2_ARRAY_PART_IO, &self,
	    error);
	if (status != CM2_OK)
		return (status);
	*io = self;
	return (CM2_OK);
}

cm2_status_t
cm2_inspect_picture_generation(cm2_inspection_t *inspection,
    uint64_t *generation, cm2_error_t *error)
{
	const struct io_part *io;
	cm2_status_t status;

	status = picture_part(inspection, &io, error);
	if (status != CM2_OK)
		return (status);
	*generation = io_picture_generation(io);
	return (CM2_OK);
}

cm2_status_t
cm2_inspect_picture(cm2_inspection_t *inspection, cm2_picture_t *picture,
    cm2_error_t *error)
{
	const struct io_part *io;
	cm2_status_t status;

	if (picture->rgb == NULL)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the picture has no pixel buffer"));
	status = picture_part(inspection, &io, error);
	if (status != CM2_OK)
		return (status);
	return (io_picture_render(io, picture, error));
}

/*
 * The configuration's name for a model, as a MICROCODE carries it; every
 * model the table names has one.
 */
static const char *
model_name(cm2_model_t model)
{
	const cm2_config_value_t *value;

	value = cm2_config_value_by_number(
	    cm2_config_key_spec(CM2_CONFIG_KEY_MODEL), (uint32_t)model);
	if (value == NULL)
		cm2_fatal("model %d has no name", (int)model);
	return (value->name);
}

/*
 * The glimpse reads the run state and the micro-address through the
 * sequencer's pseudo-registers, the word through the store's reader and
 * the identity from the cache that identification left and the feed from
 * the core's observed record, so it hashes nothing and drains nothing; the
 * panel takes it just after a statistics sample, at the same point
 * between two advances of the machine.
 */
cm2_status_t
cm2_inspect_microcode(cm2_inspection_t *inspection, uint32_t sequencer,
    const cm2_inspect_symbols_t *symbols, cm2_microcode_glimpse_t *glimpse,
    cm2_error_t *error)
{
	const cm2_machine_t *m = inspection->machine;
	uint16_t codes[CM2_SEQ_MACROS_RECENT];
	cm2_microword_t word;
	cm2_layout_t layout;
	uint64_t run_state, micro_address;
	cm2_status_t status;
	bool other_layout;

	bzero(glimpse, sizeof(*glimpse));
	if (m == NULL)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the handle inspects no machine"));
	if (sequencer >= machine_config(m)->sequencers)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the machine has no sequencer %u", sequencer));
	status = cm2_machine_seq_read(m, sequencer, "run-state", 0,
	    &run_state, error);
	if (status != CM2_OK)
		return (status);
	status = cm2_machine_seq_read(m, sequencer, "micro-address", 0,
	    &micro_address, error);
	if (status != CM2_OK)
		return (status);

	glimpse->time_ns = cm2_machine_now_ns(m);
	glimpse->run_state = (cm2_seq_run_state_t)run_state;
	/* Bits 17:16 select a bank, not a word: the store decodes 15:0. */
	glimpse->address = (uint16_t)(micro_address & 0xffffu);
	(void)cm2_machine_store_word(m, sequencer, glimpse->address, &word);
	(void)cm2_microword_describe(&word, glimpse->word,
	    sizeof(glimpse->word));

	/* The identity, and the layout the routine is looked up in. */
	layout = cm2_layout_for_fpu(machine_config(m)->fpu);
	if (cm2_machine_store_identified(m, sequencer, &glimpse->identity,
	    &other_layout)) {
		glimpse->flags |= CM2_GLIMPSE_IDENTIFIED;
		if (glimpse->identity.image != NULL)
			glimpse->image =
			    cm2_known_file_by_hex(glimpse->identity.image);
	}
	if (glimpse->image != NULL) {
		glimpse->flags |= CM2_GLIMPSE_KNOWN;
		glimpse->model = model_name(glimpse->image->microcode.model);
		layout = glimpse->identity.layout;
		if (other_layout)
			glimpse->flags |= CM2_GLIMPSE_OTHER_LAYOUT;
	}
	glimpse->layout = cm2_layout_name(layout);

	/*
	 * The feed: each entry carries the file's name for its code, or,
	 * without a file or a name, the code itself; never both.
	 */
	cm2_machine_seq_macros(m, sequencer, &glimpse->macros, codes,
	    &glimpse->feed);
	for (uint32_t i = 0; i < glimpse->feed; i++) {
		cm2_macro_entry_t *entry = &glimpse->entry[i];

		entry->name = symbols->symbols != NULL ?
		    cm2_symbols_name_of_code(symbols->symbols, codes[i]) : NULL;
		entry->code = entry->name != NULL ? 0 : codes[i];
	}

	/* The routine's name, with the caveat for another build's file. */
	if (symbols->symbols == NULL)
		return (CM2_OK);
	glimpse->routine = cm2_symbols_name_containing(symbols->symbols,
	    layout, glimpse->address);
	if (glimpse->routine != NULL)
		glimpse->flags |= CM2_GLIMPSE_NAMED;
	if (glimpse->image != NULL && symbols->known != NULL &&
	    !cm2_known_file_same_build(glimpse->image, symbols->known))
		glimpse->flags |= CM2_GLIMPSE_OTHER_BUILD;
	return (CM2_OK);
}

const char *
cm2_inspect_stop_name(uint32_t stop_code)
{
	uint32_t reason = CM2_STOP_CODE_REASON(stop_code);

	switch (CM2_STOP_CODE_SOURCE(stop_code)) {
	case CM2_STOP_SEQUENCER:
		return (cm2_seq_stop_name_lookup(reason));
	case CM2_STOP_ARRAY:
		return (array_stop_name(reason));
	case CM2_STOP_FEBI:
		return (febi_stop_name(reason));
	case CM2_STOP_FRONTEND:
		return (funnel_stop_name(stop_code));
	}
	return (NULL);
}

static const char *
array_stop_name(uint32_t reason)
{
	switch (reason) {
#define S(name, value, text, description, source)			\
	case (value):							\
		return (text);
	ARRAY_STOPS(S)
#undef S
	}
	return (NULL);
}

static const char *
febi_stop_name(uint32_t reason)
{
	switch (reason) {
#define S(name, value, text)						\
	case (value):							\
		return (text);
	FEBI_STOPS(S)
#undef S
	}
	return (NULL);
}

/* The funnel's own stops (frontend/frontend.h), named as their macros. */
static const char *
funnel_stop_name(uint32_t code)
{
	switch (code) {
	case FE_STOP_POSTING:
		return ("posting");
	case FE_STOP_TRACE_ALLOWANCE:
		return ("trace-allowance");
	case FE_STOP_RECORDING_WRITE:
		return ("recording-write");
	case FE_STOP_MACHINE_CONTRACT:
		return ("machine-contract");
	}
	return (NULL);
}

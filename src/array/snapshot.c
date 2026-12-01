/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The array root of a machine snapshot: runs over the canonical walk,
 * then the forms of the modeled parts whose state a schema declares.
 *
 * A run is a skip, 8 bytes, counting elements that hold 0; a count, 8
 * bytes; and count values, each in the whole bytes of its element's
 * field width, least significant first. The elements are the walk's, in
 * its order, so a value's element and width follow from its position.
 * The writer skips exactly the elements that hold 0 and makes every run
 * as long as it can up to ARRAY_SNAP_RUN_MAX values, so a state has one
 * encoding; the cap bounds the writer's buffer, since a run's count
 * precedes its values. The reader accepts any runs that cover the walk
 * exactly, and checks each run against the elements left before it
 * believes it, so no sum can wrap and no run reaches past the walk.
 *
 * After the walk, each part in part order that has the schema hooks of
 * part.h and is modeled gives its form: a length of
 * ARRAY_SNAP_PART_LENGTH_BYTES, at most the part's max_bytes, then the
 * form, which the reader hands to the part's restore hook with each
 * section's restored count of clocked bundles.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/error.h>

#include "array/array_impl.h"
#include "array/part.h"
#include "array/snapshot.h"
#include "core/internal.h"
#include "core/schema.h"
#include "snap/snap.h"

/* The bytes of a run's skip and of its count. */
#define RUN_SKIP_BYTES		8
#define RUN_COUNT_BYTES		8

/* The bytes of one element's value: its field width, in whole bytes. */
static unsigned int
value_bytes(const cm2_array_item_t *item)
{
	return ((cm2_array_field_info(item->kind, item->field)->width + 7u) /
	    8u);
}

/*
 * Put context in front of a refusal from a call the root makes and
 * return its status: "context: message".
 */
static cm2_status_t
refused_in(cm2_error_t *error, cm2_status_t status, const char *context)
{
	char message[CM2_ERROR_MESSAGE_MAX];

	if (error == NULL)
		return (status);
	bcopy(error->message, message, sizeof(message));
	return (cm2_error_set(error, status, "%s: %s", context, message));
}

/*
 * Put the element's indices in front of a refusal of its value or of the
 * run starting at it, which names its field but not where it lies. A
 * refusal of the container's bytes names its section and is left alone.
 */
static cm2_status_t
refused_at(cm2_error_t *error, cm2_status_t status,
    const cm2_array_item_t *item)
{
	char context[96];

	(void)snprintf(context, sizeof(context), "chip %" PRIu32 " row %"
	    PRIu32 " section %" PRIu32 " entry %" PRIu32, item->chip,
	    item->row, item->section, item->entry);
	return (refused_in(error, status, context));
}

/* The run being written: the zeros before it and its values. */
typedef struct run_writer {
	const cm2_schema_writer_t	*out;
	uint64_t			 skip;
	uint64_t			 count;
	uint8_t				*values;	/* the run's bytes */
	size_t				 used;
} run_writer_t;

static void
flush_run(run_writer_t *run)
{
	cm2_schema_put_u(run->out, RUN_SKIP_BYTES, run->skip);
	cm2_schema_put_u(run->out, RUN_COUNT_BYTES, run->count);
	if (run->used > 0)
		cm2_schema_put_bytes(run->out, run->values, run->used);
	run->skip = 0;
	run->count = 0;
	run->used = 0;
}

/*
 * One element: a zero extends the skip, ending the run it follows; any
 * other value joins the run, which a full run first ends.
 */
static bool
write_element(void *self, const cm2_array_item_t *item, uint64_t value)
{
	run_writer_t *run = self;
	unsigned int bytes = value_bytes(item);

	if (value == 0) {
		if (run->count > 0)
			flush_run(run);
		run->skip++;
		return (true);
	}
	if (run->count == ARRAY_SNAP_RUN_MAX)
		flush_run(run);
	for (unsigned int i = 0; i < bytes; i++)
		run->values[run->used++] = (uint8_t)(value >> (8 * i));
	run->count++;
	return (true);
}

/* A part's form in memory, at most its bound. */
typedef struct part_form {
	uint8_t	*bytes;
	size_t	 length;
	size_t	 bound;
	bool	 overflow;
} part_form_t;

static void
part_form_sink(void *self, const uint8_t *bytes, size_t length)
{
	part_form_t *form = self;

	if (length > form->bound - form->length) {
		form->overflow = true;
		return;
	}
	bcopy(bytes, form->bytes + form->length, length);
	form->length += length;
}

/* Whether part p is modeled with its state declared by a schema. */
static const cm2_array_part_ops_t *
declared_part(const cm2_array_t *array, int p)
{
	const cm2_array_part_ops_t *ops = array->params.part_ops[p];

	if (array->params.part_state[p] != CM2_ARRAY_PART_MODELED ||
	    ops == NULL || ops->encode == NULL)
		return (NULL);
	return (ops);
}

cm2_status_t
array_snapshot_write(cm2_array_t *array, const cm2_schema_writer_t *out,
    cm2_error_t *error)
{
	run_writer_t run = { .out = out };

	run.values = malloc((size_t)ARRAY_SNAP_RUN_MAX * sizeof(uint64_t));
	if (run.values == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM, "no memory "
		    "for a run's values"));
	(void)array_canonical_state(array, write_element, &run, 0);
	if (run.count > 0 || run.skip > 0)
		flush_run(&run);
	free(run.values);

	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		const cm2_array_part_ops_t *ops = declared_part(array, p);
		cm2_schema_writer_t sink;
		part_form_t form = { .length = 0 };
		const void *self;

		if (ops == NULL)
			continue;
		self = array_part_settled(array, (cm2_array_part_t)p);
		form.bound = ops->max_bytes(self);
		form.bytes = malloc(form.bound == 0 ? 1 : form.bound);
		if (form.bytes == NULL)
			return (cm2_error_set(error, CM2_ERR_NOMEM, "no "
			    "memory for part %s's form",
			    cm2_array_part_name((cm2_array_part_t)p)));
		sink.sink = part_form_sink;
		sink.self = &form;
		ops->encode(self, &sink);
		if (form.overflow || form.length > UINT32_MAX)
			cm2_fatal("array_snapshot_write: part %s's form passes "
			    "its bound of %zu bytes",
			    cm2_array_part_name((cm2_array_part_t)p),
			    form.bound);
		cm2_schema_put_u(out, ARRAY_SNAP_PART_LENGTH_BYTES,
		    form.length);
		cm2_schema_put_bytes(out, form.bytes, form.length);
		free(form.bytes);
	}
	return (CM2_OK);
}

/* The reader's place in the runs, and its first refusal. */
typedef struct run_reader {
	cm2_array_t	*array;
	snap_reader_t	*in;
	uint64_t	 remaining;	/* the walk's elements still to come */
	uint64_t	 skip_left;	/* of the current run's zeros */
	uint64_t	 count_left;	/* of the current run's values */
	cm2_status_t	 status;
	cm2_error_t	*error;
} run_reader_t;

static uint64_t
le_value(const uint8_t *bytes, unsigned int length)
{
	uint64_t value = 0;

	for (unsigned int i = 0; i < length; i++)
		value |= (uint64_t)bytes[i] << (8 * i);
	return (value);
}

/*
 * The next run's header, believed only within the elements left: a skip
 * of at most remaining and a count of at most what the skip leaves, the
 * two not both 0.
 */
static cm2_status_t
read_run_header(run_reader_t *run, const cm2_array_item_t *item)
{
	const char *kind = cm2_array_item_kind_name(item->kind);
	const char *field = cm2_array_field_info(item->kind,
	    item->field)->name;
	uint8_t header[RUN_SKIP_BYTES + RUN_COUNT_BYTES];
	uint64_t skip, count;
	cm2_status_t status;

	status = snap_section_read(run->in, header, sizeof(header),
	    run->error);
	if (status != CM2_OK)
		return (status);
	skip = le_value(header, RUN_SKIP_BYTES);
	count = le_value(header + RUN_SKIP_BYTES, RUN_COUNT_BYTES);
	if (skip == 0 && count == 0)
		return (refused_at(run->error, cm2_error_set(run->error,
		    CM2_ERR_INVALID, "an empty run at %s %s", kind, field),
		    item));
	if (skip > run->remaining || count > run->remaining - skip)
		return (refused_at(run->error, cm2_error_set(run->error,
		    CM2_ERR_INVALID, "a run of %" PRIu64 " zeros and %" PRIu64
		    " values at %s %s, past the walk's %" PRIu64 " elements "
		    "left", skip, count, kind, field, run->remaining), item));
	run->skip_left = skip;
	run->count_left = count;
	return (CM2_OK);
}

/*
 * One element of the fresh machine's walk: the snapshot's value, 0 for a
 * skipped one, restored when it differs from the fresh value. The first
 * refusal stops the walk.
 */
static bool
read_element(void *self, const cm2_array_item_t *item, uint64_t fresh)
{
	run_reader_t *run = self;
	uint8_t bytes[sizeof(uint64_t)];
	unsigned int length = value_bytes(item);
	uint64_t value = 0;

	if (run->skip_left == 0 && run->count_left == 0) {
		run->status = read_run_header(run, item);
		if (run->status != CM2_OK)
			return (false);
	}
	if (run->skip_left > 0) {
		run->skip_left--;
	} else {
		run->status = snap_section_read(run->in, bytes, length,
		    run->error);
		if (run->status != CM2_OK)
			return (false);
		value = le_value(bytes, length);
		run->count_left--;
	}
	run->remaining--;
	if (value != fresh) {
		run->status = cm2_array_restore(run->array, item, value,
		    run->error);
		if (run->status != CM2_OK) {
			run->status = refused_at(run->error, run->status, item);
			return (false);
		}
	}
	return (true);
}

/* Each section's count of clocked bundles, as the walk restored it. */
static void
restored_clocks(const cm2_array_t *array,
    uint64_t clocks[CM2_ARRAY_MAX_SECTIONS])
{
	bzero(clocks, CM2_ARRAY_MAX_SECTIONS * sizeof(clocks[0]));
	for (uint32_t s = 0; s < array->params.sections; s++) {
		cm2_array_item_t item = {
			.kind = CM2_ARRAY_ITEM_PIPELINE,
			.field = CM2_ARRAY_PIPELINE_CLOCKED,
			.section = s,
			.entry = CM2_ARRAY_PIPELINE_CLOCKED_ENTRY,
		};

		clocks[s] = array_read_item(array, &item);
	}
}

/* Read one part's length and form and restore the part from it. */
static cm2_status_t
read_part(cm2_array_t *array, snap_reader_t *in, int p,
    const cm2_array_part_ops_t *ops, const uint64_t *clocks,
    cm2_error_t *error)
{
	const char *name = cm2_array_part_name((cm2_array_part_t)p);
	char context[64];
	void *self = array->params.part_self[p];
	uint8_t prefix[ARRAY_SNAP_PART_LENGTH_BYTES];
	size_t bound = ops->max_bytes(self);
	cm2_status_t status;
	uint8_t *bytes;
	uint64_t length;

	status = snap_section_read(in, prefix, sizeof(prefix), error);
	if (status != CM2_OK)
		return (status);
	length = le_value(prefix, sizeof(prefix));
	(void)snprintf(context, sizeof(context), "part %s", name);
	if (length > bound)
		return (cm2_error_set(error, CM2_ERR_INVALID, "part "
		    "%s's form of %" PRIu64 " bytes, above its bound of %zu",
		    name, length, bound));
	bytes = malloc(length == 0 ? 1 : (size_t)length);
	if (bytes == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM, "no memory "
		    "for part %s's form", name));
	status = snap_section_read(in, bytes, (size_t)length, error);
	if (status == CM2_OK) {
		status = ops->restore(self, clocks, bytes, (size_t)length,
		    error);
		if (status != CM2_OK)
			status = refused_in(error, status, context);
	}
	free(bytes);
	return (status);
}

cm2_status_t
array_snapshot_read(cm2_array_t *array, snap_reader_t *in, cm2_error_t *error)
{
	run_reader_t run = {
		.array = array,
		.in = in,
		.remaining = array_canonical_count(array),
		.status = CM2_OK,
		.error = error,
	};
	uint64_t clocks[CM2_ARRAY_MAX_SECTIONS];
	cm2_status_t status;

	if (!array_canonical_state(array, read_element, &run, 0))
		return (run.status);
	/* Every run's elements are checked against those left, so none is. */
	if (run.remaining != 0 || run.skip_left != 0 || run.count_left != 0)
		cm2_fatal("array_snapshot_read: the walk ended with runs left");

	restored_clocks(array, clocks);
	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		const cm2_array_part_ops_t *ops = declared_part(array, p);

		if (ops == NULL)
			continue;
		status = read_part(array, in, p, ops, clocks, error);
		if (status != CM2_OK)
			return (status);
	}
	return (snap_section_close(in, error));
}

/* A canonical field's line: its names, width and the indices it uses. */
static void
field_layout(const cm2_schema_writer_t *out, cm2_array_item_kind_t kind,
    uint32_t field)
{
	const cm2_array_field_info_t *info = cm2_array_field_info(kind, field);

	cm2_schema_put_text(out, "array ");
	cm2_schema_put_text(out, cm2_array_item_kind_name(kind));
	cm2_schema_put_text(out, ".");
	cm2_schema_put_text(out, info->name);
	cm2_schema_put_text(out, " u");
	cm2_schema_put_decimal(out, info->width);
	if ((info->uses & CM2_ARRAY_USES_CHIP) != 0)
		cm2_schema_put_text(out, " chip");
	if ((info->uses & CM2_ARRAY_USES_ROW) != 0)
		cm2_schema_put_text(out, " row");
	if ((info->uses & CM2_ARRAY_USES_SECTION) != 0)
		cm2_schema_put_text(out, " section");
	if ((info->uses & CM2_ARRAY_USES_ENTRY) != 0) {
		array_index_range_t entries = array_field_entries(kind, field);

		cm2_schema_put_text(out, " entry=");
		cm2_schema_put_decimal(out, entries.first);
		cm2_schema_put_text(out, "-");
		cm2_schema_put_decimal(out, entries.end - 1);
	}
	cm2_schema_put_text(out, "\n");
}

void
array_snapshot_layout(const cm2_schema_writer_t *out,
    const cm2_array_part_ops_t *const parts[CM2_ARRAY_PART_COUNT])
{
	cm2_schema_put_text(out, "runs skip=");
	cm2_schema_put_decimal(out, RUN_SKIP_BYTES);
	cm2_schema_put_text(out, " count=");
	cm2_schema_put_decimal(out, RUN_COUNT_BYTES);
	cm2_schema_put_text(out, " value=little-endian,whole-bytes "
	    "skipped=zero order=chip,row,section,entry run-max=");
	cm2_schema_put_decimal(out, ARRAY_SNAP_RUN_MAX);
	cm2_schema_put_text(out, "\n");

	/* The walk's order: kind by kind, field by field, canonical alone. */
	for (int k = 0; k < CM2_ARRAY_ITEM_KIND_COUNT; k++) {
		cm2_array_item_kind_t kind = (cm2_array_item_kind_t)k;
		uint32_t fields = cm2_array_field_count(kind);

		for (uint32_t field = 0; field < fields; field++) {
			if (cm2_array_field_info(kind, field)->canonical)
				field_layout(out, kind, field);
		}
	}

	cm2_schema_put_text(out, "parts length=");
	cm2_schema_put_decimal(out, ARRAY_SNAP_PART_LENGTH_BYTES);
	cm2_schema_put_text(out, "\n");
	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		if (parts[p] == NULL || parts[p]->layout == NULL)
			continue;
		cm2_schema_put_text(out, "part ");
		cm2_schema_put_text(out,
		    cm2_array_part_name((cm2_array_part_t)p));
		cm2_schema_put_text(out, "\n");
		parts[p]->layout(out);
	}
}

/*
 * The saved set is the canonical walk and the parts' forms, which the
 * state digest hashes element by element and part by part; the compared
 * set adds the parts' transient fields, which their differs hooks
 * compare. The walk has no transient element.
 */
cm2_status_t
array_snapshot_differs(cm2_array_t *a, cm2_array_t *b, uint32_t set,
    bool with_memory, bool *differs, cm2_error_t *error)
{
	char unreported[CM2_ERROR_MESSAGE_MAX];
	uint64_t digest_a, digest_b;
	cm2_status_t status;

	status = cm2_array_state_digest(a, with_memory, &digest_a, error);
	if (status != CM2_OK)
		return (status);
	status = cm2_array_state_digest(b, with_memory, &digest_b, error);
	if (status != CM2_OK)
		return (status);
	*differs = digest_a != digest_b ||
	    (set == CM2_SCHEMA_COMPARED &&
	    array_parts_differ(a, b, unreported, sizeof(unreported)));
	return (CM2_OK);
}

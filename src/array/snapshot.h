/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The array root of a machine snapshot (snapshot.c): what the machine's
 * root table calls to save, restore, lay out and compare the array, the
 * parts whose state a schema declares included. Its own header, so the
 * machine reaches the root without the array's internals.
 */

#ifndef CM2_ARRAY_SNAPSHOT_H
#define CM2_ARRAY_SNAPSHOT_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/array.h>
#include <cm2/error.h>

#include "core/schema.h"
#include "snap/snap.h"

/*
 * The most values one run holds: the writer's buffer, since a run's count
 * precedes its values. A run ends at a zero element or here.
 */
#define ARRAY_SNAP_RUN_MAX		65536u

/*
 * The bytes of each part form's length, which the writer, the reader and
 * the layout's parts line all use.
 */
#define ARRAY_SNAP_PART_LENGTH_BYTES	4u

/*
 * Write the array root's payload to out: runs over the canonical walk
 * that skip exactly the zero elements, each as long as it can be up to
 * ARRAY_SNAP_RUN_MAX values, then each declared part's form after its
 * length. The array must be drained and not stopped, as a save leaves
 * it. CM2_ERR_NOMEM for a buffer; write errors are the sink's.
 */
cm2_status_t	array_snapshot_write(cm2_array_t *array,
		    const cm2_schema_writer_t *out, cm2_error_t *error);

/*
 * Read the array root's payload from the open section of in into array,
 * fresh from creation, restoring each element that differs from it
 * through cm2_array_restore() and each part's form through its restore
 * hook, then close the section. CM2_ERR_INVALID, naming the element or
 * the part, for a run that overruns the walk or is empty, a payload that
 * ends before the walk, a refused value, a part's length above its
 * bound and bytes after the last part; a part's refusal with its own
 * status, CM2_ERR_MISMATCH for a parameter. Stops at the first refusal,
 * leaving a partial state for the caller to discard.
 */
cm2_status_t	array_snapshot_read(cm2_array_t *array, snap_reader_t *in,
		    cm2_error_t *error);

/*
 * The array root's layout lines: the runs line, one line per canonical
 * field in walk order, the parts line, then for each part of parts, the
 * machine's table of part operations, that has a layout hook, its part
 * line and its lines.
 */
void		array_snapshot_layout(const cm2_schema_writer_t *out,
		    const cm2_array_part_ops_t
		    *const parts[CM2_ARRAY_PART_COUNT]);

/*
 * Whether arrays a and b, of one configuration, differ in the array
 * root's fields of set, CM2_SCHEMA_SAVED or CM2_SCHEMA_COMPARED, memory
 * included when with_memory. Fails as either array's drain fails.
 */
cm2_status_t	array_snapshot_differs(cm2_array_t *a, cm2_array_t *b,
		    uint32_t set, bool with_memory, bool *differs,
		    cm2_error_t *error);

#endif /* CM2_ARRAY_SNAPSHOT_H */

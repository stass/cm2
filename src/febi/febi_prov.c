/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The saved encoding of a provenance set, the one the state schema's
 * generated code writes and reads for a field of kind prov.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/error.h>
#include <cm2/inference.h>

#include "core/schema.h"
#include "febi/febi_prov.h"

/* A set's count and identifiers are each encoded in two bytes. */
_Static_assert(CM2_INFERENCE_COUNT <= 0x10000,
    "an inference identifier fits two bytes");

void
febi_prov_encode(const febi_prov_t *prov, const cm2_schema_writer_t *writer)
{
	uint64_t count = 0;

	for (int id = CM2_INFERENCE_NONE + 1; id < CM2_INFERENCE_COUNT; id++) {
		if (febi_prov_has(*prov, (cm2_inference_t)id))
			count++;
	}
	cm2_schema_put_u(writer, 2, count);
	for (int id = CM2_INFERENCE_NONE + 1; id < CM2_INFERENCE_COUNT; id++) {
		if (febi_prov_has(*prov, (cm2_inference_t)id))
			cm2_schema_put_u(writer, 2, (uint64_t)id);
	}
}

/*
 * The parameter preflight steps over a list by parsing it into a set it
 * discards, so it accepts exactly the lists a parse accepts. Its walk
 * therefore keeps the parse's course through every list: where a count
 * or an identifier would move it off, it stops, and the parse reports
 * the fault, never a mismatch at bytes that are not the parameter's
 * (design-state-schema.md 6.2).
 */
cm2_status_t
febi_prov_skip(cm2_schema_reader_t *reader, cm2_error_t *error)
{
	febi_prov_t discarded;

	return (febi_prov_parse(reader, &discarded, error));
}

cm2_status_t
febi_prov_parse(cm2_schema_reader_t *reader, febi_prov_t *prov,
    cm2_error_t *error)
{
	uint64_t count, id, previous = CM2_INFERENCE_NONE;
	cm2_status_t status;
	size_t left;

	*prov = febi_prov_none();
	status = cm2_schema_get_u(reader, 2, &count, error);
	if (status != CM2_OK)
		return (status);

	/*
	 * The count is bounded before the loop it drives: first by the
	 * registry, which no list outgrows wherever it lies, then by the
	 * bytes left.
	 */
	if (count > (uint64_t)CM2_INFERENCE_COUNT - 1)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "a list of %" PRIu64 " identifiers, more than the "
		    "registry's %d", count, CM2_INFERENCE_COUNT - 1));
	left = reader->length - reader->offset;
	if (count > left / 2)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "a list of %" PRIu64 " identifiers in %zu bytes", count,
		    left));

	for (uint64_t i = 0; i < count; i++) {
		status = cm2_schema_get_u(reader, 2, &id, error);
		if (status != CM2_OK)
			return (status);
		if (id == CM2_INFERENCE_NONE || id >= CM2_INFERENCE_COUNT)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "identifier %" PRIu64 ", which names no registry "
			    "entry", id));
		if (id <= previous)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "identifier %" PRIu64 " after %" PRIu64 ", not "
			    "increasing", id, previous));
		febi_prov_add(prov, (cm2_inference_t)id);
		previous = id;
	}
	return (CM2_OK);
}

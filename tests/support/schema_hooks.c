/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The hooks of the test schema's public owners (tests/support/
 * state.schema): the check hooks, relation hooks, reset hook and live
 * hook that state_gen.c calls. Each rule is the one its schema line's
 * means text states.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/error.h>
#include <cm2/inference.h>

#include "core/internal.h"
#include "core/schema.h"
#include "febi/febi_prov.h"
#include "support/schema_context.h"
#include "support/state_gen.h"

/* sample_inner.level: at most the context's level limit. */
bool
sample_inner_check_level(const schema_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	if (*element > context->level_limit) {
		*why = "above the context's level limit";
		return (false);
	}
	return (true);
}

/* sample_scratch: no cache byte above the context's cache limit. */
cm2_status_t
sample_scratch_relations_hook(const sample_scratch_t *state,
    const schema_context_t *context, cm2_error_t *error)
{
	for (uint32_t i = 0; i < 2; i++) {
		if (state->cache[i] > context->cache_limit)
			return (cm2_schema_refuse(error, "cache", i,
			    state->cache[i],
			    "above the context's cache limit"));
	}
	return (CM2_OK);
}

/* sample_inner: fast mode needs the level armed. */
cm2_status_t
sample_inner_relations_hook(const sample_inner_t *state,
    const schema_context_t *context CM2_UNUSED, cm2_error_t *error)
{
	if (state->mode == SAMPLE_MODE_FAST && !state->armed)
		return (cm2_schema_refuse(error, "mode", CM2_SCHEMA_SCALAR,
		    (uint64_t)state->mode, "fast while armed is false"));
	return (CM2_OK);
}

/* sample.tick: below the context's tick limit. */
bool
sample_check_tick(const schema_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	if (*element >= context->tick_limit) {
		*why = "not below the context's tick limit";
		return (false);
	}
	return (true);
}

/* sample.marks: never power-up-zero. */
bool
sample_check_marks(const schema_context_t *context CM2_UNUSED,
    uint32_t index CM2_UNUSED, const febi_prov_t *element, const char **why)
{
	if (febi_prov_has(*element, CM2_INFERENCE_POWER_UP_ZERO)) {
		*why = "holds power-up-zero";
		return (false);
	}
	return (true);
}

/* sample.firsts: never power-up-zero. */
bool
sample_check_firsts(const schema_context_t *context CM2_UNUSED,
    uint32_t index CM2_UNUSED, const cm2_inference_record_t *element,
    const char **why)
{
	if (cm2_inference_exercised(element, CM2_INFERENCE_POWER_UP_ZERO,
	    NULL)) {
		*why = "holds power-up-zero";
		return (false);
	}
	return (true);
}

/* sample.inner: the second element is never fast. */
bool
sample_check_inner(const schema_context_t *context CM2_UNUSED,
    uint32_t index, const sample_inner_t *element, const char **why)
{
	if (index == 1 && element->mode == SAMPLE_MODE_FAST) {
		*why = "the second element in fast mode";
		return (false);
	}
	return (true);
}

/* sample: valid needs a word in use. */
cm2_status_t
sample_relations_hook(const sample_t *state,
    const schema_context_t *context CM2_UNUSED, cm2_error_t *error)
{
	if (state->valid && state->used == 0)
		return (cm2_schema_refuse(error, "valid", CM2_SCHEMA_SCALAR, 1,
		    "set while no word is in use"));
	return (CM2_OK);
}

/* sample.marks, the one field whose power-up rule is the hook. */
void
sample_reset_hook(sample_t *state, const schema_context_t *context CM2_UNUSED,
    sample_reset_t kind)
{
	switch (kind) {
	case SAMPLE_RESET_POWER_UP:
		state->marks = febi_prov_of(CM2_INFERENCE_NEXUS_POWER_UP);
		return;
	case SAMPLE_RESET_SOFT:
		return;
	}
	cm2_fatal("sample_reset_hook: reset kind %d", (int)kind);
}

/* sample.per_section: one element per section of the context. */
uint32_t
sample_live(const schema_context_t *context, sample_field_t field)
{
	if (field == SAMPLE_FIELD_PER_SECTION)
		return (context->sections);
	cm2_fatal("sample_live: field %d has no live attribute", (int)field);
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The FEBI's state through its schema, src/febi/state.schema: the context
 * its generated functions read, the saved form's entry points, the
 * digest, and the hooks the generated code calls.
 *
 * The saved form is the encoding of febi_state_t, the Nexus part and then
 * one unit part per unit present, which the generated encoder writes and
 * the generated restore alone reads. The restore parses into a copy of
 * the machine's state, checks each element as it reads it, then the
 * relations, and replaces the machine's state only when everything
 * passed, so a refusal changes nothing; a flag is read as a byte and
 * refused unless it is 0 or 1 before any bool is formed from it.
 *
 * Every check states a property that the state of every run has. The
 * check hooks hold one element each: R2 never has both NVRAM enables
 * active, R3's clock code is one the profile accepts, a parity event
 * names a host port with a unit, and the CSR bits that store nothing
 * carry no provenance. The relation hooks hold what relates elements: the
 * empty log marks only zero bytes, a pending write commits after the
 * snapshot's time, no control the CSR holds set carries febi-local-reset,
 * a unit whose EEPROM began as a supplied image has no empty-log mark,
 * and the route R0 forms groups only sequencers in step. The reset hooks
 * give the provenance the resets leave.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <strings.h>

#include <cm2/error.h>
#include <cm2/inference.h>

#include "core/digest.h"
#include "core/internal.h"
#include "core/schema.h"
#include "febi/febi.h"
#include "febi/febi_impl.h"
#include "febi/febi_state_gen.h"
#include "febi/nexus.h"

/*
 * The caller's buffer that febi_save() fills through saved_form_sink():
 * its capacity, and how many bytes the encoder has written so far.
 */
typedef struct saved_form {
	uint8_t	*bytes;
	size_t	 capacity;
	size_t	 length;
} saved_form_t;

static void	digest_sink(void *self, const uint8_t *bytes, size_t length);
static void	saved_form_sink(void *self, const uint8_t *bytes,
		    size_t length);

_Static_assert(FEBI_UNIT == 0, "the unit a febi_t models is the first, so "
    "it is the one unit present");

void
febi_context(const febi_t *febi, uint64_t snapshot_ns,
    febi_context_t *context)
{
	bzero(context, sizeof(*context));
	context->profile = febi->profile;
	context->seq_ops = febi->seq_ops;
	context->seq = febi->seq;
	context->snapshot_ns = snapshot_ns;
	context->clock_hz = febi->clock_hz;
	context->sequencers = febi->sequencers;
	context->units = 1;
	context->host_ports = UINT32_C(1) << febi->host;
	context->eeprom_supplied[FEBI_UNIT] = febi->eeprom_supplied;
}

size_t
febi_saved_max_bytes(const febi_t *febi)
{
	febi_context_t context;

	febi_context(febi, 0, &context);
	return (febi_state_max_bytes(&context));
}

void
febi_saved_layout(const cm2_schema_writer_t *writer)
{
	febi_state_layout(writer);
}

size_t
febi_save(const febi_t *febi, uint8_t *bytes, size_t capacity)
{
	saved_form_t form = { .bytes = bytes, .capacity = capacity };
	cm2_schema_writer_t writer = { .sink = saved_form_sink, .self = &form };
	febi_context_t context;
	size_t longest;

	febi_context(febi, 0, &context);
	longest = febi_state_max_bytes(&context);
	if (capacity < longest)
		cm2_fatal("febi_save: a buffer of %zu bytes, below the longest "
		    "saved form, %zu", capacity, longest);
	febi_state_encode(&febi->state, &context, &writer);
	return (form.length);
}

/* Append to a saved form, which never outgrows the caller's buffer. */
static void
saved_form_sink(void *self, const uint8_t *bytes, size_t length)
{
	saved_form_t *form = self;

	if (length > form->capacity - form->length)
		cm2_fatal("febi_save: a saved form longer than the caller's "
		    "buffer of %zu bytes", form->capacity);
	bcopy(bytes, form->bytes + form->length, length);
	form->length += length;
}

/* The digest folds the saved form. */
uint64_t
febi_digest(const febi_t *febi)
{
	uint64_t digest = CM2_DIGEST_BASIS;
	cm2_schema_writer_t writer = { .sink = digest_sink, .self = &digest };
	febi_context_t context;

	febi_context(febi, 0, &context);
	febi_state_encode(&febi->state, &context, &writer);
	return (digest);
}

bool
febi_differs(const febi_t *a, const febi_t *b, uint32_t set)
{
	febi_context_t context;

	febi_context(a, 0, &context);
	return (febi_state_differs(&a->state, &b->state, &context, set,
	    NULL));
}

static void
digest_sink(void *self, const uint8_t *bytes, size_t length)
{
	uint64_t *digest = self;

	*digest = cm2_digest_bytes(*digest, bytes, length);
}

cm2_status_t
febi_restore(febi_t *febi, const uint8_t *bytes, size_t length,
    uint64_t snapshot_ns, cm2_error_t *error)
{
	febi_context_t context;

	febi_context(febi, snapshot_ns, &context);
	return (febi_state_restore(&febi->state, &context, bytes, length,
	    error));
}

/*
 * R2's NVRAM chip and output enables are active low; a run never leaves
 * both active, since a write that would is the nvram stop.
 */
bool
nexus_state_check_r2(const febi_context_t *context CM2_UNUSED,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	if ((*element & NEXUS_R2_POWERED_DOWN) == 0) {
		*why = "the NVRAM's chip and output enables are both active";
		return (false);
	}
	return (true);
}

/* R3 holds a clock code the profile accepts at the machine's clock. */
bool
nexus_state_check_r3(const febi_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	uint32_t clock_code = (uint32_t)((*element & NEXUS_R3_CLOCK_MASK) >>
	    NEXUS_R3_CLOCK_SHIFT);

	if (!cm2_timing_clock_request_ok(context->profile, context->clock_hz,
	    clock_code)) {
		*why = "a clock code the timing profile refuses";
		return (false);
	}
	return (true);
}

/* A parity event happens only on a host port that has a FEBI unit. */
bool
nexus_state_check_parity_events(const febi_context_t *context,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	if ((*element & ~(uint64_t)context->host_ports) != 0) {
		*why = "names a host port without a FEBI unit";
		return (false);
	}
	return (true);
}

/*
 * The provenance of nexus-power-up. R0 and R1 carry none: both readings
 * the inference weighs, cmpowerup's initialized state and the
 * diagnostic's electrical one, give them the same values (R0 zero apart
 * from the host bits it generates on reads, R1 zero). R2 and R3, where
 * the readings differ, carry the inference until a write replaces them,
 * and R2, whose NVRAM enables the electrical reading turns on, also
 * nexus-nvram-enable.
 */
void
nexus_state_reset_hook(nexus_state_t *state,
    const febi_context_t *context CM2_UNUSED, nexus_state_reset_t kind)
{
	switch (kind) {
	case NEXUS_STATE_RESET_POWER_UP:
		state->r2_prov = febi_prov_of(CM2_INFERENCE_NEXUS_POWER_UP);
		febi_prov_add(&state->r2_prov,
		    CM2_INFERENCE_NEXUS_NVRAM_ENABLE);
		state->r3_prov = febi_prov_of(CM2_INFERENCE_NEXUS_POWER_UP);
		return;
	}
	cm2_fatal("nexus_state_reset_hook: reset kind %d", (int)kind);
}

/*
 * The EEPROM's relations. A byte keeps the empty log's mark only while it
 * holds the log's zero: writing it removes the mark. A snapshot is taken
 * after every event due by its time has run, so a pending write commits
 * after the snapshot's time.
 */
cm2_status_t
febi_eeprom_state_relations_hook(const febi_eeprom_state_t *state,
    const febi_context_t *context, cm2_error_t *error)
{
	char why[CM2_ERROR_MESSAGE_MAX];

	for (uint32_t i = 0; i < FEBI_EEPROM_BYTES; i++) {
		if (!febi_eeprom_empty_log_byte(state, i) ||
		    state->bytes[i] == 0)
			continue;
		(void)snprintf(why, sizeof(why), "marks byte %" PRIu32 " as "
		    "the empty log's zero, but it holds 0x%02x", i,
		    state->bytes[i]);
		return (cm2_schema_refuse_element(error, "empty_log",
		    CM2_SCHEMA_SCALAR, why));
	}
	if (state->pending && state->pending_due_ns <= context->snapshot_ns) {
		(void)snprintf(why, sizeof(why), "a pending write that commits "
		    "at or before the snapshot's time, %" PRIu64 " ns",
		    context->snapshot_ns);
		return (cm2_schema_refuse(error, "pending_due_ns",
		    CM2_SCHEMA_SCALAR, state->pending_due_ns, why));
	}
	return (CM2_OK);
}

/* A CSR bit that stores nothing, which no value can rest on. */
bool
febi_unit_state_check_csr_prov(const febi_context_t *context CM2_UNUSED,
    uint32_t index, const febi_prov_t *element, const char **why)
{
	if ((FEBI_CSR_UNSTORED >> index & 1) != 0 &&
	    !febi_prov_empty(*element)) {
		*why = "nonempty for a CSR bit that stores nothing";
		return (false);
	}
	return (true);
}

/*
 * No stored control the CSR holds set carries febi-local-reset.
 * Construction and a bus reset leave every control zero when they mark
 * it, and a write that sets a control replaces its provenance, so no run
 * leaves such a state. febi_decide() compares a decision under the
 * stored controls with the decision under the set-up word, taking each
 * marked control's stored value as the reset reading's zero. A marked
 * control held set is neither reading, and a result under it could rest
 * on the entry unrecorded: limit code 5 marked as the reset's would
 * accept a wait after the set-up word's code 2 has expired.
 */
cm2_status_t
febi_unit_state_relations_hook(const febi_unit_state_t *state,
    const febi_context_t *context CM2_UNUSED, cm2_error_t *error)
{
	uint32_t held = state->csr & FEBI_CSR_STORED_CONTROLS;
	char why[CM2_ERROR_MESSAGE_MAX];

	for (uint32_t bit = 0; bit < 32; bit++) {
		if ((held >> bit & 1) == 0 || !febi_prov_has(
		    state->csr_prov[bit], CM2_INFERENCE_FEBI_LOCAL_RESET))
			continue;
		(void)snprintf(why, sizeof(why), "%s on a control the CSR "
		    "holds set",
		    cm2_inference_info(CM2_INFERENCE_FEBI_LOCAL_RESET)->name);
		return (cm2_schema_refuse_element(error, "csr_prov", bit,
		    why));
	}
	return (CM2_OK);
}

/*
 * The provenance the resets leave (febi-local-reset), and the soft
 * reset's CSR. Power-up and a VME bus reset leave the same local state,
 * with the same marks, and neither records the entry: the stored
 * controls, the vector and the retained transaction state carry it until
 * a write or a transfer replaces them, and the latches carry nothing,
 * since both candidate states of a reset clear them. A soft reset
 * records the entry at once, so what it clears carries nothing; it clears
 * the latches and keeps the controls the write that pulsed it stored.
 * The schema's rules zero the values themselves.
 */
void
febi_unit_state_reset_hook(febi_unit_state_t *state,
    const febi_context_t *context CM2_UNUSED, febi_unit_state_reset_t kind)
{
	febi_prov_t local_reset = febi_prov_of(CM2_INFERENCE_FEBI_LOCAL_RESET);

	switch (kind) {
	case FEBI_UNIT_STATE_RESET_POWER_UP:
	case FEBI_UNIT_STATE_RESET_LOCAL:
		for (uint32_t bit = 0; bit < 32; bit++) {
			if ((FEBI_CSR_STORED_CONTROLS >> bit & 1) != 0)
				state->csr_prov[bit] = local_reset;
			else
				state->csr_prov[bit] = febi_prov_none();
		}
		febi_lanes_set_prov(state->vector_prov, UINT32_MAX,
		    local_reset);
		febi_lanes_set_prov(state->data_prov, UINT32_MAX, local_reset);
		state->select_prov = local_reset;
		state->parity_prov = local_reset;
		state->valid_prov = local_reset;
		state->disabled_prov = local_reset;
		return;
	case FEBI_UNIT_STATE_RESET_SOFT:
		state->csr &= ~FEBI_CSR_CONDITIONS;
		for (uint32_t bit = 0; bit < 32; bit++) {
			if ((FEBI_CSR_CONDITIONS >> bit & 1) != 0)
				state->csr_prov[bit] = febi_prov_none();
		}
		return;
	}
	cm2_fatal("febi_unit_state_reset_hook: reset kind %d", (int)kind);
}

/*
 * The units present, counted as the generated functions count them: the
 * live hook's count, which never passes the units the state and the
 * context hold.
 */
static uint32_t
units_present(const febi_context_t *context)
{
	uint32_t units = febi_state_live(context, FEBI_STATE_FIELD_UNITS);

	if (units > CM2_FEBI_UNITS_MAX)
		cm2_fatal("febi_state: %u units present, beyond %u", units,
		    CM2_FEBI_UNITS_MAX);
	return (units);
}

/*
 * The first byte of an EEPROM that its empty log marks, or
 * FEBI_EEPROM_BYTES when it marks none.
 */
static uint32_t
first_marked_byte(const febi_eeprom_state_t *eeprom)
{
	for (uint32_t i = 0; i < FEBI_EEPROM_BYTES; i++) {
		if (febi_eeprom_empty_log_byte(eeprom, i))
			return (i);
	}
	return (FEBI_EEPROM_BYTES);
}

/*
 * The relations that need the whole machine. A unit whose EEPROM began as
 * a supplied image never marks a byte as the empty log's. The route is
 * derived state, formed from R0, and a state whose route groups
 * sequencers that are out of step is one no run leaves.
 */
cm2_status_t
febi_state_relations_hook(const febi_state_t *state,
    const febi_context_t *context, cm2_error_t *error)
{
	uint32_t units = units_present(context);
	febi_prov_t unused = febi_prov_none();
	char why[CM2_ERROR_MESSAGE_MAX];
	cm2_nexus_route_t route;
	cm2_seq_skew_t skew;
	cm2_status_t status;
	uint32_t marked;

	for (uint32_t u = 0; u < units; u++) {
		if (!context->eeprom_supplied[u])
			continue;
		marked = first_marked_byte(&state->units[u].eeprom);
		if (marked == FEBI_EEPROM_BYTES)
			continue;
		/*
		 * The path is built from the inside out: the element, then
		 * each owner around it, giving units[u].eeprom.empty_log.
		 */
		(void)snprintf(why, sizeof(why), "marks byte %" PRIu32
		    " as the empty log's, but the unit's EEPROM image was "
		    "supplied", marked);
		status = cm2_schema_refuse_element(error, "empty_log",
		    CM2_SCHEMA_SCALAR, why);
		status = cm2_schema_nest(error, status, "eeprom",
		    CM2_SCHEMA_SCALAR);
		return (cm2_schema_nest(error, status, "units", u));
	}

	(void)nexus_r0(&state->nexus, context->sequencers, &route, &unused);
	if (!context->seq_ops->route_in_step(context->seq, &route, &skew)) {
		(void)snprintf(why, sizeof(why), "R0's route joins sequencers "
		    "0x%02x, which are not in step: sequencer %u and sequencer "
		    "%u differ in %s", skew.cores, skew.first, skew.other,
		    skew.line != NULL ? skew.line : "?");
		/* Inside out again: nexus.r0. */
		status = cm2_schema_refuse(error, "r0", CM2_SCHEMA_SCALAR,
		    state->nexus.r0, why);
		return (cm2_schema_nest(error, status, "nexus",
		    CM2_SCHEMA_SCALAR));
	}
	return (CM2_OK);
}

/* The units present. */
uint32_t
febi_state_live(const febi_context_t *context, febi_state_field_t field)
{
	if (field == FEBI_STATE_FIELD_UNITS)
		return (context->units);
	cm2_fatal("febi_state_live: field %d has no live attribute",
	    (int)field);
}

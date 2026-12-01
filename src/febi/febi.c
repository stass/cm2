/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The FEBI unit: construction, the local registers (CSR, vector, last
 * HBUS data, HSTAT), the condition latches and the interrupt request
 * derived from them, resets and events. The HBUS transfers are in bus.c,
 * the EEPROM in eeprom.c, the Nexus registers in nexus.c, and the state's
 * save, restore, digest and the hooks of its schema in state.c.
 *
 * The CSR's high byte holds latched conditions, distinct from the live
 * lines HSTAT reports. FIFO and CM-exception latches sample the live
 * lines after every access and after every slot that changes them, so a
 * condition still true sets its latch again after the guest clears it
 * (febi-condition-level); the access, timeout and parity latches set on
 * their transaction events. The interrupt request is never stored: it is
 * derived from the CSR's level, master enable, enables and latches
 * whenever it is asked for (febi-irq-latched), so no path can leave it
 * stale.
 *
 * Every access first records the inferences its result and effects rest
 * on, through febi_record_or_stop(), then changes state. In strict mode it
 * stops instead, so a strict stop always precedes the change it refuses.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/error.h>
#include <cm2/inference.h>
#include <cm2/sha256.h>

#include "core/internal.h"
#include "febi/febi.h"
#include "febi/febi_impl.h"
#include "febi/febi_state_gen.h"
#include "febi/nexus.h"

/* An interrupt source: a CSR condition latch and its enable. */
typedef struct interrupt_source {
	uint32_t	condition;
	uint32_t	enable;
} interrupt_source_t;

/* HBUS dirty has no enable and requests no interrupt (manual 10.2). */
static const interrupt_source_t interrupt_sources[] = {
	{ FEBI_CSR_INPUT_EMPTY, FEBI_CSR_ENABLE_INPUT_EMPTY },
	{ FEBI_CSR_INPUT_READY, FEBI_CSR_ENABLE_INPUT_READY },
	{ FEBI_CSR_OUTPUT_READY, FEBI_CSR_ENABLE_OUTPUT_READY },
	{ FEBI_CSR_ACCESS_ERROR, FEBI_CSR_ENABLE_ACCESS },
	{ FEBI_CSR_TIMEOUT, FEBI_CSR_ENABLE_TIMEOUT },
	{ FEBI_CSR_PARITY_ERROR, FEBI_CSR_ENABLE_PARITY },
	{ FEBI_CSR_CM_EXCEPTION, FEBI_CSR_ENABLE_EXCEPTION },
};

/* HSTAT's lanes: bits 7:0 hold the lines and errors, 15:8 the metadata. */
#define HSTAT_STATUS_LANE	UINT32_C(0x000000ff)
#define HSTAT_METADATA_LANE	UINT32_C(0x0000ff00)

/*
 * A latch the live lines set (febi-condition-level): the FIFO and
 * CM-exception conditions, each with its line's value and provenance.
 */
typedef struct line_condition {
	febi_line_t	line;
	uint32_t	condition;	/* the CSR latch */
} line_condition_t;

#define LINE_CONDITIONS		4

/* The inputs of the interrupt request: the latches and their provenance. */
typedef struct request_inputs {
	const febi_prov_t	*csr_prov;
	uint32_t		 latches;
} request_inputs_t;

static bool	csr_write(febi_t *febi, const febi_decoded_t *decoded,
		    uint32_t written, febi_prov_t needed, febi_stop_t *stop);
static uint32_t	csr_read_value(const febi_t *febi, uint32_t lane_mask,
		    febi_prov_t *prov);
static uint64_t	decide_bits(uint32_t controls, const void *arg,
		    febi_prov_t *rests_on);
static uint64_t	decide_disable_on_error(uint32_t controls, const void *arg,
		    febi_prov_t *rests_on);
static uint64_t	decide_request(uint32_t controls, const void *arg,
		    febi_prov_t *rests_on);
static uint32_t	held_conditions(const febi_t *febi);
static uint32_t	hstat_read_value(const febi_t *febi, uint32_t lane_mask,
		    febi_prov_t *prov);
static uint32_t	interrupt_level(const febi_t *febi, febi_prov_t *prov);
static void	disable_on_error(febi_t *febi, febi_prov_t prov);
static febi_line_t host_line(bool value, uint32_t seq_bits,
		    febi_prov_t route_rests_on);
static void	line_conditions(const febi_host_lines_t *lines,
		    line_condition_t conditions[LINE_CONDITIONS]);
static bool	waiting_limits_last_a_tick(const cm2_timing_profile_t *profile,
		    uint32_t clock_hz);

cm2_status_t
febi_create(const febi_params_t *params, febi_t **febip, cm2_error_t *error)
{
	const cm2_seq_port_ops_t *seq_ops = params->seq_ops;
	const febi_machine_ops_t *machine_ops = params->machine_ops;
	febi_context_t context;
	febi_t *febi;

	*febip = NULL;
	if (seq_ops == NULL || seq_ops->sample == NULL ||
	    seq_ops->prepare == NULL || seq_ops->commit == NULL ||
	    seq_ops->host_lines == NULL || seq_ops->route_in_step == NULL ||
	    seq_ops->route_changed == NULL || seq_ops->next_change == NULL)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "FEBI without every sequencer operation"));
	if (machine_ops == NULL || machine_ops->advance == NULL ||
	    machine_ops->record_inference == NULL)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "FEBI without every machine operation"));
	if (params->profile == NULL || params->clock_hz == 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "FEBI without a cost-model profile or clock"));
	if (!waiting_limits_last_a_tick(params->profile, params->clock_hz))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "FEBI at %u Hz, whose tick outlasts an HBUS waiting limit "
		    "of cost model %s", params->clock_hz,
		    params->profile->name));
	if (params->sequencers != 1 && params->sequencers != 2 &&
	    params->sequencers != 4)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "FEBI for %u sequencers", params->sequencers));
	if (params->host >= CM2_NEXUS_HOSTS)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "FEBI on Nexus host port %u", params->host));

	febi = calloc(1, sizeof(*febi));
	if (febi == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "no memory for the FEBI"));
	febi->seq_ops = seq_ops;
	febi->seq = params->seq;
	febi->machine_ops = machine_ops;
	febi->machine = params->machine;
	febi->profile = params->profile;
	febi->fastpaths = params->fastpaths;
	febi->clock_hz = params->clock_hz;
	febi->sequencers = params->sequencers;
	febi->host = params->host;
	febi->strict = params->strict;
	febi->eeprom_supplied = params->eeprom != NULL;

	/*
	 * The constructed state, in three stages. The unit's initial EEPROM
	 * digest, a parameter, comes from the configuration. The power-up
	 * reset of src/febi/state.schema sets every other field:
	 * febi-local-reset's local state, as a bus reset leaves it,
	 * nexus-power-up's Nexus, and an EEPROM of zero bytes with no write
	 * pending. The unit's input then fills its EEPROM, which differs
	 * from unit to unit, so no reset rule can: the image's bytes, or the
	 * empty log's marks. The latches then sample the lines once, as after
	 * any reset, which records nothing.
	 */
	febi_eeprom_input_digest(params->eeprom, params->fastpaths,
	    &FEBI_UNIT_OF(febi)->eeprom.initial_digest);
	febi_context(febi, 0, &context);
	febi_state_reset(&febi->state, &context, FEBI_STATE_RESET_POWER_UP);
	febi_eeprom_write_input(&FEBI_UNIT_OF(febi)->eeprom,
	    params->eeprom);
	febi_sample(febi);

	*febip = febi;
	return (CM2_OK);
}

/*
 * Whether every HBUS waiting limit, each code in both modes, lasts at
 * least one tick at clock_hz. febi_post() relies on it: a post plans no
 * expiry, which is exact only while H's first tick always follows the
 * stamp's. A whole number of nanoseconds lasts a tick exactly when it
 * reaches the tick's length rounded up, the nanosecond tick 1 begins at.
 */
static bool
waiting_limits_last_a_tick(const cm2_timing_profile_t *profile,
    uint32_t clock_hz)
{
	uint64_t tick_ns_ceil;

	if (cm2_time_ns_ceil(1, clock_hz, &tick_ns_ceil, NULL) != CM2_OK)
		return (false);
	for (uint32_t code = 0; code <= FEBI_CSR_LIMIT_MASK; code++) {
		for (int asynchronous = 0; asynchronous <= 1; asynchronous++) {
			if (cm2_timing_hbus_limit_ns(profile, code,
			    asynchronous != 0) < tick_ns_ceil)
				return (false);
		}
	}
	return (true);
}

void
febi_free(febi_t *febi)
{
	free(febi);
}

bool
febi_cycle(febi_t *febi, const fe_cycle_t *cycle, fe_cycle_result_t *result,
    febi_stop_t *stop)
{
	febi_decoded_t decoded;
	bool completed;

	febi_stop_begin_cycle(stop, cycle);
	if (!febi_cycle_valid(cycle, stop))
		return (false);
	if (!febi_advance_to(febi, cycle->stamp_ns, stop))
		return (false);

	febi_decode(cycle->offset, cycle->width, cycle->write, &decoded);
	switch (decoded.result) {
	case FEBI_DECODE_UNSUPPORTED:
		return (febi_stop_set(stop, decoded.desc->unsupported_stop,
		    CM2_ERR_UNSUPPORTED, "%s",
		    decoded.desc->unsupported_reason));
	case FEBI_DECODE_NARROW_HBUS:
		return (febi_stop_set(stop, FEBI_STOP_NARROW_HBUS,
		    CM2_ERR_UNSUPPORTED, "D%u %s of %s: HBUS byte enables are "
		    "unknown", 8u * cycle->width,
		    cycle->write ? "write" : "read", decoded.desc->name));
	case FEBI_DECODE_READ_ONLY:
		completed = febi_read_only_write(febi, cycle, &decoded, result,
		    stop);
		break;
	case FEBI_DECODED:
		if (decoded.desc->hbus)
			completed = febi_hbus_cycle(febi, cycle, &decoded,
			    result, stop);
		else
			completed = febi_local_cycle(febi, cycle, &decoded,
			    result, stop);
		break;
	default:
		cm2_fatal("FEBI decode result %d", (int)decoded.result);
	}
	if (!completed)
		return (false);

	/* The latches sample the lines after every access. */
	febi_sample(febi);
	return (true);
}

/*
 * A local register cycle completes at its stamp. Each target's read
 * gathers the provenance of the lanes it returns, and each write records
 * what its effect rests on, before anything changes.
 */
bool
febi_local_cycle(febi_t *febi, const fe_cycle_t *cycle,
    const febi_decoded_t *decoded, fe_cycle_result_t *result,
    febi_stop_t *stop)
{
	febi_unit_state_t *unit = FEBI_UNIT_OF(febi);
	uint32_t mask = decoded->lane_mask;
	uint32_t written = (cycle->data << decoded->shift) & mask;
	febi_prov_t needed = febi_prov_none();
	febi_prov_t read_prov;
	uint32_t word = 0;

	if (decoded->narrow)
		febi_prov_add(&needed, CM2_INFERENCE_FEBI_VME_LANES);

	switch (decoded->desc->target) {
	case FEBI_TARGET_CSR:
		if (cycle->write) {
			if (!csr_write(febi, decoded, written, needed, stop))
				return (false);
			break;
		}
		word = csr_read_value(febi, mask, &read_prov);
		febi_prov_merge(&needed, read_prov);
		if (!febi_record_or_stop(febi, needed, stop))
			return (false);
		break;
	case FEBI_TARGET_VECTOR:
		if (!cycle->write)
			febi_prov_merge(&needed,
			    febi_lanes_prov(unit->vector_prov, mask));
		if (!febi_record_or_stop(febi, needed, stop))
			return (false);
		if (cycle->write) {
			unit->vector = (unit->vector & ~mask) | written;
			febi_lanes_clear_prov(unit->vector_prov, mask);
		}
		word = unit->vector;
		break;
	case FEBI_TARGET_LAST_DATA:
		/*
		 * Retained data carries its provenance until a guest reads
		 * its lanes; a local write replaces the storage and its
		 * provenance without launching an HBUS cycle.
		 */
		if (!cycle->write)
			febi_prov_merge(&needed,
			    febi_lanes_prov(unit->data_prov, mask));
		if (!febi_record_or_stop(febi, needed, stop))
			return (false);
		if (cycle->write)
			unit->last_data = (unit->last_data & ~mask) | written;
		febi_lanes_clear_prov(unit->data_prov, mask);
		word = unit->last_data;
		break;
	case FEBI_TARGET_HSTAT:
		word = hstat_read_value(febi, mask, &read_prov);
		febi_prov_merge(&needed, read_prov);
		if (!febi_record_or_stop(febi, needed, stop))
			return (false);
		if ((mask & HSTAT_METADATA_LANE) != 0) {
			unit->select_prov = febi_prov_none();
			unit->parity_prov = febi_prov_none();
			unit->valid_prov = febi_prov_none();
		}
		break;
	case FEBI_TARGET_EEPROM:
		if (!febi_eeprom_access(febi, cycle, decoded, &word, stop))
			return (false);
		break;
	case FEBI_TARGET_NEXUS_R0:
	case FEBI_TARGET_NEXUS_SHADOW:
	case FEBI_TARGET_UCSR0:
	case FEBI_TARGET_UCSR1:
	case FEBI_TARGET_UCSR2:
	case FEBI_TARGET_UCCSA:
	case FEBI_TARGET_UCCSD:
	case FEBI_TARGET_NOOP:
	case FEBI_TARGET_FIFO:
	case FEBI_TARGET_RESERVED:
		cm2_fatal("%s is not a local register", decoded->desc->name);
	}

	result->status = FE_OK;
	result->completion_ns = cycle->stamp_ns;
	result->data = cycle->write ? 0 : (word & mask) >> decoded->shift;
	return (true);
}

/*
 * A write to HSTAT, UCSR1 or UCSR2 sets the access error locally, with no
 * HBUS transaction (manual 10.2), and replies as febi-error-response says.
 */
bool
febi_read_only_write(febi_t *febi, const fe_cycle_t *cycle,
    const febi_decoded_t *decoded, fe_cycle_result_t *result,
    febi_stop_t *stop)
{
	febi_prov_t needed = febi_prov_of(CM2_INFERENCE_FEBI_ERROR_RESPONSE);
	bool berr;

	if (decoded->narrow)
		febi_prov_add(&needed, CM2_INFERENCE_FEBI_VME_LANES);
	berr = febi_control_bits(febi, FEBI_CSR_BERR_ON_TIMEOUT,
	    &needed) != 0;
	if (!febi_record_or_stop(febi, needed, stop))
		return (false);
	febi_raise_error(febi, FEBI_CSR_ACCESS_ERROR, febi_prov_none());
	result->data = febi_error_reply(berr, true, decoded->lane_mask,
	    decoded->shift, &result->status);
	result->completion_ns = cycle->stamp_ns;
	return (true);
}

/*
 * febi-error-response: bit 16 (berr, decided by the caller) selects BERR
 * for an HBUS expiry, an illegal write or a parity error; otherwise the
 * cycle completes OK, and a read returns all ones in the lanes it
 * selects.
 */
uint32_t
febi_error_reply(bool berr, bool write, uint32_t lane_mask, uint32_t shift,
    fe_status_t *status)
{
	if (berr) {
		*status = FE_BERR;
		return (0);
	}
	*status = FE_OK;
	return (write ? 0 : lane_mask >> shift);
}

bool
febi_acknowledge(febi_t *febi, uint8_t level, uint64_t stamp_ns,
    fe_iack_result_t *result, febi_stop_t *stop)
{
	const febi_unit_state_t *unit = FEBI_UNIT_OF(febi);
	febi_prov_t needed;
	uint32_t requested;

	febi_stop_begin(stop, FEBI_OPERATION_ACKNOWLEDGE, stamp_ns);
	if (level < 1 || level > 7 || stamp_ns > CM2_TIME_MAX_NS)
		return (febi_stop_fail(stop, CM2_STOP_FEBI,
		    CM2_ERR_INVALID, "acknowledge at level %u", level));
	if (!febi_advance_to(febi, stamp_ns, stop))
		return (false);

	/*
	 * The claim rests on the request; the vector's low byte on its
	 * lanes. IACK clears no condition and queues no vector.
	 */
	requested = interrupt_level(febi, &needed);
	if (requested == level)
		febi_prov_merge(&needed,
		    febi_lanes_prov(unit->vector_prov, 0x000000ffu));
	if (!febi_record_or_stop(febi, needed, stop))
		return (false);
	result->claimed = requested == level;
	result->vector = result->claimed ? (uint8_t)(unit->vector & 0xffu) :
	    0;

	febi_sample(febi);
	return (true);
}

/*
 * A VME bus reset leaves the local state construction leaves, with the
 * same marks: the state's local reset, which every unit's EEPROM and its
 * pending write and the Nexus keep through, as the sequencer keeps its
 * own (febi-local-reset). Like
 * construction it records nothing itself: a result that reads what it
 * set records the entry, a control decision only when the set-up word
 * would decide otherwise (design-febi.md 10.1). No transfer can be
 * outstanding: the master serializes a reset after its previous cycle,
 * and a transfer's state lives only inside its cycle.
 */
bool
febi_bus_reset(febi_t *febi, uint64_t stamp_ns, febi_stop_t *stop)
{
	febi_context_t context;

	febi_stop_begin(stop, FEBI_OPERATION_BUS_RESET, stamp_ns);
	if (stamp_ns > CM2_TIME_MAX_NS)
		return (febi_stop_fail(stop, CM2_STOP_FEBI,
		    CM2_ERR_INVALID, "bus reset past the latest time"));
	if (!febi_advance_to(febi, stamp_ns, stop))
		return (false);
	febi_context(febi, 0, &context);
	febi_state_reset(&febi->state, &context, FEBI_STATE_RESET_LOCAL);
	febi_sample(febi);
	return (true);
}

bool
febi_collect_irq(febi_t *febi, uint64_t stamp_ns, uint8_t *levels,
    febi_stop_t *stop)
{
	febi_prov_t needed;
	uint32_t level;

	febi_stop_begin(stop, FEBI_OPERATION_IRQ_LEVELS, stamp_ns);
	level = interrupt_level(febi, &needed);
	if (!febi_record_or_stop(febi, needed, stop))
		return (false);
	*levels = level == 0 ? 0 : (uint8_t)(1u << (level - 1));
	return (true);
}

uint8_t
febi_irq_levels(const febi_t *febi)
{
	febi_prov_t ignored;
	uint32_t level = interrupt_level(febi, &ignored);

	return (level == 0 ? 0 : (uint8_t)(1u << (level - 1)));
}

/*
 * Sampling reads the committed lines and sets each latch whose condition
 * holds, leaving set latches set; it runs no slot and records nothing.
 * The latches keep the provenance of the lines and of the level-sampling
 * choice. A CM exception with disable-on-error set disables the HBUS.
 */
void
febi_sample(febi_t *febi)
{
	line_condition_t conditions[LINE_CONDITIONS];
	febi_host_lines_t lines;
	febi_prov_t latch_prov, disable_prov;

	febi_host_lines(febi, &lines);
	line_conditions(&lines, conditions);
	for (size_t i = 0; i < LINE_CONDITIONS; i++) {
		if (!conditions[i].line.value)
			continue;
		latch_prov = conditions[i].line.rests_on;
		febi_prov_add(&latch_prov, CM2_INFERENCE_FEBI_CONDITION_LEVEL);
		febi_set_condition(febi, conditions[i].condition, latch_prov);
	}
	if (lines.exception.value) {
		disable_prov = lines.exception.rests_on;
		febi_prov_add(&disable_prov,
		    CM2_INFERENCE_FEBI_CONDITION_LEVEL);
		disable_on_error(febi, disable_prov);
	}
}

/*
 * The latches the live lines set, in one list: input empty, input ready,
 * output ready and the CM exception, each with its line.
 */
static void
line_conditions(const febi_host_lines_t *lines,
    line_condition_t conditions[LINE_CONDITIONS])
{
	conditions[0] = (line_condition_t){ .condition = FEBI_CSR_INPUT_EMPTY,
	    .line = lines->input_empty };
	conditions[1] = (line_condition_t){ .condition = FEBI_CSR_INPUT_READY,
	    .line = lines->input_ready };
	conditions[2] = (line_condition_t){
	    .condition = FEBI_CSR_OUTPUT_READY, .line = lines->output_ready };
	conditions[3] = (line_condition_t){
	    .condition = FEBI_CSR_CM_EXCEPTION, .line = lines->exception };
}

/*
 * The latches whose live conditions hold now, so sampling sets them
 * again after any access: a CSR write cannot change a line, so these are
 * also the conditions true after it.
 */
static uint32_t
held_conditions(const febi_t *febi)
{
	line_condition_t conditions[LINE_CONDITIONS];
	febi_host_lines_t lines;
	uint32_t held = 0;

	febi_host_lines(febi, &lines);
	line_conditions(&lines, conditions);
	for (size_t i = 0; i < LINE_CONDITIONS; i++) {
		if (conditions[i].line.value)
			held |= conditions[i].condition;
	}
	return (held);
}

/*
 * The host's lines through the Nexus (febi_host_lines_t): the
 * sequencer's lines for the route of committed R0, each value resting on
 * its own provenance bits and on the route's. A parity error on this
 * host's channel joins the exception unless R3 disables its Nexus
 * exception.
 */
void
febi_host_lines(const febi_t *febi, febi_host_lines_t *lines)
{
	febi_prov_t route_rests_on = febi_prov_none();
	cm2_nexus_route_t route;
	cm2_seq_lines_t seq;

	(void)febi_r0(febi, &route, &route_rests_on);
	febi->seq_ops->host_lines(febi->seq, &route, febi->host, &seq);
	lines->input_empty = host_line(seq.ififo_empty, seq.prov.ififo_empty,
	    route_rests_on);
	lines->input_ready = host_line(seq.ififo_ready, seq.prov.ififo_ready,
	    route_rests_on);
	lines->output_ready = host_line(seq.ofifo_ready, seq.prov.ofifo_ready,
	    route_rests_on);
	lines->exception = host_line(seq.exception, seq.prov.exception,
	    route_rests_on);
	lines->input_capacity = seq.ififo_capacity;

	if (nexus_channel_exception(&febi->state.nexus, febi->host,
	    &lines->exception.rests_on))
		lines->exception.value = true;
}

/* One line of the host: its value, its own readings and the route's. */
static febi_line_t
host_line(bool value, uint32_t seq_bits, febi_prov_t route_rests_on)
{
	febi_line_t line = { .value = value,
	    .rests_on = febi_prov_of_seq(seq_bits) };

	febi_prov_merge(&line.rests_on, route_rests_on);
	return (line);
}

/*
 * The registry entries a set of the sequencer's CM2_SEQ_PROV_ bits names,
 * one entry for each bit through cm2_seq_provenance_inference(), which
 * stops the process on a bit outside the list: the sequencer's own bug.
 */
febi_prov_t
febi_prov_of_seq(uint32_t bits)
{
	febi_prov_t prov = febi_prov_none();
	uint32_t lowest;

	while (bits != 0) {
		lowest = bits & (~bits + 1);
		febi_prov_add(&prov, cm2_seq_provenance_inference(lowest));
		bits &= ~lowest;
	}
	return (prov);
}

void
febi_set_condition(febi_t *febi, uint32_t condition, febi_prov_t prov)
{
	febi_unit_state_t *unit = FEBI_UNIT_OF(febi);
	uint32_t bit = (uint32_t)__builtin_ctz(condition);

	unit->csr |= condition;
	febi_prov_merge(&unit->csr_prov[bit], prov);
}

/*
 * An access, timeout or parity error: its latch sets, carrying prov, and
 * disable-on-error applies.
 */
void
febi_raise_error(febi_t *febi, uint32_t condition, febi_prov_t prov)
{
	febi_set_condition(febi, condition, prov);
	disable_on_error(febi, prov);
}

/* Disable-on-error: whether an error event clears the HBUS enable. */
static const febi_decision_t disable_on_error_decision = {
	.mask = FEBI_CSR_DISABLE_ON_ERROR | FEBI_CSR_HBUS_ENABLE,
	.decide = decide_disable_on_error,
};

/*
 * Disable-on-error clears the HBUS enable on an access, timeout or parity
 * error or a CM exception, whose provenance is prov; which events gate it
 * is febi-parity-policy's choice. The enable that results rests on the
 * decision: on bits 18 and 20, and when the event clears it, on the
 * event and that choice. Bit 18 is clear in both candidate states of the
 * reset controls, so the decision never records febi-local-reset.
 */
static void
disable_on_error(febi_t *febi, febi_prov_t prov)
{
	febi_unit_state_t *unit = FEBI_UNIT_OF(febi);
	uint32_t bit = (uint32_t)__builtin_ctz(FEBI_CSR_HBUS_ENABLE);
	febi_prov_t rests_on = febi_prov_none();
	bool clears;

	clears = febi_decide(febi, &disable_on_error_decision, &prov,
	    &rests_on) != 0;
	if (clears)
		unit->csr &= ~FEBI_CSR_HBUS_ENABLE;
	febi_prov_merge(&unit->csr_prov[bit], rests_on);
}

/*
 * Whether an event whose provenance is at arg clears the HBUS enable:
 * only when the enable and bit 18 are both set, and then the result rests
 * on the event and on febi-parity-policy. Otherwise nothing changes, and
 * the result rests on neither.
 */
static uint64_t
decide_disable_on_error(uint32_t controls, const void *arg,
    febi_prov_t *rests_on)
{
	const febi_prov_t *event_prov = arg;
	uint32_t both = FEBI_CSR_HBUS_ENABLE | FEBI_CSR_DISABLE_ON_ERROR;

	if ((controls & both) != both)
		return (0);
	febi_prov_merge(rests_on, *event_prov);
	febi_prov_add(rests_on, CM2_INFERENCE_FEBI_PARITY_POLICY);
	return (1);
}

/*
 * The one way to read CSR controls for a decision (design-febi.md 5.2).
 *
 * A control bit carries the provenance of what set it: a guest write
 * carries none, a soft reset keeps the controls its write leaves, and
 * construction and a VME bus reset leave febi-local-reset on every
 * control without recording it. No source gives the values they set;
 * the evidence leaves two states, zero (the reading's) and the driver's
 * set-up word FEBI_CSR_SETUP. So a decision rests on febi-local-reset
 * only when the two give it different results.
 *
 * The decision's function runs once under the stored bits of its mask,
 * after the bits' provenance besides febi-local-reset is merged into
 * *rests_on. The undetermined bits are those of the mask that still
 * carry the entry; when the set-up word gives any of them another value,
 * the function runs again with them as the set-up word gives them, that
 * call's merges are discarded, and the entry is added only when its
 * result differs. The first result is returned.
 *
 * Besides this funnel, only what sets controls (a CSR write, a reset,
 * disable-on-error), inspection and the saved form reach the stored
 * controls.
 */
uint64_t
febi_decide(const febi_t *febi, const febi_decision_t *decision,
    const void *arg, febi_prov_t *rests_on)
{
	const febi_unit_state_t *unit = FEBI_UNIT_OF(febi);
	uint32_t mask = decision->mask;
	uint32_t stored, undetermined_bits = 0, alternative;
	febi_prov_t bit_prov, discarded;
	uint64_t result;

	if ((mask & ~FEBI_CSR_STORED_CONTROLS) != 0)
		cm2_fatal("CSR bits 0x%08x are not stored controls", mask);

	for (uint32_t bit = 0; bit < 32; bit++) {
		if ((mask >> bit & 1) == 0)
			continue;
		bit_prov = unit->csr_prov[bit];
		if (febi_prov_has(bit_prov, CM2_INFERENCE_FEBI_LOCAL_RESET)) {
			undetermined_bits |= UINT32_C(1) << bit;
			febi_prov_remove(&bit_prov,
			    CM2_INFERENCE_FEBI_LOCAL_RESET);
		}
		febi_prov_merge(rests_on, bit_prov);
	}
	stored = unit->csr & mask;
	result = decision->decide(stored, arg, rests_on);

	alternative = (stored & ~undetermined_bits) |
	    (FEBI_CSR_SETUP & undetermined_bits);
	if (alternative == stored)
		return (result);
	discarded = febi_prov_none();
	if (decision->decide(alternative, arg, &discarded) != result)
		febi_prov_add(rests_on, CM2_INFERENCE_FEBI_LOCAL_RESET);
	return (result);
}

/* The decision whose result is the controls it reads. */
static uint64_t
decide_bits(uint32_t controls, const void *arg CM2_UNUSED,
    febi_prov_t *rests_on CM2_UNUSED)
{
	return (controls);
}

/*
 * The stored controls of mask, read as a decision whose result is the
 * bits themselves, so they rest on febi-local-reset exactly when the
 * set-up word gives any of them another value.
 */
uint32_t
febi_control_bits(const febi_t *febi, uint32_t mask, febi_prov_t *rests_on)
{
	const febi_decision_t bits = { .mask = mask, .decide = decide_bits };

	return ((uint32_t)febi_decide(febi, &bits, NULL, rests_on));
}

/*
 * R0's stored bits, and the route derived from them into *route unless
 * route is NULL; merges R0's provenance into *rests_on. The one way to
 * read R0 or its route, so the route is never stale and no decision
 * reached through it can leave out what R0 rests on.
 */
uint32_t
febi_r0(const febi_t *febi, cm2_nexus_route_t *route, febi_prov_t *rests_on)
{
	return (nexus_r0(&febi->state.nexus, febi->sequencers, route,
	    rests_on));
}

void
febi_route(const febi_t *febi, cm2_nexus_route_t *route)
{
	febi_prov_t unused = febi_prov_none();	/* recorded at accesses */

	(void)febi_r0(febi, route, &unused);
}

uint64_t
febi_next_event_ns(const febi_t *febi)
{
	const febi_eeprom_state_t *eeprom = &FEBI_UNIT_OF(febi)->eeprom;

	return (eeprom->pending ? eeprom->pending_due_ns : UINT64_MAX);
}

void
febi_run_event(febi_t *febi)
{
	febi_eeprom_state_t *eeprom = &FEBI_UNIT_OF(febi)->eeprom;

	if (!eeprom->pending)
		cm2_fatal("FEBI event run with none pending");
	febi_eeprom_commit(eeprom);
}

void
febi_inspect(const febi_t *febi, febi_registers_t *registers)
{
	const febi_unit_state_t *unit = FEBI_UNIT_OF(febi);
	const nexus_state_t *nexus = &febi->state.nexus;
	febi_prov_t unused = febi_prov_none();	/* inspection records nothing */

	registers->csr = csr_read_value(febi, UINT32_MAX, NULL);
	registers->vector = unit->vector;
	registers->last_data = unit->last_data;
	registers->hstat = hstat_read_value(febi, UINT32_MAX, NULL);
	registers->nexus[0] = nexus_r0_read(febi_r0(febi, NULL, &unused),
	    nexus->parity_events, febi->host);
	registers->nexus[1] = nexus_shadow_read(nexus, NEXUS_SHADOW_R1,
	    &unused);
	registers->nexus[2] = nexus_shadow_read(nexus, NEXUS_SHADOW_R2,
	    &unused);
	registers->nexus[3] = nexus_shadow_read(nexus, NEXUS_SHADOW_R3,
	    &unused);
}

void
febi_state(const febi_t *febi, febi_state_t *state)
{
	*state = febi->state;
}

const cm2_sha256_digest_t *
febi_eeprom_initial_digest(const febi_t *febi)
{
	return (&FEBI_UNIT_OF(febi)->eeprom.initial_digest);
}

cm2_status_t
febi_record_disconnected_image(febi_t *febi, cm2_error_t *error)
{
	return (febi->machine_ops->record_inference(febi->machine,
	    CM2_INFERENCE_FEBI_DISCONNECTED_IMAGE, error));
}

const char *
febi_stop_reason_name(febi_stop_reason_t reason)
{
	switch (reason) {
#define S(name, value, text)	case FEBI_STOP_##name: return (text);
	FEBI_STOPS(S)
#undef S
	case FEBI_STOP_REASON_COUNT:
		break;
	}
	cm2_fatal("FEBI stop reason %d", (int)reason);
}

/* Begin the stop of an operation that is no register cycle. */
void
febi_stop_begin(febi_stop_t *stop, febi_operation_t operation,
    uint64_t stamp_ns)
{
	bzero(stop, sizeof(*stop));
	cm2_error_clear(&stop->error);
	stop->operation = operation;
	stop->stamp_ns = stamp_ns;
	stop->inference = CM2_INFERENCE_NONE;
}

/* Begin the stop of a register cycle: its stamp, offset and direction. */
void
febi_stop_begin_cycle(febi_stop_t *stop, const fe_cycle_t *cycle)
{
	febi_stop_begin(stop, FEBI_OPERATION_CYCLE, cycle->stamp_ns);
	stop->offset = cycle->offset;
	stop->write = cycle->write;
}

/*
 * The name a stop code gives its stop in a diagnostic: the FEBI's own
 * reason or the sequencer's, or "failure".
 */
static const char *
stop_code_name(uint32_t code)
{
	uint32_t source = code >> 24, reason = code & 0xffffffu;

	if (reason == CM2_STOP_FAILED)
		return ("failure");
	if (source == CM2_STOP_FEBI &&
	    reason < FEBI_STOP_REASON_COUNT)
		return (febi_stop_reason_name((febi_stop_reason_t)reason));
	if (source == CM2_STOP_SEQUENCER &&
	    reason < CM2_SEQ_STOP_COUNT)
		return (cm2_seq_stop_name((cm2_seq_stop_reason_t)reason));
	cm2_fatal("FEBI stop code 0x%08x", code);
}

/*
 * Fill the stop's explanation in one line: what stopped, the operation
 * (a cycle's offset and direction) and its stamp if it has one, and the
 * detail.
 */
static void	explain_stop(febi_stop_t *stop, const char *what,
		    cm2_status_t status, const char *format, va_list arguments)
		    CM2_PRINTFLIKE(4, 0);

static void
explain_stop(febi_stop_t *stop, const char *what, cm2_status_t status,
    const char *format, va_list arguments)
{
	char detail[CM2_ERROR_MESSAGE_MAX], operation[64];

	switch (stop->operation) {
	case FEBI_OPERATION_CYCLE:
		(void)snprintf(operation, sizeof(operation),
		    "offset 0x%04x (%s, %llu ns)", stop->offset,
		    stop->write ? "write" : "read",
		    (unsigned long long)stop->stamp_ns);
		break;
	case FEBI_OPERATION_ACKNOWLEDGE:
		(void)snprintf(operation, sizeof(operation),
		    "an interrupt acknowledge (%llu ns)",
		    (unsigned long long)stop->stamp_ns);
		break;
	case FEBI_OPERATION_BUS_RESET:
		(void)snprintf(operation, sizeof(operation),
		    "a bus reset (%llu ns)", (unsigned long long)stop->stamp_ns);
		break;
	case FEBI_OPERATION_IRQ_LEVELS:
		(void)snprintf(operation, sizeof(operation),
		    "the interrupt levels of the reply at %llu ns",
		    (unsigned long long)stop->stamp_ns);
		break;
	case FEBI_OPERATION_CREDIT:
		(void)snprintf(operation, sizeof(operation),
		    "the posting credit");
		break;
	default:
		cm2_fatal("FEBI stop of operation %d", (int)stop->operation);
	}
	(void)vsnprintf(detail, sizeof(detail), format, arguments);
	(void)cm2_error_set(&stop->error, status, "FEBI %s at %s: %s", what,
	    operation, detail);
}

bool
febi_stop_raise(febi_stop_t *stop, uint32_t code, cm2_status_t status,
    const char *format, ...)
{
	va_list arguments;

	stop->raised = true;
	stop->code = code;
	va_start(arguments, format);
	explain_stop(stop, stop_code_name(code), status, format, arguments);
	va_end(arguments);
	return (false);
}

bool
febi_stop_set(febi_stop_t *stop, febi_stop_reason_t reason,
    cm2_status_t status, const char *format, ...)
{
	va_list arguments;

	stop->raised = true;
	stop->code = FEBI_OWN_STOP_CODE(reason);
	va_start(arguments, format);
	explain_stop(stop, febi_stop_reason_name(reason), status, format,
	    arguments);
	va_end(arguments);
	return (false);
}

bool
febi_stop_fail(febi_stop_t *stop, uint32_t source, cm2_status_t status,
    const char *format, ...)
{
	va_list arguments;

	stop->raised = true;
	stop->code = CM2_STOP_CODE(source, CM2_STOP_FAILED);
	va_start(arguments, format);
	explain_stop(stop, "failure", status, format, arguments);
	va_end(arguments);
	return (false);
}

/* A failure an operation reported in *error: its status, or internal. */
bool
febi_stop_failed(febi_stop_t *stop, uint32_t source,
    const cm2_error_t *error)
{
	cm2_status_t status = error->status == CM2_OK ? CM2_ERR_INTERNAL :
	    error->status;

	return (febi_stop_fail(stop, source, status, "%s", error->message));
}

bool
febi_stop_elsewhere(febi_stop_t *stop, cm2_status_t status,
    const char *format, ...)
{
	va_list arguments;

	stop->raised = false;
	stop->code = 0;
	va_start(arguments, format);
	explain_stop(stop, "stop", status, format, arguments);
	va_end(arguments);
	return (false);
}

/*
 * Whether strict mode refuses a result resting on prov: a strict unit
 * records nothing, so any entry is one the record lacks.
 */
bool
febi_strict_refuses(const febi_t *febi, febi_prov_t prov)
{
	return (febi->strict && !febi_prov_empty(prov));
}

/*
 * Record every inference in prov, in registry order, or in strict mode
 * stop naming the first. Called before the action or result that rests on
 * them, so a strict stop changes nothing.
 */
bool
febi_record_or_stop(febi_t *febi, febi_prov_t prov, febi_stop_t *stop)
{
	bool refused = febi_strict_refuses(febi, prov);
	cm2_error_t error;

	if (febi_prov_empty(prov))
		return (true);
	for (int id = CM2_INFERENCE_NONE + 1; id < CM2_INFERENCE_COUNT; id++) {
		cm2_inference_t inference = (cm2_inference_t)id;

		if (!febi_prov_has(prov, inference))
			continue;
		if (refused) {
			stop->inference = inference;
			return (febi_stop_set(stop, FEBI_STOP_STRICT_INFERENCE,
			    CM2_ERR_UNSUPPORTED, "strict mode refuses %s",
			    cm2_inference_info(inference)->name));
		}
		cm2_error_clear(&error);
		if (febi->machine_ops->record_inference(febi->machine,
		    inference, &error) != CM2_OK)
			return (febi_stop_failed(stop, CM2_STOP_ARRAY,
			    &error));
	}
	return (true);
}

/*
 * febi_record_or_stop() for the members of prov not yet in *recorded,
 * which then holds them: a transfer that waits records each choice once,
 * however many cuts it prepares at.
 */
bool
febi_record_new_or_stop(febi_t *febi, febi_prov_t prov, febi_prov_t *recorded,
    febi_stop_t *stop)
{
	febi_prov_t fresh;

	for (unsigned int i = 0; i < FEBI_PROV_WORDS; i++)
		fresh.word[i] = prov.word[i] & ~recorded->word[i];
	if (!febi_record_or_stop(febi, fresh, stop))
		return (false);
	febi_prov_merge(recorded, fresh);
	return (true);
}

/*
 * Run the machine to the access cut of stamp_ns. A stop or a failure on
 * the way is the machine's: the subsystem that raised it has recorded it.
 */
bool
febi_advance_to(febi_t *febi, uint64_t stamp_ns, febi_stop_t *stop)
{
	cm2_error_t error;
	bool stopped = false;

	cm2_error_clear(&error);
	if (febi->machine_ops->advance(febi->machine, stamp_ns, &stopped,
	    &error) != CM2_OK)
		return (febi_stop_elsewhere(stop, error.status == CM2_OK ?
		    CM2_ERR_INTERNAL : error.status, "the machine failed on "
		    "the way to %llu ns: %s", (unsigned long long)stamp_ns,
		    error.message));
	if (stopped)
		return (febi_stop_elsewhere(stop, CM2_ERR_UNSUPPORTED,
		    "the machine stopped at or before %llu ns",
		    (unsigned long long)stamp_ns));
	return (true);
}

/*
 * A CSR write stores the selected controls, clears the selected latches
 * written as one (febi-csr-write-one-clear) and, with bit 23, pulses the
 * soft reset: latches and transaction state clear, and the controls and
 * vector keep what the write leaves (febi-local-reset). Clearing the
 * timeout latch also ends the HSTAT disabled indication.
 */
static bool
csr_write(febi_t *febi, const febi_decoded_t *decoded, uint32_t written,
    febi_prov_t needed, febi_stop_t *stop)
{
	febi_unit_state_t *unit = FEBI_UNIT_OF(febi);
	uint32_t mask = decoded->lane_mask;
	uint32_t controls = mask & FEBI_CSR_STORED_CONTROLS;
	uint32_t cleared = written & FEBI_CSR_CONDITIONS;
	bool soft_reset = (written & FEBI_CSR_SOFT_RESET) != 0;
	febi_context_t context;
	uint32_t contested;

	/*
	 * febi-csr-write-one-clear and its alternative, a latch taking the
	 * written value, leave the same latch once the whole access has run
	 * when the write pulses the soft reset, which clears every latch
	 * whatever the write left; when the latch is clear and written zero;
	 * or when its live condition, held, sets it again at the access's
	 * sampling. Only the other selected latches make the result rest on
	 * the choice (design-febi.md 5.2).
	 */
	contested = soft_reset ? 0 : (unit->csr | written) & mask &
	    FEBI_CSR_CONDITIONS & ~held_conditions(febi);
	if (contested != 0)
		febi_prov_add(&needed, CM2_INFERENCE_FEBI_CSR_WRITE_ONE_CLEAR);
	if (soft_reset)
		febi_prov_add(&needed, CM2_INFERENCE_FEBI_LOCAL_RESET);
	if (!febi_record_or_stop(febi, needed, stop))
		return (false);

	unit->csr = (unit->csr & ~controls) | (written & controls);
	unit->csr &= ~cleared;
	for (uint32_t bit = 0; bit < 32; bit++) {
		if ((controls >> bit & 1) != 0 || (cleared >> bit & 1) != 0)
			unit->csr_prov[bit] = febi_prov_none();
	}
	if ((cleared & FEBI_CSR_TIMEOUT) != 0) {
		unit->hbus_disabled_error = false;
		unit->disabled_prov = febi_prov_none();
	}

	/*
	 * The soft reset applies after the write's controls are stored, so
	 * they are the controls it keeps.
	 */
	if (soft_reset) {
		febi_context(febi, 0, &context);
		febi_unit_state_reset(unit, &context,
		    FEBI_UNIT_STATE_RESET_SOFT);
	}
	return (true);
}

/*
 * The CSR as read: stored controls and latches, the live EEPROM not-busy
 * bit, and bit 23, the soft-reset pulse, as zero. prov, when not NULL,
 * receives what the selected lanes rest on: their controls, read as a
 * decision through febi_control_bits(), and their latches' provenance.
 * Inspection passes NULL and reads the storage without a decision.
 */
static uint32_t
csr_read_value(const febi_t *febi, uint32_t lane_mask, febi_prov_t *prov)
{
	const febi_unit_state_t *unit = FEBI_UNIT_OF(febi);
	uint32_t value = unit->csr & FEBI_CSR_STORED;
	uint32_t selected_controls = lane_mask & FEBI_CSR_STORED_CONTROLS;
	uint32_t controls;

	if (!unit->eeprom.pending)
		value |= FEBI_CSR_EEPROM_NOT_BUSY;
	if (prov == NULL)
		return (value);
	*prov = febi_bits_prov(unit->csr_prov,
	    lane_mask & FEBI_CSR_CONDITIONS);
	controls = febi_control_bits(febi, selected_controls, prov);
	value = (value & ~selected_controls) | controls;
	/* Bit 21 reading busy rests on the accepted write's rules. */
	if (unit->eeprom.pending && (lane_mask & FEBI_CSR_EEPROM_NOT_BUSY) != 0)
		febi_prov_add(prov, CM2_INFERENCE_FEBI_EEPROM_WRITE);
	return (value);
}

/*
 * HSTAT, synthesized from the committed lines and the retained
 * transaction state (manual 10.2). Bits 0, 1, 3 and 5 are live; bit 2 is
 * the OR of the access, timeout and parity latches, bit 7 input ready
 * with neither bit 2 nor the CM exception, bit 15 output ready with bit 2
 * clear, and the other bits not named here read zero (febi-hstat-errors,
 * which every lane therefore rests on).
 */
static uint32_t
hstat_read_value(const febi_t *febi, uint32_t lane_mask, febi_prov_t *prov)
{
	const febi_unit_state_t *unit = FEBI_UNIT_OF(febi);
	const uint32_t error_latches = FEBI_CSR_ACCESS_ERROR |
	    FEBI_CSR_TIMEOUT | FEBI_CSR_PARITY_ERROR;
	febi_host_lines_t lines;
	febi_prov_t errors_prov, status_lane_prov, metadata_lane_prov;
	bool error_pending;
	uint32_t value = 0;

	febi_host_lines(febi, &lines);
	error_pending = (unit->csr & error_latches) != 0;
	if (lines.input_ready.value)
		value |= FEBI_HSTAT_INPUT_READY;
	if (lines.input_empty.value)
		value |= FEBI_HSTAT_INPUT_EMPTY;
	if (error_pending)
		value |= FEBI_HSTAT_ERROR_PENDING;
	if (lines.output_ready.value)
		value |= FEBI_HSTAT_OUTPUT_READY;
	if (unit->hbus_disabled_error)
		value |= FEBI_HSTAT_DISABLED_ERROR;
	if (lines.exception.value)
		value |= FEBI_HSTAT_CM_EXCEPTION;
	if (lines.input_ready.value && !error_pending && !lines.exception.value)
		value |= FEBI_HSTAT_INPUT_READY_OK;
	value |= (uint32_t)(unit->last_select & 0xf) <<
	    FEBI_HSTAT_SELECT_SHIFT;
	if (unit->last_parity)
		value |= FEBI_HSTAT_PARITY;
	if (unit->last_parity_valid)
		value |= FEBI_HSTAT_PARITY_VALID;
	if (lines.output_ready.value && !error_pending)
		value |= FEBI_HSTAT_OUTPUT_READY_OK;
	if (prov == NULL)
		return (value);

	errors_prov = febi_prov_of(CM2_INFERENCE_FEBI_HSTAT_ERRORS);
	febi_prov_merge(&errors_prov,
	    febi_bits_prov(unit->csr_prov, error_latches));
	/* Bits 7:0: the live status, the pending error and input ready ok. */
	status_lane_prov = errors_prov;
	febi_prov_merge(&status_lane_prov, lines.input_ready.rests_on);
	febi_prov_merge(&status_lane_prov, lines.input_empty.rests_on);
	febi_prov_merge(&status_lane_prov, lines.output_ready.rests_on);
	febi_prov_merge(&status_lane_prov, lines.exception.rests_on);
	febi_prov_merge(&status_lane_prov, unit->disabled_prov);
	/* Bits 15:8: the select, parity bit and validity, output ready ok. */
	metadata_lane_prov = errors_prov;
	febi_prov_merge(&metadata_lane_prov, lines.output_ready.rests_on);
	febi_prov_merge(&metadata_lane_prov, unit->select_prov);
	febi_prov_merge(&metadata_lane_prov, unit->parity_prov);
	febi_prov_merge(&metadata_lane_prov, unit->valid_prov);

	*prov = febi_prov_of(CM2_INFERENCE_FEBI_HSTAT_ERRORS);
	if ((lane_mask & HSTAT_STATUS_LANE) != 0)
		febi_prov_merge(prov, status_lane_prov);
	if ((lane_mask & HSTAT_METADATA_LANE) != 0)
		febi_prov_merge(prov, metadata_lane_prov);
	return (value);
}

/*
 * The interrupt request: the level, the master enable and the seven
 * condition enables of interrupt_sources[].
 */
static const febi_decision_t request_decision = {
	.mask = FEBI_CSR_LEVEL_MASK | FEBI_CSR_MASTER_ENABLE |
	    FEBI_CSR_ENABLE_INPUT_EMPTY | FEBI_CSR_ENABLE_INPUT_READY |
	    FEBI_CSR_ENABLE_OUTPUT_READY | FEBI_CSR_ENABLE_ACCESS |
	    FEBI_CSR_ENABLE_TIMEOUT | FEBI_CSR_ENABLE_PARITY |
	    FEBI_CSR_ENABLE_EXCEPTION,
	.decide = decide_request,
};

/*
 * The level the unit requests (febi-irq-latched), as one decision of
 * febi_decide(), so the two candidate states of the reset controls are
 * compared on the request itself: neither enables a condition, so with
 * no enable written both request nothing.
 */
static uint32_t
interrupt_level(const febi_t *febi, febi_prov_t *prov)
{
	const febi_unit_state_t *unit = FEBI_UNIT_OF(febi);
	request_inputs_t inputs = {
		.csr_prov = unit->csr_prov,
		.latches = unit->csr & FEBI_CSR_CONDITIONS,
	};

	*prov = febi_prov_none();
	return ((uint32_t)febi_decide(febi, &request_decision, &inputs,
	    prov));
}

/*
 * The request under controls: CSR bits 6:4 when they are 1 to 7, the
 * master enable is set and some latch at arg has its enable set;
 * otherwise 0. With the level and master enable allowing a request, each
 * enabled latch is tested as febi-irq-latched says, so the request rests
 * on that entry and on the latch's provenance; with no enable set,
 * nothing is tested and the request rests on neither.
 */
static uint64_t
decide_request(uint32_t controls, const void *arg, febi_prov_t *rests_on)
{
	const request_inputs_t *inputs = arg;
	uint32_t level = (controls & FEBI_CSR_LEVEL_MASK) >>
	    FEBI_CSR_LEVEL_SHIFT;
	bool requested = false;

	if (level == 0 || (controls & FEBI_CSR_MASTER_ENABLE) == 0)
		return (0);
	for (size_t i = 0; i < CM2_NITEMS(interrupt_sources); i++) {
		const interrupt_source_t *source = &interrupt_sources[i];

		if ((controls & source->enable) == 0)
			continue;
		febi_prov_add(rests_on, CM2_INFERENCE_FEBI_IRQ_LATCHED);
		febi_prov_merge(rests_on,
		    febi_bits_prov(inputs->csr_prov, source->condition));
		if ((inputs->latches & source->condition) != 0)
			requested = true;
	}
	return (requested ? level : 0);
}

/*
 * The funnel validates every cycle; one that breaks the port's rules here
 * is a caller's bug, refused before any lane arithmetic. A misaligned
 * cycle is one: no source says how the board answers it, so the funnel
 * refuses it as a protocol error (febi-vme-lanes).
 */
bool
febi_cycle_valid(const fe_cycle_t *cycle, febi_stop_t *stop)
{
	if (cycle->width != 1 && cycle->width != 2 && cycle->width != 4)
		return (febi_stop_fail(stop, CM2_STOP_FEBI,
		    CM2_ERR_INVALID, "cycle width %u", cycle->width));
	if (cycle->offset >= FEBI_BLOCK_BYTES)
		return (febi_stop_fail(stop, CM2_STOP_FEBI,
		    CM2_ERR_INVALID, "offset outside the block"));
	if (cycle->offset % cycle->width != 0)
		return (febi_stop_fail(stop, CM2_STOP_FEBI,
		    CM2_ERR_INVALID, "offset not aligned to the cycle's width"));
	if (cycle->width < 4 &&
	    cycle->data >> (8 * cycle->width) != 0)
		return (febi_stop_fail(stop, CM2_STOP_FEBI,
		    CM2_ERR_INVALID, "write data wider than the cycle"));
	if (cycle->stamp_ns > CM2_TIME_MAX_NS || (cycle->has_deadline &&
	    (cycle->deadline_ns < cycle->stamp_ns ||
	    cycle->deadline_ns > CM2_TIME_MAX_NS)))
		return (febi_stop_fail(stop, CM2_STOP_FEBI,
		    CM2_ERR_INVALID, "stamp or deadline out of range"));
	return (true);
}

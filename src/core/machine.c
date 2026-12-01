/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The machine: one array, the cost model, the sequencers and one FEBI unit
 * with its Nexus, assembled into a runnable unit behind the front-end
 * funnel (design-sequencer.md 6.12, 7.3, 9; design-febi.md 7.1;
 * design-frontend.md 7.2).
 *
 * The configuration names the topology and nothing else: S sequencers,
 * one, two or four, sequencer x on Nexus sequencer port x driving array
 * section x, whose chips follow section x - 1's from physical chip 0;
 * and FEBI unit 0 on Nexus host port 0. Which sequencers form a
 * partition follows from R0 alone, as the front end programs it, so
 * nothing here names a group: at power-up R0 is 0 and host 0's write
 * group holds every sequencer.
 *
 * Three paths reach the parts, and each is the only one of its kind:
 *  - machine_advance() is the scheduler, the one code that runs slots,
 *    skips idle periods and runs the FEBI's timed events. The FEBI calls
 *    it through febi_machine_ops_t and the funnel through the port's
 *    advance, and nothing else does, so every slot runs inside a
 *    request the funnel has charged and records;
 *  - the port (fe_port_ops_t) is the one way the funnel reaches the
 *    FEBI, and the funnel is the one way any producer reaches the port:
 *    the native API below, the session and replay;
 *  - record_stop() is the one writer of the machine stop record (design
 *    D26). Every stop and failure an advance or a port operation meets
 *    passes through it, and the port hands the funnel the record's code
 *    and explanation, so the code in a recording's END and the code
 *    cm2_machine_stop() reports are one value. A stop the funnel raises
 *    itself, which no port operation sees, is read from the funnel's end
 *    (stop_from_funnel()).
 *
 * The route each slot reads is derived from the FEBI's R0 at the start
 * of every advance (febi_route()). Only an R0 write changes R0, and it
 * commits inside a FEBI access, never during an advance, whose slots and
 * EEPROM commits leave R0 alone; so the copy cannot be stale while a
 * slot reads it.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/budget.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/febi.h>
#include <cm2/inference.h>
#include <cm2/machine.h>
#include <cm2/microcode.h>
#include <cm2/sha256.h>
#include <cm2/timing.h>

#include "array/board.h"
#include "array/snapshot.h"
#include "core/digest.h"
#include "core/internal.h"
#include "core/machine_impl.h"
#include "core/schema.h"
#include "core/timing_impl.h"
#include "core/timing_state_gen.h"
#include "core/warning.h"
#include "febi/febi.h"
#include "frontend/frontend.h"
#include "frontend/port.h"
#include "io/io.h"
#include "net/net.h"
#include "seq/seq.h"
#include "seq/seq_known.h"
#include "seq/seq_skip.h"
#include "snap/snap.h"
#include "sprint/sprint.h"

/*
 * The machine's one FEBI unit and the Nexus host port it is cabled to;
 * that unit drives every sequencer of the machine while R0 routes them
 * all to host 0.
 */
#define MACHINE_UNITS		1
#define MACHINE_HOST		0

/* Every sequencer's scratch RAM: 16,384 words (manual 10.1). */
#define MACHINE_SCRATCH_WORDS	16384

/* Every processor chip holds 16 processors (design-array.md 5.1). */
#define CHIP_PROCESSORS		16

_Static_assert(CM2_MACHINE_BUS_OK == (int)FE_OK &&
    CM2_MACHINE_BUS_BERR == (int)FE_BERR &&
    CM2_MACHINE_BUS_TIMEOUT == (int)FE_TIMEOUT,
    "a reply's bus status is the funnel's");
_Static_assert(CM2_MACHINE_HOSTS == CM2_NEXUS_HOSTS &&
    CM2_MACHINE_SEQUENCERS_MAX == CM2_ARRAY_MAX_SECTIONS,
    "the public route mirrors the Nexus's");
_Static_assert(CM2_MACHINE_WARNINGS_MAX == CM2_WARNINGS_MAX &&
    CM2_MACHINE_WARNING_TEXT == CM2_WARNING_TEXT,
    "the public warning log mirrors the machine's");

/*
 * struct cm2_machine and its snapshot functions, generated from
 * src/core/machine.schema, whose member lines say of each member which
 * saved field it stores or why it is not state. A member's type= in the
 * schema cannot contain a blank, so the profile's type, a pointer to
 * const, gets a one-word name here.
 */
typedef const cm2_timing_profile_t *machine_profile_ref_t;
#include "core/machine_state_gen.inc"

/*
 * The routes whose streams have snapshots (design-snapshot.md 5.4). The
 * save, the restore and the funnel row's layout line read this table, so
 * a route left out has no snapshots and fails loudly with
 * CM2_ERR_UNSUPPORTED rather than being misread.
 */
static const fe_route_t snapshot_routes[] = {
	FE_ROUTE_FULL_SYSTEM,
	FE_ROUTE_NATIVE_API,
};

/*
 * The parts of the array side whose state a schema declares, by part
 * (design-snapshot.md 5.3). The array root lays out every part this
 * table names, and saves and restores every part installed with schema
 * hooks; create_array() refuses to install such a part unless it is this
 * table's entry, so a part's state is in snapshots and in the layout
 * text because it is here.
 */
static const cm2_array_part_ops_t *const
    machine_part_ops[CM2_ARRAY_PART_COUNT] = {
	[CM2_ARRAY_PART_ROUTER] = &router_part_ops,
	[CM2_ARRAY_PART_SPRINT] = &sprint_part_ops,
	[CM2_ARRAY_PART_IO] = &io_part_ops,
};

/* How an advance ended: the record holds a stop or failure if STOPPED. */
typedef enum advance_end {
	ADVANCE_REACHED,
	ADVANCE_STOPPED
} advance_end_t;

static cm2_status_t	check_config(const cm2_config_t *config,
			    const cm2_machine_params_t *params,
			    cm2_error_t *error);
static cm2_status_t	create_parts(cm2_machine_t *m,
			    const cm2_machine_params_t *params,
			    cm2_error_t *error);
static cm2_status_t	create_array(cm2_machine_t *m, bool strict,
			    cm2_error_t *error);
static cm2_status_t	install_sprint(cm2_machine_t *m,
			    cm2_array_params_t *params, cm2_error_t *error);
static cm2_status_t	install_io(cm2_machine_t *m, cm2_array_params_t *params,
			    cm2_error_t *error);
static cm2_status_t	create_seq(cm2_machine_t *m, bool strict,
			    cm2_error_t *error);
static cm2_status_t	create_febi(cm2_machine_t *m,
			    const cm2_machine_params_t *params,
			    cm2_error_t *error);
static cm2_status_t	create_funnel(cm2_machine_t *m, cm2_error_t *error);

static advance_end_t	machine_advance(cm2_machine_t *m, uint64_t target_ns);
static bool		run_events_by_tick(cm2_machine_t *m, uint64_t tick,
			    uint64_t target_ns);
static void		run_events_by_ns(cm2_machine_t *m, uint64_t ns);
static bool		next_event_tick(cm2_machine_t *m, uint64_t *tick,
			    uint64_t target_ns);
static bool		no_core_runs(const cm2_machine_t *m);

static void		record_stop(cm2_machine_t *m, cm2_stop_source_t source,
			    uint32_t reason, uint64_t cycle, uint64_t time_ns,
			    const cm2_error_t *explanation);
static void		record_failure(cm2_machine_t *m,
			    cm2_stop_source_t source, uint64_t time_ns,
			    const cm2_error_t *error);
static void		record_subsystem_stop(cm2_machine_t *m,
			    uint64_t time_ns);
static void		record_febi_stop(cm2_machine_t *m,
			    const febi_stop_t *stop);
static void		stop_from_funnel(const cm2_machine_t *m,
			    const fe_end_info_t *end, cm2_machine_stop_t *stop);
static void		funnel_stop_from_record(const cm2_machine_t *m,
			    fe_stop_t *stop);

static cm2_status_t	require_native_stream(const cm2_machine_t *m,
			    cm2_error_t *error);
static cm2_status_t	ended_status(const cm2_machine_t *m,
			    cm2_error_t *error);
static cm2_status_t	native_access(cm2_machine_t *m, uint32_t unit,
			    uint32_t offset, bool write, uint32_t value,
			    cm2_machine_reply_t *reply, cm2_error_t *error);
static uint32_t		input_capacity(cm2_machine_t *m);

/* The FEBI's services (febi_machine_ops_t). */
static cm2_status_t	febi_advance(void *machine, uint64_t stamp_ns,
			    bool *stopped, cm2_error_t *error);
static cm2_status_t	febi_record_inference(void *machine,
			    cm2_inference_t inference, cm2_error_t *error);

static const febi_machine_ops_t machine_febi_ops = {
	.advance = febi_advance,
	.record_inference = febi_record_inference,
};

/* The front-end port (fe_port_ops_t). */
static bool	port_advance(void *machine, uint64_t time_ns,
		    fe_stop_t *stop);
static bool	port_cycle(void *machine, const fe_cycle_t *cycle,
		    fe_cycle_result_t *result, fe_stop_t *stop);
static bool	port_acknowledge(void *machine, uint8_t level,
		    uint64_t stamp_ns, fe_iack_result_t *result,
		    fe_stop_t *stop);
static bool	port_bus_reset(void *machine, uint64_t stamp_ns,
		    fe_stop_t *stop);
static bool	port_post(void *machine, const fe_cycle_t *cycle,
		    bool *accepted, fe_stop_t *stop);
static bool	port_irq_levels(void *machine, uint64_t stamp_ns,
		    uint8_t *levels, fe_stop_t *stop);
static bool	port_credit(void *machine, uint32_t *credit, fe_stop_t *stop);
static bool	port_charge_trace(void *machine, uint64_t bytes);
static void	port_record_image_selection(void *machine);

static const fe_port_ops_t machine_port_ops = {
	.advance = port_advance,
	.cycle = port_cycle,
	.acknowledge = port_acknowledge,
	.bus_reset = port_bus_reset,
	.post = port_post,
	.irq_levels = port_irq_levels,
	.credit = port_credit,
	.charge_trace = port_charge_trace,
	.record_image_selection = port_record_image_selection,
};

/* Creation and destruction. */

cm2_status_t
cm2_machine_create(const cm2_config_t *config,
    const cm2_machine_params_t *params, cm2_machine_t **machinep,
    cm2_error_t *error)
{
	const fe_stream_t stream = {
		.start_ns = 0,
		.quantum_ns = 0,
		.bus_timeout_ns = 0,
		.instruction_ns = 0,
		.route = FE_ROUTE_NATIVE_API,
		.posting = false,
	};
	cm2_machine_t *m;
	fe_funnel_t *funnel;
	fe_reply_t initial;
	cm2_status_t status;

	status = machine_create_unbegun(config, params, &m, &funnel, error);
	if (status != CM2_OK) {
		*machinep = NULL;
		return (status);
	}
	/*
	 * A fresh funnel's stream begins whatever happens; a run that ends at
	 * once (a trace allowance too small for the header) shows in its end,
	 * which every native call reads.
	 */
	status = fe_begin(funnel, &stream, &initial, error);
	if (status != CM2_OK) {
		cm2_machine_destroy(m);
		*machinep = NULL;
		return (status);
	}
	m->native = true;
	*machinep = m;
	return (CM2_OK);
}

cm2_status_t
machine_create_unbegun(const cm2_config_t *config,
    const cm2_machine_params_t *params, cm2_machine_t **machine,
    fe_funnel_t **funnel, cm2_error_t *error)
{
	cm2_machine_t *m;
	cm2_status_t status;

	*machine = NULL;
	*funnel = NULL;
	status = check_config(config, params, error);
	if (status != CM2_OK)
		return (status);
	m = calloc(1, sizeof(*m));
	if (m == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "no memory for the machine"));
	m->config = *config;
	m->fastpaths = params->fastpaths;
	m->strict = params->strict;
	cm2_budget_init(&m->budget, &params->limits);
	cm2_inference_record_init(&m->parsed_inferences);
	cm2_warning_log_init(&m->warnings);

	status = create_parts(m, params, error);
	if (status != CM2_OK) {
		cm2_machine_destroy(m);
		return (status);
	}
	*machine = m;
	*funnel = m->funnel;
	return (CM2_OK);
}

void
cm2_machine_destroy(cm2_machine_t *m)
{
	if (m == NULL)
		return;
	fe_funnel_free(m->funnel);
	febi_free(m->febi);
	seq_destroy(m->seq, &m->budget);
	cm2_array_destroy(m->array);
	net_release(&m->net);
	sprint_destroy(m->sprint);
	io_part_free(m->io);
	free(m->chip_kinds);
	cm2_budget_fini(&m->budget);
	free(m);
}

/*
 * What the build assembles: every partition the configuration's own
 * rules admit, of one, two or four sequencers; one FEBI unit (machines
 * of several are planned work); and an EEPROM image whose digest is that
 * of its bytes.
 */
static cm2_status_t
check_config(const cm2_config_t *config, const cm2_machine_params_t *params,
    cm2_error_t *error)
{
	cm2_sha256_digest_t digest;
	cm2_status_t status;

	status = cm2_config_validate(config, error);
	if (status != CM2_OK)
		return (status);
	if (config->febi_units != MACHINE_UNITS)
		return (cm2_error_set(error, CM2_ERR_UNSUPPORTED,
		    "febi-units %u: this build assembles machines of one "
		    "FEBI unit", config->febi_units));
	if (params->febi_eeprom != NULL) {
		cm2_sha256(params->febi_eeprom->bytes,
		    sizeof(params->febi_eeprom->bytes), params->fastpaths,
		    &digest);
		if (memcmp(&digest, &params->febi_eeprom->digest,
		    sizeof(digest)) != 0)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "the FEBI EEPROM image's digest is not the "
			    "SHA-256 of its bytes"));
	}
	return (CM2_OK);
}

uint32_t
cm2_machine_params_cost_model(const cm2_machine_params_t *params)
{
	return (params->cost_model != 0 ? params->cost_model :
	    CM2_COST_MODEL_VERSION);
}

/*
 * The parts in the order each needs the ones before it: the cost model,
 * the array, the sequencer over both, the FEBI over the sequencer's port,
 * and the funnel over the FEBI. A failure leaves what was built for
 * cm2_machine_destroy().
 */
static cm2_status_t
create_parts(cm2_machine_t *m, const cm2_machine_params_t *params,
    cm2_error_t *error)
{
	uint32_t version = cm2_machine_params_cost_model(params);
	cm2_frontend_timing_t frontend;
	cm2_status_t status;

	status = cm2_timing_init(&m->timing, version, m->config.clock_hz,
	    m->config.sequencers, &m->profile, error);
	if (status != CM2_OK)
		return (status);
	status = cm2_cost_model_frontend(version, &frontend, error);
	if (status != CM2_OK)
		return (status);
	m->reach_ns = frontend.reach_ns;
	m->identity.cost_model = version;

	status = create_array(m, params->strict, error);
	if (status != CM2_OK)
		return (status);
	status = create_seq(m, params->strict, error);
	if (status != CM2_OK)
		return (status);
	status = create_febi(m, params, error);
	if (status != CM2_OK)
		return (status);
	return (create_funnel(m, error));
}

/*
 * Every chip of the configured kind; the matrix boards' bounded model;
 * the router and the cube wires (design-router.md 7.2); SPRINT and its
 * FPUs where the build models the configuration (design-sprint-fpu.md
 * 1.5, 6.9); the I/O system, with the configuration's board or none;
 * the parts the model lacks present without a model, so a bundle that
 * uses one stops.
 */
static cm2_status_t
create_array(cm2_machine_t *m, bool strict, cm2_error_t *error)
{
	uint32_t chips = m->config.processors / CHIP_PROCESSORS;
	cm2_array_params_t params;
	cm2_status_t status;

	m->chip_kinds = calloc(chips, sizeof(*m->chip_kinds));
	if (m->chip_kinds == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "no memory for the machine's chip kinds"));
	for (uint32_t chip = 0; chip < chips; chip++)
		m->chip_kinds[chip] = m->config.chip;

	bzero(&params, sizeof(params));
	params.processors = m->config.processors;
	params.memory_bits = m->config.memory_bits;
	params.sections = m->config.sequencers;
	params.first_chip = 0;
	params.chip_kinds = m->chip_kinds;
	params.fastpaths = m->fastpaths;
	params.strict = strict;
	params.budget = &m->budget;
	params.part_state[CM2_ARRAY_PART_ROUTER] = CM2_ARRAY_PART_UNMODELED;
	params.part_state[CM2_ARRAY_PART_CUBE_WIRES] = CM2_ARRAY_PART_UNMODELED;
	params.part_state[CM2_ARRAY_PART_SPRINT] = CM2_ARRAY_PART_UNMODELED;
	array_board_install(&params, &m->board);
	params.part_state[CM2_ARRAY_PART_DIRECT_PATH] =
	    CM2_ARRAY_PART_UNMODELED;
	status = net_install(&params, &m->net, error);
	if (status != CM2_OK)
		return (status);
	status = install_io(m, &params, error);
	if (status != CM2_OK)
		return (status);
	status = install_sprint(m, &params, error);
	if (status != CM2_OK)
		return (status);
	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		if (params.part_ops[p] != NULL &&
		    params.part_ops[p]->encode != NULL &&
		    params.part_ops[p] != machine_part_ops[p])
			cm2_fatal("create_array: part %s has schema state but "
			    "is not the machine's table entry",
			    cm2_array_part_name((cm2_array_part_t)p));
	}
	return (cm2_array_create(&params, &m->array, error));
}

/*
 * SPRINT, modeled with the configuration's FPUs: every variant the
 * configuration names has a model, and sprint_create() refuses a
 * configuration the build does not model.
 */
static cm2_status_t
install_sprint(cm2_machine_t *m, cm2_array_params_t *params,
    cm2_error_t *error)
{
	sprint_config_t config;
	cm2_status_t status;

	status = sprint_config_of(params, m->config.sprint, m->config.fpu,
	    &config, error);
	if (status != CM2_OK)
		return (status);
	status = sprint_create(&config, &m->budget, &m->sprint, error);
	if (status != CM2_OK)
		return (status);
	sprint_install(m->sprint, params);
	return (CM2_OK);
}

/*
 * The I/O system, modeled on every machine: with the configuration's
 * board, or without one, where every command still executes.
 */
static cm2_status_t
install_io(cm2_machine_t *m, cm2_array_params_t *params, cm2_error_t *error)
{
	io_part_params_t io_params;
	cm2_status_t status;

	bzero(&io_params, sizeof(io_params));
	io_params.io = m->config.io;
	io_params.sections = m->config.sequencers;
	io_params.section_chips = m->config.processors / CHIP_PROCESSORS /
	    m->config.sequencers;
	io_params.budget = &m->budget;
	status = io_part_create(&io_params, &m->io, error);
	if (status != CM2_OK)
		return (status);
	io_part_install(m->io, params);
	return (CM2_OK);
}

static cm2_status_t
create_seq(cm2_machine_t *m, bool strict, cm2_error_t *error)
{
	seq_params_t params;
	cm2_status_t status;

	bzero(&params, sizeof(params));
	params.fastpaths = m->fastpaths;
	params.warnings = &m->warnings;
	params.cores = m->config.sequencers;
	params.scratch_words = MACHINE_SCRATCH_WORDS;
	params.clock_hz = m->config.clock_hz;
	params.layout = cm2_layout_for_fpu(m->config.fpu);
	/* The array is made first; the tags take its placement's value. */
	params.section_chips = cm2_array_section_chips(m->array);
	params.strict = strict;
	status = seq_create(&params, &m->budget, &m->seq, error);
	if (status != CM2_OK)
		return (status);

	m->env.array = m->array;
	m->env.timing = &m->timing;
	m->env.profile = m->profile;
	m->env.route = &m->route;
	m->env.budget = &m->budget;
	m->env.observer = NULL;
	m->seq_port.seq = m->seq;
	m->seq_port.env = &m->env;
	return (CM2_OK);
}

static cm2_status_t
create_febi(cm2_machine_t *m, const cm2_machine_params_t *params,
    cm2_error_t *error)
{
	febi_params_t febi_params;
	cm2_status_t status;

	bzero(&febi_params, sizeof(febi_params));
	febi_params.seq_ops = &seq_febi_ops;
	febi_params.seq = &m->seq_port;
	febi_params.machine_ops = &machine_febi_ops;
	febi_params.machine = m;
	febi_params.profile = m->profile;
	febi_params.eeprom = params->febi_eeprom;
	febi_params.fastpaths = m->fastpaths;
	febi_params.clock_hz = m->config.clock_hz;
	febi_params.sequencers = m->config.sequencers;
	febi_params.host = MACHINE_HOST;
	febi_params.strict = params->strict;
	status = febi_create(&febi_params, &m->febi, error);
	if (status != CM2_OK)
		return (status);
	febi_route(m->febi, &m->route);
	m->identity.febi_eeprom_digest = *febi_eeprom_initial_digest(m->febi);
	return (CM2_OK);
}

static cm2_status_t
create_funnel(cm2_machine_t *m, cm2_error_t *error)
{
	fe_port_t port;

	bzero(&port, sizeof(port));
	port.ops = &machine_port_ops;
	port.machine = m;
	febi_disconnected_image(&port.disconnected);
	port.posting = febi_posting_range();
	port.reach_ns = m->reach_ns;
	port.units = MACHINE_UNITS;
	return (fe_funnel_create(&port, &m->funnel, error));
}

/* The scheduler (design-sequencer.md 6.12). */

/*
 * Run the machine to target_ns: every slot that begins before the
 * target's first tick, each FEBI event before the first slot it is due
 * by, and the FEBI's sampling after each slot whose lines changed; then
 * the events due by the target, and halted time when no core runs. With
 * seq-idle-skip or seq-active-skip on, the summary at the cores' heads
 * skips whole periods that begin before both the cut and the next
 * event's first tick. A machine whose run has stopped runs nothing. A
 * stop or failure on the way is in the record when it returns
 * ADVANCE_STOPPED. Each advance first takes a serial of its own, so an
 * active summary serves only the advance in which its log ended.
 */
static advance_end_t
machine_advance(cm2_machine_t *m, uint64_t target_ns)
{
	bool skipping = cm2_fastpath_enabled(m->fastpaths,
	    CM2_FASTPATH_SEQ_IDLE_SKIP) || cm2_fastpath_enabled(m->fastpaths,
	    CM2_FASTPATH_SEQ_ACTIVE_SKIP);
	seq_skip_result_t skipped;
	seq_slot_result_t slot;
	uint64_t cut, start, limit, slot_ns;
	cm2_status_t status;
	cm2_error_t error;

	m->env.advance++;
	if (m->stopped)
		return (ADVANCE_STOPPED);
	cm2_error_clear(&error);
	if (cm2_time_tick_ceil(target_ns, m->config.clock_hz, &cut,
	    &error) != CM2_OK) {
		record_failure(m, CM2_STOP_SEQUENCER, target_ns, &error);
		return (ADVANCE_STOPPED);
	}
	febi_route(m->febi, &m->route);

	for (;;) {
		start = m->timing.next_start_tick;
		if (no_core_runs(m) || start >= cut)
			break;
		if (!run_events_by_tick(m, start, target_ns))
			return (ADVANCE_STOPPED);
		if (skipping) {
			if (!next_event_tick(m, &limit, target_ns))
				return (ADVANCE_STOPPED);
			if (limit > cut)
				limit = cut;
			status = seq_skip_apply(m->seq, &m->env, limit,
			    &skipped, &error);
			if (status != CM2_OK) {
				record_failure(m, CM2_STOP_SEQUENCER,
				    target_ns, &error);
				return (ADVANCE_STOPPED);
			}
			m->periods_skipped += skipped.periods;
			if (skipped.active)
				m->active_periods_skipped += skipped.periods;
			if (skipped.active && skipped.refused != NULL)
				m->active_refusals++;
			if (skipped.periods > 0)
				continue;
		}
		status = seq_slot(m->seq, &m->env, &slot, &error);
		if (status != CM2_OK) {
			record_failure(m, CM2_STOP_SEQUENCER, target_ns,
			    &error);
			return (ADVANCE_STOPPED);
		}
		if (slot.lines_changed)
			febi_sample(m->febi);
		if (slot.outcome == SEQ_STOPPED) {
			/* An access sees the slot from just after its start. */
			if (cm2_time_ns_after(slot.start_tick,
			    m->config.clock_hz, &slot_ns, &error) != CM2_OK) {
				record_failure(m, CM2_STOP_SEQUENCER,
				    target_ns, &error);
				return (ADVANCE_STOPPED);
			}
			record_subsystem_stop(m, slot_ns);
			return (ADVANCE_STOPPED);
		}
	}
	run_events_by_ns(m, target_ns);
	if (no_core_runs(m))
		cm2_timing_idle_until(m->profile, &m->timing, cut);
	return (ADVANCE_REACHED);
}

/*
 * Run every FEBI event due by a slot that starts at tick: those whose
 * stamp's first tick is at or before it, in stamp order. false, with the
 * failure recorded, when a stamp has no tick.
 */
static bool
run_events_by_tick(cm2_machine_t *m, uint64_t tick, uint64_t target_ns)
{
	uint64_t event_tick;

	for (;;) {
		if (!next_event_tick(m, &event_tick, target_ns))
			return (false);
		if (event_tick > tick)
			return (true);
		febi_run_event(m->febi);
	}
}

/* Run every FEBI event whose stamp is at or before ns, in stamp order. */
static void
run_events_by_ns(cm2_machine_t *m, uint64_t ns)
{
	while (febi_next_event_ns(m->febi) <= ns)
		febi_run_event(m->febi);
}

/* The first tick of the next FEBI event, or UINT64_MAX with none. */
static bool
next_event_tick(cm2_machine_t *m, uint64_t *tick, uint64_t target_ns)
{
	uint64_t event_ns = febi_next_event_ns(m->febi);
	cm2_error_t error;

	if (event_ns == UINT64_MAX) {
		*tick = UINT64_MAX;
		return (true);
	}
	cm2_error_clear(&error);
	if (cm2_time_tick_ceil(event_ns, m->config.clock_hz, tick,
	    &error) != CM2_OK) {
		record_failure(m, CM2_STOP_FEBI, target_ns, &error);
		return (false);
	}
	return (true);
}

static bool
no_core_runs(const cm2_machine_t *m)
{
	return (seq_running_mask(m->seq) == 0);
}

/* The machine stop record (design D26; design-sequencer.md 9). */

/*
 * The one writer of the record: the first stop of the run is kept, and
 * every later one, which can only follow from it, changes nothing.
 *
 * The record and the funnel's END share the code but not the time. The
 * record's time is when the machine stopped: a slot stop's first visible
 * nanosecond, which precedes the target of the advance that ran the
 * slot, or an access's stamp. END's is the stamp of the request that
 * ended the stream, at or after every advance target it set, so END's
 * time is never earlier than the record's.
 */
static void
record_stop(cm2_machine_t *m, cm2_stop_source_t source, uint32_t reason,
    uint64_t cycle, uint64_t time_ns, const cm2_error_t *explanation)
{
	if (m->stopped)
		return;
	m->stop.source = source;
	m->stop.reason = reason & CM2_STOP_REASON_MASK;
	m->stop.cycle = cycle;
	m->stop.time_ns = time_ns;
	m->stop.explanation = *explanation;
	/* The funnel requires a stop's status to name a failure. */
	if (m->stop.explanation.status == CM2_OK)
		m->stop.explanation.status = CM2_ERR_INTERNAL;
	m->stopped = true;
}

/* A failure of source's operation, at the next cycle to issue. */
static void
record_failure(cm2_machine_t *m, cm2_stop_source_t source, uint64_t time_ns,
    const cm2_error_t *error)
{
	record_stop(m, source, CM2_STOP_FAILED, cm2_array_next_cycle(m->array),
	    time_ns, error);
}

/*
 * The stop a subsystem raised and recorded itself, read from its own
 * record: the sequencer's, or else the array's. Only one of them can
 * have stopped the run, since the first stop ends it; if neither has,
 * the caller was told of a stop that no record holds, an internal error.
 */
static void
record_subsystem_stop(cm2_machine_t *m, uint64_t time_ns)
{
	const cm2_seq_stop_t *seq_stop = seq_stop_record(m->seq);
	cm2_array_stop_info_t array_stop;
	cm2_array_view_t view;
	cm2_error_t explanation;
	cm2_status_t status;

	if (m->stopped)
		return;
	cm2_error_clear(&explanation);
	if (seq_stop != NULL) {
		(void)cm2_error_set(&explanation,
		    seq_stop->reason == CM2_SEQ_STOP_BUDGET ? CM2_ERR_BUDGET :
		    CM2_ERR_UNSUPPORTED, "sequencer stop %s on sequencer %u at "
		    "0x%05x: %s", cm2_seq_stop_name(seq_stop->reason),
		    seq_stop->core, seq_stop->address, seq_stop_text(m->seq));
		record_stop(m, CM2_STOP_SEQUENCER, (uint32_t)seq_stop->reason,
		    seq_stop->cycle, time_ns, &explanation);
		return;
	}
	if (cm2_array_run_state(m->array) == CM2_ARRAY_STOPPED) {
		status = cm2_array_observe(m->array, CM2_ARRAY_NOW, &view,
		    &explanation);
		if (status == CM2_OK)
			status = cm2_array_read_stop(&view, &array_stop,
			    &explanation);
		if (status != CM2_OK) {
			record_failure(m, CM2_STOP_ARRAY, time_ns,
			    &explanation);
			return;
		}
		/*
		 * part-unmodeled names the part and the action needing it;
		 * the array sets the part only with the action, and the
		 * detail, bus-read-conflict's other action, only with it too.
		 */
		if (array_stop.detail != NULL)
			(void)cm2_error_set(&explanation, CM2_ERR_UNSUPPORTED,
			    "array stop %s at cycle %llu, %s beside %s: %s",
			    array_stop.reason,
			    (unsigned long long)array_stop.cycle,
			    array_stop.action, array_stop.detail,
			    array_stop.description);
		else if (array_stop.part != NULL)
			(void)cm2_error_set(&explanation, CM2_ERR_UNSUPPORTED,
			    "array stop %s at cycle %llu, part %s (action %s): "
			    "%s", array_stop.reason,
			    (unsigned long long)array_stop.cycle,
			    array_stop.part, array_stop.action,
			    array_stop.description);
		else
			(void)cm2_error_set(&explanation, CM2_ERR_UNSUPPORTED,
			    "array stop %s at cycle %llu: %s",
			    array_stop.reason,
			    (unsigned long long)array_stop.cycle,
			    array_stop.description);
		record_stop(m, CM2_STOP_ARRAY, array_stop.reason_value,
		    array_stop.cycle, time_ns, &explanation);
		return;
	}
	(void)cm2_error_set(&explanation, CM2_ERR_INTERNAL,
	    "a stop was reported at %llu ns that no subsystem recorded",
	    (unsigned long long)time_ns);
	record_failure(m, CM2_STOP_SEQUENCER, time_ns, &explanation);
}

/*
 * A stop a FEBI accessor reports: its own code when it raised the stop,
 * otherwise the stop another subsystem recorded on the way. A stop at an
 * access is shown at the access's stamp; the credit's, which has none,
 * at the stamp of the reply that collects it, which the funnel names
 * when it collects the reply's interrupt levels, just before the credit
 * (port_stamp_ns).
 */
static void
record_febi_stop(cm2_machine_t *m, const febi_stop_t *stop)
{
	uint64_t time_ns = stop->operation == FEBI_OPERATION_CREDIT ?
	    m->port_stamp_ns : stop->stamp_ns;

	if (!stop->raised) {
		record_subsystem_stop(m, time_ns);
		return;
	}
	record_stop(m, (cm2_stop_source_t)CM2_STOP_CODE_SOURCE(stop->code),
	    CM2_STOP_CODE_REASON(stop->code), cm2_array_next_cycle(m->array),
	    time_ns, &stop->error);
}

/*
 * A stop the funnel raised itself, at the end it wrote: its own source
 * and reason, the machine's next cycle and the end's time.
 */
static void
stop_from_funnel(const cm2_machine_t *m, const fe_end_info_t *end,
    cm2_machine_stop_t *stop)
{
	stop->source = (cm2_stop_source_t)CM2_STOP_CODE_SOURCE(end->stop_code);
	stop->reason = CM2_STOP_CODE_REASON(end->stop_code);
	stop->cycle = cm2_array_next_cycle(m->array);
	stop->time_ns = end->time_ns;
	stop->explanation = end->error;
}

/* The record as the funnel's stop: one code for END and the record. */
static void
funnel_stop_from_record(const cm2_machine_t *m, fe_stop_t *stop)
{
	if (!m->stopped)
		cm2_fatal("a port operation stopped with no stop recorded");
	stop->code = cm2_machine_stop_code(&m->stop);
	stop->error = m->stop.explanation;
}

/* The FEBI's services. */

static cm2_status_t
febi_advance(void *machine, uint64_t stamp_ns, bool *stopped,
    cm2_error_t *error)
{
	cm2_machine_t *m = machine;

	*stopped = false;
	if (machine_advance(m, stamp_ns) == ADVANCE_REACHED)
		return (CM2_OK);
	if (m->stop.reason == CM2_STOP_FAILED) {
		*error = m->stop.explanation;
		return (error->status);
	}
	*stopped = true;
	return (CM2_OK);
}

static cm2_status_t
febi_record_inference(void *machine, cm2_inference_t inference,
    cm2_error_t *error)
{
	cm2_machine_t *m = machine;

	return (cm2_array_record_inference(m->array, inference, error));
}

/* The front-end port: each operation is the FEBI's, its stop recorded. */

static bool
port_advance(void *machine, uint64_t time_ns, fe_stop_t *stop)
{
	cm2_machine_t *m = machine;

	m->port_stamp_ns = time_ns;
	if (machine_advance(m, time_ns) == ADVANCE_REACHED)
		return (true);
	funnel_stop_from_record(m, stop);
	return (false);
}

static bool
port_cycle(void *machine, const fe_cycle_t *cycle, fe_cycle_result_t *result,
    fe_stop_t *stop)
{
	cm2_machine_t *m = machine;
	febi_stop_t febi_stop;

	m->port_stamp_ns = cycle->stamp_ns;
	if (febi_cycle(m->febi, cycle, result, &febi_stop))
		return (true);
	record_febi_stop(m, &febi_stop);
	funnel_stop_from_record(m, stop);
	return (false);
}

static bool
port_acknowledge(void *machine, uint8_t level, uint64_t stamp_ns,
    fe_iack_result_t *result, fe_stop_t *stop)
{
	cm2_machine_t *m = machine;
	febi_stop_t febi_stop;

	m->port_stamp_ns = stamp_ns;
	if (febi_acknowledge(m->febi, level, stamp_ns, result, &febi_stop))
		return (true);
	record_febi_stop(m, &febi_stop);
	funnel_stop_from_record(m, stop);
	return (false);
}

static bool
port_bus_reset(void *machine, uint64_t stamp_ns, fe_stop_t *stop)
{
	cm2_machine_t *m = machine;
	febi_stop_t febi_stop;

	m->port_stamp_ns = stamp_ns;
	if (febi_bus_reset(m->febi, stamp_ns, &febi_stop))
		return (true);
	record_febi_stop(m, &febi_stop);
	funnel_stop_from_record(m, stop);
	return (false);
}

static bool
port_post(void *machine, const fe_cycle_t *cycle, bool *accepted,
    fe_stop_t *stop)
{
	cm2_machine_t *m = machine;
	febi_stop_t febi_stop;

	m->port_stamp_ns = cycle->stamp_ns;
	if (febi_post(m->febi, cycle, accepted, &febi_stop))
		return (true);
	record_febi_stop(m, &febi_stop);
	funnel_stop_from_record(m, stop);
	return (false);
}

static bool
port_irq_levels(void *machine, uint64_t stamp_ns, uint8_t *levels,
    fe_stop_t *stop)
{
	cm2_machine_t *m = machine;
	febi_stop_t febi_stop;

	m->port_stamp_ns = stamp_ns;
	if (febi_collect_irq(m->febi, stamp_ns, levels, &febi_stop))
		return (true);
	record_febi_stop(m, &febi_stop);
	funnel_stop_from_record(m, stop);
	return (false);
}

static bool
port_credit(void *machine, uint32_t *credit, fe_stop_t *stop)
{
	cm2_machine_t *m = machine;
	febi_stop_t febi_stop;

	if (febi_credit(m->febi, credit, &febi_stop))
		return (true);
	record_febi_stop(m, &febi_stop);
	funnel_stop_from_record(m, stop);
	return (false);
}

static bool
port_charge_trace(void *machine, uint64_t bytes)
{
	cm2_machine_t *m = machine;

	return (cm2_budget_charge(&m->budget, CM2_RESOURCE_TRACE_BYTES, bytes,
	    NULL) == CM2_OK);
}

/*
 * Record febi-disconnected-image through the FEBI's non-stopping
 * recorder, where the machine stands. The recorder drains the array's
 * queue first, so it can fail in two ways (design-array.md 9.1):
 *  - a model failure, an internal error of the array or a queued bundle
 *    that stops, is a function of the input, so a replay of the
 *    recording meets it at the same point;
 *  - a host failure, the packed engine unable to commit a page
 *    (cm2_vm_commit(), reported through array_fail_host()), is a
 *    condition of the host, not machine state, and a replay need not
 *    meet it, as for every drain the machine performs.
 * Either goes into the stop record through record_failure(), because
 * record_stop() is the machine's one stop writer; it keeps the first stop,
 * so a run that already stopped keeps its stop. The failure is shown at
 * the end's time, never after END's (record_stop()). END's reason stays
 * as it is, because the funnel had already ended the run before it
 * called this.
 */
static void
port_record_image_selection(void *machine)
{
	cm2_machine_t *m = machine;
	const fe_end_info_t *end = fe_ended(m->funnel);
	cm2_error_t error;

	if (end == NULL)
		cm2_fatal("the image was selected before the run ended");
	cm2_error_clear(&error);
	if (febi_record_disconnected_image(m->febi, &error) != CM2_OK)
		record_failure(m, CM2_STOP_FEBI, end->time_ns, &error);
}

/* The native API (design-sequencer.md 7.3). */

/* The native calls run only on the native stream. */
static cm2_status_t
require_native_stream(const cm2_machine_t *m, cm2_error_t *error)
{
	if (!m->native)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the machine was built for another stream, which drives "
		    "it through its funnel"));
	return (CM2_OK);
}

/*
 * The status of a call that finds the run ended: CM2_OK after a modeled
 * stop, and after a failure, or any end that is no stop, that end's
 * status and diagnostic.
 */
static cm2_status_t
ended_status(const cm2_machine_t *m, cm2_error_t *error)
{
	const fe_end_info_t *end = fe_ended(m->funnel);

	if (end->why == FE_END_STOP &&
	    CM2_STOP_CODE_REASON(end->stop_code) != CM2_STOP_FAILED)
		return (CM2_OK);
	if (error != NULL)
		*error = end->error;
	return (end->error.status);
}

/* One D32 access at the machine's current time, through the funnel. */
static cm2_status_t
native_access(cm2_machine_t *m, uint32_t unit, uint32_t offset, bool write,
    uint32_t value, cm2_machine_reply_t *reply, cm2_error_t *error)
{
	uint64_t now_ns = fe_last_completion(m->funnel);
	fe_access_t access;
	fe_reply_t answer;
	cm2_status_t status;

	bzero(reply, sizeof(*reply));
	reply->completion_ns = now_ns;
	status = require_native_stream(m, error);
	if (status != CM2_OK)
		return (status);
	if (unit >= MACHINE_UNITS)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "FEBI unit %u: the machine has %u", unit, MACHINE_UNITS));
	if (offset >= FE_UNIT_BYTES || offset % 4 != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "offset 0x%x is not a word of a unit's 64 KB block",
		    offset));
	if (fe_ended(m->funnel) != NULL) {
		reply->run = CM2_MACHINE_STOPPED;
		return (ended_status(m, error));
	}

	bzero(&access, sizeof(access));
	access.stamp_ns = now_ns;
	access.kind = write ? FE_WRITE : FE_READ;
	access.offset = offset;
	access.data = write ? value : 0;
	access.width = 4;
	access.unit = (uint8_t)unit;
	(void)fe_access(m->funnel, &access, &answer);
	reply->completion_ns = answer.completion_ns;
	if (fe_ended(m->funnel) != NULL) {
		reply->run = CM2_MACHINE_STOPPED;
		return (ended_status(m, error));
	}
	reply->value = write ? 0 : answer.data;
	reply->bus = (uint8_t)answer.status;
	reply->run = CM2_MACHINE_REACHED;
	return (CM2_OK);
}

cm2_status_t
cm2_machine_read(cm2_machine_t *m, uint32_t unit, uint32_t offset,
    cm2_machine_reply_t *reply, cm2_error_t *error)
{
	return (native_access(m, unit, offset, false, 0, reply, error));
}

cm2_status_t
cm2_machine_write(cm2_machine_t *m, uint32_t unit, uint32_t offset,
    uint32_t value, cm2_machine_reply_t *reply, cm2_error_t *error)
{
	return (native_access(m, unit, offset, true, value, reply, error));
}

/* The words the unit's host may push now without loss. */
static uint32_t
input_capacity(cm2_machine_t *m)
{
	cm2_nexus_route_t route;
	cm2_seq_lines_t lines;

	febi_route(m->febi, &route);
	cm2_seq_host_lines(m->seq, &route, MACHINE_HOST, &lines);
	return (lines.ififo_capacity);
}

cm2_status_t
cm2_machine_issue(cm2_machine_t *m, uint32_t unit,
    const cm2_symbols_t *symbols, const char *name, const uint32_t *args,
    size_t nargs, size_t *pushed, bool *dropped, cm2_machine_reply_t *reply,
    cm2_error_t *error)
{
	const cm2_routine_t *routine;
	uint32_t word, before;
	fe_reply_t answer;
	cm2_status_t status;

	*pushed = 0;
	*dropped = false;
	bzero(reply, sizeof(*reply));
	status = require_native_stream(m, error);
	if (status != CM2_OK)
		return (status);
	if (unit >= MACHINE_UNITS)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "FEBI unit %u: the machine has %u", unit, MACHINE_UNITS));
	routine = cm2_symbols_find(symbols, name);
	if (routine == NULL)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the symbol file names no routine \"%.64s\"", name));
	if (routine->dispatch == 0 || routine->dispatch > 0xfffu)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "routine %.64s has no 12-bit dispatch code", name));
	if (nargs == 0 || args[0] > 0xfffffu)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "routine %.64s needs a first argument of at most 20 bits",
		    name));

	for (size_t i = 0; i < nargs; i++) {
		word = i == 0 ? routine->dispatch << 20 | args[0] : args[i];
		/*
		 * The capacity before the push is read at the push's own
		 * stamp, which a yield there advances the machine to, so no
		 * slot between the two readings can raise it. A stop on the
		 * way ends the run, which the write then finds.
		 */
		(void)fe_yield(m->funnel, fe_last_completion(m->funnel), false,
		    false, &answer);
		before = input_capacity(m);
		status = cm2_machine_write(m, unit, FEBI_UCFIFO, word, reply,
		    error);
		if (status != CM2_OK || reply->run == CM2_MACHINE_STOPPED ||
		    reply->bus != CM2_MACHINE_BUS_OK)
			return (status);
		if (input_capacity(m) >= before) {
			*dropped = true;
			return (CM2_OK);
		}
		(*pushed)++;
	}
	return (CM2_OK);
}

cm2_status_t
cm2_machine_run(cm2_machine_t *m, uint64_t ns, cm2_machine_run_t *run,
    cm2_error_t *error)
{
	uint64_t now_ns = fe_last_completion(m->funnel);
	uint64_t latest_ns = CM2_TIME_MAX_NS - m->reach_ns;
	fe_reply_t reply;
	cm2_status_t status;

	*run = CM2_MACHINE_REACHED;
	status = require_native_stream(m, error);
	if (status != CM2_OK)
		return (status);
	if (fe_ended(m->funnel) != NULL) {
		*run = CM2_MACHINE_STOPPED;
		return (ended_status(m, error));
	}
	if (now_ns > latest_ns || ns > latest_ns - now_ns)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "a run of %llu ns from %llu ns passes %llu ns, the latest "
		    "time that leaves the FEBI room below 2^63 ns",
		    (unsigned long long)ns, (unsigned long long)now_ns,
		    (unsigned long long)latest_ns));
	(void)fe_yield(m->funnel, now_ns + ns, false, false, &reply);
	if (fe_ended(m->funnel) != NULL) {
		*run = CM2_MACHINE_STOPPED;
		return (ended_status(m, error));
	}
	return (CM2_OK);
}

cm2_status_t
cm2_machine_step(cm2_machine_t *m, uint64_t slots, uint64_t *ran,
    cm2_machine_run_t *run, cm2_error_t *error)
{
	uint64_t latest_ns = CM2_TIME_MAX_NS - m->reach_ns;
	uint64_t start, slot_ns;
	fe_reply_t reply;
	cm2_status_t status;

	*ran = 0;
	*run = CM2_MACHINE_REACHED;
	status = require_native_stream(m, error);
	if (status != CM2_OK)
		return (status);

	/*
	 * Each slot is one yield at the first nanosecond after the next
	 * slot's start, whose cut admits that slot and no other, so the
	 * recording holds every advance and the funnel reports every stop;
	 * a slot is counted when the cost model timed it, stepped or
	 * skipped.
	 */
	while (*ran < slots && fe_ended(m->funnel) == NULL) {
		if (no_core_runs(m)) {
			*run = CM2_MACHINE_HALTED;
			return (CM2_OK);
		}
		start = m->timing.next_start_tick;
		if (cm2_time_ns_after(start, m->config.clock_hz, &slot_ns,
		    NULL) != CM2_OK || slot_ns > latest_ns)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "the next slot starts past %llu ns, the latest "
			    "time that leaves the FEBI room below 2^63 ns",
			    (unsigned long long)latest_ns));
		(void)fe_yield(m->funnel, slot_ns, false, false, &reply);
		if (m->timing.next_start_tick != start)
			(*ran)++;
	}
	if (fe_ended(m->funnel) != NULL) {
		*run = CM2_MACHINE_STOPPED;
		return (ended_status(m, error));
	}
	return (CM2_OK);
}

/* Inspection. */

uint64_t
cm2_machine_now_ns(const cm2_machine_t *m)
{
	return (fe_last_completion(m->funnel));
}

cm2_status_t
cm2_machine_seq_read(const cm2_machine_t *m, uint32_t core, const char *name,
    uint32_t index, uint64_t *value, cm2_error_t *error)
{
	return (seq_register_read(m->seq, core, name, index, value, error));
}

/*
 * The route derived from committed R0 now. The machine's own copy,
 * m->route, is refreshed only when an advance starts, and an R0 write
 * since then has changed R0 but not that copy, so the route is derived
 * again here.
 */
void
cm2_machine_route(const cm2_machine_t *m, cm2_machine_route_t *route)
{
	cm2_nexus_route_t derived;

	febi_route(m->febi, &derived);
	bzero(route, sizeof(*route));
	route->sequencers = m->config.sequencers;
	for (uint32_t x = 0; x < CM2_MACHINE_SEQUENCERS_MAX; x++)
		route->group[x] = derived.group[x];
	for (uint32_t host = 0; host < CM2_MACHINE_HOSTS; host++) {
		route->write_group[host] = derived.write_group[host];
		route->read_source[host] = derived.read_source[host];
		route->direct[host] = derived.direct[host];
	}
}

void
cm2_machine_identity(const cm2_machine_t *m, cm2_machine_identity_t *identity)
{
	*identity = m->identity;
}

cm2_status_t
cm2_machine_store_identity(cm2_machine_t *m, uint32_t core,
    cm2_seq_identity_t *identity, cm2_error_t *error)
{
	const seq_known_entry_t *table;
	seq_known_identity_t known;
	cm2_status_t status;
	size_t count;

	bzero(identity, sizeof(*identity));
	if (core >= seq_core_count(m->seq))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the machine has no sequencer %u", core));
	status = seq_store_digest(seq_core_store(m->seq, core), m->fastpaths,
	    &identity->digest, error);
	if (status != CM2_OK)
		return (status);
	table = seq_known_table(&count);
	(void)seq_known_identify(table, count, &identity->digest,
	    cm2_layout_for_fpu(m->config.fpu), &known);
	if (known.entry != NULL) {
		identity->image = known.entry->image_sha256_hex;
		identity->layout = known.entry->layout;
		identity->dispatch = (uint16_t)known.dispatch_cycle;
	}
	return (CM2_OK);
}

/*
 * The ring holds the code counted as number n at n modulo its size, so
 * the newest is number count - 1 and the i-th newest count - 1 - i; the
 * numbers from macros_kept on are the ones kept.
 */
void
cm2_machine_seq_macros(const cm2_machine_t *m, uint32_t core,
    uint64_t *count, uint16_t codes[CM2_SEQ_MACROS_RECENT], uint32_t *kept)
{
	const seq_observed_t *observed;
	uint64_t since_identified;

	*count = 0;
	*kept = 0;
	bzero(codes, CM2_SEQ_MACROS_RECENT * sizeof(codes[0]));
	if (core >= seq_core_count(m->seq))
		return;
	observed = seq_core_observed(m->seq, core);
	*count = observed->macros;
	since_identified = observed->macros - observed->macros_kept;
	*kept = since_identified < CM2_SEQ_MACROS_RECENT ?
	    (uint32_t)since_identified : CM2_SEQ_MACROS_RECENT;
	for (uint32_t i = 0; i < *kept; i++)
		codes[i] = observed->macro_code[(observed->macros - 1 - i) %
		    CM2_SEQ_MACROS_RECENT];
}

bool
cm2_machine_store_identified(const cm2_machine_t *m, uint32_t core,
    cm2_seq_identity_t *identity, bool *other_layout)
{
	const seq_identified_t *found;

	bzero(identity, sizeof(*identity));
	*other_layout = false;
	if (core >= seq_core_count(m->seq))
		return (false);
	found = &seq_core_observed(m->seq, core)->identified;
	if (seq_store_dirty(seq_core_store(m->seq, core)))
		return (false);
	identity->digest = found->digest;
	if (found->identity.entry != NULL) {
		identity->image = found->identity.entry->image_sha256_hex;
		identity->layout = found->identity.entry->layout;
		identity->dispatch = (uint16_t)found->identity.dispatch_cycle;
	}
	*other_layout = found->verdict == SEQ_KNOWN_OTHER_LAYOUT;
	return (true);
}

bool
cm2_machine_store_word(const cm2_machine_t *m, uint32_t core,
    uint16_t address, cm2_microword_t *word)
{
	if (core >= seq_core_count(m->seq)) {
		bzero(word, sizeof(*word));
		return (false);
	}
	*word = seq_store_raw(seq_core_store(m->seq, core))[address];
	return (true);
}

uint64_t
cm2_machine_warning_count(const cm2_machine_t *m)
{
	return (cm2_warning_log_count(&m->warnings));
}

cm2_status_t
cm2_machine_warning(const cm2_machine_t *m, uint64_t i,
    cm2_machine_warning_t *warning, cm2_error_t *error)
{
	const cm2_warning_t *entry = cm2_warning_log_entry(&m->warnings, i);
	uint64_t kept = cm2_warning_log_count(&m->warnings);

	if (kept > CM2_WARNINGS_MAX)
		kept = CM2_WARNINGS_MAX;
	if (entry == NULL)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "warning %llu is not among the %llu kept",
		    (unsigned long long)i, (unsigned long long)kept));
	warning->cycle = entry->cycle;
	warning->digest = entry->digest;
	warning->core = entry->core;
	memcpy(warning->text, entry->text, sizeof(warning->text));
	return (CM2_OK);
}

cm2_status_t
cm2_machine_stop(const cm2_machine_t *m, cm2_machine_stop_t *stop,
    cm2_error_t *error)
{
	const fe_end_info_t *end = fe_ended(m->funnel);

	/*
	 * The funnel's end is the authority for the code, so the code
	 * reported is END's: the record, with its slot time, when it holds
	 * that stop, and otherwise the stop the funnel ended on itself, such
	 * as a recording that could not be written at the request that met
	 * the record's stop. A record the funnel has not met yet reports as
	 * itself.
	 */
	if (end != NULL && end->why == FE_END_STOP) {
		if (m->stopped && cm2_machine_stop_code(&m->stop) ==
		    end->stop_code)
			*stop = m->stop;
		else
			stop_from_funnel(m, end, stop);
		return (CM2_OK);
	}
	if (m->stopped) {
		*stop = m->stop;
		return (CM2_OK);
	}
	return (cm2_error_set(error, CM2_ERR_INVALID,
	    "the run has not ended in a stop or a failure"));
}

/* The native loader's readings and its warning (machine_impl.h). */

const cm2_config_t *
machine_config(const cm2_machine_t *m)
{
	return (&m->config);
}

void
machine_record_ident(const cm2_machine_t *m, fe_record_ident_t *ident)
{
	cm2_sha256_digest_t config_digest;
	cm2_error_t error;
	size_t length;

	bzero(ident, sizeof(*ident));
	cm2_error_clear(&error);
	if (cm2_config_format(&m->config, ident->config_text, &length,
	    &error) != CM2_OK)
		cm2_fatal("the machine's configuration has no canonical text: "
		    "%s", error.message);
	cm2_sha256(ident->config_text, length, m->fastpaths, &config_digest);
	bcopy(config_digest.bytes, ident->config_sha256,
	    sizeof(ident->config_sha256));
	bcopy(m->identity.febi_eeprom_digest.bytes, ident->febi_eeprom_sha256,
	    sizeof(ident->febi_eeprom_sha256));
	ident->cost_model_version = m->identity.cost_model;
	for (int r = 0; r < CM2_RESOURCE_COUNT; r++)
		ident->run.limits.limit[r] = m->budget.limit[r];
	ident->run.strict = m->strict;
}

void
machine_params_of_recording(const fe_record_ident_t *ident,
    cm2_machine_params_t *params)
{
	bzero(params, sizeof(*params));
	params->limits = ident->run.limits;
	params->strict = ident->run.strict;
	params->cost_model = ident->cost_model_version;
	params->fastpaths = cm2_fastpath_set_default();
}

cm2_fastpath_set_t
machine_fastpaths(const cm2_machine_t *m)
{
	return (m->fastpaths);
}

bool
machine_strict(const cm2_machine_t *m)
{
	return (m->strict);
}

void
machine_warn_file(cm2_machine_t *m, const cm2_sha256_digest_t *digest,
    const char *text)
{
	cm2_warning_log_add_file(&m->warnings, cm2_array_next_cycle(m->array),
	    digest, text);
}

/* The engine pairs' readings (machine_impl.h). */

cm2_array_t *
machine_array(cm2_machine_t *m)
{
	return (m->array);
}

fe_funnel_t *
machine_funnel(cm2_machine_t *m)
{
	return (m->funnel);
}

cm2_status_t
machine_array_view(cm2_machine_t *m, cm2_array_view_t *view,
    cm2_error_t *error)
{
	return (cm2_array_observe(m->array, CM2_ARRAY_NOW, view, error));
}

const seq_t *
machine_seq(const cm2_machine_t *m)
{
	return (m->seq);
}

/*
 * The route is derived from committed R0 here as at an advance's start,
 * so the copy is current even between advances.
 */
void
machine_slot_environment(const cm2_machine_t *m,
    seq_environment_t *environment)
{
	seq_environment_view_t view;
	cm2_nexus_route_t route;

	febi_route(m->febi, &route);
	seq_environment_view(m->seq, m->timing.pending, &route, &view);
	seq_environment_capture(&view, environment);
}

void
machine_observe_slots(cm2_machine_t *m, const seq_slot_observer_t *observer)
{
	m->env.observer = observer;
}

uint64_t
machine_microcycles(const cm2_machine_t *m)
{
	return (cm2_budget_used(&m->budget, CM2_RESOURCE_MICROCYCLES));
}

uint64_t
machine_budget_used(const cm2_machine_t *m, cm2_resource_t resource)
{
	return (cm2_budget_used(&m->budget, resource));
}

uint64_t
machine_periods_skipped(const cm2_machine_t *m)
{
	return (m->periods_skipped);
}

uint64_t
machine_active_periods_skipped(const cm2_machine_t *m)
{
	return (m->active_periods_skipped);
}

uint64_t
machine_active_refusals(const cm2_machine_t *m)
{
	return (m->active_refusals);
}

cm2_status_t
machine_inferences(cm2_machine_t *m, cm2_inference_record_t *record,
    cm2_error_t *error)
{
	cm2_array_view_t view;
	cm2_status_t status;

	status = cm2_array_observe(m->array, CM2_ARRAY_NOW, &view, error);
	if (status != CM2_OK)
		return (status);
	cm2_array_inferences(m->array, record);
	return (CM2_OK);
}

/* Machine snapshots (docs/design-snapshot.md 5.3, 6.1, 6.2). */

/*
 * What a row's reader reads and fills, row by row: the header's route
 * and the caller's configuration, the identity row's configuration and
 * fields, the machine the build makes from them, and T, the restored
 * funnel's last completion, which two later rows check against.
 */
typedef struct machine_snap_in {
	fe_route_t		 route;
	const cm2_config_t	*given;		/* the caller's, or NULL */
	cm2_config_t		 config;	/* the identity's, parsed */
	machine_identity_t	 identity;
	cm2_machine_t		*machine;	/* NULL before the build */
	uint64_t		 time_ns;	/* T, from the funnel row */
} machine_snap_in_t;

/* One root: a piece of state with one saved form. */
typedef struct machine_root {
	uint32_t	 id;
	const char	*name;		/* diagnostics, the layout text */
	/* Write the payload to the open section's sink. */
	cm2_status_t	(*save)(cm2_machine_t *m,
			    const cm2_schema_writer_t *out, cm2_error_t *error);
	/* Read the open section's payload, apply it and close the section. */
	cm2_status_t	(*restore)(machine_snap_in_t *in, snap_reader_t *r,
			    cm2_error_t *error);
	/* Write the root's lines of the layout text. */
	void		(*layout)(const cm2_schema_writer_t *out);
	/* The root's part of the machine's state digest; NULL: none. */
	cm2_status_t	(*digest)(cm2_machine_t *m, bool with_memory,
			    uint64_t *digest, cm2_error_t *error);
	/*
	 * Whether a and b differ in the root's fields of set,
	 * CM2_SCHEMA_SAVED or CM2_SCHEMA_COMPARED, read without the save's
	 * checks, so stopped machines compare too; memory, which only the
	 * array holds, is compared when with_memory.
	 */
	cm2_status_t	(*differs)(cm2_machine_t *a, cm2_machine_t *b,
			    uint32_t set, bool with_memory, bool *differs,
			    cm2_error_t *error);
} machine_root_t;

/* The differs hooks, one per row. */
static cm2_status_t	identity_differs(cm2_machine_t *a, cm2_machine_t *b,
			    uint32_t set, bool with_memory, bool *differs,
			    cm2_error_t *error);
static cm2_status_t	funnel_differs(cm2_machine_t *a, cm2_machine_t *b,
			    uint32_t set, bool with_memory, bool *differs,
			    cm2_error_t *error);
static cm2_status_t	timing_differs(cm2_machine_t *a, cm2_machine_t *b,
			    uint32_t set, bool with_memory, bool *differs,
			    cm2_error_t *error);
static cm2_status_t	array_differs(cm2_machine_t *a, cm2_machine_t *b,
			    uint32_t set, bool with_memory, bool *differs,
			    cm2_error_t *error);
static cm2_status_t	machine_row_differs(cm2_machine_t *a,
			    cm2_machine_t *b, uint32_t set, bool with_memory,
			    bool *differs, cm2_error_t *error);
static cm2_status_t	seq_root_differs(cm2_machine_t *a, cm2_machine_t *b,
			    uint32_t set, bool with_memory, bool *differs,
			    cm2_error_t *error);
static cm2_status_t	febi_root_differs(cm2_machine_t *a, cm2_machine_t *b,
			    uint32_t set, bool with_memory, bool *differs,
			    cm2_error_t *error);

static cm2_status_t	identity_save(cm2_machine_t *m,
			    const cm2_schema_writer_t *out, cm2_error_t *error);
static cm2_status_t	identity_restore(machine_snap_in_t *in,
			    snap_reader_t *r, cm2_error_t *error);
static void		identity_layout(const cm2_schema_writer_t *out);
static cm2_status_t	funnel_save(cm2_machine_t *m,
			    const cm2_schema_writer_t *out, cm2_error_t *error);
static cm2_status_t	funnel_restore(machine_snap_in_t *in, snap_reader_t *r,
			    cm2_error_t *error);
static void		funnel_layout(const cm2_schema_writer_t *out);
static cm2_status_t	timing_save(cm2_machine_t *m,
			    const cm2_schema_writer_t *out, cm2_error_t *error);
static cm2_status_t	timing_restore(machine_snap_in_t *in, snap_reader_t *r,
			    cm2_error_t *error);
static cm2_status_t	timing_digest(cm2_machine_t *m, bool with_memory,
			    uint64_t *digest, cm2_error_t *error);
static cm2_status_t	array_save(cm2_machine_t *m,
			    const cm2_schema_writer_t *out, cm2_error_t *error);
static cm2_status_t	array_restore(machine_snap_in_t *in, snap_reader_t *r,
			    cm2_error_t *error);
static void		array_layout(const cm2_schema_writer_t *out);
static cm2_status_t	array_digest(cm2_machine_t *m, bool with_memory,
			    uint64_t *digest, cm2_error_t *error);
static cm2_status_t	machine_row_save(cm2_machine_t *m,
			    const cm2_schema_writer_t *out, cm2_error_t *error);
static cm2_status_t	machine_row_restore(machine_snap_in_t *in,
			    snap_reader_t *r, cm2_error_t *error);
static cm2_status_t	check_restored_inferences(const cm2_machine_t *m,
			    cm2_error_t *error);
static void		machine_row_layout(const cm2_schema_writer_t *out);
static cm2_status_t	seq_root_save(cm2_machine_t *m,
			    const cm2_schema_writer_t *out, cm2_error_t *error);
static cm2_status_t	seq_root_restore(machine_snap_in_t *in,
			    snap_reader_t *r, cm2_error_t *error);
static cm2_status_t	seq_root_digest(cm2_machine_t *m, bool with_memory,
			    uint64_t *digest, cm2_error_t *error);
static cm2_status_t	febi_root_save(cm2_machine_t *m,
			    const cm2_schema_writer_t *out, cm2_error_t *error);
static cm2_status_t	febi_root_restore(machine_snap_in_t *in,
			    snap_reader_t *r, cm2_error_t *error);
static cm2_status_t	febi_root_digest(cm2_machine_t *m, bool with_memory,
			    uint64_t *digest, cm2_error_t *error);

/*
 * The root table, in restore order (design-snapshot.md 5.3): identity
 * first, so another machine is refused before any is built; the funnel,
 * whose last completion T the timing and FEBI rows check against; the
 * array before the machine row, whose relation compares each inference's
 * first cycle with the restored cycle count; the sequencer after the
 * timing state, the array and the record, which its halt samples read
 * and write; the FEBI last, whose route derives from the restored R0 and
 * must group sequencers in step.
 *
 * The identity has no digest, being what the machine was built from, and
 * neither have the funnel and the machine row: the funnel's times and the
 * trace allowance among the totals count the requests and records the
 * stream drew, so two runs that pace one stream differently reach the
 * same machine with different values there. The engine pairs compare
 * the inference record and the microcycles themselves.
 */
static const machine_root_t machine_roots[] = {
	{ .id = 1, .name = "identity", .save = identity_save,
	    .restore = identity_restore, .layout = identity_layout,
	    .digest = NULL, .differs = identity_differs },
	{ .id = 2, .name = "funnel", .save = funnel_save,
	    .restore = funnel_restore, .layout = funnel_layout,
	    .digest = NULL, .differs = funnel_differs },
	{ .id = 3, .name = "timing", .save = timing_save,
	    .restore = timing_restore, .layout = cm2_timing_state_layout,
	    .digest = timing_digest, .differs = timing_differs },
	{ .id = 4, .name = "array", .save = array_save,
	    .restore = array_restore, .layout = array_layout,
	    .digest = array_digest, .differs = array_differs },
	{ .id = 5, .name = "machine", .save = machine_row_save,
	    .restore = machine_row_restore, .layout = machine_row_layout,
	    .digest = NULL, .differs = machine_row_differs },
	{ .id = 6, .name = "sequencer", .save = seq_root_save,
	    .restore = seq_root_restore, .layout = seq_saved_layout,
	    .digest = seq_root_digest, .differs = seq_root_differs },
	{ .id = 7, .name = "febi", .save = febi_root_save,
	    .restore = febi_root_restore, .layout = febi_saved_layout,
	    .digest = febi_root_digest, .differs = febi_root_differs },
};

/* The identity row comes first and is read before anything is built. */
#define IDENTITY_ROW	0

_Static_assert(sizeof(((machine_identity_t *)0)->config_text) ==
    CM2_CONFIG_TEXT_MAX, "the identity's text field is one canonical text");
_Static_assert(sizeof(((fe_record_ident_t *)0)->config_text) ==
    CM2_CONFIG_TEXT_MAX, "a recording's text field is one canonical text");

/* A restore in progress (machine_impl.h). */
struct machine_restore {
	snap_reader_t		*reader;
	machine_snap_in_t	 in;
};

/*
 * Put the root's name in front of a refusal from its row and return its
 * status: "snapshot root NAME: message".
 */
static cm2_status_t
root_refused(cm2_error_t *error, cm2_status_t status,
    const machine_root_t *root)
{
	char message[CM2_ERROR_MESSAGE_MAX];

	if (error == NULL)
		return (status);
	bcopy(error->message, message, sizeof(message));
	return (cm2_error_set(error, status, "snapshot root %s: %s",
	    root->name, message));
}

cm2_status_t
machine_check_snapshot_route(fe_route_t route, cm2_error_t *error)
{
	for (size_t i = 0; i < CM2_NITEMS(snapshot_routes); i++) {
		if (snapshot_routes[i] == route)
			return (CM2_OK);
	}
	return (cm2_error_set(error, CM2_ERR_UNSUPPORTED, "the %s route has "
	    "no snapshots", fe_route_key(route)));
}

/* Hash bytes into the SHA-256 context at self. */
static void
sha256_sink(void *self, const uint8_t *bytes, size_t length)
{
	cm2_sha256_update(self, bytes, length);
}

/*
 * Read the open section's whole payload, at most bound bytes, into a
 * buffer the caller frees, and end the section.
 */
static cm2_status_t
read_payload(snap_reader_t *r, size_t bound, uint8_t **bytesp,
    size_t *lengthp, cm2_error_t *error)
{
	uint8_t *bytes;
	cm2_status_t status;

	*bytesp = NULL;
	bytes = malloc(bound == 0 ? 1 : bound);
	if (bytes == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM, "no memory for a "
		    "payload of %zu bytes", bound));
	status = snap_section_read_all(r, bytes, bound, lengthp, error);
	if (status != CM2_OK) {
		free(bytes);
		return (status);
	}
	*bytesp = bytes;
	return (CM2_OK);
}

cm2_status_t
machine_state_digest(cm2_machine_t *m, bool with_memory, uint64_t *digest,
    cm2_error_t *error)
{
	uint64_t row_digest;
	cm2_status_t status;

	*digest = CM2_DIGEST_BASIS;
	for (size_t i = 0; i < CM2_NITEMS(machine_roots); i++) {
		if (machine_roots[i].digest == NULL)
			continue;
		status = machine_roots[i].digest(m, with_memory, &row_digest,
		    error);
		if (status != CM2_OK)
			return (status);
		*digest = cm2_digest_word(*digest, row_digest);
	}
	return (CM2_OK);
}

/*
 * The roots a comparison asks: every root, or only those the state
 * digest covers, leaving out those that record the stream that drove
 * the machine (the table's comment).
 */
typedef enum compared_roots {
	ALL_ROOTS,
	DIGESTED_ROOTS,
} compared_roots_t;

/*
 * Ask each root of which, in table order, whether a and b differ in its
 * fields of set; *root names the first that does. Each root compares its
 * own fields, so a field a schema adds to a root is compared without a
 * list to add it to.
 */
static cm2_status_t
roots_differ(cm2_machine_t *a, cm2_machine_t *b, compared_roots_t which,
    uint32_t set, bool with_memory, const char **root, cm2_error_t *error)
{
	cm2_status_t status;
	bool differs;

	*root = NULL;
	for (size_t i = 0; i < CM2_NITEMS(machine_roots); i++) {
		if (which == DIGESTED_ROOTS && machine_roots[i].digest == NULL)
			continue;
		status = machine_roots[i].differs(a, b, set, with_memory,
		    &differs, error);
		if (status != CM2_OK)
			return (status);
		if (differs) {
			*root = machine_roots[i].name;
			return (CM2_OK);
		}
	}
	return (CM2_OK);
}

cm2_status_t
machine_saved_differs(cm2_machine_t *a, cm2_machine_t *b, const char **root,
    cm2_error_t *error)
{
	return (roots_differ(a, b, ALL_ROOTS, CM2_SCHEMA_SAVED, true, root,
	    error));
}

cm2_status_t
machine_compared_differs(cm2_machine_t *a, cm2_machine_t *b,
    bool with_memory, const char **root, cm2_error_t *error)
{
	return (roots_differ(a, b, DIGESTED_ROOTS, CM2_SCHEMA_COMPARED,
	    with_memory, root, error));
}

/*
 * C17 cannot assert over a table's initializers, so the layout, which
 * every save, restore and layout test computes, checks the root table
 * first: every row has its functions but the optional digest, and the
 * ids increase, as the container's section order requires. A table that
 * breaks this is a build's bug and stops the process.
 */
static void
check_root_table(void)
{
	uint32_t previous = 0;

	for (size_t i = 0; i < CM2_NITEMS(machine_roots); i++) {
		const machine_root_t *root = &machine_roots[i];

		if (root->name == NULL || root->save == NULL ||
		    root->restore == NULL || root->layout == NULL ||
		    root->differs == NULL)
			cm2_fatal("machine_roots[%zu] lacks a function", i);
		if (root->id <= previous)
			cm2_fatal("machine_roots[%zu]: id %" PRIu32 " after %"
			    PRIu32, i, root->id, previous);
		previous = root->id;
	}
}

/* The layout text (design-snapshot.md 5.5). */

void
machine_snapshot_layout(const cm2_schema_writer_t *out)
{
	check_root_table();
	cm2_schema_put_text(out, "cm2-snapshot\n");
	snap_frame_layout(out);
	cm2_schema_put_text(out, CM2_SCHEMA_ENCODING "\n");
	for (size_t i = 0; i < CM2_NITEMS(machine_roots); i++) {
		cm2_schema_put_text(out, "root ");
		cm2_schema_put_decimal(out, machine_roots[i].id);
		cm2_schema_put_text(out, " ");
		cm2_schema_put_text(out, machine_roots[i].name);
		cm2_schema_put_text(out, "\n");
		machine_roots[i].layout(out);
	}
}

/*
 * The fast-path set decides only how the hash is computed, so the
 * default serves every caller.
 */
void
machine_snapshot_layout_digest(cm2_sha256_digest_t *digest)
{
	cm2_sha256_context_t context;
	cm2_schema_writer_t writer = { sha256_sink, &context };

	cm2_sha256_begin(&context, cm2_fastpath_set_default());
	machine_snapshot_layout(&writer);
	cm2_sha256_end(&context, digest);
}

/* Save (design-snapshot.md 6.1). */

cm2_status_t
machine_snapshot_ready(cm2_machine_t *m, fe_route_t route, cm2_error_t *error)
{
	const cm2_seq_stop_t *seq_stop;
	cm2_array_stop_info_t array_stop;
	cm2_array_view_t view;
	cm2_status_t status;

	status = machine_check_snapshot_route(route, error);
	if (status != CM2_OK)
		return (status);
	status = fe_check_rest(m->funnel, route, error);
	if (status != CM2_OK)
		return (status);
	status = cm2_array_observe(m->array, CM2_ARRAY_NOW, &view, error);
	if (status != CM2_OK)
		return (status);
	if (m->stopped)
		return (cm2_error_set(error, CM2_ERR_INVALID, "the machine has "
		    "stopped, code 0x%08" PRIx32 ": %s",
		    cm2_machine_stop_code(&m->stop),
		    m->stop.explanation.message));
	seq_stop = seq_stop_record(m->seq);
	if (seq_stop != NULL)
		return (cm2_error_set(error, CM2_ERR_INVALID, "sequencer %u has "
		    "stopped: %s at 0x%05x: %s", seq_stop->core,
		    cm2_seq_stop_name(seq_stop->reason), seq_stop->address,
		    seq_stop_text(m->seq)));
	/*
	 * A stop of the array is recorded as the machine's by the call that
	 * ran into it, so a stopped array here means the drain above met
	 * one. The sequencer drains a bundle that may stop at the end of
	 * the slot that issued it, so no rest point holds one: the drain
	 * finding a stop breaks that bound.
	 */
	switch (cm2_array_run_state(m->array)) {
	case CM2_ARRAY_RUNNING:
		return (CM2_OK);
	case CM2_ARRAY_STOPPED:
		status = cm2_array_read_stop(&view, &array_stop, error);
		if (status != CM2_OK)
			return (status);
		return (cm2_error_set(error, CM2_ERR_INTERNAL, "a bundle that "
		    "may stop was queued at a rest point, and stopped the "
		    "array when the save drained it: %s at cycle %" PRIu64
		    ": %s", array_stop.reason, array_stop.cycle,
		    array_stop.description));
	case CM2_ARRAY_FAILED:
		break;
	}
	return (cm2_error_set(error, CM2_ERR_INVALID, "the array has failed"));
}

cm2_status_t
machine_snapshot_write(cm2_machine_t *m, fe_route_t route, int fd,
    cm2_sha256_digest_t *digest, cm2_error_t *error)
{
	cm2_sha256_digest_t layout;
	snap_writer_t *w;
	cm2_status_t status;

	status = machine_snapshot_ready(m, route, error);
	if (status != CM2_OK)
		return (status);
	machine_snapshot_layout_digest(&layout);
	status = snap_write_begin(fd, (uint8_t)route, &layout, m->fastpaths,
	    &w, error);
	if (status != CM2_OK)
		return (status);
	for (size_t i = 0; i < CM2_NITEMS(machine_roots); i++) {
		snap_section_begin(w, machine_roots[i].id);
		status = machine_roots[i].save(m, snap_section_sink(w), error);
		snap_section_end(w);
		if (status != CM2_OK) {
			(void)snap_write_end(w, NULL, NULL);
			return (root_refused(error, status, &machine_roots[i]));
		}
	}
	return (snap_write_end(w, digest, error));
}

cm2_status_t
cm2_machine_save(cm2_machine_t *m, int fd, cm2_sha256_digest_t *digest,
    cm2_error_t *error)
{
	return (machine_snapshot_write(m, FE_ROUTE_NATIVE_API, fd, digest,
	    error));
}

/* Restore (design-snapshot.md 6.2). */

/*
 * The first step's reads: the header, whose route byte must be the
 * caller's route, and the identity row. On failure the caller abandons
 * the restore, which frees whatever reader this opened.
 */
static cm2_status_t
read_header_and_identity(machine_restore_t *restore, int fd,
    cm2_error_t *error)
{
	const machine_root_t *identity = &machine_roots[IDENTITY_ROW];
	fe_route_t route = restore->in.route;
	cm2_sha256_digest_t layout;
	cm2_status_t status;
	uint8_t route_byte;

	machine_snapshot_layout_digest(&layout);
	status = snap_read_begin(fd, &layout, cm2_fastpath_set_default(),
	    &restore->reader, &route_byte, error);
	if (status != CM2_OK)
		return (status);
	if (route_byte != (uint8_t)route)
		return (cm2_error_set(error, CM2_ERR_INVALID, "the snapshot's "
		    "route byte is %u, not %u, the %s route's", route_byte,
		    (unsigned int)route, fe_route_key(route)));
	status = snap_section_open(restore->reader, identity->id, error);
	if (status != CM2_OK)
		return (status);
	status = identity->restore(&restore->in, restore->reader, error);
	if (status != CM2_OK)
		return (root_refused(error, status, identity));
	return (CM2_OK);
}

cm2_status_t
machine_restore_begin(int fd, fe_route_t route, const cm2_config_t *config,
    machine_restore_t **restorep, const cm2_config_t **carried,
    cm2_error_t *error)
{
	machine_restore_t *restore;
	cm2_status_t status;

	*restorep = NULL;
	*carried = NULL;
	status = machine_check_snapshot_route(route, error);
	if (status != CM2_OK)
		return (status);
	restore = calloc(1, sizeof(*restore));
	if (restore == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM, "no memory for a "
		    "restore"));
	restore->in.route = route;
	restore->in.given = config;

	status = read_header_and_identity(restore, fd, error);
	if (status != CM2_OK) {
		machine_restore_abandon(restore);
		return (status);
	}
	*restorep = restore;
	*carried = &restore->in.config;
	return (CM2_OK);
}

void
machine_restore_abandon(machine_restore_t *restore)
{
	if (restore == NULL)
		return;
	snap_read_free(restore->reader);
	free(restore);
}

/*
 * The build takes the snapshot's cost model and strict switch and the
 * caller's limits, fast paths and EEPROM input. An EEPROM input other
 * than the snapshot's is refused before any row is read: the FEBI row
 * would refuse it too, but later, and only by its form.
 */
static cm2_status_t
build_restored(machine_snap_in_t *in,
    const cm2_machine_restore_params_t *params, cm2_error_t *error)
{
	char saved_hex[CM2_SHA256_HEX_SIZE];
	char given_hex[CM2_SHA256_HEX_SIZE];
	cm2_machine_params_t build;
	cm2_sha256_digest_t saved;
	fe_funnel_t *funnel;
	cm2_status_t status;

	bzero(&build, sizeof(build));
	build.limits = params->limits;
	build.fastpaths = params->fastpaths;
	build.febi_eeprom = params->febi_eeprom;
	build.cost_model = in->identity.cost_model_version;
	build.strict = in->identity.strict;
	status = machine_create_unbegun(&in->config, &build, &in->machine,
	    &funnel, error);
	if (status != CM2_OK)
		return (status);

	bcopy(in->identity.febi_eeprom_sha256, saved.bytes,
	    sizeof(saved.bytes));
	if (bcmp(saved.bytes, in->machine->identity.febi_eeprom_digest.bytes,
	    sizeof(saved.bytes)) != 0) {
		cm2_sha256_format_hex(&saved, saved_hex);
		cm2_sha256_format_hex(&in->machine->identity.febi_eeprom_digest,
		    given_hex);
		return (cm2_error_set(error, CM2_ERR_MISMATCH, "the snapshot's "
		    "initial FEBI EEPROM is %s, the EEPROM input's %s",
		    saved_hex, given_hex));
	}
	return (CM2_OK);
}

/*
 * The second step's work: build the machine into restore->in.machine,
 * read every row after the identity in table order, compare the
 * inference record with the parsed one, read the end, and record the
 * snapshot's digest in the funnel. On failure the caller destroys
 * whatever machine this built.
 */
static cm2_status_t
build_and_read_rows(machine_restore_t *restore,
    const cm2_machine_restore_params_t *params, cm2_sha256_digest_t *digest,
    cm2_error_t *error)
{
	snap_reader_t *r = restore->reader;
	cm2_sha256_digest_t snapshot;
	cm2_status_t status;

	status = build_restored(&restore->in, params, error);
	if (status != CM2_OK)
		return (status);
	for (size_t i = IDENTITY_ROW + 1; i < CM2_NITEMS(machine_roots); i++) {
		const machine_root_t *root = &machine_roots[i];

		status = snap_section_open(r, root->id, error);
		if (status == CM2_OK)
			status = root->restore(&restore->in, r, error);
		if (status != CM2_OK)
			return (root_refused(error, status, root));
	}
	status = check_restored_inferences(restore->in.machine, error);
	if (status != CM2_OK)
		return (status);
	/* The end frees the reader whatever it finds. */
	restore->reader = NULL;
	status = snap_read_end(r, &snapshot, error);
	if (status != CM2_OK)
		return (status);
	fe_restore_finish(restore->in.machine->funnel, &snapshot);
	if (digest != NULL)
		*digest = snapshot;
	return (CM2_OK);
}

cm2_status_t
machine_restore_finish(machine_restore_t *restore,
    const cm2_machine_restore_params_t *params, cm2_machine_t **machinep,
    cm2_sha256_digest_t *digest, cm2_error_t *error)
{
	cm2_status_t status;

	*machinep = NULL;
	status = build_and_read_rows(restore, params, digest, error);
	if (status != CM2_OK)
		cm2_machine_destroy(restore->in.machine);
	else
		*machinep = restore->in.machine;
	machine_restore_abandon(restore);
	return (status);
}

cm2_status_t
machine_snapshot_read(int fd, fe_route_t route, const cm2_config_t *config,
    const cm2_machine_restore_params_t *params, cm2_machine_t **machinep,
    cm2_sha256_digest_t *digest, cm2_error_t *error)
{
	machine_restore_t *restore;
	const cm2_config_t *carried;
	cm2_status_t status;

	*machinep = NULL;
	status = machine_restore_begin(fd, route, config, &restore, &carried,
	    error);
	if (status != CM2_OK)
		return (status);
	return (machine_restore_finish(restore, params, machinep, digest,
	    error));
}

/*
 * The native stream begins at once, recording nothing, as
 * cm2_machine_create()'s does; the native API then drives it.
 */
cm2_status_t
cm2_machine_restore(int fd, const cm2_config_t *config,
    const cm2_machine_restore_params_t *params, cm2_machine_t **machinep,
    cm2_sha256_digest_t *digest, cm2_error_t *error)
{
	cm2_sha256_digest_t snapshot;
	cm2_machine_t *m;
	cm2_status_t status;

	*machinep = NULL;
	status = machine_snapshot_read(fd, FE_ROUTE_NATIVE_API, config, params,
	    &m, &snapshot, error);
	if (status != CM2_OK)
		return (status);
	status = fe_begin_restored(m->funnel, error);
	if (status != CM2_OK) {
		cm2_machine_destroy(m);
		return (status);
	}
	m->native = true;
	if (digest != NULL)
		*digest = snapshot;
	*machinep = m;
	return (CM2_OK);
}

/* The identity row (design-snapshot.md 5.4). */

/*
 * The identity is what a recording names the machine by, so both take
 * it from machine_record_ident(), the one place that renders it.
 */
static void
identity_of(const cm2_machine_t *m, machine_identity_t *identity)
{
	fe_record_ident_t ident;

	machine_record_ident(m, &ident);
	bzero(identity, sizeof(*identity));
	bcopy(ident.config_sha256, identity->config_sha256,
	    sizeof(identity->config_sha256));
	bcopy(ident.config_text, identity->config_text,
	    sizeof(identity->config_text));
	identity->cost_model_version = ident.cost_model_version;
	identity->strict = ident.run.strict;
	bcopy(ident.febi_eeprom_sha256, identity->febi_eeprom_sha256,
	    sizeof(identity->febi_eeprom_sha256));
}

static cm2_status_t
identity_save(cm2_machine_t *m, const cm2_schema_writer_t *out,
    cm2_error_t *error CM2_UNUSED)
{
	machine_identity_t identity;

	identity_of(m, &identity);
	machine_identity_encode(&identity, NULL, out);
	return (CM2_OK);
}

static cm2_status_t
identity_differs(cm2_machine_t *a, cm2_machine_t *b, uint32_t set,
    bool with_memory CM2_UNUSED, bool *differs,
    cm2_error_t *error CM2_UNUSED)
{
	machine_identity_t identity_a, identity_b;

	identity_of(a, &identity_a);
	identity_of(b, &identity_b);
	*differs = machine_identity_differs(&identity_a, &identity_b, NULL,
	    set, NULL);
	return (CM2_OK);
}

/*
 * The text is untrusted: cm2_config_from_carried() holds it to the rules
 * of every carried configuration before anything is built from it.
 */
static cm2_status_t
identity_restore(machine_snap_in_t *in, snap_reader_t *r, cm2_error_t *error)
{
	char saved_hex[CM2_SHA256_HEX_SIZE];
	char given_hex[CM2_SHA256_HEX_SIZE];
	cm2_sha256_digest_t saved, given;
	cm2_status_t status;
	uint8_t *bytes;
	size_t length;

	status = read_payload(r, machine_identity_max_bytes(NULL), &bytes,
	    &length, error);
	if (status != CM2_OK)
		return (status);
	status = machine_identity_restore(&in->identity, NULL, bytes, length,
	    error);
	free(bytes);
	if (status != CM2_OK)
		return (status);
	status = cm2_config_from_carried(in->identity.config_text,
	    in->identity.config_sha256, &in->config, error);
	if (status != CM2_OK)
		return (status);
	if (in->given == NULL)
		return (CM2_OK);

	status = cm2_config_hash(in->given, cm2_fastpath_set_default(), &given,
	    error);
	if (status != CM2_OK)
		return (status);
	bcopy(in->identity.config_sha256, saved.bytes, sizeof(saved.bytes));
	if (bcmp(saved.bytes, given.bytes, sizeof(saved.bytes)) != 0) {
		cm2_sha256_format_hex(&saved, saved_hex);
		cm2_sha256_format_hex(&given, given_hex);
		return (cm2_error_set(error, CM2_ERR_MISMATCH, "configuration "
		    "hash %s, but the given configuration's is %s", saved_hex,
		    given_hex));
	}
	return (CM2_OK);
}

static void
identity_layout(const cm2_schema_writer_t *out)
{
	machine_identity_layout(out);
}

/* Version 0 names no cost model. */
bool
machine_identity_check_cost_model_version(
    const cm2_config_t *context CM2_UNUSED, uint32_t index CM2_UNUSED,
    const uint64_t *element, const char **why)
{
	if (*element != 0)
		return (true);
	*why = "version 0 names no cost model";
	return (false);
}

/* The funnel row. */

static cm2_status_t
funnel_save(cm2_machine_t *m, const cm2_schema_writer_t *out,
    cm2_error_t *error CM2_UNUSED)
{
	fe_save(m->funnel, out);
	return (CM2_OK);
}

/* The header's route, which the form does not hold, goes to the funnel. */
static cm2_status_t
funnel_restore(machine_snap_in_t *in, snap_reader_t *r, cm2_error_t *error)
{
	cm2_status_t status;
	uint8_t *bytes;
	size_t length;

	status = read_payload(r, fe_saved_max_bytes(), &bytes, &length,
	    error);
	if (status != CM2_OK)
		return (status);
	status = fe_restore_state(in->machine->funnel, in->route, bytes,
	    length, error);
	free(bytes);
	if (status != CM2_OK)
		return (status);
	in->time_ns = fe_last_completion(in->machine->funnel);
	return (CM2_OK);
}

/*
 * After the owner's lines, the meaning of every route byte this build
 * reads: one pair per entry of the snapshot routes' table.
 */
static void
funnel_layout(const cm2_schema_writer_t *out)
{
	fe_saved_layout(out);
	cm2_schema_put_text(out, "enum fe_route");
	for (size_t i = 0; i < CM2_NITEMS(snapshot_routes); i++) {
		cm2_schema_put_text(out, " ");
		cm2_schema_put_text(out, fe_route_key(snapshot_routes[i]));
		cm2_schema_put_text(out, "=");
		cm2_schema_put_decimal(out, (uint64_t)snapshot_routes[i]);
	}
	cm2_schema_put_text(out, "\n");
}

/* The timing row. */

static cm2_status_t
timing_save(cm2_machine_t *m, const cm2_schema_writer_t *out,
    cm2_error_t *error CM2_UNUSED)
{
	uint8_t bytes[CM2_TIMING_STATE_BYTES];

	cm2_timing_save(&m->timing, bytes);
	cm2_schema_put_bytes(out, bytes, sizeof(bytes));
	return (CM2_OK);
}

/*
 * Every rest point has its next slot start no later than the longest
 * slot after T's first tick (design-timing.md 7.2), which only T, from
 * the funnel row, can check.
 */
static cm2_status_t
timing_restore(machine_snap_in_t *in, snap_reader_t *r, cm2_error_t *error)
{
	cm2_machine_t *m = in->machine;
	cm2_status_t status;
	uint8_t *bytes;
	size_t length;

	status = read_payload(r, CM2_TIMING_STATE_BYTES, &bytes, &length,
	    error);
	if (status != CM2_OK)
		return (status);
	status = cm2_timing_restore(m->profile, m->config.clock_hz, &m->timing,
	    bytes, length, error);
	free(bytes);
	if (status != CM2_OK)
		return (status);
	return (cm2_timing_check_at(&m->timing, m->profile, m->config.clock_hz,
	    in->time_ns, error));
}

static cm2_status_t
timing_digest(cm2_machine_t *m, bool with_memory CM2_UNUSED,
    uint64_t *digest, cm2_error_t *error CM2_UNUSED)
{
	*digest = cm2_timing_digest(&m->timing);
	return (CM2_OK);
}

/* The array row. */

static cm2_status_t
array_save(cm2_machine_t *m, const cm2_schema_writer_t *out,
    cm2_error_t *error)
{
	return (array_snapshot_write(m->array, out, error));
}

static cm2_status_t
array_restore(machine_snap_in_t *in, snap_reader_t *r, cm2_error_t *error)
{
	return (array_snapshot_read(in->machine->array, r, error));
}

static void
array_layout(const cm2_schema_writer_t *out)
{
	array_snapshot_layout(out, machine_part_ops);
}

static cm2_status_t
array_digest(cm2_machine_t *m, bool with_memory, uint64_t *digest,
    cm2_error_t *error)
{
	return (cm2_array_state_digest(m->array, with_memory, digest, error));
}

/*
 * The machine row: the state no part holds. It holds the inference
 * record, read through cm2_array_inferences(), which refuses while a
 * bundle is queued, so the row's save and comparison observe the array
 * first themselves and depend on no other root having drained it.
 */

static cm2_status_t
machine_row_save(cm2_machine_t *m, const cm2_schema_writer_t *out,
    cm2_error_t *error)
{
	cm2_array_view_t view;
	cm2_status_t status;

	status = cm2_array_observe(m->array, CM2_ARRAY_NOW, &view, error);
	if (status != CM2_OK)
		return (status);
	cm2_machine_encode(m, NULL, out);
	return (CM2_OK);
}

/*
 * Apply the parsed inference record through cm2_array_restore_inference(),
 * the record's one restore path, which keeps the earlier of two cycles.
 * check_restored_inferences() compares the result once every row has
 * restored.
 */
static cm2_status_t
apply_parsed_inferences(cm2_machine_t *m, cm2_error_t *error)
{
	uint64_t parsed;
	cm2_status_t status;

	for (int i = CM2_INFERENCE_NONE + 1; i < CM2_INFERENCE_COUNT; i++) {
		if (!cm2_inference_exercised(&m->parsed_inferences,
		    (cm2_inference_t)i, &parsed))
			continue;
		status = cm2_array_restore_inference(m->array,
		    (cm2_inference_t)i, parsed, error);
		if (status != CM2_OK)
			return (status);
	}
	return (CM2_OK);
}

/*
 * Once every row has restored, the machine's inference record must equal
 * the record the machine row read, entry for entry and cycle for cycle.
 * Besides the applied record, the machine's holds what its construction
 * exercised and what the sequencer row's halt samples exercised. A saved
 * run took both before its save, so its record holds each of them at a
 * cycle no later than the restore's, and the record keeps the earlier
 * cycle. A record that leaves out such an entry, or names a later cycle
 * for it, describes no machine a run reaches and is refused. Each
 * inference is compared both ways, so the check rests on no rule of how
 * the record was applied. It runs within the restore, which issues
 * nothing, so nothing is queued for the record's reader to refuse.
 */
static cm2_status_t
check_restored_inferences(const cm2_machine_t *m, cm2_error_t *error)
{
	cm2_inference_record_t record;
	uint64_t parsed, held;
	bool is_parsed, is_held;

	cm2_array_inferences(m->array, &record);
	for (int i = CM2_INFERENCE_NONE + 1; i < CM2_INFERENCE_COUNT; i++) {
		const char *name = cm2_inference_info((cm2_inference_t)i)->name;

		is_held = cm2_inference_exercised(&record, (cm2_inference_t)i,
		    &held);
		is_parsed = cm2_inference_exercised(&m->parsed_inferences,
		    (cm2_inference_t)i, &parsed);
		if (!is_held && !is_parsed)
			continue;
		if (!is_parsed)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "cm2_machine: inferences: the record leaves out %s, "
			    "which the restored machine exercised at cycle %"
			    PRIu64, name, held));
		if (!is_held)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "cm2_machine: inferences: the record holds %s at "
			    "cycle %" PRIu64 ", which the restored machine has "
			    "not exercised", name, parsed));
		if (held != parsed)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "cm2_machine: inferences: %s at cycle %" PRIu64
			    ", after cycle %" PRIu64 ", where the restored "
			    "machine exercised it", name, parsed, held));
	}
	return (CM2_OK);
}

/*
 * The parse writes the budget totals of the live machine and stages the
 * inference record through the set hooks, which only a restore may call;
 * a refusal leaves a partial machine, which the restore destroys. After
 * the record is applied and the relations hold, a total above the
 * restoring run's limit is refused: a run that should go further raises
 * the limit.
 */
static cm2_status_t
machine_restore_state(cm2_machine_t *m, const uint8_t *bytes, size_t length,
    cm2_error_t *error)
{
	cm2_schema_reader_t reader = { bytes, length, 0 };
	cm2_status_t status;

	m->restoring = true;
	status = cm2_machine_parse(m, NULL, &reader, error);
	m->restoring = false;
	if (status != CM2_OK)
		return (status);
	if (reader.offset != length)
		return (cm2_error_set(error, CM2_ERR_INVALID, "cm2_machine: "
		    "%zu bytes left over after its saved form",
		    length - reader.offset));
	status = apply_parsed_inferences(m, error);
	if (status != CM2_OK)
		return (status);
	status = cm2_machine_relations(m, NULL, error);
	if (status != CM2_OK)
		return (status);
	return (cm2_budget_check(&m->budget, error));
}

static cm2_status_t
machine_row_restore(machine_snap_in_t *in, snap_reader_t *r,
    cm2_error_t *error)
{
	cm2_status_t status;
	uint8_t *bytes;
	size_t length;

	status = read_payload(r, cm2_machine_max_bytes(NULL), &bytes, &length,
	    error);
	if (status != CM2_OK)
		return (status);
	status = machine_restore_state(in->machine, bytes, length, error);
	free(bytes);
	return (status);
}

/*
 * After the owner's lines, which resource each element of budget_totals
 * holds: one pair per total, by the same indices the access hooks use.
 */
static void
machine_row_layout(const cm2_schema_writer_t *out)
{
	cm2_machine_layout(out);
	cm2_schema_put_text(out, "enum cm2_resource");
	for (int i = 0; i < CM2_RESOURCE_TOTALS; i++) {
		cm2_schema_put_text(out, " ");
		cm2_schema_put_text(out, cm2_resource_key((cm2_resource_t)i));
		cm2_schema_put_text(out, "=");
		cm2_schema_put_decimal(out, (uint64_t)i);
	}
	cm2_schema_put_text(out, "\n");
}

/*
 * A first cycle beyond the array's cycle count names work the restored
 * array has not done. It runs within the restore, which issues nothing,
 * so nothing is queued for the record's reader to refuse.
 */
static cm2_status_t
cm2_machine_relations_hook(const cm2_machine_t *state,
    const cm2_config_t *context CM2_UNUSED, cm2_error_t *error)
{
	uint64_t next = cm2_array_next_cycle(state->array);
	cm2_inference_record_t record;
	uint64_t cycle;

	cm2_array_inferences(state->array, &record);
	for (int i = CM2_INFERENCE_NONE + 1; i < CM2_INFERENCE_COUNT; i++) {
		if (cm2_inference_exercised(&record, (cm2_inference_t)i,
		    &cycle) && cycle > next)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "cm2_machine: inference %s first exercised at "
			    "cycle %" PRIu64 ", after the array's cycle count "
			    "%" PRIu64,
			    cm2_inference_info((cm2_inference_t)i)->name, cycle,
			    next));
	}
	return (CM2_OK);
}

static void
cm2_machine_get_budget_totals(const cm2_machine_t *state, uint32_t index,
    uint64_t *element)
{
	*element = cm2_budget_used(&state->budget, (cm2_resource_t)index);
}

static void
cm2_machine_set_budget_totals(cm2_machine_t *state, uint32_t index,
    const uint64_t *element)
{
	if (!state->restoring)
		cm2_fatal("cm2_machine_set_budget_totals outside a restore");
	cm2_budget_restore_total(&state->budget, (cm2_resource_t)index,
	    *element);
}

/*
 * Its callers, the machine row's save and comparison, observe the array
 * first, so nothing is queued.
 */
static void
cm2_machine_get_inferences(const cm2_machine_t *state,
    uint32_t index CM2_UNUSED, cm2_inference_record_t *element)
{
	cm2_array_inferences(state->array, element);
}

/*
 * The parse only stages the record: applying it can fail, which a set
 * hook cannot report, so machine_restore_state() applies it after the
 * parse (apply_parsed_inferences()).
 */
static void
cm2_machine_set_inferences(cm2_machine_t *state, uint32_t index CM2_UNUSED,
    const cm2_inference_record_t *element)
{
	if (!state->restoring)
		cm2_fatal("cm2_machine_set_inferences outside a restore");
	state->parsed_inferences = *element;
}

/* The sequencer row. */

static cm2_status_t
seq_root_save(cm2_machine_t *m, const cm2_schema_writer_t *out,
    cm2_error_t *error)
{
	return (seq_save(m->seq, out, error));
}

/*
 * A halt sample that stops a strict run at the restore would have
 * stopped the saved run when its core stopped, and a stopped machine is
 * never saved, so no save leaves such a state.
 */
static cm2_status_t
seq_root_restore(machine_snap_in_t *in, snap_reader_t *r, cm2_error_t *error)
{
	cm2_machine_t *m = in->machine;
	cm2_status_t status;
	uint8_t *bytes;
	size_t length;
	bool stopped;

	status = read_payload(r, seq_saved_max_bytes(m->seq), &bytes, &length,
	    error);
	if (status != CM2_OK)
		return (status);
	status = seq_restore_state(m->seq, &m->env, bytes, length, &stopped,
	    error);
	free(bytes);
	if (status == CM2_OK && stopped)
		status = cm2_error_set(error, CM2_ERR_INVALID, "a restored "
		    "core's halt sample stops the strict run, which no saved "
		    "run leaves");
	return (status);
}

static cm2_status_t
seq_root_digest(cm2_machine_t *m, bool with_memory CM2_UNUSED,
    uint64_t *digest, cm2_error_t *error CM2_UNUSED)
{
	*digest = seq_state_digest(m->seq);
	return (CM2_OK);
}

/* The FEBI row. */

static cm2_status_t
febi_root_save(cm2_machine_t *m, const cm2_schema_writer_t *out,
    cm2_error_t *error)
{
	size_t capacity = febi_saved_max_bytes(m->febi);
	uint8_t *bytes;
	size_t length;

	bytes = malloc(capacity);
	if (bytes == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM, "no memory for the "
		    "FEBI's saved form"));
	length = febi_save(m->febi, bytes, capacity);
	cm2_schema_put_bytes(out, bytes, length);
	free(bytes);
	return (CM2_OK);
}

/*
 * T checks a pending EEPROM write; the route each slot reads is derived
 * again from the restored R0.
 */
static cm2_status_t
febi_root_restore(machine_snap_in_t *in, snap_reader_t *r,
    cm2_error_t *error)
{
	cm2_machine_t *m = in->machine;
	cm2_status_t status;
	uint8_t *bytes;
	size_t length;

	status = read_payload(r, febi_saved_max_bytes(m->febi), &bytes,
	    &length, error);
	if (status != CM2_OK)
		return (status);
	status = febi_restore(m->febi, bytes, length, in->time_ns, error);
	free(bytes);
	if (status != CM2_OK)
		return (status);
	febi_route(m->febi, &m->route);
	return (CM2_OK);
}

static cm2_status_t
febi_root_digest(cm2_machine_t *m, bool with_memory CM2_UNUSED,
    uint64_t *digest, cm2_error_t *error CM2_UNUSED)
{
	*digest = febi_digest(m->febi);
	return (CM2_OK);
}

/*
 * The rows' differs hooks: each schema row compares its owner's fields of
 * the set through the generated comparison, the sequencer's compared set
 * with its stop record (seq_state_differs()), and the array its canonical
 * walk and parts through array_snapshot_differs().
 */

static cm2_status_t
funnel_differs(cm2_machine_t *a, cm2_machine_t *b, uint32_t set,
    bool with_memory CM2_UNUSED, bool *differs,
    cm2_error_t *error CM2_UNUSED)
{
	*differs = fe_differs(a->funnel, b->funnel, set);
	return (CM2_OK);
}

static cm2_status_t
timing_differs(cm2_machine_t *a, cm2_machine_t *b, uint32_t set,
    bool with_memory CM2_UNUSED, bool *differs,
    cm2_error_t *error CM2_UNUSED)
{
	*differs = cm2_timing_state_differs(&a->timing, &b->timing, NULL,
	    set, NULL);
	return (CM2_OK);
}

static cm2_status_t
array_differs(cm2_machine_t *a, cm2_machine_t *b, uint32_t set,
    bool with_memory, bool *differs, cm2_error_t *error)
{
	return (array_snapshot_differs(a->array, b->array, set, with_memory,
	    differs, error));
}

static cm2_status_t
machine_row_differs(cm2_machine_t *a, cm2_machine_t *b, uint32_t set,
    bool with_memory CM2_UNUSED, bool *differs, cm2_error_t *error)
{
	cm2_array_view_t view;
	cm2_status_t status;

	status = cm2_array_observe(a->array, CM2_ARRAY_NOW, &view, error);
	if (status == CM2_OK)
		status = cm2_array_observe(b->array, CM2_ARRAY_NOW, &view,
		    error);
	if (status != CM2_OK)
		return (status);
	*differs = cm2_machine_differs(a, b, NULL, set, NULL);
	return (CM2_OK);
}

static cm2_status_t
seq_root_differs(cm2_machine_t *a, cm2_machine_t *b, uint32_t set,
    bool with_memory CM2_UNUSED, bool *differs,
    cm2_error_t *error CM2_UNUSED)
{
	*differs = seq_state_differs(a->seq, b->seq, set, NULL);
	return (CM2_OK);
}

static cm2_status_t
febi_root_differs(cm2_machine_t *a, cm2_machine_t *b, uint32_t set,
    bool with_memory CM2_UNUSED, bool *differs,
    cm2_error_t *error CM2_UNUSED)
{
	*differs = febi_differs(a->febi, b->febi, set);
	return (CM2_OK);
}

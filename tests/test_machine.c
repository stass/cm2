/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The machine and its native API: creation and its refusals, register
 * access through the funnel, runs and steps, the machine stop record
 * whichever part raised the stop, and the inspection calls; and
 * machines of several sequencers: each partition's topology, the route
 * as R0 regroups a gang, and a gang of four running the copy loop of
 * IF-TO-OF-FOREVER on a recorded stream that replays.
 */

#include <sys/types.h>
#include <sys/socket.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/assets.h>
#include <cm2/budget.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/febi.h>
#include <cm2/inspect.h>
#include <cm2/machine.h>
#include <cm2/microcode.h>
#include <cm2/sha256.h>
#include <cm2/timing.h>

#include "array/array_impl.h"
#include "core/inspect_impl.h"
#include "core/machine_impl.h"
#include "core/machine_sizes.h"
#include "febi/febi.h"
#include "frontend/frontend.h"
#include "panel/channel.h"
#include "panel/panel.h"
#include "panel/panel_impl.h"
#include "seq/seq.h"
#include "seq/seq_port.h"
#include "seq/seq_units.h"
#include "sprint/sprint.h"
#include "support/machine_drive.h"
#include "support/machine_inspect.h"
#include "support/machine_scripts.h"
#include "support/paris_machine.h"
#include "support/panel_identity.h"
#include "support/seq_loops.h"
#include "harness.h"

#define FIELD		SEQ_LOOPS_FIELD
#define PUT		SEQ_LOOPS_PUT

/* A microcycle limit no test reaches unless it means to. */
#define MICROCYCLES	UINT64_C(10000000)

/* The funnel's own stop when the trace allowance runs out. */
#define STOP_TRACE_ALLOWANCE	CM2_STOP_CODE_REASON(FE_STOP_TRACE_ALLOWANCE)

/* The CSR bits a write stores. */
#define CSR_STORED_CONTROLS	0x005fffffu

static bool
create(test_context_t *context, cm2_machine_t **m, uint64_t microcycles)
{
	cm2_machine_params_t params;
	cm2_config_t config;
	cm2_error_t error;

	machine_drive_config(&config);
	machine_drive_params(&params, context->fastpaths, microcycles);
	return (TEST_REQUIRE_STATUS(context, cm2_machine_create(&config,
	    &params, m, &error), CM2_OK, &error));
}

/* Create a machine and start program on it. */
static bool
start(test_context_t *context, cm2_machine_t **m,
    const seq_loops_program_t *program, uint64_t microcycles)
{
	cm2_error_t error;

	if (!create(context, m, microcycles))
		return (false);
	if (!TEST_REQUIRE_STATUS(context, machine_drive_load(*m, program,
	    &error), CM2_OK, &error)) {
		cm2_machine_destroy(*m);
		return (false);
	}
	return (true);
}

static uint64_t
seq_read(test_context_t *context, const cm2_machine_t *m, const char *name,
    uint32_t index)
{
	cm2_error_t error;
	uint64_t value = 0;

	TEST_CHECK_STATUS(context, cm2_machine_seq_read(m, 0, name, index,
	    &value, &error), CM2_OK, &error);
	return (value);
}

/* address 0 loads register 1 with value; address 1 jumps to itself. */
static void
load_and_spin(seq_loops_program_t *program, uint32_t value)
{
	bzero(program, sizeof(*program));
	PUT(program, 0, 0, SEQ_LOOPS_LOAD(1, value));
	PUT(program, 0, 1, SEQ_LOOPS_JUMP(1));
}

/*
 * Creation checks the configuration again and builds nothing it refuses:
 * a processor count the CM-2 was not built as for its sequencers is
 * invalid, more than one FEBI unit is unsupported, an EEPROM image whose
 * digest is not its bytes' is invalid, and a host-memory limit below the
 * array's need is the budget's refusal; each leaves *machinep NULL.
 */
static void
test_create_refusals(test_context_t *context)
{
	static cm2_febi_eeprom_image_t image;
	cm2_machine_params_t params;
	cm2_config_t config;
	cm2_machine_t *m;
	cm2_error_t error;

	machine_drive_config(&config);
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);

	config.sequencers = 2;
	m = (cm2_machine_t *)&config;	/* not NULL: the refusal sets it */
	TEST_CHECK_STATUS(context, cm2_machine_create(&config, &params, &m,
	    &error), CM2_ERR_INVALID, &error);
	TEST_CHECK(context, m == NULL, "8,192 processors on two sequencers "
	    "built a machine");

	machine_drive_config(&config);
	config.febi_units = 2;
	m = (cm2_machine_t *)&config;
	TEST_CHECK_STATUS(context, cm2_machine_create(&config, &params, &m,
	    &error), CM2_ERR_UNSUPPORTED, &error);
	TEST_CHECK(context, m == NULL && strstr(error.message,
	    "febi-units 2") != NULL, "two FEBI units: %s", error.message);

	machine_drive_config(&config);
	config.clock_hz = 8000000;
	TEST_CHECK_STATUS(context, cm2_machine_create(&config, &params, &m,
	    &error), CM2_ERR_INVALID, &error);
	TEST_CHECK(context, m == NULL, "a bad clock built a machine");

	machine_drive_config(&config);
	memset(image.bytes, 0x5a, sizeof(image.bytes));
	cm2_sha256(image.bytes, sizeof(image.bytes), context->fastpaths,
	    &image.digest);
	image.digest.bytes[0] ^= 1;
	params.febi_eeprom = &image;
	TEST_CHECK_STATUS(context, cm2_machine_create(&config, &params, &m,
	    &error), CM2_ERR_INVALID, &error);
	TEST_CHECK(context, m == NULL, "a bad EEPROM digest built a machine");
	params.febi_eeprom = NULL;

	params.limits.limit[CM2_RESOURCE_HOST_MEMORY] = 1 << 20;
	TEST_CHECK_STATUS(context, cm2_machine_create(&config, &params, &m,
	    &error), CM2_ERR_BUDGET, &error);
	TEST_CHECK(context, m == NULL, "an exhausted budget built a machine");
}

/*
 * SPRINT is modeled with and without FPUs: a machine of each FPU type is
 * created with SPRINT installed as the modeled part, its configuration
 * naming that FPU type with the FPU model, and warns of nothing.
 */
static void
test_fpu_machines(test_context_t *context)
{
	static const cm2_fpu_t types[] = {
		CM2_FPU_NONE, CM2_FPU_WTL3132, CM2_FPU_WTL3164
	};
	cm2_machine_params_t params;
	cm2_array_view_t view;
	cm2_config_t config;
	cm2_machine_t *m;
	cm2_error_t error;

	machine_drive_config(&config);
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	for (size_t i = 0; i < CM2_NITEMS(types); i++) {
		config.fpu = types[i];
		if (!TEST_REQUIRE_STATUS(context, cm2_machine_create(&config,
		    &params, &m, &error), CM2_OK, &error))
			return;
		TEST_CHECK(context, cm2_machine_warning_count(m) == 0, "a "
		    "machine with FPU type %d drew %llu warnings",
		    (int)types[i],
		    (unsigned long long)cm2_machine_warning_count(m));
		if (TEST_REQUIRE_STATUS(context, machine_array_view(m, &view,
		    &error), CM2_OK, &error)) {
			const cm2_array_params_t *ap =
			    cm2_array_parameters(view.array);
			const sprint_config_t *sc =
			    ap->part_config[CM2_ARRAY_PART_SPRINT];

			TEST_CHECK(context, sprint_installed(ap) && sc != NULL &&
			    sc->fpu == types[i] &&
			    sc->fpu_model == (types[i] != CM2_FPU_NONE),
			    "FPU type %d: SPRINT installed %d, its FPU type "
			    "%d, model %d", (int)types[i],
			    (int)sprint_installed(ap),
			    sc != NULL ? (int)sc->fpu : -1,
			    sc != NULL ? (int)sc->fpu_model : -1);
		}
		cm2_machine_destroy(m);
	}
}

/*
 * A fresh machine stands at time 0 with its CSR's stored controls zero,
 * the HBUS enable among them, no stop recorded and its identity the
 * empty log's and the newest cost model; an EEPROM image's digest
 * becomes the identity's.
 */
static void
test_fresh_machine(test_context_t *context)
{
	static cm2_febi_eeprom_image_t image;
	cm2_machine_identity_t identity;
	cm2_machine_params_t params;
	cm2_machine_reply_t reply;
	cm2_machine_stop_t stop;
	cm2_config_t config;
	cm2_machine_t *m;
	cm2_error_t error;

	if (!create(context, &m, MICROCYCLES))
		return;
	TEST_CHECK(context, cm2_machine_now_ns(m) == 0, "a fresh machine at "
	    "%llu ns", (unsigned long long)cm2_machine_now_ns(m));
	TEST_CHECK_STATUS(context, cm2_machine_read(m, 0, MACHINE_DRIVE_CSR,
	    &reply, &error), CM2_OK, &error);
	TEST_CHECK(context, (reply.value & CSR_STORED_CONTROLS) == 0 &&
	    reply.bus == CM2_MACHINE_BUS_OK &&
	    reply.run == CM2_MACHINE_REACHED && reply.completion_ns == 0,
	    "the fresh CSR: 0x%08x bus %u at %llu",
	    reply.value, reply.bus, (unsigned long long)reply.completion_ns);
	TEST_CHECK_STATUS(context, cm2_machine_stop(m, &stop, &error),
	    CM2_ERR_INVALID, &error);
	cm2_machine_identity(m, &identity);
	TEST_CHECK(context, identity.cost_model == CM2_COST_MODEL_VERSION,
	    "cost model %u", identity.cost_model);
	cm2_machine_destroy(m);

	machine_drive_config(&config);
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	memset(image.bytes, 0xa5, sizeof(image.bytes));
	cm2_sha256(image.bytes, sizeof(image.bytes), context->fastpaths,
	    &image.digest);
	params.febi_eeprom = &image;
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_create(&config,
	    &params, &m, &error), CM2_OK, &error))
		return;
	cm2_machine_identity(m, &identity);
	TEST_CHECK(context, memcmp(&identity.febi_eeprom_digest,
	    &image.digest, sizeof(image.digest)) == 0, "the image's digest "
	    "is the identity's");
	cm2_machine_destroy(m);
}

/*
 * The native register calls refuse a unit the machine lacks and an
 * offset outside the block or not a word's before any access, and a
 * machine built for another stream refuses every native call.
 */
static void
test_native_refusals(test_context_t *context)
{
	static const uint32_t offsets[] = { 0x10000u, 0x0002u, 0x0801u };
	cm2_machine_params_t params;
	cm2_machine_reply_t reply;
	cm2_machine_run_t run;
	cm2_config_t config;
	fe_funnel_t *funnel;
	cm2_machine_t *m;
	cm2_error_t error;
	uint64_t ran;

	if (!create(context, &m, MICROCYCLES))
		return;
	TEST_CHECK_STATUS(context, cm2_machine_read(m, 1, MACHINE_DRIVE_CSR,
	    &reply, &error), CM2_ERR_INVALID, &error);
	for (size_t i = 0; i < CM2_NITEMS(offsets); i++)
		TEST_CHECK_STATUS(context, cm2_machine_write(m, 0, offsets[i],
		    0, &reply, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_machine_read(m, 0, MACHINE_DRIVE_CSR,
	    &reply, &error), CM2_OK, &error);
	cm2_machine_destroy(m);

	machine_drive_config(&config);
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	if (!TEST_REQUIRE_STATUS(context, machine_create_unbegun(&config,
	    &params, &m, &funnel, &error), CM2_OK, &error))
		return;
	TEST_CHECK(context, funnel != NULL && fe_ended(funnel) == NULL,
	    "the funnel of an unbegun machine");
	TEST_CHECK_STATUS(context, cm2_machine_read(m, 0, MACHINE_DRIVE_CSR,
	    &reply, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_machine_run(m, 1000, &run, &error),
	    CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_machine_step(m, 1, &ran, &run, &error),
	    CM2_ERR_INVALID, &error);
	cm2_machine_destroy(m);
}

/*
 * A program downloaded through UCCSA and UCCSD and started by the
 * loader's pulses runs from address 0: after a run its register holds
 * the loaded value and the core waits in its loop, and the store holds
 * the downloaded words, which the known table does not hold.
 */
static void
test_load_and_run(test_context_t *context)
{
	seq_loops_program_t program;
	cm2_seq_identity_t identity;
	cm2_machine_run_t run;
	cm2_machine_t *m;
	cm2_error_t error;

	load_and_spin(&program, 0x12345678u);
	if (!start(context, &m, &program, MICROCYCLES))
		return;
	TEST_CHECK_STATUS(context, cm2_machine_run(m, 100000, &run, &error),
	    CM2_OK, &error);
	TEST_CHECK(context, run == CM2_MACHINE_REACHED, "the run stopped");
	TEST_CHECK(context, seq_read(context, m, "reg", 1) == 0x12345678u &&
	    seq_read(context, m, "micro-address", 0) == 1, "register 1 "
	    "0x%llx, micro-address %llu",
	    (unsigned long long)seq_read(context, m, "reg", 1),
	    (unsigned long long)seq_read(context, m, "micro-address", 0));
	TEST_CHECK_STATUS(context, cm2_machine_store_identity(m, 0,
	    &identity, &error), CM2_OK, &error);
	TEST_CHECK(context, identity.image == NULL, "the test store is "
	    "known as %s", identity.image);
	TEST_CHECK(context, cm2_machine_warning_count(m) == 1,
	    "the unknown store drew %llu warnings",
	    (unsigned long long)cm2_machine_warning_count(m));
	cm2_machine_destroy(m);
}

/* The run's stop record, which the test requires to exist. */
static bool
stop_of(test_context_t *context, const cm2_machine_t *m,
    cm2_machine_stop_t *stop)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, cm2_machine_stop(m, stop,
	    &error), CM2_OK, &error));
}

/*
 * After the run ended in a modeled stop every native call performs
 * nothing, returns CM2_OK and reports the run stopped.
 */
static void
check_calls_after_stop(test_context_t *context, cm2_machine_t *m)
{
	cm2_machine_reply_t reply;
	cm2_machine_run_t run;
	cm2_error_t error;
	uint64_t now_ns = cm2_machine_now_ns(m), ran;

	TEST_CHECK_STATUS(context, cm2_machine_read(m, 0, MACHINE_DRIVE_CSR,
	    &reply, &error), CM2_OK, &error);
	TEST_CHECK(context, reply.run == CM2_MACHINE_STOPPED, "a read after "
	    "the stop ran");
	TEST_CHECK_STATUS(context, cm2_machine_write(m, 0, MACHINE_DRIVE_CSR,
	    0, &reply, &error), CM2_OK, &error);
	TEST_CHECK(context, reply.run == CM2_MACHINE_STOPPED, "a write after "
	    "the stop ran");
	TEST_CHECK_STATUS(context, cm2_machine_run(m, 1000, &run, &error),
	    CM2_OK, &error);
	TEST_CHECK(context, run == CM2_MACHINE_STOPPED, "a run after the "
	    "stop ran");
	TEST_CHECK_STATUS(context, cm2_machine_step(m, 3, &ran, &run,
	    &error), CM2_OK, &error);
	TEST_CHECK(context, run == CM2_MACHINE_STOPPED && ran == 0 &&
	    cm2_machine_now_ns(m) == now_ns, "a step after the stop ran "
	    "%llu slots", (unsigned long long)ran);
}

/*
 * A word with no source stops the machine at its slot's start, in the
 * sequencer's record: source 0x01 with the stop's own reason, at the
 * first nanosecond after the slot's start, which is where the step that
 * admitted the slot ended the run, so the funnel's END and the record
 * carry one code and one time.
 */
static void
test_sequencer_stop(test_context_t *context)
{
	seq_loops_program_t program;
	const fe_end_info_t *end;
	cm2_machine_stop_t stop;
	cm2_machine_run_t run;
	cm2_machine_t *m;
	cm2_error_t error;
	uint64_t ran, steps = 0;

	bzero(&program, sizeof(program));
	PUT(&program, 0, 0, SEQ_LOOPS_LOAD(1, 7));
	PUT(&program, 0, 1, FIELD(YBUS_DEST_SEL, 11));
	if (!start(context, &m, &program, MICROCYCLES))
		return;
	do {
		TEST_CHECK_STATUS(context, cm2_machine_step(m, 1, &ran, &run,
		    &error), CM2_OK, &error);
	} while (run == CM2_MACHINE_REACHED && ++steps < 10);
	end = fe_ended(machine_funnel(m));
	if (TEST_REQUIRE(context, run == CM2_MACHINE_STOPPED && ran == 0 &&
	    end != NULL && stop_of(context, m, &stop), "no stop after %llu "
	    "steps", (unsigned long long)steps)) {
		TEST_CHECK(context, stop.source == CM2_STOP_SEQUENCER &&
		    stop.reason == CM2_SEQ_STOP_UNDEFINED_MICROWORD &&
		    end->why == FE_END_STOP &&
		    end->stop_code == cm2_machine_stop_code(&stop) &&
		    end->time_ns == stop.time_ns &&
		    strstr(stop.explanation.message, "undefined-microword") !=
		    NULL, "the record 0x%08x at %llu ns, the end 0x%08x at "
		    "%llu ns: %s", cm2_machine_stop_code(&stop),
		    (unsigned long long)stop.time_ns, end->stop_code,
		    (unsigned long long)end->time_ns,
		    stop.explanation.message);
		check_calls_after_stop(context, m);
	}
	cm2_machine_destroy(m);
}

/*
 * A run whose slot stops well before its target leaves one code in the
 * record and in the funnel's END, but two times: the record's is the
 * stopping slot's first visible nanosecond, END's the run's target, the
 * stamp of the yield that ended the stream, so the record's time is the
 * earlier.
 */
static void
test_stop_time_precedes_end(test_context_t *context)
{
	seq_loops_program_t program;
	const fe_end_info_t *end;
	cm2_machine_stop_t stop;
	cm2_machine_run_t run;
	cm2_machine_t *m;
	cm2_error_t error;
	uint64_t target_ns;

	bzero(&program, sizeof(program));
	PUT(&program, 0, 0, SEQ_LOOPS_LOAD(1, 1));
	PUT(&program, 0, 1, SEQ_LOOPS_LOAD(1, 2));
	PUT(&program, 0, 2, SEQ_LOOPS_LOAD(1, 3));
	PUT(&program, 0, 3, FIELD(YBUS_DEST_SEL, 11));
	if (!start(context, &m, &program, MICROCYCLES))
		return;
	target_ns = cm2_machine_now_ns(m) + 100000;
	TEST_CHECK_STATUS(context, cm2_machine_run(m, 100000, &run, &error),
	    CM2_OK, &error);
	end = fe_ended(machine_funnel(m));
	if (TEST_REQUIRE(context, run == CM2_MACHINE_STOPPED && end != NULL &&
	    end->why == FE_END_STOP && stop_of(context, m, &stop),
	    "the run did not stop"))
		TEST_CHECK(context, stop.source == CM2_STOP_SEQUENCER &&
		    end->stop_code == cm2_machine_stop_code(&stop) &&
		    end->time_ns == target_ns &&
		    stop.time_ns < end->time_ns, "the record 0x%08x at %llu "
		    "ns, the end 0x%08x at %llu ns, the target %llu ns",
		    cm2_machine_stop_code(&stop),
		    (unsigned long long)stop.time_ns, end->stop_code,
		    (unsigned long long)end->time_ns,
		    (unsigned long long)target_ns);
	cm2_machine_destroy(m);
}

/*
 * Whatever the trace allowance, a step that ends the run leaves one code
 * and one time in the record and in the funnel's END, also when the
 * allowance runs out at the very request that would have recorded the
 * slots the step ran: the slots run only through requests the funnel has
 * charged and recorded. The program stops at its second slot; the
 * allowances cover the bring-up's records and a few more.
 */
static void
test_step_stop_agrees_with_end(test_context_t *context)
{
	seq_loops_program_t program;
	cm2_machine_params_t params;
	const fe_end_info_t *end;
	cm2_machine_stop_t stop;
	cm2_machine_run_t run;
	cm2_config_t config;
	cm2_machine_t *m;
	cm2_error_t error;
	uint64_t ran;
	int disagreements = 0;

	bzero(&program, sizeof(program));
	PUT(&program, 0, 0, SEQ_LOOPS_LOAD(1, 7));
	PUT(&program, 0, 1, FIELD(YBUS_DEST_SEL, 11));
	machine_drive_config(&config);
	for (uint64_t limit = 0; limit <= 8192; limit += 32) {
		machine_drive_params(&params, context->fastpaths, MICROCYCLES);
		params.limits.limit[CM2_RESOURCE_TRACE_BYTES] = limit;
		if (!TEST_REQUIRE_STATUS(context, cm2_machine_create(&config,
		    &params, &m, &error), CM2_OK, &error))
			return;
		(void)machine_drive_load(m, &program, &error);
		for (int i = 0; i < 10; i++) {
			if (cm2_machine_step(m, 1, &ran, &run, &error) !=
			    CM2_OK || run != CM2_MACHINE_REACHED)
				break;
		}
		end = fe_ended(machine_funnel(m));
		if (end != NULL && end->why == FE_END_STOP &&
		    cm2_machine_stop(m, &stop, &error) == CM2_OK &&
		    (end->stop_code != cm2_machine_stop_code(&stop) ||
		    end->time_ns != stop.time_ns) && disagreements++ == 0)
			TEST_CHECK(context, false, "an allowance of %llu "
			    "bytes: the record 0x%08x at %llu ns, the end "
			    "0x%08x at %llu ns", (unsigned long long)limit,
			    cm2_machine_stop_code(&stop),
			    (unsigned long long)stop.time_ns, end->stop_code,
			    (unsigned long long)end->time_ns);
		cm2_machine_destroy(m);
	}
}

/*
 * A recording that cannot be written ends the run in the funnel's own
 * stop, and the machine reports that stop, the code in the funnel's
 * end, even when the request whose record failed met a slot's stop
 * first. The recording's descriptor is replaced by a
 * read-only one after the bring-up, so the next record fails.
 */
static void
test_recording_failure_is_the_stop(test_context_t *context)
{
	static const char front_end[] = "cm2 machine test";
	const fe_stream_t stream = { .start_ns = 0,
	    .route = FE_ROUTE_NATIVE_API };
	seq_loops_program_t program;
	cm2_machine_params_t params;
	fe_record_ident_t ident;
	const fe_end_info_t *end;
	cm2_machine_stop_t stop;
	char path[PATH_MAX];
	fe_funnel_t *funnel;
	cm2_config_t config;
	cm2_machine_t *m;
	cm2_error_t error;
	fe_reply_t reply;
	int fd, read_only;

	bzero(&program, sizeof(program));
	PUT(&program, 0, 0, SEQ_LOOPS_LOAD(1, 7));
	PUT(&program, 0, 1, FIELD(YBUS_DEST_SEL, 11));
	machine_drive_config(&config);
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	if (!TEST_REQUIRE_STATUS(context, machine_create_unbegun(&config,
	    &params, &m, &funnel, &error), CM2_OK, &error))
		return;
	bzero(&ident, sizeof(ident));
	machine_record_ident(m, &ident);
	bcopy(front_end, ident.version, sizeof(front_end));
	if (!test_write_temp_file(context, "", 0, path)) {
		cm2_machine_destroy(m);
		return;
	}
	fd = open(path, O_WRONLY | O_TRUNC);
	if (!TEST_REQUIRE(context, fd >= 0 && fe_record_start(funnel, fd,
	    &ident, &error) == CM2_OK && fe_begin(funnel, &stream, &reply,
	    &error) == CM2_OK && machine_drive_bring_up(
	    machine_drive_funnel_write, funnel, &program, &error) == CM2_OK,
	    "the recorded bring-up failed"))
		goto out;
	read_only = open(path, O_RDONLY);
	if (!TEST_REQUIRE(context, read_only >= 0 &&
	    dup2(read_only, fd) == fd, "the descriptor was not replaced"))
		goto out;
	(void)close(read_only);

	(void)fe_yield(funnel, fe_last_completion(funnel) + 100000, false,
	    false, &reply);
	end = fe_ended(funnel);
	if (TEST_REQUIRE(context, end != NULL && end->why == FE_END_STOP &&
	    stop_of(context, m, &stop), "the run did not end in a stop"))
		TEST_CHECK(context, end->stop_code == FE_STOP_RECORDING_WRITE &&
		    cm2_machine_stop_code(&stop) == end->stop_code, "the "
		    "record 0x%08x, the end 0x%08x",
		    cm2_machine_stop_code(&stop), end->stop_code);
out:
	cm2_machine_destroy(m);
	(void)unlink(path);
}

/*
 * The microcycle limit is the sequencer's budget stop: a run that would
 * pass it stops with source 0x01 and the reason budget, an exhausted
 * budget's status in the explanation, and before the run's target.
 */
static void
test_budget_stop(test_context_t *context)
{
	seq_loops_program_t program;
	cm2_machine_stop_t stop;
	cm2_machine_run_t run;
	cm2_machine_t *m;
	cm2_error_t error;
	uint64_t before_ns;

	load_and_spin(&program, 1);
	if (!start(context, &m, &program, 10))
		return;
	before_ns = cm2_machine_now_ns(m);
	TEST_CHECK_STATUS(context, cm2_machine_run(m, 1000000, &run, &error),
	    CM2_OK, &error);
	if (TEST_REQUIRE(context, run == CM2_MACHINE_STOPPED &&
	    stop_of(context, m, &stop), "the budget did not stop the run"))
		TEST_CHECK(context, stop.source == CM2_STOP_SEQUENCER &&
		    stop.reason == CM2_SEQ_STOP_BUDGET &&
		    stop.explanation.status == CM2_ERR_BUDGET &&
		    stop.time_ns > before_ns &&
		    stop.time_ns < before_ns + 1000000, "the budget stop: "
		    "0x%08x at %llu ns: %s", cm2_machine_stop_code(&stop),
		    (unsigned long long)stop.time_ns,
		    stop.explanation.message);
	cm2_machine_destroy(m);
}

/*
 * A bundle outside what a part's model covers stops in the array's
 * record: source 0x02 and the array's own reason, part-unmodeled, with
 * an explanation that names the part and the action that needed it. The
 * ROUTE asks for snarf code 4, which is reserved (INSTR<14:12> come from
 * PMODE in a ROUTE word).
 */
static void
test_array_stop(test_context_t *context)
{
	seq_loops_program_t program;
	cm2_machine_stop_t stop;
	cm2_machine_run_t run;
	cm2_machine_t *m;
	cm2_error_t error;

	bzero(&program, sizeof(program));
	PUT(&program, 0, 0, FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_ROUTE),
	    FIELD(PMODE, 4));
	PUT(&program, 0, 1, SEQ_LOOPS_JUMP(1));
	if (!start(context, &m, &program, MICROCYCLES))
		return;
	TEST_CHECK_STATUS(context, cm2_machine_run(m, 100000, &run, &error),
	    CM2_OK, &error);
	if (TEST_REQUIRE(context, run == CM2_MACHINE_STOPPED &&
	    stop_of(context, m, &stop), "the route did not stop the run"))
		TEST_CHECK(context, stop.source == CM2_STOP_ARRAY &&
		    strstr(stop.explanation.message, "array stop") != NULL &&
		    strstr(stop.explanation.message, "part router (action ") !=
		    NULL,
		    "the array's stop: 0x%08x: %s",
		    cm2_machine_stop_code(&stop), stop.explanation.message);
	cm2_machine_destroy(m);
}

/*
 * In strict mode the FEBI stops the first access whose result rests on
 * an inference the record lacks: the reset pulse rests on
 * seq-reset-effects, so the bring-up ends there, in the FEBI's record,
 * source 0x03 and strict-inference, at the access's stamp, and the call
 * reports the run stopped with CM2_OK.
 */
static void
test_febi_stop(test_context_t *context)
{
	cm2_machine_params_t params;
	cm2_machine_reply_t reply;
	cm2_machine_stop_t stop;
	cm2_config_t config;
	cm2_machine_t *m;
	cm2_error_t error;
	uint64_t now_ns;

	machine_drive_config(&config);
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	params.strict = true;
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_create(&config,
	    &params, &m, &error), CM2_OK, &error))
		return;
	(void)machine_drive_write(m, MACHINE_DRIVE_CSR,
	    MACHINE_DRIVE_CSR_SETUP, &error);
	now_ns = cm2_machine_now_ns(m);
	TEST_CHECK_STATUS(context, cm2_machine_write(m, 0,
	    MACHINE_DRIVE_UCSR0, 0x1ce, &reply, &error), CM2_OK, &error);
	if (TEST_REQUIRE(context, reply.run == CM2_MACHINE_STOPPED &&
	    stop_of(context, m, &stop), "the strict reset pulse ran"))
		TEST_CHECK(context, stop.source == CM2_STOP_FEBI &&
		    stop.reason == FEBI_STOP_STRICT_INFERENCE &&
		    stop.time_ns == now_ns,
		    "the FEBI's strict stop: 0x%08x at %llu ns: %s",
		    cm2_machine_stop_code(&stop),
		    (unsigned long long)stop.time_ns,
		    stop.explanation.message);
	check_calls_after_stop(context, m);
	cm2_machine_destroy(m);
}

/*
 * The trace allowance is the funnel's: a native stream draws from it for
 * every access, and running out ends the run in the funnel's own stop,
 * source 0xfe, which the record reports from the funnel's end. An
 * allowance too small for the stream's header ends the run as it
 * begins, and the machine is still built.
 */
static void
test_funnel_stop(test_context_t *context)
{
	cm2_machine_params_t params;
	cm2_machine_reply_t reply;
	cm2_machine_stop_t stop;
	cm2_config_t config;
	cm2_machine_t *m;
	cm2_error_t error;
	int reads = 0;

	machine_drive_config(&config);
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	params.limits.limit[CM2_RESOURCE_TRACE_BYTES] = 0;
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_create(&config,
	    &params, &m, &error), CM2_OK, &error))
		return;
	if (TEST_REQUIRE(context, stop_of(context, m, &stop), "no stop"))
		TEST_CHECK(context, stop.source == CM2_STOP_FRONTEND &&
		    stop.reason == STOP_TRACE_ALLOWANCE && stop.time_ns == 0,
		    "the allowance's stop at the start: 0x%08x at %llu ns",
		    cm2_machine_stop_code(&stop),
		    (unsigned long long)stop.time_ns);
	check_calls_after_stop(context, m);
	cm2_machine_destroy(m);

	params.limits.limit[CM2_RESOURCE_TRACE_BYTES] = 4096;
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_create(&config,
	    &params, &m, &error), CM2_OK, &error))
		return;
	do {
		TEST_CHECK_STATUS(context, cm2_machine_read(m, 0,
		    MACHINE_DRIVE_CSR, &reply, &error), CM2_OK, &error);
	} while (reply.run == CM2_MACHINE_REACHED && ++reads < 1000);
	if (TEST_REQUIRE(context, reply.run == CM2_MACHINE_STOPPED &&
	    stop_of(context, m, &stop), "the allowance never ran out"))
		TEST_CHECK(context, stop.source == CM2_STOP_FRONTEND &&
		    stop.reason == STOP_TRACE_ALLOWANCE, "the allowance's "
		    "stop: 0x%08x: %s", cm2_machine_stop_code(&stop),
		    stop.explanation.message);
	cm2_machine_destroy(m);
}

/*
 * A run's target must leave the FEBI its longest wait below
 * CM2_TIME_MAX_NS: one that does not is refused with CM2_ERR_INVALID and
 * runs nothing, and a run to the latest such time is accepted.
 */
static void
test_run_time_bound(test_context_t *context)
{
	cm2_frontend_timing_t frontend;
	cm2_machine_reply_t reply;
	cm2_machine_run_t run;
	cm2_machine_t *m;
	cm2_error_t error;
	uint64_t latest_ns;

	if (!TEST_REQUIRE_STATUS(context, cm2_cost_model_frontend(
	    CM2_COST_MODEL_VERSION, &frontend, &error), CM2_OK, &error))
		return;
	latest_ns = CM2_TIME_MAX_NS - frontend.reach_ns;
	if (!create(context, &m, MICROCYCLES))
		return;
	TEST_CHECK_STATUS(context, cm2_machine_run(m, latest_ns + 1, &run,
	    &error), CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_machine_run(m, UINT64_MAX, &run,
	    &error), CM2_ERR_INVALID, &error);
	TEST_CHECK(context, cm2_machine_now_ns(m) == 0, "a refused run moved "
	    "the machine to %llu ns",
	    (unsigned long long)cm2_machine_now_ns(m));
	TEST_CHECK_STATUS(context, cm2_machine_run(m, latest_ns, &run,
	    &error), CM2_OK, &error);
	TEST_CHECK(context, run == CM2_MACHINE_REACHED &&
	    cm2_machine_now_ns(m) == latest_ns, "the latest run reached "
	    "%llu ns", (unsigned long long)cm2_machine_now_ns(m));
	TEST_CHECK_STATUS(context, cm2_machine_read(m, 0, MACHINE_DRIVE_CSR,
	    &reply, &error), CM2_OK, &error);
	TEST_CHECK(context, reply.run == CM2_MACHINE_REACHED &&
	    reply.completion_ns == latest_ns, "an access at the latest time");
	TEST_CHECK_STATUS(context, cm2_machine_run(m, 1, &run, &error),
	    CM2_ERR_INVALID, &error);
	cm2_machine_destroy(m);
}

/*
 * A step runs the slots it is asked for, one advance each, and leaves
 * the machine where a run to the same time leaves it; with no core
 * running it is HALTED at once, having run nothing and kept the time;
 * a step of none runs nothing.
 */
static void
test_step(test_context_t *context)
{
	seq_loops_program_t program;
	cm2_machine_t *stepped, *run_to;
	cm2_machine_run_t run;
	cm2_error_t error;
	const char *root;
	uint64_t ran;

	load_and_spin(&program, 3);
	if (!start(context, &stepped, &program, MICROCYCLES))
		return;
	if (!start(context, &run_to, &program, MICROCYCLES)) {
		cm2_machine_destroy(stepped);
		return;
	}
	TEST_CHECK_STATUS(context, cm2_machine_step(stepped, 0, &ran, &run,
	    &error), CM2_OK, &error);
	TEST_CHECK(context, ran == 0 && run == CM2_MACHINE_REACHED,
	    "a step of none ran %llu", (unsigned long long)ran);
	TEST_CHECK_STATUS(context, cm2_machine_step(stepped, 25, &ran, &run,
	    &error), CM2_OK, &error);
	TEST_CHECK(context, ran == 25 && run == CM2_MACHINE_REACHED &&
	    seq_read(context, stepped, "reg", 1) == 3, "25 steps ran %llu",
	    (unsigned long long)ran);
	TEST_CHECK_STATUS(context, cm2_machine_run(run_to,
	    cm2_machine_now_ns(stepped) - cm2_machine_now_ns(run_to), &run,
	    &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, machine_compared_differs(stepped, run_to,
	    false, &root, &error), CM2_OK, &error);
	TEST_CHECK(context, root == NULL, "the stepped machine differs from "
	    "the one run to its time in its %s root", root);
	cm2_machine_destroy(stepped);
	cm2_machine_destroy(run_to);

	if (!create(context, &stepped, MICROCYCLES))
		return;
	TEST_CHECK_STATUS(context, cm2_machine_run(stepped, 500, &run,
	    &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_machine_step(stepped, 3, &ran, &run,
	    &error), CM2_OK, &error);
	TEST_CHECK(context, ran == 0 && run == CM2_MACHINE_HALTED &&
	    cm2_machine_now_ns(stepped) == 500, "a halted step ran %llu to "
	    "%llu ns", (unsigned long long)ran,
	    (unsigned long long)cm2_machine_now_ns(stepped));
	cm2_machine_destroy(stepped);
}

/*
 * Register reads name the register list's members: an element of an
 * array, a flag of the status, a word of a microword register and the
 * pseudo-registers; a core the machine lacks, an unknown name and an
 * index out of range are refused.
 */
static void
test_seq_read(test_context_t *context)
{
	static const struct {
		const char	*name;
		uint32_t	index;
		uint32_t	core;
	} refused[] = {
		{ "reg", 64, 0 },
		{ "q", 1, 0 },
		{ "status", 7, 0 },
		{ "saved_word", 4, 0 },
		{ "micro-address", 1, 0 },
		{ "no-such-register", 0, 0 },
		{ "reg", 0, 1 },
	};
	seq_loops_program_t program;
	cm2_machine_run_t run;
	cm2_machine_t *m;
	cm2_error_t error;
	uint64_t value;

	load_and_spin(&program, 0x80000000u);
	if (!start(context, &m, &program, MICROCYCLES))
		return;
	TEST_CHECK_STATUS(context, cm2_machine_run(m, 100000, &run, &error),
	    CM2_OK, &error);
	TEST_CHECK(context, seq_read(context, m, "reg", 1) == 0x80000000u &&
	    seq_read(context, m, "status", 6) <= 1 &&
	    seq_read(context, m, "ififo-count", 0) == 0 &&
	    seq_read(context, m, "ofifo-count", 0) == 0 &&
	    seq_read(context, m, "saved_word", 3) == 0, "the readings after "
	    "a load");
	for (size_t i = 0; i < CM2_NITEMS(refused); i++)
		TEST_CHECK_STATUS(context, cm2_machine_seq_read(m,
		    refused[i].core, refused[i].name, refused[i].index, &value,
		    &error), CM2_ERR_INVALID, &error);
	cm2_machine_destroy(m);
}

/*
 * A word the program pushes to the output FIFO is the word a host pop
 * reads through the FEBI, and the store's identity names its digest
 * without changing anything; the warning log refuses an index it does
 * not keep.
 */
static void
test_output_word(test_context_t *context)
{
	seq_loops_program_t program;
	cm2_machine_warning_t warning;
	cm2_machine_reply_t reply;
	cm2_machine_run_t run;
	cm2_machine_t *m;
	cm2_error_t error;

	bzero(&program, sizeof(program));
	PUT(&program, 0, 0,
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32),
	    FIELD(LIT, 0xcafef00du),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_OFIFO));
	PUT(&program, 0, 1, SEQ_LOOPS_JUMP(1));
	if (!start(context, &m, &program, MICROCYCLES))
		return;
	TEST_CHECK_STATUS(context, cm2_machine_run(m, 100000, &run, &error),
	    CM2_OK, &error);
	TEST_CHECK(context, seq_read(context, m, "ofifo-count", 0) == 1,
	    "the program pushed %llu words",
	    (unsigned long long)seq_read(context, m, "ofifo-count", 0));
	TEST_CHECK_STATUS(context, cm2_machine_read(m, 0, MACHINE_DRIVE_FIFO,
	    &reply, &error), CM2_OK, &error);
	TEST_CHECK(context, reply.bus == CM2_MACHINE_BUS_OK &&
	    reply.value == 0xcafef00du &&
	    seq_read(context, m, "ofifo-count", 0) == 0, "the host popped "
	    "0x%08x, bus %u", reply.value, reply.bus);
	TEST_CHECK_STATUS(context, cm2_machine_warning(m, 0, &warning,
	    &error), CM2_OK, &error);
	TEST_CHECK(context, warning.core == 0 && strlen(warning.text) > 0,
	    "the unknown store's warning");
	TEST_CHECK_STATUS(context, cm2_machine_warning(m, 1, &warning,
	    &error), CM2_ERR_INVALID, &error);
	cm2_machine_destroy(m);
}

/*
 * A macroinstruction's words reach the input FIFO, the first carrying
 * the routine's dispatch code over its first argument; a word lost to a
 * full FIFO ends the call with *dropped and the words delivered before
 * it counted. The call refuses a name the file lacks, a routine without
 * a dispatch code, no arguments and a first argument past 20 bits,
 * pushing nothing.
 */
static void
test_issue(test_context_t *context)
{
	static const char symbol_text[] =
	    "(ECHO 0 5 0 0 0 0 0 0 0 0)\n"
	    "(NO-CODE 0 0 0 0 0 0 0 0 0 0)\n";
	static uint32_t args[600];
	seq_loops_program_t program;
	cm2_machine_reply_t reply;
	cm2_symbols_t *symbols;
	cm2_machine_t *m;
	cm2_error_t error;
	uint64_t now_ns;
	size_t pushed;
	bool dropped;

	if (!TEST_REQUIRE_STATUS(context, cm2_symbols_parse(
	    (const uint8_t *)symbol_text, sizeof(symbol_text) - 1, &symbols,
	    &error), CM2_OK, &error))
		return;
	load_and_spin(&program, 0);
	if (!start(context, &m, &program, MICROCYCLES)) {
		cm2_symbols_free(symbols);
		return;
	}
	for (size_t i = 0; i < CM2_NITEMS(args); i++)
		args[i] = (uint32_t)i + 1;
	now_ns = cm2_machine_now_ns(m);

	TEST_CHECK_STATUS(context, cm2_machine_issue(m, 0, symbols, "MISSING",
	    args, 1, &pushed, &dropped, &reply, &error), CM2_ERR_INVALID,
	    &error);
	TEST_CHECK_STATUS(context, cm2_machine_issue(m, 0, symbols, "NO-CODE",
	    args, 1, &pushed, &dropped, &reply, &error), CM2_ERR_INVALID,
	    &error);
	TEST_CHECK_STATUS(context, cm2_machine_issue(m, 0, symbols, "ECHO",
	    args, 0, &pushed, &dropped, &reply, &error), CM2_ERR_INVALID,
	    &error);
	TEST_CHECK_STATUS(context, cm2_machine_issue(m, 1, symbols, "ECHO",
	    args, 1, &pushed, &dropped, &reply, &error), CM2_ERR_INVALID,
	    &error);
	args[0] = 0x100000u;
	TEST_CHECK_STATUS(context, cm2_machine_issue(m, 0, symbols, "ECHO",
	    args, 1, &pushed, &dropped, &reply, &error), CM2_ERR_INVALID,
	    &error);
	TEST_CHECK(context, seq_read(context, m, "ififo-count", 0) == 0 &&
	    cm2_machine_now_ns(m) == now_ns, "a refused issue pushed or ran "
	    "the machine");

	args[0] = 0x12345u;
	TEST_CHECK_STATUS(context, cm2_machine_issue(m, 0, symbols, "ECHO",
	    args, 3, &pushed, &dropped, &reply, &error), CM2_OK, &error);
	TEST_CHECK(context, pushed == 3 && !dropped &&
	    seq_read(context, m, "ififo-count", 0) == 3, "three words: %zu "
	    "pushed, %d dropped, %llu in the FIFO", pushed, (int)dropped,
	    (unsigned long long)seq_read(context, m, "ififo-count", 0));

	TEST_CHECK_STATUS(context, cm2_machine_issue(m, 0, symbols, "ECHO",
	    args, CM2_NITEMS(args), &pushed, &dropped, &reply, &error),
	    CM2_OK, &error);
	TEST_CHECK(context, pushed == 509 && dropped &&
	    reply.bus == CM2_MACHINE_BUS_OK &&
	    seq_read(context, m, "ififo-count", 0) == 512, "a full FIFO: "
	    "%zu pushed, %d dropped", pushed, (int)dropped);
	cm2_machine_destroy(m);
	cm2_symbols_free(symbols);
}

/*
 * The machine's digest is the owners' digests folded: two machines that
 * ran one program alike agree, and one that ran another differs, with
 * and without memory (whose walk, a read of every row, runs in one
 * fast-path set). The inference record read through the draining
 * observer holds what the run rests on, the reset word's
 * seq-start-at-zero among it.
 */
static void
test_digest_and_inferences(test_context_t *context)
{
	seq_loops_program_t program;
	cm2_inference_record_t record;
	cm2_machine_t *m[3];
	cm2_machine_run_t run;
	cm2_error_t error;
	bool with_memory = cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_none());
	uint64_t digest[3], cycle;
	int built = 0;

	for (; built < 3; built++) {
		load_and_spin(&program, built == 2 ? 2 : 1);
		if (!start(context, &m[built], &program, MICROCYCLES))
			goto out;
		TEST_CHECK_STATUS(context, cm2_machine_run(m[built], 50000,
		    &run, &error), CM2_OK, &error);
		TEST_CHECK_STATUS(context, machine_state_digest(m[built],
		    with_memory, &digest[built], &error), CM2_OK, &error);
	}
	TEST_CHECK(context, digest[0] == digest[1] && digest[0] != digest[2],
	    "digests %016llx %016llx %016llx",
	    (unsigned long long)digest[0], (unsigned long long)digest[1],
	    (unsigned long long)digest[2]);
	TEST_CHECK_STATUS(context, machine_inferences(m[0], &record, &error),
	    CM2_OK, &error);
	TEST_CHECK(context, cm2_inference_exercised(&record,
	    CM2_INFERENCE_SEQ_START_AT_ZERO, &cycle), "the reset word's "
	    "inference is not in the record");
out:
	while (built-- > 0)
		cm2_machine_destroy(m[built]);
}

/* Machines of several sequencers. */

/*
 * Each partition the CM-2 was built as (manual 3.2), with the chips of
 * one section: P/S processors, 16 to a chip. Section x's chips follow
 * section x - 1's from physical chip 0, where the 1991 boot code
 * expects sequencer x's processors [ARC61 tape 2, cm-optional
 * boot/beta/f6101/boot.lisp]; that the boards decode chip-select bits
 * 11:8 this way is the inference chip-select-decode.
 */
typedef struct topology {
	cm2_partition_t	partition;
	uint32_t	section_chips;
} topology_t;

static const topology_t topologies[] = {
	{ { 8192, 1 }, 512 },
	{ { 16384, 1 }, 1024 },
	{ { 16384, 2 }, 512 },
	{ { 32768, 2 }, 1024 },
	{ { 32768, 4 }, 512 },
	{ { 65536, 4 }, 1024 },
};

/* The partition of 65,536 processors on four ganged sequencers. */
static const cm2_partition_t partition_64k = { 65536, 4 };

/* The mask of every sequencer of a machine of sequencers. */
static uint32_t
every_core(uint32_t sequencers)
{
	return ((UINT32_C(1) << sequencers) - 1);
}

/* The lowest sequencer of a nonzero mask. */
static int8_t
lowest_core(uint32_t mask)
{
	int8_t core = 0;

	while ((mask >> core & 1) == 0)
		core++;
	return (core);
}

static bool
create_partition(test_context_t *context, const cm2_partition_t *partition,
    cm2_machine_t **m)
{
	cm2_machine_params_t params;
	cm2_config_t config;
	cm2_error_t error;

	machine_drive_partition_config(&config, partition);
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	return (TEST_REQUIRE_STATUS(context, cm2_machine_create(&config,
	    &params, m, &error), CM2_OK, &error));
}

/*
 * The route of R0 0, the power-up value (the inference nexus-power-up)
 * and the bring-up's: every write port names host 0
 * with its disable bit clear, so host 0's write group, and every
 * sequencer's group, is the whole machine; host 0 reads sequencer 0
 * without the direct bit; hosts 1 to 3 reach nothing.
 */
static void
check_joined_route(test_context_t *context, const cm2_machine_t *m,
    uint32_t sequencers)
{
	uint32_t all = every_core(sequencers);
	cm2_machine_route_t route;
	bool joined = true;

	cm2_machine_route(m, &route);
	for (uint32_t x = 0; x < CM2_MACHINE_SEQUENCERS_MAX; x++)
		joined = joined && route.group[x] == (x < sequencers ? all : 0);
	for (uint32_t host = 1; host < CM2_MACHINE_HOSTS; host++)
		joined = joined && route.write_group[host] == 0 &&
		    route.read_source[host] == -1 && !route.direct[host];
	TEST_CHECK(context, route.sequencers == sequencers && joined &&
	    route.write_group[0] == all && route.read_source[0] == 0 &&
	    !route.direct[0], "%u sequencers: the route of R0 0 has groups "
	    "%x %x %x %x, host 0's write group %x and read source %d",
	    sequencers, route.group[0], route.group[1], route.group[2],
	    route.group[3], route.write_group[0], route.read_source[0]);
}

/*
 * Each partition's sections, from the array's parameters: S equal
 * sections of P processors in all, from physical chip 0, and section
 * x's chip selection answering exactly its own physical chip addresses,
 * from x times its chip count onward.
 */
static void
check_sections(test_context_t *context, cm2_machine_t *m,
    const topology_t *topology)
{
	uint32_t sequencers = topology->partition.sequencers;
	const cm2_array_params_t *params;
	array_selection_t selection;
	cm2_array_view_t view;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, machine_array_view(m, &view,
	    &error), CM2_OK, &error))
		return;
	params = cm2_array_parameters(view.array);
	TEST_CHECK(context, params->sections == sequencers &&
	    params->processors == topology->partition.processors &&
	    params->first_chip == 0, "%u/%u: %u sections of %u processors "
	    "from chip %u", topology->partition.processors, sequencers,
	    params->sections, params->processors, params->first_chip);

	for (uint32_t x = 0; x < sequencers; x++) {
		uint32_t first = x * topology->section_chips;
		uint32_t last = first + topology->section_chips - 1;

		selection = selected_chip(params, x, (uint16_t)first);
		TEST_CHECK(context, selection.kind == ARRAY_SELECT_CHIP &&
		    selection.index == first, "%u/%u: section %u does not "
		    "answer its first chip, %u",
		    topology->partition.processors, sequencers, x, first);
		selection = selected_chip(params, x, (uint16_t)last);
		TEST_CHECK(context, selection.kind == ARRAY_SELECT_CHIP &&
		    selection.index == last, "%u/%u: section %u does not "
		    "answer its last chip, %u",
		    topology->partition.processors, sequencers, x, last);
		if (x > 0)
			TEST_CHECK(context, selected_chip(params, x,
			    (uint16_t)(first - 1)).kind == ARRAY_SELECT_NONE,
			    "%u/%u: section %u answers chip %u, section "
			    "%u's", topology->partition.processors,
			    sequencers, x, first - 1, x - 1);
		if (x + 1 < sequencers)
			TEST_CHECK(context, selected_chip(params, x,
			    (uint16_t)(last + 1)).kind == ARRAY_SELECT_NONE,
			    "%u/%u: section %u answers chip %u, section "
			    "%u's", topology->partition.processors,
			    sequencers, x, last + 1, x + 1);
	}
}

/*
 * Every partition the configuration admits builds a machine of its
 * sequencers: S cores, which
 * cm2_machine_seq_read() reaches and no more; S sections, section x
 * answering from physical chip x * P / (16 S); the route of R0's
 * power-up value; and R0 read through unit 0 holding that value, with
 * the unit's host port, 0, in bits 30:29 (manual 3.3).
 */
static void
test_partition_topology(test_context_t *context)
{
	cm2_machine_reply_t reply;
	cm2_machine_t *m;
	cm2_error_t error;
	uint64_t state;

	TEST_CHECK(context, CM2_NITEMS(topologies) ==
	    CM2_NITEMS(cm2_partitions), "the topology table has %zu "
	    "partitions, the configuration %zu", CM2_NITEMS(topologies),
	    CM2_NITEMS(cm2_partitions));
	for (size_t p = 0; p < CM2_NITEMS(topologies); p++) {
		const cm2_partition_t *partition = &topologies[p].partition;
		uint32_t sequencers = partition->sequencers;

		TEST_CHECK(context, cm2_partition_valid(partition->processors,
		    sequencers), "%u/%u is no partition of the configuration",
		    partition->processors, sequencers);
		if (!create_partition(context, partition, &m))
			continue;

		for (uint32_t x = 0; x < sequencers; x++) {
			uint64_t run_state = machine_inspect_register(context,
			    m, x, "run-state", 0);

			TEST_CHECK(context, run_state == CM2_SEQ_RUN_HALTED,
			    "%u/%u: core %u is not a fresh halted core",
			    partition->processors, sequencers, x);
		}
		TEST_CHECK_STATUS(context, cm2_machine_seq_read(m, sequencers,
		    "run-state", 0, &state, &error), CM2_ERR_INVALID, &error);
		check_sections(context, m, &topologies[p]);
		check_joined_route(context, m, sequencers);

		if (TEST_REQUIRE_STATUS(context, machine_drive_write(m,
		    MACHINE_DRIVE_CSR, MACHINE_DRIVE_CSR_SETUP, &error),
		    CM2_OK, &error) &&
		    TEST_REQUIRE_STATUS(context, cm2_machine_read(m, 0,
		    MACHINE_DRIVE_R0, &reply, &error), CM2_OK, &error))
			TEST_CHECK(context, reply.bus == CM2_MACHINE_BUS_OK &&
			    reply.value == 0, "%u/%u: R0 reads 0x%08x at "
			    "power-up, its host port %u",
			    partition->processors, sequencers, reply.value,
			    reply.value >> 29 & 3);
		cm2_machine_destroy(m);
	}
}

/*
 * The route follows R0 as the loader's one-at-a-time writes regroup a
 * gang of four (ARC611 etc.sun4/coldboot-paris,
 * _CMI_do_for_each_ucc_writing, static analysis): with core x alone in
 * host 0's write group, x is host 0's read source and every other core
 * a group of its own; a park leaves the rest in host 0's group, its
 * lowest member the read source; rejoining restores the power-up route.
 * A download for each core then fills each core's store alone, so the
 * four cores of one gang load four different values and run on, in
 * step, since none touches a FIFO.
 */
static void
test_route_follows_r0(test_context_t *context)
{
	machine_drive_write_t *write = machine_drive_native_write;
	const uint32_t parked = 0x5;	/* cores 0 and 2 */
	const uint32_t joined = every_core(partition_64k.sequencers) & ~parked;
	const int8_t lowest_joined = lowest_core(joined);
	seq_loops_program_t program;
	cm2_machine_route_t route;
	cm2_machine_run_t run;
	cm2_machine_t *m;
	cm2_error_t error;

	if (!create_partition(context, &partition_64k, &m))
		return;
	if (!TEST_REQUIRE_STATUS(context, machine_drive_write(m,
	    MACHINE_DRIVE_CSR, MACHINE_DRIVE_CSR_SETUP, &error), CM2_OK,
	    &error))
		goto out;

	for (uint32_t x = 0; x < partition_64k.sequencers; x++) {
		if (!TEST_REQUIRE_STATUS(context, machine_drive_alone(write, m,
		    x, &error), CM2_OK, &error))
			goto out;
		cm2_machine_route(m, &route);
		TEST_CHECK(context, route.write_group[0] == UINT32_C(1) << x &&
		    route.read_source[0] == (int8_t)x && !route.direct[0],
		    "core %u alone: host 0's write group %x, read source %d",
		    x, route.write_group[0], route.read_source[0]);
		for (uint32_t y = 0; y < partition_64k.sequencers; y++)
			TEST_CHECK(context, route.group[y] == UINT32_C(1) << y,
			    "core %u alone: core %u's group %x", x, y,
			    route.group[y]);
	}

	if (!TEST_REQUIRE_STATUS(context, machine_drive_park(write, m, parked,
	    &error), CM2_OK, &error))
		goto out;
	cm2_machine_route(m, &route);
	TEST_CHECK(context, route.write_group[0] == joined &&
	    route.read_source[0] == lowest_joined, "cores %x parked: host 0's "
	    "write group %x, read source %d", parked, route.write_group[0],
	    route.read_source[0]);
	for (uint32_t y = 0; y < partition_64k.sequencers; y++) {
		uint32_t expected = (parked >> y & 1) != 0 ?
		    UINT32_C(1) << y : joined;

		TEST_CHECK(context, route.group[y] == expected, "cores %x "
		    "parked: core %u's group %x, expected %x", parked, y,
		    route.group[y], expected);
	}
	if (!TEST_REQUIRE_STATUS(context, machine_drive_rejoin(write, m,
	    &error), CM2_OK, &error))
		goto out;
	check_joined_route(context, m, partition_64k.sequencers);

	bzero(&program, sizeof(program));
	for (uint32_t x = 0; x < partition_64k.sequencers; x++) {
		PUT(&program, x, 0, SEQ_LOOPS_LOAD(1, 0x100 + x));
		PUT(&program, x, 1, SEQ_LOOPS_JUMP(1));
	}
	if (!TEST_REQUIRE_STATUS(context, machine_drive_bring_up_each(write, m,
	    partition_64k.sequencers, &program, &error), CM2_OK, &error))
		goto out;
	TEST_CHECK_STATUS(context, cm2_machine_run(m, 20000, &run, &error),
	    CM2_OK, &error);
	TEST_CHECK(context, run == CM2_MACHINE_REACHED, "the gang stopped");
	for (uint32_t x = 0; x < partition_64k.sequencers; x++) {
		uint64_t register_1 = machine_inspect_register(context, m, x,
		    "reg", 1);
		uint64_t address = machine_inspect_register(context, m, x,
		    "micro-address", 0);
		uint64_t run_state = machine_inspect_register(context, m, x,
		    "run-state", 0);

		TEST_CHECK(context, register_1 == 0x100 + x && address == 1 &&
		    run_state == CM2_SEQ_RUN_RUNNING, "core %u: register 1 "
		    "0x%llx, micro-address %llu, run state %llu", x,
		    (unsigned long long)register_1,
		    (unsigned long long)address,
		    (unsigned long long)run_state);
	}
	check_joined_route(context, m, partition_64k.sequencers);
out:
	cm2_machine_destroy(m);
}

/* Modeled time each step of the running test lets the machine run. */
#define RUNNING_STEP_NS		UINT64_C(20000)
/*
 * UCSR0 with RESET set and RUN clear, which holds a core in reset: the
 * loader's reset word, 0x1ce, as machine_drive.c writes it.
 */
#define RUNNING_UCSR0_RESET						\
	(SEQ_UCSR0_RESET | SEQ_UCSR0_RESET_ERROR | SEQ_UCSR0_DIAGNOSTIC |	\
	    SEQ_UCSR0_MASK_SEQ | SEQ_UCSR0_MASK_CM | SEQ_UCSR0_MASK_IO)
/* How long the test, as the viewer, waits for bytes the panel writes. */
#define RUNNING_READ_MS		10000
/* A frame of the 65,536-processor machine, header and payload. */
#define RUNNING_FRAME_BYTES						\
	(PANEL_HEADER_BYTES + PANEL_FRAME_FIXED_BYTES + 65536 / 16)

/*
 * The front panel of the running test: the panel writing to one end of a
 * socket pair, the test reading the other as the viewer would, and the
 * observer the route calls.
 */
typedef struct running_panel {
	panel_t		*panel;
	fe_observer_t	 observer;
	int		 viewer;	/* the socket pair's far end */
} running_panel_t;

static uint64_t	running_clock_ns;

/*
 * A host clock a frame period later at every call, so that each observer
 * call is due a frame.
 */
static uint64_t
running_clock(void)
{
	running_clock_ns += PANEL_FRAME_PERIOD_NS;
	return (running_clock_ns);
}

/* Read exactly length bytes the panel wrote to fd, within the bound. */
static bool
read_panel_bytes(test_context_t *context, int fd, uint8_t *bytes,
    size_t length)
{
	struct pollfd ready;
	ssize_t got;
	size_t have = 0;

	while (have < length) {
		ready = (struct pollfd){ .fd = fd, .events = POLLIN };
		if (!TEST_REQUIRE(context, poll(&ready, 1, RUNNING_READ_MS) == 1,
		    "the panel wrote %zu of %zu bytes", have, length))
			return (false);
		got = read(fd, bytes + have, length - have);
		if (!TEST_REQUIRE(context, got > 0, "reading the channel: %s",
		    got < 0 ? strerror(errno) : "end of file"))
			return (false);
		have += (size_t)got;
	}
	return (true);
}

static uint32_t
get_le32(const uint8_t *bytes)
{
	return ((uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
	    (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24);
}

/*
 * Read one whole message the panel wrote to fd into bytes, which holds
 * PANEL_MESSAGE_MAX, as the viewer reads it: the header, then the
 * payload its length gives. Returns the message's type, or 0 when it
 * cannot be read.
 */
static uint16_t
read_panel_message(test_context_t *context, int fd, uint8_t *bytes)
{
	uint32_t length;

	if (!read_panel_bytes(context, fd, bytes, PANEL_HEADER_BYTES))
		return (0);
	length = get_le32(bytes + 8);
	if (!TEST_REQUIRE(context, length <= PANEL_MESSAGE_MAX -
	    PANEL_HEADER_BYTES, "a message of %u bytes", length))
		return (0);
	if (!read_panel_bytes(context, fd, bytes + PANEL_HEADER_BYTES, length))
		return (0);
	return ((uint16_t)(bytes[6] | bytes[7] << 8));
}

/*
 * Open the panel on m as cm2-emu does, read HELLO, the CATALOGUE and the
 * first STATE as the viewer, and give the observer the first sample,
 * which is the base of the next frame and gives none, and the first
 * statistics sample, which the test reads.
 */
static bool
open_running_panel(test_context_t *context, cm2_machine_t *m,
    running_panel_t *rp)
{
	static const uint16_t opening[] = { PANEL_TYPE_HELLO,
	    PANEL_TYPE_CATALOGUE, PANEL_TYPE_STATE, PANEL_TYPE_STATS };
	static uint8_t message[PANEL_MESSAGE_MAX];
	char text[CM2_CONFIG_TEXT_MAX];
	cm2_inspection_t inspection;
	panel_params_t params;
	cm2_error_t error;
	uint16_t type;
	int pair[2];

	if (!TEST_REQUIRE(context, socketpair(AF_UNIX, SOCK_STREAM, 0,
	    pair) == 0, "socketpair: %s", strerror(errno)))
		return (false);
	bzero(&params, sizeof(params));
	if (!TEST_REQUIRE_STATUS(context, panel_identity_fill(
	    machine_config(m), &params.identity, text, &error), CM2_OK,
	    &error)) {
		(void)close(pair[0]);
		(void)close(pair[1]);
		return (false);
	}
	params.fd = pair[0];
	params.flush_ms = 100;
	if (!TEST_REQUIRE_STATUS(context, panel_open(&params, &rp->panel,
	    &error), CM2_OK, &error)) {
		(void)close(pair[0]);
		(void)close(pair[1]);
		return (false);
	}
	rp->viewer = pair[1];
	rp->panel->host_now_ns = running_clock;
	panel_observer_init(&rp->observer, rp->panel, NULL);
	cm2_inspection_init(&inspection, m);
	rp->observer.after_reply(rp->observer.context, &inspection,
	    cm2_machine_now_ns(m));
	for (size_t i = 0; i < CM2_NITEMS(opening); i++) {
		type = read_panel_message(context, rp->viewer, message);
		if (!TEST_REQUIRE(context, type == opening[i], "message %zu "
		    "of the opening has type %u, not %u", i, type,
		    opening[i]))
			return (false);
	}
	return (true);
}

static void
close_running_panel(running_panel_t *rp)
{
	panel_close(rp->panel);
	(void)close(rp->viewer);
}

/* What the viewer receives at one step of the running test. */
typedef enum running_step {
	RUNNING_NO_FRAME,
	RUNNING_FRAME,		/* a frame of duties */
	RUNNING_HELD_FRAME,	/* a held frame: no cycle passed */
	RUNNING_FAILED
} running_step_t;

/*
 * Run m on for RUNNING_STEP_NS, have the observer take a frame, and read
 * what the viewer receives. The panel writes its messages to the socket
 * within the observer call, so a socket with nothing to read afterwards
 * means no frame; a statistics sample due at the same call, and its
 * glimpses, are passed over. *running is the sequencers a frame's flags
 * name as running.
 */
static running_step_t
step_running(test_context_t *context, cm2_machine_t *m, running_panel_t *rp,
    uint32_t *running)
{
	static uint8_t message[PANEL_MESSAGE_MAX];
	running_step_t step = RUNNING_NO_FRAME;
	cm2_inspection_t inspection;
	cm2_machine_run_t run;
	struct pollfd ready;
	cm2_error_t error;
	uint32_t flags;
	uint16_t type;

	*running = 0;
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_run(m,
	    RUNNING_STEP_NS, &run, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE(context, run == CM2_MACHINE_REACHED, "the machine "
	    "stopped"))
		return (RUNNING_FAILED);
	cm2_inspection_init(&inspection, m);
	rp->observer.after_reply(rp->observer.context, &inspection,
	    cm2_machine_now_ns(m));
	for (;;) {
		ready = (struct pollfd){ .fd = rp->viewer, .events = POLLIN };
		if (poll(&ready, 1, 0) == 0)
			return (step);
		type = read_panel_message(context, rp->viewer, message);
		if (type == PANEL_TYPE_STATS || type == PANEL_TYPE_MICROCODE)
			continue;
		if (!TEST_REQUIRE(context, type == PANEL_TYPE_FRAME &&
		    step == RUNNING_NO_FRAME, "a message of type %u after "
		    "step %d", type, (int)step))
			return (RUNNING_FAILED);
		flags = get_le32(message + PANEL_HEADER_BYTES + 24);
		*running = flags >> PANEL_FRAME_RUNNING_SHIFT;
		step = (flags & PANEL_FRAME_HELD) != 0 ? RUNNING_HELD_FRAME :
		    RUNNING_FRAME;
	}
}

/* Start every core of m on a loop of its own, as the bring-up does. */
static bool
start_running_loops(test_context_t *context, cm2_machine_t *m)
{
	seq_loops_program_t program;
	cm2_error_t error;

	bzero(&program, sizeof(program));
	for (uint32_t x = 0; x < partition_64k.sequencers; x++) {
		PUT(&program, x, 0, SEQ_LOOPS_LOAD(1, 0x100 + x));
		PUT(&program, x, 1, SEQ_LOOPS_JUMP(1));
	}
	return (TEST_REQUIRE_STATUS(context, machine_drive_bring_up_each(
	    machine_drive_native_write, m, partition_64k.sequencers, &program,
	    &error), CM2_OK, &error));
}

/* Give each core of m but core skip the halting reset, alone. */
static bool
halt_running_cores(test_context_t *context, cm2_machine_t *m, uint32_t skip)
{
	machine_drive_write_t *write = machine_drive_native_write;
	cm2_error_t error;

	for (uint32_t x = 0; x < partition_64k.sequencers; x++) {
		if (x == skip)
			continue;
		if (!TEST_REQUIRE_STATUS(context, machine_drive_alone(write, m,
		    x, &error), CM2_OK, &error) ||
		    !TEST_REQUIRE_STATUS(context, machine_drive_halt(write, m,
		    &error), CM2_OK, &error))
			return (false);
	}
	return (true);
}

/*
 * The panel's frames name the sequencers that run, those whose run state
 * is RUNNING (cm2_inspect_lights()), for the Status panel's tile lamps.
 * A fresh machine, whose cores are halted, passes no cycle and gives no
 * frame, so the viewer keeps showing none running. Once the bring-up
 * starts every core on a loop, frames name all four; every core but one
 * once that one alone takes the halting reset; one fewer once another
 * alone is held in reset. Once each core but the first has taken the
 * halting reset no cycle passes, and a held frame names none; a further
 * step, with nothing changed, gives no frame.
 */
static void
test_running_in_frames(test_context_t *context)
{
	machine_drive_write_t *write = machine_drive_native_write;
	const uint32_t halted_first = 2;
	const uint32_t held_in_reset = 0;
	const uint32_t every = every_core(partition_64k.sequencers);
	running_panel_t rp;
	running_step_t step;
	cm2_machine_t *m;
	cm2_error_t error;
	uint32_t running;

	if (!create_partition(context, &partition_64k, &m))
		return;
	if (!open_running_panel(context, m, &rp)) {
		cm2_machine_destroy(m);
		return;
	}
	step = step_running(context, m, &rp, &running);
	TEST_CHECK(context, step == RUNNING_NO_FRAME, "a fresh machine gives "
	    "step %d, running %x", (int)step, running);

	if (!start_running_loops(context, m))
		goto out;
	step = step_running(context, m, &rp, &running);
	TEST_CHECK(context, step == RUNNING_FRAME && running == every,
	    "after the start: step %d, running %x", (int)step, running);

	if (!TEST_REQUIRE_STATUS(context, machine_drive_alone(write, m,
	    halted_first, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, machine_drive_halt(write, m, &error),
	    CM2_OK, &error))
		goto out;
	step = step_running(context, m, &rp, &running);
	TEST_CHECK(context, step == RUNNING_FRAME && running == (every &
	    ~(UINT32_C(1) << halted_first)), "after core %u's halt: step %d, "
	    "running %x", halted_first, (int)step, running);

	if (!TEST_REQUIRE_STATUS(context, machine_drive_alone(write, m,
	    held_in_reset, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, write(m, MACHINE_DRIVE_UCSR0,
	    RUNNING_UCSR0_RESET, &error), CM2_OK, &error))
		goto out;
	step = step_running(context, m, &rp, &running);
	TEST_CHECK(context, step == RUNNING_FRAME && running == (every &
	    ~(UINT32_C(1) << halted_first) & ~(UINT32_C(1) << held_in_reset)),
	    "with core %u held in reset: step %d, running %x", held_in_reset,
	    (int)step, running);

	if (!halt_running_cores(context, m, halted_first))
		goto out;
	step = step_running(context, m, &rp, &running);
	TEST_CHECK(context, step == RUNNING_HELD_FRAME && running == 0,
	    "after every halt: step %d, running %x", (int)step, running);
	step = step_running(context, m, &rp, &running);
	TEST_CHECK(context, step == RUNNING_NO_FRAME, "a step with nothing "
	    "changed: step %d, running %x", (int)step, running);
out:
	close_running_panel(&rp);
	cm2_machine_destroy(m);
}

/* The channel's real send, and whether the gate in front of it is shut. */
static panel_send_t	*running_real_send;
static bool		 running_send_shut;

/* A send that reports a full socket while shut, and sends otherwise. */
static ssize_t
running_gated_send(int fd, const void *bytes, size_t length)
{
	if (running_send_shut) {
		errno = EAGAIN;
		return (-1);
	}
	return (running_real_send(fd, bytes, length));
}

/*
 * A frame the channel took but the socket refused is written once the
 * socket takes bytes again, though nothing has changed since: with the
 * socket full when the last cores halt, the held frame that names none
 * running enters the outbox and goes nowhere, and the panel counts it
 * as shown; once the socket takes bytes, the next observer call, whose
 * sample stands still with the same sequencers and offers no frame,
 * writes it.
 */
static void
test_taken_frame_written_later(test_context_t *context)
{
	const uint32_t every = every_core(partition_64k.sequencers);
	running_panel_t rp;
	running_step_t step;
	cm2_machine_t *m;
	uint32_t running;

	if (!create_partition(context, &partition_64k, &m))
		return;
	if (!open_running_panel(context, m, &rp)) {
		cm2_machine_destroy(m);
		return;
	}
	if (!start_running_loops(context, m))
		goto out;
	step = step_running(context, m, &rp, &running);
	TEST_CHECK(context, step == RUNNING_FRAME && running == every,
	    "after the start: step %d, running %x", (int)step, running);

	running_real_send = rp.panel->channel.send;
	rp.panel->channel.send = running_gated_send;
	running_send_shut = true;
	if (!halt_running_cores(context, m, partition_64k.sequencers))
		goto out;
	step = step_running(context, m, &rp, &running);
	TEST_CHECK(context, step == RUNNING_NO_FRAME &&
	    rp.panel->shown_running == 0 &&
	    rp.panel->channel.outbox.length == RUNNING_FRAME_BYTES &&
	    rp.panel->channel.outbox.sent == 0, "with the socket full: step "
	    "%d, shown_running %x, outbox %zu bytes, %zu sent", (int)step,
	    rp.panel->shown_running, rp.panel->channel.outbox.length,
	    rp.panel->channel.outbox.sent);

	running_send_shut = false;
	step = step_running(context, m, &rp, &running);
	TEST_CHECK(context, step == RUNNING_HELD_FRAME && running == 0,
	    "once the socket takes bytes, with nothing changed: step %d, "
	    "running %x", (int)step, running);
out:
	running_send_shut = false;
	close_running_panel(&rp);
	cm2_machine_destroy(m);
}

/* Whether text holds only the characters of a statistic's name. */
static bool
stat_name_valid(const char *text, size_t size)
{
	size_t length = strnlen(text, size);

	if (length < 1 || length >= size)
		return (false);
	for (size_t i = 0; i < length; i++) {
		char c = text[i];

		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
		    c == '-'))
			return (false);
	}
	return (true);
}

static bool
stat_title_valid(const char *text, size_t size)
{
	size_t length = strnlen(text, size);

	if (length < 1 || length >= size)
		return (false);
	for (size_t i = 0; i < length; i++) {
		if (text[i] < ' ' || text[i] > '~')
			return (false);
	}
	return (true);
}

/*
 * The catalogue, whatever rows the build has: at most the channel's 48,
 * names distinct and of [a-z0-9-]{1,23}, titles printable and of 1 to 31
 * bytes, every field in its range, and a full scale only on a level, a
 * state's never. No case names the number of rows, so a row added or
 * removed changes no test.
 */
static void
test_stats_catalogue(test_context_t *context)
{
	cm2_stat_info_t rows[CM2_STAT_ENTRIES_MAX];
	uint32_t count = 0;

	cm2_inspect_catalogue(rows, &count);
	TEST_CHECK(context, count >= 1 && count <= CM2_STAT_ENTRIES_MAX,
	    "a catalogue of %u rows", count);
	for (uint32_t i = 0; i < count && i < CM2_STAT_ENTRIES_MAX; i++) {
		const cm2_stat_info_t *row = &rows[i];
		bool fields_in_range = row->unit >= CM2_STAT_UNIT_COUNT &&
		    row->unit <= CM2_STAT_UNIT_STATE &&
		    (row->kind == CM2_STAT_TOTAL ||
		    row->kind == CM2_STAT_LEVEL) &&
		    row->origin >= CM2_STAT_ORIGIN_MACHINE &&
		    row->origin <= CM2_STAT_ORIGIN_EMULATOR &&
		    row->group >= CM2_STAT_GROUP_SEQUENCER &&
		    row->group <= CM2_STAT_GROUP_EVIDENCE;
		bool scale_allowed = row->full_scale == 0 ||
		    (row->kind == CM2_STAT_LEVEL &&
		    row->unit != CM2_STAT_UNIT_STATE &&
		    row->full_scale <= UINT32_MAX);

		TEST_CHECK(context, stat_name_valid(row->name,
		    sizeof(row->name)) && stat_title_valid(row->title,
		    sizeof(row->title)), "row %u: a name or title outside "
		    "the format", i);
		TEST_CHECK(context, fields_in_range && scale_allowed &&
		    (row->unit != CM2_STAT_UNIT_STATE ||
		    row->kind == CM2_STAT_LEVEL), "row %u (%.23s): a field "
		    "out of range", i, row->name);
		for (uint32_t j = 0; j < i; j++)
			TEST_CHECK(context, strcmp(rows[j].name, row->name) != 0,
			    "rows %u and %u are both %.23s", j, i, row->name);
	}
}

/*
 * The value of the catalogue's entry name in a sample of a machine of
 * sequencers sequencers, for sequencer x, or of the machine with x 0;
 * UINT64_MAX when the catalogue has no such entry.
 */
static uint64_t
stat_value(const uint64_t *values, uint32_t sequencers, const char *name,
    uint32_t x)
{
	cm2_stat_info_t rows[CM2_STAT_ENTRIES_MAX];
	uint32_t count, next = 0;

	cm2_inspect_catalogue(rows, &count);
	for (uint32_t i = 0; i < count; i++) {
		if (strcmp(rows[i].name, name) == 0)
			return (values[next + x]);
		next += rows[i].per_sequencer ? sequencers : 1;
	}
	return (UINT64_MAX);
}

/*
 * A statistics sample of a machine of four sequencers once the bring-up
 * has started each on a loop: a value for each entry, or each sequencer
 * of an entry scoped per sequencer; every run state running and every
 * FIFO empty, as the pseudo-registers read; the warnings the machine's
 * log holds; and the sample's cycle the lights' at the same point. A
 * sample of the wrong length and a handle on no machine are refused.
 */
static void
test_stats_sample(test_context_t *context)
{
	cm2_stat_info_t rows[CM2_STAT_ENTRIES_MAX];
	uint64_t values[CM2_STAT_VALUES_MAX];
	static cm2_light_reading_t lights[65536 / 16];
	cm2_lights_sample_t sample = { .count = 65536 / 16, .lights = lights };
	cm2_inspection_t inspection;
	cm2_stats_at_t at;
	cm2_machine_t *m;
	cm2_error_t error;
	uint32_t sequencers = partition_64k.sequencers;
	uint32_t entries, count = 0;

	cm2_inspect_catalogue(rows, &entries);
	for (uint32_t i = 0; i < entries; i++)
		count += rows[i].per_sequencer ? sequencers : 1;
	if (!create_partition(context, &partition_64k, &m))
		return;
	if (!start_running_loops(context, m))
		goto out;

	cm2_inspection_init(&inspection, m);
	TEST_CHECK_STATUS(context, cm2_inspect_stats(&inspection, values,
	    count - 1, &at, &error), CM2_ERR_INVALID, &error);
	if (!TEST_REQUIRE_STATUS(context, cm2_inspect_stats(&inspection,
	    values, count, &at, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, cm2_inspect_lights(&inspection,
	    &sample, &error), CM2_OK, &error))
		goto out;
	for (uint32_t x = 0; x < sequencers; x++) {
		TEST_CHECK(context, stat_value(values, sequencers, "run-state",
		    x) == CM2_SEQ_RUN_RUNNING, "sequencer %u's run state %llu",
		    x, (unsigned long long)stat_value(values, sequencers,
		    "run-state", x));
		TEST_CHECK(context, stat_value(values, sequencers,
		    "ififo-level", x) == 0 && stat_value(values, sequencers,
		    "ofifo-level", x) == 0, "sequencer %u's FIFOs are not "
		    "empty", x);
	}
	TEST_CHECK(context, stat_value(values, sequencers, "warnings", 0) ==
	    cm2_machine_warning_count(m), "the warnings read %llu",
	    (unsigned long long)stat_value(values, sequencers, "warnings", 0));
	TEST_CHECK(context, at.cycle == sample.cycle && at.time_ns ==
	    cm2_machine_now_ns(m), "the sample at cycle %llu, the lights at "
	    "%llu", (unsigned long long)at.cycle,
	    (unsigned long long)sample.cycle);

	cm2_inspection_init(&inspection, NULL);
	TEST_CHECK_STATUS(context, cm2_inspect_stats(&inspection, values,
	    count, &at, &error), CM2_ERR_INVALID, &error);
out:
	cm2_machine_destroy(m);
}

/*
 * Words the copy loop is given, one more than the output chips hold, and
 * the host's pushes alone.
 */
#define OUTPUT_CHIP_WORDS	512
#define COPIED_WORDS		(OUTPUT_CHIP_WORDS + 1)
#define HOST_ONLY_WORDS		9

/* "ififo-words" and "ofifo-words" of core 0 of m. */
static void
check_fifo_words(test_context_t *context, const cm2_machine_t *m,
    uint64_t input, uint64_t output, const char *when)
{
	uint64_t taken = seq_read(context, m, "ififo-words", 0);
	uint64_t pushed = seq_read(context, m, "ofifo-words", 0);

	TEST_CHECK(context, taken == input && pushed == output, "%s: %llu "
	    "words taken and %llu pushed, expected %llu and %llu", when,
	    (unsigned long long)taken, (unsigned long long)pushed,
	    (unsigned long long)input, (unsigned long long)output);
}

/*
 * The FIFO words count the words the core's committed slots take from
 * the input FIFO and push to the output chips, and nothing the host
 * does: the copy loop waiting on an empty FIFO counts nothing; given
 * COPIED_WORDS, it takes each once, which the sample's rows read as the
 * pseudo-registers do, and pushes all but the last into the output
 * chips, the last waiting in the pending register while they are full;
 * the host's first pop moves that word into the chips without counting
 * it; the host's other pops, and its pushes to a core that never pops,
 * count nothing.
 */
static void
test_fifo_words(test_context_t *context)
{
	uint64_t values[CM2_STAT_VALUES_MAX];
	cm2_inspection_t inspection;
	seq_loops_program_t program;
	cm2_machine_reply_t reply;
	cm2_machine_run_t run;
	cm2_stats_at_t at;
	cm2_machine_t *m;
	cm2_error_t error;

	machine_script_copy_loop(&program);
	if (!start(context, &m, &program, MICROCYCLES))
		return;
	TEST_CHECK_STATUS(context, cm2_machine_run(m, 100000, &run, &error),
	    CM2_OK, &error);
	check_fifo_words(context, m, 0, 0, "the loop waiting");

	/*
	 * The input chips hold 512 words too, so the last word is written
	 * once the loop has taken the rest.
	 */
	for (uint32_t i = 0; i < COPIED_WORDS - 1; i++)
		TEST_CHECK_STATUS(context, machine_drive_write(m,
		    MACHINE_DRIVE_FIFO, i, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_machine_run(m, 2000000, &run, &error),
	    CM2_OK, &error);
	TEST_CHECK_STATUS(context, machine_drive_write(m, MACHINE_DRIVE_FIFO,
	    COPIED_WORDS - 1, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_machine_run(m, 100000, &run, &error),
	    CM2_OK, &error);
	TEST_CHECK(context, seq_read(context, m, "ififo-count", 0) == 0 &&
	    seq_read(context, m, "ofifo-count", 0) == OUTPUT_CHIP_WORDS,
	    "the loop did not copy every word: %llu input and %llu output "
	    "words left", (unsigned long long)seq_read(context, m,
	    "ififo-count", 0), (unsigned long long)seq_read(context, m,
	    "ofifo-count", 0));
	check_fifo_words(context, m, COPIED_WORDS, OUTPUT_CHIP_WORDS,
	    "the copies");
	cm2_inspection_init(&inspection, m);
	if (TEST_REQUIRE_STATUS(context, cm2_inspect_stats(&inspection,
	    values, cm2_inspect_stat_values(1), &at, &error), CM2_OK, &error))
		TEST_CHECK(context, stat_value(values, 1, "ififo-words", 0) ==
		    COPIED_WORDS && stat_value(values, 1, "ofifo-words", 0) ==
		    OUTPUT_CHIP_WORDS, "the sample reads %llu and %llu words",
		    (unsigned long long)stat_value(values, 1, "ififo-words", 0),
		    (unsigned long long)stat_value(values, 1, "ofifo-words",
		    0));

	TEST_CHECK_STATUS(context, cm2_machine_read(m, 0, MACHINE_DRIVE_FIFO,
	    &reply, &error), CM2_OK, &error);
	TEST_CHECK(context, seq_read(context, m, "ofifo-count", 0) ==
	    OUTPUT_CHIP_WORDS, "after the first pop the chips hold %llu "
	    "words", (unsigned long long)seq_read(context, m, "ofifo-count",
	    0));
	check_fifo_words(context, m, COPIED_WORDS, OUTPUT_CHIP_WORDS,
	    "the pending word joining the chips");
	for (uint32_t i = 1; i < COPIED_WORDS; i++)
		TEST_CHECK_STATUS(context, cm2_machine_read(m, 0,
		    MACHINE_DRIVE_FIFO, &reply, &error), CM2_OK, &error);
	check_fifo_words(context, m, COPIED_WORDS, OUTPUT_CHIP_WORDS,
	    "the host's pops");
	cm2_machine_destroy(m);

	load_and_spin(&program, 0);
	if (!start(context, &m, &program, MICROCYCLES))
		return;
	for (uint32_t i = 0; i < HOST_ONLY_WORDS; i++)
		TEST_CHECK_STATUS(context, machine_drive_write(m,
		    MACHINE_DRIVE_FIFO, i, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_machine_run(m, 100000, &run, &error),
	    CM2_OK, &error);
	/*
	 * The oldest word waits in the holding register, the rest in the
	 * chips the count reads.
	 */
	TEST_CHECK(context, seq_read(context, m, "ififo-count", 0) ==
	    HOST_ONLY_WORDS - 1, "the chips hold %llu input words",
	    (unsigned long long)seq_read(context, m, "ififo-count", 0));
	check_fifo_words(context, m, 0, 0, "the host's pushes alone");
	cm2_machine_destroy(m);
}

/*
 * The glimpse's symbol file, written here: a routine over 0x100 to
 * 0x1ff of each layout, absent from the other, so the name a glimpse
 * gives tells which layout it looked in.
 */
static const char glimpse_symbols[] =
    "(PRIMARY-LOOP 0 7 0 0 256 511 0 0 0 0)\n"
    "(ALTERNATE-LOOP 0 8 0 0 0 0 0 0 256 511)\n";

/* The UCSR0 value that runs a core, as the loader's start writes it. */
#define GLIMPSE_UCSR0_RUN	0x1c1u
/* UCSR0's trap request, bits 12:10 (companion 4.7): the host's vector 5. */
#define GLIMPSE_TRAP_REQUEST	(5u << 10)

/* The description of the word fields builds, as cm2-dis would give it. */
static void
describe_fields(const seq_field_value_t *fields, size_t count,
    char text[CM2_MICROWORD_TEXT_MAX])
{
	cm2_microword_t raw;

	seq_loops_word(&raw, fields, count);
	(void)cm2_microword_describe(&raw, text, CM2_MICROWORD_TEXT_MAX);
}

/* A glimpse of sequencer 0 of m, which must succeed. */
static bool
glimpse_of(test_context_t *context, cm2_machine_t *m,
    const cm2_inspect_symbols_t *symbols, cm2_microcode_glimpse_t *glimpse)
{
	cm2_inspection_t inspection;
	cm2_error_t error;

	cm2_inspection_init(&inspection, m);
	return (TEST_REQUIRE_STATUS(context, cm2_inspect_microcode(&inspection,
	    0, symbols, glimpse, &error), CM2_OK, &error));
}

/*
 * The glimpse on a store the test builds, which no table knows, and the
 * symbol file above. A fresh machine's store is not identified. After
 * the start, before the first slot, the store is still not identified,
 * and the glimpse gives the register's address and the word stored
 * there. Once address 0's jump has run, the core loops at 0x100 with
 * LIT<17:16> 2 in the bank bits: the glimpse gives 0x100, the word
 * there, the identity the cache keeps, as hashing the store gives it,
 * and the routine of the configured FPUs' layout; without the symbol
 * file, no name. A store written while halted reads as not identified,
 * and the glimpse gives the written word, until the next slot
 * identifies it again.
 */
static void
test_glimpse(test_context_t *context)
{
	const seq_field_value_t loop[] = { SEQ_LOOPS_JUMP(0x20100) };
	const seq_field_value_t rewritten[] = { SEQ_LOOPS_JUMP(0x10100) };
	const cm2_inspect_symbols_t none = { .symbols = NULL };
	char loop_text[CM2_MICROWORD_TEXT_MAX];
	char rewritten_text[CM2_MICROWORD_TEXT_MAX];
	cm2_microcode_glimpse_t glimpse;
	cm2_inspect_symbols_t named = { .symbols = NULL };
	cm2_symbols_t *parsed = NULL;
	cm2_seq_identity_t identity, hashed;
	seq_loops_program_t program;
	cm2_microword_t raw;
	cm2_machine_run_t run;
	cm2_config_t config;
	cm2_layout_t layout;
	cm2_machine_t *m = NULL;
	cm2_error_t error;
	bool other_layout;

	machine_drive_config(&config);
	layout = cm2_layout_for_fpu(config.fpu);
	describe_fields(loop, CM2_NITEMS(loop), loop_text);
	describe_fields(rewritten, CM2_NITEMS(rewritten), rewritten_text);
	if (!TEST_REQUIRE_STATUS(context, cm2_symbols_parse((const uint8_t *)
	    glimpse_symbols, sizeof(glimpse_symbols) - 1, &parsed, &error),
	    CM2_OK, &error))
		return;
	named.symbols = parsed;
	if (!create(context, &m, MICROCYCLES))
		goto out;

	/* A fresh machine. */
	TEST_CHECK(context, !cm2_machine_store_identified(m, 0, &identity,
	    &other_layout) && identity.image == NULL && !other_layout,
	    "a fresh machine's store is identified");
	if (glimpse_of(context, m, &named, &glimpse))
		TEST_CHECK(context, (glimpse.flags &
		    CM2_GLIMPSE_IDENTIFIED) == 0, "a fresh glimpse: flags "
		    "0x%x", glimpse.flags);

	/* Started, before the first slot: the register and its word. */
	bzero(&program, sizeof(program));
	PUT(&program, 0, 0, SEQ_LOOPS_JUMP(0x20100));
	PUT(&program, 0, 0x100, SEQ_LOOPS_JUMP(0x20100));
	if (!TEST_REQUIRE_STATUS(context, machine_drive_load(m, &program,
	    &error), CM2_OK, &error) || !glimpse_of(context, m, &named,
	    &glimpse))
		goto out;
	TEST_CHECK(context, glimpse.address == (seq_read(context, m,
	    "micro-address", 0) & 0xffffu) && glimpse.address == 0,
	    "after the start: address 0x%x", glimpse.address);
	TEST_CHECK(context, glimpse.run_state == (cm2_seq_run_state_t)
	    seq_read(context, m, "run-state", 0), "after the start: run "
	    "state %u", (unsigned int)glimpse.run_state);
	TEST_CHECK(context, strcmp(glimpse.word, loop_text) == 0,
	    "after the start: word %s", glimpse.word);
	TEST_CHECK(context, (glimpse.flags & CM2_GLIMPSE_IDENTIFIED) == 0,
	    "after the start: flags 0x%x", glimpse.flags);

	/* Looping at 0x100 in bank 2. */
	TEST_CHECK_STATUS(context, cm2_machine_run(m, 100000, &run, &error),
	    CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_machine_store_identity(m, 0, &hashed,
	    &error), CM2_OK, &error);
	TEST_CHECK(context, cm2_machine_store_identified(m, 0, &identity,
	    &other_layout) && bcmp(&identity.digest, &hashed.digest,
	    sizeof(hashed.digest)) == 0 && identity.image == NULL &&
	    !other_layout, "the cache does not give the store's digest");
	if (!glimpse_of(context, m, &named, &glimpse))
		goto out;
	TEST_CHECK(context, seq_read(context, m, "micro-address", 0) ==
	    0x20100 && glimpse.address == 0x100, "the loop: register 0x%llx, "
	    "address 0x%x", (unsigned long long)seq_read(context, m,
	    "micro-address", 0), glimpse.address);
	TEST_CHECK(context, strcmp(glimpse.word, loop_text) == 0,
	    "the loop: word %s", glimpse.word);
	TEST_CHECK(context, glimpse.flags == (CM2_GLIMPSE_IDENTIFIED |
	    CM2_GLIMPSE_NAMED), "the loop: flags 0x%x", glimpse.flags);
	TEST_CHECK(context, strcmp(glimpse.layout,
	    cm2_layout_name(layout)) == 0, "the loop: layout %s",
	    glimpse.layout);
	TEST_CHECK(context, glimpse.image == NULL &&
	    bcmp(&glimpse.identity.digest, &hashed.digest,
	    sizeof(hashed.digest)) == 0, "the loop: the identity is not the "
	    "hashed store's");
	TEST_CHECK(context, glimpse.routine != NULL &&
	    strcmp(glimpse.routine, layout == CM2_LAYOUT_PRIMARY ?
	    "PRIMARY-LOOP" : "ALTERNATE-LOOP") == 0, "the loop: routine %s",
	    glimpse.routine != NULL ? glimpse.routine : "none");
	TEST_CHECK(context, glimpse.run_state == CM2_SEQ_RUN_RUNNING &&
	    glimpse.time_ns == cm2_machine_now_ns(m), "the loop: run state "
	    "%u at %llu ns", (unsigned int)glimpse.run_state,
	    (unsigned long long)glimpse.time_ns);
	if (glimpse_of(context, m, &none, &glimpse))
		TEST_CHECK(context, glimpse.flags == CM2_GLIMPSE_IDENTIFIED &&
		    glimpse.routine == NULL, "without a symbol file: flags "
		    "0x%x", glimpse.flags);

	/* A store written while halted, then identified again. */
	seq_loops_word(&raw, rewritten, CM2_NITEMS(rewritten));
	TEST_CHECK_STATUS(context, machine_drive_halt(
	    machine_drive_native_write, m, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, machine_drive_write(m, MACHINE_DRIVE_UCCSA,
	    0x100, &error), CM2_OK, &error);
	for (size_t k = 0; k < CM2_NITEMS(raw.word); k++)
		TEST_CHECK_STATUS(context, machine_drive_write(m,
		    MACHINE_DRIVE_UCCSD, raw.word[k], &error), CM2_OK, &error);
	TEST_CHECK(context, !cm2_machine_store_identified(m, 0, &identity,
	    &other_layout), "a written store reads as identified");
	if (glimpse_of(context, m, &named, &glimpse))
		TEST_CHECK(context, (glimpse.flags &
		    CM2_GLIMPSE_IDENTIFIED) == 0, "a written store's glimpse: "
		    "flags 0x%x", glimpse.flags);
	TEST_CHECK_STATUS(context, machine_drive_start(
	    machine_drive_native_write, m, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_machine_run(m, 100000, &run, &error),
	    CM2_OK, &error);
	if (glimpse_of(context, m, &named, &glimpse)) {
		TEST_CHECK(context, (glimpse.flags &
		    CM2_GLIMPSE_IDENTIFIED) != 0, "identified again: flags "
		    "0x%x", glimpse.flags);
		TEST_CHECK(context, glimpse.address == 0x100 &&
		    strcmp(glimpse.word, rewritten_text) == 0, "identified "
		    "again: address 0x%x, word %s", glimpse.address,
		    glimpse.word);
		TEST_CHECK(context, bcmp(&glimpse.identity.digest,
		    &hashed.digest, sizeof(hashed.digest)) != 0, "identified "
		    "again: the digest is the old store's");
	}
out:
	cm2_machine_destroy(m);
	cm2_symbols_free(parsed);
}

/*
 * A core whose last slot took a trap glimpses the vector's word, at
 * 0xFFF0 plus the vector, though the register reads the bank bits, 3
 * after a trap, above it: the host's request for vector 5 while the core
 * spins at 0 is taken within a few slots, and the first slot after
 * which the register reads 0x3FFF5 leaves the glimpse at 0xFFF5.
 */
static void
test_glimpse_trap(test_context_t *context)
{
	const seq_field_value_t vector[] = { SEQ_LOOPS_LOAD(1, 0x55) };
	const cm2_inspect_symbols_t none = { .symbols = NULL };
	char vector_text[CM2_MICROWORD_TEXT_MAX];
	cm2_microcode_glimpse_t glimpse;
	seq_loops_program_t program;
	cm2_machine_run_t run;
	cm2_machine_t *m;
	cm2_error_t error;
	uint64_t ran, address = 0;

	describe_fields(vector, CM2_NITEMS(vector), vector_text);
	bzero(&program, sizeof(program));
	PUT(&program, 0, 0, SEQ_LOOPS_JUMP(0));
	PUT(&program, 0, 0xfff5, SEQ_LOOPS_LOAD(1, 0x55));
	PUT(&program, 0, 0xfff6, SEQ_LOOPS_JUMP(0));
	if (!start(context, &m, &program, MICROCYCLES))
		return;
	TEST_CHECK_STATUS(context, cm2_machine_run(m, 20000, &run, &error),
	    CM2_OK, &error);
	TEST_CHECK_STATUS(context, machine_drive_write(m, MACHINE_DRIVE_UCSR0,
	    GLIMPSE_UCSR0_RUN | GLIMPSE_TRAP_REQUEST, &error), CM2_OK, &error);
	for (int i = 0; i < 16 && address != 0x3fff5; i++) {
		if (!TEST_REQUIRE_STATUS(context, cm2_machine_step(m, 1, &ran,
		    &run, &error), CM2_OK, &error))
			goto out;
		address = seq_read(context, m, "micro-address", 0);
	}
	if (!TEST_REQUIRE(context, address == 0x3fff5, "the trap was not "
	    "taken: register 0x%llx", (unsigned long long)address) ||
	    !glimpse_of(context, m, &none, &glimpse))
		goto out;
	TEST_CHECK(context, glimpse.address == 0xfff5 &&
	    strcmp(glimpse.word, vector_text) == 0, "after the trap: address "
	    "0x%x, word %s", glimpse.address, glimpse.word);
out:
	cm2_machine_destroy(m);
}

/*
 * The table's symbol file for image's model, of the same build as image
 * or of another.
 */
static const cm2_known_file_t *
symbol_file_entry(const cm2_known_file_t *image, bool same_build)
{
	for (size_t i = 0; i < cm2_known_file_count(); i++) {
		const cm2_known_file_t *known = cm2_known_file_at(i);

		if (known->kind == CM2_ASSET_SYMBOL_FILE &&
		    known->microcode.model == image->microcode.model &&
		    cm2_known_file_same_build(known, image) == same_build)
			return (known);
	}
	return (NULL);
}

/*
 * The glimpse of a known image, from the user's copies of CMOST 6.1.1's
 * CM-2 image, microcode 6104 [research survey 34], and its symbol file
 * (CM2_RUNTIME_DIR; skipped with a message without it), the core waiting
 * in the dispatch cycle: identified and known, in the image's layout,
 * the routine named as the one the core waits in. Given as a file of
 * the table's other build, "CMSS 6.1, Paris 6.1 final", whose names may
 * not match, the glimpse still names the routine and sets its
 * other-build flag (S5), which a MICROCODE carries as bit 4.
 */
static void
test_glimpse_known_image(test_context_t *context)
{
	cm2_microcode_glimpse_t glimpse;
	cm2_inspect_symbols_t symbols;
	uint8_t bytes[PANEL_MESSAGE_MAX];
	const cm2_known_file_t *same, *other;
	paris_machine_t pm;

	if (!paris_start_machine(context, CM2_CHIP_BETA, MICROCYCLES, &pm))
		return;
	symbols = (cm2_inspect_symbols_t){ .symbols = pm.symbols };
	if (!glimpse_of(context, pm.m, &symbols, &glimpse) ||
	    !TEST_REQUIRE(context, glimpse.image != NULL, "the image is not "
	    "known: flags 0x%x", glimpse.flags))
		goto out;
	same = symbol_file_entry(glimpse.image, true);
	other = symbol_file_entry(glimpse.image, false);
	if (!TEST_REQUIRE(context, same != NULL && other != NULL, "the table "
	    "lacks a symbol file of either build") ||
	    !TEST_REQUIRE(context, strcmp(other->release,
	    "CMSS 6.1, Paris 6.1 final") == 0, "the other build is %s",
	    other->release))
		goto out;

	symbols.known = same;
	if (!glimpse_of(context, pm.m, &symbols, &glimpse))
		goto out;
	TEST_CHECK(context, glimpse.flags == (CM2_GLIMPSE_IDENTIFIED |
	    CM2_GLIMPSE_KNOWN | CM2_GLIMPSE_NAMED) &&
	    glimpse.image->microcode.version == 6104 &&
	    strcmp(glimpse.model, "cm-2") == 0 &&
	    strcmp(glimpse.layout,
	    cm2_layout_name(glimpse.identity.layout)) == 0 &&
	    strcmp(glimpse.routine, pm.wait_routine->name) == 0, "the same "
	    "build: flags 0x%x, version %u, routine %s", glimpse.flags,
	    glimpse.image->microcode.version, glimpse.routine != NULL ?
	    glimpse.routine : "none");

	symbols.known = other;
	if (!glimpse_of(context, pm.m, &symbols, &glimpse))
		goto out;
	TEST_CHECK(context, (glimpse.flags & CM2_GLIMPSE_OTHER_BUILD) != 0 &&
	    (glimpse.flags & CM2_GLIMPSE_NAMED) != 0 &&
	    strcmp(glimpse.routine, pm.wait_routine->name) == 0, "another "
	    "build: flags 0x%x", glimpse.flags);
	(void)panel_encode_microcode(bytes, 1, 0, &glimpse);
	TEST_CHECK(context, (bytes[PANEL_HEADER_BYTES + 20] & 0x10u) != 0,
	    "the MICROCODE's flags lack bit 4");
out:
	paris_stop_machine(&pm);
}

/*
 * The macroinstruction tests run machine_scripts.h's dispatch loop,
 * whose routines stand at each code from MACRO_FIRST_CODE on.
 */
#define MACRO_FIRST_CODE	MACHINE_SCRIPT_MACRO_FIRST
#define MACRO_REQUEST		MACHINE_SCRIPT_REQUEST

/* Write a request for each of count codes from first on, then run. */
static void
issue_requests(test_context_t *context, cm2_machine_t *m, uint32_t first,
    uint32_t count)
{
	cm2_machine_run_t run;
	cm2_error_t error;

	for (uint32_t i = 0; i < count; i++)
		TEST_CHECK_STATUS(context, machine_drive_write(m,
		    MACHINE_DRIVE_FIFO, MACRO_REQUEST(first + i), &error),
		    CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_machine_run(m, 1000000, &run, &error),
	    CM2_OK, &error);
}

/*
 * Whether core 0 of m has started count macroinstructions and keeps
 * kept of them, the newest the codes from newest down; report the
 * difference under when.
 */
static void
check_macros(test_context_t *context, const cm2_machine_t *m,
    uint64_t count, uint32_t kept, uint32_t newest, const char *when)
{
	uint16_t codes[CM2_SEQ_MACROS_RECENT];
	uint64_t got_count;
	uint32_t got_kept;
	bool codes_match = true;

	cm2_machine_seq_macros(m, 0, &got_count, codes, &got_kept);
	for (uint32_t i = 0; i < got_kept && i < kept; i++)
		codes_match = codes_match && codes[i] == newest - i;
	TEST_CHECK(context, got_count == count && got_kept == kept &&
	    codes_match, "%s: %llu macroinstructions, %u kept, the newest "
	    "0x%x; expected %llu, %u and 0x%x", when,
	    (unsigned long long)got_count, got_kept, got_kept > 0 ?
	    codes[0] : 0, (unsigned long long)count, kept, newest);
}

/*
 * The macroinstructions of a store the test builds: each request the
 * dispatch loop takes through its marked call counts once, the codes
 * kept newest first, eight across a count of 20; the same loop with
 * the call unmarked counts nothing; and a core the machine lacks has
 * none. The cases that keep a slot from counting one by one, the
 * literal path, a trap, a 2910 that does not take the bus and a stop,
 * are test_seq_slot.c's.
 */
static void
test_macroinstructions(test_context_t *context)
{
	uint16_t codes[CM2_SEQ_MACROS_RECENT];
	seq_loops_program_t program;
	cm2_machine_run_t run;
	cm2_machine_t *m;
	cm2_error_t error;
	uint64_t count;
	uint32_t kept;

	machine_script_dispatch_loop(&program, true);
	if (!start(context, &m, &program, MICROCYCLES))
		return;
	TEST_CHECK_STATUS(context, cm2_machine_run(m, 100000, &run, &error),
	    CM2_OK, &error);
	check_macros(context, m, 0, 0, 0, "the loop waiting");
	issue_requests(context, m, MACRO_FIRST_CODE, 3);
	check_macros(context, m, 3, 3, MACRO_FIRST_CODE + 2, "three requests");
	issue_requests(context, m, MACRO_FIRST_CODE + 3, 17);
	check_macros(context, m, 20, CM2_SEQ_MACROS_RECENT,
	    MACRO_FIRST_CODE + 19, "twenty requests");
	TEST_CHECK(context, seq_read(context, m, "ififo-words", 0) == 20,
	    "the calls took %llu words", (unsigned long long)seq_read(context,
	    m, "ififo-words", 0));
	cm2_machine_seq_macros(m, CM2_ARRAY_MAX_SECTIONS, &count, codes,
	    &kept);
	TEST_CHECK(context, count == 0 && kept == 0 && codes[0] == 0,
	    "a core the machine lacks: %llu and %u", (unsigned long long)count,
	    kept);
	cm2_machine_destroy(m);

	machine_script_dispatch_loop(&program, false);
	if (!start(context, &m, &program, MICROCYCLES))
		return;
	issue_requests(context, m, MACRO_FIRST_CODE, 5);
	TEST_CHECK(context, seq_read(context, m, "ififo-words", 0) == 5,
	    "the unmarked calls took %llu words",
	    (unsigned long long)seq_read(context, m, "ififo-words", 0));
	check_macros(context, m, 0, 0, 0, "unmarked calls");
	cm2_machine_destroy(m);
}

/*
 * The feed's symbol file: a name for the routine at MACRO_FIRST_CODE + 1
 * alone, so the feed holds a named entry and coded ones.
 */
static const char feed_symbols[] =
    "(NAMED-CALL 0 65 0 0 65 65 0 0 65 65)\n";

/*
 * The glimpse's feed, and identification emptying the ring: after 20
 * requests the feed holds the eight newest, named from the symbol file
 * where it names the code and coded elsewhere, and without the file all
 * coded; a store written while halted keeps the ring until the next slot
 * identifies it, which empties the ring and keeps the count; the
 * requests after it are the only ones the feed then holds.
 */
static void
test_glimpse_feed(test_context_t *context)
{
	const cm2_inspect_symbols_t none = { .symbols = NULL };
	cm2_inspect_symbols_t named = { .symbols = NULL };
	cm2_microcode_glimpse_t glimpse;
	cm2_symbols_t *parsed = NULL;
	seq_loops_program_t program;
	cm2_microword_t raw;
	cm2_machine_run_t run;
	cm2_machine_t *m = NULL;
	cm2_error_t error;
	bool coded = true;

	if (!TEST_REQUIRE_STATUS(context, cm2_symbols_parse((const uint8_t *)
	    feed_symbols, sizeof(feed_symbols) - 1, &parsed, &error),
	    CM2_OK, &error))
		return;
	named.symbols = parsed;
	machine_script_dispatch_loop(&program, true);
	if (!start(context, &m, &program, MICROCYCLES))
		goto out;
	issue_requests(context, m, MACRO_FIRST_CODE, 20);

	/* Twenty requests: the eight newest, codes 0x53 down to 0x4c. */
	if (glimpse_of(context, m, &none, &glimpse)) {
		for (uint32_t i = 0; i < glimpse.feed; i++)
			coded = coded && glimpse.entry[i].name == NULL &&
			    glimpse.entry[i].code == MACRO_FIRST_CODE + 19 - i;
		TEST_CHECK(context, glimpse.macros == 20 &&
		    glimpse.feed == CM2_SEQ_MACROS_RECENT && coded,
		    "without a file: %llu macroinstructions, a feed of %u",
		    (unsigned long long)glimpse.macros, glimpse.feed);
	}

	/* Written while halted: the ring stays until identification. */
	seq_loops_word(&raw, (const seq_field_value_t[]){ SEQ_LOOPS_JUMP(0),
	    FIELD(WCS_SP_1, 1) }, 2);
	TEST_CHECK_STATUS(context, machine_drive_halt(
	    machine_drive_native_write, m, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, machine_drive_write(m, MACHINE_DRIVE_UCCSA,
	    2, &error), CM2_OK, &error);
	for (size_t k = 0; k < CM2_NITEMS(raw.word); k++)
		TEST_CHECK_STATUS(context, machine_drive_write(m,
		    MACHINE_DRIVE_UCCSD, raw.word[k], &error), CM2_OK, &error);
	if (glimpse_of(context, m, &named, &glimpse))
		TEST_CHECK(context, (glimpse.flags &
		    CM2_GLIMPSE_IDENTIFIED) == 0 && glimpse.macros == 20 &&
		    glimpse.feed == CM2_SEQ_MACROS_RECENT, "a written store: "
		    "flags 0x%x, a feed of %u", glimpse.flags, glimpse.feed);

	/* Identified at the next slot: the count goes on, the ring empties. */
	TEST_CHECK_STATUS(context, machine_drive_start(
	    machine_drive_native_write, m, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_machine_run(m, 100000, &run, &error),
	    CM2_OK, &error);
	if (glimpse_of(context, m, &named, &glimpse))
		TEST_CHECK(context, (glimpse.flags &
		    CM2_GLIMPSE_IDENTIFIED) != 0 && glimpse.macros == 20 &&
		    glimpse.feed == 0, "identified again: flags 0x%x, %llu "
		    "macroinstructions, a feed of %u", glimpse.flags,
		    (unsigned long long)glimpse.macros, glimpse.feed);

	/* The calls since: the newest coded, the one before it named. */
	issue_requests(context, m, MACRO_FIRST_CODE + 1, 2);
	if (glimpse_of(context, m, &named, &glimpse))
		TEST_CHECK(context, glimpse.macros == 22 && glimpse.feed == 2 &&
		    glimpse.entry[0].name == NULL &&
		    glimpse.entry[0].code == MACRO_FIRST_CODE + 2 &&
		    glimpse.entry[1].name != NULL &&
		    strcmp(glimpse.entry[1].name, "NAMED-CALL") == 0 &&
		    glimpse.entry[1].code == 0 &&
		    glimpse.entry[2].name == NULL &&
		    glimpse.entry[2].code == 0, "the calls since: %llu "
		    "macroinstructions, a feed of %u", (unsigned long long)
		    glimpse.macros, glimpse.feed);
out:
	cm2_machine_destroy(m);
	cm2_symbols_free(parsed);
}

/* Words the copy loop is given, fewer than the 512 a FIFO holds. */
#define LOOP_WORDS		100
/* Modeled time to start the loop, and to copy every word. */
#define LOOP_START_NS		UINT64_C(20000)
#define LOOP_COPY_NS		UINT64_C(200000)

/* The i-th word pushed: distinct, with bits set across the word. */
static uint32_t
loop_word(uint32_t i)
{
	return (0x9e3779b9u * (i + 1));
}

/*
 * Check that the gang of every core is in step and in lockstep: every
 * core runs at core 0's micro-address, and the sequencer's own in-step
 * comparison of the committed route's groups, their FIFO lines and
 * pending output words, finds no difference.
 */
static void
check_gang_in_step(test_context_t *context, cm2_machine_t *m,
    uint32_t sequencers, const char *when)
{
	seq_environment_t environment;
	cm2_seq_skew_t skew;
	uint64_t address;

	address = machine_inspect_register(context, m, 0, "micro-address", 0);
	for (uint32_t x = 0; x < sequencers; x++) {
		uint64_t run_state = machine_inspect_register(context, m, x,
		    "run-state", 0);
		uint64_t at = machine_inspect_register(context, m, x,
		    "micro-address", 0);

		TEST_CHECK(context, run_state == CM2_SEQ_RUN_RUNNING &&
		    at == address, "%s: core %u is not running at core 0's "
		    "micro-address %llu", when, x,
		    (unsigned long long)address);
	}
	machine_slot_environment(m, &environment);
	bzero(&skew, sizeof(skew));
	TEST_CHECK(context, cm2_seq_route_in_step(machine_seq(m),
	    &environment.route, &skew), "%s: sequencer %u differs from %u in "
	    "%s", when, skew.other, skew.first,
	    skew.line != NULL ? skew.line : "?");
}

/* Every core's FIFO counts. */
static void
check_fifo_counts(test_context_t *context, cm2_machine_t *m,
    uint32_t sequencers, uint64_t input, uint64_t output, const char *when)
{
	for (uint32_t x = 0; x < sequencers; x++) {
		uint64_t held_input = machine_inspect_register(context, m, x,
		    "ififo-count", 0);
		uint64_t held_output = machine_inspect_register(context, m, x,
		    "ofifo-count", 0);

		TEST_CHECK(context, held_input == input &&
		    held_output == output, "%s: core %u holds %llu input and "
		    "%llu output words, expected %llu and %llu", when, x,
		    (unsigned long long)held_input,
		    (unsigned long long)held_output,
		    (unsigned long long)input, (unsigned long long)output);
	}
}

/*
 * The recorded run of test_gang_copy_loop_replays() on a 65,536/4
 * machine *m built here, its recording written to fd, which passes to
 * the machine's funnel at the call whatever happens; true when it ran to
 * its end, which the run's own END closes. *m is the caller's to
 * destroy whether it returns true or false; it is NULL when the machine
 * was not built.
 */
static bool
run_recorded_copy_loop(test_context_t *context, int fd, cm2_machine_t **m)
{
	uint32_t sequencers = partition_64k.sequencers;
	machine_drive_write_t *write = machine_drive_funnel_write;
	cm2_machine_params_t params;
	seq_loops_program_t program;
	fe_funnel_t *funnel;
	cm2_config_t config;
	cm2_error_t error;
	fe_reply_t reply;
	uint32_t word;

	machine_drive_partition_config(&config, &partition_64k);
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	if (!TEST_REQUIRE_STATUS(context, machine_drive_create_recorded(
	    &config, &params, fd, m, &funnel, &error), CM2_OK, &error))
		return (false);

	machine_script_copy_loop(&program);
	if (!TEST_REQUIRE_STATUS(context, machine_drive_bring_up(write, funnel,
	    &program, &error), CM2_OK, &error))
		return (false);
	(void)fe_yield(funnel, fe_last_completion(funnel) + LOOP_START_NS,
	    false, false, &reply);
	check_joined_route(context, *m, sequencers);
	check_gang_in_step(context, *m, sequencers, "the loop's start");

	for (uint32_t i = 0; i < LOOP_WORDS; i++) {
		if (!TEST_REQUIRE_STATUS(context, write(funnel,
		    MACHINE_DRIVE_FIFO, loop_word(i), &error), CM2_OK, &error))
			return (false);
	}
	(void)fe_yield(funnel, fe_last_completion(funnel) + LOOP_COPY_NS,
	    false, false, &reply);
	check_gang_in_step(context, *m, sequencers, "the copies");
	check_fifo_counts(context, *m, sequencers, 0, LOOP_WORDS,
	    "after the copies");
	machine_inspect_output_words(context, *m, LOOP_WORDS, loop_word,
	    "after the copies");

	for (uint32_t i = 0; i < LOOP_WORDS; i++) {
		if (!TEST_REQUIRE_STATUS(context, machine_drive_funnel_read(
		    funnel, MACHINE_DRIVE_FIFO, &word, &error), CM2_OK, &error))
			return (false);
		TEST_CHECK(context, word == loop_word(i), "word %u came back "
		    "as 0x%08x", i, word);
	}
	check_gang_in_step(context, *m, sequencers, "the pops");
	check_fifo_counts(context, *m, sequencers, 0, 0, "after the pops");

	if (!TEST_REQUIRE(context, fe_ended(funnel) == NULL, "the run ended"))
		return (false);
	fe_end(funnel, FE_END_EXIT, fe_last_completion(funnel));
	return (true);
}

/*
 * The copy loop of IF-TO-OF-FOREVER on the gang of four, driven through
 * host 0's write group on a recorded stream of the native API's shape:
 * one download fills every store, every pushed word reaches every core,
 * each core copies each word to its own output FIFO, and each host pop,
 * which acts on the whole group (nexus-gang-read), returns the words in
 * order and unchanged. Every member holds the same words, which the test
 * reads from each member's output FIFO before the pops, so the answer
 * does not depend on which member the Nexus selects. The gang stays in
 * step throughout and no stop occurs. The recording then replays on a
 * fresh machine, every reply matching, to the same state digest.
 */
static void
test_gang_copy_loop_replays(test_context_t *context)
{
	cm2_machine_t *m = NULL, *replayed = NULL;
	cm2_machine_params_t params;
	fe_divergence_t divergence;
	char path[PATH_MAX];
	cm2_config_t config;
	cm2_error_t error;
	int fd;

	if (!test_write_temp_file(context, "", 0, path))
		return;
	fd = open(path, O_WRONLY | O_TRUNC);
	if (!TEST_REQUIRE(context, fd >= 0, "the recording does not open") ||
	    !run_recorded_copy_loop(context, fd, &m))
		goto out;

	machine_drive_partition_config(&config, &partition_64k);
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	if (!TEST_REQUIRE_STATUS(context, machine_drive_replay(path, &config,
	    &params, &replayed, &divergence, &error), CM2_OK, &error))
		goto out;
	machine_inspect_same_digest(context, m, replayed, "replayed");
out:
	cm2_machine_destroy(replayed);
	cm2_machine_destroy(m);
	(void)unlink(path);
}

/*
 * A recording that does not open replays nothing: CM2_ERR_IO with the
 * failure FE_REPLAY_IO, and *m NULL, whatever it held before, with no
 * machine built for it.
 */
static void
test_replay_unopened(test_context_t *context)
{
	cm2_machine_t *before = NULL, *m;
	cm2_machine_params_t params;
	fe_divergence_t divergence;
	char path[PATH_MAX];
	cm2_config_t config;
	cm2_error_t error = { 0 };

	if (!test_write_temp_file(context, "", 0, path) ||
	    !TEST_REQUIRE(context, unlink(path) == 0, "the recording's path "
	    "is not freed"))
		return;
	if (!create(context, &before, MICROCYCLES))
		return;
	m = before;
	machine_drive_config(&config);
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	TEST_CHECK_STATUS(context, machine_drive_replay(path, &config,
	    &params, &m, &divergence, &error), CM2_ERR_IO, &error);
	TEST_CHECK(context, divergence.failure == FE_REPLAY_IO, "the failure "
	    "is %d, not FE_REPLAY_IO", (int)divergence.failure);
	TEST_CHECK(context, m == NULL, "a replay that did not open left a "
	    "machine");
	if (m != before)
		cm2_machine_destroy(m);
	cm2_machine_destroy(before);
}

/* The partition of 16,384 processors on two sequencers. */
static const cm2_partition_t partition_16k_2 = { 16384, 2 };

/*
 * Push count words of 0xcafe0000 + n to the output FIFO from address 0
 * of core's store, then spin at address count.
 */
static void
put_pushes(seq_loops_program_t *program, uint32_t core, uint16_t count)
{
	for (uint16_t n = 0; n < count; n++)
		PUT(program, core, n,
		    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
		    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32),
		    FIELD(LIT, 0xcafe0000u + n),
		    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
		    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_OFIFO));
	PUT(program, core, count, SEQ_LOOPS_JUMP(count));
}

/*
 * A 16,384/2 machine split into two groups of one whose output FIFOs
 * differ: core 0 pushes one word and core 1 three, each started alone
 * (machine_drive_bring_up_apart()), so core 0 ends in host 0's write
 * group and core 1 parked and no group ever holds cores out of step;
 * then run for 20 us. False, with *m destroyed and
 * NULL, if the machine could not be brought there.
 */
static bool
split_partition(test_context_t *context, cm2_machine_t **m)
{
	seq_loops_program_t program;
	cm2_machine_run_t run;
	cm2_error_t error;

	bzero(&program, sizeof(program));
	put_pushes(&program, 0, 1);
	put_pushes(&program, 1, 3);
	if (!create_partition(context, &partition_16k_2, m))
		return (false);

	if (!TEST_REQUIRE_STATUS(context, machine_drive_bring_up_apart(
	    machine_drive_native_write, *m, partition_16k_2.sequencers,
	    &program, &error), CM2_OK, &error))
		goto fail;
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_run(*m, 20000, &run,
	    &error), CM2_OK, &error))
		goto fail;
	if (!TEST_REQUIRE(context, run == CM2_MACHINE_REACHED, "the split "
	    "partition stopped"))
		goto fail;
	return (true);

fail:
	cm2_machine_destroy(*m);
	*m = NULL;
	return (false);
}

/* The split partition's state: its route and each core's FIFO counts. */
static void
check_split(test_context_t *context, const cm2_machine_t *m,
    const char *which)
{
	cm2_machine_route_t route;

	cm2_machine_route(m, &route);
	TEST_CHECK(context, route.write_group[0] == 0x1 &&
	    route.group[0] == 0x1 && route.group[1] == 0x2, "%s: host 0's "
	    "write group %x, groups %x %x", which, route.write_group[0],
	    route.group[0], route.group[1]);
	for (uint32_t x = 0; x < partition_16k_2.sequencers; x++) {
		uint64_t output = machine_inspect_register(context, m, x,
		    "ofifo-count", 0);
		uint64_t run_state = machine_inspect_register(context, m, x,
		    "run-state", 0);

		TEST_CHECK(context, output == 2 * x + 1 &&
		    run_state == CM2_SEQ_RUN_RUNNING, "%s: core %u holds %llu "
		    "output words in run state %llu, expected %u running",
		    which, x, (unsigned long long)output,
		    (unsigned long long)run_state, 2 * x + 1);
	}
}

/*
 * A machine of two sequencers in two groups saves and restores: the
 * restore reports the save's digest, the restored machine equals the
 * saved one in everything a snapshot holds (machine_saved_differs()),
 * route and FIFO counts included, and in its state digest, and the two
 * run on to the same time and addresses. The comparison reads every row
 * of memory, seconds of host time, so the case runs under every fast
 * path and none only.
 */
static void
test_split_snapshot_round_trip(test_context_t *context)
{
	cm2_sha256_digest_t saved_digest, restored_digest;
	cm2_machine_restore_params_t restore;
	cm2_machine_t *m = NULL, *r = NULL;
	cm2_machine_params_t params;
	cm2_machine_run_t run;
	char path[PATH_MAX];
	cm2_error_t error;
	const char *root;
	int fd;

	if (!cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default()) &&
	    !cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_none()))
		return;
	if (!test_write_temp_file(context, "", 0, path))
		return;
	if (!split_partition(context, &m))
		goto out;
	check_split(context, m, "before the save");

	fd = open(path, O_WRONLY | O_TRUNC);
	if (!TEST_REQUIRE(context, fd >= 0, "the snapshot does not open"))
		goto out;
	TEST_CHECK_STATUS(context, cm2_machine_save(m, fd, &saved_digest,
	    &error), CM2_OK, &error);
	(void)close(fd);

	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	bzero(&restore, sizeof(restore));
	restore.limits = params.limits;
	restore.fastpaths = params.fastpaths;
	fd = open(path, O_RDONLY);
	if (!TEST_REQUIRE(context, fd >= 0, "the snapshot does not reopen"))
		goto out;
	TEST_CHECK_STATUS(context, cm2_machine_restore(fd, NULL, &restore, &r,
	    &restored_digest, &error), CM2_OK, &error);
	(void)close(fd);
	if (r == NULL)
		goto out;
	TEST_CHECK(context, bcmp(&saved_digest, &restored_digest,
	    sizeof(saved_digest)) == 0, "the restore read another snapshot");
	check_split(context, r, "after the restore");
	TEST_CHECK_STATUS(context, machine_saved_differs(m, r, &root, &error),
	    CM2_OK, &error);
	TEST_CHECK(context, root == NULL, "the restored machine differs in "
	    "%s", root);
	machine_inspect_same_digest(context, m, r, "restored");

	/*
	 * The restore marks every control store dirty, a transient flag no
	 * snapshot holds, where the saved machine's running cores have
	 * identified theirs: the machines differ in transient state alone,
	 * which the compared set, as the engine pairs take it, must see.
	 * Running on, the restored cores identify their stores too.
	 */
	TEST_CHECK_STATUS(context, machine_compared_differs(m, r, false, &root,
	    &error), CM2_OK, &error);
	TEST_CHECK(context, root != NULL && strcmp(root, "sequencer") == 0,
	    "the restored machine's dirty stores differ from the saved "
	    "machine's in %s, not in its sequencer", root != NULL ? root :
	    "no root");

	TEST_CHECK_STATUS(context, cm2_machine_run(m, 20000, &run, &error),
	    CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_machine_run(r, 20000, &run, &error),
	    CM2_OK, &error);
	check_split(context, r, "after running on");
	TEST_CHECK_STATUS(context, machine_compared_differs(m, r, false, &root,
	    &error), CM2_OK, &error);
	TEST_CHECK(context, root == NULL, "after running on, the restored "
	    "machine differs in its %s root", root);
	TEST_CHECK(context, cm2_machine_now_ns(m) == cm2_machine_now_ns(r),
	    "the saved machine ran to %llu ns, the restored one to %llu ns",
	    (unsigned long long)cm2_machine_now_ns(m),
	    (unsigned long long)cm2_machine_now_ns(r));
	for (uint32_t x = 0; x < partition_16k_2.sequencers; x++) {
		uint64_t saved_at = machine_inspect_register(context, m, x,
		    "micro-address", 0);
		uint64_t restored_at = machine_inspect_register(context, r, x,
		    "micro-address", 0);

		TEST_CHECK(context, restored_at == saved_at, "after running "
		    "on, core %u stands at %llu in the restored machine, %llu "
		    "in the saved one", x, (unsigned long long)restored_at,
		    (unsigned long long)saved_at);
	}
out:
	cm2_machine_destroy(r);
	cm2_machine_destroy(m);
	(void)unlink(path);
}

/*
 * An R0 write that would join cores whose output FIFOs differ stops the
 * run with gang-skew before it commits, naming the line that differs,
 * and R0 keeps its value, so the route is still the split one.
 */
static void
test_join_out_of_step_stops(test_context_t *context)
{
	cm2_machine_reply_t reply;
	cm2_machine_route_t route;
	cm2_machine_stop_t stop;
	cm2_machine_t *m;
	cm2_error_t error;

	if (!split_partition(context, &m))
		return;
	TEST_CHECK_STATUS(context, cm2_machine_write(m, 0, MACHINE_DRIVE_R0,
	    machine_drive_r0_parked(0), &reply, &error), CM2_OK, &error);
	TEST_CHECK(context, reply.run == CM2_MACHINE_STOPPED, "the joining "
	    "write left the run going");
	if (TEST_REQUIRE_STATUS(context, cm2_machine_stop(m, &stop, &error),
	    CM2_OK, &error))
		TEST_CHECK(context, stop.source == CM2_STOP_SEQUENCER &&
		    stop.reason == CM2_SEQ_STOP_GANG_SKEW &&
		    strstr(stop.explanation.message, "ofifo_words") != NULL,
		    "the stop 0x%08x: %s", cm2_machine_stop_code(&stop),
		    stop.explanation.message);
	cm2_machine_route(m, &route);
	TEST_CHECK(context, route.write_group[0] == 0x1 &&
	    route.group[1] == 0x2, "the refused write regrouped: host 0's "
	    "write group %x", route.write_group[0]);
	cm2_machine_destroy(m);
}

/*
 * The quarter tag and the placement share one value: on the machine of
 * every partition, built through the machine's creation path, the tag
 * seq_quarter_tag() forms from the sequencers' section shift names, for
 * every chip-select value, the section in which selected_chip() finds
 * the chip or board, wherever a section of the machine's array does.
 */
static void
test_quarter_tags(test_context_t *context)
{
	for (size_t p = 0; p < CM2_NITEMS(topologies); p++) {
		const topology_t *topology = &topologies[p];
		uint32_t sequencers = topology->partition.sequencers;
		const cm2_array_params_t *params;
		array_selection_t selection;
		seq_memories_view_t memories;
		uint32_t mismatches = 0;
		cm2_array_view_t view;
		cm2_machine_t *m;
		cm2_error_t error;
		uint8_t tag;

		if (!create_partition(context, &topology->partition, &m))
			continue;
		seq_memories_view(machine_seq(m), 0, &memories);
		TEST_CHECK(context, UINT32_C(1) << memories.section_shift ==
		    topology->section_chips, "%u/%u: the sequencers take "
		    "sections of 2^%u chips, the array places %u",
		    topology->partition.processors, sequencers,
		    (unsigned int)memories.section_shift,
		    topology->section_chips);
		if (!TEST_REQUIRE_STATUS(context, machine_array_view(m, &view,
		    &error), CM2_OK, &error)) {
			cm2_machine_destroy(m);
			continue;
		}
		params = cm2_array_parameters(view.array);
		for (uint32_t cs = 0; cs < 8192; cs++) {
			tag = seq_quarter_tag((uint16_t)cs,
			    memories.section_shift);
			for (uint32_t x = 0; x < sequencers; x++) {
				selection = selected_chip(params, x,
				    (uint16_t)cs);
				if (selection.kind != ARRAY_SELECT_NONE &&
				    tag != x)
					mismatches++;
			}
		}
		TEST_CHECK(context, mismatches == 0, "%u/%u: %u chip selects "
		    "are tagged with a section that does not hold their chip "
		    "or board", topology->partition.processors, sequencers,
		    mismatches);
		cm2_machine_destroy(m);
	}
}

/*
 * Cold boot's chip probe (manual 16.4, step 5; research survey 52,
 * findings 11 and 12): with the chip-select register naming a board's
 * first chip, write 0x88 to the temporary bit and read it back. In a
 * gang every member executes the probe, but only the section that holds
 * the chip answers; the others read their undriven buses as ones.
 */
#define PROBE_TEMPORARY_BIT	393	/* CT0 (manual 16.4) */
#define PROBE_VALUE		0x88u
#define PROBE_UNDRIVEN		0xffffu
#define PROBE_BOARDS		128	/* the search's last value is 0x1000 */
#define PROBE_BOARD_CHIPS	32
#define PROBE_SECTION_CHIPS	1024	/* a 65,536/4 machine's */
/*
 * Board 0's status register, chip select 0x1000, on 64K bits per
 * processor: the memory-part code 1 in bits 14:12 (manual 5.8).
 */
#define PROBE_BOARD_STATUS	0x1000u
/* Modeled time a probe is given to answer: about 15 words. */
#define PROBE_RUN_NS		UINT64_C(20000)
/* Host 0's read port, R0 bits 14:12: sequencer 0, direct (manual 3.3). */
#define PROBE_R0_DIRECT_0	(UINT32_C(4) << 12)

/* Where the probe routine's words stand. */
enum {
	PROBE_SET_ADDRESS,	/* MADDR <- the temporary bit, once */
	PROBE_WAIT,		/* wait for the holding register */
	PROBE_SELECT,		/* chip select <- the word */
	PROBE_LOADI,		/* A <- 0x88; COND on the selected chip */
	PROBE_STORE,		/* write it into the selected chip */
	PROBE_READ,		/* read the selected chip or register */
	PROBE_SPACER,		/* the read data reaches RDATA */
	PROBE_PUSH		/* RDATA to the output FIFO; to the wait */
};

/*
 * The probe routine, in every core's store: each word the host pushes is
 * a chip-select value. The core writes 0x88 at the temporary bit of the
 * chip it names, reads the chip back and pushes what its own section
 * returned; at 0x1000 the write reaches board 0's status register, which
 * it leaves unchanged (reading board-status-loadi), and the read returns
 * that register. The write is a LOADI of INSTR,
 * formed from FLAG and ALU-SF, and a STORE with FLAGW 7; the read data
 * is sampled two words after the READ.
 */
static void
put_probe(seq_loops_program_t *program)
{
	PUT(program, 0, PROBE_SET_ADDRESS,
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_20),
	    FIELD(LIT_20_SF, PROBE_TEMPORARY_BIT),
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_DZ),
	    FIELD(DP_ALU, MICROWORD_DP_ALU_ADD),
	    FIELD(LD_MADDR, MICROWORD_LD_MADDR_MADDR));
	PUT(program, 0, PROBE_WAIT,
	    SEQ_LOOPS_BRANCH(MICROWORD_BR_CNTL_IFOR, 1, PROBE_WAIT));
	PUT(program, 0, PROBE_SELECT,
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_IFIFO),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_CHIP_SEL),
	    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_POP_IFIFO));
	PUT(program, 0, PROBE_LOADI,
	    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADI),
	    FIELD(FLAG, PROBE_VALUE & 0xfu),
	    FIELD(ALU_SF, PROBE_VALUE >> 4));
	PUT(program, 0, PROBE_STORE,
	    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_STORE), FIELD(FLAG, 7),
	    FIELD(WE_CNTL, MICROWORD_WE_CNTL_HI_LO),
	    FIELD(CLK_CNTL, MICROWORD_CLK_CNTL_7_TICK));
	PUT(program, 0, PROBE_READ,
	    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_READ),
	    FIELD(CLK_CNTL, MICROWORD_CLK_CNTL_14_TICK));
	PUT(program, 0, PROBE_SPACER, FIELD(SEQ_I, MICROWORD_SEQ_I_CONT));
	PUT(program, 0, PROBE_PUSH,
	    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_RDATA),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_OFIFO),
	    SEQ_LOOPS_JUMP(PROBE_WAIT));
}

/*
 * One probe through the native API: push chip_select to the gang, let
 * it run, and pop host 0's answer into *answer. False, with the failure
 * reported, when an access fails or the run stops.
 */
static bool
probe_chip(test_context_t *context, cm2_machine_t *m, uint32_t chip_select,
    uint32_t *answer)
{
	cm2_machine_reply_t reply;
	cm2_machine_run_t run;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, machine_drive_write(m,
	    MACHINE_DRIVE_FIFO, chip_select, &error), CM2_OK, &error))
		return (false);
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_run(m, PROBE_RUN_NS,
	    &run, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE(context, run == CM2_MACHINE_REACHED, "the probe of "
	    "0x%x stopped the run", chip_select))
		return (false);
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_read(m, 0,
	    MACHINE_DRIVE_FIFO, &reply, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE(context, reply.bus == CM2_MACHINE_BUS_OK &&
	    reply.run != CM2_MACHINE_STOPPED, "the pop after the probe of "
	    "0x%x: bus %u", chip_select, reply.bus))
		return (false);
	*answer = reply.value;
	return (true);
}

/*
 * Probe each board b's first chip, chip select 32b, for b = 0 to 128,
 * the last value 0x1000, board 0's status register, and count the
 * answers that differ from expected[b]; *first_wrong is the first such
 * b, or PROBE_BOARDS + 1. False when a probe fails.
 */
static bool
probe_boards(test_context_t *context, cm2_machine_t *m,
    const uint32_t expected[PROBE_BOARDS + 1], uint32_t *wrong,
    uint32_t *first_wrong, uint32_t *first_answer)
{
	uint32_t answer;

	*wrong = 0;
	*first_wrong = PROBE_BOARDS + 1;
	*first_answer = 0;
	for (uint32_t b = 0; b <= PROBE_BOARDS; b++) {
		if (!probe_chip(context, m, b * PROBE_BOARD_CHIPS, &answer))
			return (false);
		if (answer == expected[b])
			continue;
		if ((*wrong)++ == 0) {
			*first_wrong = b;
			*first_answer = answer;
		}
	}
	return (true);
}

/*
 * The gang probe on the 65,536-processor machine of four ganged
 * sequencers. Read without the direct bit, each probe answers from the
 * member whose section holds the chip, by the quarter tag of its word
 * (reading nexus-read-arbitration): 0x88
 * from boards 0 to 127, which sizes the gang as 4,096 chips, and at
 * 0x1000 board 0's status register, from core 0, which ends the search.
 * The same reads with the direct bit naming sequencer 0, the answer a
 * lowest-member rule would give, return 0x88 only below chip 1,024 and
 * the undriven bus above it, which would size the gang as 16,384
 * processors (research survey 52, finding 12).
 */
static void
test_gang_probe(test_context_t *context)
{
	uint32_t holder[PROBE_BOARDS + 1], lowest[PROBE_BOARDS + 1];
	uint32_t section_boards = PROBE_SECTION_CHIPS / PROBE_BOARD_CHIPS;
	uint32_t wrong, first_wrong, first_answer;
	cm2_inference_record_t record;
	seq_loops_program_t program;
	cm2_machine_t *m;
	cm2_error_t error;

	for (uint32_t b = 0; b < PROBE_BOARDS; b++) {
		holder[b] = PROBE_VALUE;
		lowest[b] = b < section_boards ? PROBE_VALUE : PROBE_UNDRIVEN;
	}
	holder[PROBE_BOARDS] = PROBE_BOARD_STATUS;
	lowest[PROBE_BOARDS] = PROBE_BOARD_STATUS;

	bzero(&program, sizeof(program));
	put_probe(&program);
	if (!create_partition(context, &partition_64k, &m))
		return;
	if (!TEST_REQUIRE_STATUS(context, machine_drive_load(m, &program,
	    &error), CM2_OK, &error))
		goto out;

	if (!probe_boards(context, m, holder, &wrong, &first_wrong,
	    &first_answer))
		goto out;
	TEST_CHECK(context, wrong == 0, "without the direct bit, %u of 129 "
	    "probes answer otherwise than the holder's section, the first "
	    "at board %u with 0x%x", wrong, first_wrong, first_answer);
	if (TEST_REQUIRE_STATUS(context, machine_inferences(m, &record,
	    &error), CM2_OK, &error))
		TEST_CHECK(context, cm2_inference_exercised(&record,
		    CM2_INFERENCE_NEXUS_READ_ARBITRATION, NULL), "reads whose "
		    "members' replies differ do not record "
		    "nexus-read-arbitration");

	if (!TEST_REQUIRE_STATUS(context, machine_drive_write(m,
	    MACHINE_DRIVE_R0, PROBE_R0_DIRECT_0, &error), CM2_OK, &error))
		goto out;
	if (!probe_boards(context, m, lowest, &wrong, &first_wrong,
	    &first_answer))
		goto out;
	TEST_CHECK(context, wrong == 0, "with the direct bit naming "
	    "sequencer 0, %u of 129 probes answer otherwise than its "
	    "section, the first at board %u with 0x%x", wrong, first_wrong,
	    first_answer);
out:
	cm2_machine_destroy(m);
}

/* Host 0's read port, R0 bits 14:12: sequencer 1 without the direct bit. */
#define R0_READ_FIELD_1		(UINT32_C(1) << 12)

/*
 * Whether host 0's UCSR1 read under R0 value r0 records
 * nexus-signal-path on a fresh machine of partition, its HBUS enabled.
 */
static bool
ucsr1_read_records_signal_path(test_context_t *context,
    const cm2_partition_t *partition, uint32_t r0, bool *recorded)
{
	cm2_inference_record_t record;
	cm2_machine_reply_t reply;
	cm2_machine_t *m;
	cm2_error_t error;
	bool ok = false;

	if (!create_partition(context, partition, &m))
		return (false);
	if (!TEST_REQUIRE_STATUS(context, machine_drive_write(m,
	    MACHINE_DRIVE_CSR, MACHINE_DRIVE_CSR_SETUP, &error), CM2_OK,
	    &error))
		goto out;
	if (!TEST_REQUIRE_STATUS(context, machine_drive_write(m,
	    MACHINE_DRIVE_R0, r0, &error), CM2_OK, &error))
		goto out;
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_read(m, 0,
	    MACHINE_DRIVE_UCSR1, &reply, &error), CM2_OK, &error))
		goto out;
	if (!TEST_REQUIRE(context, reply.bus == CM2_MACHINE_BUS_OK,
	    "the UCSR1 read under R0 0x%x: bus %u", r0, reply.bus))
		goto out;
	if (!TEST_REQUIRE_STATUS(context, machine_inferences(m, &record,
	    &error), CM2_OK, &error))
		goto out;
	*recorded = cm2_inference_exercised(&record,
	    CM2_INFERENCE_NEXUS_SIGNAL_PATH, NULL);
	ok = true;
out:
	cm2_machine_destroy(m);
	return (ok);
}

/*
 * Without the direct bit, the read port's sequencer field selects
 * nothing: the read answers from the read source whatever the field
 * names (research survey 52, finding 14). A UCSR1 read whose field
 * names a sequencer other than the read source rests on that rule and
 * records nexus-signal-path, on one sequencer and on a gang of four; one
 * whose field names the read source records nothing.
 */
static void
test_read_field_selects_nothing(test_context_t *context)
{
	static const cm2_partition_t partitions[] = {
		{ 8192, 1 }, { 65536, 4 },
	};
	bool recorded;

	for (size_t i = 0; i < CM2_NITEMS(partitions); i++) {
		const cm2_partition_t *partition = &partitions[i];

		if (ucsr1_read_records_signal_path(context, partition, 0,
		    &recorded))
			TEST_CHECK(context, !recorded, "%u/%u: a field naming "
			    "the read source records nexus-signal-path",
			    partition->processors, partition->sequencers);
		if (ucsr1_read_records_signal_path(context, partition,
		    R0_READ_FIELD_1, &recorded))
			TEST_CHECK(context, recorded, "%u/%u: a field naming "
			    "sequencer 1 does not record nexus-signal-path",
			    partition->processors, partition->sequencers);
	}
}

/* What one run of the recording test saw. */
typedef struct hstat_run {
	bool			 queued_before;	/* bundles, before the read */
	bool			 queued_after;	/* bundles, after it */
	cm2_inference_record_t	 record;	/* once observed */
	char			*trace;		/* the array's, the caller's */
	size_t			 trace_size;
} hstat_run_t;

/*
 * One run of the recording test: a text trace attached to the array, the
 * spinning core's bundles queued for 20 us, then a host read of HSTAT,
 * which records febi-hstat-errors through the array's recorder. The
 * trace's accept hook is left out: the trace is compared, not replayed.
 */
static bool
run_hstat_recording(test_context_t *context, cm2_fastpath_set_t fastpaths,
    hstat_run_t *out)
{
	cm2_array_text_trace_t trace;
	cm2_array_trace_sink_t sink;
	seq_loops_program_t program;
	cm2_machine_params_t params;
	cm2_machine_reply_t reply;
	cm2_machine_run_t run;
	cm2_config_t config;
	cm2_machine_t *m;
	cm2_error_t error;
	FILE *stream;
	bool ran;

	bzero(out, sizeof(*out));
	stream = open_memstream(&out->trace, &out->trace_size);
	if (!TEST_REQUIRE(context, stream != NULL, "no memory stream"))
		return (false);
	machine_drive_config(&config);
	machine_drive_params(&params, fastpaths, MICROCYCLES);
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_create(&config,
	    &params, &m, &error), CM2_OK, &error)) {
		(void)fclose(stream);
		return (false);
	}
	load_and_spin(&program, 7);
	ran = TEST_REQUIRE_STATUS(context, machine_drive_load(m, &program,
	    &error), CM2_OK, &error);
	cm2_array_text_trace(&trace, stream, false, 0, &sink);
	sink.accept = NULL;
	ran = ran && TEST_REQUIRE_STATUS(context, cm2_array_trace_attach(
	    machine_array(m), &sink, &error), CM2_OK, &error);
	ran = ran && TEST_REQUIRE_STATUS(context, cm2_machine_run(m, 20000,
	    &run, &error), CM2_OK, &error);
	if (ran) {
		out->queued_before = cm2_array_has_queued(machine_array(m));
		ran = TEST_REQUIRE_STATUS(context, cm2_machine_read(m, 0,
		    MACHINE_DRIVE_HSTAT, &reply, &error), CM2_OK, &error);
	}
	if (ran) {
		out->queued_after = cm2_array_has_queued(machine_array(m));
		ran = TEST_REQUIRE_STATUS(context, machine_inferences(m,
		    &out->record, &error), CM2_OK, &error);
	}
	ran = ran && TEST_REQUIRE_STATUS(context, cm2_array_trace_detach(
	    machine_array(m), &error), CM2_OK, &error);
	cm2_machine_destroy(m);
	(void)fclose(stream);
	return (ran);
}

/*
 * The FEBI's recording of a host access, an HSTAT read, which records
 * febi-hstat-errors, while the run-ahead queue holds the spinning core's
 * bundles: the recording drains the queue first, which
 * cm2_array_has_queued() shows right after the read, so the record, first
 * cycles included, and the array's trace, byte for byte, are the ones a
 * lockstep machine gives. The bundles queue only with seq-run-ahead on
 * and seq-idle-skip off, which would execute the spin's idle periods as
 * it skips them, so the case removes idle skipping and runs where the set
 * holds run-ahead.
 */
static void
test_hstat_recording(test_context_t *context)
{
	cm2_fastpath_set_t ahead = cm2_fastpath_set_without(
	    context->fastpaths, CM2_FASTPATH_SEQ_IDLE_SKIP);
	cm2_fastpath_set_t lockstep = cm2_fastpath_set_without(ahead,
	    CM2_FASTPATH_SEQ_RUN_AHEAD);
	hstat_run_t runs[2];
	uint64_t cycle;

	if (!cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_SEQ_RUN_AHEAD))
		return;
	bzero(runs, sizeof(runs));
	if (run_hstat_recording(context, ahead, &runs[0]) &&
	    run_hstat_recording(context, lockstep, &runs[1])) {
		TEST_CHECK(context, runs[0].queued_before &&
		    !runs[0].queued_after, "bundles queued before the read %d, "
		    "after it %d", (int)runs[0].queued_before,
		    (int)runs[0].queued_after);
		TEST_CHECK(context, !runs[1].queued_before &&
		    !runs[1].queued_after, "the lockstep machine held bundles "
		    "queued");
		TEST_CHECK(context, cm2_inference_exercised(&runs[0].record,
		    CM2_INFERENCE_FEBI_HSTAT_ERRORS, &cycle) && memcmp(
		    &runs[0].record, &runs[1].record, sizeof(runs[0].record)) ==
		    0, "the record differs from lockstep's or lacks "
		    "febi-hstat-errors");
		TEST_CHECK(context, runs[0].trace != NULL &&
		    runs[1].trace != NULL && strcmp(runs[0].trace,
		    runs[1].trace) == 0, "the array's trace differs from "
		    "lockstep's");
	}
	free(runs[0].trace);
	free(runs[1].trace);
}

static const test_case_t cases[] = {
	TEST_CASE(test_create_refusals),
	TEST_CASE(test_fpu_machines),
	TEST_CASE(test_fresh_machine),
	TEST_CASE(test_native_refusals),
	TEST_CASE(test_load_and_run),
	TEST_CASE(test_sequencer_stop),
	TEST_CASE(test_step_stop_agrees_with_end),
	TEST_CASE(test_stop_time_precedes_end),
	TEST_CASE(test_recording_failure_is_the_stop),
	TEST_CASE(test_budget_stop),
	TEST_CASE(test_array_stop),
	TEST_CASE(test_febi_stop),
	TEST_CASE(test_funnel_stop),
	TEST_CASE(test_run_time_bound),
	TEST_CASE(test_step),
	TEST_CASE(test_seq_read),
	TEST_CASE(test_output_word),
	TEST_CASE(test_issue),
	TEST_CASE(test_digest_and_inferences),
	TEST_CASE(test_hstat_recording),
	TEST_CASE(test_partition_topology),
	TEST_CASE(test_route_follows_r0),
	TEST_CASE(test_running_in_frames),
	TEST_CASE(test_taken_frame_written_later),
	TEST_CASE(test_stats_catalogue),
	TEST_CASE(test_stats_sample),
	TEST_CASE(test_fifo_words),
	TEST_CASE(test_glimpse),
	TEST_CASE(test_glimpse_trap),
	TEST_CASE(test_glimpse_known_image),
	TEST_CASE(test_macroinstructions),
	TEST_CASE(test_glimpse_feed),
	TEST_CASE(test_gang_copy_loop_replays),
	TEST_CASE(test_replay_unopened),
	TEST_CASE(test_split_snapshot_round_trip),
	TEST_CASE(test_join_out_of_step_stops),
	TEST_CASE(test_quarter_tags),
	TEST_CASE(test_gang_probe),
	TEST_CASE(test_read_field_selects_nothing),
};

int
main(void)
{
	return (test_main("machine", cases, CM2_NITEMS(cases)));
}

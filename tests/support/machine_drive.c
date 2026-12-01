/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Machines for tests (see machine_drive.h).
 */

#include <fcntl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/budget.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/machine.h>
#include <cm2/sha256.h>
#include <cm2/timing.h>

#include "core/machine_impl.h"
#include "frontend/frontend.h"
#include "frontend/observer.h"
#include "support/machine_drive.h"

/*
 * UCSR0 values of the loader (manual 10.3): the reset pulse with RESET
 * ERROR, DIAGNOSTIC MODE and the three masks, the halted state, and RUN
 * with the three masks.
 */
#define UCSR0_RESET_LOW		0x1ceu
#define UCSR0_RESET_HIGH	0x1cfu
#define UCSR0_HALTED		0x1c8u
#define UCSR0_RUN		0x1c1u

/*
 * R0's write ports (manual 3.3): bits 3x + 2 to 3x for sequencer x, the
 * host whose writes reach it in bits 1:0 unless bit 2, the disable bit,
 * is set. The Nexus connects at most four sequencers.
 */
#define R0_WRITE_PORTS		4
#define R0_PORT_BITS		3
#define R0_PORT_DISABLE		4u

/* What the test names its recordings' front end. */
static const char recording_front_end[] = "cm2 machine-drive test";

static cm2_status_t	set_up_halted(machine_drive_write_t *write,
			    void *self, cm2_error_t *error);
static cm2_status_t	download_core(machine_drive_write_t *write,
			    void *self, const seq_loops_program_t *program,
			    uint32_t core, cm2_error_t *error);
static cm2_status_t	open_recording(const char *path,
			    fe_divergence_t *divergence, int *fd);
static cm2_status_t	replay_from(cm2_machine_t *m, fe_funnel_t *funnel,
			    int fd, const fe_observer_t *observer,
			    fe_divergence_t *divergence);

void
machine_drive_config(cm2_config_t *config)
{
	bzero(config, sizeof(*config));
	config->model = CM2_MODEL_CM2;
	config->clock_hz = 7000000;
	config->processors = 8192;
	config->sequencers = 1;
	config->memory_bits = 65536;
	config->chip = CM2_CHIP_BETA;
	config->sprint = CM2_SPRINT_VERSION_1;
	config->fpu = CM2_FPU_NONE;
	config->io.framebuffer = false;	/* io none */
	config->microcontroller = CM2_MICROCONTROLLER_REV_4;
	config->nexus = CM2_NEXUS_REV_3;
	config->febi = CM2_FEBI_SUN_VME_REV_2;
	config->febi_units = 1;
	config->febi_vme_base = 8388608;
	config->febi_vme_am = 61;
}

void
machine_drive_partition_config(cm2_config_t *config,
    const cm2_partition_t *partition)
{
	machine_drive_config(config);
	config->processors = partition->processors;
	config->sequencers = partition->sequencers;
}

void
machine_drive_params(cm2_machine_params_t *params,
    cm2_fastpath_set_t fastpaths, uint64_t microcycles)
{
	bzero(params, sizeof(*params));
	for (int r = 0; r < CM2_RESOURCE_COUNT; r++)
		params->limits.limit[r] = CM2_BUDGET_UNLIMITED;
	params->limits.limit[CM2_RESOURCE_MICROCYCLES] = microcycles;
	params->fastpaths = fastpaths;
}

void
machine_drive_config_ident(fe_record_ident_t *ident)
{
	cm2_sha256_digest_t digest;
	cm2_config_t config;
	cm2_error_t error;
	size_t length;

	machine_drive_config(&config);
	bzero(ident, sizeof(*ident));
	cm2_error_clear(&error);
	if (cm2_config_format(&config, ident->config_text, &length,
	    &error) != CM2_OK)
		abort();
	cm2_sha256(ident->config_text, length, cm2_fastpath_set_default(),
	    &digest);
	bcopy(digest.bytes, ident->config_sha256, sizeof(ident->config_sha256));
	ident->cost_model_version = CM2_COST_MODEL_VERSION;
	for (int r = 0; r < CM2_RESOURCE_COUNT; r++)
		ident->run.limits.limit[r] = CM2_BUDGET_UNLIMITED;
}

void
machine_drive_replay_options(const cm2_machine_t *m,
    fe_replay_options_t *options)
{
	fe_record_ident_t ident;

	machine_record_ident(m, &ident);
	bcopy(ident.config_sha256, options->config_sha256,
	    sizeof(options->config_sha256));
	bcopy(ident.febi_eeprom_sha256, options->febi_eeprom_sha256,
	    sizeof(options->febi_eeprom_sha256));
	options->cost_model_version = ident.cost_model_version;
	options->run = ident.run;
}

cm2_status_t
machine_drive_write(cm2_machine_t *m, uint32_t offset, uint32_t value,
    cm2_error_t *error)
{
	return (machine_drive_native_write(m, offset, value, error));
}

cm2_status_t
machine_drive_native_write(void *self, uint32_t offset, uint32_t value,
    cm2_error_t *error)
{
	cm2_machine_reply_t reply;
	cm2_status_t status;

	status = cm2_machine_write(self, 0, offset, value, &reply, error);
	if (status != CM2_OK)
		return (status);
	if (reply.run != CM2_MACHINE_REACHED || reply.bus != CM2_MACHINE_BUS_OK)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "the write of 0x%08x to 0x%04x ended with bus %u, run %d",
		    value, offset, reply.bus, (int)reply.run));
	return (CM2_OK);
}

cm2_status_t
machine_drive_funnel_write(void *self, uint32_t offset, uint32_t value,
    cm2_error_t *error)
{
	fe_funnel_t *funnel = self;
	fe_access_t access;
	fe_reply_t reply;

	bzero(&access, sizeof(access));
	access.stamp_ns = fe_last_completion(funnel);
	access.kind = FE_WRITE;
	access.offset = offset;
	access.data = value;
	access.width = 4;
	(void)fe_access(funnel, &access, &reply);
	if (fe_ended(funnel) != NULL || reply.status != FE_OK)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "the write of 0x%08x to 0x%04x ended with status %d",
		    value, offset, (int)reply.status));
	return (CM2_OK);
}

cm2_status_t
machine_drive_funnel_read(fe_funnel_t *funnel, uint32_t offset,
    uint32_t *value, cm2_error_t *error)
{
	fe_access_t access;
	fe_reply_t reply;

	bzero(&access, sizeof(access));
	access.stamp_ns = fe_last_completion(funnel);
	access.kind = FE_READ;
	access.offset = offset;
	access.width = 4;
	(void)fe_access(funnel, &access, &reply);
	if (fe_ended(funnel) != NULL || reply.status != FE_OK)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "the read of 0x%04x ended with status %d", offset,
		    (int)reply.status));
	*value = reply.data;
	return (CM2_OK);
}

cm2_status_t
machine_drive_load(cm2_machine_t *m, const seq_loops_program_t *program,
    cm2_error_t *error)
{
	return (machine_drive_bring_up(machine_drive_native_write, m, program,
	    error));
}

cm2_status_t
machine_drive_halt(machine_drive_write_t *write, void *self,
    cm2_error_t *error)
{
	static const uint32_t halt[] = { UCSR0_RESET_LOW, UCSR0_RESET_HIGH,
	    UCSR0_RESET_LOW, UCSR0_HALTED };
	cm2_status_t status = CM2_OK;

	for (size_t i = 0; i < CM2_NITEMS(halt) && status == CM2_OK; i++)
		status = write(self, MACHINE_DRIVE_UCSR0, halt[i], error);
	return (status);
}

cm2_status_t
machine_drive_bring_up(machine_drive_write_t *write, void *self,
    const seq_loops_program_t *program, cm2_error_t *error)
{
	cm2_status_t status;

	status = set_up_halted(write, self, error);
	if (status != CM2_OK)
		return (status);

	status = download_core(write, self, program, 0, error);
	if (status != CM2_OK)
		return (status);

	return (machine_drive_start(write, self, error));
}

cm2_status_t
machine_drive_bring_up_each(machine_drive_write_t *write, void *self,
    uint32_t sequencers, const seq_loops_program_t *program,
    cm2_error_t *error)
{
	cm2_status_t status;

	status = set_up_halted(write, self, error);
	if (status != CM2_OK)
		return (status);

	status = machine_drive_download_each(write, self, sequencers, program,
	    error);
	if (status != CM2_OK)
		return (status);

	return (machine_drive_start(write, self, error));
}

cm2_status_t
machine_drive_bring_up_apart(machine_drive_write_t *write, void *self,
    uint32_t sequencers, const seq_loops_program_t *program,
    cm2_error_t *error)
{
	cm2_status_t status;

	status = set_up_halted(write, self, error);
	if (status != CM2_OK)
		return (status);

	status = machine_drive_download_each(write, self, sequencers, program,
	    error);
	if (status != CM2_OK)
		return (status);

	for (uint32_t core = sequencers; core-- > 0;) {
		status = machine_drive_alone(write, self, core, error);
		if (status != CM2_OK)
			return (status);
		status = machine_drive_start(write, self, error);
		if (status != CM2_OK)
			return (status);
	}
	return (CM2_OK);
}

uint32_t
machine_drive_r0_parked(uint32_t parked)
{
	uint32_t r0 = 0;

	for (uint32_t port = 0; port < R0_WRITE_PORTS; port++) {
		if ((parked >> port & 1) != 0)
			r0 |= R0_PORT_DISABLE << (R0_PORT_BITS * port);
	}
	return (r0);
}

cm2_status_t
machine_drive_park(machine_drive_write_t *write, void *self,
    uint32_t parked, cm2_error_t *error)
{
	return (write(self, MACHINE_DRIVE_R0, machine_drive_r0_parked(parked),
	    error));
}

cm2_status_t
machine_drive_alone(machine_drive_write_t *write, void *self, uint32_t core,
    cm2_error_t *error)
{
	uint32_t others;

	if (core >= R0_WRITE_PORTS)
		return (cm2_error_set(error, CM2_ERR_INVALID, "the Nexus has "
		    "no sequencer port %u", core));
	others = MACHINE_DRIVE_EVERY_SEQUENCER & ~(UINT32_C(1) << core);
	return (machine_drive_park(write, self, others, error));
}

cm2_status_t
machine_drive_rejoin(machine_drive_write_t *write, void *self,
    cm2_error_t *error)
{
	return (machine_drive_park(write, self, 0, error));
}

cm2_status_t
machine_drive_download_each(machine_drive_write_t *write, void *self,
    uint32_t sequencers, const seq_loops_program_t *program,
    cm2_error_t *error)
{
	cm2_status_t status;

	for (uint32_t core = 0; core < sequencers; core++) {
		status = machine_drive_alone(write, self, core, error);
		if (status != CM2_OK)
			return (status);
		status = download_core(write, self, program, core, error);
		if (status != CM2_OK)
			return (status);
	}
	return (machine_drive_rejoin(write, self, error));
}

cm2_status_t
machine_drive_record(cm2_machine_t *m, fe_funnel_t *funnel, int fd,
    const char *front_end, cm2_error_t *error)
{
	fe_record_ident_t ident;
	size_t length = strlen(front_end);

	bzero(&ident, sizeof(ident));
	machine_record_ident(m, &ident);
	if (length >= sizeof(ident.version))
		length = sizeof(ident.version) - 1;
	bcopy(front_end, ident.version, length);
	/* fe_record_start() owns fd from the call, even when it fails. */
	return (fe_record_start(funnel, fd, &ident, error));
}

cm2_status_t
machine_drive_create_recorded(const cm2_config_t *config,
    const cm2_machine_params_t *params, int fd, cm2_machine_t **m,
    fe_funnel_t **funnel, cm2_error_t *error)
{
	const fe_stream_t native_shape = { .start_ns = 0,
	    .route = FE_ROUTE_NATIVE_API };
	fe_reply_t initial;
	cm2_status_t status;

	status = machine_create_unbegun(config, params, m, funnel, error);
	if (status != CM2_OK) {
		(void)close(fd);
		return (status);
	}
	status = machine_drive_record(*m, *funnel, fd, recording_front_end,
	    error);
	if (status != CM2_OK)
		goto fail;
	status = fe_begin(*funnel, &native_shape, &initial, error);
	if (status != CM2_OK)
		goto fail;
	return (CM2_OK);

fail:
	cm2_machine_destroy(*m);
	*m = NULL;
	*funnel = NULL;
	return (status);
}

cm2_status_t
machine_drive_replay_into(cm2_machine_t *m, fe_funnel_t *funnel,
    const char *path, const fe_observer_t *observer,
    fe_divergence_t *divergence)
{
	cm2_status_t status;
	int fd;

	status = open_recording(path, divergence, &fd);
	if (status != CM2_OK)
		return (status);
	status = replay_from(m, funnel, fd, observer, divergence);
	(void)close(fd);
	return (status);
}

/*
 * The recording is opened before the machine is built, so a recording
 * that does not open leaves nothing built and *m NULL.
 */
cm2_status_t
machine_drive_replay(const char *path, const cm2_config_t *config,
    const cm2_machine_params_t *params, cm2_machine_t **m,
    fe_divergence_t *divergence, cm2_error_t *error)
{
	fe_funnel_t *funnel;
	cm2_status_t status;
	int fd;

	*m = NULL;
	status = open_recording(path, divergence, &fd);
	if (status != CM2_OK) {
		if (error != NULL)
			*error = divergence->error;
		return (status);
	}

	status = machine_create_unbegun(config, params, m, &funnel, error);
	if (status != CM2_OK) {
		(void)close(fd);
		return (status);
	}

	status = replay_from(*m, funnel, fd, NULL, divergence);
	(void)close(fd);
	if (status != CM2_OK && error != NULL)
		*error = divergence->error;
	return (status);
}

/*
 * Open the recording at path for reading into *fd, with *divergence
 * cleared; CM2_ERR_IO with the failure FE_REPLAY_IO when it does not
 * open.
 */
static cm2_status_t
open_recording(const char *path, fe_divergence_t *divergence, int *fd)
{
	bzero(divergence, sizeof(*divergence));
	*fd = open(path, O_RDONLY);
	if (*fd < 0) {
		divergence->failure = FE_REPLAY_IO;
		return (cm2_error_set(&divergence->error, CM2_ERR_IO,
		    "the recording does not open"));
	}
	return (CM2_OK);
}

/*
 * Replay the recording open on fd synchronously into m through its
 * funnel, which has not begun, under m's identity, with observer if
 * not NULL. The caller closes fd.
 */
static cm2_status_t
replay_from(cm2_machine_t *m, fe_funnel_t *funnel, int fd,
    const fe_observer_t *observer, fe_divergence_t *divergence)
{
	fe_replay_options_t options;

	bzero(&options, sizeof(options));
	machine_drive_replay_options(m, &options);
	options.synchronous = true;
	if (observer != NULL) {
		options.observer = observer;
		options.observed = m;
	}
	return (fe_replay(funnel, fd, &options, divergence));
}

/*
 * The bring-up's first stage: the CSR's set-up word, which enables the
 * HBUS; R0 with 0, so host 0's write group holds every sequencer; and the
 * halting reset pulse, which empties every core's FIFOs.
 */
static cm2_status_t
set_up_halted(machine_drive_write_t *write, void *self, cm2_error_t *error)
{
	cm2_status_t status;

	status = write(self, MACHINE_DRIVE_CSR, MACHINE_DRIVE_CSR_SETUP,
	    error);
	if (status != CM2_OK)
		return (status);
	status = machine_drive_rejoin(write, self, error);
	if (status != CM2_OK)
		return (status);
	return (machine_drive_halt(write, self, error));
}

/*
 * Every word of program that belongs to core, through UCCSA and UCCSD,
 * into the stores of host 0's write group.
 */
static cm2_status_t
download_core(machine_drive_write_t *write, void *self,
    const seq_loops_program_t *program, uint32_t core, cm2_error_t *error)
{
	cm2_status_t status;

	for (size_t i = 0; i < program->count; i++) {
		const seq_loops_word_t *word = &program->words[i];

		if (word->core != core)
			continue;
		status = write(self, MACHINE_DRIVE_UCCSA, word->address,
		    error);
		for (size_t k = 0; k < CM2_NITEMS(word->raw.word) &&
		    status == CM2_OK; k++)
			status = write(self, MACHINE_DRIVE_UCCSD,
			    word->raw.word[k], error);
		if (status != CM2_OK)
			return (status);
	}
	return (CM2_OK);
}

cm2_status_t
machine_drive_start(machine_drive_write_t *write, void *self,
    cm2_error_t *error)
{
	static const uint32_t pulse[] = { UCSR0_RESET_LOW, UCSR0_RESET_HIGH,
	    UCSR0_RESET_LOW, UCSR0_RUN };
	cm2_status_t status;

	for (size_t i = 0; i < CM2_NITEMS(pulse); i++) {
		status = write(self, MACHINE_DRIVE_UCSR0, pulse[i], error);
		if (status != CM2_OK)
			return (status);
	}
	return (CM2_OK);
}

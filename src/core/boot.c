/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The native loader: cm2_machine_boot() brings up a fresh machine as the
 * host's loader does, through FEBI unit 0's registers and nothing else,
 * so every write is checked, recorded and routed like any front end's
 * (design-sequencer.md 7.4).
 *
 * The boot is a fixed sequence of stages, each a run of register writes:
 * identify the image, set up the board, route every core to host 0, halt,
 * write each core's register 2, download, start, and identify the stores.
 * Every write goes through boot_write(), the one place that tells a
 * completed write from one the run ended at (a strict stop, the only one
 * a boot can meet) and from one the bus refused, which on a configuration
 * the machine accepts is a bug in cm2. A refused write ends the boot. A
 * stop needs no check in the stages: once the run has ended the machine
 * changes nothing for any later access, so the stages write on, each
 * write a no-op, and boot_write() keeps the stage the stop came in for
 * the report.
 *
 * The register values are the loader's (manual 10.3): the UCSR0 words of
 * its halt and its start, register 2 built from the sequencer's ID and the
 * machine's size, and the image's words in file order through UCCSA and
 * UCCSD. The loader writes register 2's memory code before cold boot's
 * memory probe replaces it; this loader runs no probe, so it writes the
 * configured memory's code, the value cold boot leaves on a correctly
 * configured machine.
 */

#include <inttypes.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <strings.h>

#include <cm2/assets.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/machine.h>
#include <cm2/microcode.h>
#include <cm2/sha256.h>

#include "core/internal.h"
#include "core/machine_impl.h"
#include "seq/seq_known.h"

/* The FEBI unit the loader drives, whose host is Nexus host 0. */
#define BOOT_UNIT		0

/*
 * The registers the loader writes, by offset in the unit's block (manual
 * 10.2). The loader is a front end like any other and names them as one
 * does: the FEBI's own headers reach its accessors, which only the
 * funnel may call.
 */
#define FEBI_CSR		UINT32_C(0x0000)
#define FEBI_NEXUS_R0		UINT32_C(0x1000)
#define FEBI_UCSR0		UINT32_C(0x1800)
#define FEBI_UCCSA		UINT32_C(0x2400)
#define FEBI_UCCSD		UINT32_C(0x2800)

/*
 * The CSR's set-up word, which the SunOS driver writes after every reset
 * of the board (ARC611 sys/cmreg.h CM_CSR_INIT): HBUS enable, check
 * parity, asynchronous HBUS and the master interrupt enable, time-limit
 * code 2 and interrupt level 3, every condition's enable clear.
 */
#define FEBI_CSR_SETUP		UINT32_C(0x001a00b2)

/*
 * UCSR0 words of the loader (manual 10.3): RESET with RESET ERROR,
 * DIAGNOSTIC MODE and the three error masks, the same with RUN, the
 * halted state the download is made in, and RUN with the three masks.
 */
#define UCSR0_RESET		UINT32_C(0x1ce)
#define UCSR0_RESET_RUN		UINT32_C(0x1cf)
#define UCSR0_HALTED		UINT32_C(0x1c8)
#define UCSR0_RUN		UINT32_C(0x1c1)
/* The halted state with register mode 1: UCCSA reaches register 2. */
#define UCSR0_HALTED_REG2	UINT32_C(0x21c8)

/* Register 2's fields (manual 10.3). */
#define REG2_SIZE_SHIFT		2	/* bits 4:2, the machine size */
#define REG2_PER_SEQ_SHIFT	5	/* bits 6:5, processors per sequencer */
#define REG2_MEMORY_SHIFT	8	/* bits 9:8, memory per processor */

/*
 * R0's write ports (design-febi.md 8.2): one 3-bit field per sequencer
 * the Nexus connects, bits 3x + 2 to 3x for sequencer x, naming the host
 * whose writes reach it unless bit 2, the disable bit, is set.
 */
#define NEXUS_WRITE_PORTS	4
#define NEXUS_PORT_BITS		3
#define NEXUS_PORT_DISABLE	UINT32_C(4)

/* One boot in progress: the machine, what it loads, and where it is. */
typedef struct boot {
	cm2_machine_t		*m;
	const cm2_cs_image_t	*image;		/* the parsed image */
	uint16_t		 dispatch;	/* 14 to 18; 0: the image's */
	const char		*stage;		/* the stage writing */
	const char		*stopped_stage;	/* the run ended in; or NULL */
} boot_t;

/* A stage made of register writes, by the name a diagnostic gives it. */
typedef struct boot_stage {
	const char	*name;
	cm2_status_t	(*write)(boot_t *boot, cm2_error_t *error);
} boot_stage_t;

static cm2_status_t	identify_image(boot_t *boot, const char *path,
			    cm2_input_t *input, cm2_cs_image_t *image,
			    cm2_error_t *error);
static cm2_status_t	warn_or_refuse(boot_t *boot,
			    const cm2_sha256_digest_t *digest,
			    cm2_status_t refusal, const char *text,
			    cm2_error_t *error);
static cm2_status_t	write_stages(boot_t *boot, cm2_error_t *error);
static cm2_status_t	set_up_board(boot_t *boot, cm2_error_t *error);
static cm2_status_t	route_all(boot_t *boot, cm2_error_t *error);
static cm2_status_t	halt(boot_t *boot, cm2_error_t *error);
static cm2_status_t	start(boot_t *boot, cm2_error_t *error);
static cm2_status_t	pulse_reset(boot_t *boot, uint32_t after,
			    cm2_error_t *error);
static cm2_status_t	write_registers_2(boot_t *boot, cm2_error_t *error);
static cm2_status_t	download(boot_t *boot, cm2_error_t *error);
static cm2_status_t	identify_stores(boot_t *boot,
			    cm2_seq_identity_t *identity, cm2_error_t *error);
static cm2_status_t	boot_write(boot_t *boot, uint32_t offset,
			    uint32_t value, cm2_error_t *error);
static cm2_status_t	finish_stopped(const boot_t *boot,
			    cm2_error_t *error);
static uint32_t		register_2_value(const cm2_config_t *config,
			    uint32_t core);
static uint32_t		route_alone(uint32_t core);

cm2_status_t
cm2_machine_boot(cm2_machine_t *m, const cm2_boot_options_t *options,
    cm2_seq_identity_t *identity, cm2_error_t *error)
{
	cm2_cs_image_t image;
	boot_t boot = { .m = m, .image = &image,
	    .dispatch = options->dispatch, .stage = "identify the image" };
	cm2_input_t input;
	cm2_status_t status;

	bzero(identity, sizeof(*identity));
	if (options->dispatch != 0 &&
	    (options->dispatch < SEQ_DISPATCH_FIRST ||
	    options->dispatch >= SEQ_DISPATCH_FIRST + SEQ_DISPATCH_COUNT))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "dispatch cycle %u is not one of %d to %d",
		    (unsigned int)options->dispatch, SEQ_DISPATCH_FIRST,
		    SEQ_DISPATCH_FIRST + SEQ_DISPATCH_COUNT - 1));

	status = identify_image(&boot, options->image_path, &input, &image,
	    error);
	if (status != CM2_OK)
		return (status);
	/* The download reads the image's words in place, from input. */
	status = write_stages(&boot, error);
	cm2_input_free(&input);
	if (status != CM2_OK)
		return (status);

	if (boot.stopped_stage != NULL)
		return (finish_stopped(&boot, error));
	return (identify_stores(&boot, identity, error));
}

/*
 * The stages made of register writes, in the loader's order, until one
 * fails. Each write assumes the state the earlier ones made: without the
 * CSR's HBUS enable no write reaches a sequencer, and a download into a
 * running core is refused.
 */
static cm2_status_t
write_stages(boot_t *boot, cm2_error_t *error)
{
	static const boot_stage_t stages[] = {
		{ "set up the board", set_up_board },
		{ "route every core to host 0", route_all },
		{ "halt", halt },
		{ "write register 2", write_registers_2 },
		{ "download", download },
		{ "start", start },
	};
	cm2_status_t status;

	for (size_t i = 0; i < CM2_NITEMS(stages); i++) {
		boot->stage = stages[i].name;
		status = stages[i].write(boot, error);
		if (status != CM2_OK)
			return (status);
	}
	return (CM2_OK);
}

/*
 * Read and identify the image as every input file is, then parse it. An
 * unknown image, or a known one of another model, draws a warning or,
 * under the strict switch, a refusal. On success input holds the bytes
 * image points into; on failure nothing is left loaded.
 */
static cm2_status_t
identify_image(boot_t *boot, const char *path, cm2_input_t *input,
    cm2_cs_image_t *image, cm2_error_t *error)
{
	cm2_input_request_t request = {
		.role = CM2_INPUT_CONTROL_STORE_IMAGE,
		.max_bytes = CM2_CS_IMAGE_MAX_BYTES,
		.fastpaths = machine_fastpaths(boot->m),
	};
	char hex[CM2_SHA256_HEX_SIZE];
	char text[CM2_ERROR_MESSAGE_MAX];
	cm2_error_t contradicted;
	cm2_status_t status;

	if (path == NULL)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "no control-store image to boot"));
	status = cm2_input_load(path, &request, input, error);
	if (status != CM2_OK)
		return (status);

	cm2_error_clear(&contradicted);
	if (cm2_input_unknown_warning(&input->identity, &contradicted))
		status = warn_or_refuse(boot, &input->identity.digest,
		    CM2_ERR_UNKNOWN_INPUT, contradicted.message, error);
	if (status == CM2_OK && cm2_input_check_config(&input->identity,
	    machine_config(boot->m), &contradicted) != CM2_OK) {
		cm2_sha256_format_hex(&input->identity.digest, hex);
		/* The digest first, so a long name cannot cut it off. */
		(void)snprintf(text, sizeof(text), "sha256 %s: %s", hex,
		    contradicted.message);
		status = warn_or_refuse(boot, &input->identity.digest,
		    CM2_ERR_MISMATCH, text, error);
	}
	if (status == CM2_OK)
		status = cm2_cs_image_parse(input->bytes, input->identity.size,
		    image, error);
	if (status != CM2_OK)
		cm2_input_free(input);
	return (status);
}

/*
 * The image contradicts the checked builds or the configuration, as text
 * says: an entry of the warning log naming the image's digest, or under
 * the strict switch the refusal with the same text.
 */
static cm2_status_t
warn_or_refuse(boot_t *boot, const cm2_sha256_digest_t *digest,
    cm2_status_t refusal, const char *text, cm2_error_t *error)
{
	if (machine_strict(boot->m))
		return (cm2_error_set(error, refusal, "%s; refused under the "
		    "strict switch", text));
	machine_warn_file(boot->m, digest, text);
	return (CM2_OK);
}

/*
 * The CSR's set-up word, which the SunOS driver writes after
 * every reset of the board. A fresh machine's CSR is zero, so its HBUS
 * is disabled and no later write would reach the Nexus or a sequencer.
 */
static cm2_status_t
set_up_board(boot_t *boot, cm2_error_t *error)
{
	return (boot_write(boot, FEBI_CSR, FEBI_CSR_SETUP, error));
}

/*
 * R0 written with 0, the value the power-up routine writes:
 * every write port names host 0 with its disable bit clear, so host 0's
 * write group holds every core and each write below reaches all of them.
 */
static cm2_status_t
route_all(boot_t *boot, cm2_error_t *error)
{
	return (boot_write(boot, FEBI_NEXUS_R0, 0, error));
}

/*
 * The reset pulse and the halted state with diagnostic mode and the
 * masks, which the loader downloads in.
 */
static cm2_status_t
halt(boot_t *boot, cm2_error_t *error)
{
	return (pulse_reset(boot, UCSR0_HALTED, error));
}

/*
 * The reset pulse and RUN with the three masks: the loader's start,
 * every core of host 0's group in the same slot. It runs no slot; the
 * reset word, and the store's identity check, come with the first
 * advance after the boot.
 */
static cm2_status_t
start(boot_t *boot, cm2_error_t *error)
{
	return (pulse_reset(boot, UCSR0_RUN, error));
}

/*
 * The loader's reset pulse, RESET held with the masks while RUN goes high
 * for one write, then the UCSR0 word after it: the halted state the
 * download is made in, or RUN, which starts every core of the group in
 * the same slot.
 */
static cm2_status_t
pulse_reset(boot_t *boot, uint32_t after, cm2_error_t *error)
{
	static const uint32_t pulse[] = { UCSR0_RESET, UCSR0_RESET_RUN,
	    UCSR0_RESET };
	cm2_status_t status;

	for (size_t i = 0; i < CM2_NITEMS(pulse); i++) {
		status = boot_write(boot, FEBI_UCSR0, pulse[i], error);
		if (status != CM2_OK)
			return (status);
	}
	return (boot_write(boot, FEBI_UCSR0, after, error));
}

/*
 * Each core's register 2, one core at a time as the loader
 * writes it. R0 leaves core x alone in host 0's write group, register
 * mode 1 points UCCSA at register 2, and the halted state returns
 * afterwards; R0 written with 0 rejoins every core. Every core's FIFOs
 * are empty after the reset pulse, so no regrouping meets gang-skew.
 */
static cm2_status_t
write_registers_2(boot_t *boot, cm2_error_t *error)
{
	const cm2_config_t *config = machine_config(boot->m);
	cm2_status_t status = CM2_OK;

	for (uint32_t x = 0; x < config->sequencers; x++) {
		status = boot_write(boot, FEBI_NEXUS_R0,
		    route_alone(x), error);
		if (status == CM2_OK)
			status = boot_write(boot, FEBI_UCSR0, UCSR0_HALTED_REG2,
			    error);
		if (status == CM2_OK)
			status = boot_write(boot, FEBI_UCCSA,
			    register_2_value(config, x), error);
		if (status == CM2_OK)
			status = boot_write(boot, FEBI_UCSR0, UCSR0_HALTED,
			    error);
		if (status != CM2_OK)
			return (status);
	}
	return (boot_write(boot, FEBI_NEXUS_R0, 0, error));
}

/*
 * Every address from 0 to 65,535, as the loader writes it: the
 * address to UCCSA, then the four words of the layout's microword to
 * UCCSD in file order, four zero words at an unused address. With
 * dispatch set, address 13 jumps to it instead, rewritten as the loader
 * rewrites it. Each write reaches every core, so one download fills
 * every store.
 */
static cm2_status_t
download(boot_t *boot, cm2_error_t *error)
{
	cm2_layout_t layout = cm2_layout_for_fpu(machine_config(boot->m)->fpu);
	cm2_microword_t word;
	cm2_status_t status;

	for (uint32_t address = 0; address < CM2_CONTROL_STORE_WORDS;
	    address++) {
		(void)cm2_cs_image_word(boot->image, layout, address, &word,
		    NULL);
		if (address == SEQ_DISPATCH_SELECT_ADDRESS &&
		    boot->dispatch != 0)
			seq_known_select_dispatch(&word, boot->dispatch);

		status = boot_write(boot, FEBI_UCCSA, address, error);
		for (size_t k = 0; k < CM2_NITEMS(word.word) &&
		    status == CM2_OK; k++)
			status = boot_write(boot, FEBI_UCCSD, word.word[k],
			    error);
		if (status != CM2_OK)
			return (status);
	}
	return (CM2_OK);
}

/*
 * Every core's store, hashed and looked up; *identity is core
 * 0's. Every write of the download reached every core, so a core whose
 * digest differs is a bug in cm2.
 */
static cm2_status_t
identify_stores(boot_t *boot, cm2_seq_identity_t *identity,
    cm2_error_t *error)
{
	const cm2_config_t *config = machine_config(boot->m);
	cm2_seq_identity_t core_identity;
	cm2_status_t status;

	status = cm2_machine_store_identity(boot->m, 0, identity, error);
	if (status != CM2_OK)
		return (status);
	for (uint32_t x = 1; x < config->sequencers; x++) {
		status = cm2_machine_store_identity(boot->m, x, &core_identity,
		    error);
		if (status != CM2_OK)
			return (status);
		if (bcmp(&core_identity.digest, &identity->digest,
		    sizeof(identity->digest)) != 0)
			return (cm2_error_set(error, CM2_ERR_INTERNAL,
			    "sequencer %u's store differs from sequencer 0's "
			    "after one download", (unsigned int)x));
	}
	return (CM2_OK);
}

/*
 * One register write of the boot's unit at the machine's current time.
 * A write that completes with FE_OK and leaves the run going returns
 * CM2_OK. One that finds the run ended, in this write or before it,
 * returns CM2_OK after a modeled stop, the first such write recording
 * its stage in boot->stopped_stage, or the failure's status. Any other
 * reply fails the boot with CM2_ERR_INTERNAL: once the CSR enables the
 * HBUS, every register the boot writes acknowledges on each
 * configuration the machine accepts.
 */
static cm2_status_t
boot_write(boot_t *boot, uint32_t offset, uint32_t value, cm2_error_t *error)
{
	cm2_machine_reply_t reply;
	cm2_status_t status;

	status = cm2_machine_write(boot->m, BOOT_UNIT, offset, value, &reply,
	    error);
	if (reply.run == CM2_MACHINE_STOPPED) {
		if (boot->stopped_stage == NULL)
			boot->stopped_stage = boot->stage;
		return (status);
	}
	if (status != CM2_OK)
		return (status);
	if (reply.bus != CM2_MACHINE_BUS_OK)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "boot stage \"%s\": the write of 0x%08" PRIx32 " to offset "
		    "0x%04" PRIx32 " ended with bus status %u", boot->stage,
		    value, offset, (unsigned int)reply.bus));
	return (CM2_OK);
}

/*
 * A write found the run ended with a modeled stop; the boot's identity
 * stays zeroed. Under the strict switch that is the boot's end: an
 * access rested on an inference the record lacks, before it changed
 * anything, and the caller reads the stop record. Without it no stage
 * can stop, so the stop is a bug.
 */
static cm2_status_t
finish_stopped(const boot_t *boot, cm2_error_t *error)
{
	cm2_machine_stop_t stop;
	cm2_status_t status;

	if (machine_strict(boot->m))
		return (CM2_OK);
	status = cm2_machine_stop(boot->m, &stop, error);
	if (status != CM2_OK)
		return (status);
	return (cm2_error_set(error, CM2_ERR_INTERNAL, "boot stage \"%s\" "
	    "stopped the run: %s", boot->stopped_stage,
	    stop.explanation.message));
}

/*
 * Register 2 of core x as the loader builds it (manual 10.3): the
 * sequencer ID in bits 1:0, the machine-size code in bits 4:2, the
 * processors-per-sequencer code in bits 6:5 and the memory code in bits
 * 9:8. Every partition the configuration admits, 8,192 to 65,536
 * processors with 8,192 or 16,384 a sequencer and one of the three
 * memory sizes, has a code of its own; the default branches are the
 * loader's codes for any other size.
 */
static uint32_t
register_2_value(const cm2_config_t *config, uint32_t core)
{
	uint32_t per_sequencer = config->processors / config->sequencers;
	uint32_t size_code, per_sequencer_code, memory_code;

	switch (config->processors) {
	case 65536:
		size_code = 0;
		break;
	case 32768:
		size_code = 1;
		break;
	case 16384:
		size_code = 2;
		break;
	case 8192:
		size_code = 3;
		break;
	default:
		size_code = 4;
		break;
	}
	switch (per_sequencer) {
	case 16384:
		per_sequencer_code = 0;
		break;
	case 4096:
		per_sequencer_code = 2;
		break;
	default:
		per_sequencer_code = 1;	/* 8,192, and any other number */
		break;
	}
	switch (config->memory_bits) {
	case 65536:
		memory_code = 0;
		break;
	case 262144:
		memory_code = 1;
		break;
	default:
		memory_code = 2;	/* 1,048,576, and any illegal size */
		break;
	}
	return (core | size_code << REG2_SIZE_SHIFT |
	    per_sequencer_code << REG2_PER_SEQ_SHIFT |
	    memory_code << REG2_MEMORY_SHIFT);
}

/*
 * R0 with core's write port naming host 0, its disable bit clear, and
 * every other write port disabled, so core is alone in host 0's write
 * group.
 */
static uint32_t
route_alone(uint32_t core)
{
	uint32_t r0 = 0;

	for (uint32_t port = 0; port < NEXUS_WRITE_PORTS; port++) {
		if (port != core)
			r0 |= NEXUS_PORT_DISABLE << (NEXUS_PORT_BITS * port);
	}
	return (r0);
}

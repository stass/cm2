/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Fuzz target for the FEBI's saved form (src/febi/state.schema):
 * arbitrary bytes restored into a fresh unit behind the test rig's
 * minimal sequencer (tests/support/febi_rig.h).
 *
 * An input is one option byte, then the bytes febi_restore() is given as
 * a saved form, restored at the rig's time as the snapshot's. Bit 0 of
 * the option byte supplies an EEPROM image (else the unit holds the
 * empty log); bit 1 makes the rig's sequencers report every route out of
 * step, so a form that passes every other check meets the refusal of a
 * route that joins sequencers out of step. The properties:
 * - a refused form fails with CM2_ERR_INVALID or CM2_ERR_MISMATCH (or
 *   CM2_ERR_NOMEM, when the restore's heap copy cannot be allocated)
 *   and a diagnostic, and leaves the unit as it was;
 * - an accepted form is canonical: febi_save() of the restored unit
 *   gives back exactly its bytes;
 * - the restored unit then serves an access to every kind of register,
 *   an interrupt collection and the credit, each completing or ending in
 *   a modeled stop, never a failure.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#include <cm2/cdefs.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/sha256.h>

#include "febi/febi.h"
#include "frontend/frontend.h"
#include "support/febi_rig.h"
#include "fuzz.h"

/* The option byte's bits. */
#define INPUT_IMAGE	0x01	/* an EEPROM image, not the empty log */
#define INPUT_SKEW	0x02	/* every route out of step */

/* One access the restored unit serves. */
typedef struct access {
	uint32_t	offset;
	uint32_t	data;
	uint8_t		width;
	bool		write;
	bool		deadline;	/* a master deadline 20,000 ns on */
} access_t;

/* Every kind of register: local, Nexus, sequencer, FIFO, EEPROM, no-op. */
static const access_t accesses[] = {
	{ 0x0000, 0, 4, false, false },		/* CSR */
	{ 0x0c00, 0, 4, false, false },		/* HSTAT */
	{ 0x0400, 0, 4, false, false },		/* vector */
	{ 0x0800, 0, 4, false, false },		/* last data */
	{ 0x1000, 0, 4, false, false },		/* R0 */
	{ 0x1800, 0, 4, false, false },		/* UCSR0 */
	{ 0x4000, 0x12345678u, 4, true, false },	/* push */
	{ 0x4000, 0, 4, false, true },		/* pop */
	{ 0x8003, 0, 1, false, false },		/* EEPROM byte 0 */
	{ 0x8007, 0x5a, 1, true, false },	/* EEPROM byte 1 */
	{ 0x2c00, 0, 4, false, false },		/* no-op */
	{ 0x1400, 0, 4, false, false },		/* the shadow register */
};

/* A FEBI keeps its rig's address, so the rig never moves. */
static febi_rig_t	rig;
static cm2_febi_eeprom_image_t image;
static uint8_t		resaved[FEBI_RIG_SAVED_BYTES];

static void	check_stop(const febi_stop_t *stop);
static void	fail_input(const char *what) CM2_NORETURN;
static void	serve_accesses(void);

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	febi_rig_params_t params;
	febi_state_t before, after;
	cm2_error_t error;
	cm2_status_t status;
	size_t length;

	if (size < 1)
		return (0);
	febi_rig_default_params(&params, cm2_fastpath_set_default());
	if ((data[0] & INPUT_IMAGE) != 0) {
		for (uint32_t i = 0; i < FEBI_EEPROM_BYTES; i++)
			image.bytes[i] = (uint8_t)(i * 13 + 1);
		cm2_sha256(image.bytes, sizeof(image.bytes),
		    cm2_fastpath_set_default(), &image.digest);
		params.eeprom = &image;
	}
	params.skew = (data[0] & INPUT_SKEW) != 0;
	if (febi_rig_init(&rig, &params, &error) != CM2_OK) {
		if (error.status != CM2_ERR_NOMEM)
			fail_input(error.message);
		return (0);
	}

	febi_state(rig.febi, &before);
	cm2_error_clear(&error);
	status = febi_restore(rig.febi, data + 1, size - 1, rig.now_ns,
	    &error);
	if (status != CM2_OK) {
		if ((status != CM2_ERR_INVALID && status != CM2_ERR_MISMATCH &&
		    status != CM2_ERR_NOMEM) || error.message[0] == '\0')
			fail_input("a refusal without status or diagnostic");
		febi_state(rig.febi, &after);
		if (!febi_rig_state_equal(&rig, &before, &after))
			fail_input("a refused form changed the unit");
		febi_rig_fini(&rig);
		return (0);
	}

	length = febi_save(rig.febi, resaved, sizeof(resaved));
	if (length != size - 1 || bcmp(resaved, data + 1, length) != 0)
		fail_input("an accepted form is not canonical");
	serve_accesses();
	febi_rig_fini(&rig);
	return (0);
}

/* The accesses in turn, until one ends in a modeled stop. */
static void
serve_accesses(void)
{
	uint64_t stamp = 1000;
	febi_stop_t stop;
	uint8_t levels;

	for (size_t i = 0; i < CM2_NITEMS(accesses); i++) {
		const access_t *access = &accesses[i];
		uint64_t deadline = stamp + 20000;
		fe_cycle_result_t result;

		if (!febi_rig_cycle(&rig, stamp, access->offset, access->width,
		    access->write, access->data,
		    access->deadline ? &deadline : NULL, &result, &stop)) {
			check_stop(&stop);
			return;
		}
		if (result.completion_ns < stamp)
			fail_input("a completion before its stamp");
		stamp = result.completion_ns + 1;
	}
	if (!febi_collect_irq(rig.febi, stamp, &levels, &stop)) {
		check_stop(&stop);
		return;
	}
	if ((levels & 0x80) != 0 || febi_rig_credit(&rig) > FE_CREDIT_MAX)
		fail_input("interrupt levels or credit out of range");
}

/*
 * A well-formed stop: a status and a diagnostic, and a code that says who
 * raised it. A stop the FEBI raises is one of its own or the sequencer's
 * gang-skew, never a failure, which the rig gives no cause for; a stop
 * raised elsewhere (the machine's stop time, the rig sequencer's stops)
 * carries no code.
 */
static void
check_stop(const febi_stop_t *stop)
{
	uint32_t source = stop->code >> 24, reason = stop->code & 0xffffffu;

	if (stop->error.status == CM2_OK || stop->error.message[0] == '\0')
		fail_input("a stop without a status or diagnostic");
	if (!stop->raised) {
		if (stop->code != 0)
			fail_input("a stop raised elsewhere with a code");
		return;
	}
	if (source == CM2_STOP_FEBI && reason < FEBI_STOP_REASON_COUNT)
		return;
	if (stop->code == CM2_STOP_CODE(CM2_STOP_SEQUENCER,
	    CM2_SEQ_STOP_GANG_SKEW))
		return;
	fail_input(stop->error.message);
}

static void
fail_input(const char *what)
{
	fprintf(stderr, "fuzz_febi_restore: %s\n", what);
	abort();
}

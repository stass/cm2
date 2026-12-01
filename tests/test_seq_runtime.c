/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The sequencer on a recovered control store (design-sequencer.md
 * 11.5). With CM2_RUNTIME_DIR naming the cm-runtime-6104 directory of
 * CMOST 6.1.1, core 0 of the sequencer's rig loads
 * microcode-cm2/paris-ucode.cs in the primary layout through the input
 * loader, as cm2-emu boot would read it; the test is skipped, with a
 * message, when the variable is unset. Nothing of the image is written
 * into this file: every word comes from the user's copy.
 */

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <cm2/assets.h>
#include <cm2/microcode.h>

#include "harness.h"
#include "seq/seq.h"
#include "seq/seq_units.h"
#include "support/seq_rig.h"
#include "support/seq_rig_host.h"

#define IMAGE_FILE	"microcode-cm2/paris-ucode.cs"
/* Words pushed, fewer than the 512 a FIFO holds (11.5). */
#define LOOP_WORDS	300
/* Slots enough for the trap to reach the loop, and per word copied. */
#define START_SLOTS	64
#define SLOTS_PER_WORD	8

/* The image's bytes and its description, or false with a check failed. */
static bool
load_image(test_context_t *context, const char *directory,
    cm2_input_t *input, cm2_cs_image_t *image)
{
	cm2_input_request_t request = {
		.role = CM2_INPUT_CONTROL_STORE_IMAGE,
		.max_bytes = CM2_CS_IMAGE_MAX_BYTES,
		.fastpaths = context->fastpaths,
	};
	char path[PATH_MAX];
	cm2_error_t error;
	int length;

	length = snprintf(path, sizeof(path), "%s/%s", directory, IMAGE_FILE);
	if (!TEST_REQUIRE(context, length > 0 && (size_t)length < sizeof(path),
	    "CM2_RUNTIME_DIR: path too long"))
		return (false);
	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, cm2_input_load(path, &request, input,
	    &error), CM2_OK, &error))
		return (false);
	if (!TEST_REQUIRE_STATUS(context, cm2_cs_image_parse(input->bytes,
	    input->identity.size, image, &error), CM2_OK, &error)) {
		cm2_input_free(input);
		return (false);
	}
	return (true);
}

/* Write every word of the image's primary layout to core 0's store. */
static void
load_store(seq_rig_t *rig, const cm2_cs_image_t *image)
{
	cm2_microword_t raw;

	seq_rig_restore_open(rig);
	for (uint32_t a = 0; a < CM2_CONTROL_STORE_WORDS; a++) {
		(void)cm2_cs_image_word(image, CM2_LAYOUT_PRIMARY, a, &raw, NULL);
		seq_form_put(rig->form, 0, (uint16_t)a, &raw);
	}
	(void)seq_rig_restore_close(rig);
}

/* Run count slots; false, with a check failed, when one stops or fails. */
static bool
run_slots(test_context_t *context, seq_rig_t *rig, uint32_t count)
{
	seq_slot_result_t result;
	cm2_error_t error = { 0 };

	for (uint32_t i = 0; i < count; i++) {
		if (!TEST_REQUIRE_STATUS(context, seq_rig_slot(rig, &result,
		    &error), CM2_OK, &error))
			return (false);
		if (!TEST_REQUIRE(context, result.outcome == SEQ_RAN,
		    "slot %u did not run: outcome %d", (unsigned int)i,
		    (int)result.outcome))
			return (false);
	}
	return (true);
}

/*
 * IF-TO-OF-FOREVER after host trap 6 (research survey 28, finding 3;
 * plan Stage 3 criterion 3): the loader's write of RUN with trap
 * request 6 starts the core through the reset word into vector 6, whose
 * routine returns every word pushed through the host interface on the
 * output FIFO, in order and unchanged, with fewer than 512 words
 * outstanding; nothing stops the run.
 */
static void
test_if_to_of_forever(test_context_t *context)
{
	static bool reported;
	const char *directory = getenv("CM2_RUNTIME_DIR");
	seq_rig_params_t params = {
		.fastpaths = context->fastpaths,
		.cores = 1,
		.microcycles = CM2_BUDGET_UNLIMITED,
	};
	cm2_seq_committed_t committed;
	cm2_seq_prepared_t prepared;
	cm2_error_t error = { 0 };
	cm2_cs_image_t image;
	cm2_input_t input;
	cm2_seq_op_t op;
	seq_rig_t rig;
	uint32_t popped = 0;

	if (directory == NULL || directory[0] == '\0') {
		if (!reported)
			printf("seq_runtime: CMOST 6.1.1 checks skipped: "
			    "CM2_RUNTIME_DIR is not set\n");
		reported = true;
		return;
	}
	if (!load_image(context, directory, &input, &image))
		return;
	if (!TEST_REQUIRE_STATUS(context, seq_rig_create(&rig, &params,
	    &error), CM2_OK, &error)) {
		cm2_input_free(&input);
		return;
	}
	load_store(&rig, &image);
	cm2_input_free(&input);
	seq_host_route(&rig.route, 0, 0x1, 0, true);

	op = seq_host_op(0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCSR0, SEQ_UCSR0_RUN |
	    (UINT32_C(6) << SEQ_UCSR0_TRAP_REQUEST_SHIFT));
	TEST_CHECK_STATUS(context, seq_host_do(rig.seq, &rig.env, &op,
	    &prepared, &committed, &error), CM2_OK, &error);
	if (!run_slots(context, &rig, START_SLOTS))
		goto out;
	for (uint32_t i = 0; i < LOOP_WORDS; i++) {
		op = seq_host_op(0, CM2_SEQ_PUSH, CM2_SEQ_REG_UCSR0,
		    0x9e3779b9u * (i + 1));
		if (!TEST_REQUIRE_STATUS(context, seq_host_do(rig.seq, &rig.env,
		    &op, &prepared, &committed, &error), CM2_OK, &error))
			goto out;
	}
	if (!run_slots(context, &rig, LOOP_WORDS * SLOTS_PER_WORD))
		goto out;
	op = seq_host_op(0, CM2_SEQ_POP, CM2_SEQ_REG_UCSR0, 0);
	for (;;) {
		seq_host_prepare(rig.seq, &rig.env, &op, &prepared);
		if (prepared.outcome != CM2_SEQ_ACCEPTED)
			break;
		TEST_CHECK(context, popped < LOOP_WORDS &&
		    prepared.reply.data == 0x9e3779b9u * (popped + 1) &&
		    prepared.reply.parity_ok, "word %u: 0x%08x",
		    (unsigned int)popped, (unsigned int)prepared.reply.data);
		if (!TEST_REQUIRE_STATUS(context, cm2_seq_commit(rig.seq,
		    &rig.env, &prepared, &committed, &error), CM2_OK, &error))
			goto out;
		popped++;
	}
	TEST_CHECK(context, popped == LOOP_WORDS &&
	    seq_stop_record(rig.seq) == NULL, "%u of %u words returned",
	    (unsigned int)popped, (unsigned int)LOOP_WORDS);
out:
	seq_rig_destroy(&rig);
}

static const test_case_t cases[] = {
	TEST_CASE(test_if_to_of_forever),
};

int
main(void)
{
	return (test_main("seq_runtime", cases, CM2_NITEMS(cases)));
}

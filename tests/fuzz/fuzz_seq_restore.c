/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Fuzz target for the sequencer's saved form (src/seq/state.schema):
 * arbitrary bytes restored into a fresh sequencer of the rig's machine of
 * one, two or four cores (tests/support/seq_rig.h), whose scratch RAMs
 * hold 16 words each.
 *
 * An input is one option byte, then the compact form of the saved form
 * (tests/support/seq_form.h): every core's registers, then each core's
 * scratch words and each FIFO's count and words, then the host
 * generation, with the control stores left out. A control store is
 * 65,536 words of 16 bytes, which no seed should carry, and its parse
 * refuses nothing, any four 32-bit words being a word; seq_form_expand()
 * puts a store of zero words where each core's memories begin.
 *
 * The option byte: bit 0 makes section 0's pending timing record another
 * than the reset word's (CLK-CNTL 8), which a core in reset cannot have;
 * bit 1 runs the machine in strict mode; bits 2 and 3 choose one, two or
 * four cores (codes 0, 1 and 2; code 3 names no machine, and the input
 * is skipped); bit 7 marks a valid seed. The properties:
 * - a refused form fails with CM2_ERR_INVALID and a diagnostic, and
 *   leaves the sequencer failed and its state as seq_create() made it;
 * - an accepted form is canonical: seq_save() of the restored sequencer
 *   gives back exactly the bytes restored;
 * - the restored sequencer then runs up to MAX_SLOTS slots, each
 *   committing or ending in a modeled stop, never a failure;
 * - in the replay of the corpus, a valid seed is accepted, so a schema
 *   change that turns a valid seed into a refusal fails the suite. Under
 *   libFuzzer, which calls LLVMFuzzerInitialize() and keeps bit 7 in the
 *   inputs it mutates, the bit is ignored.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/cdefs.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>

#include "seq/seq.h"
#include "support/seq_form.h"
#include "support/seq_rig.h"
#include "fuzz.h"

/* The option byte's bits. */
#define INPUT_OTHER_RECORD	0x01	/* CLK-CNTL 8 pending, not reset's */
#define INPUT_STRICT		0x02	/* the machine in strict mode */
#define INPUT_CORES_SHIFT	2	/* two bits: 1 << code cores */
#define INPUT_CORES_MASK	0x03
#define INPUT_VALID		0x80	/* a valid seed, which must restore */

#define SCRATCH_WORDS	16
#define MAX_SLOTS	16

/* libFuzzer calls LLVMFuzzerInitialize(); the corpus replay never does. */
static bool	under_libfuzzer;

static void	fail_input(const char *what) CM2_NORETURN;
static void	run_slots(seq_rig_t *rig);

int
LLVMFuzzerInitialize(int *argc CM2_UNUSED, char ***argv CM2_UNUSED)
{
	under_libfuzzer = true;
	return (0);
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	seq_rig_params_t rig_params = {
		.fastpaths = cm2_fastpath_set_default(),
		.microcycles = CM2_BUDGET_UNLIMITED,
	};
	seq_form_bytes_t form = { 0 }, saved = { 0 };
	cm2_error_t error = { 0 };
	seq_params_t params;
	cm2_status_t status;
	uint32_t cores_code;
	uint64_t pristine;
	bool must_accept;
	seq_rig_t rig;
	seq_t *seq;
	bool stopped;

	if (size < 1)
		return (0);
	cores_code = (data[0] >> INPUT_CORES_SHIFT) & INPUT_CORES_MASK;
	if (cores_code == 3)
		return (0);
	rig_params.cores = 1u << cores_code;
	rig_params.strict = (data[0] & INPUT_STRICT) != 0;
	must_accept = (data[0] & INPUT_VALID) != 0 && !under_libfuzzer;
	if (seq_rig_create(&rig, &rig_params, &error) != CM2_OK) {
		if (error.status != CM2_ERR_NOMEM)
			fail_input(error.message);
		return (0);
	}
	if ((data[0] & INPUT_OTHER_RECORD) != 0)
		rig.timing.pending[0] = (cm2_timing_record_t){ .clk_cntl = 8 };
	params = *seq_params_of(rig.seq);
	params.scratch_words = SCRATCH_WORDS;
	if (seq_create(&params, &rig.budget, &seq, &error) != CM2_OK) {
		if (error.status != CM2_ERR_NOMEM)
			fail_input(error.message);
		seq_rig_destroy(&rig);
		return (0);
	}
	seq_destroy(rig.seq, &rig.budget);
	rig.seq = seq;
	pristine = seq_state_digest(seq);

	seq_form_expand(data + 1, size - 1, params.cores, params.scratch_words,
	    &form);
	status = seq_restore_state(seq, &rig.env, form.bytes, form.length,
	    &stopped, &error);
	if (status != CM2_OK) {
		if (status != CM2_ERR_INVALID || error.message[0] == '\0')
			fail_input("a refusal without status or diagnostic");
		if (seq_failure(seq) == NULL || seq_batch_is_open(seq))
			fail_input("a refused form left the sequencer working");
		if (seq_state_digest(seq) != pristine)
			fail_input("a refused form changed the sequencer");
		if (must_accept) {
			fprintf(stderr, "fuzz_seq_restore: a valid seed was "
			    "refused: %s\n", error.message);
			abort();
		}
		goto out;
	}

	seq_form_save(seq, &saved);
	if (saved.length != form.length ||
	    memcmp(saved.bytes, form.bytes, form.length) != 0)
		fail_input("an accepted form is not canonical");
	if (!stopped)
		run_slots(&rig);
out:
	seq_form_bytes_free(&form);
	seq_form_bytes_free(&saved);
	seq_rig_destroy(&rig);
	return (0);
}

/* Slots until one stops, no core runs, or MAX_SLOTS have committed. */
static void
run_slots(seq_rig_t *rig)
{
	seq_slot_result_t result;
	cm2_error_t error = { 0 };

	for (int s = 0; s < MAX_SLOTS; s++) {
		if (seq_running_mask(rig->seq) == 0)
			return;
		if (seq_rig_slot(rig, &result, &error) != CM2_OK)
			fail_input(error.message);
		if (result.outcome == SEQ_STOPPED)
			return;
	}
}

static void
fail_input(const char *what)
{
	fprintf(stderr, "fuzz_seq_restore: %s\n", what);
	abort();
}

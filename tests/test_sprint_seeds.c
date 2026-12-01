/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The seed corpus of SPRINT's fuzz target, restored as the target
 * restores it (tests/fuzz/fuzz_sprint_input.h) and pinned: each seed that
 * tests/fuzz/make-sprint-corpus.rb writes as a valid form is accepted,
 * and each written one step from valid is refused by the relation it is
 * named for, which its diagnostic names. The fuzz target only requires a
 * refusal to carry some diagnostic, so without this check a change to a
 * relation, or to the state a seed was built from, could leave a seed
 * refused by another relation, or every refusal seed by the same one,
 * and the corpus would no longer exercise what it names. Every seed in
 * the corpus must have an entry here, so a seed added without its
 * expectation fails too. The suite runs from the source tree's root,
 * where the corpus lives.
 */

#include <dirent.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/cdefs.h>
#include <cm2/error.h>

#include "fuzz/fuzz_sprint_input.h"
#include "load/file.h"
#include "sprint/sprint.h"
#include "support/sprint_rig.h"

#include "harness.h"

#define CORPUS_DIR		"tests/fuzz/corpus/sprint/"
#define SEED_SUFFIX		".bin"
#define SEED_MAX_BYTES		(1 << 20)
#define MEMORY_BITS		64

/*
 * A seed and what its restore must give: accepted when refusal is NULL,
 * otherwise refused with a diagnostic containing refusal.
 */
typedef struct seed_expectation {
	const char	*name;
	const char	*refusal;
} seed_expectation_t;

static const seed_expectation_t expectations[] = {
	/* Valid forms of each machine. */
	{ "v2-32-power-up", NULL },
	{ "v1-96-power-up", NULL },
	{ "v2-1024-power-up", NULL },
	{ "v2-2048-in-flight", NULL },
	{ "v2-2048-unequal-clocks", NULL },
	{ "v1-4096-two-sections", NULL },
	{ "v2-4096-four-sections", NULL },
	{ "w32-64-program", NULL },
	{ "w64-64-program", NULL },
	{ "w64-64-accumulated-sr3", NULL },
	{ "w32-64-in-flight", NULL },
	{ "w64-64-in-flight", NULL },
	{ "w32-v1-4096-two-sections", NULL },
	{ "w64-4096-four-sections", NULL },

	/* SPRINT's own relations and the form's framing. */
	{ "another-version", "version = 0x1: unlike the machine's" },
	{ "another-clock", "settled to another clock than its section's" },
	{ "truncated", "the form ends before it" },
	{ "trailing-byte", "above its longest" },
	{ "landing-passed",
	    "an address in flight that no run leaves" },
	{ "written-beyond", "beyond SPRINT's" },
	{ "test-mode", "sets a test mode" },
	{ "reserved-size", "sets the reserved memory size" },
	{ "pointer-d-version-1",
	    "is transposer D's on a SPRINT without one" },
	{ "fpu-mismatch", "fpu = 0x1: unlike the machine's" },
	{ "no-fpu-finishing",
	    "holds FPU control on a machine without FPUs" },

	/* The relations both FPU models share. */
	{ "fpu-empty-stage-fields", "an empty result stage 2 holds fields" },
	{ "fpu-stage-window", "outside its window" },
	{ "fpu-stage-position", "whose position is another" },
	{ "fpu-stage-writes-beyond", "beyond the model's" },
	{ "fpu-stage-register-unwritten",
	    "names a register it does not write" },
	{ "fpu-stage-temporary-unwritten",
	    "names a temporary it does not write" },
	{ "fpu-long-earlier-late", "the earlier is not due at N" },
	{ "fpu-long-later-early", "the later is before N + 9" },
	{ "fpu-empty-drive-clock", "an empty drive stage 0 holds a clock" },
	{ "fpu-drive-window", "outside its window or position" },
	{ "fpu-latch-unwritten", "a latch holds a value" },

	/* The WTL3132's relations. */
	{ "w32-written-beyond", "beyond the WTL3132's classes" },
	{ "w32-pending-at-power-up", "a pending instruction before any word" },
	{ "w32-pending-clock", "is not the one formed at" },
	{ "w32-pending-finishing-register", "names a finishing register" },
	{ "w32-mode-unwritten", "with the mode's written bit clear" },
	{ "w32-mode-clock", "mode_clock 3 with the mode's written bit" },
	{ "w32-code-register", "a WTL3132 with a code register" },
	{ "w32-code-clock", "a WTL3132 with a status code clock" },
	{ "w32-fpex-clock", "a WTL3132 with an FPEX clock" },
	{ "w32-temporary-zero", "writes temporary 0" },
	{ "w32-sticky", "is sticky without Status" },
	{ "w32-node-unwritten", "class its section has not written" },
	{ "w32-bank-unnamed", "which no instruction names" },
	{ "w32-empty-result-slot", "in empty result stage" },
	{ "w32-empty-drive-slot", "in empty drive stage" },

	/* The WTL3164's relations. */
	{ "w64-written-beyond", "beyond the WTL3164's classes" },
	{ "w64-pending", "a WTL3164 with a pending instruction" },
	{ "w64-mode-clock", "a WTL3164 with a pending instruction, a mode "
	    "or a mode clock" },
	{ "w64-code-clock", "the status code's clock" },
	{ "w64-fpex-clock", "FPEX event's clock" },
	{ "w64-code-register-unwritten", "code register byte" },
	{ "w64-temporary", "writes temporary 3" },
	{ "w64-node-unwritten", "class its section has not written" },
	{ "w64-timing", "a timing the model does not run" },
	{ "w64-empty-stage-slot", "in an empty stage" },
	{ "w64-empty-drive-slot", "in empty drive stage" },
	{ "w64-fpex-at-power-up", "raises FPEX before any word" },
};

static const seed_expectation_t *
expectation_of(const char *name)
{
	for (size_t i = 0; i < CM2_NITEMS(expectations); i++) {
		if (strcmp(expectations[i].name, name) == 0)
			return (&expectations[i]);
	}
	return (NULL);
}

/*
 * Restore one seed's form into a machine of the seed's header, after the
 * clocks it names, as the fuzz target does, and check the outcome its
 * expectation names.
 */
static void
check_seed(test_context_t *context, const seed_expectation_t *expected)
{
	char path[256];
	sprint_input_t input;
	sprint_rig_t rig;
	cm2_error_t error;
	cm2_status_t status;
	size_t length;
	void *bytes;

	(void)snprintf(path, sizeof(path), "%s%s%s", CORPUS_DIR,
	    expected->name, SEED_SUFFIX);
	if (!TEST_REQUIRE_STATUS(context, cm2_read_input(path, SEED_MAX_BYTES,
	    &bytes, &length, &error), CM2_OK, &error))
		return;
	if (!TEST_REQUIRE(context, sprint_input_decode(bytes, length, &input),
	    "%s: shorter than the header", expected->name))
		goto out_bytes;
	if (!TEST_REQUIRE_STATUS(context, sprint_rig_open_fpu(&rig,
	    input.processors, MEMORY_BITS, input.sections, input.version,
	    input.fpu, context->fastpaths, &error), CM2_OK, &error))
		goto out_bytes;
	if (!TEST_REQUIRE(context, sprint_input_restore_clocks(&rig,
	    input.clocks), "%s: the clocks were refused", expected->name))
		goto out_rig;

	cm2_error_clear(&error);
	status = sprint_restore(rig.machine.sprint, input.clocks, input.form,
	    input.form_length, &error);
	if (expected->refusal == NULL) {
		TEST_CHECK(context, status == CM2_OK, "%s: refused (%s: %s), "
		    "expected accepted", expected->name,
		    cm2_status_name(status), error.message);
	} else {
		bool refused = status == CM2_ERR_INVALID ||
		    status == CM2_ERR_MISMATCH;

		TEST_CHECK(context, refused &&
		    strstr(error.message, expected->refusal) != NULL,
		    "%s: %s (\"%s\"), expected a refusal naming \"%s\"",
		    expected->name, cm2_status_name(status), error.message,
		    expected->refusal);
	}
out_rig:
	sprint_rig_close(&rig);
out_bytes:
	free(bytes);
}

/* Every expectation's seed restores as its entry says. */
static void
test_seed_outcomes(test_context_t *context)
{
	for (size_t i = 0; i < CM2_NITEMS(expectations); i++)
		check_seed(context, &expectations[i]);
}

/* Every seed in the corpus has an expectation. */
static void
test_every_seed_expected(test_context_t *context)
{
	struct dirent *entry;
	size_t seeds = 0;
	DIR *dir;

	dir = opendir(CORPUS_DIR);
	if (!TEST_REQUIRE(context, dir != NULL, "cannot open %s", CORPUS_DIR))
		return;
	while ((entry = readdir(dir)) != NULL) {
		char name[256];
		size_t length = strlen(entry->d_name);
		size_t suffix = sizeof(SEED_SUFFIX) - 1;

		if (length <= suffix || strcmp(entry->d_name + length - suffix,
		    SEED_SUFFIX) != 0)
			continue;
		if (!TEST_REQUIRE(context, length - suffix < sizeof(name),
		    "a seed name of %zu bytes", length))
			continue;
		bcopy(entry->d_name, name, length - suffix);
		name[length - suffix] = '\0';
		seeds++;
		TEST_CHECK(context, expectation_of(name) != NULL, "seed %s has "
		    "no expectation", name);
	}
	closedir(dir);
	TEST_CHECK(context, seeds == CM2_NITEMS(expectations), "%zu seeds in "
	    "the corpus, %zu expectations", seeds, CM2_NITEMS(expectations));
}

static const test_case_t cases[] = {
	TEST_CASE(test_seed_outcomes),
	TEST_CASE(test_every_seed_expected),
};

int
main(void)
{
	return (test_main("sprint_seeds", cases, CM2_NITEMS(cases)));
}

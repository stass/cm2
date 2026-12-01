/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Inference registry tests: every entry is filled in, names are unique and
 * found by name, and a record keeps the earliest cycle it is given
 * whatever the order of the reports.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <cm2/inference.h>

#include "harness.h"

static bool
text_filled(const char *text)
{
	return (text != NULL && text[0] != '\0');
}

static void
test_every_entry_is_filled(test_context_t *context)
{
	for (int id = CM2_INFERENCE_NONE + 1; id < CM2_INFERENCE_COUNT; id++) {
		const cm2_inference_info_t *info =
		    cm2_inference_info((cm2_inference_t)id);

		TEST_CHECK(context, text_filled(info->name) &&
		    text_filled(info->owner) && text_filled(info->statement) &&
		    text_filled(info->evidence),
		    "inference %d lacks a name, owner, statement or evidence",
		    id);
		if (!text_filled(info->name))
			continue;
		TEST_CHECK(context, strncmp(info->owner, "design-", 7) == 0,
		    "%s: owner '%s' names no design document", info->name,
		    info->owner);
		for (int other = CM2_INFERENCE_NONE + 1; other < id; other++)
			TEST_CHECK(context, strcmp(info->name,
			    cm2_inference_info((cm2_inference_t)other)->name) !=
			    0, "inferences %d and %d share a name", other, id);
	}
}

static void
test_lookup_by_name(test_context_t *context)
{
	for (int id = CM2_INFERENCE_NONE + 1; id < CM2_INFERENCE_COUNT; id++) {
		const char *name =
		    cm2_inference_info((cm2_inference_t)id)->name;

		TEST_CHECK(context, cm2_inference_by_name(name, strlen(name)) ==
		    (cm2_inference_t)id, "%s not found by name", name);
	}
	TEST_CHECK(context, cm2_inference_by_name("power-up", 8) ==
	    CM2_INFERENCE_NONE, "a prefix of a name matched");
	TEST_CHECK(context, cm2_inference_by_name("power-up-zeros", 14) ==
	    CM2_INFERENCE_NONE, "a longer name matched");
	TEST_CHECK(context, cm2_inference_by_name("", 0) == CM2_INFERENCE_NONE,
	    "the empty name matched");
}

/* A registry entry a design document lists as its own. */
typedef struct owned_entry {
	const char	*name;
	const char	*owner;		/* the document, then a space */
} owned_entry_t;

/*
 * The registry lists of design-sequencer.md 16.2, design-partitions.md
 * 16.2, design-febi.md 16.2, design-router.md 16.2 and design-fpu.md
 * 16.2, the entries of design-sprint-fpu.md 16.2 its cold-boot subset
 * and the FPU interface record, and the entries of design-framebuffer.md
 * 5.8 the I/O system records, copied from the documents:
 * an oracle kept apart from the registry, so an entry a design names and
 * the registry lacks, or files under another owner, fails here.
 */
static const owned_entry_t designed_entries[] = {
	{ "seq-start-at-zero", "design-sequencer.md " },
	{ "seq-branch-timing", "design-sequencer.md " },
	{ "seq-alu-shift-ends", "design-sequencer.md " },
	{ "seq-alu-logic-carry", "design-sequencer.md " },
	{ "seq-ififo-model", "design-sequencer.md " },
	{ "seq-ofifo-model", "design-sequencer.md " },
	{ "seq-fifo-lines", "design-sequencer.md " },
	{ "seq-trap-model", "design-sequencer.md " },
	{ "seq-composite-error", "design-sequencer.md " },
	{ "seq-bounds-model", "design-sequencer.md " },
	{ "seq-maddr-line-18", "design-sequencer.md " },
	{ "seq-new-page-rows", "design-sequencer.md " },
	{ "seq-time-share-from-y", "design-sequencer.md " },
	{ "seq-dbus-layouts", "design-sequencer.md " },
	{ "seq-scratch-model", "design-sequencer.md " },
	{ "seq-global-path", "design-sequencer.md " },
	{ "seq-stack-model", "design-sequencer.md " },
	{ "seq-breakpoint-hold", "design-sequencer.md " },
	{ "seq-cm-error-halves", "design-sequencer.md " },
	{ "seq-rdata-parity", "design-sequencer.md " },
	{ "seq-pm-model", "design-sequencer.md " },
	{ "seq-spare-bits", "design-sequencer.md " },
	{ "seq-uccsd-word-order", "design-sequencer.md " },
	{ "seq-host-registers", "design-sequencer.md " },
	{ "seq-reset-effects", "design-sequencer.md " },
	{ "seq-registers-2-3", "design-sequencer.md " },
	{ "nexus-signal-path", "design-partitions.md " },
	{ "nexus-error-combine", "design-partitions.md " },
	{ "nexus-gang-read", "design-partitions.md " },
	{ "nexus-read-arbitration", "design-partitions.md " },
	{ "febi-unit-chain", "design-partitions.md " },
	{ "halted-section-unclocked", "design-partitions.md " },
	{ "febi-vme-lanes", "design-febi.md " },
	{ "febi-csr-write-one-clear", "design-febi.md " },
	{ "febi-condition-level", "design-febi.md " },
	{ "febi-hstat-errors", "design-febi.md " },
	{ "febi-hbus-metadata", "design-febi.md " },
	{ "febi-hbus-select", "design-febi.md " },
	{ "febi-eeprom-alias", "design-febi.md " },
	{ "febi-eeprom-high-zero", "design-febi.md " },
	{ "febi-eeprom-empty-log", "design-febi.md " },
	{ "febi-eeprom-write", "design-febi.md " },
	{ "febi-fifo-wait", "design-febi.md " },
	{ "febi-hbus-dirty", "design-febi.md " },
	{ "febi-missing-target", "design-febi.md " },
	{ "febi-error-response", "design-febi.md " },
	{ "febi-parity-policy", "design-febi.md " },
	{ "febi-deadline-abort", "design-febi.md " },
	{ "nexus-access-control", "design-febi.md " },
	{ "nexus-nvram-enable", "design-febi.md " },
	{ "nexus-r3-storage", "design-febi.md " },
	{ "febi-irq-latched", "design-febi.md " },
	{ "febi-local-reset", "design-febi.md " },
	{ "nexus-power-up", "design-febi.md " },
	{ "febi-disconnected-image", "design-febi.md " },
	{ "febi-vme-am", "design-febi.md " },
	{ "febi-ififo-full", "design-febi.md " },
	{ "cube-cntl-pins", "design-router.md " },
	{ "cube-pin-undriven", "design-router.md " },
	{ "cube-group-cut", "design-router.md " },
	{ "cube-transfer-post-load", "design-router.md " },
	{ "cube-out-register", "design-router.md " },
	{ "request-write", "design-router.md " },
	{ "router-transfers", "design-router.md " },
	{ "router-heart-decision", "design-router.md " },
	{ "router-heart-path", "design-router.md " },
	{ "router-heart-backward", "design-router.md " },
	{ "router-grant", "design-router.md " },
	{ "router-snarf", "design-router.md " },
	{ "router-combine", "design-router.md " },
	{ "router-eject", "design-router.md " },
	{ "router-parity", "design-router.md " },
	{ "router-parity-boxer", "design-router.md " },
	{ "router-parity-cube3", "design-router.md " },
	{ "router-buffer-write", "design-router.md " },
	{ "router-message-present", "design-router.md " },
	{ "route-memory-check", "design-router.md " },
	{ "sprint-unused-bits-ignored", "design-sprint-fpu.md " },
	{ "sprint-pointer-once", "design-sprint-fpu.md " },
	{ "sprint-chart-undefined", "design-sprint-fpu.md " },
	{ "sprint-sink-device", "design-sprint-fpu.md " },
	{ "sprint-status-slices", "design-sprint-fpu.md " },
	{ "sprint-fb-no-path", "design-sprint-fpu.md " },
	{ "sprint-pointerless-pc", "design-sprint-fpu.md " },
	{ "sprint-turnaround", "design-sprint-fpu.md " },
	{ "sprint-serial-number", "design-sprint-fpu.md " },
	{ "sprint-version-1", "design-sprint-fpu.md " },
	{ "sprint-status-write", "design-sprint-fpu.md " },
	{ "sprint-fb-registers", "design-sprint-fpu.md " },
	{ "sprint-rug-read-high", "design-sprint-fpu.md " },
	{ "float-bus-undriven-ones", "design-sprint-fpu.md " },
	{ "sprint-decoded-status", "design-sprint-fpu.md " },
	{ "fpu-absent-inputs", "design-sprint-fpu.md " },
	{ "sprint-check-bits", "design-sprint-fpu.md " },
	{ "sprint-load-check", "design-sprint-fpu.md " },
	{ "sprint-outputs", "design-sprint-fpu.md " },
	{ "sprint-power-up-zero", "design-sprint-fpu.md " },
	{ "sprint-bound-compare", "design-sprint-fpu.md " },
	{ "sprint-offset-source", "design-sprint-fpu.md " },
	{ "sprint-ras-cas-order", "design-sprint-fpu.md " },
	{ "sprint-even-odd", "design-sprint-fpu.md " },
	{ "sprint-isop-status", "design-sprint-fpu.md " },
	{ "float-bus-conflict", "design-sprint-fpu.md " },
	{ "wtl3132-status-wiring", "design-sprint-fpu.md " },
	{ "fpu-power-up-zero", "design-fpu.md " },
	{ "wtl3132-encn", "design-fpu.md " },
	{ "wtl3132-stall", "design-fpu.md " },
	{ "wtl3132-c-bus", "design-fpu.md " },
	{ "wtl3132-misc", "design-fpu.md " },
	{ "wtl3132-reserved-op", "design-fpu.md " },
	{ "wtl3132-underflow-status", "design-fpu.md " },
	{ "wtl3132-m2-underflow", "design-fpu.md " },
	{ "wtl3132-mode-bits", "design-fpu.md " },
	{ "wtl3132-mode-change", "design-fpu.md " },
	{ "wtl3132-same-cycle", "design-fpu.md " },
	{ "wtl3132-special-operands", "design-fpu.md " },
	{ "wtl3132-fused-rounding", "design-fpu.md " },
	{ "wtl3132-underflow", "design-fpu.md " },
	{ "wtl3132-zero-sign", "design-fpu.md " },
	{ "wtl3132-float-range", "design-fpu.md " },
	{ "wtl3132-fix", "design-fpu.md " },
	{ "wtl3132-flut-table", "design-fpu.md " },
	{ "wtl3132-bypass-precedence", "design-fpu.md " },
	{ "wtl3164-integer-position", "design-fpu.md " },
	{ "wtl3164-bypass", "design-fpu.md " },
	{ "wtl3164-status-lines", "design-fpu.md " },
	{ "wtl3164-divide-timing", "design-fpu.md " },
	{ "wtl3164-divide-overlap", "design-fpu.md " },
	{ "wtl3164-io-mode", "design-fpu.md " },
	{ "wtl3164-chained", "design-fpu.md " },
	{ "wtl3164-compare", "design-fpu.md " },
	{ "wtl3164-conversions", "design-fpu.md " },
	{ "wtl3164-undefined-op", "design-fpu.md " },
	{ "wtl3164-status-registers", "design-fpu.md " },
	{ "wtl3164-status-store", "design-fpu.md " },
	{ "wtl3164-status-select", "design-fpu.md " },
	{ "wtl3164-underflow", "design-fpu.md " },
	{ "wtl3164-exceptions", "design-fpu.md " },
	{ "wtl3164-denormal-operand", "design-fpu.md " },
	{ "wtl3164-nan", "design-fpu.md " },
	{ "wtl3164-trap-results", "design-fpu.md " },
	{ "wtl3164-integer-results", "design-fpu.md " },
	{ "wtl3164-logical", "design-fpu.md " },
	{ "wtl3164-wrap", "design-fpu.md " },
	{ "wtl3164-code-register", "design-fpu.md " },
	{ "wtl3164-dnrm-fpex", "design-fpu.md " },
	{ "wtl3164-status-classes", "design-fpu.md " },
	{ "wtl3164-long-source-fpex", "design-fpu.md " },
	{ "wtl3164-fpex-taken", "design-fpu.md " },
	{ "wtl3164-unf-control", "design-fpu.md " },
	{ "wtl3164-unrounded", "design-fpu.md " },
	{ "wtl3164-mode-change", "design-fpu.md " },
	{ "wtl3164-inx-enable", "design-fpu.md " },
	{ "wtl3164-transfer-bits", "design-fpu.md " },
	{ "wtl3164-load-supersedes", "design-fpu.md " },
	{ "io-select-decode", "design-framebuffer.md " },
	{ "io-select-same-word", "design-framebuffer.md " },
	{ "io-ready-always", "design-framebuffer.md " },
	{ "io-register-bus", "design-framebuffer.md " },
	{ "fb-readback-copy", "design-framebuffer.md " },
	{ "fb-status", "design-framebuffer.md " },
	{ "fb-scratch-size", "design-framebuffer.md " },
	{ "fb-lut-go", "design-framebuffer.md " },
	{ "fb-power-up", "design-framebuffer.md " },
	{ "io-block-lines", "design-framebuffer.md " },
	{ "fb-read-pipe", "design-framebuffer.md " },
	{ "fb-stepping", "design-framebuffer.md " },
	{ "fb-address-wrap", "design-framebuffer.md " },
	{ "fb-plane-map", "design-framebuffer.md " },
	{ "fb-overlay-planes", "design-framebuffer.md " },
};

/* Every entry the designs list is registered, under its own document. */
static void
test_designed_entries_are_registered(test_context_t *context)
{
	for (size_t i = 0; i < CM2_NITEMS(designed_entries); i++) {
		const owned_entry_t *expected = &designed_entries[i];
		cm2_inference_t id = cm2_inference_by_name(expected->name,
		    strlen(expected->name));

		if (!TEST_REQUIRE(context, id != CM2_INFERENCE_NONE,
		    "%s, which %slists, is not registered", expected->name,
		    expected->owner))
			continue;
		TEST_CHECK(context, strncmp(cm2_inference_info(id)->owner,
		    expected->owner, strlen(expected->owner)) == 0,
		    "%s is owned by '%s', not by %s", expected->name,
		    cm2_inference_info(id)->owner, expected->owner);
	}
}

/* Reports in any order leave the earliest cycle for each inference. */
static void
test_record_keeps_the_earliest_cycle(test_context_t *context)
{
	static const uint64_t reports[] = { 40, 7, 1000, 7, 3 };
	cm2_inference_record_t record;
	uint64_t cycle;

	cm2_inference_record_init(&record);
	TEST_CHECK(context, cm2_inference_record_empty(&record),
	    "a new record is not empty");
	TEST_CHECK(context, !cm2_inference_exercised(&record,
	    CM2_INFERENCE_PARTIAL_WRITE, &cycle),
	    "a new record holds partial-write");

	for (size_t i = 0; i < CM2_NITEMS(reports); i++)
		cm2_inference_exercise(&record, CM2_INFERENCE_PARTIAL_WRITE,
		    reports[i]);
	TEST_CHECK(context, cm2_inference_exercised(&record,
	    CM2_INFERENCE_PARTIAL_WRITE, &cycle) && cycle == 3,
	    "partial-write first exercised at %llu, expected 3",
	    (unsigned long long)cycle);
	TEST_CHECK(context, !cm2_inference_exercised(&record,
	    CM2_INFERENCE_POWER_UP_ZERO, NULL),
	    "an inference never reported is held");
	TEST_CHECK(context, !cm2_inference_record_empty(&record),
	    "a record with an entry reads as empty");

	/* The largest cycle a run can have is still recorded. */
	cm2_inference_exercise(&record, CM2_INFERENCE_POWER_UP_ZERO,
	    UINT64_MAX - 1);
	TEST_CHECK(context, cm2_inference_exercised(&record,
	    CM2_INFERENCE_POWER_UP_ZERO, &cycle) && cycle == UINT64_MAX - 1,
	    "cycle 2^64 - 2 was not recorded");
}

int
main(void)
{
	static const test_case_t cases[] = {
		TEST_CASE(test_every_entry_is_filled),
		TEST_CASE(test_lookup_by_name),
		TEST_CASE(test_designed_entries_are_registered),
		TEST_CASE(test_record_keeps_the_earliest_cycle),
	};

	return (test_main("inference", cases, CM2_NITEMS(cases)));
}

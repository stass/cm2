/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Audits, the row match and the quiet repeat.
 *
 * An audit watches a window of bundles and says whether it was quiet:
 * whether every bundle left the array's canonical state as it found it,
 * the counters and the sense pipelines' entries aside. Nothing here copies
 * the state at the window's start, which memory makes too large to take.
 * Instead each kind of element is compared where it is installed: the
 * engines' write funnels and commits, commit_step()'s latches and
 * written_set() report a value they change through array_audit_changed()
 * while a window is open, and the pipelines, which every bundle pushes
 * into, are compared by form at the window's end. array_audit_rule()
 * gives every kind of the item table its rule, so a kind added to the
 * table does not build until it has one.
 *
 * A quiet window is kept with its records, and a token names it: the
 * next cycle to issue when it closed and the array's restore count then.
 * Every way to move the array on, an issue, a restore, a stop, a trace
 * sink, fails cm2_array_quiet_valid(), so nothing has to discard the
 * window: a lost window is found where it would be used.
 *
 * A quiet repeat of n copies equals issuing them because each copy starts
 * from a state that agrees with the window's start in every element but
 * the counters and the pipelines' entries, with each pipeline in the same
 * form, and a step reads nothing else; the row match makes a copy at
 * another row read what the window's bundle read.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>

#include "array/array_impl.h"
#include "core/internal.h"

/* The MADDR member of a section record is twenty lines wide. */
#define AUDIT_MADDR_LINES	20

/*
 * Each kind's rule. No default: a kind added to cm2_array_item_kind_t
 * fails to build under -Wswitch-enum until it has a rule here.
 */
array_audit_rule_t
array_audit_rule(cm2_array_item_kind_t kind)
{
	switch (kind) {
	case CM2_ARRAY_ITEM_COUNTER:
		return (ARRAY_AUDIT_NOT_COMPARED);
	case CM2_ARRAY_ITEM_MEMORY:
	case CM2_ARRAY_ITEM_PLANE:
	case CM2_ARRAY_ITEM_CHIP:
	case CM2_ARRAY_ITEM_SECTION:
	case CM2_ARRAY_ITEM_WRITTEN:
		return (ARRAY_AUDIT_AT_COMMIT);
	case CM2_ARRAY_ITEM_PIPELINE:
		return (ARRAY_AUDIT_AT_END);
	case CM2_ARRAY_ITEM_KIND_COUNT:
		break;
	}
	cm2_fatal("the audit has no rule for item kind %d", (int)kind);
}

/* The refusal of a window in which an installer changed a kind. */
static const char *
changed_refusal(cm2_array_item_kind_t kind)
{
	switch (kind) {
	case CM2_ARRAY_ITEM_MEMORY:
		return ("changed: memory");
	case CM2_ARRAY_ITEM_PLANE:
		return ("changed: plane");
	case CM2_ARRAY_ITEM_CHIP:
		return ("changed: chip");
	case CM2_ARRAY_ITEM_SECTION:
		return ("changed: section");
	case CM2_ARRAY_ITEM_WRITTEN:
		return ("changed: written");
	case CM2_ARRAY_ITEM_COUNTER:
	case CM2_ARRAY_ITEM_PIPELINE:
	case CM2_ARRAY_ITEM_KIND_COUNT:
		break;
	}
	cm2_fatal("item kind %d is not compared at commit", (int)kind);
}

/* Record the window's first failed condition; later ones do not count. */
static void
audit_refuse(array_audit_t *audit, const char *refusal)
{
	if (audit->refusal == NULL)
		audit->refusal = refusal;
}

void
cm2_array_pipeline_form(
    const uint64_t values[CM2_ARRAY_PIPELINE_CLOCKED_ENTRY + 1],
    cm2_array_pipeline_form_t *form)
{
	uint64_t clocked = values[CM2_ARRAY_PIPELINE_CLOCKED_ENTRY];

	for (uint32_t i = 0; i < 3; i++)
		form->outputs[i] = values[(clocked + i) % 3];
	form->rdata = values[CM2_ARRAY_PIPELINE_RDATA_ENTRY];
}

void
array_section_form(const cm2_array_t *array, uint32_t s,
    cm2_array_pipeline_form_t *form)
{
	uint64_t values[CM2_ARRAY_PIPELINE_CLOCKED_ENTRY + 1];

	for (uint32_t entry = 0; entry <= CM2_ARRAY_PIPELINE_CLOCKED_ENTRY;
	    entry++) {
		cm2_array_item_t item = {
			.kind = CM2_ARRAY_ITEM_PIPELINE,
			.field = entry < CM2_ARRAY_PIPELINE_RDATA_ENTRY ?
			    CM2_ARRAY_PIPELINE_OUTPUTS :
			    entry == CM2_ARRAY_PIPELINE_RDATA_ENTRY ?
			    CM2_ARRAY_PIPELINE_RDATA :
			    CM2_ARRAY_PIPELINE_CLOCKED,
			.section = s,
			.entry = entry,
		};

		values[entry] = array_read_item(array, &item);
	}
	cm2_array_pipeline_form(values, form);
}

static bool
forms_equal(const cm2_array_pipeline_form_t *a,
    const cm2_array_pipeline_form_t *b)
{
	return (a->outputs[0] == b->outputs[0] &&
	    a->outputs[1] == b->outputs[1] &&
	    a->outputs[2] == b->outputs[2] && a->rdata == b->rdata);
}

/*
 * The comparison of a kind whose rule is ARRAY_AUDIT_AT_END: its refusal, or
 * NULL when the window's end agrees with its start.
 */
static const char *
end_refusal(const cm2_array_t *array, cm2_array_item_kind_t kind)
{
	switch (kind) {
	case CM2_ARRAY_ITEM_PIPELINE:
		for (uint32_t s = 0; s < array->params.sections; s++) {
			cm2_array_pipeline_form_t form;

			array_section_form(array, s, &form);
			if (!forms_equal(&form, &array->audit.start_form[s]))
				return ("pipeline");
		}
		return (NULL);
	case CM2_ARRAY_ITEM_COUNTER:
	case CM2_ARRAY_ITEM_MEMORY:
	case CM2_ARRAY_ITEM_PLANE:
	case CM2_ARRAY_ITEM_CHIP:
	case CM2_ARRAY_ITEM_SECTION:
	case CM2_ARRAY_ITEM_WRITTEN:
	case CM2_ARRAY_ITEM_KIND_COUNT:
		break;
	}
	cm2_fatal("item kind %d has no comparison at the window's end",
	    (int)kind);
}

/*
 * A bundle about to commit while a window is open: the owner test of
 * each section it clocks, the trace sink, the window's length, and what
 * the row match later needs of it. The CM2_ARRAY_PERIOD_MAX + 1st bundle
 * closes the window instead, so later bundles pay nothing.
 */
void
array_audit_bundle_begins(cm2_array_t *array, const array_bundle_t *bundle)
{
	array_audit_t *audit = &array->audit;
	array_audit_bundle_t *kept;

	if (audit->phase != ARRAY_AUDIT_OPEN)
		return;
	if (audit->bundles == CM2_ARRAY_PERIOD_MAX) {
		audit_refuse(audit, "too-long");
		audit->phase = ARRAY_AUDIT_OVERFLOWED;
		audit->bundles++;
		return;
	}
	if (array_trace_attached(array))
		audit_refuse(audit, "trace-sink");

	kept = &audit->window[audit->bundles];
	kept->records = bundle->records;
	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		const array_cycle_t *cycle = array_bundle_cycle(bundle, s);

		if (!array_cycle_chips_only(cycle, s))
			audit_refuse(audit, "owner");
		/*
		 * A cycle of per-node rows has used parts and fails the owner
		 * test, so a cycle that passes it reaches memory, if at all,
		 * at its one row.
		 */
		kept->addresses_memory[s] =
		    (cycle->uses & CM2_PROVENANCE_MADDR) != 0;
		kept->row[s] = cycle->maddr_row;
		kept->row_aliased[s] = cycle->row_aliased;
	}
	audit->bundles++;
}

/*
 * A bundle committed while a window is open: keep each section it
 * clocked's pipeline form after it, which the quiet repeat's reference
 * compares copy by copy.
 */
void
array_audit_bundle_ends(cm2_array_t *array, const array_bundle_t *bundle)
{
	array_audit_t *audit = &array->audit;
	array_audit_bundle_t *kept;

	if (audit->phase != ARRAY_AUDIT_OPEN || audit->bundles == 0)
		return;
	kept = &audit->window[audit->bundles - 1];
	ARRAY_FOREACH_CLOCKED(s, bundle->clocked)
		array_section_form(array, s, &kept->form[s]);
}

void
array_audit_changed(cm2_array_t *array, const cm2_array_item_t *item,
    uint64_t before, uint64_t after)
{
	array_audit_t *audit = &array->audit;

	if (array_audit_rule(item->kind) != ARRAY_AUDIT_AT_COMMIT)
		cm2_fatal("an installer reported item kind %d, which the audit "
		    "does not compare at commit", (int)item->kind);
	if (audit->phase != ARRAY_AUDIT_OPEN || audit->refusal != NULL)
		return;
	audit->refusal = changed_refusal(item->kind);
	audit->change_noted = true;
	audit->changed_bundle = audit->bundles - 1;
	audit->changed = *item;
	audit->before = before;
	audit->after = after;
}

void
array_audit_stopped(cm2_array_t *array)
{
	if (array->audit.phase == ARRAY_AUDIT_OPEN)
		audit_refuse(&array->audit, "stopped");
}

/*
 * A restore about to write an element: the one change made outside a
 * commit. It closes any window before it writes, so that no installer
 * reports its change as a bundle's, and advancing the count invalidates
 * every token. A restore that a later check refuses has invalidated them
 * too, which costs at most a refused application.
 */
void
array_audit_restoring(cm2_array_t *array)
{
	array->audit.restores++;
	array->audit.phase = ARRAY_AUDIT_NONE;
}

cm2_status_t
cm2_array_audit_begin(cm2_array_t *array, cm2_error_t *error)
{
	array_audit_t *audit = &array->audit;
	cm2_status_t status;

	if (array->run == CM2_ARRAY_FAILED)
		return (array_failure_status(array, error));
	status = array_drain_issued(array, error);
	if (status != CM2_OK)
		return (status);
	if (array->run != CM2_ARRAY_RUNNING)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "a stopped array opens no audit window"));

	audit->serial++;
	audit->kept = false;
	audit->phase = ARRAY_AUDIT_OPEN;
	audit->refusal = NULL;
	audit->change_noted = false;
	audit->first_cycle = array->next_issue;
	audit->bundles = 0;
	for (uint32_t s = 0; s < array->params.sections; s++)
		array_section_form(array, s, &audit->start_form[s]);
	return (CM2_OK);
}

const char *
cm2_array_audit_refusal(const cm2_array_t *array)
{
	if (array->audit.phase == ARRAY_AUDIT_NONE)
		return ("no-window");
	return (array->audit.refusal);
}

cm2_status_t
cm2_array_audit_end(cm2_array_t *array, cm2_array_audit_t *result,
    cm2_error_t *error)
{
	array_audit_t *audit = &array->audit;
	const char *refusal;
	cm2_status_t status;

	status = array_drain_issued(array, error);
	if (status != CM2_OK) {
		audit->phase = ARRAY_AUDIT_NONE;
		audit->kept = false;
		return (status);
	}

	refusal = cm2_array_audit_refusal(array);
	for (int kind = 0; refusal == NULL && kind < CM2_ARRAY_ITEM_KIND_COUNT;
	    kind++) {
		if (array_audit_rule((cm2_array_item_kind_t)kind) ==
		    ARRAY_AUDIT_AT_END)
			refusal = end_refusal(array,
			    (cm2_array_item_kind_t)kind);
	}

	result->quiet = refusal == NULL;
	result->first_cycle = audit->first_cycle;
	result->bundles = audit->bundles;
	result->refusal = refusal;
	result->token.window = audit->serial;
	result->token.end_cycle = array->next_issue;
	result->token.restores = audit->restores;
	audit->phase = ARRAY_AUDIT_NONE;
	audit->kept = result->quiet;
	if (result->quiet) {
		audit->kept_bundles = audit->bundles;
		audit->kept_token = result->token;
	} else {
		bzero(&result->token, sizeof(result->token));
	}
	return (CM2_OK);
}

bool
cm2_array_quiet_valid(const cm2_array_t *array,
    const cm2_array_quiet_token_t *token)
{
	const array_audit_t *audit = &array->audit;

	return (audit->kept && array->run == CM2_ARRAY_RUNNING &&
	    !array_trace_attached(array) &&
	    array->next_issue == token->end_cycle &&
	    audit->restores == token->restores &&
	    audit->kept_token.window == token->window &&
	    audit->kept_token.end_cycle == token->end_cycle &&
	    audit->kept_token.restores == token->restores);
}

bool
cm2_array_quiet_row_matches(const cm2_array_t *array,
    const cm2_array_quiet_token_t *token, uint32_t slot, uint32_t section,
    uint32_t lines)
{
	const array_audit_bundle_t *original;
	cm2_array_item_t written = {
		.kind = CM2_ARRAY_ITEM_WRITTEN,
		.field = CM2_ARRAY_WRITTEN_MEMORY,
		.section = section,
	};
	uint64_t was_written;
	uint32_t row;
	bool aliased;

	if (lines >> AUDIT_MADDR_LINES != 0)
		cm2_fatal("MADDR lines 0x%x are wider than the %d lines",
		    lines, AUDIT_MADDR_LINES);
	if (!cm2_array_quiet_valid(array, token) ||
	    slot >= array->audit.kept_bundles ||
	    section >= array->params.sections)
		return (false);
	original = &array->audit.window[slot];
	if ((original->records.clocked >> section & 1) == 0)
		return (false);
	if (!original->addresses_memory[section])
		return (true);

	row = memory_row_index(array->params.memory_bits, lines, &aliased);
	if (aliased != original->row_aliased[section])
		return (false);
	if (!array->engine_ops->rows_equal(array->engine, array,
	    array_section_range(array, section), original->row[section], row))
		return (false);
	written.row = original->row[section];
	was_written = array_read_item(array, &written);
	written.row = row;
	return (array_read_item(array, &written) == was_written);
}

/*
 * The fast path: the copies' bundles would each advance the cycle count
 * and the counts of the sections they clock and push their outputs, and
 * change nothing else. Each pipeline's form is written back under its
 * advanced count n, its i-th oldest output into entry (n + i) mod 3, so
 * that a later sample reads the outputs it would have read.
 */
static void
advance_past_copies(cm2_array_t *array, uint64_t count)
{
	const array_audit_t *audit = &array->audit;
	uint64_t cycles = count * audit->kept_bundles;

	for (uint32_t s = 0; s < array->params.sections; s++) {
		array_section_pipeline_t *pipeline = &array->section[s].pipeline;
		cm2_array_pipeline_form_t form;
		uint64_t clocks = 0;

		for (uint32_t j = 0; j < audit->kept_bundles; j++)
			clocks += audit->window[j].records.clocked >> s & 1;
		if (clocks == 0)
			continue;
		array_section_form(array, s, &form);
		pipeline->clocked += count * clocks;
		for (uint32_t i = 0; i < 3; i++)
			array_outputs_unpack(form.outputs[i],
			    &pipeline->recent[(pipeline->clocked + i) % 3]);
	}
	array_skip_cycles(array, cycles);
	array->generation++;
}

/*
 * Whether each bundle of the copy just audited left the pipeline forms of
 * the sections it clocked as the window's bundle did; a difference fails
 * the array.
 */
static cm2_status_t
compare_copy_outputs(cm2_array_t *array, const array_audit_bundle_t *window,
    uint32_t bundles, uint64_t copy, cm2_error_t *error)
{
	for (uint32_t j = 0; j < bundles; j++) {
		const array_audit_bundle_t *issued = &array->audit.window[j];

		ARRAY_FOREACH_CLOCKED(s, window[j].records.clocked) {
			if (forms_equal(&issued->form[s], &window[j].form[s]))
				continue;
			array_set_failed(array, CM2_ERR_INTERNAL, "quiet repeat: "
			    "copy %llu, bundle %u, section %u: the outputs "
			    "differ from the window's", (unsigned long long)copy,
			    j, s);
			return (cm2_error_set(error, CM2_ERR_INTERNAL, "%s",
			    array->failure));
		}
	}
	return (CM2_OK);
}

/*
 * The reference: issue each copy under an audit of its own, and compare
 * each of its bundles' pipeline forms with the window's, so that every
 * output a sample may read, the samples the caller reuses among them, is
 * the window's. A copy that is not quiet, or whose outputs differ, means
 * the caller's evaluation or row match was wrong, and the array fails
 * naming the copy and what differed.
 */
static cm2_status_t
issue_copies(cm2_array_t *array, const array_audit_bundle_t *window,
    uint32_t bundles, uint64_t count,
    const uint32_t (*lines)[CM2_ARRAY_PERIOD_MAX][CM2_ARRAY_MAX_SECTIONS],
    cm2_error_t *error)
{
	for (uint64_t copy = 0; copy < count; copy++) {
		cm2_array_audit_t audit;
		cm2_status_t status;

		status = cm2_array_audit_begin(array, error);
		for (uint32_t j = 0; status == CM2_OK && j < bundles; j++) {
			cm2_bundle_t bundle = window[j].records;
			cm2_array_issued_t marks;

			ARRAY_FOREACH_CLOCKED(s, bundle.clocked)
				bundle.section[s].fields.maddr = lines[copy][j][s];
			status = cm2_array_issue(array, &bundle, &marks, error);
		}
		if (status == CM2_OK)
			status = cm2_array_audit_end(array, &audit, error);
		if (status != CM2_OK)
			return (status);
		if (audit.quiet) {
			status = compare_copy_outputs(array, window, bundles,
			    copy, error);
			if (status != CM2_OK)
				return (status);
			continue;
		}
		if (array->audit.change_noted)
			array_set_failed(array, CM2_ERR_INTERNAL,
			    "quiet repeat: copy %llu, bundle %u: %s, element "
			    "kind %d field %u chip %u row %u section %u entry "
			    "%u: 0x%llx became 0x%llx",
			    (unsigned long long)copy,
			    array->audit.changed_bundle, audit.refusal,
			    (int)array->audit.changed.kind,
			    array->audit.changed.field,
			    array->audit.changed.chip,
			    array->audit.changed.row,
			    array->audit.changed.section,
			    array->audit.changed.entry,
			    (unsigned long long)array->audit.before,
			    (unsigned long long)array->audit.after);
		else
			array_set_failed(array, CM2_ERR_INTERNAL,
			    "quiet repeat: copy %llu is not quiet: %s",
			    (unsigned long long)copy, audit.refusal);
		return (cm2_error_set(error, CM2_ERR_INTERNAL, "%s",
		    array->failure));
	}
	return (CM2_OK);
}

cm2_status_t
cm2_array_quiet_repeat(cm2_array_t *array,
    const cm2_array_quiet_token_t *token, uint64_t count,
    const uint32_t (*lines)[CM2_ARRAY_PERIOD_MAX][CM2_ARRAY_MAX_SECTIONS],
    cm2_array_issued_t *issued, cm2_error_t *error)
{
	array_audit_t *audit = &array->audit;
	array_audit_bundle_t window[CM2_ARRAY_PERIOD_MAX];
	uint32_t bundles = audit->kept_bundles;
	uint64_t cycles_left = CM2_ARRAY_CYCLE_LIMIT - 1 - array->next_issue;
	cm2_status_t status = CM2_OK;

	if (!cm2_array_quiet_valid(array, token))
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "quiet repeat of a window whose token is not valid"));
	if (count == 0)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "quiet repeat of no copies"));
	if (bundles != 0 && count > cycles_left / bundles)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "quiet repeat of %llu copies of %u bundles would take the "
		    "cycle count to 2^63", (unsigned long long)count, bundles));

	if (cm2_fastpath_enabled(array->params.fastpaths,
	    CM2_FASTPATH_ARRAY_QUIET_REPEAT)) {
		advance_past_copies(array, count);
	} else {
		/* The copies' own audits replace the kept window. */
		bcopy(audit->window, window, bundles * sizeof(window[0]));
		status = issue_copies(array, window, bundles, count, lines,
		    error);
	}
	audit->kept = false;
	issued->run = array->run;
	issued->may_stop = false;
	issued->may_raise_error = false;
	issued->idle = false;
	return (status);
}

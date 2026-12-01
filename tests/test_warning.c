/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The warning log: store warnings kept with their cycle, core, digest
 * and text; a repeat of a core's last store digest not added; the first
 * CM2_WARNINGS_MAX entries kept and every warning counted; text cut to
 * one entry.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <cm2/sha256.h>

#include "core/warning.h"
#include "harness.h"

static cm2_sha256_digest_t
digest_of(uint32_t n, cm2_fastpath_set_t fastpaths)
{
	cm2_sha256_digest_t digest;

	cm2_sha256(&n, sizeof(n), fastpaths, &digest);
	return (digest);
}

/*
 * A warning is kept whole; a repeat of the same core's last digest is
 * not added, while the same digest on another core, or after another
 * digest on the same core, is.
 */
static void
test_store_dedupe(test_context_t *context)
{
	cm2_sha256_digest_t a = digest_of(1, context->fastpaths);
	cm2_sha256_digest_t b = digest_of(2, context->fastpaths);
	const cm2_warning_t *entry;
	cm2_warning_log_t log;
	bool counted;

	cm2_warning_log_init(&log);
	TEST_CHECK(context, cm2_warning_log_count(&log) == 0 &&
	    cm2_warning_log_entry(&log, 0) == NULL, "an empty log");
	counted = cm2_warning_log_add_store(&log, 7, 1, &a, "one");
	TEST_CHECK(context, counted, "the first warning is counted");
	entry = cm2_warning_log_entry(&log, 0);
	TEST_CHECK(context, entry != NULL && entry->cycle == 7 &&
	    entry->core == 1 && memcmp(&entry->digest, &a, sizeof(a)) == 0 &&
	    strcmp(entry->text, "one") == 0, "the entry holds what it was "
	    "given");
	counted = cm2_warning_log_add_store(&log, 8, 1, &a, "two");
	TEST_CHECK(context, !counted && cm2_warning_log_count(&log) == 1,
	    "the same core's last digest is not added again");
	counted = cm2_warning_log_add_store(&log, 9, 0, &a, "three");
	TEST_CHECK(context, counted, "the digest on another core is");
	counted = cm2_warning_log_add_store(&log, 10, 1, &b, "four");
	TEST_CHECK(context, counted, "another digest on the same core is");
	counted = cm2_warning_log_add_store(&log, 11, 1, &a, "five");
	TEST_CHECK(context, counted && cm2_warning_log_count(&log) == 4,
	    "and the first digest after it");
	TEST_CHECK(context, cm2_warning_log_entry(&log, 4) == NULL,
	    "no entry beyond the count");
}

/*
 * The log keeps the first CM2_WARNINGS_MAX warnings and counts the rest;
 * a text longer than an entry is cut and terminated.
 */
static void
test_log_full(test_context_t *context)
{
	char long_text[2 * CM2_WARNING_TEXT];
	const cm2_warning_t *entry;
	cm2_warning_log_t log;

	cm2_warning_log_init(&log);
	memset(long_text, 'x', sizeof(long_text) - 1);
	long_text[sizeof(long_text) - 1] = '\0';
	for (uint32_t n = 0; n < CM2_WARNINGS_MAX + 3; n++) {
		cm2_sha256_digest_t digest = digest_of(n, context->fastpaths);
		bool counted;

		counted = cm2_warning_log_add_store(&log, n, 0, &digest,
		    long_text);
		TEST_CHECK(context, counted, "warning %u is counted",
		    (unsigned int)n);
	}
	TEST_CHECK(context, cm2_warning_log_count(&log) ==
	    CM2_WARNINGS_MAX + 3, "every warning counted: %llu",
	    (unsigned long long)cm2_warning_log_count(&log));
	entry = cm2_warning_log_entry(&log, CM2_WARNINGS_MAX - 1);
	TEST_CHECK(context, entry != NULL && entry->cycle ==
	    CM2_WARNINGS_MAX - 1 && strlen(entry->text) ==
	    CM2_WARNING_TEXT - 1, "the last entry kept, its text cut");
	TEST_CHECK(context, cm2_warning_log_entry(&log, CM2_WARNINGS_MAX) ==
	    NULL, "warnings past the limit are counted, not kept");
}

static const test_case_t cases[] = {
	TEST_CASE(test_store_dedupe),
	TEST_CASE(test_log_full),
};

int
main(void)
{
	return (test_main("warning", cases, CM2_NITEMS(cases)));
}

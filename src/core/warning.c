/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The warning log (see warning.h).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <strings.h>

#include <cm2/sha256.h>

#include "core/internal.h"
#include "core/warning.h"

static void	add_entry(cm2_warning_log_t *log, uint64_t cycle, uint32_t core,
		    const cm2_sha256_digest_t *digest, const char *text);

void
cm2_warning_log_init(cm2_warning_log_t *log)
{
	bzero(log, sizeof(*log));
}

bool
cm2_warning_log_add_store(cm2_warning_log_t *log, uint64_t cycle,
    uint32_t core, const cm2_sha256_digest_t *digest, const char *text)
{
	if (core >= CM2_ARRAY_MAX_SECTIONS)
		cm2_fatal("a store warning about sequencer %u", (unsigned int)core);
	if (log->has_last_store[core] &&
	    bcmp(&log->last_store[core], digest, sizeof(*digest)) == 0)
		return (false);
	log->last_store[core] = *digest;
	log->has_last_store[core] = true;
	add_entry(log, cycle, core, digest, text);
	return (true);
}

void
cm2_warning_log_add_file(cm2_warning_log_t *log, uint64_t cycle,
    const cm2_sha256_digest_t *digest, const char *text)
{
	add_entry(log, cycle, 0, digest, text);
}

void
cm2_warning_log_add_machine(cm2_warning_log_t *log, uint64_t cycle,
    const char *text)
{
	cm2_sha256_digest_t none;

	bzero(&none, sizeof(none));
	add_entry(log, cycle, 0, &none, text);
}

/* Count a warning, and keep it while the log has room. */
static void
add_entry(cm2_warning_log_t *log, uint64_t cycle, uint32_t core,
    const cm2_sha256_digest_t *digest, const char *text)
{
	cm2_warning_t *entry;

	if (log->count < CM2_WARNINGS_MAX) {
		entry = &log->entry[log->count];
		bzero(entry, sizeof(*entry));
		entry->cycle = cycle;
		entry->digest = *digest;
		entry->core = core;
		(void)snprintf(entry->text, sizeof(entry->text), "%s", text);
	}
	log->count++;
}

uint64_t
cm2_warning_log_count(const cm2_warning_log_t *log)
{
	return (log->count);
}

const cm2_warning_t *
cm2_warning_log_entry(const cm2_warning_log_t *log, uint64_t i)
{
	if (i >= log->count || i >= CM2_WARNINGS_MAX)
		return (NULL);
	return (&log->entry[i]);
}

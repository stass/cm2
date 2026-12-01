/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * A machine's warning log: the warnings a run draws without stopping,
 * such as a control store the known-contents table does not hold, or a
 * part the configuration leaves without a model.
 *
 * A guest can draw warnings without end (it can load store after store),
 * so the log keeps the first CM2_WARNINGS_MAX entries and only counts the
 * rest; its size is fixed and it allocates nothing. A store warning
 * whose digest equals the last one warned about for the same core is
 * not added again, so a guest that restarts one store repeatedly adds
 * one entry. The log is a diagnostic of the run, not machine state.
 */

#ifndef CM2_CORE_WARNING_H
#define CM2_CORE_WARNING_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/bundle.h>
#include <cm2/sha256.h>

#define CM2_WARNINGS_MAX	64	/* entries kept */
#define CM2_WARNING_TEXT	160	/* one line, NUL included */

/* One warning: what it is about and a one-line text naming it. */
typedef struct cm2_warning {
	uint64_t		cycle;		/* the issue cycle it arose at */
	cm2_sha256_digest_t	digest;		/* the store's or file's */
	uint32_t		core;		/* the sequencer it is about */
	char			text[CM2_WARNING_TEXT];
} cm2_warning_t;

typedef struct cm2_warning_log {
	cm2_warning_t		entry[CM2_WARNINGS_MAX];
	uint64_t		count;		/* warned, kept or not */
	/* the digest of the last store warned about for each core */
	cm2_sha256_digest_t	last_store[CM2_ARRAY_MAX_SECTIONS];
	bool			has_last_store[CM2_ARRAY_MAX_SECTIONS];
} cm2_warning_log_t;

/* Start an empty log. */
void		cm2_warning_log_init(cm2_warning_log_t *log);

/*
 * Warn about core's control store, whose digest is digest, with text
 * (truncated to one entry's text): counted, and kept while the log has
 * room, unless digest equals the last store digest warned about for
 * core. Returns whether the warning was counted. A core at or above
 * CM2_ARRAY_MAX_SECTIONS is a bug in the caller and stops through
 * cm2_fatal().
 */
bool		cm2_warning_log_add_store(cm2_warning_log_t *log,
		    uint64_t cycle, uint32_t core,
		    const cm2_sha256_digest_t *digest, const char *text);

/*
 * Warn about an input file, whose SHA-256 is digest, with text (truncated
 * to one entry's text): counted, and kept while the log has room. A file
 * names no sequencer, so the entry's core is 0. Every call is counted:
 * a file is loaded once per call of its loader.
 */
void		cm2_warning_log_add_file(cm2_warning_log_t *log,
		    uint64_t cycle, const cm2_sha256_digest_t *digest,
		    const char *text);

/*
 * Warn about the machine itself, such as a part its configuration
 * leaves without a model, with text: counted, and kept while the log has
 * room. It names no input file and no sequencer, so its digest is zero
 * and its core 0.
 */
void		cm2_warning_log_add_machine(cm2_warning_log_t *log,
		    uint64_t cycle, const char *text);

/* The warnings counted, those not kept included. */
uint64_t	cm2_warning_log_count(const cm2_warning_log_t *log);

/* Warning i, or NULL when i is not among the entries kept. */
const cm2_warning_t *cm2_warning_log_entry(const cm2_warning_log_t *log,
		    uint64_t i);

#endif /* CM2_CORE_WARNING_H */

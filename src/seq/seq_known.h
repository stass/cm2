/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Known control-store contents: the rewrite with which the loader selects
 * the dispatch cycle, and the digests of a layout under each choice.
 *
 * The word at address 13 jumps to one of the dispatch cycles at addresses
 * 14 to 18. Before it starts the sequencer, the host loader can rewrite
 * that word to select another cycle: it replaces the word's literal, the
 * second 32-bit word, with the target address and flips the parity bit
 * when the new word needs it (companion section 6; ARC611
 * etc.sun4/coldboot-paris, static analysis). A store the loader wrote is
 * therefore the image's layout with address 13 rewritten to one of five
 * targets, and the known-contents table holds a digest for each.
 * seq_known_select_dispatch() is the one place that rewrite is written,
 * for the table's digests and for the loader cm2 runs.
 */

#ifndef CM2_SEQ_SEQ_KNOWN_H
#define CM2_SEQ_SEQ_KNOWN_H

#include <stddef.h>
#include <stdint.h>

#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/microcode.h>
#include <cm2/sha256.h>

/* The address whose jump selects the dispatch cycle. */
#define SEQ_DISPATCH_SELECT_ADDRESS	13
/*
 * The dispatch cycles the loader can select, at addresses 14 to 18; the
 * timer loop at 19 is not among the choices.
 */
#define SEQ_DISPATCH_FIRST		14
#define SEQ_DISPATCH_COUNT		5

/*
 * The digests of one layout with address 13 rewritten to jump to each
 * dispatch cycle: cycle[i] for the cycle at SEQ_DISPATCH_FIRST + i.
 * written is the i whose rewritten word equals the word the layout holds
 * at address 13, so that cycle[written] is the digest of the layout as
 * written; -1 when no rewrite gives that word, as for a literal with bits
 * besides the target or an unused address 13.
 */
typedef struct seq_known_digests {
	cm2_sha256_digest_t	cycle[SEQ_DISPATCH_COUNT];
	int			written;
} seq_known_digests_t;

/*
 * One entry of the known-contents table: a known image's layout, by the
 * image's SHA-256 in the asset table and the layout, with the digest of
 * the store under each dispatch cycle, cycle_hex[i] for the cycle at
 * SEQ_DISPATCH_FIRST + i, in lowercase hexadecimal as cm2-assets -K
 * prints it.
 */
typedef struct seq_known_entry {
	const char	*image_sha256_hex;
	cm2_layout_t	 layout;
	const char	*cycle_hex[SEQ_DISPATCH_COUNT];
} seq_known_entry_t;

/* What identifying a store's digest against a table finds. */
typedef enum seq_known_verdict {
	SEQ_KNOWN_MATCH,	/* a known layout, the configured one */
	SEQ_KNOWN_OTHER_LAYOUT,	/* a known layout the FPUs contradict */
	SEQ_KNOWN_UNKNOWN	/* no entry holds the digest */
} seq_known_verdict_t;

/* The entry and dispatch cycle a known digest names. */
typedef struct seq_known_identity {
	const seq_known_entry_t	*entry;		/* NULL when unknown */
	uint32_t		 dispatch_cycle; /* 14 to 18, or 0 */
} seq_known_identity_t;

/*
 * The known-contents table of this build: *count entries, the digests
 * of the known images' layouts as the loader writes them.
 */
const seq_known_entry_t *seq_known_table(size_t *count);

/*
 * Identify digest against table[0..count - 1] for a machine whose FPUs
 * take the configured layout: the entry and dispatch cycle that hold the
 * digest, and whether the entry's layout is the configured one. Pure.
 */
seq_known_verdict_t seq_known_identify(const seq_known_entry_t *table,
		    size_t count, const cm2_sha256_digest_t *digest,
		    cm2_layout_t configured, seq_known_identity_t *identity);

/*
 * Rewrite *word to jump to target, as the loader does: the literal holds
 * target, and the parity bit makes the 128 bits odd. A target outside the
 * dispatch cycles is a bug in cm2 and stops the process.
 */
void		seq_known_select_dispatch(cm2_microword_t *word,
		    uint32_t target);

/*
 * The five digests of a layout of a parsed image. Fails only with
 * CM2_ERR_NOMEM, leaving *digests unchanged.
 */
cm2_status_t	seq_known_layout_digests(const cm2_cs_image_t *image,
		    cm2_layout_t layout, cm2_fastpath_set_t fastpaths,
		    seq_known_digests_t *digests, cm2_error_t *error);

#endif /* CM2_SEQ_SEQ_KNOWN_H */

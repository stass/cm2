/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The control store: 65,536 raw words, the words UA<15:0> can name, and
 * their decoded copies.
 *
 * seq_store_write() is the only writer of either array, and it leaves
 * the decoded copy of the word it writes equal to microword_decode() of
 * the raw word, so every decoded copy always is (invariant S1); the
 * host's UCCSD path, the native loader and snapshot restore all reach
 * the store through it. The store's struct is defined here and nowhere
 * else, so no other file can reach its arrays but through these
 * functions; readers take const pointers from seq_store_raw() and
 * seq_store_decoded(). A fetch takes the decoded copy under the fast
 * path microword-predecode and decodes the raw word otherwise, so the
 * toggled runs compare the two. The fetch index is a 16-bit address over
 * 65,536 entries and cannot leave the store.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <strings.h>

#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/microcode.h>
#include <cm2/sha256.h>

#include "seq/microword.h"
#include "seq/seq.h"

_Static_assert(CM2_CONTROL_STORE_WORDS == UINT16_MAX + 1,
    "a 16-bit micro-address names every word of the store");

struct seq_store {
	cm2_microword_t	*raw;		/* CM2_CONTROL_STORE_WORDS entries */
	microword_t	*decoded;	/* same count */
	bool		 dirty;		/* written since its identity check */
};

size_t
seq_store_bytes(void)
{
	return (sizeof(seq_store_t) + (size_t)CM2_CONTROL_STORE_WORDS *
	    (sizeof(cm2_microword_t) + sizeof(microword_t)));
}

/*
 * The store holds the zero word everywhere, as the loader leaves unused
 * addresses, and its decoded copy is that word's decode.
 */
seq_store_t *
seq_store_create(void)
{
	cm2_microword_t zero_word;
	microword_t zero_decoded;
	seq_store_t *store;

	store = calloc(1, sizeof(*store));
	if (store == NULL)
		return (NULL);
	store->raw = calloc(CM2_CONTROL_STORE_WORDS, sizeof(*store->raw));
	store->decoded = malloc(CM2_CONTROL_STORE_WORDS *
	    sizeof(*store->decoded));
	if (store->raw == NULL || store->decoded == NULL) {
		seq_store_destroy(store);
		return (NULL);
	}
	bzero(&zero_word, sizeof(zero_word));
	microword_decode(&zero_word, &zero_decoded);
	for (uint32_t a = 0; a < CM2_CONTROL_STORE_WORDS; a++)
		store->decoded[a] = zero_decoded;
	store->dirty = true;
	return (store);
}

void
seq_store_destroy(seq_store_t *store)
{
	if (store == NULL)
		return;
	free(store->raw);
	free(store->decoded);
	free(store);
}

/*
 * A word equal to the one stored keeps its decoded copy, which is
 * already that word's decode (S1); a restore writes every word of the
 * store, most of them unchanged. Every write marks the store dirty.
 *
 * Skipping the equal word is not a fast path, so it has no off switch:
 * it leaves the store in exactly the state the write would, raw and
 * decoded byte for byte, because microword_decode() is a function of
 * the raw word alone and S1 holds by construction, this being the only
 * writer. Were S1 ever broken, the fetch's microword-predecode toggle,
 * which decodes the raw word with the fast path off, would show it
 * whether or not a write was skipped.
 */
void
seq_store_write(seq_store_t *store, uint16_t address,
    const cm2_microword_t *raw)
{
	if (bcmp(&store->raw[address], raw, sizeof(*raw)) != 0) {
		store->raw[address] = *raw;
		microword_decode(raw, &store->decoded[address]);
	}
	store->dirty = true;
}

bool
seq_store_dirty(const seq_store_t *store)
{
	return (store->dirty);
}

void
seq_store_identified(seq_store_t *store)
{
	store->dirty = false;
}

const cm2_microword_t *
seq_store_raw(const seq_store_t *store)
{
	return (store->raw);
}

const microword_t *
seq_store_decoded(const seq_store_t *store)
{
	return (store->decoded);
}

cm2_status_t
seq_store_digest(const seq_store_t *store, cm2_fastpath_set_t fastpaths,
    cm2_sha256_digest_t *digest, cm2_error_t *error)
{
	return (cm2_microword_sha256(store->raw,
	    CM2_CONTROL_STORE_WORDS, fastpaths, digest, error));
}

const microword_t *
seq_fetch(const seq_memories_view_t *mem, uint16_t address,
    cm2_fastpath_set_t fastpaths, microword_t *scratch)
{
	if (cm2_fastpath_enabled(fastpaths, CM2_FASTPATH_MICROWORD_PREDECODE))
		return (&mem->decoded[address]);
	microword_decode(&mem->raw[address], scratch);
	return (scratch);
}

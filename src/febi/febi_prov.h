/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Provenance: the set of registry inferences a stored value or a signal
 * rests on.
 *
 * The FEBI records an inference when a result uses a value that rests on
 * it, not when the value is made. A value made without a guest access
 * (construction, the sampling of a FIFO line into a CSR latch, the
 * metadata of an issued transaction) therefore carries the inferences it
 * rests on in a febi_prov_t until a guest read, an interrupt request or a
 * transfer uses it. A value made by an access that recorded its
 * inferences there and then carries nothing more: the record already
 * names them, and in strict mode that access stopped instead. The one
 * exception is a value whose register rule says what formed it: R0 after
 * a write that breaks a claim keeps resting on nexus-access-control,
 * which installed its fields (design-febi.md 8.2), so every later
 * decision through R0 rests on that entry too, a strict unit restored
 * from the state included.
 *
 * A set is a bitmap over cm2_inference_t; it holds no CM2_INFERENCE_NONE
 * and no identifier past the registry, which febi_prov_valid() checks for
 * restored state.
 */

#ifndef CM2_FEBI_PROV_H
#define CM2_FEBI_PROV_H

#include <stdbool.h>
#include <stdint.h>
#include <strings.h>

#include <cm2/error.h>
#include <cm2/inference.h>

#include "core/schema.h"

#define FEBI_PROV_WORDS		((CM2_INFERENCE_COUNT + 63) / 64)

/*
 * A set's saved encoding: a 2-byte count n, then n increasing 2-byte
 * identifiers, each least significant byte first. The identifiers are
 * the registry's, which only grows, so an encoding stays valid as
 * entries are added; the longest holds every entry but NONE.
 */
#define FEBI_PROV_MAX_BYTES	(2 + 2 * ((size_t)CM2_INFERENCE_COUNT - 1))

typedef struct febi_prov {
	uint64_t	word[FEBI_PROV_WORDS];
} febi_prov_t;

/* The empty set. */
static inline febi_prov_t
febi_prov_none(void)
{
	febi_prov_t prov = { { 0 } };

	return (prov);
}

/* Add one inference; it must be a registry entry other than NONE. */
static inline void
febi_prov_add(febi_prov_t *prov, cm2_inference_t inference)
{
	unsigned int id = (unsigned int)inference;

	prov->word[id / 64] |= UINT64_C(1) << (id % 64);
}

/* Remove one inference; it must be a registry entry other than NONE. */
static inline void
febi_prov_remove(febi_prov_t *prov, cm2_inference_t inference)
{
	unsigned int id = (unsigned int)inference;

	prov->word[id / 64] &= ~(UINT64_C(1) << (id % 64));
}

/* The set holding one inference. */
static inline febi_prov_t
febi_prov_of(cm2_inference_t inference)
{
	febi_prov_t prov = febi_prov_none();

	febi_prov_add(&prov, inference);
	return (prov);
}

/* Add every member of from to into. */
static inline void
febi_prov_merge(febi_prov_t *into, febi_prov_t from)
{
	for (unsigned int i = 0; i < FEBI_PROV_WORDS; i++)
		into->word[i] |= from.word[i];
}

static inline bool
febi_prov_empty(febi_prov_t prov)
{
	for (unsigned int i = 0; i < FEBI_PROV_WORDS; i++) {
		if (prov.word[i] != 0)
			return (false);
	}
	return (true);
}

/* Whether two sets have the same members. */
static inline bool
febi_prov_equal(febi_prov_t a, febi_prov_t b)
{
	return (bcmp(a.word, b.word, sizeof(a.word)) == 0);
}

static inline bool
febi_prov_has(febi_prov_t prov, cm2_inference_t inference)
{
	unsigned int id = (unsigned int)inference;

	return ((prov.word[id / 64] >> (id % 64) & 1) != 0);
}

/*
 * Whether every member is a registry entry: neither CM2_INFERENCE_NONE nor
 * an identifier at or past CM2_INFERENCE_COUNT.
 */
static inline bool
febi_prov_valid(febi_prov_t prov)
{
	for (unsigned int id = 0; id < 64 * FEBI_PROV_WORDS; id++) {
		bool member = (prov.word[id / 64] >> (id % 64) & 1) != 0;

		if (member && (id == CM2_INFERENCE_NONE ||
		    id >= CM2_INFERENCE_COUNT))
			return (false);
	}
	return (true);
}

/*
 * Write a set's encoding, for the state schema's generated encoders.
 * The set must be valid (febi_prov_valid()), as every state's is.
 */
void		febi_prov_encode(const febi_prov_t *prov,
		    const cm2_schema_writer_t *writer);

/*
 * Read a set's encoding through the schema reader's decoders, refusing
 * with CM2_ERR_INVALID a count larger than the registry or the bytes
 * left, and identifiers not increasing, 0 or not below
 * CM2_INFERENCE_COUNT, so every set has exactly one encoding. The
 * message names no element; the caller puts its path in front.
 */
cm2_status_t	febi_prov_parse(cm2_schema_reader_t *reader,
		    febi_prov_t *prov, cm2_error_t *error);

/*
 * Step over a set's encoding, accepting exactly what febi_prov_parse()
 * accepts and refusing the rest as it does. A parameter preflight uses
 * it to find what follows the set; refusing where the parse would keeps
 * the preflight from comparing a parameter at bytes a broken list moved.
 */
cm2_status_t	febi_prov_skip(cm2_schema_reader_t *reader,
		    cm2_error_t *error);

#endif /* CM2_FEBI_PROV_H */

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Microcode: raw microwords, control-store images, symbol files, and the
 * text forms of a microword.
 *
 * A control-store image (paris-ucode.cs) holds a pool of 128-bit
 * microwords and two maps from the 65,536 control-store addresses to pool
 * words: the primary layout, built for the WTL3132 and loaded on machines
 * without a WTL3164, and the alternate layout, built for the WTL3164. Its
 * symbol file (paris-ucode.mis) names each routine with its dispatch code
 * and its addresses in each layout.
 *
 * Both files are untrusted input. The parsers check every count and offset
 * before using it, never recurse, and refuse a bad file with a one-line
 * diagnostic that names no path and quotes input text through cm2_quote().
 */

#ifndef CM2_MICROCODE_H
#define CM2_MICROCODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/cdefs.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/sha256.h>

CM2_BEGIN_DECLS

/*
 * One 128-bit microword: bit b is bit (b % 32) of word[b / 32]. Word k is
 * the k-th word the host writes to the control-store data register, and
 * halfwords 2k (bits 15:0) and 2k + 1 (bits 31:16) of the word in an
 * image's pool. Every value is a valid microword; one the sources do not
 * define decodes with faults.
 */
typedef struct cm2_microword {
	uint32_t	word[4];
} cm2_microword_t;

/* The control store's size: the words UA<15:0> address. */
#define CM2_CONTROL_STORE_WORDS	65536

/* Bytes of a microword serialized for hashing: words 0-3, little-endian. */
#define CM2_MICROWORD_BYTES	16

typedef enum cm2_layout {
	CM2_LAYOUT_PRIMARY,	/* built for the WTL3132; no WTL3164 */
	CM2_LAYOUT_ALTERNATE,	/* built for the WTL3164 */
	CM2_LAYOUT_COUNT
} cm2_layout_t;

/*
 * The largest image: three counts, two maps of 65,536 pool indices, and
 * the 131,072 words the two maps can name, eight halfwords each.
 */
#define CM2_CS_IMAGE_MAX_BYTES	2621452
/* The largest symbol file. */
#define CM2_SYMBOLS_MAX_BYTES	1048576
/* A buffer of this size holds any description or explanation whole. */
#define CM2_MICROWORD_TEXT_MAX	2048

/* A map entry for an address the layout does not use. */
#define CM2_CS_UNUSED		UINT32_C(0xffffffff)

/*
 * A control-store image parsed in place: the pointers lie inside the
 * bytes it was parsed from, which must outlive it. Read-only to callers.
 */
typedef struct cm2_cs_image {
	/* Per layout: 65,536 little-endian pool indices. */
	const uint8_t	*map[CM2_LAYOUT_COUNT];
	const uint8_t	*pool;		/* nwords words, 16 bytes each */
	uint32_t	 nwords;
	uint32_t	 used[CM2_LAYOUT_COUNT];	/* addresses mapped */
} cm2_cs_image_t;

/*
 * Validate size bytes as a control-store image and describe it in *image.
 * On failure *image is zeroed and the status is CM2_ERR_INVALID, with a
 * message naming the part and the numbers that are wrong. Allocates
 * nothing.
 */
cm2_status_t	cm2_cs_image_parse(const uint8_t *bytes, size_t size,
		    cm2_cs_image_t *image, cm2_error_t *error);

/*
 * The word at address in layout: true and the pool word at a mapped
 * address, false and the all-zero word, which the loader writes there, at
 * an unused one. *pool_index, when pool_index is not NULL, receives the
 * pool index or CM2_CS_UNUSED. A layout or address out of range is a bug
 * in the caller and stops the process.
 */
bool		cm2_cs_image_word(const cm2_cs_image_t *image,
		    cm2_layout_t layout, uint32_t address,
		    cm2_microword_t *word, uint32_t *pool_index);

/*
 * The layout the loader chooses for an FPU population: the alternate one
 * for WTL3164 FPUs, the primary one otherwise.
 */
cm2_layout_t	cm2_layout_for_fpu(cm2_fpu_t fpu);

/* "primary" or "alternate". */
const char	*cm2_layout_name(cm2_layout_t layout);

/*
 * The SHA-256 of count microwords, each serialized as words 0 to 3 in
 * little-endian order. count is at most CM2_CONTROL_STORE_WORDS; words may
 * be NULL only when count is 0. Fails only with CM2_ERR_NOMEM, leaving
 * *digest unchanged.
 */
cm2_status_t	cm2_microword_sha256(const cm2_microword_t *words,
		    size_t count, cm2_fastpath_set_t fastpaths,
		    cm2_sha256_digest_t *digest, cm2_error_t *error);

/*
 * The 65,536 words the loader writes for a layout, into words: the pool
 * word at each mapped address and the all-zero word at each unused one.
 * Cannot fail; a layout out of range is a bug in the caller and stops the
 * process.
 */
void		cm2_layout_words(const cm2_cs_image_t *image,
		    cm2_layout_t layout,
		    cm2_microword_t words[CM2_CONTROL_STORE_WORDS]);

/*
 * The digest of a layout: cm2_microword_sha256() of the words
 * cm2_layout_words() gives. Fails only with
 * CM2_ERR_NOMEM, leaving *digest unchanged.
 */
cm2_status_t	cm2_layout_digest(const cm2_cs_image_t *image,
		    cm2_layout_t layout, cm2_fastpath_set_t fastpaths,
		    cm2_sha256_digest_t *digest, cm2_error_t *error);

/*
 * Render a microword's present fields ("NAME=VALUE(MNEMONIC)", separated
 * by spaces) or its faults (clauses separated by "; ", empty for a word
 * without one), writing at most size bytes including the NUL. Return the
 * length the whole text needs, as snprintf() does.
 */
size_t		cm2_microword_describe(const cm2_microword_t *word,
		    char *text, size_t size);
size_t		cm2_microword_explain(const cm2_microword_t *word,
		    char *text, size_t size);

/* Where a routine lies in one layout; all four 0 when it is absent. */
typedef struct cm2_routine_place {
	uint32_t	imp_entry;	/* the IMP inline entry, or 0 */
	uint32_t	after_pops;	/* entry after the FIFO pops, or 0 */
	uint32_t	first;		/* first address */
	uint32_t	last;		/* below first: occupies no address */
	bool		present;	/* any of the four is nonzero */
} cm2_routine_place_t;

/* One entry of a symbol file. */
typedef struct cm2_routine {
	const char		*name;		/* printable ASCII, with NUL */
	uint32_t		 properties;	/* the properties word */
	uint32_t		 dispatch;	/* the dispatch code, 0: none */
	cm2_routine_place_t	 place[CM2_LAYOUT_COUNT];
} cm2_routine_t;

typedef struct cm2_symbols cm2_symbols_t;	/* opaque */

/*
 * Parse size bytes as a symbol file. On success the caller owns
 * *symbolsp and releases it with cm2_symbols_free(); routine pointers and
 * names stay valid until then. On failure *symbolsp is NULL and the status
 * is CM2_ERR_INVALID or CM2_ERR_NOMEM.
 */
cm2_status_t	cm2_symbols_parse(const uint8_t *bytes, size_t size,
		    cm2_symbols_t **symbolsp, cm2_error_t *error);

/* Release a parsed symbol file; NULL is accepted. */
void		cm2_symbols_free(cm2_symbols_t *symbols);

/* The number of routines. */
size_t		cm2_symbols_count(const cm2_symbols_t *symbols);

/*
 * The routine at index, in file order; index must be below
 * cm2_symbols_count().
 */
const cm2_routine_t	*cm2_symbols_at(const cm2_symbols_t *symbols,
			    size_t index);

/* The routine with this name, or NULL. */
const cm2_routine_t	*cm2_symbols_find(const cm2_symbols_t *symbols,
			    const char *name);

/* The routine whose range in layout holds address, or NULL. */
const cm2_routine_t	*cm2_symbols_containing(
			    const cm2_symbols_t *symbols, cm2_layout_t layout,
			    uint32_t address);

/*
 * The two lookups an observer of a run uses. Each returns a name and
 * nothing else, so no code, address or range of a routine reaches the
 * observer.
 */

/*
 * The name of the routine whose range in layout holds address, or NULL;
 * valid while symbols is.
 */
const char	*cm2_symbols_name_containing(const cm2_symbols_t *symbols,
		    cm2_layout_t layout, uint32_t address);

/*
 * The name of the routine whose dispatch code is code, or NULL when no
 * routine has it, code 0 and codes of 4,096 or more included; valid
 * while symbols is. One look in the index by code the parse builds.
 */
const char	*cm2_symbols_name_of_code(const cm2_symbols_t *symbols,
		    uint32_t code);

CM2_END_DECLS

#endif /* CM2_MICROCODE_H */

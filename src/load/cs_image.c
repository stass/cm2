/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The control-store image (paris-ucode.cs) and the layout digest.
 *
 * An image has three parts, each a little-endian 32-bit count followed by
 * that many little-endian items: the primary map and the alternate map,
 * 65,536 pool indices each (0xFFFFFFFF for an unused address), and the
 * pool, eight 16-bit halfwords per microword, halfword 2k holding bits
 * 15:0 of word k and halfword 2k + 1 bits 31:16 [S-WRITER, S-ASM in the
 * field table; manual 15.2]. The two maps can name at most 131,072
 * distinct words, which bounds the pool and so the file.
 *
 * The parser validates in place and allocates nothing: it checks each
 * count and each offset before reading what it describes, with sizes
 * already bounded by the previous step, so no sum can wrap; then it checks
 * every map entry against the pool. The image it returns points into the
 * caller's bytes. Byte order is explicit in every read, so a big-endian
 * host reads the same image.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#include <cm2/fastpath.h>
#include <cm2/microcode.h>
#include <cm2/sha256.h>

#include "core/internal.h"

/* Addresses per map, and the bytes of a map with its count. */
#define MAP_ENTRIES		CM2_CONTROL_STORE_WORDS
#define COUNT_BYTES		4
#define MAP_BYTES		((size_t)MAP_ENTRIES * 4)
#define HALFWORDS_PER_WORD	8
/* The most distinct words two maps can name. */
#define MAX_POOL_WORDS		(2 * (uint32_t)MAP_ENTRIES)

static uint32_t	read_le32(const uint8_t *bytes);
static uint16_t	read_le16(const uint8_t *bytes);
static void	check_layout(cm2_layout_t layout);
static cm2_status_t refuse(cm2_cs_image_t *image, cm2_error_t *error,
		    const char *format, ...) CM2_PRINTFLIKE(3, 4);
static void	serialize_word(const cm2_microword_t *word, uint8_t *out);

cm2_status_t
cm2_cs_image_parse(const uint8_t *bytes, size_t size, cm2_cs_image_t *image,
    cm2_error_t *error)
{
	static const char *const map_names[CM2_LAYOUT_COUNT] = {
		[CM2_LAYOUT_PRIMARY] = "primary map",
		[CM2_LAYOUT_ALTERNATE] = "alternate map",
	};
	uint32_t pool_halfwords, pool_words;
	size_t offset = 0;

	bzero(image, sizeof(*image));
	if (size < 3 * COUNT_BYTES)
		return (refuse(image, error, "control-store image: %zu bytes, "
		    "too short for its three counts", size));
	if (size > CM2_CS_IMAGE_MAX_BYTES)
		return (refuse(image, error, "control-store image: %zu bytes, "
		    "more than %d", size, CM2_CS_IMAGE_MAX_BYTES));

	/* The two maps: a count of 65,536 and as many 32-bit entries. */
	for (int layout = 0; layout < CM2_LAYOUT_COUNT; layout++) {
		uint32_t count;

		if (size - offset < COUNT_BYTES)
			return (refuse(image, error, "control-store image: "
			    "truncated before the %s count",
			    map_names[layout]));
		count = read_le32(bytes + offset);
		if (count != MAP_ENTRIES)
			return (refuse(image, error, "control-store image: the "
			    "%s has %u entries, not %d", map_names[layout],
			    (unsigned int)count, MAP_ENTRIES));
		offset += COUNT_BYTES;
		if (size - offset < MAP_BYTES)
			return (refuse(image, error, "control-store image: the "
			    "%s runs past the end of the file",
			    map_names[layout]));
		image->map[layout] = bytes + offset;
		offset += MAP_BYTES;
	}

	/* The pool: whole microwords, no more than the maps can name. */
	if (size - offset < COUNT_BYTES)
		return (refuse(image, error, "control-store image: truncated "
		    "before the pool count"));
	pool_halfwords = read_le32(bytes + offset);
	offset += COUNT_BYTES;
	if (pool_halfwords % HALFWORDS_PER_WORD != 0)
		return (refuse(image, error, "control-store image: the pool "
		    "holds %u halfwords, not a whole number of microwords",
		    (unsigned int)pool_halfwords));
	pool_words = pool_halfwords / HALFWORDS_PER_WORD;
	if (pool_words > MAX_POOL_WORDS)
		return (refuse(image, error, "control-store image: the pool "
		    "holds %u microwords, more than the maps can name (%u)",
		    (unsigned int)pool_words, (unsigned int)MAX_POOL_WORDS));
	if (size - offset != (size_t)pool_words * CM2_MICROWORD_BYTES)
		return (refuse(image, error, "control-store image: the pool "
		    "of %u microwords needs %zu bytes, the file has %zu after "
		    "the counts and maps", (unsigned int)pool_words,
		    (size_t)pool_words * CM2_MICROWORD_BYTES, size - offset));
	image->pool = bytes + offset;
	image->nwords = pool_words;

	/* Every map entry names a pool word or no word. */
	for (int layout = 0; layout < CM2_LAYOUT_COUNT; layout++) {
		for (uint32_t address = 0; address < MAP_ENTRIES; address++) {
			uint32_t index = read_le32(image->map[layout] +
			    (size_t)address * 4);

			if (index == CM2_CS_UNUSED)
				continue;
			if (index >= pool_words)
				return (refuse(image, error, "control-store "
				    "image: %s address %u names pool word %u "
				    "of %u", map_names[layout],
				    (unsigned int)address, (unsigned int)index,
				    (unsigned int)pool_words));
			image->used[layout]++;
		}
	}
	return (CM2_OK);
}

bool
cm2_cs_image_word(const cm2_cs_image_t *image, cm2_layout_t layout,
    uint32_t address, cm2_microword_t *word, uint32_t *pool_index)
{
	const uint8_t *halfwords;
	uint32_t index;

	check_layout(layout);
	if (address >= MAP_ENTRIES)
		cm2_fatal("control-store address %u out of range",
		    (unsigned int)address);

	/* The parser checked every entry, but trust only the bounds. */
	index = read_le32(image->map[layout] + (size_t)address * 4);
	if (pool_index != NULL)
		*pool_index = index;
	if (index == CM2_CS_UNUSED || index >= image->nwords) {
		bzero(word, sizeof(*word));
		if (pool_index != NULL)
			*pool_index = CM2_CS_UNUSED;
		return (false);
	}

	halfwords = image->pool + (size_t)index * CM2_MICROWORD_BYTES;
	for (int k = 0; k < 4; k++)
		word->word[k] = (uint32_t)read_le16(halfwords + 4 * k) |
		    ((uint32_t)read_le16(halfwords + 4 * k + 2) << 16);
	return (true);
}

cm2_layout_t
cm2_layout_for_fpu(cm2_fpu_t fpu)
{
	switch (fpu) {
	case CM2_FPU_WTL3164:
		return (CM2_LAYOUT_ALTERNATE);
	case CM2_FPU_NONE:
	case CM2_FPU_WTL3132:
		return (CM2_LAYOUT_PRIMARY);
	}
	cm2_fatal("FPU population %d out of range", (int)fpu);
}

const char *
cm2_layout_name(cm2_layout_t layout)
{
	check_layout(layout);
	return (layout == CM2_LAYOUT_PRIMARY ? "primary" : "alternate");
}

cm2_status_t
cm2_microword_sha256(const cm2_microword_t *words, size_t count,
    cm2_fastpath_set_t fastpaths, cm2_sha256_digest_t *digest,
    cm2_error_t *error)
{
	uint8_t *serialized;

	/* A larger count is a bug in the caller, which bounds the buffer. */
	if (count > CM2_CONTROL_STORE_WORDS)
		cm2_fatal("%zu microwords to digest, more than %d", count,
		    CM2_CONTROL_STORE_WORDS);
	if (count > 0 && words == NULL)
		cm2_fatal("microword digest of %zu words from NULL", count);

	serialized = malloc(count > 0 ? count * CM2_MICROWORD_BYTES : 1);
	if (serialized == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "no memory to serialize %zu microwords", count));
	for (size_t i = 0; i < count; i++)
		serialize_word(&words[i], serialized + i * CM2_MICROWORD_BYTES);
	cm2_sha256(serialized, count * CM2_MICROWORD_BYTES, fastpaths, digest);
	free(serialized);
	return (CM2_OK);
}

void
cm2_layout_words(const cm2_cs_image_t *image, cm2_layout_t layout,
    cm2_microword_t words[CM2_CONTROL_STORE_WORDS])
{
	check_layout(layout);
	for (uint32_t address = 0; address < CM2_CONTROL_STORE_WORDS;
	    address++)
		(void)cm2_cs_image_word(image, layout, address,
		    &words[address], NULL);
}

cm2_status_t
cm2_layout_digest(const cm2_cs_image_t *image, cm2_layout_t layout,
    cm2_fastpath_set_t fastpaths, cm2_sha256_digest_t *digest,
    cm2_error_t *error)
{
	cm2_microword_t *words;
	cm2_status_t status;

	check_layout(layout);
	words = malloc(CM2_CONTROL_STORE_WORDS * sizeof(*words));
	if (words == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "no memory for the words of a layout"));
	cm2_layout_words(image, layout, words);
	status = cm2_microword_sha256(words, CM2_CONTROL_STORE_WORDS,
	    fastpaths, digest, error);
	free(words);
	return (status);
}

static uint32_t
read_le32(const uint8_t *bytes)
{
	return ((uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
	    ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24));
}

static uint16_t
read_le16(const uint8_t *bytes)
{
	return ((uint16_t)(bytes[0] | (bytes[1] << 8)));
}

/* Layouts come from cm2 code, never from input. */
static void
check_layout(cm2_layout_t layout)
{
	if ((int)layout < 0 || layout >= CM2_LAYOUT_COUNT)
		cm2_fatal("layout %d out of range", (int)layout);
}

/* Zero the image and record a refusal as invalid input. */
static cm2_status_t
refuse(cm2_cs_image_t *image, cm2_error_t *error, const char *format, ...)
{
	char message[CM2_ERROR_MESSAGE_MAX];
	va_list arguments;

	bzero(image, sizeof(*image));
	va_start(arguments, format);
	(void)vsnprintf(message, sizeof(message), format, arguments);
	va_end(arguments);
	return (cm2_error_set(error, CM2_ERR_INVALID, "%s", message));
}

/* Words 0 to 3, each little-endian: the byte order of the image's pool. */
static void
serialize_word(const cm2_microword_t *word, uint8_t *out)
{
	for (int k = 0; k < 4; k++) {
		out[4 * k] = (uint8_t)(word->word[k] & 0xffu);
		out[4 * k + 1] = (uint8_t)((word->word[k] >> 8) & 0xffu);
		out[4 * k + 2] = (uint8_t)((word->word[k] >> 16) & 0xffu);
		out[4 * k + 3] = (uint8_t)((word->word[k] >> 24) & 0xffu);
	}
}

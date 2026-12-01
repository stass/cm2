/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Fuzz target for the control-store image parser.
 *
 * Every input must end in one of two well-formed outcomes:
 * - success, after which every address of both layouts reads back a word
 *   or the zero word with CM2_CS_UNUSED, the used counts agree with what
 *   the reads find, and both layout digests compute;
 * - CM2_ERR_INVALID, with the image zeroed and a non-empty, printable
 *   message.
 * An image the parser accepts is at least 524,300 bytes, so the seeds are
 * synthetic images of that size, and the target runs with a max_len of
 * one byte above CM2_CS_IMAGE_MAX_BYTES (tests/fuzz/cs_image.max_len), so
 * the fuzzer can reach the largest image and the size refusal.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/microcode.h>
#include <cm2/sha256.h>

#include "fuzz.h"

static bool	message_is_printable(const cm2_error_t *error);

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static const cm2_cs_image_t zero_image;
	cm2_cs_image_t image;
	cm2_error_t error;
	cm2_status_t status;

	cm2_error_clear(&error);
	status = cm2_cs_image_parse(data, size, &image, &error);
	if (status != CM2_OK) {
		if (status != CM2_ERR_INVALID || error.status != status ||
		    !message_is_printable(&error) ||
		    memcmp(&image, &zero_image, sizeof(image)) != 0)
			abort();
		return (0);
	}

	for (int layout = 0; layout < CM2_LAYOUT_COUNT; layout++) {
		cm2_sha256_digest_t digest;
		uint32_t used = 0;

		for (uint32_t a = 0; a < CM2_CONTROL_STORE_WORDS; a++) {
			cm2_microword_t word;
			uint32_t index;

			if (cm2_cs_image_word(&image, (cm2_layout_t)layout, a,
			    &word, &index)) {
				if (index >= image.nwords)
					abort();
				used++;
			} else if (index != CM2_CS_UNUSED ||
			    (word.word[0] | word.word[1] | word.word[2] |
			    word.word[3]) != 0) {
				abort();
			}
		}
		if (used != image.used[layout])
			abort();
		if (cm2_layout_digest(&image, (cm2_layout_t)layout,
		    cm2_fastpath_set_default(), &digest, NULL) != CM2_OK)
			abort();
	}
	return (0);
}

static bool
message_is_printable(const cm2_error_t *error)
{
	size_t length;

	length = strnlen(error->message, sizeof(error->message));
	if (length == 0 || length == sizeof(error->message))
		return (false);
	for (size_t i = 0; i < length; i++) {
		unsigned char byte = (unsigned char)error->message[i];

		if (byte < 0x20 || byte > 0x7e)
			return (false);
	}
	return (true);
}

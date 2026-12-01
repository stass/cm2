/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * A plain driver for a fuzz target: run each file named on the command
 * line through LLVMFuzzerTestOneInput once. The suite runs every target's
 * seed corpus this way in every build, sanitizer builds included, so the
 * corpus works as a regression test even where libFuzzer is unavailable.
 */

#include <err.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#include <cm2/error.h>

#include "fuzz.h"
#include "load/file.h"

/* Seed inputs are small; this bounds memory if a large file is named. */
#define MAX_INPUT_BYTES		(1 << 20)

int
main(int argc, char *argv[])
{
	cm2_error_t error;
	uint8_t *exact;
	size_t length;
	void *input;

	if (argc < 2)
		errx(1, "usage: %s input ...", argv[0]);

	for (int i = 1; i < argc; i++) {
		cm2_error_clear(&error);
		if (cm2_read_input(argv[i], MAX_INPUT_BYTES, &input, &length,
		    &error) != CM2_OK)
			errx(1, "%s: %s", argv[i], error.message);

		/*
		 * Pass a buffer of exactly the input's size, as libFuzzer
		 * does, so AddressSanitizer catches a read past its end.
		 */
		exact = malloc(length > 0 ? length : 1);
		if (exact == NULL)
			errx(1, "%s: out of memory", argv[i]);
		bcopy(input, exact, length);
		free(input);

		(void)LLVMFuzzerTestOneInput(exact, length);
		free(exact);
	}
	printf("%s: %d corpus inputs ok\n", argv[0], argc - 1);
	return (0);
}

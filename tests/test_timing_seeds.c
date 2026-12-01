/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The seed corpus of the cost model's fuzz target, decoded by the
 * target's own decoder (tests/fuzz/fuzz_timing_input.h) and pinned: each
 * seed's commands, with their masks and records, must read as
 * tests/fuzz/make-timing-corpus.rb meant them. A change to the input
 * format, to the decoder or to a seed that changes what the seed means
 * fails here. The suite runs from the source tree's root, where the
 * corpus lives.
 *
 * A seed reads as one line per command:
 *
 *   restore                     the saved bytes are not decoded
 *   slot MASK R...              one record per section
 *   period P MASK R... count N limit L
 *                               p rows of one record per section, "|"
 *                               between rows
 *   idle T, reset MASK, conversion
 *
 * where a record R is its CLK-CNTL code followed by r, s and n for
 * REF-CNTL, SYNC-CNTL and NEW PAGE.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cm2/cdefs.h>
#include <cm2/error.h>

#include "fuzz/fuzz_timing_input.h"
#include "harness.h"
#include "load/file.h"

#define CORPUS_DIR		"tests/fuzz/corpus/timing/"
#define SEED_MAX_BYTES		4096
#define DESCRIPTION_BYTES	4096

/* An append-only text buffer; text past its end is dropped. */
typedef struct text {
	char	bytes[DESCRIPTION_BYTES];
	size_t	length;
} text_t;

static void	text_add(text_t *text, const char *format, ...)
		    CM2_PRINTFLIKE(2, 3);

static void
text_add(text_t *text, const char *format, ...)
{
	va_list arguments;
	int written;

	if (text->length >= sizeof(text->bytes) - 1)
		return;
	va_start(arguments, format);
	written = vsnprintf(text->bytes + text->length,
	    sizeof(text->bytes) - text->length, format, arguments);
	va_end(arguments);
	if (written > 0)
		text->length += (size_t)written;
	if (text->length > sizeof(text->bytes) - 1)
		text->length = sizeof(text->bytes) - 1;
}

static void
describe_record(text_t *text, const cm2_timing_record_t *record)
{
	text_add(text, " %u%s%s%s", (unsigned int)record->clk_cntl,
	    record->ref_cntl ? "r" : "", record->sync_cntl ? "s" : "",
	    record->new_page ? "n" : "");
}

/* One line per command, as the file's header describes. */
static void
describe_seed(const uint8_t *bytes, size_t length, text_t *text)
{
	timing_input_t input = { bytes, length };
	timing_command_t command;
	uint32_t sections;

	sections = timing_input_sections(&input);
	text_add(text, "sections %u\n", (unsigned int)sections);
	while (timing_input_command(&input, sections, &command)) {
		switch (command.kind) {
		case TIMING_COMMAND_RESTORE:
			text_add(text, "restore\n");
			break;
		case TIMING_COMMAND_SLOT:
			text_add(text, "slot %x", (unsigned int)command.mask);
			for (uint32_t s = 0; s < sections; s++)
				describe_record(text, &command.records[0][s]);
			text_add(text, "\n");
			break;
		case TIMING_COMMAND_PERIOD:
			text_add(text, "period %u %x", (unsigned int)command.p,
			    (unsigned int)command.mask);
			for (uint32_t j = 0; j < command.p; j++) {
				if (j > 0)
					text_add(text, " |");
				for (uint32_t s = 0; s < sections; s++)
					describe_record(text,
					    &command.records[j][s]);
			}
			text_add(text, " count %llu limit %llu\n",
			    (unsigned long long)command.count,
			    (unsigned long long)command.offset);
			break;
		case TIMING_COMMAND_IDLE:
			text_add(text, "idle %llu\n",
			    (unsigned long long)command.offset);
			break;
		case TIMING_COMMAND_RESET:
			text_add(text, "reset %x\n",
			    (unsigned int)command.mask);
			break;
		case TIMING_COMMAND_CONVERSION:
			text_add(text, "conversion\n");
			break;
		}
	}
}

static const struct {
	const char	*name;
	const char	*expected;
} seeds[] = {
	{
		"one-section",
		"sections 1\n"
		"slot 1 0\n"
		"slot 1 5s\n"
		"period 2 1 7r | 0n count 500 limit 0\n"
		"idle 300\n"
		"slot 1 14rs\n"
		"reset 1\n"
		"period 1 1 4 count 4095 limit 1000\n"
		"conversion\n"
		"conversion\n",
	},
	{
		"four-sections",
		"sections 4\n"
		"slot f 0 4 5s 14n\n"
		"period 3 5 5r 0 7 0 | 8 0 10s 0 | 12n 0 13 0 count 3000 "
		"limit 0\n"
		"reset a\n"
		"slot 3 15 0 0 0\n"
		"idle 1000000\n",
	},
	{
		"restores",
		"sections 2\n"
		"restore\nrestore\nrestore\nrestore\nrestore\n"
		"restore\nrestore\nrestore\nrestore\nrestore\n"
		"restore\n"
		"period 1 1 0r 0 count 4095 limit 0\n"
		"restore\n"
		"period 1 1 0r 0 count 4095 limit 0\n"
		"restore\n"
		"period 1 1 0 0 count 4095 limit 0\n"
		"conversion\n",
	},
};

static void
test_seeds_decode_as_meant(test_context_t *context)
{
	for (size_t i = 0; i < CM2_NITEMS(seeds); i++) {
		char path[256];
		text_t text = { { 0 }, 0 };
		cm2_error_t error;
		size_t length;
		void *bytes;

		(void)snprintf(path, sizeof(path), "%s%s", CORPUS_DIR,
		    seeds[i].name);
		cm2_error_clear(&error);
		if (!TEST_REQUIRE_STATUS(context, cm2_read_input(path,
		    SEED_MAX_BYTES, &bytes, &length, &error), CM2_OK, &error))
			continue;
		describe_seed(bytes, length, &text);
		free(bytes);
		TEST_CHECK(context, strcmp(text.bytes, seeds[i].expected) == 0,
		    "%s decodes as:\n%s", seeds[i].name, text.bytes);
	}
}

static const test_case_t cases[] = {
	TEST_CASE(test_seeds_decode_as_meant),
};

int
main(void)
{
	return (test_main("timing_seeds", cases, CM2_NITEMS(cases)));
}

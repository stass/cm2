/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The input format of the cost model's fuzz target, tests/fuzz/fuzz_timing.c,
 * and its one decoder, which the target and the check of its seed corpus,
 * tests/test_timing_seeds.c, share.
 *
 * The first byte picks the machine's sections: 1, 2 or 4 by its value
 * modulo 3. The input is then a list of commands, each a byte whose low
 * three bits name it, followed by its operands:
 *
 *   0  restore     the saved form of a timing state, CM2_TIMING_STATE_BYTES
 *                  raw bytes, which restore accepts or refuses
 *   1  slot        a mask byte, then one record per section
 *   2  period      p - 1 (modulo 16), a mask byte, p records per section,
 *                  a 2-byte count (modulo 4,096) and a 4-byte limit offset
 *                  (0 for none)
 *   3  idle        a 4-byte tick offset
 *   4  reset       a mask byte
 *   5, 6, 7        conversions: an 8-byte value and a 4-byte clock
 *
 * A record is a code byte, an index into the defined CLK-CNTL codes
 * modulo their count, and a flags byte: bit 0 REF-CNTL, bit 1 SYNC-CNTL,
 * bit 2 NEW PAGE. A mask is reduced to the sections present, 1 when that
 * leaves none. Records and masks are so reduced because formation and
 * the scheduler guarantee them; a saved state is not, since restore is
 * the parser of untrusted state. Multi-byte values are least significant
 * byte first, and bytes past the end of the input read as zero.
 */

#ifndef CM2_TESTS_FUZZ_TIMING_INPUT_H
#define CM2_TESTS_FUZZ_TIMING_INPUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/bundle.h>

#include "core/timing_impl.h"

typedef enum timing_command_kind {
	TIMING_COMMAND_RESTORE,
	TIMING_COMMAND_SLOT,
	TIMING_COMMAND_PERIOD,
	TIMING_COMMAND_IDLE,
	TIMING_COMMAND_RESET,
	TIMING_COMMAND_CONVERSION
} timing_command_kind_t;

/* One decoded command; each kind uses the members its line names. */
typedef struct timing_command {
	timing_command_kind_t	kind;
	uint8_t			mask;		/* slot, period, reset */
	uint32_t		p;		/* period */
	/* slot: records[0]; period: records[0..p - 1] */
	cm2_timing_record_t	records[CM2_ARRAY_PERIOD_MAX]
				       [CM2_ARRAY_MAX_SECTIONS];
	uint64_t		count;		/* period */
	uint64_t		offset;		/* period limit, idle ticks */
	uint8_t			saved[CM2_TIMING_STATE_BYTES];	/* restore */
	uint64_t		value;		/* conversion */
	uint32_t		clock_hz;	/* conversion */
} timing_command_t;

/* The input still to be read. */
typedef struct timing_input {
	const uint8_t	*next;
	size_t		 left;
} timing_input_t;

static const uint8_t timing_input_codes[] = {
	0, 4, 5, 7, 8, 10, 12, 13, 14, 15
};

static uint64_t
timing_input_take(timing_input_t *input, int bytes)
{
	uint64_t value = 0;

	for (int i = 0; i < bytes; i++) {
		uint64_t byte = 0;

		if (input->left > 0) {
			byte = *input->next++;
			input->left--;
		}
		value |= byte << (8 * i);
	}
	return (value);
}

static cm2_timing_record_t
timing_input_record(timing_input_t *input)
{
	uint8_t code = (uint8_t)timing_input_take(input, 1);
	uint8_t flags = (uint8_t)timing_input_take(input, 1);
	cm2_timing_record_t record = {
		.clk_cntl = timing_input_codes[code %
		    CM2_NITEMS(timing_input_codes)],
		.ref_cntl = (flags & 1) != 0,
		.sync_cntl = (flags & 2) != 0,
		.new_page = (flags & 4) != 0,
	};

	return (record);
}

static uint8_t
timing_input_mask(timing_input_t *input, uint32_t sections)
{
	uint8_t mask = (uint8_t)(timing_input_take(input, 1) &
	    ((1u << sections) - 1));

	return (mask != 0 ? mask : 1);
}

/* The machine's sections, from the input's first byte. */
static uint32_t
timing_input_sections(timing_input_t *input)
{
	static const uint32_t section_counts[] = { 1, 2, 4 };

	return (section_counts[timing_input_take(input, 1) % 3]);
}

/* Decode the next command; false at the end of the input. */
static bool
timing_input_command(timing_input_t *input, uint32_t sections,
    timing_command_t *command)
{
	if (input->left == 0)
		return (false);
	bzero(command, sizeof(*command));
	switch (timing_input_take(input, 1) & 7) {
	case 0:
		command->kind = TIMING_COMMAND_RESTORE;
		for (size_t i = 0; i < sizeof(command->saved); i++)
			command->saved[i] = (uint8_t)timing_input_take(input,
			    1);
		break;
	case 1:
		command->kind = TIMING_COMMAND_SLOT;
		command->mask = timing_input_mask(input, sections);
		for (uint32_t s = 0; s < sections; s++)
			command->records[0][s] = timing_input_record(input);
		break;
	case 2:
		command->kind = TIMING_COMMAND_PERIOD;
		command->p = (uint32_t)(timing_input_take(input, 1) %
		    CM2_ARRAY_PERIOD_MAX) + 1;
		command->mask = timing_input_mask(input, sections);
		for (uint32_t j = 0; j < command->p; j++) {
			for (uint32_t s = 0; s < sections; s++)
				command->records[j][s] =
				    timing_input_record(input);
		}
		command->count = timing_input_take(input, 2) % 4096;
		command->offset = timing_input_take(input, 4);
		break;
	case 3:
		command->kind = TIMING_COMMAND_IDLE;
		command->offset = timing_input_take(input, 4);
		break;
	case 4:
		command->kind = TIMING_COMMAND_RESET;
		command->mask = timing_input_mask(input, sections);
		break;
	default:
		command->kind = TIMING_COMMAND_CONVERSION;
		command->value = timing_input_take(input, 8);
		command->clock_hz = (uint32_t)timing_input_take(input, 4);
		break;
	}
	return (true);
}

#endif /* CM2_TESTS_FUZZ_TIMING_INPUT_H */

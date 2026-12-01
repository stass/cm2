/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The machine sizes a configuration accepts: the CM clock, the
 * partitions and the memory sizes. config.c checks a configuration
 * against them, and the front panel refuses a HELLO identity outside
 * them, as the viewer does. They are data and inline predicates, so the
 * panel shares them without reaching the configuration code.
 */

#ifndef CM2_CORE_MACHINE_SIZES_H
#define CM2_CORE_MACHINE_SIZES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/cdefs.h>

/* CM clock of a CM-2 [RN611 p. 12]. */
#define CM2_CLOCK_HZ		7000000

/*
 * The partitions a user could attach on a CM-2: one sequencer section of
 * 8K or 16K processors, or a valid ganged combination [TS87 p. 30;
 * TS90 p. 23]. cm2 models the partition, so each is a machine size.
 */
typedef struct cm2_partition {
	uint32_t	processors;
	uint32_t	sequencers;
} cm2_partition_t;

static const cm2_partition_t cm2_partitions[] = {
	{ 8192, 1 },
	{ 16384, 1 },
	{ 16384, 2 },
	{ 32768, 2 },
	{ 32768, 4 },
	{ 65536, 4 },
};

/* 64 Kbit [TS87 p. 24], 256 Kbit [CMIS p. 7] and 1 Mbit [TS90 p. 12]. */
static const uint32_t cm2_memory_bits_built[] = { 65536, 262144, 1048576 };

static inline bool
cm2_partition_valid(uint32_t processors, uint32_t sequencers)
{
	for (size_t i = 0; i < CM2_NITEMS(cm2_partitions); i++) {
		if (cm2_partitions[i].processors == processors &&
		    cm2_partitions[i].sequencers == sequencers)
			return (true);
	}
	return (false);
}

/*
 * A backplane holds 8,192 processors, and backplanes are numbered from 1
 * as TMC's configuration file numbers them, the sequencers in the odd
 * ones and the buffer boards in the even ones [manual 16.6]. Section u's
 * sequencer drives backplane 2u + 1 and, in a section of 16,384
 * processors, backplane 2u + 2 through its buffer board (inference
 * io-select-decode).
 */
#define CM2_BACKPLANE_PROCESSORS	8192

/*
 * Whether a machine of processors processors in sequencers equal
 * sections, each of one or two whole backplanes, has backplane b.
 */
static inline bool
cm2_backplane_present(uint32_t processors, uint32_t sequencers, uint32_t b)
{
	uint32_t section_processors;

	if (sequencers == 0 || b == 0)
		return (false);
	section_processors = processors / sequencers;
	if (section_processors != CM2_BACKPLANE_PROCESSORS &&
	    section_processors != 2 * CM2_BACKPLANE_PROCESSORS)
		return (false);
	if ((b - 1) / 2 >= sequencers)
		return (false);
	return (b % 2 == 1 ||
	    section_processors == 2 * CM2_BACKPLANE_PROCESSORS);
}

static inline bool
cm2_memory_bits_valid(uint32_t memory_bits)
{
	for (size_t i = 0; i < CM2_NITEMS(cm2_memory_bits_built); i++) {
		if (cm2_memory_bits_built[i] == memory_bits)
			return (true);
	}
	return (false);
}

#endif /* CM2_CORE_MACHINE_SIZES_H */

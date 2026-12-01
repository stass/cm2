/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The cycle bundle: everything the sequencers drive toward the array side
 * in one microcycle, as raw fields, and the mask of the sections that
 * execute it.
 *
 * Every sequencer of a machine of several sections drives the
 * array-facing lines of its own section only, so the bundle carries the
 * array-facing fields once per section, as one section record per
 * section. The record types, cm2_cycle_fields_equal() and the member
 * metadata are generated from the microword field table into
 * include/cm2/bundle_gen.h: a record holds its cycle fields, from which
 * the array computes the decoded cycle without knowing the receiving
 * section; its chip select, whose meaning depends on the section; and the
 * inference masks, which are no hardware value and which only the
 * inference recorders read.
 *
 * Beside the records the bundle carries clocked, the mask of the sections
 * whose sequencers execute it, which no field of the table declares. A
 * section outside it does not step. The mask is nonzero and names
 * sections of the machine only, and the records of the sections outside
 * it are zero; the array refuses a bundle whose mask is zero or names a
 * section the machine lacks.
 *
 * It also carries each clocked section's group, the partition the
 * Nexus's R0 joins it into, named by the group's lowest clocked section
 * (design-router.md 5.1). In canonical form, for every clocked section s,
 * group[s] is at most s, names a clocked section and group[group[s]] is
 * group[s]; every other entry is 0, the idle value. A cube wire joins two
 * chips only within one group, so each group behaves as a machine of its
 * own. The array refuses any other form.
 */

#ifndef CM2_BUNDLE_H
#define CM2_BUNDLE_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/bundle_gen.h>
#include <cm2/cdefs.h>

CM2_BEGIN_DECLS

/* The most sequencer sections a machine has: four, for 64K processors. */
#define CM2_ARRAY_MAX_SECTIONS	4

/* A bundle: one record per section, the sections it clocks, their groups. */
typedef struct cm2_bundle {
	cm2_section_record_t	section[CM2_ARRAY_MAX_SECTIONS];
	uint8_t			clocked;	/* bit s: section s runs */
	/* Clocked s: the lowest clocked section of s's group; others 0. */
	uint8_t			group[CM2_ARRAY_MAX_SECTIONS];
} cm2_bundle_t;

/*
 * Whether every member of a record is within its width, and its
 * inference masks set no bit their member does not name; the array
 * refuses a bundle with a clocked record that is not.
 */
bool	cm2_section_record_canonical(const cm2_section_record_t *record);

/*
 * Whether a bundle's groups are in canonical form for its clocked mask;
 * the array refuses a bundle whose groups are not.
 */
bool	cm2_bundle_groups_canonical(const cm2_bundle_t *bundle);

/*
 * Put every clocked section of a bundle in one group, named by the
 * lowest clocked section, and zero the other entries: the groups of a
 * producer that knows of no partition, such as the test-program runner.
 * Call it after setting the clocked mask.
 */
void	cm2_bundle_set_one_group(cm2_bundle_t *bundle);

CM2_END_DECLS

#endif /* CM2_BUNDLE_H */

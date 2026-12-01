/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Inspection: the one reference to a machine that code outside the
 * machine, an observer of a run, holds.
 *
 * The route's loop, the felink session or replay, makes a handle on its
 * own stack from the machine it serves with cm2_inspection_init() and
 * passes it to an observer call; the handle is valid for that call only.
 * Its functions drain the array's bundle queue through the one draining
 * accessor and read: an observation executes only bundles that would
 * execute anyway and records nothing, so no result of the run depends on
 * whether or how it is inspected. Nothing else can be done with a handle.
 */

#ifndef CM2_INSPECT_H
#define CM2_INSPECT_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/array.h>
#include <cm2/assets.h>
#include <cm2/cdefs.h>
#include <cm2/error.h>
#include <cm2/machine.h>
#include <cm2/microcode.h>

CM2_BEGIN_DECLS

/*
 * A handle on a machine, valid during one observer call; opaque to
 * observers, which use only the functions below. A handle on no machine
 * (a stand-in machine of a test) is valid, and its functions fail with
 * CM2_ERR_INVALID.
 */
typedef struct cm2_inspection cm2_inspection_t;

/*
 * The lights of the machine at one cycle, and which of its sequencers
 * run then. The caller owns lights[].
 */
typedef struct cm2_lights_sample {
	/* Every bundle before this cycle has executed. */
	uint64_t		 cycle;
	uint64_t		 time_ns;	/* modeled time at the sample */
	uint32_t		 count;		/* one entry per chip */
	cm2_light_reading_t	*lights;
	/* Bit x: sequencer x's run state is CM2_SEQ_RUN_RUNNING. */
	uint32_t		 running;
} cm2_lights_sample_t;

/* For the route's loop: a handle on machine, which may be NULL. */
void		cm2_inspection_init(cm2_inspection_t *inspection,
		    cm2_machine_t *machine);

/* Modeled time at the machine's current point; 0 for no machine. */
uint64_t	cm2_inspect_time_ns(const cm2_inspection_t *inspection);

/*
 * Observe the array, executing every queued bundle, and fill *sample: its
 * cycle, modeled time, every light of the machine and the sequencers
 * that run. Records nothing and changes no result. sample->count must
 * equal the array's chips, else CM2_ERR_INVALID and nothing is filled; a
 * handle on no machine fails the same way. A drain that fails leaves the
 * array failed and returns its status, which the run's own next step
 * reports as well; an array already stopped is read as it stands.
 */
cm2_status_t	cm2_inspect_lights(cm2_inspection_t *inspection,
		    cm2_lights_sample_t *sample, cm2_error_t *error);

/*
 * The statistics: a catalogue that describes each statistic once, and
 * samples of every statistic's values. The numbers of each enumeration
 * are the ones the front panel's channel carries.
 */

/* How a value reads. */
typedef enum cm2_stat_unit {
	CM2_STAT_UNIT_COUNT = 1,
	CM2_STAT_UNIT_CYCLES = 2,
	CM2_STAT_UNIT_WORDS = 3,
	CM2_STAT_UNIT_BYTES = 4,
	CM2_STAT_UNIT_STATE = 5		/* a cm2_seq_run_state_t */
} cm2_stat_unit_t;

/* Whether a value only grows during a run, or stands as it is. */
typedef enum cm2_stat_kind {
	CM2_STAT_TOTAL = 1,
	CM2_STAT_LEVEL = 2
} cm2_stat_kind_t;

/*
 * Where a value comes from: the modeled machine's state; a count of
 * modeled work that cm2 keeps and the real machine did not, the same
 * with every fast path on and off; or a figure about cm2 itself.
 */
typedef enum cm2_stat_origin {
	CM2_STAT_ORIGIN_MACHINE = 1,
	CM2_STAT_ORIGIN_COUNTED = 2,
	CM2_STAT_ORIGIN_EMULATOR = 3
} cm2_stat_origin_t;

/* The part of a display a statistic belongs to. */
typedef enum cm2_stat_group {
	CM2_STAT_GROUP_SEQUENCER = 1,
	CM2_STAT_GROUP_ACTIVITY = 2,
	CM2_STAT_GROUP_EMULATOR = 3,
	CM2_STAT_GROUP_EVIDENCE = 4
} cm2_stat_group_t;

/* A statistic's description: one entry of the catalogue. */
typedef struct cm2_stat_info {
	char			name[24];	/* [a-z0-9-]{1,23}, NUL-ended */
	char			title[32];	/* printable, 1 to 31 bytes */
	cm2_stat_unit_t		unit;
	cm2_stat_kind_t		kind;
	cm2_stat_origin_t	origin;
	cm2_stat_group_t	group;
	/* One value per sequencer, else one for the machine. */
	bool			per_sequencer;
	/* A level's full scale, below 2^32, or 0 for none. */
	uint64_t		full_scale;
} cm2_stat_info_t;

/* The most entries a catalogue has, and so the most values a sample has. */
#define CM2_STAT_ENTRIES_MAX	48
#define CM2_STAT_VALUES_MAX \
	(CM2_STAT_ENTRIES_MAX * CM2_MACHINE_SEQUENCERS_MAX)

/*
 * Fill rows[0 .. *count - 1] with the catalogue, a function of the build
 * alone; rows holds CM2_STAT_ENTRIES_MAX entries. Pure.
 */
void		cm2_inspect_catalogue(cm2_stat_info_t *rows, uint32_t *count);

/*
 * The values a sample of the catalogue has on a machine of sequencers
 * sequencers: one per entry or, for an entry scoped per sequencer, one
 * per sequencer. Pure.
 */
uint32_t	cm2_inspect_stat_values(uint32_t sequencers);

/* Where a statistics sample was taken. */
typedef struct cm2_stats_at {
	uint64_t	cycle;		/* every bundle before it executed */
	uint64_t	time_ns;	/* modeled time */
} cm2_stats_at_t;

/*
 * Observe the array and fill values[0 .. count - 1] in catalogue order,
 * an entry scoped per sequencer giving one value per sequencer, and *at.
 * Records nothing and changes no result. count must be
 * cm2_inspect_stat_values() of the machine's sequencers, else
 * CM2_ERR_INVALID and nothing is filled; a handle on no machine fails
 * the same way. A drain that fails returns its status, as
 * cm2_inspect_lights() does.
 */
cm2_status_t	cm2_inspect_stats(cm2_inspection_t *inspection,
		    uint64_t *values, uint32_t count, cm2_stats_at_t *at,
		    cm2_error_t *error);

/* The largest picture: the high-resolution monitor's. */
#define CM2_PICTURE_MAX_WIDTH	1280
#define CM2_PICTURE_MAX_HEIGHT	1024
#define CM2_PICTURE_MAX_PIXELS	\
	(CM2_PICTURE_MAX_WIDTH * CM2_PICTURE_MAX_HEIGHT)
#define CM2_PICTURE_MAX_BYTES	(CM2_PICTURE_MAX_PIXELS * 3)

/*
 * What a framebuffer's monitor would show. The red, green and blue of
 * pixel (x, y) are the three bytes of rgb[] from 3 * (y * width + x).
 * The caller owns rgb[].
 */
typedef struct cm2_picture {
	uint32_t	 width;		/* 1,280, or 640 in NTSC mode */
	uint32_t	 height;	/* 1,024, or 512 */
	uint8_t		*rgb;		/* CM2_PICTURE_MAX_BYTES */
} cm2_picture_t;

/*
 * Observe the array, executing every queued bundle, and set *generation
 * to a count that changes whenever the board answers a write command and
 * whenever the machine is restored: two equal counts on one machine
 * mean the same picture. Records nothing and changes no result. A
 * machine without a framebuffer fails with CM2_ERR_INVALID, as does a
 * handle on no machine. A drain that fails leaves the array failed and
 * returns its status, which the run's own next step reports as well; an
 * array already stopped is read as it stands.
 */
cm2_status_t	cm2_inspect_picture_generation(cm2_inspection_t *inspection,
		    uint64_t *generation, cm2_error_t *error);

/*
 * Observe the array, executing every queued bundle, and render the
 * picture into *picture, every member filled. Records nothing, changes
 * no result and allocates nothing. Fails as above, and with
 * CM2_ERR_INVALID when picture->rgb is NULL.
 */
cm2_status_t	cm2_inspect_picture(cm2_inspection_t *inspection,
		    cm2_picture_t *picture, cm2_error_t *error);

/*
 * The symbol file a run names routines from, given by the user at run
 * time, and its entry in the known-file table.
 */
typedef struct cm2_inspect_symbols {
	const cm2_symbols_t	*symbols;	/* NULL: none given */
	const cm2_known_file_t	*known;		/* NULL: unknown or none */
} cm2_inspect_symbols_t;

/* A glimpse's flags, the bits of the panel's MICROCODE flags. */
#define CM2_GLIMPSE_IDENTIFIED	0x01u	/* identified, unwritten since */
#define CM2_GLIMPSE_KNOWN	0x02u	/* a known image */
#define CM2_GLIMPSE_OTHER_LAYOUT 0x04u	/* a layout the FPUs contradict */
#define CM2_GLIMPSE_NAMED	0x08u	/* routine holds a name */
#define CM2_GLIMPSE_OTHER_BUILD	0x10u	/* the symbol file: another build */

/* One macroinstruction of a glimpse: its name, or else its code. */
typedef struct cm2_macro_entry {
	const char	*name;		/* the symbol file's, or NULL */
	uint16_t	 code;		/* with name NULL; 0 otherwise */
} cm2_macro_entry_t;

/* A glimpse of one sequencer and its store's word at the micro-address. */
typedef struct cm2_microcode_glimpse {
	uint64_t		 time_ns;	/* modeled time */
	cm2_seq_run_state_t	 run_state;
	uint16_t		 address;	/* micro-address bits 15:0 */
	uint32_t		 flags;		/* CM2_GLIMPSE_ bits */
	cm2_seq_identity_t	 identity;	/* with IDENTIFIED */
	const cm2_known_file_t	*image;		/* with CM2_GLIMPSE_KNOWN */
	/* The configuration's name for the image's model, with KNOWN. */
	const char		*model;
	const char		*layout;	/* "primary" or "alternate" */
	const char		*routine;	/* with CM2_GLIMPSE_NAMED */
	char			 word[CM2_MICROWORD_TEXT_MAX];
	uint64_t		 macros;	/* since built or restored */
	uint32_t		 feed;		/* entries kept, at most 8 */
	/* The newest macroinstructions, newest first; feed of them used. */
	cm2_macro_entry_t	 entry[CM2_SEQ_MACROS_RECENT];
} cm2_microcode_glimpse_t;

/*
 * Fill *glimpse for sequencer with:
 *
 * - the modeled time and the sequencer's run state;
 * - bits 15:0 of its micro-address register, the 16 bits the store
 *   decodes (bank bits 17:16 select no word), and the description of
 *   the store's word there (cm2_microword_describe());
 * - its store's last identification, without hashing
 *   (cm2_machine_store_identified()), with the known image's table entry
 *   and the configuration's name for its model;
 * - the layout, by name: the known image's, or else the one the
 *   configured FPUs take;
 * - its count of macroinstructions and the newest its ring keeps
 *   (cm2_machine_seq_macros()), each entry with the symbol file's name
 *   for its code or else the code, never both;
 * - when symbols names a file, the name of the routine whose range in
 *   that layout holds the address, and CM2_GLIMPSE_OTHER_BUILD when the
 *   store is a known image and the file a known file of another build:
 *   the names are shown all the same, with that caveat.
 *
 * The symbol file is reached only through cm2_symbols_name_containing()
 * and cm2_symbols_name_of_code(), so it gives the glimpse names and no
 * address, range or code. Reads committed state only and records
 * nothing. The names point into the symbol file and the tables, which
 * must outlive their use. CM2_ERR_INVALID for a sequencer the machine
 * lacks or a handle on no machine.
 */
cm2_status_t	cm2_inspect_microcode(cm2_inspection_t *inspection,
		    uint32_t sequencer, const cm2_inspect_symbols_t *symbols,
		    cm2_microcode_glimpse_t *glimpse, cm2_error_t *error);

/*
 * The name of a machine's stop code from cm2's own tables (the
 * sequencer's, the array's, the FEBI's and the front-end funnel's stop
 * reasons), lowercase letters, digits and hyphens; NULL for a code no
 * table names. Pure: it reads no machine.
 */
const char	*cm2_inspect_stop_name(uint32_t stop_code);

CM2_END_DECLS

#endif /* CM2_INSPECT_H */

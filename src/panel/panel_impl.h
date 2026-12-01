/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The panel's internals, for src/panel/ and its tests: frames from
 * samples of the lights, and the panel object.
 *
 * A frame gives each light its duty: the share of the cycles since the
 * previous sample in which its latch held "lit", as an integer 0 to 255.
 * The machine keeps each light's lit cycles exact at every sample's
 * cycle, so the duty is exact over the frame's cycles: a light that
 * changes faster than frames come neither aliases against the frame rate
 * nor disappears. The panel keeps the previous sample's cycle and totals
 * and subtracts.
 */

#ifndef CM2_PANEL_IMPL_H
#define CM2_PANEL_IMPL_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/inspect.h>

#include "panel/channel.h"
#include "panel/panel.h"

/* The previous sample, for the next frame. */
typedef struct panel_frames {
	uint64_t	*previous_lit;	/* lights entries */
	uint64_t	 previous_cycle;
	uint32_t	 lights;
	bool		 have_previous;
} panel_frames_t;

/*
 * The share of a frame's cycles in which a latch held "lit", 0 to 255,
 * rounded to nearest, ties up. The caller guarantees 0 < cycles < 2^56
 * and lit <= cycles.
 */
uint8_t	panel_duty(uint64_t lit, uint64_t cycles);

/* What a sample covers since the previous one. */
typedef enum panel_coverage {
	PANEL_COVERED,		/* cycles a frame carries: duty[] is filled */
	PANEL_STOOD_STILL,	/* no cycle passed: the same cycle */
	PANEL_UNCOVERED		/* the first sample; a cycle before the
				   previous one, as after a restore that
				   went back; a span of 2^56 cycles or more */
} panel_coverage_t;

/*
 * Take a frame from a sample of frames->lights lights: what the sample
 * covers, and when it is PANEL_COVERED, duty[] and *cycles filled.
 * Whatever it covers, the sample becomes the previous one.
 */
panel_coverage_t	panel_take_frame(panel_frames_t *frames,
			    const cm2_lights_sample_t *sample, uint8_t *duty,
			    uint64_t *cycles);

/* A held frame's duties: 255 for a lit latch, 0 for a dark one. */
void	panel_held_duties(const cm2_lights_sample_t *sample, uint8_t *duty);

/*
 * The host time between statistics samples: at most four a second, each
 * taken when a frame is due.
 */
#define PANEL_STATS_PERIOD_NS	UINT64_C(250000000)

/*
 * The panel: the writer, the frame state and the buffers panel_open()
 * allocates once, and the host clock that times frames and statistics
 * samples. shown_running is the running sequencers of the last frame the
 * writer took, which the viewer shows: none before the first.
 *
 * A statistics sample reads stats_count values, the catalogue's on this
 * machine, into stats_values. Its host_ns counts from opened_ns, the
 * clock at panel_open(), and is always above the previous sample's,
 * last_host_ns, once stats_taken says there is one. Each sample is
 * followed by one glimpse per sequencer, named from symbols, the symbol
 * file the caller keeps until panel_close() has returned.
 */
struct panel {
	panel_channel_t		 channel;
	panel_frames_t		 frames;
	cm2_lights_sample_t	 sample;	/* its lights[] is owned */
	uint64_t		 stats_values[CM2_STAT_VALUES_MAX];
	uint8_t			*duty;		/* lights entries */
	uint8_t			*final_duty;	/* the channel's */
	panel_pace_t		*pace;		/* or NULL */
	uint64_t		(*host_now_ns)(void);
	uint64_t		 next_frame_ns;	/* host time */
	uint64_t		 next_stats_ns;	/* host time */
	uint64_t		 opened_ns;	/* host time */
	uint64_t		 last_host_ns;
	cm2_inspect_symbols_t	 symbols;	/* the caller's, from -y */
	uint32_t		 sequencers;
	uint32_t		 stats_count;
	uint32_t		 shown_running;
	uint32_t		 flush_ms;
	bool			 stats_taken;
	bool			 ended;
};

/* The frame panel_offer_sample() offered for a sample. */
typedef enum panel_offered {
	PANEL_OFFERED_DUTIES,	/* a frame of duties */
	PANEL_OFFERED_HELD,	/* a held frame: the running sequencers
				   changed while no cycle passed */
	PANEL_OFFERED_NOTHING
} panel_offered_t;

/*
 * Offer the frame that panel->sample, just taken, gives, by what it
 * covers: a frame of duties when it covers cycles; a held frame when it
 * stood still and its running sequencers differ from shown_running;
 * nothing otherwise. Sets shown_running when the channel takes the
 * frame. Returns which frame it offered, taken or dropped.
 */
panel_offered_t	panel_offer_sample(panel_t *panel);

#endif /* CM2_PANEL_IMPL_H */

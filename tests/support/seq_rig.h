/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The sequencer's rig: a machine without a FEBI or a Nexus, for the
 * scheduler's tests and its engine pairs. It holds the array, which owns
 * the inference record, the cost model at 7 MHz under cost model 1, the
 * budget, the warning log and a sequencer of one, two or four cores, one
 * array section each, and runs slots through the real scheduler,
 * seq_slot().
 *
 * The test names the route, which no slot changes. Host operations go
 * through seq_host_batch(), entered as an entry point is, and restores
 * run through seq_restore_state() on a fresh sequencer that replaces the
 * rig's, since a restore takes one no entry point has entered, so every
 * halt sample the sequencer owes reaches the array.
 *
 * The rig observes every committed slot: rig->last[x] holds what core x
 * received and produced in the last slot it executed (its samples, delta
 * and effects record), and rig->last_cores the cores of the last slot.
 * With params.trace set, the array's text trace is written to memory,
 * so two runs can compare their traces byte for byte. With params.router
 * set, the router and the cube wires are modeled parts, and rig->net
 * holds them, so a test can set the router's state.
 */

#ifndef CM2_TESTS_SEQ_RIG_H
#define CM2_TESTS_SEQ_RIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <cm2/array.h>
#include <cm2/budget.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/inference.h>

#include "core/timing_impl.h"
#include "core/warning.h"
#include "net/net.h"
#include "seq/seq.h"
#include "support/seq_form.h"

#define SEQ_RIG_CLOCK_HZ	7000000		/* CM2_CLOCK_HZ of config.c */
#define SEQ_RIG_COST_MODEL	1
#define SEQ_RIG_SCRATCH_WORDS	16384		/* a rev-4 board [IMP p. 21] */
#define SEQ_RIG_CHIP_PROCESSORS	16		/* every chip a plain one */
/* The processors of one section: whole 1,024-processor blocks. */
#define SEQ_RIG_SECTION_PROCESSORS	1024
/*
 * The chips of one of the rig's sections, which its sequencers take from
 * the array for the quarter tags: chip select 64t is tagged t.
 */
#define SEQ_RIG_SECTION_CHIPS	\
	(SEQ_RIG_SECTION_PROCESSORS / SEQ_RIG_CHIP_PROCESSORS)

typedef struct seq_rig_params {
	cm2_fastpath_set_t	fastpaths;	/* the array's and the seq's */
	uint32_t		cores;		/* 1, 2 or 4 */
	uint64_t		microcycles;	/* the budget's limit */
	bool			strict;		/* the array's and the seq's */
	bool			array_strict;	/* the array's alone */
	bool			trace;		/* keep the array's text trace */
	bool			router;		/* router, cube wires modeled */
	/* bits of memory per processor; 0: 64, the least the array takes */
	uint32_t		memory_bits;
} seq_rig_params_t;

/* What one core received and produced in a committed slot. */
typedef struct seq_rig_core_slot {
	seq_samples_t	samples;
	seq_delta_t	delta;
	seq_effects_t	fx;
} seq_rig_core_slot_t;

/* How a run of slots ended. */
typedef enum seq_rig_end {
	SEQ_RIG_REACHED,	/* the next slot starts at or after the limit */
	SEQ_RIG_HALTED,		/* no core runs */
	SEQ_RIG_STOPPED		/* a modeled stop, the sequencer's or array's */
} seq_rig_end_t;

typedef struct seq_rig {
	cm2_budget_t			 budget;
	cm2_warning_log_t		 warnings;
	cm2_timing_state_t		 timing;
	const cm2_timing_profile_t	*profile;
	cm2_nexus_route_t		 route;
	cm2_chip_kind_t			*kinds;
	cm2_array_t			*array;
	net_parts_t			 net;		/* with params.router */
	seq_t				*seq;
	seq_form_t			*form;		/* an open restore's */
	seq_env_t			 env;
	seq_slot_observer_t		 observer;
	seq_rig_core_slot_t		 last[CM2_ARRAY_MAX_SECTIONS];
	uint8_t				 last_cores;
	uint32_t			 cores;
	/* the text trace, with params.trace */
	cm2_array_text_trace_t		 trace;
	FILE				*trace_stream;
	char				*trace_text;
	size_t				 trace_size;
} seq_rig_t;

/*
 * Build a rig: every core its own group, each core as seq_create()
 * leaves it. Returns the status of the first creation that fails, with
 * nothing left allocated.
 */
cm2_status_t	seq_rig_create(seq_rig_t *rig, const seq_rig_params_t *params,
		    cm2_error_t *error);
void		seq_rig_destroy(seq_rig_t *rig);

/* One slot, through seq_slot(). */
cm2_status_t	seq_rig_slot(seq_rig_t *rig, seq_slot_result_t *result,
		    cm2_error_t *error);
/*
 * Slots until no core runs, a slot stops, or the next slot would start
 * at or after limit_tick; *end says which, and *result holds the last
 * slot's result. With no core running, time passes as halted time up to
 * limit_tick.
 */
cm2_status_t	seq_rig_run(seq_rig_t *rig, uint64_t limit_tick,
		    seq_rig_end_t *end, seq_slot_result_t *result,
		    cm2_error_t *error);

/*
 * A restore of the rig's machine, as seq_fixture.h's: open takes the
 * machine's saved form into rig->form, which the test edits; core sets
 * one core's registers in it; close restores the form into a fresh
 * sequencer that replaces rig->seq (seq_form_restore()), returning
 * whether a strict-mode halt sample stopped the array. Any failure
 * aborts.
 */
void		seq_rig_restore_open(seq_rig_t *rig);
void		seq_rig_restore_core(seq_rig_t *rig, uint32_t core,
		    const seq_core_t *registers);
bool		seq_rig_restore_close(seq_rig_t *rig);

/* Write raw at address of core's store, in a restore of its own. */
void		seq_rig_put(seq_rig_t *rig, uint32_t core, uint16_t address,
		    const cm2_microword_t *raw);
/* Install registers as core's, in a restore of its own. */
void		seq_rig_set_core(seq_rig_t *rig, uint32_t core,
		    const seq_core_t *registers);

/*
 * A host write of registers[x] to each core x of members, as one host
 * operation through seq_host_batch(): returns whether a strict-mode
 * halt sample stopped the array. Any failure aborts.
 */
bool		seq_rig_host_write(seq_rig_t *rig, uint8_t members,
		    const seq_core_t registers[CM2_ARRAY_MAX_SECTIONS]);
/*
 * seq_host_batch() of batch, entered through seq_enter() and left
 * through seq_leave() as an entry point does, so a refusal fails the
 * sequencer. Returns the batch's status.
 */
cm2_status_t	seq_rig_host_batch(seq_rig_t *rig,
		    const seq_host_batch_t *batch, seq_host_done_t *done,
		    bool *stopped, cm2_error_t *error);

/* The array's text trace so far, NUL-terminated; "" without one. */
const char	*seq_rig_trace(seq_rig_t *rig);

/*
 * Whether the array's inference record holds the inference, and if so,
 * when cycle is not NULL, its first cycle. The record is read through
 * cm2_array_inferences(), so nothing may be queued: the caller observes
 * the array first.
 */
bool		seq_rig_exercised(const seq_rig_t *rig,
		    cm2_inference_t inference, uint64_t *cycle);

/*
 * Whether two rigs of the same cores differ in a core's observed record
 * (seq_core_observed()), which no comparison of state reaches; if so,
 * *core is the first such core. A pair of engines that claim the same
 * machine must agree on it after every operation, counts, the ring of
 * macroinstructions and the last identification alike, so a second
 * writer of any of them, on a path only one engine takes, fails the
 * pair.
 */
bool		seq_rig_observed_differ(const seq_rig_t *a,
		    const seq_rig_t *b, uint32_t *core);

/*
 * The rig's array for a machine of sections sequencers, which
 * tests/support/seq_fixture.c shares: SEQ_RIG_CHIP_PROCESSORS-processor
 * plain chips, 1,024 processors and 64 memory bits a section, and the
 * matrix boards and the direct path present without a model, and the
 * router and the cube wires modeled, held in *net, when net is not NULL,
 * or present without a model when it is; unlike the array tests'
 * machine, no bounded model of the matrix boards, since no sequencer
 * test addresses a board. *kinds, which the array keeps, is the caller's
 * to free after the array, and so is *net, by net_release(). Returns
 * the first failure's status, *array NULL then and nothing left in
 * *net.
 */
cm2_status_t	seq_rig_array_create(uint32_t sections,
		    cm2_fastpath_set_t fastpaths, bool strict,
		    cm2_budget_t *budget, net_parts_t *net,
		    cm2_chip_kind_t **kinds,
		    cm2_array_t **array, cm2_error_t *error);

#endif /* CM2_TESTS_SEQ_RIG_H */

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * A test rig for the FEBI model: a minimal sequencer behind
 * cm2_seq_port_ops_t, a scheduler that applies the access cut, and an
 * inference recorder, around one FEBI unit at 7 MHz under cost model 1.
 *
 * The sequencer is not the real one. Its input FIFO accepts pushes while
 * it has room under a capacity the test chooses, its input-ready line is
 * true while the free room reaches a threshold the test chooses, its
 * output FIFO holds the words the test makes slots produce, and its four
 * registers store what is written. Nothing else of the sequencer is
 * modeled: the rig's job is to make capacity, output events and line
 * thresholds explicit so the FEBI is tested independently of any FIFO
 * implementation (design-febi.md 11.2). A push into a full input FIFO is
 * dropped, as the board drops it (research survey 31, finding 3), and a
 * push to a sequencer the test puts in reset stops with push-in-reset; an
 * empty pop waits; a control-store register write (UCCSA or UCCSD) can be
 * scripted to stop, as the sequencer's register-mode-3 does.
 *
 * Time moves only through the scheduler. A test scripts slots by start
 * tick, each of which does one thing (consume input words, produce an
 * output word, change the exception line, halt), and the scheduler runs
 * a slot before an access exactly when the slot starts before the
 * access's first tick, runs FEBI events by their nanosecond stamps, and
 * samples the FEBI's latches after a slot that changes the lines, as the
 * machine's scheduler does (design-timing.md 6.6).
 *
 * The sequencer checks the FEBI's use of its interface: a preparation
 * with samples from another state aborts the test program, and a commit
 * of a stale, repeated, dropped, waiting or unrouted preparation fails
 * with CM2_ERR_INTERNAL.
 */

#ifndef CM2_TESTS_FEBI_RIG_H
#define CM2_TESTS_FEBI_RIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/inference.h>

#include "febi/febi.h"
#include "seq/seq_port.h"

#define FEBI_RIG_CLOCK_HZ	7000000u
#define FEBI_RIG_MAX_SLOTS	128
#define FEBI_RIG_FIFO_WORDS	1024
#define FEBI_RIG_LOG_ENTRIES	256

/*
 * A buffer for a rig unit's saved form. febi_rig_init() refuses a unit
 * whose longest form, febi_saved_max_bytes(), does not fit, so a registry
 * that outgrows it fails every rig at once, naming both sizes.
 */
#define FEBI_RIG_SAVED_BYTES	32768

/* UCSR0 bit the rig's sequencer takes as RESET: it empties both FIFOs. */
#define FEBI_RIG_UCSR0_RESET	UINT32_C(0x00000001)

/* What a scripted slot does. */
typedef enum febi_rig_action {
	FEBI_RIG_CONSUME,	/* the microcode pops count input words */
	FEBI_RIG_PRODUCE,	/* it pushes word into the output FIFO */
	FEBI_RIG_EXCEPTION,	/* the exception line becomes flag */
	FEBI_RIG_HALT		/* the sequencer halts: no later slot runs */
} febi_rig_action_t;

typedef struct febi_rig_slot {
	uint64_t		start_tick;
	cm2_seq_word_t		word;		/* PRODUCE */
	febi_rig_action_t	action;
	uint32_t		count;		/* CONSUME */
	bool			flag;		/* EXCEPTION */
} febi_rig_slot_t;

typedef struct febi_rig_params {
	const cm2_febi_eeprom_image_t *eeprom;	/* NULL: the empty log */
	/* CM2_SEQ_PROV_ bits, as the sequencer gives them */
	uint32_t	lines_prov;	/* carried by every line */
	uint32_t	reply_prov;	/* carried by every preparation */
	uint32_t	parity_prov;	/* carried by a read's parity flag */
	cm2_fastpath_set_t fastpaths;	/* the case's set */
	uint64_t	stop_at_ns;	/* advancing to it stops the machine */
	uint32_t	input_capacity;	/* words the input FIFO holds */
	uint32_t	ready_room;	/* input ready at this much free room */
	bool		bad_read_parity; /* register reads fail parity */
	bool		stop_register_writes; /* UCCSA and UCCSD writes
					   prepare a STOP (register-mode-3) */
	bool		in_reset;	/* pushes STOP with push-in-reset */
	bool		halt_stop;	/* an applied register write's halt
					   sample stops the machine */
	bool		push_claims_stop; /* a push's commit reports a stop,
					   which no push can have */
	bool		force_outcome;	/* every preparation gets forced */
	int		forced_outcome;	/* a cm2_seq_outcome_t value or not */
	bool		skew;		/* route_in_step() says no, but
					   for febi_rig_clone()'s restore */
	bool		wrong_outcomes;	/* a push WAITs, a pop is DROPPED */
	bool		next_change_behind; /* next_change() names a slot
					   before the latest stamp's tick */
	bool		strict;
} febi_rig_params_t;

typedef struct febi_rig {
	febi_rig_params_t params;
	febi_t		*febi;
	/* The sequencer. */
	cm2_seq_word_t	input[FEBI_RIG_FIFO_WORDS];
	cm2_seq_word_t	output[FEBI_RIG_FIFO_WORDS];
	uint32_t	input_first;
	uint32_t	input_count;
	uint32_t	output_first;
	uint32_t	output_count;
	uint32_t	registers[4];	/* by cm2_seq_reg_t */
	uint32_t	uccsd_reads;	/* the UCCSD cursor's steps */
	uint64_t	generation;	/* host commits and R0 changes */
	uint64_t	pushes;		/* committed pushes */
	uint64_t	pops;		/* committed pops */
	uint64_t	register_writes;
	uint64_t	samples;	/* sample() calls */
	bool		exception;
	bool		halted;
	bool		stop_recorded;	/* a STOP preparation committed */
	cm2_seq_stop_reason_t recorded_stop; /* with stop_recorded */
	/* The scheduler. */
	febi_rig_slot_t	slots[FEBI_RIG_MAX_SLOTS];
	size_t		slot_count;
	size_t		next_slot;
	uint64_t	now_ns;		/* the latest stamp advanced to */
	uint64_t	febi_samples;	/* febi_sample() calls by slots */
	uint32_t	most_slots_per_advance;	/* by one advance call */
	/* The recorder. */
	cm2_inference_record_t record;
	cm2_inference_t	log[FEBI_RIG_LOG_ENTRIES];
	size_t		log_count;	/* entries kept, at most the above */
	uint64_t	records;	/* record calls, all kept or not */
} febi_rig_t;

/*
 * A sequencer whose input FIFO holds 512 words and is ready at 256 free,
 * no provenance, no stop, the empty EEPROM log, not strict, with the
 * fast paths of fastpaths (the test case's set).
 */
void	febi_rig_default_params(febi_rig_params_t *params,
	    cm2_fastpath_set_t fastpaths);

/* Build the rig and its FEBI at time 0; release it with febi_rig_fini(). */
cm2_status_t	febi_rig_init(febi_rig_t *rig, const febi_rig_params_t *params,
		    cm2_error_t *error);
void	febi_rig_fini(febi_rig_t *rig);

/*
 * Script a slot. Slots must be added in increasing start-tick order and
 * before the scheduler reaches them; adding one out of order aborts.
 */
void	febi_rig_consume_at(febi_rig_t *rig, uint64_t tick, uint32_t count);
void	febi_rig_produce_at(febi_rig_t *rig, uint64_t tick, uint32_t data,
	    bool parity_ok);
void	febi_rig_exception_at(febi_rig_t *rig, uint64_t tick, bool flag);
void	febi_rig_halt_at(febi_rig_t *rig, uint64_t tick);

/* Put words into the FIFOs directly, as if earlier traffic had. */
void	febi_rig_fill_input(febi_rig_t *rig, uint32_t words);
void	febi_rig_fill_output(febi_rig_t *rig, uint32_t data, bool parity_ok);

/*
 * Build *copy as the original's twin: the same parameters, sequencer,
 * scheduler and record, and a fresh FEBI given the original's saved form
 * through febi_save() and febi_restore(). Fails as febi_rig_init() and
 * febi_restore() do.
 */
cm2_status_t	febi_rig_clone(febi_rig_t *copy, const febi_rig_t *original,
		    cm2_error_t *error);

/*
 * The saved form of a state of the rig's unit, written by the generated
 * encoder as febi_save() writes the unit's own, so a test can plant a
 * value no run leaves and restore it; returns the form's length.
 */
size_t	febi_rig_encode(const febi_rig_t *rig, const febi_state_t *state,
	    uint8_t bytes[FEBI_RIG_SAVED_BYTES]);

/*
 * Equality of everything a later access can observe: two FEBI states of
 * the rig's unit, by the generated comparison over the compared set,
 * which covers every field of the unit present and the Nexus (padding is
 * not state); and two rigs, by their parameters, FEBI states, sequencers,
 * preparation generations, scripts and their progress, modeled times and
 * complete inference records (every entry's first occurrence, and the
 * call count, not only the capped log). The harness's own call counters
 * (samples, febi_samples, most_slots_per_advance) count how the FEBI
 * reached a state, not what the state is, so they are left out.
 */
bool	febi_rig_state_equal(const febi_rig_t *rig, const febi_state_t *a,
	    const febi_state_t *b);
bool	febi_rig_equal(const febi_rig_t *a, const febi_rig_t *b);

/*
 * One cycle through febi_cycle(): write when write is set, with a master
 * deadline when deadline_ns is not NULL.
 */
bool	febi_rig_cycle(febi_rig_t *rig, uint64_t stamp_ns, uint32_t offset,
	    uint8_t width, bool write, uint32_t data,
	    const uint64_t *deadline_ns, fe_cycle_result_t *result,
	    febi_stop_t *stop);

/*
 * The unit's credit (febi_credit()); a failure, the rig's sequencer
 * giving a push an outcome it cannot have, is the test's bug and aborts.
 */
uint32_t	febi_rig_credit(febi_rig_t *rig);

/* Whether the recorder holds the inference; clear it between steps. */
bool	febi_rig_recorded(const febi_rig_t *rig, cm2_inference_t inference);
void	febi_rig_clear_record(febi_rig_t *rig);

/* The nanosecond a tick begins at, rounded up; and a stamp's first tick. */
uint64_t	febi_rig_tick_ns(uint64_t tick);
uint64_t	febi_rig_first_tick(uint64_t stamp_ns);

/* The ops tables, for tests that build a FEBI of their own. */
extern const cm2_seq_port_ops_t	febi_rig_seq_ops;
extern const febi_machine_ops_t	febi_rig_machine_ops;

#endif /* CM2_TESTS_FEBI_RIG_H */

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The cost model inside libcm2: the timing state, the slot function, the
 * period advance, halted time, and the parameters the FEBI and the front
 * end take from the cost-model version.
 *
 * A slot is the interval in which the sequencer executes one microword
 * and the array executes the bundle of the word before it. The board
 * registers a word's cycle-length, refresh and synchronization codes a
 * second time before its clock state machine, so the timing record of the
 * word issued in slot k decides the length of slot k + 1. The model keeps
 * that record, per section, as the section's pending record; it is the
 * one copy of a word's timing codes after its slot.
 *
 * A slot's length is a pure function of the pending records of the
 * sections the slot clocks and of the timing state; it never depends on
 * array data. The period advance, which idle skipping uses, is defined as
 * equal to calling the slot function once per slot, and the tests hold it
 * to that.
 *
 * Machine time ends at the max tick, the first tick of the latest
 * front-end time, CM2_TIME_MAX_NS, at the machine's clock. The scheduler
 * runs only slots that begin before a stamp's first tick, the period
 * advance takes the max tick as an implicit limit, and restore refuses a
 * start beyond the max tick plus the longest slot, so no tick a run holds
 * passes the max tick by more than the longest slot: every such tick
 * converts back to nanoseconds and stays far from 2^64.
 *
 * Every function here is reentrant: it touches only its arguments, and a
 * profile is a constant. A broken precondition (a clocked mask that is
 * zero or names a section the machine lacks, a period longer than the
 * array's longest, pending records that do not match the period, a clock
 * whose max tick does not fit) is a bug in cm2 and stops through
 * cm2_fatal(), as does a tick count that would pass 2^64, which the max
 * tick rules out.
 */

#ifndef CM2_CORE_TIMING_IMPL_H
#define CM2_CORE_TIMING_IMPL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * cm2_timing_record_t, the timing record formation fills, comes from the
 * generated header through bundle.h, with CM2_ARRAY_MAX_SECTIONS.
 */
#include <cm2/bundle.h>
#include <cm2/cdefs.h>
#include <cm2/error.h>
#include <cm2/timing.h>

/*
 * The cost model's state, cm2_timing_state_t: everything time depends on
 * besides the timing records. src/core/timing.schema declares it, with
 * its members in saved-form order, and state-gen writes its struct into
 * the header below and its functions into core/timing_state_gen.h. It is
 * canonical machine state, holds no host value or pointer, and is
 * restored only through cm2_timing_restore(), from the saved form
 * cm2_timing_save() writes.
 *
 * Refresh requests arrive at the multiples of I, so the next one is
 * derived, the first multiple of I after next_start_tick, and a request
 * arrived in the interval (a, b] exactly when a / I != b / I. A request
 * waits only once one has arrived, so refresh_pending implies
 * next_start_tick >= I. Records of sections at or beyond sections are the
 * reset word's. The members' order, which is the saved form's, puts
 * next_start_tick and the pending records, which every slot reads,
 * first: an order with the pending records after sections measured
 * slower in the slot function.
 */
#include "core/timing_state_types_gen.h"

/* The number of CLK-CNTL codes: the field is 4 bits wide. */
#define CM2_TIMING_CLK_CODES		16

/*
 * Every parameter of one cost-model version, as one list, so that the
 * structure and every walk over it, such as the version's profile digest,
 * expand the same members:
 *
 *   version                 the cost-model version
 *   name                    its name, "cm2-cost-1"
 *   clk_ticks               ticks per CLK-CNTL code; 0 marks an undefined
 *                           code
 *   page_fault_ticks        the least length of a slot whose word signalled
 *                           NEW PAGE
 *   refresh_ticks           W, the length of one refresh
 *   refresh_interval_ticks  I, the interval between refresh requests
 *   fe_quantum_ns           a running guest's yield interval
 *   hbus_limit_step_ns      the FEBI's HBUS limit per step of its CSR code
 *   eeprom_write_ns         how long after its stamp an EEPROM byte commits
 *
 * Scalars expand as SCALAR(type, member), the name as STRING(member) and
 * tables as TABLE(type, member, count).
 *
 * No member gives the time a front-end instruction takes. That is the
 * front-end machine's, and the model computes nothing from it: every
 * stamp is already a time on the front end's clock, and the machine
 * advances to a stamp the same way whatever rate produced it.
 */
#define CM2_TIMING_PROFILE_MEMBERS(SCALAR, STRING, TABLE)		\
	SCALAR(uint32_t,	version)				\
	STRING(			name)					\
	TABLE(uint8_t,		clk_ticks, CM2_TIMING_CLK_CODES)	\
	SCALAR(uint8_t,		page_fault_ticks)			\
	SCALAR(uint8_t,		refresh_ticks)				\
	SCALAR(uint32_t,	refresh_interval_ticks)			\
	SCALAR(uint64_t,	fe_quantum_ns)				\
	SCALAR(uint64_t,	hbus_limit_step_ns)			\
	SCALAR(uint64_t,	eeprom_write_ns)

/*
 * One static const instance per version; a machine holds a pointer to
 * the instance it was created with.
 */
typedef struct cm2_timing_profile {
#define SCALAR(type, member)		type member;
#define STRING(member)			const char *member;
#define TABLE(type, member, count)	type member[count];
	CM2_TIMING_PROFILE_MEMBERS(SCALAR, STRING, TABLE)
#undef TABLE
#undef STRING
#undef SCALAR
} cm2_timing_profile_t;

/*
 * The context of the state's generated functions: what the checks of the
 * state read besides the state, the machine's profile and clock. The
 * section count is the state's own parameter field, which restore holds
 * to the machine's. The generated parse, restore, check and relations
 * read the context, through the hooks in timing.c; cm2_timing_restore()
 * builds it from the machine. Encoding, the digest, the comparisons and
 * the resets read none of it, since no field is live and no reset rule
 * is a hook, which the assertion below holds state-gen to, so callers
 * that have no profile, such as cm2_timing_save(), pass NULL.
 */
typedef struct cm2_timing_context {
	const cm2_timing_profile_t	*profile;
	uint32_t			 clock_hz;
} cm2_timing_context_t;

_Static_assert(CM2_TIMING_STATE_CONTEXT_FREE &&
    CM2_TIMING_RECORD_CONTEXT_FREE,
    "the timing state's encoding, comparisons and resets read "
    "no context");

/* What one slot, or a run of periods, contained. */
typedef struct cm2_timing_events {
	uint64_t	slots;		/* microcycles */
	uint64_t	ls_edges;	/* LS edges crossed, in refreshes too */
	uint64_t	refreshes;	/* refresh cycles served */
	uint64_t	page_faults[CM2_ARRAY_MAX_SECTIONS];
} cm2_timing_events_t;

/*
 * The slot the sequencer just issued a word into. ls_edges counts the
 * edges e with start_tick < e <= end_tick, so the counts of adjacent
 * slots add.
 */
typedef struct cm2_timing_slot {
	uint64_t		start_tick;	/* when the slot began */
	uint64_t		end_tick;	/* when the next slot begins */
	cm2_timing_events_t	events;
} cm2_timing_slot_t;

/*
 * Select a version's profile for a clock and put the state at tick 0,
 * with the reset word's pending record in every section and no request
 * waiting. Fails with CM2_ERR_UNSUPPORTED for a version the build lacks
 * or a clock the version does not support, and with CM2_ERR_INVALID for
 * a section count other than 1, 2 or 4; neither output changes then.
 */
cm2_status_t	cm2_timing_init(cm2_timing_state_t *state,
		    uint32_t version, uint32_t clock_hz, uint32_t sections,
		    const cm2_timing_profile_t **profilep, cm2_error_t *error);

/*
 * The first version number reserved for research builds. Numbers below
 * it are ordinary versions, cm2's own. A research build never reuses an
 * ordinary version's number: a profile it changes takes a number from
 * here up. cm2's version table holds no such number, so a build of the
 * tree refuses a recording or a snapshot that names one as a version it
 * lacks.
 */
#define CM2_TIMING_RESEARCH_VERSION_MIN	1000u

/* The profile of a version, or NULL when the build does not contain it. */
const cm2_timing_profile_t	*cm2_timing_profile_lookup(uint32_t version);

/*
 * The profile of the version table's entry at index, in the table's
 * order, or NULL at or past the table's end. The tests walk the table
 * through it, so that no second list of versions can fall out of step
 * with the table.
 */
const cm2_timing_profile_t	*cm2_timing_profile_at(size_t index);

/*
 * The max tick at clock_hz: ceil((2^63 - 1) * clock_hz / 250,000,000),
 * the first tick of CM2_TIME_MAX_NS. The machine's clock is one a
 * version supports, so a clock of 0 Hz or of 500 MHz or more, where the
 * max tick and a slot past it would not fit 64 bits, is a bug in the
 * caller and stops through cm2_fatal().
 */
uint64_t	cm2_timing_max_tick(uint32_t clock_hz);

/*
 * Time a slot that clocks the sections of clocked, from their pending
 * records, then make records[s] the pending record of each section s in
 * clocked. The pending records of other sections stay. Cannot fail on a
 * state init or restore produced: records come from formation, which
 * keeps them canonical, and an undefined CLK-CNTL code never executes.
 */
void		cm2_timing_slot(const cm2_timing_profile_t *profile,
		    cm2_timing_state_t *state, uint8_t clocked,
		    const cm2_timing_record_t records[CM2_ARRAY_MAX_SECTIONS],
		    cm2_timing_slot_t *slot);

/*
 * Advance over up to max_periods repetitions of a period of p slots that
 * each clock the sections of clocked, whose records period[0..p-1] are
 * given in order, stopping before a period one of whose slots would begin
 * at or after limit_tick or the max tick at clock_hz, the machine's
 * clock, whichever is earlier, so that only whole periods apply. Requires
 * the pending records of those sections to equal period[p - 1], p to be
 * 1 to CM2_ARRAY_PERIOD_MAX, and a clock that cm2_timing_max_tick()
 * accepts. Returns the periods applied and stores their events; the
 * state and events are exactly those of calling cm2_timing_slot() once
 * per slot of those periods.
 *
 * The cost is at least one stepped period, p slot calls, per refresh
 * request served, so callers bound the modeled interval with
 * limit_tick: a period that allows refresh, advanced with no limit,
 * steps toward the max tick through about 1.2 * 10^15 requests at
 * 7 MHz. A period that never allows refresh costs at most two jumps and
 * two stepped periods whatever the limit.
 */
uint64_t	cm2_timing_advance_periods(const cm2_timing_profile_t *profile,
		    uint32_t clock_hz, cm2_timing_state_t *state,
		    uint8_t clocked,
		    const cm2_timing_record_t (*period)[CM2_ARRAY_MAX_SECTIONS],
		    uint32_t p, uint64_t max_periods, uint64_t limit_tick,
		    cm2_timing_events_t *events);

/*
 * Let modeled time pass with no slot (no core runs) up to tick. Refresh
 * continues while no slot runs, so afterwards no request waits. Does
 * nothing when tick is not later than the next slot's start. The pending
 * records stay.
 */
void		cm2_timing_idle_until(const cm2_timing_profile_t *profile,
		    cm2_timing_state_t *state, uint64_t tick);

/*
 * Make the pending records of mask's sections the reset word's (code 0,
 * refresh allowed, no synchronization, no new page). Nothing else
 * changes: other sections keep theirs, and a waiting request keeps
 * waiting.
 */
void		cm2_timing_reset_pending(cm2_timing_state_t *state,
		    uint8_t mask);

/*
 * Whether section's pending record is the reset word's, the record
 * cm2_timing_reset_pending() sets: both share its one definition. A
 * section at or beyond the state's sections is a bug in the caller and
 * stops through cm2_fatal(). Pure.
 */
bool		cm2_timing_reset_word_pending(const cm2_timing_state_t *state,
		    uint32_t section);

/* The HBUS waiting limit of CSR code 0..15, in ns, in either mode. */
uint64_t	cm2_timing_hbus_limit_ns(const cm2_timing_profile_t *profile,
		    uint32_t code, bool asynchronous);

/* How long after its stamp an accepted EEPROM byte commits, in ns. */
uint64_t	cm2_timing_eeprom_write_ns(const cm2_timing_profile_t *profile);

/*
 * Whether a Nexus clock-select request for code 0..3 names the configured
 * clock clock_hz. Any other request is the modeled stop clock-change.
 */
bool		cm2_timing_clock_request_ok(const cm2_timing_profile_t *profile,
		    uint32_t clock_hz, uint32_t requested_code);

/*
 * The size of the saved timing state, the one form a snapshot holds and
 * restore reads: the encoding of the state's fields in schema order, which
 * cm2_timing_state_encode() writes:
 *
 *   bytes 0-7    next_start_tick, least significant byte first
 *   bytes 8-23   pending[0..3], four bytes each: clk_cntl, then
 *                ref_cntl, sync_cntl and new_page, each 0 or 1
 *   byte  24     sections
 *   byte  25     refresh_pending, 0 or 1
 *
 * state-gen derives it from the schema, since no field's length varies.
 */
#define CM2_TIMING_STATE_BYTES		CM2_TIMING_STATE_SAVED_BYTES

/* Write the state in its saved form, through the generated encoder. */
void		cm2_timing_save(const cm2_timing_state_t *state,
		    uint8_t bytes[CM2_TIMING_STATE_BYTES]);

/* The state's digest (core/digest.h) of its saved form. */
uint64_t	cm2_timing_digest(const cm2_timing_state_t *state);

/*
 * Replace the state with a saved one through the generated
 * cm2_timing_state_restore(), which parses the bytes into a local copy,
 * checks every element as it reads it and then the relations, and
 * assigns the copy only when all pass. The machine's clock is clock_hz,
 * one cm2_timing_max_tick() accepts. On a refusal the state is as it was
 * and the error names the element and the values compared:
 * CM2_ERR_MISMATCH for a section count other than the machine's (design
 * D10), whatever else in the form is wrong, since the parse's parameter
 * preflight compares it before any element is checked;
 * CM2_ERR_INVALID for a form longer or shorter than
 * CM2_TIMING_STATE_BYTES, a flag byte other than 0 or 1, a pending
 * record whose CLK-CNTL code is out of range or undefined, a next start
 * beyond the max tick plus the version's longest slot, a record of a
 * section at or beyond the section count other than the reset word's,
 * or a waiting request while the next start is below I.
 */
cm2_status_t	cm2_timing_restore(const cm2_timing_profile_t *profile,
		    uint32_t clock_hz, cm2_timing_state_t *state,
		    const uint8_t *bytes, size_t length, cm2_error_t *error);

/*
 * The check a snapshot restore makes once it knows T, the snapshot's time:
 * the next slot starts no later than the first tick at or after t_ns plus
 * the profile's longest slot, which every rest point meets, since the
 * machine runs slots only until one passes the time it is advanced to.
 * CM2_ERR_INVALID naming both ticks.
 */
cm2_status_t	cm2_timing_check_at(const cm2_timing_state_t *state,
		    const cm2_timing_profile_t *profile, uint32_t clock_hz,
		    uint64_t t_ns, cm2_error_t *error);

#endif /* CM2_CORE_TIMING_IMPL_H */

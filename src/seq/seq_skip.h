/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Idle skipping: the skipper that finds a loop's period, decides whether
 * it repeats, and applies further periods in closed form. Private to
 * src/seq/ and its tests.
 *
 * The skipper watches every committed slot (seq_skip_watch(), which
 * seq_slot() calls) and moves between three phases:
 *
 * - Watching. A slot after which any running core's next address is
 *   at or below the address it executed (a backward branch, or a branch
 *   to itself) names every running core's next address a candidate
 *   head, so cores looping out of phase are watched too. Unless the
 *   head is in back-off, or would make the log a candidate for no
 *   summary (seq_skip_open_log()), the skipper captures the slot
 *   environment, everything a slot reads besides its word, the
 *   memories and its samples, and starts logging.
 * - Logging. Each later slot is logged: every running core's address,
 *   the bundle and the timing records. The log fails when a slot has an
 *   effect besides its bundle or an active bundle, or when
 *   CM2_ARRAY_PERIOD_MAX slots pass without every core back at its head.
 *   With seq-active-skip on the log also takes active bundles and
 *   samples, keeps what active skipping evaluates further periods from,
 *   and runs under the array's audit (seq_skip_active.c), at a head
 *   named where every running core branched back. When every
 *   core is back, the
 *   observed period of p slots ends and is summarized if it is eligible:
 *   the environment returned to the captured one apart from at most one
 *   counting register per core and the performance monitor's count; the
 *   counting register changed by one and is read by one word alone, in
 *   the counting form; and no word uses the monitor. A period that is not
 *   eligible for an idle summary may become an active summary.
 * - Summarized. A summary lives while every stepped slot follows its log
 *   with no effect but its bundle and the host generation stays; any
 *   other slot ends it. At the head (position 0) seq_skip_apply() first
 *   makes the head re-check, then skips as many periods as the counting
 *   registers' tests, the budget, the array's cycle limit and the limit
 *   tick allow, through the cost model's period advance, the array's
 *   periodic repeat and seq_skip_batch().
 * - Active. An active summary lives until it is applied or the next
 *   slot is stepped (seq_skip_active.c).
 *
 * The lifetime keeps the memories as the observed period read them: no
 * slot since had an effect but its bundle, and no host operation took
 * place, so nothing a loop's outer code does needs to be listed. It does
 * not keep the registers: a period along the log can act differently
 * where a test's two outcomes reach the same address. The head re-check
 * covers that: the environment equals the head's again, the counting
 * registers and monitor counts exempt, and no tested count read 0 in the
 * observed period, an outcome the following periods do not take.
 *
 * The skipper's state is derived: snapshots omit it, and a run rebuilds
 * it by observing a period again.
 */

#ifndef CM2_SEQ_SEQ_SKIP_H
#define CM2_SEQ_SEQ_SKIP_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/array.h>
#include <cm2/bundle.h>

#include "core/timing_impl.h"
#include "seq/microword.h"
#include "seq/seq.h"
#include "seq/seq_types.h"

/* The heads whose failures the back-off remembers, oldest replaced. */
#define SEQ_SKIP_BACKOFF_HEADS	8
/* The most consecutive failures counted: a wait of 2^16 loop-backs. */
#define SEQ_SKIP_BACKOFF_LIMIT	16

/* How a core's one counting register changes per period. */
typedef enum seq_count {
	SEQ_COUNT_NONE,		/* no register changes */
	SEQ_COUNT_UP,		/* it gains 1 per period, modulo 2^32 */
	SEQ_COUNT_DOWN		/* it loses 1 per period, modulo 2^32 */
} seq_count_t;

typedef struct seq_counter {
	seq_count_t	count;
	uint8_t		reg;	/* 0..63, unless count is SEQ_COUNT_NONE */
	bool		tested;	/* the next word tests the counting result */
	bool		read_zero; /* the observed period's result was 0 */
	bool		last;	/* the counting word ends the period */
} seq_counter_t;

/*
 * What idle skipping learned from one observed period, and where the
 * running cores stand in it. address[j][x] is the 18-bit micro-address
 * core x executes in the period's slot j; bundles[j] is the bundle slot
 * j issues and timing[j] the timing records it issues. While a period is
 * being logged, period counts the slots logged so far.
 */
typedef struct seq_summary {
	cm2_bundle_t		bundles[CM2_ARRAY_PERIOD_MAX];
	cm2_timing_record_t	timing[CM2_ARRAY_PERIOD_MAX]
				      [CM2_ARRAY_MAX_SECTIONS];
	uint32_t		address[CM2_ARRAY_PERIOD_MAX]
				       [CM2_ARRAY_MAX_SECTIONS];
	seq_counter_t		counter[CM2_ARRAY_MAX_SECTIONS];
	uint8_t			period;		/* 1..CM2_ARRAY_PERIOD_MAX */
	uint8_t			position;	/* slots past the head */
} seq_summary_t;

/* The skipper's phase; zero, watching, is a fresh sequencer's. */
typedef enum seq_skip_phase {
	SEQ_SKIP_WATCHING,	/* no log and no summary */
	SEQ_SKIP_LOGGING,	/* logging the period after a head */
	SEQ_SKIP_SUMMARIZED,	/* an idle summary lives */
	SEQ_SKIP_ACTIVE		/* an active summary lives */
} seq_skip_phase_t;

/*
 * What active skipping keeps of one logged slot, beside the summary's
 * bundle, timing records and addresses: the environment the slot's
 * commit left, which the next slot read; each executing core's effects
 * record and samples; and the may_raise_error mark the array gave the
 * slot's bundle, which the skip enters into the error marks of the
 * sections the bundle clocks.
 */
typedef struct seq_active_slot {
	seq_environment_t	after;
	seq_effects_t		effects[CM2_ARRAY_MAX_SECTIONS];
	seq_samples_t		samples[CM2_ARRAY_MAX_SECTIONS];
	bool			may_raise_error;
} seq_active_slot_t;

/* The periods one application of an active summary evaluates at most. */
#define SEQ_ACTIVE_CHUNK	256

/*
 * The log and the evaluation state of active skipping. The environment
 * before slot 0 is the skipper's head environment, and the environment
 * before slot j > 0 is slot[j - 1].after; the evaluation reads the log
 * and never writes it. working holds the cores a computed slot reads:
 * the logged cores before the slot, the machine's sequencers' only, with
 * the current varying registers and MADDR lines written in; the entries
 * past the machine's sequencers stay zero, as no slot reads a core
 * outside its machine. maddr[j][x] keeps core x's observed lines before
 * slot j, for j from 0 to the period, and reads[j] has bit x when core
 * x's word in slot j reads reg[x]. advance is the serial of the advance
 * whose slots ended the log (seq_env_t), and token the array's name for
 * the audited window.
 * value[i][x] is core x's varying register after the i-th evaluated
 * period, and lines[i][j][x] the MADDR lines of core x's record in slot j
 * of that period, which the quiet repeat takes. Derived state, held in
 * seq_t beside the skipper and charged with it.
 */
typedef struct seq_active {
	seq_active_slot_t	slot[CM2_ARRAY_PERIOD_MAX];
	seq_core_t		working[CM2_ARRAY_MAX_SECTIONS];
	uint32_t		maddr[CM2_ARRAY_PERIOD_MAX + 1]
				     [CM2_ARRAY_MAX_SECTIONS];
	uint32_t		reads[CM2_ARRAY_PERIOD_MAX];
	int8_t			reg[CM2_ARRAY_MAX_SECTIONS];	/* -1: none */
	uint64_t		period_ticks;	/* the observed period's */
	uint64_t		host_generation; /* the log's */
	uint64_t		advance;	/* the summary's advance */
	cm2_array_quiet_token_t	token;		/* the audited window */
	uint32_t		value[SEQ_ACTIVE_CHUNK]
				     [CM2_ARRAY_MAX_SECTIONS];
	uint32_t		lines[SEQ_ACTIVE_CHUNK]
				     [CM2_ARRAY_PERIOD_MAX]
				     [CM2_ARRAY_MAX_SECTIONS];
} seq_active_t;

/*
 * A head whose log failed or whose period was refused: it is not tried
 * again for wait more loop-backs to it. cores 0 marks an unused entry,
 * since a slot always has a running core.
 */
typedef struct seq_skip_backoff {
	uint32_t	head[CM2_ARRAY_MAX_SECTIONS];	/* 18-bit addresses */
	uint32_t	wait;		/* loop-backs left before a try */
	uint8_t		cores;		/* the running cores at the head */
	uint8_t		failures;	/* consecutive, at most the limit */
} seq_skip_backoff_t;

/*
 * The skipper of one machine's sequencers, kept in seq_t. head, cores
 * and host_generation name the head and its environment while logging
 * and while a summary lives; head_environment is the environment
 * captured at the head, which logging and active skipping read. While
 * logging, log_idle says the log is still a candidate for an idle
 * summary, auditing that it is still a candidate for an active one,
 * with the array's audit open over it, active_refused the clause that
 * ended the active candidacy, NULL while it lasts, and log_cycle and
 * log_tick are the first logged slot's issue cycle and start tick; the
 * log ends when it is a candidate for neither. all_branched_back says
 * every running core branched back in the slot that named the head,
 * which an active candidacy requires (seq_skip_open_log()).
 */
typedef struct seq_skipper {
	seq_skip_phase_t	phase;
	seq_environment_t	head_environment;
	seq_summary_t		summary;	/* the log while logging */
	uint64_t		host_generation;
	uint32_t		head[CM2_ARRAY_MAX_SECTIONS];
	uint8_t			cores;		/* the cores the period runs */
	bool			all_branched_back;
	bool			auditing;
	bool			log_idle;
	const char		*active_refused;
	uint64_t		log_cycle;
	uint64_t		log_tick;
	seq_skip_backoff_t	backoff[SEQ_SKIP_BACKOFF_HEADS];
	uint8_t			backoff_oldest;	/* the entry replaced next */
} seq_skipper_t;

/*
 * What one committed slot did, as the skipper watches it: its issue
 * cycle and its ticks, the bundle it issued, whether the array found it
 * idle and the may_raise_error mark it gave it, and for each executing
 * core the address it executed, the address it executes next, its
 * effects record and its samples.
 */
typedef struct seq_skip_slot {
	uint64_t		 cycle;
	uint64_t		 start_tick;
	uint64_t		 end_tick;
	const cm2_bundle_t	*bundle;
	const seq_effects_t	*effects[CM2_ARRAY_MAX_SECTIONS];
	const seq_samples_t	*samples[CM2_ARRAY_MAX_SECTIONS];
	uint32_t		 address[CM2_ARRAY_MAX_SECTIONS];
	uint32_t		 next_address[CM2_ARRAY_MAX_SECTIONS];
	uint8_t			 executed;
	bool			 idle;
	bool			 may_raise_error;
} seq_skip_slot_t;

/*
 * The members of a core the comparison of an observed period leaves
 * out: one register of the 2901 file, the counting register, and the
 * monitor's count.
 */
typedef struct seq_core_exempt {
	int	reg;		/* 0..63, or -1 for none */
	bool	pm_count;
} seq_core_exempt_t;

/*
 * The machine's skipper and active skipping's log; defined in seq.c,
 * which keeps both in seq_t.
 */
seq_skipper_t	*seq_skipper(seq_t *seq);
seq_active_t	*seq_skip_active(seq_t *seq);

/*
 * Watch a slot that committed and did not stop: keep or end a summary,
 * log a period, or name a candidate head, and note in *result a summary
 * made, a summary ended (the lifetime rule) or a period refused (the
 * eligibility clause). Only seq_slot() calls it, with seq-idle-skip or
 * seq-active-skip on. Returns the status of the array's audit begin or
 * end when one fails (CM2_ERR_NOMEM, CM2_ERR_INTERNAL), after which the
 * machine has failed, and CM2_ERR_INTERNAL when an audited window does
 * not cover the log's slots.
 */
cm2_status_t	seq_skip_watch(seq_t *seq, const seq_env_t *env,
		    const seq_skip_slot_t *slot, seq_slot_result_t *result,
		    cm2_error_t *error);

/*
 * Whether the skipper is logging under the array's audit, so that the
 * slot drains its bundle at its end, as lockstep does.
 */
bool		seq_skip_auditing(seq_t *seq);

/* Copy the slot environment from where the machine keeps it. */
void		seq_environment_capture(const seq_environment_view_t *view,
		    seq_environment_t *environment);
/*
 * Compare a captured environment with the environment as the machine
 * keeps it, member by member of the environment's list; exempt[x]
 * applies to core x. Returns the name of the first member that differs,
 * or NULL when they match.
 */
const char	*seq_environment_matches(const seq_environment_t *before,
		    const seq_environment_view_t *after,
		    const seq_core_exempt_t exempt[CM2_ARRAY_MAX_SECTIONS]);
/*
 * Whether two cores differ in the compared set, leaving out what exempt
 * names (NULL: nothing); the first difference in *difference unless it
 * is NULL. Pure.
 */
bool		seq_core_differs_exempt(const seq_core_t *a,
		    const seq_core_t *b, const seq_core_exempt_t *exempt,
		    cm2_schema_difference_t *difference);

/*
 * The further periods a tested counter lets repeat, K_c, from the value
 * c1 its counting register holds at the head, the result the period's
 * test has just read. A loop that ran with c1 nonzero runs while the
 * result is not zero, and the first period to exit is the one whose
 * result reaches 0; a loop that ran with c1 zero runs while it is zero,
 * and the first further period exits. count is SEQ_COUNT_UP or
 * SEQ_COUNT_DOWN. Pure.
 */
uint64_t	seq_skip_repeats(seq_count_t count, uint32_t c1);

/*
 * The further periods a counter whose counting word ends the period
 * lets repeat, from the value c1 its register holds at the head, the
 * result whose status the period starts with: those whose results are
 * neither 0 nor across bit 31 from c1. Each such result latches the
 * status c1 latched, since the counting form's status is its result's
 * zero and sign bits and its carry (seq_alu.c), which counting up sets
 * only for the result 0 and counting down clears only for the result
 * 2^32 - 1, whose count started at 0. 0 when c1 is 0, and counting down
 * when c1 is 2^32 - 1. count is SEQ_COUNT_UP or SEQ_COUNT_DOWN. Pure.
 */
uint64_t	seq_skip_status_repeats(seq_count_t count, uint32_t c1);

/*
 * Whether u is a counting word of register c in direction count: its DP
 * fields compute c + 1 (up) or c - 1 (down) for every value of c and
 * write the result to c alone, every other field is on the allowlist or
 * decodes to 0, and its records read neither the Y bus nor bound_error.
 * Pure; seq_skip_counting.c, which needs only the decoder.
 */
bool		seq_skip_counting_word(const microword_t *u, uint32_t c,
		    seq_count_t count);

/*
 * What seq_skip.c and seq_skip_active.c share. seq_skip_covers(): whether
 * core is among cores. seq_skip_period_word(): the decoded word core
 * executes in the logged period's slot j. seq_skip_period_uses_monitor():
 * whether a word of the logged period uses the monitor.
 * seq_skip_backoff_fail(): the head failed again. seq_skip_open_log():
 * capture the environment at the skipper's head and start logging, a
 * candidate for an idle summary with seq-idle-skip on and for an active
 * one with seq-active-skip on at a head named where every running core
 * branched back, opening the array's audit for it, or else leaves the
 * skipper watching; it fails as the audit's begin fails.
 */
bool		seq_skip_covers(uint8_t cores, uint32_t core);
const microword_t *seq_skip_period_word(seq_t *seq,
		    const seq_skipper_t *skipper, uint32_t slot, uint32_t core,
		    microword_t *scratch);
bool		seq_skip_period_uses_monitor(seq_t *seq,
		    const seq_skipper_t *skipper);
void		seq_skip_backoff_fail(seq_skipper_t *skipper);
cm2_status_t	seq_skip_open_log(seq_t *seq, const seq_env_t *env,
		    seq_skipper_t *skipper, cm2_error_t *error);

/*
 * Active skipping (seq_skip_active.c). seq_skip_active_log() keeps what
 * active skipping needs of logged slot j. seq_skip_active_summarize()
 * decides whether the logged period of a log that stayed a candidate
 * for an active summary, which the closed audit's result describes,
 * becomes one: it sets *refused to NULL when it does, with the summary
 * made at the head, or else to the refusing clause; a window that does
 * not cover the log's slots fails with CM2_ERR_INTERNAL.
 * seq_skip_active_apply() applies the living active summary, as
 * seq_skip_apply() describes.
 */
void		seq_skip_active_log(seq_t *seq, const seq_env_t *env,
		    const seq_skip_slot_t *slot, uint32_t j);
cm2_status_t	seq_skip_active_summarize(seq_t *seq, const seq_env_t *env,
		    seq_skipper_t *skipper, const cm2_array_audit_t *audit,
		    const char **refused, cm2_error_t *error);
cm2_status_t	seq_skip_active_apply(seq_t *seq, const seq_env_t *env,
		    uint64_t limit_tick, seq_skip_result_t *result,
		    cm2_error_t *error);

#endif /* CM2_SEQ_SEQ_SKIP_H */

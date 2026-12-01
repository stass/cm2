/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The machine's private entries: building a machine whose stream someone
 * else begins (design-sequencer.md 7.3), what the native loader of
 * src/core/boot.c reads and adds (design-sequencer.md 7.4), and the
 * readings engine pairs and tests compare (design-sequencer.md 11.4).
 *
 * A machine built by machine_create_unbegun() is driven only through its
 * funnel: the full-system session, replay and the posting pair begin a
 * stream of their own on it, so the native API's register, run and step
 * calls refuse it with CM2_ERR_INVALID.
 */

#ifndef CM2_CORE_MACHINE_IMPL_H
#define CM2_CORE_MACHINE_IMPL_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/array.h>
#include <cm2/budget.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/inference.h>
#include <cm2/machine.h>
#include <cm2/sha256.h>

#include "core/schema.h"
#include "frontend/frontend.h"
#include "seq/seq.h"

/*
 * Build a machine as cm2_machine_create() does, but begin no stream.
 * *funnel is the machine's funnel, which the machine owns and frees; the
 * caller starts any recording on it and then calls fe_begin(). Fails as
 * cm2_machine_create() does, with *machine and *funnel NULL.
 */
cm2_status_t	machine_create_unbegun(const cm2_config_t *config,
		    const cm2_machine_params_t *params,
		    cm2_machine_t **machine, fe_funnel_t **funnel,
		    cm2_error_t *error);

/* The configuration the machine was built from. */
const cm2_config_t *machine_config(const cm2_machine_t *m);

/*
 * What a recording of the machine's stream names it by (fe_record_ident_t):
 * its configuration's canonical text and that text's hash, its initial
 * FEBI EEPROM digest, its cost model and its run parameters (the budget
 * limits and the strict switch). The felink fields and the
 * version string are zero, for the route that drives the stream to fill.
 * A machine is built only from a configuration that passes validation,
 * so rendering it cannot fail.
 */
void		machine_record_ident(const cm2_machine_t *m,
		    fe_record_ident_t *ident);

/*
 * The parameters to build the machine of a recording with, for its
 * replay, taken from its identification alone: the recorded cost model
 * and run parameters, the default fast paths, which cannot change a run
 * and which a caller may turn off,
 * and the empty-log FEBI EEPROM, the only initial EEPROM a recording is
 * made with, which the header names by digest and the replay checks. A
 * cost model this build lacks fails the machine's creation, naming it.
 */
void		machine_params_of_recording(const fe_record_ident_t *ident,
		    cm2_machine_params_t *params);

/* The fast paths the machine runs with. */
cm2_fastpath_set_t machine_fastpaths(const cm2_machine_t *m);

/* Whether the machine was built with the strict switch. */
bool		machine_strict(const cm2_machine_t *m);

/*
 * Warn about an input file the machine loads, whose SHA-256 is digest:
 * an entry of the warning log with text, at the next cycle to issue.
 */
void		machine_warn_file(cm2_machine_t *m,
		    const cm2_sha256_digest_t *digest, const char *text);

/*
 * The machine's funnel, for a caller that drives a restored machine's
 * stream itself, as replay from a snapshot does, and for tests that read
 * how the run ended (fe_ended()): the machine owns it.
 */
fe_funnel_t	*machine_funnel(cm2_machine_t *m);

/*
 * The machine's array, for a test that plants an element through
 * cm2_array_restore() that no program of its own reaches, as an edit of
 * a snapshot would. Nothing else changes the array behind the machine.
 */
cm2_array_t	*machine_array(cm2_machine_t *m);

/*
 * The machine's state digest: the digest of every row of the snapshot's
 * root table that has one, folded in table order: the cost model's, the
 * array's (cm2_array_state_digest(), which drains it, with memory when
 * with_memory), the sequencer's and the FEBI's. The identity, the funnel
 * and the machine row have none (machine.c says why). Equal canonical
 * states give equal digests; the digest is a hash, so the converse is no
 * proof.
 * Fails as the array's drain fails.
 */
cm2_status_t	machine_state_digest(cm2_machine_t *m, bool with_memory,
		    uint64_t *digest, cm2_error_t *error);

/*
 * Whether a and b, machines of one configuration, differ in what a
 * snapshot saves, the set snapshot-continue runs compare: *root names
 * the first root of the snapshot's table that differs, or is NULL.
 * Unlike a save it reads stopped machines too, whose state no snapshot
 * holds. Fails as the arrays' drains fail.
 *
 * machine_compared_differs() is the same over the compared set, the
 * saved fields and the transient ones, of every root the state digest
 * covers, as engine pairs compare machines; memory is compared only when
 * with_memory. The roots the digest leaves out are left out here too:
 * the identity, which the machine was built from, and the funnel and the
 * machine row, where two runs that pace one stream differently reach the
 * same machine with different values.
 */
cm2_status_t	machine_saved_differs(cm2_machine_t *a, cm2_machine_t *b,
		    const char **root, cm2_error_t *error);
cm2_status_t	machine_compared_differs(cm2_machine_t *a, cm2_machine_t *b,
		    bool with_memory, const char **root, cm2_error_t *error);

/*
 * The machine's inference record as an observer reads it: the array
 * drained first, so the record holds every entry of the bundles issued
 * so far. Fails as the drain fails.
 */
cm2_status_t	machine_inferences(cm2_machine_t *m,
		    cm2_inference_record_t *record, cm2_error_t *error);

/*
 * A view of the machine's array with every bundle issued so far
 * executed, for tests that read processor memory and other elements
 * through cm2_array_read(). The view stays current until the machine
 * next runs or takes an access. Fails as the drain fails.
 */
cm2_status_t	machine_array_view(cm2_machine_t *m, cm2_array_view_t *view,
		    cm2_error_t *error);

/*
 * What cm2-bench's seq-step records of a machine's slots: the sequencer,
 * whose memories a replay reads; the slot environment by value, as the
 * next slot reads it, which changes only when a slot or a host operation
 * commits; and an observer that sees each executing core's samples,
 * delta and effects record before the slot commits (seq.h), NULL to
 * remove it. Observing changes no result.
 */
const seq_t	*machine_seq(const cm2_machine_t *m);
void		 machine_slot_environment(const cm2_machine_t *m,
		    seq_environment_t *environment);
void		 machine_observe_slots(cm2_machine_t *m,
		    const seq_slot_observer_t *observer);

/*
 * Machine snapshots (docs/design-snapshot.md 5.3, 6.1, 6.2, 7.2). The
 * routes whose streams have snapshots are FE_ROUTE_FULL_SYSTEM and
 * FE_ROUTE_NATIVE_API, in one table in machine.c; every call refuses
 * another route with CM2_ERR_UNSUPPORTED.
 *
 * machine_check_snapshot_route() is CM2_OK for those routes, and
 * otherwise CM2_ERR_UNSUPPORTED naming the route.
 *
 * machine_snapshot_ready() checks that m's stream is at a rest point on
 * route, begun on route and not ended, its last completion equal to its
 * last reply; then drains m's array and checks that neither m nor a
 * sequencer core has stopped. CM2_ERR_INVALID names the first condition
 * that fails, a stop by its code and explanation. A drain that stops the
 * array met a bundle that may stop queued at a rest point, which the
 * sequencer never leaves, and is CM2_ERR_INTERNAL. It writes nothing.
 *
 * machine_snapshot_write() writes a machine snapshot of m's stream on
 * route to fd: machine_snapshot_ready(), then the header and every root
 * in table order. The errors of machine_snapshot_ready(), CM2_ERR_NOMEM,
 * and CM2_ERR_IO for a write error, after which the caller removes the
 * file. Fills *digest, which may be NULL, with the snapshot digest.
 */
cm2_status_t	machine_check_snapshot_route(fe_route_t route,
		    cm2_error_t *error);
cm2_status_t	machine_snapshot_ready(cm2_machine_t *m, fe_route_t route,
		    cm2_error_t *error);
cm2_status_t	machine_snapshot_write(cm2_machine_t *m, fe_route_t route,
		    int fd, cm2_sha256_digest_t *digest, cm2_error_t *error);

/* A restore in progress: header and identity row read, nothing built. */
typedef struct machine_restore machine_restore_t;

/*
 * The restore's first step: read the header and the identity row of the
 * machine snapshot of route on fd, from its offset; refuse another magic,
 * layout or route; parse the configuration text and check it against
 * its hash and, when config is not NULL, against config's hash. On
 * success *restorep holds the reader at the second section, and *carried
 * points at the snapshot's configuration, valid until the restore is
 * finished or abandoned. Builds nothing. The errors of
 * cm2_machine_restore() that the header and the identity row raise; on
 * any error *restorep is NULL and nothing is left.
 */
cm2_status_t	machine_restore_begin(int fd, fe_route_t route,
		    const cm2_config_t *config, machine_restore_t **restorep,
		    const cm2_config_t **carried, cm2_error_t *error);

/*
 * The second step: build the machine from the carried configuration,
 * the snapshot's cost model and strict switch, and params; refuse
 * another initial EEPROM; read the other rows in table order; require
 * the machine's inference record, with the sequencer's halt samples
 * taken, to equal the one the machine row read; read the end; and free
 * restore whatever the outcome. The funnel then holds the snapshot
 * digest the restore computed (fe_restore_finish()), and its stream is
 * restored, not begun: the caller begins it with fe_begin_restored().
 * The remaining errors of cm2_machine_restore(); on any error *machinep
 * is NULL and nothing is left. Fills *digest, which may be NULL, with
 * the snapshot digest.
 */
cm2_status_t	machine_restore_finish(machine_restore_t *restore,
		    const cm2_machine_restore_params_t *params,
		    cm2_machine_t **machinep, cm2_sha256_digest_t *digest,
		    cm2_error_t *error);

/* Free a restore that is not to be finished; NULL does nothing. */
void		machine_restore_abandon(machine_restore_t *restore);

/* Both steps with nothing between them. */
cm2_status_t	machine_snapshot_read(int fd, fe_route_t route,
		    const cm2_config_t *config,
		    const cm2_machine_restore_params_t *params,
		    cm2_machine_t **machinep, cm2_sha256_digest_t *digest,
		    cm2_error_t *error);

/*
 * This build's layout text: the preamble, the framing line, the encoding
 * line and every root's lines in table order; and its SHA-256, the
 * layout digest.
 */
void		machine_snapshot_layout(const cm2_schema_writer_t *out);
void		machine_snapshot_layout_digest(cm2_sha256_digest_t *digest);

/*
 * The microcycles drawn from the budget, skipped ones included; and the
 * use of any resource.
 */
uint64_t	machine_microcycles(const cm2_machine_t *m);
uint64_t	machine_budget_used(const cm2_machine_t *m,
		    cm2_resource_t resource);

/*
 * The periods idle and active skipping have skipped since creation: what
 * the engine pairs read to know that a skip engaged. Not machine state;
 * two runs that step and skip differ in it by design.
 */
uint64_t	machine_periods_skipped(const cm2_machine_t *m);

/*
 * The periods active skipping has applied since creation, which
 * machine_periods_skipped() counts too: what the active-skipping pairs
 * read to know that seq-active-skip engaged. Not machine state.
 */
uint64_t	machine_active_periods_skipped(const cm2_machine_t *m);

/*
 * The applications of active summaries since creation that named a
 * refusal: a period that failed its evaluation, or a check that ended
 * the summary before it. What cm2-bench reports beside the periods
 * applied. Not machine state.
 */
uint64_t	machine_active_refusals(const cm2_machine_t *m);

#endif /* CM2_CORE_MACHINE_IMPL_H */

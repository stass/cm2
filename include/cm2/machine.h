/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The native API: a machine built from a configuration, driven through
 * the registers of its FEBI units like any front end, run, stepped and
 * inspected.
 *
 * A machine is the array, the cost model, the sequencers, the FEBI and
 * Nexus and the front-end funnel, assembled into one unit. Its register
 * calls name a FEBI unit and enter the funnel's fe_access() in one stream
 * with no quantum, no bus timer and posting off, stamped with the
 * machine's current time, so a native access is checked, recorded and
 * routed by the Nexus like any other. Its runs and steps deliver yields
 * on the same stream. The machine's current time is the completion of
 * the latest call that ran it.
 *
 * A run ends in at most one modeled stop, whichever subsystem raised it,
 * and the machine keeps it in one stop record (cm2_machine_stop()). Its
 * code names the raising subsystem in bits 31:24 and that subsystem's own
 * reason in bits 23:0. A failure inside the machine, an internal error or
 * exhausted host memory, ends the run through the same record with the
 * reason CM2_STOP_FAILED; the machine is then unusable but for
 * inspection and destruction.
 */

#ifndef CM2_MACHINE_H
#define CM2_MACHINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/budget.h>
#include <cm2/cdefs.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/febi.h>
#include <cm2/microcode.h>
#include <cm2/sha256.h>

CM2_BEGIN_DECLS

typedef struct cm2_machine cm2_machine_t;	/* opaque */

/*
 * A limit of 0 allows nothing, so a caller sets every resource's limit,
 * CM2_BUDGET_UNLIMITED where it means none: a trace allowance of 0 ends
 * the run before its first request.
 */
typedef struct cm2_machine_params {
	cm2_budget_limits_t		 limits;	/* budget limits */
	cm2_fastpath_set_t		 fastpaths;	/* those that may run */
	const cm2_febi_eeprom_image_t	*febi_eeprom;	/* NULL: empty log */
	uint32_t			 cost_model;	/* 0: the newest */
	bool				 strict;	/* the strict switch */
} cm2_machine_params_t;

/*
 * The cost-model version a machine built with params uses: params'
 * cost_model, or the newest, CM2_COST_MODEL_VERSION, when it is 0. Every
 * fact that follows from the cost model is computed from this version,
 * so a program that states those facts without building the machine
 * states the machine's.
 */
uint32_t	cm2_machine_params_cost_model(
		    const cm2_machine_params_t *params);

/* How a call that ran the machine ended. */
typedef enum cm2_machine_run {
	CM2_MACHINE_REACHED,	/* the time or slot count it was asked for */
	CM2_MACHINE_STOPPED,	/* the run ended: cm2_machine_stop() */
	CM2_MACHINE_HALTED	/* step only: no core runs */
} cm2_machine_run_t;

/*
 * How the bus ended a register access: the front-end contract's status
 * values, which recordings carry.
 */
typedef enum cm2_machine_bus {
	CM2_MACHINE_BUS_OK = 0,		/* completed; a read's value valid */
	CM2_MACHINE_BUS_BERR = 1,	/* the FEBI signalled a bus error */
	CM2_MACHINE_BUS_TIMEOUT = 2	/* a bus timer expired */
} cm2_machine_bus_t;

/* The reply to one register access of a FEBI unit. */
typedef struct cm2_machine_reply {
	uint64_t		completion_ns;
	uint32_t		value;		/* the word a read returns */
	uint8_t			bus;		/* a cm2_machine_bus_t */
	cm2_machine_run_t	run;		/* STOPPED when the run ended */
} cm2_machine_reply_t;

/* What the known-contents table says about a control store. */
typedef struct cm2_seq_identity {
	cm2_sha256_digest_t	 digest;	/* cm2_microword_sha256() */
	const char		*image;		/* image SHA-256, or NULL */
	cm2_layout_t		 layout;	/* with image */
	uint16_t		 dispatch;	/* where 13 jumps, 14 to 18 */
} cm2_seq_identity_t;

/*
 * A core's run state, which cm2_machine_seq_read() gives as the
 * pseudo-register "run-state": derived from UCSR0's RUN and RESET and
 * the breakpoint hold, never stored.
 */
typedef enum cm2_seq_run_state {
	CM2_SEQ_RUN_RESET,	/* RESET set */
	CM2_SEQ_RUN_HALTED,	/* RUN and RESET clear, not held */
	CM2_SEQ_RUN_RUNNING,	/* RUN set, RESET clear, not held */
	CM2_SEQ_RUN_HELD	/* RESET clear, held at a breakpoint */
} cm2_seq_run_state_t;

/* What cm2_machine_boot() loads, and the dispatch cycle it selects. */
typedef struct cm2_boot_options {
	const char	*image_path;	/* the .cs file */
	uint16_t	 dispatch;	/* 14 to 18; 0: the image's own */
} cm2_boot_options_t;

/*
 * The subsystem whose enumeration names a modeled stop, the top byte of
 * its code. The values are persistent: recordings carry them.
 */
typedef enum cm2_stop_source {
	CM2_STOP_SEQUENCER = 0x01,	/* the sequencer's stop reasons */
	CM2_STOP_ARRAY = 0x02,		/* the array's stop reasons */
	CM2_STOP_FEBI = 0x03,		/* the FEBI's and the Nexus's */
	CM2_STOP_FRONTEND = 0xfe	/* the front-end funnel's */
} cm2_stop_source_t;

/* A stop code: the source in bits 31:24, its reason in bits 23:0. */
#define CM2_STOP_REASON_MASK	0xffffffu
#define CM2_STOP_CODE(source, reason)					\
	(((uint32_t)(source) << 24) |					\
	((uint32_t)(reason) & CM2_STOP_REASON_MASK))
#define CM2_STOP_CODE_SOURCE(code)	((uint32_t)(code) >> 24)
#define CM2_STOP_CODE_REASON(code)	((uint32_t)(code) & CM2_STOP_REASON_MASK)

/* The reason, under any source, of a failure: no list assigns it. */
#define CM2_STOP_FAILED		0xffffffu

/* The run's modeled stop or failure, whichever subsystem raised it. */
typedef struct cm2_machine_stop {
	cm2_stop_source_t	source;
	uint32_t		reason;		/* the source's enumeration */
	uint64_t		cycle;		/* the array cycle */
	uint64_t		time_ns;	/* the stamp first showing it */
	cm2_error_t		explanation;	/* status and one line */
} cm2_machine_stop_t;

/* The stop's code, derived from its source and reason. */
static inline uint32_t
cm2_machine_stop_code(const cm2_machine_stop_t *stop)
{
	return (CM2_STOP_CODE(stop->source, stop->reason));
}

/* The inputs a machine was built with, besides its configuration. */
typedef struct cm2_machine_identity {
	cm2_sha256_digest_t	febi_eeprom_digest;	/* initial contents */
	uint32_t		cost_model;		/* version in use */
} cm2_machine_identity_t;

/* One entry of the machine's warning log. */
#define CM2_MACHINE_WARNINGS_MAX	64	/* entries kept */
#define CM2_MACHINE_WARNING_TEXT	160	/* one line, NUL included */

typedef struct cm2_machine_warning {
	uint64_t		cycle;		/* the slot's issue cycle */
	cm2_sha256_digest_t	digest;		/* the store's or file's; zero
						   for the machine's own */
	uint32_t		core;
	char			text[CM2_MACHINE_WARNING_TEXT];
} cm2_machine_warning_t;

/*
 * Build a machine and begin the native stream at time 0. The
 * configuration's cross-field rules are checked again. A NULL
 * febi_eeprom selects the EEPROM's empty log; a non-NULL one is copied
 * once its digest is checked against its bytes. Every partition the
 * configuration admits builds, of one, two or four sequencers. Fails with
 * CM2_ERR_UNSUPPORTED, naming the value, for a configuration the build
 * does not support (more than one FEBI unit among them, or a cost model
 * the build lacks or that refuses the clock), with CM2_ERR_INVALID for a
 * configuration that breaks its rules or an EEPROM image whose digest
 * does not match its bytes, and with CM2_ERR_BUDGET or CM2_ERR_NOMEM. On
 * failure *machinep is NULL and nothing is left allocated.
 */
cm2_status_t	cm2_machine_create(const cm2_config_t *config,
		    const cm2_machine_params_t *params,
		    cm2_machine_t **machinep, cm2_error_t *error);
/* Release a machine and everything it holds; NULL is accepted. */
void		cm2_machine_destroy(cm2_machine_t *machine);

/*
 * What a restore takes from its caller. The cost model and the strict
 * switch are the snapshot's, so they have no field here.
 */
typedef struct cm2_machine_restore_params {
	cm2_budget_limits_t		 limits;	/* budget limits */
	cm2_fastpath_set_t		 fastpaths;	/* those that may run */
	const cm2_febi_eeprom_image_t	*febi_eeprom;	/* NULL: empty log */
} cm2_machine_restore_params_t;

/*
 * Save m as a machine snapshot of the native API route, written to fd
 * from its offset; fd stays the caller's. m must be at a rest point: its
 * native stream has begun and not ended, its last completion equals its
 * last reply, and it has not stopped. Otherwise fails with
 * CM2_ERR_INVALID naming the first condition that fails, before writing
 * anything. A write error is CM2_ERR_IO, after which the caller removes
 * what was written. Saving drains the array, which changes when bundles
 * execute and nothing else, and fills *digest, which may be NULL, with
 * the SHA-256 of the bytes written.
 */
cm2_status_t	cm2_machine_save(cm2_machine_t *m, int fd,
		    cm2_sha256_digest_t *digest, cm2_error_t *error);

/*
 * Build a machine from the machine snapshot read from fd, from its
 * offset to its end, with the configuration the snapshot carries.
 * config may be NULL; otherwise it must name that configuration, as a
 * cross-check. On success *machinep is a running machine whose native
 * stream has begun at the snapshot's time, and *digest, which may be
 * NULL, holds the SHA-256 of the bytes read. Fails, with *machinep NULL
 * and nothing left behind, with CM2_ERR_INVALID for a malformed snapshot,
 * one whose configuration text does not parse back to itself or to its
 * hash, or one of another route, CM2_ERR_UNSUPPORTED for another layout
 * or a cost model this build lacks, CM2_ERR_MISMATCH for a config that
 * names another configuration or for another EEPROM input,
 * CM2_ERR_BUDGET for a total above params->limits, CM2_ERR_IO for a read
 * error and CM2_ERR_NOMEM.
 */
cm2_status_t	cm2_machine_restore(int fd, const cm2_config_t *config,
		    const cm2_machine_restore_params_t *params,
		    cm2_machine_t **machinep, cm2_sha256_digest_t *digest,
		    cm2_error_t *error);

/*
 * A 32-bit access at a byte offset in a FEBI unit's register block, at
 * the machine's current time, which becomes the reply's completion. A
 * bus error or a FEBI timeout is a reply, not a failure. A unit at or
 * above the machine's FEBI units, or an offset outside the unit's
 * 65,536-byte block or not a multiple of 4, fails with CM2_ERR_INVALID
 * before any access. Once the run has ended, in this call or an earlier
 * one, the call performs nothing and sets reply->run to
 * CM2_MACHINE_STOPPED; it returns CM2_OK after a modeled stop, and the
 * failure's status after a failure. A fresh machine's CSR is zero, so its
 * HBUS is disabled: a caller writes the CSR before it reaches the
 * sequencer.
 */
cm2_status_t	cm2_machine_read(cm2_machine_t *m, uint32_t unit,
		    uint32_t offset, cm2_machine_reply_t *reply,
		    cm2_error_t *error);
cm2_status_t	cm2_machine_write(cm2_machine_t *m, uint32_t unit,
		    uint32_t offset, uint32_t value,
		    cm2_machine_reply_t *reply, cm2_error_t *error);

/*
 * Push a macroinstruction into unit's input FIFO: the named routine's
 * dispatch code in bits 31:20 with args[0] in bits 19:0, then args[1] to
 * args[nargs - 1] as whole words, each through cm2_machine_write() at the
 * input FIFO's offset. The pairing of names and codes comes from the
 * caller's symbol file. Fails with CM2_ERR_INVALID, pushing nothing, for
 * a name the file lacks, a routine without a dispatch code, nargs of 0
 * or args[0] above 20 bits, and as cm2_machine_write() fails. It ends at
 * the first word not delivered: a push whose reply is not FE_OK, one that
 * finds the run ended, or one acknowledged without its word reaching the
 * FIFO, which *dropped then reports. *reply describes the last push made
 * and *pushed counts the words delivered before it; on success *pushed
 * is nargs and *dropped false. A word is delivered exactly when the
 * input capacity the unit's host reads is lower after its write than
 * before it.
 */
cm2_status_t	cm2_machine_issue(cm2_machine_t *m, uint32_t unit,
		    const cm2_symbols_t *symbols, const char *name,
		    const uint32_t *args, size_t nargs, size_t *pushed,
		    bool *dropped, cm2_machine_reply_t *reply,
		    cm2_error_t *error);

/*
 * Advance modeled time by ns through a yield at the current time plus ns,
 * which becomes the current time. Fails with CM2_ERR_INVALID, running
 * nothing, when that time would pass CM2_TIME_MAX_NS less the FEBI's
 * reach, the latest stamp at which the funnel admits an access, so that
 * the next read or write is never refused for its time. *run is REACHED,
 * or
 * STOPPED when the run ended in this call or before it; the status is as
 * cm2_machine_read()'s.
 */
cm2_status_t	cm2_machine_run(cm2_machine_t *m, uint64_t ns,
		    cm2_machine_run_t *run, cm2_error_t *error);

/*
 * Run up to slots slots, one yield per slot, each at the first
 * nanosecond after the next slot's start, which admits that slot and no
 * other; a slot idle skipping crosses counts as one. The last yield's
 * stamp becomes the current time, and the recording holds every yield.
 * It stops early at a modeled stop (STOPPED) or when no core runs
 * (HALTED), and *ran counts the slots that ran. Fails with
 * CM2_ERR_INVALID before a slot that would start past the latest time
 * cm2_machine_run() allows. Otherwise the status is as
 * cm2_machine_read()'s.
 */
cm2_status_t	cm2_machine_step(cm2_machine_t *m, uint64_t slots,
		    uint64_t *ran, cm2_machine_run_t *run, cm2_error_t *error);

/* Inspection: records nothing and changes no result. */
uint64_t	cm2_machine_now_ns(const cm2_machine_t *m);

/*
 * Read one register of a sequencer core by its name in the register
 * list, index selecting an array element, a flag of "status" in the
 * order zero, carry, negative, ram0, ram31, ram_ends_valid,
 * carry_from_logic, or a 32-bit word of a microword register; or one of
 * the pseudo-registers "micro-address", "ififo-count", "ofifo-count" and
 * "run-state" (a cm2_seq_run_state_t); or "ififo-words" and
 * "ofifo-words", counted by cm2 and not machine state: the words the
 * core's committed slots took from the input FIFO and pushed into the
 * output chips since the machine was built or restored.
 * A core the machine lacks, an unknown name or an index out of range
 * fails with CM2_ERR_INVALID.
 */
cm2_status_t	cm2_machine_seq_read(const cm2_machine_t *m, uint32_t core,
		    const char *name, uint32_t index, uint64_t *value,
		    cm2_error_t *error);

/* The Nexus's host ports, and the most sequencers it connects (manual 3.3). */
#define CM2_MACHINE_HOSTS		4
#define CM2_MACHINE_SEQUENCERS_MAX	4

/*
 * What each Nexus host port reaches, as the Nexus derives it from
 * committed R0 (manual 3.3). Bit x of a mask is sequencer x, and no mask
 * names a sequencer the machine lacks. A sequencer whose write port names
 * host h with its disable bit clear is in h's write group, which is then
 * its group; one whose disable bit is set is a group of its own. A
 * host's read source is the sequencer its read port names when the
 * direct bit is set, and otherwise the lowest member of its write group.
 * The lowest member is the inference nexus-read-arbitration: the manual
 * says only that the sequencers decide which of them a host reads, not
 * how.
 */
typedef struct cm2_machine_route {
	uint32_t	sequencers;	/* sequencers of the machine */
	/* Below sequencers, x's group, which holds bit x; above, 0. */
	uint8_t		group[CM2_MACHINE_SEQUENCERS_MAX];
	uint8_t		write_group[CM2_MACHINE_HOSTS];	/* 0: none */
	int8_t		read_source[CM2_MACHINE_HOSTS];	/* -1: none */
	bool		direct[CM2_MACHINE_HOSTS];	/* by the direct bit */
} cm2_machine_route_t;

/*
 * The route of the machine's committed R0. A core's run state and FIFO
 * counts are cm2_machine_seq_read()'s "run-state", "ififo-count" and
 * "ofifo-count"; the members of a group keep equal FIFO lines, or the
 * run stops with gang-skew, so any member's lines are its group's.
 */
void		cm2_machine_route(const cm2_machine_t *m,
		    cm2_machine_route_t *route);

/* The initial EEPROM digest, the empty log's included, and cost model. */
void		cm2_machine_identity(const cm2_machine_t *m,
		    cm2_machine_identity_t *identity);

/*
 * Hash core's control store and look it up in the known-contents table,
 * changing nothing, the store's dirty flag included; image is NULL for
 * contents outside the table. Fails with CM2_ERR_INVALID for a core the
 * machine lacks and otherwise only with CM2_ERR_NOMEM.
 */
cm2_status_t	cm2_machine_store_identity(cm2_machine_t *m, uint32_t core,
		    cm2_seq_identity_t *identity, cm2_error_t *error);

/* The newest macroinstructions a core keeps. */
#define CM2_SEQ_MACROS_RECENT	8

/*
 * Core's macroinstructions, counted by cm2 (not machine state): *count
 * the macroinstructions it has started since the machine was built or
 * restored, and codes[0] to codes[*kept - 1] the codes of the newest,
 * newest first: at most CM2_SEQ_MACROS_RECENT, all started since the
 * core's store was last identified. A core the machine lacks has a
 * count of 0 and keeps none. Records nothing.
 */
void		cm2_machine_seq_macros(const cm2_machine_t *m, uint32_t core,
		    uint64_t *count, uint16_t codes[CM2_SEQ_MACROS_RECENT],
		    uint32_t *kept);

/*
 * The identity core's store had at its last identification, without
 * hashing: true, with *identity and *other_layout (a known image whose
 * layout the configured FPUs contradict), when the store is identified
 * and unwritten since; false, with both zeroed, otherwise: a store being
 * loaded or changed, a machine that has run no slot since it was built
 * or restored, or a core the machine lacks. Records nothing.
 */
bool		cm2_machine_store_identified(const cm2_machine_t *m,
		    uint32_t core, cm2_seq_identity_t *identity,
		    bool *other_layout);

/*
 * The raw microword at address of core's control store, and true; false,
 * with *word zeroed, for a core the machine lacks. Every address names a
 * word: the store holds CM2_CONTROL_STORE_WORDS, 65,536, of them.
 * Records nothing.
 */
bool		cm2_machine_store_word(const cm2_machine_t *m, uint32_t core,
		    uint16_t address, cm2_microword_t *word);

/*
 * Boot a machine fresh from cm2_machine_create(), which has run nothing
 * and taken no access, as the host loader does through FEBI unit 0's
 * registers: identify and parse the image, set up the CSR, route every
 * core to host 0, halt, write each core's register 2, download the
 * image's layout for the configured FPUs into every store, with address
 * 13 rewritten to jump to options->dispatch when it is not 0, and start
 * every core with the reset pulse and RUN. The start runs no slot.
 * *identity is then core 0's store as the known-contents table names it.
 *
 * An unknown image, or a known one built for another model, draws an
 * entry in the warning log naming its SHA-256, and the boot goes on; a
 * machine created with strict refuses it with CM2_ERR_UNKNOWN_INPUT or
 * CM2_ERR_MISMATCH. A strict machine also stops at the first register
 * access that rests on an inference its record lacks: the call then
 * returns CM2_OK with *identity zeroed and the run stopped, which
 * cm2_machine_stop() reports. Fails with CM2_ERR_INVALID for a dispatch
 * other than 0 or 14 to 18, or an image the parser refuses; as
 * cm2_input_load() fails for the file; with CM2_ERR_INTERNAL, naming the
 * stage, when an access ends otherwise than with FE_OK, when a machine
 * without strict stops, or when the cores' stores differ; and as the
 * machine's run fails. After a failure before the first register write
 * the machine is still fresh; after a later one it holds a partial boot,
 * and the caller destroys it.
 */
cm2_status_t	cm2_machine_boot(cm2_machine_t *m,
		    const cm2_boot_options_t *options,
		    cm2_seq_identity_t *identity, cm2_error_t *error);

/*
 * The warning log: the first CM2_MACHINE_WARNINGS_MAX entries are kept
 * and the rest counted. The count includes the entries not kept; an
 * index at or above the number kept fails with CM2_ERR_INVALID.
 */
uint64_t	cm2_machine_warning_count(const cm2_machine_t *m);
cm2_status_t	cm2_machine_warning(const cm2_machine_t *m, uint64_t i,
		    cm2_machine_warning_t *warning, cm2_error_t *error);

/*
 * The run's stop record, a modeled stop or a failure with
 * CM2_STOP_FAILED. Fails with CM2_ERR_INVALID while the run has ended in
 * neither.
 */
cm2_status_t	cm2_machine_stop(const cm2_machine_t *m,
		    cm2_machine_stop_t *stop, cm2_error_t *error);

CM2_END_DECLS

#endif /* CM2_MACHINE_H */

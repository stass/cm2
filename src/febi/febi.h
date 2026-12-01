/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The Sun VME FEBI rev 2 and the rev 3 Nexus behind it: one FEBI unit on
 * one Nexus host port.
 *
 * The FEBI is the front end's slave. Its register block is 64 KB: the
 * registers below 0x8000 each fill a 1 KB window, repeated at every
 * aligned word in it, and the EEPROM fills the upper 32 KB. Local
 * registers (CSR, vector, last HBUS data, HSTAT, EEPROM) answer at once;
 * the others launch an HBUS transaction to the Nexus and, through it, to
 * the sequencer's registers and FIFOs (seq/seq_port.h).
 *
 * Every access arrives as one cycle with a stamp and an optional master
 * deadline and returns a status, read data and a completion, or a modeled
 * stop. The accessors are the machine's half of the front-end port
 * (frontend/port.h): the funnel is their only caller in a machine, and
 * tests call them directly. Each accessor first runs the machine to the
 * access cut of its stamp through the machine's scheduler
 * (febi_machine_ops_t). A transfer that must wait owns its wait: it runs
 * the machine on to each candidate stamp, the first at which an access
 * sees the next slot that could change its target, one slot per advance,
 * until it succeeds or its HBUS limit or master deadline expires.
 *
 * Every transfer is decoded once into a typed target, then prepared from
 * committed state without changing anything, then committed once or
 * dropped. No slot runs between a preparation and its commit, and a
 * transfer that waits prepares again at each cut, so dropping one at an
 * expiry leaves nothing behind.
 *
 * Inspection (febi_inspect(), febi_state(), febi_irq_levels()) reads
 * committed state with no register side effect and records nothing.
 */

#ifndef CM2_FEBI_FEBI_H
#define CM2_FEBI_FEBI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/febi.h>
#include <cm2/inference.h>
#include <cm2/machine.h>
#include <cm2/sha256.h>
#include <cm2/timing.h>

#include "core/internal.h"
#include "core/timing_impl.h"
#include "febi/febi_prov.h"
#include "febi/febi_state_types_gen.h"
#include "febi/febi_stops.h"
#include "febi/nexus.h"
#include "frontend/frontend.h"
#include "frontend/port.h"
#include "seq/seq_port.h"

/* The register block and its EEPROM (manual 10.2). */
#define FEBI_BLOCK_BYTES	0x10000u
#define FEBI_WINDOW_BYTES	0x400u
#define FEBI_EEPROM_FIRST	0x8000u
#define FEBI_EEPROM_BYTES	CM2_FEBI_EEPROM_BYTES

/* Register windows, by offset (manual 10.2). */
#define FEBI_CSR		0x0000u
#define FEBI_VECTOR		0x0400u
#define FEBI_LAST_DATA		0x0800u
#define FEBI_HSTAT		0x0c00u
#define FEBI_NEXUS_R0		0x1000u
#define FEBI_NEXUS_SHADOW	0x1400u
#define FEBI_UCSR0		0x1800u
#define FEBI_UCSR1		0x1c00u
#define FEBI_UCSR2		0x2000u
#define FEBI_UCCSA		0x2400u
#define FEBI_UCCSD		0x2800u
#define FEBI_HBUS_NOOP		0x2c00u
#define FEBI_UCFIFO		0x4000u

/* CSR controls (bits 23:0) and condition latches (bits 31:24). */
#define FEBI_CSR_LIMIT_MASK		UINT32_C(0x0000000f)
#define FEBI_CSR_LEVEL_SHIFT		4
#define FEBI_CSR_LEVEL_MASK		UINT32_C(0x00000070)
#define FEBI_CSR_MASTER_ENABLE		UINT32_C(0x00000080)
#define FEBI_CSR_ENABLE_INPUT_EMPTY	UINT32_C(0x00000100)
#define FEBI_CSR_ENABLE_INPUT_READY	UINT32_C(0x00000200)
#define FEBI_CSR_ENABLE_OUTPUT_READY	UINT32_C(0x00000400)
#define FEBI_CSR_FORCE_PARITY		UINT32_C(0x00000800)
#define FEBI_CSR_ENABLE_ACCESS		UINT32_C(0x00001000)
#define FEBI_CSR_ENABLE_TIMEOUT		UINT32_C(0x00002000)
#define FEBI_CSR_ENABLE_PARITY		UINT32_C(0x00004000)
#define FEBI_CSR_ENABLE_EXCEPTION	UINT32_C(0x00008000)
#define FEBI_CSR_BERR_ON_TIMEOUT	UINT32_C(0x00010000)
#define FEBI_CSR_CHECK_PARITY		UINT32_C(0x00020000)
#define FEBI_CSR_DISABLE_ON_ERROR	UINT32_C(0x00040000)
#define FEBI_CSR_ASYNC_HBUS		UINT32_C(0x00080000)
#define FEBI_CSR_HBUS_ENABLE		UINT32_C(0x00100000)
#define FEBI_CSR_EEPROM_NOT_BUSY	UINT32_C(0x00200000)	/* live */
#define FEBI_CSR_EEPROM_WRITE_ENABLE	UINT32_C(0x00400000)
#define FEBI_CSR_SOFT_RESET		UINT32_C(0x00800000)	/* reads 0 */
#define FEBI_CSR_INPUT_EMPTY		UINT32_C(0x01000000)
#define FEBI_CSR_INPUT_READY		UINT32_C(0x02000000)
#define FEBI_CSR_OUTPUT_READY		UINT32_C(0x04000000)
#define FEBI_CSR_HBUS_DIRTY		UINT32_C(0x08000000)
#define FEBI_CSR_ACCESS_ERROR		UINT32_C(0x10000000)
#define FEBI_CSR_TIMEOUT		UINT32_C(0x20000000)
#define FEBI_CSR_PARITY_ERROR		UINT32_C(0x40000000)
#define FEBI_CSR_CM_EXCEPTION		UINT32_C(0x80000000)
#define FEBI_CSR_CONDITIONS		UINT32_C(0xff000000)
/* The controls a write stores: all of 23:0 but the two above. */
#define FEBI_CSR_STORED_CONTROLS	UINT32_C(0x005fffff)
/* The CSR bits the unit stores: its stored controls and its latches. */
#define FEBI_CSR_STORED							\
	(FEBI_CSR_STORED_CONTROLS | FEBI_CSR_CONDITIONS)
/* The CSR bits that store nothing: the live not-busy and the pulse. */
#define FEBI_CSR_UNSTORED		(~FEBI_CSR_STORED)

/*
 * The set-up word the SunOS driver writes after every reset of the board
 * (ARC611 sys/cmreg.h CM_CSR_INIT, written by cmreset in sys/cm.c):
 * time-limit code 2, interrupt level 3, the master interrupt enable,
 * check parity, asynchronous HBUS and HBUS enable, every condition's
 * enable clear. No source gives the controls' power-up or bus-reset
 * state; this word and zero, febi-local-reset's reading, are the two
 * candidates, and febi_decide() compares them.
 */
#define FEBI_CSR_SETUP			UINT32_C(0x001a00b2)

/* HSTAT (manual 10.2). */
#define FEBI_HSTAT_INPUT_READY		UINT32_C(0x0001)
#define FEBI_HSTAT_INPUT_EMPTY		UINT32_C(0x0002)
#define FEBI_HSTAT_ERROR_PENDING	UINT32_C(0x0004)
#define FEBI_HSTAT_OUTPUT_READY		UINT32_C(0x0008)
#define FEBI_HSTAT_DISABLED_ERROR	UINT32_C(0x0010)
#define FEBI_HSTAT_CM_EXCEPTION		UINT32_C(0x0020)
#define FEBI_HSTAT_INPUT_READY_OK	UINT32_C(0x0080)
#define FEBI_HSTAT_SELECT_SHIFT		8
#define FEBI_HSTAT_PARITY		UINT32_C(0x1000)
#define FEBI_HSTAT_PARITY_VALID		UINT32_C(0x2000)
#define FEBI_HSTAT_OUTPUT_READY_OK	UINT32_C(0x8000)

/*
 * The operation a stop ends: a register cycle, whose offset and direction
 * the stop names, or one of the operations that have neither.
 */
typedef enum febi_operation {
	FEBI_OPERATION_CYCLE,
	FEBI_OPERATION_ACKNOWLEDGE,	/* an interrupt acknowledge */
	FEBI_OPERATION_BUS_RESET,
	FEBI_OPERATION_IRQ_LEVELS,	/* collecting levels for a reply */
	FEBI_OPERATION_CREDIT		/* computing the posting credit */
} febi_operation_t;

/* The code of one of the FEBI's own stops. */
#define FEBI_OWN_STOP_CODE(reason)					\
	CM2_STOP_CODE(CM2_STOP_FEBI, (reason))

/*
 * A modeled stop as an accessor reports it. error has a status other
 * than CM2_OK and a one-line explanation naming the stop, the operation
 * and its stamp, and for a register cycle its offset and direction
 * (offset and write mean nothing for another operation). stamp_ns is the
 * stamp of the operation; for the interrupt levels, of the cycle whose
 * reply collects them. The credit is computed at the machine's current
 * time and takes no stamp, so its stop names none and stamp_ns is 0; the
 * funnel ends the run at the stamp of the reply that collects it.
 *
 * raised says who raised the stop. When the FEBI did, code is its stop
 * code (one of the FEBI's own reasons, the sequencer's gang-skew of an R0
 * write, or a failure of an operation the FEBI performed or called), and
 * the machine writes its stop record from this one. When another
 * subsystem raised and recorded it on the way (the array or the sequencer
 * during an advance, the array at a sample, the sequencer at the commit
 * of a stop it prepared or at a halt sample after a write), the machine's
 * stop record already holds it and code is 0, which names no stop.
 */
typedef struct febi_stop {
	cm2_error_t		error;
	cm2_seq_skew_t		skew;		/* the sequencer's gang-skew */
	uint64_t		stamp_ns;
	cm2_inference_t		inference;	/* strict-inference */
	uint32_t		code;		/* with raised */
	uint32_t		host;		/* gang-skew: the writing host */
	uint32_t		offset;		/* a cycle's */
	febi_operation_t	operation;
	bool			raised;
	bool			write;		/* a cycle's */
} febi_stop_t;

/* The machine services the FEBI calls; the machine core provides them. */
typedef struct febi_machine_ops {
	/*
	 * Run the machine to the access cut of stamp_ns: every slot whose
	 * start tick is below cm2_time_tick_ceil(stamp_ns), and every FEBI
	 * event due by stamp_ns (febi_next_event_ns()), each event before
	 * the first slot it is due by, calling febi_sample() after each slot
	 * that changes the lines. A stamp at or before the machine's time
	 * changes nothing. Sets *stopped when another part of the machine
	 * raises a modeled stop on the way; fails when the machine fails.
	 */
	cm2_status_t	(*advance)(void *machine, uint64_t stamp_ns,
			    bool *stopped, cm2_error_t *error);

	/*
	 * Record one exercised inference in the machine's record, at the
	 * next cycle to issue, without stopping (the array's recorder,
	 * cm2_array_record_inference()).
	 */
	cm2_status_t	(*record_inference)(void *machine,
			    cm2_inference_t inference, cm2_error_t *error);
} febi_machine_ops_t;

typedef struct febi_params {
	const cm2_seq_port_ops_t	*seq_ops;
	void				*seq;
	const febi_machine_ops_t	*machine_ops;
	void				*machine;
	const cm2_timing_profile_t	*profile;
	/* The EEPROM's initial bytes; NULL for the empty log. */
	const cm2_febi_eeprom_image_t	*eeprom;
	cm2_fastpath_set_t		 fastpaths;
	uint32_t			 clock_hz;
	uint32_t			 sequencers;	/* 1, 2 or 4 */
	uint32_t			 host;		/* Nexus host port */
	bool				 strict;	/* inferences stop */
} febi_params_t;

/*
 * The state's schema, src/febi/state.schema, declares the EEPROM's bytes
 * as literal counts, which must be the EEPROM's size.
 */
_Static_assert(FEBI_EEPROM_BYTES == 2048 && FEBI_EEPROM_BYTES / 8 == 256,
    "the state schema's EEPROM byte counts are the EEPROM's size");

/*
 * What the checks, relations, resets and live count of the FEBI's state
 * read besides the state itself (febi_state_t, declared in
 * src/febi/state.schema): the machine's configuration, the sequencers
 * the route reaches, and the time of the snapshot a restore reads.
 * febi_context() forms it from a unit.
 */
typedef struct febi_context {
	const cm2_timing_profile_t	*profile;
	const cm2_seq_port_ops_t	*seq_ops;
	const void			*seq;
	/* A pending EEPROM write commits after it. */
	uint64_t			 snapshot_ns;
	uint32_t			 clock_hz;
	uint32_t			 sequencers;	/* 1, 2 or 4 */
	/* The units present, units 0 to units - 1 of the state. */
	uint32_t			 units;
	/* Bit h: Nexus host port h has a FEBI unit. */
	uint32_t			 host_ports;
	/* Unit u's EEPROM began as a supplied image, not the empty log. */
	bool				 eeprom_supplied[CM2_FEBI_UNITS_MAX];
} febi_context_t;

/* The registers as a read would see them, without its side effects. */
typedef struct febi_registers {
	uint32_t	csr;
	uint32_t	vector;
	uint32_t	last_data;
	uint32_t	hstat;
	uint32_t	nexus[4];	/* R0 for this host, R1 to R3 */
} febi_registers_t;

typedef struct febi febi_t;

/*
 * Create a unit in its constructed state (febi-local-reset,
 * nexus-power-up, and the EEPROM image or the empty log). Fails with
 * CM2_ERR_INVALID for parameters that break their rules (a missing
 * operation, a host past 3, a sequencer count other than 1, 2 or 4, a
 * clock of 0 Hz) and CM2_ERR_NOMEM.
 */
cm2_status_t	febi_create(const febi_params_t *params, febi_t **febi,
		    cm2_error_t *error);

void		febi_free(febi_t *febi);

/*
 * One register cycle (cycle->unit is ignored: the machine routes units).
 * On true, *result holds the status (FE_OK, FE_BERR or FE_TIMEOUT), the
 * read data zero-extended to the width, and the completion, from the
 * stamp to the deadline if there is one. On false, *stop says why the run
 * ends. A width other than 1, 2 or 4, an offset outside the block or not
 * aligned to the width, or a deadline before the stamp is a caller's bug
 * (the funnel refuses each as a protocol error) and ends in the FEBI's
 * failure with CM2_ERR_INVALID.
 */
bool		febi_cycle(febi_t *febi, const fe_cycle_t *cycle,
		    fe_cycle_result_t *result, febi_stop_t *stop);

/*
 * Apply a posted input-FIFO write at its stamp if a synchronous write
 * there would only enqueue its word, completing at the stamp; *accepted
 * says whether it did. Any other write (one the FIFO would drop, or one
 * that would wait, fault or stop) is not performed, and the funnel ends
 * the run in its posting stop. On false, *stop says why the run ends and
 * *accepted is false: the machine stopped on the way to the stamp; the
 * cycle is not an aligned D32 write without a master deadline in the
 * posting window, a caller's bug and the FEBI's failure with
 * CM2_ERR_INVALID; or the sequencer gave the push an outcome it cannot
 * have, or its commit failed or claimed a stop, which no push can have
 * (only a register write takes a halt sample), the sequencer's failure
 * with CM2_ERR_INTERNAL.
 */
bool		febi_post(febi_t *febi, const fe_cycle_t *cycle,
		    bool *accepted, febi_stop_t *stop);

/*
 * An interrupt acknowledge at level (1 to 7) at stamp_ns: claimed with the
 * vector's low byte when the unit requests that level, otherwise passed.
 */
bool		febi_acknowledge(febi_t *febi, uint8_t level,
		    uint64_t stamp_ns, fe_iack_result_t *result,
		    febi_stop_t *stop);

/*
 * A VME bus reset at stamp_ns: the local state construction leaves, with
 * the same marks, recording nothing. On false the machine stopped on the
 * way to the stamp, or the stamp is past the latest time.
 */
bool		febi_bus_reset(febi_t *febi, uint64_t stamp_ns,
		    febi_stop_t *stop);

/*
 * The levels the unit requests now, as bit L - 1 for level L, with the
 * inferences the request rests on recorded; for the reply of the cycle
 * stamped stamp_ns (an access's or a yield's, or the stream's start). In
 * strict mode a request that rests on an inference the record lacks ends
 * in the stop strict-inference, stamped stamp_ns, before any level is
 * returned.
 */
bool		febi_collect_irq(febi_t *febi, uint64_t stamp_ns,
		    uint8_t *levels, febi_stop_t *stop);

/* The same levels, for inspection: nothing is recorded. */
uint8_t		febi_irq_levels(const febi_t *febi);

/*
 * The writes to the posting window the unit may post from now until the
 * next synchronous access, into *credit: when a D32 write to the FIFO,
 * prepared now as febi_post() prepares it, would be an immediate push (the
 * HBUS enable, the route and its target, the parity controls, then a push
 * the sequencer accepts, resting in strict mode on nothing), the
 * sequencer's guaranteed capacity for the unit's host, capped at
 * FE_CREDIT_MAX; otherwise zero. Records nothing and models no stop.
 * False, with *credit zero, only for the sequencer's internal error: a
 * push outcome it cannot have, CM2_ERR_INTERNAL, as febi_post() reports
 * it. Each posted write is still checked at its stamp by febi_post().
 */
bool		febi_credit(febi_t *febi, uint32_t *credit, febi_stop_t *stop);

/* The posting window, in every unit's block. */
fe_posting_range_t	febi_posting_range(void);

/*
 * The registers of a disconnected unit (febi-disconnected-image), in the
 * front end's image format: the same entries answer in every unit's block.
 */
void		febi_disconnected_image(fe_image_t *image);

/*
 * Record febi-disconnected-image when a session selects the image: never
 * stops, also after the machine's stop, in strict mode too.
 */
cm2_status_t	febi_record_disconnected_image(febi_t *febi,
		    cm2_error_t *error);

/*
 * The read a front end answers from image at offset (in any unit's
 * block), width bytes, with the connected FEBI's big-endian lanes. The
 * funnel refuses a cycle of another width or a misaligned offset as a
 * protocol error before any image answers it, so none arrives here; one
 * that does, a caller's bug, reads zero rather than reaching the lane
 * arithmetic, whose precondition it breaks.
 */
uint32_t	febi_image_read(const fe_image_t *image, uint32_t offset,
		    uint8_t width);

/*
 * The FEBI's next event, an accepted EEPROM write's commit, in
 * nanoseconds, or UINT64_MAX; the scheduler runs it with febi_run_event()
 * before the first slot and the first access it is due by.
 */
uint64_t	febi_next_event_ns(const febi_t *febi);
void		febi_run_event(febi_t *febi);

/*
 * Sample the live FIFO and exception lines into the CSR latches. It takes
 * no stamp: it runs right after a commit that changed the lines, which
 * the latches then reflect. The scheduler calls it after each slot whose
 * lines changed; the FEBI itself after each access it completes.
 */
void		febi_sample(febi_t *febi);

/* Inspection: the registers, the state, the EEPROM's initial hash. */
void		febi_inspect(const febi_t *febi, febi_registers_t *registers);
void		febi_state(const febi_t *febi, febi_state_t *state);
const cm2_sha256_digest_t *febi_eeprom_initial_digest(const febi_t *febi);

/*
 * The route of committed R0, derived from it on each call and never
 * stored, so it cannot disagree with R0: the route the scheduler lends
 * every slot. It records nothing; what an access rests on through R0 the
 * FEBI records at that access.
 */
void		febi_route(const febi_t *febi, cm2_nexus_route_t *route);

/*
 * Fill in the context the generated functions of src/febi/state.schema
 * read for this unit: its configuration and sequencers, its one unit
 * present, and snapshot_ns as the time of the snapshot a restore reads
 * (0 for any other use).
 */
void		febi_context(const febi_t *febi, uint64_t snapshot_ns,
		    febi_context_t *context);

/*
 * A digest of the unit's state, the Nexus's included: the 64-bit hash of
 * the saved form of febi_state_t, so it covers exactly what a snapshot
 * holds and two units with equal digests continue alike. For engine pairs
 * and tests; pure.
 */
uint64_t	febi_digest(const febi_t *febi);

/*
 * Whether a and b, units of one machine shape, differ in a field of set,
 * CM2_SCHEMA_SAVED or CM2_SCHEMA_COMPARED.
 */
bool		febi_differs(const febi_t *a, const febi_t *b, uint32_t set);

/*
 * The saved form: the one form a snapshot holds, the encoding of
 * febi_state_t in the order src/febi/state.schema declares it, the Nexus
 * part then one unit part per unit present. febi_save() writes it through
 * the generated encoder and febi_restore() alone reads it, through the
 * generated restore, as untrusted bytes. febi_saved_max_bytes() is the
 * generated bound for the unit's machine: the form whose provenance lists
 * each name every registry entry.
 */
size_t		febi_saved_max_bytes(const febi_t *febi);

/*
 * The layout text's lines of the saved form, the generated layout of its
 * root owner: a property of the build.
 */
void		febi_saved_layout(const cm2_schema_writer_t *writer);

/*
 * Write the state's saved form into bytes, which hold capacity bytes;
 * returns its length. A capacity below febi_saved_max_bytes() is the
 * caller's bug and stops the process.
 */
size_t		febi_save(const febi_t *febi, uint8_t *bytes, size_t capacity);

/*
 * Replace the state with a saved one taken at snapshot_ns, a delivery
 * point after which every event due by then has run, after parsing and
 * checking every member against what a run can reach. The sequencers'
 * state is restored first: the route derived from the restored R0 must
 * group only sequencers in step (cm2_seq_route_in_step()). A form longer
 * than febi_saved_max_bytes() fails with CM2_ERR_INVALID before anything
 * is read. Otherwise a form holding another initial EEPROM fails with
 * CM2_ERR_MISMATCH, showing both digests whole, whatever the members
 * before the digest hold, unless the form ends or a list is malformed
 * before it: there the walk that finds the digest stops, and the parse
 * reports that fault. Every other fault fails with CM2_ERR_INVALID naming
 * the member's path (the part, the unit and the member): a malformed form,
 * a member out of its range, or a route whose group is out of step, naming
 * the group and what differs. The parse fills a heap copy, so a restore
 * may also fail with CM2_ERR_NOMEM before reading anything. A refusal
 * changes nothing.
 */
cm2_status_t	febi_restore(febi_t *febi, const uint8_t *bytes,
		    size_t length, uint64_t snapshot_ns, cm2_error_t *error);

/*
 * Identify an EEPROM image from the size bytes of an input file: exactly
 * FEBI_EEPROM_BYTES, else CM2_ERR_INVALID. No EEPROM contents are known,
 * so every image is an unknown input: under strict the call fails with
 * CM2_ERR_UNKNOWN_INPUT; otherwise it succeeds, sets *warned and fills
 * *warning with the text every tool prints, naming the hash. The caller
 * adds the file's name. bytes may be image->bytes: the image is built
 * aside and stored whole.
 */
cm2_status_t	febi_eeprom_identify(const uint8_t *bytes, size_t size,
		    cm2_fastpath_set_t fastpaths, bool strict,
		    cm2_febi_eeprom_image_t *image, bool *warned,
		    cm2_error_t *warning, cm2_error_t *error);

/* Read the file at path once and identify it as febi_eeprom_identify(). */
cm2_status_t	febi_eeprom_load(const char *path, cm2_fastpath_set_t fastpaths,
		    bool strict, cm2_febi_eeprom_image_t *image, bool *warned,
		    cm2_error_t *warning, cm2_error_t *error);

/* The name of one of the FEBI's own stops, such as "reserved-offset". */
const char	*febi_stop_reason_name(febi_stop_reason_t reason);

#endif /* CM2_FEBI_FEBI_H */

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The sequencer's data: a core's registers, its memories, the slot
 * environment through which a slot reads the machine, and the delta and
 * effects record through which a slot changes it.
 *
 * A core is one sequencer: the registers of seq_core_t, which are small
 * and copied whole into each slot's delta, and its memories (control
 * store, scratch RAM, FIFO chips), which are too large to copy,
 * are private to seq.c, and change only through its functions. A
 * slot's computation sees the machine through two const views, the slot
 * environment and the memories view, and writes only its own delta and
 * effects record, so it has no way to change anything else.
 *
 * Every register is declared once, as a field of the state schema's
 * owner seq_core in src/seq/state.schema, with its width, bounds and
 * resets; the struct, its enumerations and every walk over the registers
 * (the check, the comparison, the saved form, the resets and the field
 * table that inspection walks) are generated from it into
 * seq_state_types_gen.h and seq_state_gen.c, so a register cannot be
 * missed by one of them.
 *
 * The control store and the FIFO rings are opaque: their structs are
 * declared here and defined only in seq_store.c and seq_fifo.c, and
 * seq.c's memories hold pointers to them. No other file can name a
 * member, copy one or assign one whole, so those files' functions, which
 * check every index, are the only access by construction.
 *
 * What the sequencer shares with the FEBI (the FIFO word and lines, the
 * host operation, the provenance bits and the stops) is declared in
 * seq_port.h, which this header includes.
 */

#ifndef CM2_SEQ_SEQ_TYPES_H
#define CM2_SEQ_SEQ_TYPES_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/bundle.h>
#include <cm2/machine.h>
#include <cm2/microcode.h>
#include <cm2/sha256.h>

#include "core/timing_impl.h"
#include "seq/microword.h"
#include "seq/seq_known.h"
#include "seq/seq_limits.h"
#include "seq/seq_port.h"
#include "seq/seq_state_types_gen.h"

/*
 * UCSR0, control and status register 0 (manual 10.2). The core keeps the
 * bits the host writes and reads back in ucsr0_written; the trap request
 * is kept in host_trap, and the remaining bits are composed at a read from
 * the core's state and lines.
 */
#define SEQ_UCSR0_RUN			(UINT32_C(1) << 0)
#define SEQ_UCSR0_RESET			(UINT32_C(1) << 1)
#define SEQ_UCSR0_RESET_ERROR		(UINT32_C(1) << 2)
#define SEQ_UCSR0_DIAGNOSTIC		(UINT32_C(1) << 3)
#define SEQ_UCSR0_BREAKPOINT		(UINT32_C(1) << 4)
#define SEQ_UCSR0_CONTINUE		(UINT32_C(1) << 5)
#define SEQ_UCSR0_MASK_SEQ		(UINT32_C(1) << 6)
#define SEQ_UCSR0_MASK_CM		(UINT32_C(1) << 7)
#define SEQ_UCSR0_MASK_IO		(UINT32_C(1) << 8)
#define SEQ_UCSR0_TRAP_IMAGE		(UINT32_C(1) << 9)
#define SEQ_UCSR0_TRAP_REQUEST_SHIFT	10	/* 3 bits, write only */
#define SEQ_UCSR0_REGISTER_MODE_SHIFT	13	/* 2 bits */
#define SEQ_UCSR0_IO_READY		(UINT32_C(1) << 15)
#define SEQ_UCSR0_IFIFO_FULL		(UINT32_C(1) << 16)
#define SEQ_UCSR0_IFIFO_HALF		(UINT32_C(1) << 17)
#define SEQ_UCSR0_IFIFO_EMPTY		(UINT32_C(1) << 18)
#define SEQ_UCSR0_OFIFO_FULL		(UINT32_C(1) << 19)
#define SEQ_UCSR0_OFIFO_HALF		(UINT32_C(1) << 20)
#define SEQ_UCSR0_OFIFO_EMPTY		(UINT32_C(1) << 21)
#define SEQ_UCSR0_NEXUS_IFIFO_EMPTY	(UINT32_C(1) << 22)
#define SEQ_UCSR0_NEXUS_OFIFO_EMPTY	(UINT32_C(1) << 23)
#define SEQ_UCSR0_NEXUS_OFIFO_HALF	(UINT32_C(1) << 24)
#define SEQ_UCSR0_SAVED_GLOBAL		(UINT32_C(1) << 25)
#define SEQ_UCSR0_RECEIVED_GLOBAL	(UINT32_C(1) << 26)
#define SEQ_UCSR0_TIME_SHARE_SHIFT	27	/* 2 bits */
#define SEQ_UCSR0_HOST_TS_LOOP		(UINT32_C(1) << 29)
#define SEQ_UCSR0_HOST_TS_SUSPEND	(UINT32_C(1) << 30)
#define SEQ_UCSR0_NEXUS_IFIFO_HALF	(UINT32_C(1) << 31)
/*
 * The I/O ready line, the Nexus's ready signal that branch conditions 4
 * and 11 test and UCSR0 bit 15 shows: 1 on every machine, a constant no
 * state holds (inference io-ready-always).
 */
#define SEQ_IO_READY			true

/* The bits a write stores and a read returns as written (manual 10.2). */
#define SEQ_UCSR0_WRITTEN_BITS						\
	(SEQ_UCSR0_RUN | SEQ_UCSR0_RESET | SEQ_UCSR0_RESET_ERROR |	\
	    SEQ_UCSR0_DIAGNOSTIC | SEQ_UCSR0_MASK_SEQ | SEQ_UCSR0_MASK_CM | \
	    SEQ_UCSR0_MASK_IO | SEQ_UCSR0_TRAP_IMAGE |			\
	    (UINT32_C(3) << SEQ_UCSR0_REGISTER_MODE_SHIFT) |		\
	    SEQ_UCSR0_HOST_TS_LOOP | SEQ_UCSR0_HOST_TS_SUSPEND)

/* UCSR1, status register 1 (manual 8.5). */
#define SEQ_UCSR1_COMPOSITE		(UINT32_C(1) << 0)
#define SEQ_UCSR1_CM_LOWER		(UINT32_C(1) << 1)	/* half 0 */
#define SEQ_UCSR1_CM_UPPER		(UINT32_C(1) << 2)	/* half 1 */
#define SEQ_UCSR1_IO_LOWER		(UINT32_C(1) << 3)
#define SEQ_UCSR1_IO_UPPER		(UINT32_C(1) << 4)
#define SEQ_UCSR1_MICROWORD_PARITY	(UINT32_C(1) << 5)
#define SEQ_UCSR1_IFIFO_PARITY		(UINT32_C(1) << 6)
#define SEQ_UCSR1_BELOW			(UINT32_C(1) << 7)
#define SEQ_UCSR1_BETWEEN		(UINT32_C(1) << 8)
#define SEQ_UCSR1_ABOVE			(UINT32_C(1) << 9)
#define SEQ_UCSR1_RDATA_PARITY		(UINT32_C(3) << 10)
#define SEQ_UCSR1_SCRATCH_OVERFLOW	(UINT32_C(1) << 12)
#define SEQ_UCSR1_SCRATCH_UNDERFLOW	(UINT32_C(1) << 13)
#define SEQ_UCSR1_STACK_FULL		(UINT32_C(1) << 14)
#define SEQ_UCSR1_SCRATCH_PARITY	(UINT32_C(1) << 15)
#define SEQ_UCSR1_FORCED_TRAP		(UINT32_C(1) << 18)
#define SEQ_UCSR1_IFOR			(UINT32_C(1) << 19)
#define SEQ_UCSR1_SYNC			(UINT32_C(1) << 20)
#define SEQ_UCSR1_RESERVED		(UINT32_C(0x3ff) << 21)
#define SEQ_UCSR1_NEXUS_COMPOSITE	(UINT32_C(1) << 31)
/* The errors under each of UCSR0's three masks. */
#define SEQ_UCSR1_CM_ERRORS	(SEQ_UCSR1_CM_LOWER | SEQ_UCSR1_CM_UPPER)
#define SEQ_UCSR1_IO_ERRORS	(SEQ_UCSR1_IO_LOWER | SEQ_UCSR1_IO_UPPER)
/* Bits 15:5, 18 and 20. */
#define SEQ_UCSR1_SEQ_ERRORS	(UINT32_C(0xffe0) | SEQ_UCSR1_FORCED_TRAP | \
				    SEQ_UCSR1_SYNC)
/* The bits the model latches; the others have no source. */
#define SEQ_UCSR1_LATCHES						\
	(SEQ_UCSR1_CM_ERRORS | SEQ_UCSR1_MICROWORD_PARITY |		\
	    SEQ_UCSR1_IFIFO_PARITY | SEQ_UCSR1_BELOW | SEQ_UCSR1_BETWEEN | \
	    SEQ_UCSR1_ABOVE | SEQ_UCSR1_SCRATCH_OVERFLOW |		\
	    SEQ_UCSR1_SCRATCH_UNDERFLOW | SEQ_UCSR1_STACK_FULL |	\
	    SEQ_UCSR1_SCRATCH_PARITY | SEQ_UCSR1_FORCED_TRAP)
/*
 * The latches whose path to the composite error the trap diagnostics
 * establish (companion 4.7): microword parity, scratch-RAM parity and the
 * forced trap. Every other latch reaches it under seq-composite-error.
 */
#define SEQ_UCSR1_DIAGNOSED						\
	(SEQ_UCSR1_MICROWORD_PARITY | SEQ_UCSR1_SCRATCH_PARITY |	\
	    SEQ_UCSR1_FORCED_TRAP)

/* Register 2's memory-size code, bits 9:8 (manual 10.3). */
#define SEQ_REG2_MEMORY_CODE_SHIFT	8
/*
 * Register 2 as read: bits 10:0 as written, bit 11 (the EEPROM's ready
 * line) 0 and the undriven bits 31:12 1 (reading seq-registers-2-3).
 */
#define SEQ_REG2_KEPT		UINT32_C(0x7ff)
#define SEQ_REG2_UNDRIVEN	(UINT32_C(0xfffff) << 12)
/* Register 2 bit 11 as written: NVM write, the stop nvm-access (5.3). */
#define SEQ_REG2_NVM_WRITE	(UINT32_C(1) << 11)
/*
 * Register 3 as read (reading seq-registers-2-3, an inference): all ones.
 * With bit 31 set the EEPROM's outputs are off and the data byte comes
 * from the data transceiver's (U384's) own latch, so no EEPROM contents
 * are assumed [SEQSCH sheet 6, read with the ALS652's function table];
 * bits 15:8, undriven, read 1 as register 2's undriven bits do. A write
 * is the stop nvm-access, so the register keeps the power-up state this
 * value stands for, which no source gives.
 */
#define SEQ_REG3_READ		UINT32_C(0xffffffff)

/*
 * UCCSA in register mode 0 holds an 18-bit micro-address, of which the
 * control store decodes bits 15:0 (companion 2.4).
 */
#define SEQ_UCCSA_BITS		UINT32_C(0x3ffff)
#define SEQ_STORE_ADDRESS_BITS	UINT32_C(0xffff)
/* The register modes of UCSR0 bits 14:13 (manual 10.2). */
#define SEQ_REGISTER_MODE_ADDRESS	0u	/* UCCSA: the address register */
#define SEQ_REGISTER_MODE_REG2		1u	/* register 2 */
#define SEQ_REGISTER_MODE_REG3		2u	/* register 3 */
#define SEQ_REGISTER_MODE_UNKNOWN	3u	/* no source */

/* The trap vectors the trap logic produces. */
#define SEQ_TRAP_VECTOR_ERROR	0	/* the composite error, parity */
#define SEQ_TRAP_VECTOR_FORCED	3	/* ENC-FLD-A FORCE-TRAP */
#define SEQ_TRAP_VECTOR_HOST	4	/* host requests are 4 to 7 */
/* A trap's branch-address bus: ones in bits 17:4, the vector below. */
#define SEQ_TRAP_ADDRESS	UINT32_C(0x3fff0)

/*
 * A FIFO's chips: a ring of 512 words, defined only in seq_fifo.c. Every
 * other file holds a pointer and goes through the seq_fifo_ functions,
 * which check the count first, so full and empty are behavior, never an
 * index out of range.
 */
typedef struct seq_fifo seq_fifo_t;

/* The input FIFO's chips; the holding register lives in the core. */
typedef seq_fifo_t	seq_ififo_t;
/*
 * The output FIFO's chips: the input ring's words with a quarter tag in
 * each word's slot, defined only in seq_fifo.c. The half registers and
 * the pending word live in the core.
 */
typedef struct seq_ofifo seq_ofifo_t;

/*
 * One core's control store: the raw words the host wrote and their
 * decoded copies, defined only in seq_store.c and written together by
 * seq_store_write() only. Readers take const pointers from
 * seq_store_raw() and seq_store_decoded().
 */
typedef struct seq_store seq_store_t;

/*
 * What a slot's computation may read of a core's memories: const
 * pointers into the memories seq.c keeps, private to it, made by
 * seq_memories_view() on each call, so no second copy of the memories'
 * pointers exists; beside them, the parameters that shape them: the
 * scratch RAM's size, and the log2 of the chips per section by which an
 * output push forms its word's quarter tag.
 */
typedef struct seq_memories_view {
	const cm2_microword_t		*raw;		/* the store */
	const microword_t		*decoded;
	const seq_scratch_word_t	*scratch;
	uint32_t			 scratch_words;
	const seq_ififo_t		*ififo;
	const seq_ofifo_t		*ofifo;
	uint8_t				 section_shift;	/* log2 chips a section */
} seq_memories_view_t;

/*
 * Everything a slot's computation reads besides its decoded word, the
 * memories and its samples: every core, the cost model's pending record
 * of every section, the route of committed R0 and the host generation.
 * Scalars as E(type, member), arrays as A(type, member, n).
 */
#define SEQ_SLOT_ENVIRONMENT(E, A)					\
	A(seq_core_t,		core,	 CM2_ARRAY_MAX_SECTIONS)	\
	A(cm2_timing_record_t,	pending, CM2_ARRAY_MAX_SECTIONS)	\
	E(cm2_nexus_route_t,	route)					\
	E(uint64_t,		host_generation)

/* The environment by value: captured at a head, compared after. */
typedef struct seq_environment {
#define E(type, member)		type member;
#define A(type, member, n)	type member[n];
	SEQ_SLOT_ENVIRONMENT(E, A)
#undef A
#undef E
} seq_environment_t;

/* The environment where the machine keeps it, as a slot reads it. */
typedef struct seq_environment_view {
#define E(type, member)		const type *member;
#define A(type, member, n)	const type *member;	/* n entries */
	SEQ_SLOT_ENVIRONMENT(E, A)
#undef A
#undef E
} seq_environment_view_t;

/* What the Nexus returns to a core in a slot (design-partitions.md 5.3). */
typedef struct seq_nexus_in {
	bool	error;		/* NEXUS ERROR: OR of the group's errors */
	bool	error_differs;	/* the group's composite errors differ */
	bool	global;		/* OR of the group's global outputs */
	bool	global_halted;	/* the OR is 1 only by non-executing ones */
} seq_nexus_in_t;

/* The array samples one core's slot takes. */
#define SEQ_SAMPLE_READ_DATA	0x1u	/* read_data: its section's RDATA */
#define SEQ_SAMPLE_ERRORS	0x2u	/* cm_errors: observed (6.14) */
#define SEQ_SAMPLE_GLOBAL	0x4u	/* global_lines: the group's (6.10) */

typedef struct seq_samples {
	uint32_t	taken;		/* SEQ_SAMPLE_ bits; 0: none */
	uint16_t	read_data;
	uint8_t		cm_errors;	/* error lines of halves 1:0 */
	uint8_t		global_lines[CM2_ARRAY_MAX_SECTIONS];	/* 1:0 */
} seq_samples_t;

/* What one slot writes into its own core: applied at commit. */
typedef struct seq_delta {
	seq_core_t	next;		/* the core after the slot */
	bool		pm_replaced;	/* the word set next.pm_count */
} seq_delta_t;

/*
 * The kinds of effect a slot can have outside its registers' ordinary
 * flow (invariant S3). Each bit is set only by the seq_effects_ helper
 * that produces its effect.
 */
#define SEQ_FX_BUNDLE		0x0001u	/* always: every slot issues one */
#define SEQ_FX_IFIFO_POP	0x0002u	/* the holding register empties */
#define SEQ_FX_IFIFO_REFILL	0x0004u	/* the chips' oldest word moves in */
#define SEQ_FX_OFIFO_PUSH	0x0008u
#define SEQ_FX_SCRATCH_WRITE	0x0010u
#define SEQ_FX_SAMPLE		0x0020u	/* the slot took an array sample */
#define SEQ_FX_TRAP		0x0040u	/* a trap decided or imposed */
#define SEQ_FX_ERROR_LATCH	0x0080u	/* a status-register-1 bit set */
#define SEQ_FX_HOLD		0x0100u	/* the core stops: breakpoint */
#define SEQ_FX_STOP		0x0200u	/* a modeled stop */
#define SEQ_FX_LINES		0x0400u	/* the core's exported lines change */
#define SEQ_FX_MACRO		0x0800u	/* the slot starts a macroinstruction */

/*
 * The kinds a skip may pass over, one allowlist per skipper: an idle
 * period issues bundles and nothing else, and an active period bundles
 * and the array samples its words take. Every other kind refuses the
 * slot that carries it.
 */
#define SEQ_FX_IDLE_SKIPPABLE	SEQ_FX_BUNDLE
#define SEQ_FX_ACTIVE_SKIPPABLE	(SEQ_FX_BUNDLE | SEQ_FX_SAMPLE)

/*
 * The kinds seq_commit_slot() counts in the core's observed record. A
 * skip commits no slot, so a counted kind must refuse every skip: the
 * assertion makes that hold by construction, SEQ_FX_MACRO included,
 * which changes no state and would otherwise pass unseen.
 */
#define SEQ_FX_COUNTED	(SEQ_FX_IFIFO_POP | SEQ_FX_OFIFO_PUSH | SEQ_FX_MACRO)
_Static_assert((SEQ_FX_COUNTED &
    (SEQ_FX_IDLE_SKIPPABLE | SEQ_FX_ACTIVE_SKIPPABLE)) == 0,
    "no skip passes a slot whose work the observed record counts");

/*
 * Everything a slot does outside its core's registers. A record with
 * SEQ_FX_STOP holds the stop and nothing else: the slot ends there.
 */
typedef struct seq_effects {
	uint32_t		kinds;		/* SEQ_FX_ bits */
	cm2_section_record_t	record;		/* formation's output */
	cm2_timing_record_t	timing;
	cm2_seq_lines_t		lines;		/* the lines after the slot */
	/* with SEQ_FX_OFIFO_PUSH */
	uint32_t		ofifo_word;
	bool			ofifo_parity_ok;
	uint8_t			ofifo_quarter;	/* its quarter tag */
	/* with SEQ_FX_SCRATCH_WRITE */
	uint32_t		scratch_address;
	seq_scratch_word_t	scratch_word;
	uint16_t		macro_code;	/* with SEQ_FX_MACRO */
	cm2_seq_stop_t		stop;		/* with SEQ_FX_STOP */
} seq_effects_t;

/*
 * What identify_stores() found for a core's store at its last
 * identification: the digest it computed, and the identity and verdict
 * seq_known_identify() gave. Whether it describes the store is the
 * store's dirty flag alone: a store is dirty from its creation, after a
 * restore and after every write until identification clears the flag,
 * so a clean store has been identified since its last write.
 */
typedef struct seq_identified {
	cm2_sha256_digest_t	digest;		/* the store's contents */
	seq_known_identity_t	identity;	/* entry NULL: unknown */
	seq_known_verdict_t	verdict;
} seq_identified_t;

/*
 * What observers read of a core beside its state: counts of the modeled
 * work its committed slots did and its newest macroinstructions, written
 * only by seq_commit_slot(), where the work commits, so they are the
 * same with every fast path; and its store's last identification,
 * written only by seq_core_store_identified(), which also empties the
 * ring of macroinstructions, keeping their count, so the ring holds only
 * calls the identified contents made. Not machine state: the schema
 * declares the member that holds it "not state", so no snapshot, digest
 * or comparison of state reaches it, and no slot or skip decision reads
 * it. A machine built or restored starts with every count at zero, an
 * empty ring and no identification: seq_create() allocates the sequencer
 * zeroed, and seq_enter() admits a restore only into a sequencer fresh
 * from it, which has committed no slot.
 */
typedef struct seq_observed {
	uint64_t		ififo_words;	/* SEQ_FX_IFIFO_POP commits */
	uint64_t		ofifo_words;	/* SEQ_FX_OFIFO_PUSH commits */
	uint64_t		macros;		/* SEQ_FX_MACRO commits */
	uint64_t		macros_kept;	/* macros when identified */
	/*
	 * The codes of the newest macroinstructions: the one counted as
	 * number n, from 0, is in macro_code[n % CM2_SEQ_MACROS_RECENT].
	 * Only those numbered from macros_kept on are kept.
	 */
	uint16_t		macro_code[CM2_SEQ_MACROS_RECENT];
	seq_identified_t	identified;	/* the last identification */
} seq_observed_t;

/*
 * Whether two effects records agree in what active skipping compares, a
 * slot computed again against the logged one: the kinds; the section
 * record through cm2_section_record_equal() with its MADDR lines exempt;
 * the timing record through cm2_timing_record_equal(); and the lines
 * after the slot through seq_lines_equal(). A member that only another
 * kinds bit gives meaning (the output word, the scratch write, the stop)
 * is not compared: equal kinds keep it meaningless in both. Compared
 * member by member, never as bytes; a member added to the record is
 * added here. Pure (seq_skip_active.c).
 */
bool	seq_effects_equal_but_lines(const seq_effects_t *a,
	    const seq_effects_t *b);

#endif /* CM2_SEQ_SEQ_TYPES_H */

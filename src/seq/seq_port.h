/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * What the sequencer and the FEBI share: the FIFO word, the lines a core
 * exports and their list, the skew of a group out of step, a host
 * operation with its outcomes, its samples and its prepared and
 * committed forms, the provenance bits with the registry entry each
 * names, the modeled stops with their names and the stop record, and the
 * table of operations through which the FEBI reaches the sequencer.
 *
 * The header includes cm2's public headers, the core's internal header,
 * for cm2_fatal() and the Nexus route, and the sequencer's generated
 * types header, for the FIFO word the state schema declares
 * (src/seq/state.schema), which includes nothing of the sequencer's
 * implementation, so the FEBI and its tests compile against it alone.
 *
 * Every list here is declared once and expanded wherever it is walked:
 * the FIFO lines (the struct, its provenance beside each value and the
 * comparisons), the provenance bits (the constants and the registry
 * mapping) and the stops (the enumeration, the count and the names), so
 * no walk can miss an entry.
 */

#ifndef CM2_SEQ_SEQ_PORT_H
#define CM2_SEQ_SEQ_PORT_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/bundle.h>
#include <cm2/error.h>
#include <cm2/inference.h>
#include <cm2/microcode.h>

#include "core/internal.h"
#include "seq/seq_state_types_gen.h"

/*
 * A core's FIFO lines, as X(type, name), in two lists, one for each side
 * a host reads from a different group (design-partitions.md 6.4): the
 * input FIFO's capacity and its empty, ready, half-full and full lines,
 * then the output FIFO's word count and its four lines.
 * CM2_SEQ_FIFO_LINES walks both, input first.
 */
#define CM2_SEQ_IFIFO_LINES(X)			\
	X(uint16_t,	ififo_capacity)		\
	X(bool,		ififo_empty)		\
	X(bool,		ififo_ready)		\
	X(bool,		ififo_half)		\
	X(bool,		ififo_full)
#define CM2_SEQ_OFIFO_LINES(X)			\
	X(uint16_t,	ofifo_words)		\
	X(bool,		ofifo_empty)		\
	X(bool,		ofifo_ready)		\
	X(bool,		ofifo_half)		\
	X(bool,		ofifo_full)
#define CM2_SEQ_FIFO_LINES(X)			\
	CM2_SEQ_IFIFO_LINES(X)			\
	CM2_SEQ_OFIFO_LINES(X)

/*
 * The lines and counts a core exports, from committed state. Each line's
 * sense is "true when the condition holds". Beside each value, prov
 * holds the readings that value rests on, as CM2_SEQ_PROV_ bits:
 * prov.ififo_empty for ififo_empty, and so on, so a reader that uses one
 * value records that value's readings and no other's.
 */
typedef struct cm2_seq_lines {
#define CM2_SEQ_LINES_VALUE(type, name)	type name;
	CM2_SEQ_FIFO_LINES(CM2_SEQ_LINES_VALUE)
#undef CM2_SEQ_LINES_VALUE
	bool		exception;	/* the composite error */
	struct {
#define CM2_SEQ_LINES_PROV(type, name)	uint32_t name;
		CM2_SEQ_FIFO_LINES(CM2_SEQ_LINES_PROV)
#undef CM2_SEQ_LINES_PROV
		uint32_t	exception;
	} prov;
} cm2_seq_lines_t;

/* Where a group's FIFO lines first differ (design-partitions.md 6.7). */
typedef struct cm2_seq_skew {
	uint8_t		cores;		/* bit x: core x; the group */
	uint8_t		first;		/* the group's lowest member */
	uint8_t		other;		/* the member that differs */
	const char	*line;		/* the line's name, from the list */
	uint32_t	first_value;
	uint32_t	other_value;
} cm2_seq_skew_t;

/* A sequencer register as the FEBI decodes it (manual 10.2). */
typedef enum cm2_seq_reg {
	CM2_SEQ_REG_UCSR0,	/* control and status register 0 */
	CM2_SEQ_REG_UCSR1,	/* status register 1: reads only */
	CM2_SEQ_REG_UCCSA,	/* address register, or register 2 or 3 */
	CM2_SEQ_REG_UCCSD	/* control-store data, a word at a time */
} cm2_seq_reg_t;

/* A host operation's kind. */
typedef enum cm2_seq_op_kind {
	CM2_SEQ_PUSH,		/* a word into the input FIFO */
	CM2_SEQ_POP,		/* the oldest word out of the output FIFO */
	CM2_SEQ_READ,		/* a register's value */
	CM2_SEQ_WRITE,		/* a register write */
	CM2_SEQ_OP_KIND_COUNT	/* not a kind: the number of kinds */
} cm2_seq_op_kind_t;

/* One host operation, as the FEBI of host's unit decodes it. */
typedef struct cm2_seq_op {
	cm2_seq_word_t		word;	/* PUSH: word and parity; WRITE: data */
	cm2_seq_op_kind_t	kind;
	cm2_seq_reg_t		reg;	/* READ and WRITE */
	uint32_t		host;	/* the unit's Nexus host port, 0..3 */
} cm2_seq_op_t;

/*
 * How a prepared operation ends; cm2_seq_outcome_allowed() gives the
 * outcomes each operation can have.
 */
typedef enum cm2_seq_outcome {
	CM2_SEQ_ACCEPTED,	/* the commit performs it */
	CM2_SEQ_DROPPED,	/* PUSH to full chips: not committed */
	CM2_SEQ_WAIT,		/* POP: no word at this boundary */
	CM2_SEQ_STOP,		/* a modeled stop; the commit raises it */
	CM2_SEQ_NO_TARGET	/* the route gives the host no target */
} cm2_seq_outcome_t;

/*
 * Whether op can end in outcome, the one statement of the rule: any
 * operation ACCEPTED or NO_TARGET, only a PUSH DROPPED, only a POP WAIT,
 * and only a PUSH or a READ or WRITE of UCCSA or UCCSD STOP. An outcome
 * out of range is none an operation can have. Pure.
 */
static inline bool
cm2_seq_outcome_allowed(const cm2_seq_op_t *op, cm2_seq_outcome_t outcome)
{
	bool register_access = op->kind == CM2_SEQ_READ ||
	    op->kind == CM2_SEQ_WRITE;
	bool store_register = op->reg == CM2_SEQ_REG_UCCSA ||
	    op->reg == CM2_SEQ_REG_UCCSD;

	switch (outcome) {
	case CM2_SEQ_ACCEPTED:
	case CM2_SEQ_NO_TARGET:
		return (true);
	case CM2_SEQ_DROPPED:
		return (op->kind == CM2_SEQ_PUSH);
	case CM2_SEQ_WAIT:
		return (op->kind == CM2_SEQ_POP);
	case CM2_SEQ_STOP:
		return (op->kind == CM2_SEQ_PUSH ||
		    (register_access && store_register));
	}
	return (false);
}

/*
 * The provenance bits, as P(name, bit, entry): each names one exported
 * value or access and the registry entry CM2_INFERENCE_<entry>. The
 * constants and cm2_seq_provenance_inference() expand this one list.
 */
#define CM2_SEQ_PROVENANCE(P)						\
	P(IFIFO_READY,		0x0001u, SEQ_FIFO_LINES)		\
	P(IFIFO_EMPTY,		0x0002u, SEQ_IFIFO_MODEL)		\
	P(IFIFO_CAPACITY,	0x0004u, SEQ_IFIFO_MODEL)		\
	P(EXCEPTION,		0x0008u, SEQ_COMPOSITE_ERROR)		\
	P(HOST_VALUE,		0x0010u, SEQ_HOST_REGISTERS)		\
	P(READ_PARITY,		0x0020u, SEQ_HOST_REGISTERS)		\
	P(UCCSD_ORDER,		0x0040u, SEQ_UCCSD_WORD_ORDER)		\
	P(RESET,		0x0080u, SEQ_RESET_EFFECTS)		\
	P(REGISTERS_2_3,	0x0100u, SEQ_REGISTERS_2_3)		\
	P(GLOBAL,		0x0200u, SEQ_GLOBAL_PATH)		\
	P(NEXUS,		0x0400u, NEXUS_SIGNAL_PATH)		\
	P(GANG_READ,		0x0800u, NEXUS_GANG_READ)		\
	P(ARBITRATION,		0x1000u, NEXUS_READ_ARBITRATION)	\
	P(GROUP_ERROR,		0x2000u, NEXUS_ERROR_COMBINE)		\
	P(HALTED_SECTION,	0x4000u, HALTED_SECTION_UNCLOCKED)	\
	P(IO_READY,		0x8000u, IO_READY_ALWAYS)

/* CM2_SEQ_PROV_IFIFO_READY and the rest. */
enum {
#define CM2_SEQ_PROV_CONSTANT(name, bit, entry)	CM2_SEQ_PROV_##name = (bit),
	CM2_SEQ_PROVENANCE(CM2_SEQ_PROV_CONSTANT)
#undef CM2_SEQ_PROV_CONSTANT
};

/*
 * The registry entry a CM2_SEQ_PROV_ bit names. Anything but one bit of
 * the list is a bug in the caller and stops through cm2_fatal().
 */
static inline cm2_inference_t
cm2_seq_provenance_inference(uint32_t bit)
{
	switch (bit) {
#define CM2_SEQ_PROV_ENTRY(name, value, entry)				\
	case (value):							\
		return (CM2_INFERENCE_##entry);
	CM2_SEQ_PROVENANCE(CM2_SEQ_PROV_ENTRY)
#undef CM2_SEQ_PROV_ENTRY
	}
	cm2_fatal("0x%x is not one sequencer provenance bit",
	    (unsigned int)bit);
}

/*
 * Why the sequencer stopped the machine, as S(name, value, text): one
 * entry per modeled stop. Recordings carry the values, so each is
 * written here and never renumbered or reused: a stop added later takes
 * the next value. A retired stop, which no slot raises, keeps its entry,
 * so a recorded code never names another stop: io-absent is retired,
 * since the I/O ready line it named reads 1 on every machine.
 */
#define CM2_SEQ_STOPS(S)						\
	S(UNDEFINED_MICROWORD,	 0, "undefined-microword")		\
	S(DIAGNOSTICS_REGISTER,	 1, "diagnostics-register")		\
	S(MADDR_CODE_3,		 2, "maddr-code-3")			\
	S(STACK_EMPTY,		 3, "stack-empty")			\
	S(RAM_END_UNDEFINED,	 4, "ram-end-undefined")		\
	S(IO_ABSENT,		 5, "io-absent")	/* retired */	\
	S(COUNTER_CONFLICT,	 6, "counter-conflict")			\
	S(SHIFT_CONFLICT,	 7, "shift-conflict")			\
	S(MONITOR_CONFLICT,	 8, "monitor-conflict")			\
	S(DIAGNOSTIC_MODE,	 9, "diagnostic-mode")			\
	S(REGISTER_MODE_3,	10, "register-mode-3")			\
	S(CONTROL_STORE_BUSY,	11, "control-store-busy")		\
	S(GANG_SKEW,		12, "gang-skew")			\
	S(UNKNOWN_CONTROL_STORE, 13, "unknown-control-store")		\
	S(BUDGET,		14, "budget")				\
	S(OFIFO_OVERRUN,	15, "ofifo-overrun")			\
	S(PUSH_IN_RESET,	16, "push-in-reset")			\
	S(NVM_ACCESS,		17, "nvm-access")

typedef enum cm2_seq_stop_reason {
#define CM2_SEQ_STOP_ENUMERATOR(name, value, text)			\
	CM2_SEQ_STOP_##name = (value),
	CM2_SEQ_STOPS(CM2_SEQ_STOP_ENUMERATOR)
#undef CM2_SEQ_STOP_ENUMERATOR
} cm2_seq_stop_reason_t;

/* The number of stops: one per entry of the list. */
enum {
#define CM2_SEQ_STOP_ONE(name, value, text)	+ 1
	CM2_SEQ_STOP_COUNT = 0 CM2_SEQ_STOPS(CM2_SEQ_STOP_ONE)
#undef CM2_SEQ_STOP_ONE
};

/*
 * Every value lies below the count. With the lookup's switch, which
 * refuses two entries of one value, the values are dense: 0 to the
 * count less one.
 */
#define CM2_SEQ_STOP_BELOW_COUNT(name, value, text)			\
	_Static_assert((value) < CM2_SEQ_STOP_COUNT,			\
	    #name " lies beyond the count of stops");
CM2_SEQ_STOPS(CM2_SEQ_STOP_BELOW_COUNT)
#undef CM2_SEQ_STOP_BELOW_COUNT

/*
 * The name of the stop whose value is code, such as "stack-empty", or
 * NULL when no stop has that value: for codes read from a recording or a
 * snapshot, which are untrusted.
 */
static inline const char *
cm2_seq_stop_name_lookup(uint32_t code)
{
	switch (code) {
#define CM2_SEQ_STOP_NAME_CASE(name, value, text)			\
	case (value):							\
		return (text);
	CM2_SEQ_STOPS(CM2_SEQ_STOP_NAME_CASE)
#undef CM2_SEQ_STOP_NAME_CASE
	}
	return (NULL);
}

/* The name of a stop the model raised; any other value is a bug. */
static inline const char *
cm2_seq_stop_name(cm2_seq_stop_reason_t reason)
{
	const char *name = cm2_seq_stop_name_lookup((uint32_t)reason);

	if (name == NULL)
		cm2_fatal("%d is not a sequencer stop", (int)reason);
	return (name);
}

/*
 * A modeled stop's values. A stop a slot raises has host -1 and the
 * slot's issue cycle, which the scheduler fills in, since a slot's
 * computation does not know it; one a host operation raises has the
 * operation's host and the next cycle to issue.
 *
 * The record holds no text, so that the records a slot clears stay
 * small: a stop's message is written once, when the stop is raised, into
 * the sequencer beside its one raised stop (seq_stop_text()).
 */
typedef struct cm2_seq_stop {
	cm2_microword_t		word;		/* the raw word, or zero */
	cm2_seq_skew_t		skew;		/* with GANG_SKEW */
	uint64_t		cycle;		/* the slot's issue cycle */
	uint32_t		address;	/* the 18-bit micro-address */
	uint32_t		core;		/* the core that stopped */
	int32_t			host;		/* a host operation's, or -1 */
	cm2_seq_stop_reason_t	reason;
} cm2_seq_stop_t;

/* The array samples a host operation rests on, taken at its cut. */
typedef struct cm2_seq_samples {
	uint64_t	epoch;		/* the state they were taken in */
	uint8_t		taken;		/* bit x: section x's lines sampled */
	uint8_t		global_lines[CM2_ARRAY_MAX_SECTIONS];	/* 1:0 */
	bool		stopped;	/* a strict-mode stop at a sample */
} cm2_seq_samples_t;

/*
 * A host operation, resolved against the route and committed state. An
 * ACCEPTED POP or READ names in source the member whose word or value it
 * returns; every other operation and outcome leaves source -1.
 * arbitrated is set only beside a source: the member was chosen without
 * the direct bit.
 */
typedef struct cm2_seq_prepared {
	cm2_seq_op_t		op;
	uint8_t			cores;		/* the group it acts on */
	int8_t			source;		/* the answering member, or -1 */
	bool			arbitrated;	/* source not by the direct bit */
	cm2_seq_word_t		reply;		/* POP, READ: the whole reply */
	uint64_t		epoch;		/* the state it was made from */
	struct {				/* CM2_SEQ_PROV_ bits */
		uint32_t	reply;		/* outcome, data, effect */
		uint32_t	parity;		/* reply.parity_ok */
	}			prov;
	cm2_seq_outcome_t	outcome;
	cm2_seq_stop_reason_t	stop;		/* with CM2_SEQ_STOP */
} cm2_seq_prepared_t;

/* What a commit did; the reply is the prepared operation's. */
typedef struct cm2_seq_committed {
	bool		lines_changed;	/* the FEBI samples after it */
	bool		stopped;	/* the commit ended in a modeled stop */
} cm2_seq_committed_t;

/*
 * The sequencer as the FEBI reaches it. seq is the context the table's
 * filler passes; each operation is the function of its name in seq.h
 * with the sequencer and the machine's environment bound.
 */
typedef struct cm2_seq_port_ops {
	cm2_status_t	(*sample)(void *seq, const cm2_nexus_route_t *route,
			    const cm2_seq_op_t *op,
			    cm2_seq_samples_t *samples, cm2_error_t *error);
	void		(*prepare)(const void *seq,
			    const cm2_nexus_route_t *route,
			    const cm2_seq_op_t *op,
			    const cm2_seq_samples_t *samples,
			    cm2_seq_prepared_t *prepared);
	cm2_status_t	(*commit)(void *seq,
			    const cm2_seq_prepared_t *prepared,
			    cm2_seq_committed_t *committed,
			    cm2_error_t *error);
	void		(*host_lines)(const void *seq,
			    const cm2_nexus_route_t *route, uint32_t host,
			    cm2_seq_lines_t *lines);
	bool		(*route_in_step)(const void *seq,
			    const cm2_nexus_route_t *route,
			    cm2_seq_skew_t *skew);
	cm2_status_t	(*route_changed)(void *seq, cm2_error_t *error);
	uint64_t	(*next_change)(const void *seq,
			    const cm2_seq_prepared_t *prepared);
} cm2_seq_port_ops_t;

#endif /* CM2_SEQ_SEQ_PORT_H */

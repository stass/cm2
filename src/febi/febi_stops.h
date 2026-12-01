/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The FEBI's stop reasons, apart from the rest of febi.h so that code
 * which only names a stop, such as the inspection functions, need not
 * see the front-end port febi.h includes.
 */

#ifndef CM2_FEBI_STOPS_H
#define CM2_FEBI_STOPS_H

/*
 * The FEBI's and the Nexus's own modeled stops, as S(name, value, text):
 * the reasons no other subsystem names. Strict mode refuses a result
 * that rests on an inference the record lacks; the others are accesses
 * whose response no source gives: a reserved offset, a read of the
 * CM-1's UCSR2, a D8 or D16 access that would launch an HBUS transfer, a
 * shadow access while R0 selects no register, a GBUS access in the
 * Nexus's diagnostic loopback, an active Nexus NVRAM operation, and an
 * R3 write asking for a clock the timing profile refuses. The values are
 * persistent and never renumbered or reused. A sequencer stop keeps the
 * sequencer's code (seq_port.h), an array stop the array's, and a
 * failure is none of these.
 */
#define FEBI_STOPS(S)							\
	S(STRICT_INFERENCE,	0, "strict-inference")			\
	S(RESERVED_OFFSET,	1, "reserved-offset")			\
	S(UCSR2_READ,		2, "ucsr2-read")			\
	S(NARROW_HBUS,		3, "narrow-hbus")			\
	S(SHADOW_NO_SELECTION,	4, "shadow-no-selection")		\
	S(LOOPBACK,		5, "loopback")				\
	S(NVRAM,		6, "nvram")				\
	S(CLOCK_CHANGE,		7, "clock-change")

typedef enum febi_stop_reason {
#define S(name, value, text)	FEBI_STOP_##name = value,
	FEBI_STOPS(S)
#undef S
	FEBI_STOP_REASON_COUNT		/* one past the largest value */
} febi_stop_reason_t;

/* The list's values are dense: COUNT is also its number of entries. */
#define FEBI_STOP_ONE(name, value, text)	+ 1
_Static_assert(FEBI_STOP_REASON_COUNT == 0 FEBI_STOPS(FEBI_STOP_ONE),
    "FEBI_STOP_REASON_COUNT is not the number of FEBI stops");
#undef FEBI_STOP_ONE

#endif /* CM2_FEBI_STOPS_H */

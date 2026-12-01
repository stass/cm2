/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The rev 3 Nexus: registers R0 to R3 and the route derived from R0.
 *
 * R0 is reached directly; R1 to R3 through the shadow register, after R0's
 * access field selects one and names the calling host as its claimant.
 * R0's port fields connect hosts and sequencers, and the route is derived
 * from them whenever R0 changes, never stored on its own, so no reader can
 * see a route that disagrees with R0.
 *
 * The Nexus's state, nexus_state_t, is declared in src/febi/state.schema,
 * whose power-up reset gives the initialized state nexus-power-up names.
 * Each register keeps only the bits it stores; the bits that read the
 * calling host's facts, live status or commands are formed when read.
 *
 * The functions here are the Nexus's register semantics on committed
 * state. Each write is split into a pure preparation, which decides what
 * the write would do (or that it must stop) without changing anything,
 * and a commit that applies the prepared outcome; the FEBI checks its
 * inferences and any stop between the two.
 *
 * Every reader of a register takes a rests_on set and adds to it what
 * its answer rests on: the provenance of the registers it reads and the
 * registry entries whose rules it applies. R0 has one reader, nexus_r0(),
 * which also derives the route; the functions that apply R0's rules take
 * the bits it returns, so none reads R0 without its provenance. A
 * decision built on a reader therefore cannot leave out what the reader
 * used; recording it is the FEBI's (src/febi/bus.c).
 */

#ifndef CM2_FEBI_NEXUS_H
#define CM2_FEBI_NEXUS_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/bundle.h>

#include "core/internal.h"
#include "febi/febi_prov.h"
#include "febi/febi_state_types_gen.h"

/* R0 fields. Bits 31 and 30:29 read the calling host's facts. */
#define NEXUS_R0_CHANNEL_ERROR	UINT32_C(0x80000000)	/* read only */
#define NEXUS_R0_BREAK_CLAIM	UINT32_C(0x40000000)	/* write command */
#define NEXUS_R0_HOST_SHIFT	29
#define NEXUS_R0_LOOPBACK	UINT32_C(0x10000000)
#define NEXUS_R0_SELECT_SHIFT	26			/* bits 27:26 */
#define NEXUS_R0_CLAIM_SHIFT	24			/* bits 25:24 */
#define NEXUS_R0_WRITABLE	UINT32_C(0x1fffffff)	/* bits 28:0 */
#define NEXUS_R0_READ_PORT_SHIFT 12			/* 3 bits per host */
#define NEXUS_PORT_DISABLE	4u	/* write port: bit 2 */
#define NEXUS_PORT_DIRECT	4u	/* read port: bit 2 */

/* R2: NVRAM controls; the enables are active low. */
#define NEXUS_R2_OUTPUT_DISABLE	UINT32_C(0x80000000)
#define NEXUS_R2_CHIP_DISABLE	UINT32_C(0x40000000)
#define NEXUS_R2_WRITE_ENABLE	UINT32_C(0x00000100)
#define NEXUS_R2_POWERED_DOWN	UINT32_C(0xc0000000)

/*
 * R3: per host n, bit 3n is its HBUS parity error, 3n + 1 resets it and
 * 3n + 2 disables its Nexus exception. Bits 14:12 are thermal warnings,
 * 16:15 the clock code, 30:17 storage, and bit 31 an NVRAM write pulse
 * when written and not-busy when read.
 */
#define NEXUS_R3_DISABLES	UINT32_C(0x00000924)
#define NEXUS_R3_CLOCK_SHIFT	15
#define NEXUS_R3_CLOCK_MASK	UINT32_C(0x00018000)
#define NEXUS_R3_STORAGE	UINT32_C(0x7ffe0000)
#define NEXUS_R3_STORED		(NEXUS_R3_DISABLES | NEXUS_R3_CLOCK_MASK | \
				    NEXUS_R3_STORAGE)
#define NEXUS_R3_NOT_BUSY	UINT32_C(0x80000000)
#define NEXUS_R3_WRITE_PULSE	UINT32_C(0x80000000)

/* The register a shadow access reaches, or why it reaches none. */
typedef enum nexus_shadow {
	NEXUS_SHADOW_NO_SELECTION,	/* access field selects no register */
	NEXUS_SHADOW_FOREIGN_CLAIM,	/* another host claims the field */
	NEXUS_SHADOW_R1,
	NEXUS_SHADOW_R2,
	NEXUS_SHADOW_R3
} nexus_shadow_t;

/*
 * What an R0 write does. r0_prov is what R0 rests on after it: a write
 * that breaks a claim installs its fields as nexus-access-control says,
 * so R0 keeps resting on that entry; any other write's value rests on
 * nothing.
 */
typedef struct nexus_r0_write {
	cm2_nexus_route_t route;	/* the route r0 forms */
	febi_prov_t	r0_prov;
	uint32_t	r0;		/* R0 after the write */
	bool		ignored;	/* another host's claim stands */
} nexus_r0_write_t;

/* What a shadow write does, or the unknown operation it would start. */
typedef enum nexus_shadow_outcome {
	NEXUS_SHADOW_STORE,		/* the write takes effect */
	NEXUS_SHADOW_NVRAM_ACTIVE,	/* it would read or write the NVRAM */
	NEXUS_SHADOW_CLOCK_REFUSED	/* a clock the profile lacks */
} nexus_shadow_outcome_t;

/*
 * The one reader of stored R0 (febi_r0() is the FEBI's way to it): R0's
 * stored bits 28:0, and the route they form for a machine of sequencers
 * cores (1, 2 or 4) into *route unless route is NULL. Merges R0's
 * provenance into *rests_on, so no decision can use R0 or its route
 * without what they rest on. The functions below that need R0 take the
 * bits this returns.
 */
uint32_t nexus_r0(const nexus_state_t *nexus, uint32_t sequencers,
	    cm2_nexus_route_t *route, febi_prov_t *rests_on);

/*
 * R0 as host reads it: r0, the stored bits from nexus_r0(), with host's
 * channel error (from parity_events, bit h for host h) and port above
 * them. Pure.
 */
uint32_t nexus_r0_read(uint32_t r0, uint8_t parity_events, uint32_t host);

/*
 * What host's write of data over stored bits r0 would do, and the route
 * the R0 it leaves would form for sequencers cores; pure. A write that
 * breaks a claim rests on nexus-access-control.
 */
void	nexus_r0_prepare_write(uint32_t r0, uint32_t host, uint32_t data,
	    uint32_t sequencers, nexus_r0_write_t *write,
	    febi_prov_t *rests_on);

/* Apply a prepared R0 write that was not ignored: R0 and its provenance. */
void	nexus_r0_commit_write(nexus_state_t *nexus,
	    const nexus_r0_write_t *write);

/*
 * Which register host's shadow access reaches under stored bits r0;
 * pure. When another host's claim leaves the access unacknowledged, it
 * rests on nexus-access-control.
 */
nexus_shadow_t	nexus_shadow_target(uint32_t r0, uint32_t host,
		    febi_prov_t *rests_on);

/*
 * The value of shadow register target (R1 to R3) as read; rests on the
 * register's provenance, and R3's on nexus-r3-storage.
 */
uint32_t nexus_shadow_read(const nexus_state_t *nexus, nexus_shadow_t target,
	    febi_prov_t *rests_on);

/*
 * Whether writing data to shadow register target would store it, start
 * an NVRAM operation, or request a clock the profile does not support
 * (clock_ok says whether data's clock code is supported); pure. An R2
 * write rests on nexus-nvram-enable; an R3 write on nexus-r3-storage and,
 * with the bit-31 pulse, on nexus-nvram-enable and R2's provenance.
 */
nexus_shadow_outcome_t	nexus_shadow_prepare_write(
			    const nexus_state_t *nexus, nexus_shadow_t target,
			    uint32_t data, bool clock_ok,
			    febi_prov_t *rests_on);

/*
 * Store data in shadow register target; an R3 write first clears the
 * parity errors whose reset bits it sets. The outcome must have been
 * NEXUS_SHADOW_STORE. The written value rests on nothing.
 */
void	nexus_shadow_commit_write(nexus_state_t *nexus, nexus_shadow_t target,
	    uint32_t data);

/* Record an HBUS parity error on host's channel (R0 bit 31, R3 bit 3h). */
void	nexus_parity_event(nexus_state_t *nexus, uint32_t host);

/*
 * Whether host's channel contributes to the exception the Nexus returns
 * to its FEBI: its parity error, unless R3 disables its exception. With
 * a parity error the answer rests on R3's provenance and on
 * nexus-signal-path; without one it rests on nothing.
 */
bool	nexus_channel_exception(const nexus_state_t *nexus, uint32_t host,
	    febi_prov_t *rests_on);

/* Whether stored bits r0 turn the diagnostic loopback on; pure. */
bool	nexus_loopback(uint32_t r0);

/*
 * Whether a read by host, under stored bits r0 and their route, rests on
 * the read port's sequencer field selecting nothing: the direct bit is
 * clear and the field names a sequencer other than the read source, so
 * the result is the reading nexus-signal-path's eligibility rule. Pure.
 */
bool	nexus_read_field_ignored(uint32_t r0, uint32_t host,
	    const cm2_nexus_route_t *route);

#endif /* CM2_FEBI_NEXUS_H */

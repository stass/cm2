/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The rev 3 Nexus's registers and route (see febi/nexus.h). The register
 * map is the manual's (section 3.3); the choices it leaves open are the
 * registry's nexus-power-up, nexus-access-control, nexus-nvram-enable and
 * nexus-r3-storage, which the FEBI records where results use them.
 */

#include <stdbool.h>
#include <stdint.h>
#include <strings.h>

#include <cm2/inference.h>

#include "core/internal.h"
#include "febi/nexus.h"

static uint32_t	r3_parity_bits(uint8_t parity_events);
static uint32_t	read_port_of(uint32_t r0, uint32_t host);
static void	route_derive(uint32_t r0, uint32_t sequencers,
		    cm2_nexus_route_t *route);

uint32_t
nexus_r0(const nexus_state_t *nexus, uint32_t sequencers,
    cm2_nexus_route_t *route, febi_prov_t *rests_on)
{
	febi_prov_merge(rests_on, nexus->r0_prov);
	if (route != NULL)
		route_derive(nexus->r0, sequencers, route);
	return (nexus->r0);
}

/*
 * Write port x (bits 3x + 2 to 3x) names the host whose writes reach
 * sequencer x, or disables it, which makes it a group of its own. Read
 * port h (bits 12 + 3h + 2 to 12 + 3h) names the sequencer host h reads
 * with its direct bit set; without it, h reads the lowest member of its
 * write group. Fields of ports at or beyond sequencers are ignored.
 */
/* Host's 3-bit read port in stored bits r0: bit 2 direct, 1:0 a sequencer. */
static uint32_t
read_port_of(uint32_t r0, uint32_t host)
{
	return (r0 >> (NEXUS_R0_READ_PORT_SHIFT + 3 * host) & 7);
}

static void
route_derive(uint32_t r0, uint32_t sequencers, cm2_nexus_route_t *route)
{
	if (sequencers != 1 && sequencers != 2 && sequencers != 4)
		cm2_fatal("Nexus route for %u sequencers", sequencers);
	bzero(route, sizeof(*route));

	for (uint32_t x = 0; x < sequencers; x++) {
		uint32_t write_port = r0 >> (3 * x) & 7;

		if ((write_port & NEXUS_PORT_DISABLE) != 0)
			route->group[x] = (uint8_t)(1u << x);
		else
			route->write_group[write_port & 3] |=
			    (uint8_t)(1u << x);
	}
	for (uint32_t x = 0; x < sequencers; x++) {
		uint32_t write_port = r0 >> (3 * x) & 7;

		if ((write_port & NEXUS_PORT_DISABLE) == 0)
			route->group[x] = route->write_group[write_port & 3];
	}

	for (uint32_t host = 0; host < CM2_NEXUS_HOSTS; host++) {
		uint32_t read_port = read_port_of(r0, host);
		uint32_t named = read_port & 3;
		uint8_t writers = route->write_group[host];

		route->direct[host] = (read_port & NEXUS_PORT_DIRECT) != 0;
		route->read_source[host] = -1;
		if (route->direct[host]) {
			if (named < sequencers)
				route->read_source[host] = (int8_t)named;
			continue;
		}
		for (uint32_t x = 0; x < sequencers; x++) {
			if ((writers >> x & 1) != 0) {
				route->read_source[host] = (int8_t)x;
				break;
			}
		}
	}
}

uint32_t
nexus_r0_read(uint32_t r0, uint8_t parity_events, uint32_t host)
{
	uint32_t value = r0 | host << NEXUS_R0_HOST_SHIFT;

	if ((parity_events >> host & 1) != 0)
		value |= NEXUS_R0_CHANNEL_ERROR;
	return (value);
}

/*
 * A nonzero selection in the access field claimed by another host makes
 * a normal write to R0 ineffective (manual 3.3). Bit 30 breaks the claim:
 * under nexus-access-control it clears the old access field and the same
 * write then installs every writable field, its own access field
 * included, so a write that carries a foreign claim back installs it
 * again.
 */
void
nexus_r0_prepare_write(uint32_t r0, uint32_t host, uint32_t data,
    uint32_t sequencers, nexus_r0_write_t *write, febi_prov_t *rests_on)
{
	uint32_t selection = r0 >> NEXUS_R0_SELECT_SHIFT & 3;
	uint32_t claimant = r0 >> NEXUS_R0_CLAIM_SHIFT & 3;
	bool foreign_claim = selection != 0 && claimant != host;
	bool breaks_claim = (data & NEXUS_R0_BREAK_CLAIM) != 0;

	write->r0_prov = febi_prov_none();
	if (breaks_claim) {
		write->r0_prov = febi_prov_of(
		    CM2_INFERENCE_NEXUS_ACCESS_CONTROL);
		febi_prov_merge(rests_on, write->r0_prov);
	}
	write->ignored = foreign_claim && !breaks_claim;
	write->r0 = write->ignored ? r0 : data & NEXUS_R0_WRITABLE;
	route_derive(write->r0, sequencers, &write->route);
}

void
nexus_r0_commit_write(nexus_state_t *nexus, const nexus_r0_write_t *write)
{
	if (write->ignored)
		cm2_fatal("commit of an ignored R0 write");
	nexus->r0 = write->r0;
	nexus->r0_prov = write->r0_prov;
}

nexus_shadow_t
nexus_shadow_target(uint32_t r0, uint32_t host, febi_prov_t *rests_on)
{
	uint32_t selection = r0 >> NEXUS_R0_SELECT_SHIFT & 3;
	uint32_t claimant = r0 >> NEXUS_R0_CLAIM_SHIFT & 3;

	if (selection == 0)
		return (NEXUS_SHADOW_NO_SELECTION);
	if (claimant != host) {
		febi_prov_add(rests_on, CM2_INFERENCE_NEXUS_ACCESS_CONTROL);
		return (NEXUS_SHADOW_FOREIGN_CLAIM);
	}
	switch (selection) {
	case 1:
		return (NEXUS_SHADOW_R1);
	case 2:
		return (NEXUS_SHADOW_R2);
	default:
		return (NEXUS_SHADOW_R3);
	}
}

/*
 * R3 reads its stored bits, each host's parity error, zero for the reset
 * commands and the thermal warnings of a normal machine, and not-busy:
 * the model's NVRAM never starts an operation, so it is always idle
 * (nexus-r3-storage).
 */
uint32_t
nexus_shadow_read(const nexus_state_t *nexus, nexus_shadow_t target,
    febi_prov_t *rests_on)
{
	switch (target) {
	case NEXUS_SHADOW_R1:
		febi_prov_merge(rests_on, nexus->r1_prov);
		return (nexus->r1);
	case NEXUS_SHADOW_R2:
		febi_prov_merge(rests_on, nexus->r2_prov);
		return (nexus->r2);
	case NEXUS_SHADOW_R3:
		febi_prov_merge(rests_on, nexus->r3_prov);
		febi_prov_add(rests_on, CM2_INFERENCE_NEXUS_R3_STORAGE);
		return ((nexus->r3 & NEXUS_R3_STORED) |
		    r3_parity_bits(nexus->parity_events) | NEXUS_R3_NOT_BUSY);
	case NEXUS_SHADOW_NO_SELECTION:
	case NEXUS_SHADOW_FOREIGN_CLAIM:
		break;
	}
	cm2_fatal("Nexus shadow read of no register (%d)", (int)target);
}

/*
 * The NVRAM's contents, timing and behavior are unknown, so an operation
 * on it is a modeled stop. With its active-low enables
 * (nexus-nvram-enable), an R2 value with chip and output enable both
 * asserted reads it; the diagnostic's NVRAM read writes R2 so. An R3
 * write pulse writes it when R2 selects the chip with its write enable
 * set; with the chip deselected or the write enable clear the pulse does
 * nothing (manual 3.3, an inference). Selecting the chip with its output
 * disabled, as the diagnostic's write does before its pulse, starts
 * nothing on its own.
 */
nexus_shadow_outcome_t
nexus_shadow_prepare_write(const nexus_state_t *nexus, nexus_shadow_t target,
    uint32_t data, bool clock_ok, febi_prov_t *rests_on)
{
	bool chip_selected, output_enabled, write_enabled;

	switch (target) {
	case NEXUS_SHADOW_R1:
		return (NEXUS_SHADOW_STORE);
	case NEXUS_SHADOW_R2:
		febi_prov_add(rests_on, CM2_INFERENCE_NEXUS_NVRAM_ENABLE);
		chip_selected = (data & NEXUS_R2_CHIP_DISABLE) == 0;
		output_enabled = (data & NEXUS_R2_OUTPUT_DISABLE) == 0;
		if (chip_selected && output_enabled)
			return (NEXUS_SHADOW_NVRAM_ACTIVE);
		return (NEXUS_SHADOW_STORE);
	case NEXUS_SHADOW_R3:
		febi_prov_add(rests_on, CM2_INFERENCE_NEXUS_R3_STORAGE);
		if ((data & NEXUS_R3_WRITE_PULSE) != 0) {
			/* The pulse reads R2's enables. */
			febi_prov_add(rests_on,
			    CM2_INFERENCE_NEXUS_NVRAM_ENABLE);
			febi_prov_merge(rests_on, nexus->r2_prov);
			chip_selected =
			    (nexus->r2 & NEXUS_R2_CHIP_DISABLE) == 0;
			write_enabled =
			    (nexus->r2 & NEXUS_R2_WRITE_ENABLE) != 0;
			if (chip_selected && write_enabled)
				return (NEXUS_SHADOW_NVRAM_ACTIVE);
		}
		if (!clock_ok)
			return (NEXUS_SHADOW_CLOCK_REFUSED);
		return (NEXUS_SHADOW_STORE);
	case NEXUS_SHADOW_NO_SELECTION:
	case NEXUS_SHADOW_FOREIGN_CLAIM:
		break;
	}
	cm2_fatal("Nexus shadow write to no register (%d)", (int)target);
}

void
nexus_shadow_commit_write(nexus_state_t *nexus, nexus_shadow_t target,
    uint32_t data)
{
	switch (target) {
	case NEXUS_SHADOW_R1:
		nexus->r1 = data;
		nexus->r1_prov = febi_prov_none();
		return;
	case NEXUS_SHADOW_R2:
		nexus->r2 = data;
		nexus->r2_prov = febi_prov_none();
		return;
	case NEXUS_SHADOW_R3:
		for (uint32_t host = 0; host < CM2_NEXUS_HOSTS; host++) {
			if ((data >> (3 * host + 1) & 1) != 0)
				nexus->parity_events &= (uint8_t)~(1u << host);
		}
		nexus->r3 = data & NEXUS_R3_STORED;
		nexus->r3_prov = febi_prov_none();
		return;
	case NEXUS_SHADOW_NO_SELECTION:
	case NEXUS_SHADOW_FOREIGN_CLAIM:
		break;
	}
	cm2_fatal("Nexus shadow write to no register (%d)", (int)target);
}

void
nexus_parity_event(nexus_state_t *nexus, uint32_t host)
{
	nexus->parity_events |= (uint8_t)(1u << host);
}

bool
nexus_channel_exception(const nexus_state_t *nexus, uint32_t host,
    febi_prov_t *rests_on)
{
	bool error = (nexus->parity_events >> host & 1) != 0;
	bool disabled = (nexus->r3 >> (3 * host + 2) & 1) != 0;

	if (!error)
		return (false);
	febi_prov_merge(rests_on, nexus->r3_prov);
	febi_prov_add(rests_on, CM2_INFERENCE_NEXUS_SIGNAL_PATH);
	return (!disabled);
}

bool
nexus_loopback(uint32_t r0)
{
	return ((r0 & NEXUS_R0_LOOPBACK) != 0);
}

/*
 * Without the direct bit the read source is the lowest member of the
 * host's write group, or none, whatever the field's low two bits name
 * (manual 3.3 leaves the selection to the sequencers).
 */
bool
nexus_read_field_ignored(uint32_t r0, uint32_t host,
    const cm2_nexus_route_t *route)
{
	int32_t named = (int32_t)(read_port_of(r0, host) & 3);

	if (route->direct[host])
		return (false);
	return (named != route->read_source[host]);
}

/* Host n's parity error in R3 bit 3n. */
static uint32_t
r3_parity_bits(uint8_t parity_events)
{
	uint32_t bits = 0;

	for (uint32_t host = 0; host < CM2_NEXUS_HOSTS; host++) {
		if ((parity_events >> host & 1) != 0)
			bits |= UINT32_C(1) << (3 * host);
	}
	return (bits);
}

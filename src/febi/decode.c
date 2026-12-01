/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Decoding a FEBI access, the byte lanes of a VME cycle, the posting
 * window and the disconnected image.
 *
 * The descriptor table is the one description of the register block:
 * decode, the HBUS selects of the retained metadata and the posting
 * window all read it. A bounded offset and width become a descriptor and
 * selected lanes before any state is touched; nothing indexes a table
 * with a guest value that has not passed through febi_decode().
 *
 * VME byte order is big-endian: the byte at offset 4k is bits 31:24 of
 * word k, so lane 0 is the most significant byte. An aligned D8, D16 or
 * D32 cycle selects one, two or four lanes of one word
 * (febi-vme-lanes); a misaligned one never reaches the FEBI.
 */

#include <stdbool.h>
#include <stdint.h>
#include <strings.h>

#include "core/internal.h"
#include "febi/febi.h"
#include "febi/febi_impl.h"

/* Registers below the EEPROM: 32 windows of 1 KB. */
#define REGISTER_WINDOWS	(FEBI_EEPROM_FIRST / FEBI_WINDOW_BYTES)

/* The first EEPROM byte past the documented words (febi-eeprom-alias). */
#define EEPROM_ALIAS_FIRST	0xa000u
#define EEPROM_INDEX_MASK	(FEBI_EEPROM_BYTES - 1)

/* The image's windows match offset bits 15:10 in every unit's block. */
#define IMAGE_WINDOW_MASK	0x0000fc00u

#define RESERVED_WINDOW		{ .name = "reserved",			\
	.target = FEBI_TARGET_RESERVED, .read = FEBI_RULE_UNSUPPORTED,	\
	.write = FEBI_RULE_UNSUPPORTED, .hbus = false,			\
	.read_select = FEBI_NO_SELECT, .write_select = FEBI_NO_SELECT,	\
	.unsupported_stop = FEBI_STOP_RESERVED_OFFSET,			\
	.unsupported_reason = "reserved offset, response unknown" }

/*
 * The register map of manual 10.2, one row per 1 KB window. The selects
 * are febi-hbus-select's: the Lisp register numbers of manual 10.1. UCSR2
 * belongs to the CM-1: its read on a CM-2 has no known response, and a
 * write to it, like one to HSTAT or UCSR1, is the documented local access
 * error. The no-op's directions are not established; both launch a
 * transaction no target acknowledges (febi-missing-target).
 */
static const febi_reg_desc_t register_windows[REGISTER_WINDOWS] = {
	[0x00] = { .name = "CSR", .target = FEBI_TARGET_CSR,
	    .read = FEBI_RULE_ALLOWED, .write = FEBI_RULE_ALLOWED,
	    .hbus = false, .read_select = FEBI_NO_SELECT,
	    .write_select = FEBI_NO_SELECT },
	[0x01] = { .name = "interrupt vector", .target = FEBI_TARGET_VECTOR,
	    .read = FEBI_RULE_ALLOWED, .write = FEBI_RULE_ALLOWED,
	    .hbus = false, .read_select = FEBI_NO_SELECT,
	    .write_select = FEBI_NO_SELECT },
	[0x02] = { .name = "last HBUS data", .target = FEBI_TARGET_LAST_DATA,
	    .read = FEBI_RULE_ALLOWED, .write = FEBI_RULE_ALLOWED,
	    .hbus = false, .read_select = FEBI_NO_SELECT,
	    .write_select = FEBI_NO_SELECT },
	[0x03] = { .name = "HSTAT", .target = FEBI_TARGET_HSTAT,
	    .read = FEBI_RULE_ALLOWED, .write = FEBI_RULE_ACCESS_ERROR,
	    .hbus = false, .read_select = FEBI_NO_SELECT,
	    .write_select = FEBI_NO_SELECT },
	[0x04] = { .name = "Nexus R0", .target = FEBI_TARGET_NEXUS_R0,
	    .read = FEBI_RULE_ALLOWED, .write = FEBI_RULE_ALLOWED,
	    .hbus = true, .read_select = 8, .write_select = 9 },
	[0x05] = { .name = "Nexus shadow", .target = FEBI_TARGET_NEXUS_SHADOW,
	    .read = FEBI_RULE_ALLOWED, .write = FEBI_RULE_ALLOWED,
	    .hbus = true, .read_select = 10, .write_select = 11 },
	[0x06] = { .name = "UCSR0", .target = FEBI_TARGET_UCSR0,
	    .read = FEBI_RULE_ALLOWED, .write = FEBI_RULE_ALLOWED,
	    .hbus = true, .read_select = 5, .write_select = 2 },
	[0x07] = { .name = "UCSR1", .target = FEBI_TARGET_UCSR1,
	    .read = FEBI_RULE_ALLOWED, .write = FEBI_RULE_ACCESS_ERROR,
	    .hbus = true, .read_select = 6, .write_select = FEBI_NO_SELECT },
	[0x08] = { .name = "UCSR2", .target = FEBI_TARGET_UCSR2,
	    .read = FEBI_RULE_UNSUPPORTED, .write = FEBI_RULE_ACCESS_ERROR,
	    .hbus = true, .read_select = 7, .write_select = FEBI_NO_SELECT,
	    .unsupported_stop = FEBI_STOP_UCSR2_READ,
	    .unsupported_reason = "UCSR2 is the CM-1's; its read on a CM-2 "
	    "is unknown" },
	[0x09] = { .name = "UCCSA", .target = FEBI_TARGET_UCCSA,
	    .read = FEBI_RULE_ALLOWED, .write = FEBI_RULE_ALLOWED,
	    .hbus = true, .read_select = 12, .write_select = 13 },
	[0x0a] = { .name = "UCCSD", .target = FEBI_TARGET_UCCSD,
	    .read = FEBI_RULE_ALLOWED, .write = FEBI_RULE_ALLOWED,
	    .hbus = true, .read_select = 14, .write_select = 15 },
	[0x0b] = { .name = "HBUS no-op", .target = FEBI_TARGET_NOOP,
	    .read = FEBI_RULE_ALLOWED, .write = FEBI_RULE_ALLOWED,
	    .hbus = true, .read_select = FEBI_NO_SELECT,
	    .write_select = FEBI_NO_SELECT },
	[0x0c] = RESERVED_WINDOW, [0x0d] = RESERVED_WINDOW,
	[0x0e] = RESERVED_WINDOW, [0x0f] = RESERVED_WINDOW,
	[0x10] = { .name = "UCFIFO", .target = FEBI_TARGET_FIFO,
	    .read = FEBI_RULE_ALLOWED, .write = FEBI_RULE_ALLOWED,
	    .hbus = true, .read_select = 4, .write_select = 1 },
	[0x11] = RESERVED_WINDOW, [0x12] = RESERVED_WINDOW,
	[0x13] = RESERVED_WINDOW, [0x14] = RESERVED_WINDOW,
	[0x15] = RESERVED_WINDOW, [0x16] = RESERVED_WINDOW,
	[0x17] = RESERVED_WINDOW, [0x18] = RESERVED_WINDOW,
	[0x19] = RESERVED_WINDOW, [0x1a] = RESERVED_WINDOW,
	[0x1b] = RESERVED_WINDOW, [0x1c] = RESERVED_WINDOW,
	[0x1d] = RESERVED_WINDOW, [0x1e] = RESERVED_WINDOW,
	[0x1f] = RESERVED_WINDOW,
};

static const febi_reg_desc_t eeprom_window = {
	.name = "EEPROM", .target = FEBI_TARGET_EEPROM,
	.read = FEBI_RULE_ALLOWED, .write = FEBI_RULE_ALLOWED,
	.hbus = false, .read_select = FEBI_NO_SELECT,
	.write_select = FEBI_NO_SELECT,
};

/*
 * Decode in the order the model's rules give: the window, then the
 * direction's permission, which selects a read-only write's access error,
 * or a reserved window's or UCSR2 read's modeled stop, before any width
 * rule, then the width rule for HBUS transfers, whose byte enables the
 * model does not know. The caller has checked that the width is 1, 2 or
 * 4 and that the offset lies in the block and is aligned to the width: no
 * source says how the board answers a misaligned cycle, so the funnel
 * refuses one and none reaches the model (febi-vme-lanes).
 */
void
febi_decode(uint32_t offset, uint8_t width, bool write,
    febi_decoded_t *decoded)
{
	const febi_reg_desc_t *desc;
	febi_access_rule_t rule;

	if (offset >= FEBI_BLOCK_BYTES || (width != 1 && width != 2 &&
	    width != 4) || offset % width != 0)
		cm2_fatal("FEBI decode of offset 0x%x width %u", offset,
		    width);
	bzero(decoded, sizeof(*decoded));
	decoded->lane_mask = febi_lane_mask(offset, width);
	decoded->shift = febi_lane_shift(offset, width);
	decoded->narrow = width != 4;

	if (offset >= FEBI_EEPROM_FIRST) {
		desc = &eeprom_window;
		decoded->eeprom_index =
		    (offset - FEBI_EEPROM_FIRST) / 4 & EEPROM_INDEX_MASK;
		decoded->eeprom_alias = offset >= EEPROM_ALIAS_FIRST;
	} else {
		desc = &register_windows[offset / FEBI_WINDOW_BYTES];
	}
	decoded->desc = desc;

	rule = write ? desc->write : desc->read;
	switch (rule) {
	case FEBI_RULE_ACCESS_ERROR:
		decoded->result = FEBI_DECODE_READ_ONLY;
		return;
	case FEBI_RULE_UNSUPPORTED:
		decoded->result = FEBI_DECODE_UNSUPPORTED;
		return;
	case FEBI_RULE_ALLOWED:
		break;
	}
	if (decoded->narrow && desc->hbus) {
		decoded->result = FEBI_DECODE_NARROW_HBUS;
		return;
	}
	decoded->result = FEBI_DECODED;
}

/*
 * The bits of the word an aligned cycle selects. offset % 4 is the first
 * lane, so a D16 at offset 2 selects bits 15:0 and a D8 at offset 1 bits
 * 23:16.
 */
uint32_t
febi_lane_mask(uint32_t offset, uint8_t width)
{
	if (width == 4)
		return (UINT32_MAX);
	return (((UINT32_C(1) << (8 * width)) - 1) <<
	    febi_lane_shift(offset, width));
}

/* How far a cycle's data sits above bit 0 of the word. */
uint32_t
febi_lane_shift(uint32_t offset, uint8_t width)
{
	uint32_t first_lane = offset % 4;

	if (width == 0 || width > 4 || first_lane + width > 4)
		cm2_fatal("FEBI lanes of offset 0x%x width %u", offset, width);
	return (8 * (4 - first_lane - width));
}

/* The union of the provenance of the lanes lane_mask selects. */
febi_prov_t
febi_lanes_prov(const febi_prov_t lane_prov[4], uint32_t lane_mask)
{
	febi_prov_t prov = febi_prov_none();

	for (uint32_t lane = 0; lane < 4; lane++) {
		if ((lane_mask & (UINT32_C(0xff000000) >> (8 * lane))) != 0)
			febi_prov_merge(&prov, lane_prov[lane]);
	}
	return (prov);
}

void
febi_lanes_clear_prov(febi_prov_t lane_prov[4], uint32_t lane_mask)
{
	febi_lanes_set_prov(lane_prov, lane_mask, febi_prov_none());
}

void
febi_lanes_set_prov(febi_prov_t lane_prov[4], uint32_t lane_mask,
    febi_prov_t prov)
{
	for (uint32_t lane = 0; lane < 4; lane++) {
		if ((lane_mask & (UINT32_C(0xff000000) >> (8 * lane))) != 0)
			lane_prov[lane] = prov;
	}
}

/* The union of the provenance of the bits set in bits. */
febi_prov_t
febi_bits_prov(const febi_prov_t bit_prov[32], uint32_t bits)
{
	febi_prov_t prov = febi_prov_none();

	for (uint32_t bit = 0; bit < 32; bit++) {
		if ((bits >> bit & 1) != 0)
			febi_prov_merge(&prov, bit_prov[bit]);
	}
	return (prov);
}

/* The FIFO's window, from the table: the one register writes may post. */
fe_posting_range_t
febi_posting_range(void)
{
	fe_posting_range_t range = { .first = 0, .size = 0 };

	for (uint32_t window = 0; window < REGISTER_WINDOWS; window++) {
		if (register_windows[window].target == FEBI_TARGET_FIFO) {
			range.first = window * FEBI_WINDOW_BYTES;
			range.size = FEBI_WINDOW_BYTES;
			break;
		}
	}
	if (range.size == 0)
		cm2_fatal("the FEBI's descriptor table has no FIFO");
	return (range);
}

/*
 * febi-disconnected-image: every register and the EEPROM read zero but
 * the CSR, which reports the EEPROM not busy and every error latched with
 * the HBUS and interrupts disabled, and HSTAT, which reports an error
 * pending, the disabled error and a CM exception, with no FIFO ready.
 * The driver's clear-before-R0-read then finds an error after the read
 * and records no host port for the interface (manual 16.2).
 */
void
febi_disconnected_image(fe_image_t *image)
{
	bzero(image, sizeof(*image));
	image->default_value = 0;
	image->entries[0].mask = IMAGE_WINDOW_MASK;
	image->entries[0].match = FEBI_CSR;
	image->entries[0].value = FEBI_CSR_EEPROM_NOT_BUSY |
	    FEBI_CSR_ACCESS_ERROR | FEBI_CSR_TIMEOUT | FEBI_CSR_PARITY_ERROR |
	    FEBI_CSR_CM_EXCEPTION;
	image->entries[1].mask = IMAGE_WINDOW_MASK;
	image->entries[1].match = FEBI_HSTAT;
	image->entries[1].value = FEBI_HSTAT_ERROR_PENDING |
	    FEBI_HSTAT_DISABLED_ERROR | FEBI_HSTAT_CM_EXCEPTION;
	image->count = 2;
}

uint32_t
febi_image_read(const fe_image_t *image, uint32_t offset, uint8_t width)
{
	uint32_t word = image->default_value;
	uint32_t count = image->count;

	if ((width != 1 && width != 2 && width != 4) || offset % width != 0)
		return (0);
	if (count > FE_IMAGE_MAX)
		count = FE_IMAGE_MAX;
	for (uint32_t i = 0; i < count; i++) {
		const fe_image_entry_t *entry = &image->entries[i];

		if ((offset & entry->mask) == entry->match) {
			word = entry->value;
			break;
		}
	}
	return ((word & febi_lane_mask(offset, width)) >>
	    febi_lane_shift(offset, width));
}

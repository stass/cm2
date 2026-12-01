/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The FEBI's EEPROM: 2,048 bytes of maintenance log, one in the low byte
 * of each word from 0x8000 (manual 10.2), and its identity as an input.
 *
 * Reads return the selected byte zero-extended (febi-eeprom-high-zero).
 * Every 8 KB range of the upper 32 KB reaches the same bytes
 * (febi-eeprom-alias). An enabled low-byte write is accepted at its stamp
 * and commits at the cost model's EEPROM completion event; until then the
 * EEPROM reads busy and the old byte, and further writes are ignored
 * (febi-eeprom-write). The pending write belongs to the EEPROM, not to
 * the bus cycle that made it: resets keep it, and only its event commits
 * it.
 *
 * Without an image the EEPROM holds the empty log, zero bytes, each
 * carrying febi-eeprom-empty-log until it is written.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/assets.h>
#include <cm2/error.h>
#include <cm2/inference.h>
#include <cm2/sha256.h>

#include "febi/febi.h"
#include "febi/febi_impl.h"

/* The data lane of an EEPROM word, and the three above it. */
#define EEPROM_DATA_LANE	UINT32_C(0x000000ff)
#define EEPROM_HIGH_LANES	UINT32_C(0xffffff00)

/*
 * The initial contents' digest, which the state keeps as a parameter: the
 * image's, or for the empty log the SHA-256 of its zero bytes.
 */
void
febi_eeprom_input_digest(const cm2_febi_eeprom_image_t *image,
    cm2_fastpath_set_t fastpaths, cm2_sha256_digest_t *digest)
{
	uint8_t empty_log[FEBI_EEPROM_BYTES];

	if (image != NULL) {
		*digest = image->digest;
		return;
	}
	bzero(empty_log, sizeof(empty_log));
	cm2_sha256(empty_log, sizeof(empty_log), fastpaths, digest);
}

/*
 * The input construction writes after the power-up reset, which leaves
 * every byte zero and none marked: the image's bytes, or the empty log,
 * whose zero bytes are all marked as its own.
 */
void
febi_eeprom_write_input(febi_eeprom_state_t *eeprom,
    const cm2_febi_eeprom_image_t *image)
{
	if (image != NULL) {
		bcopy(image->bytes, eeprom->bytes, sizeof(eeprom->bytes));
		return;
	}
	memset(eeprom->empty_log, 0xff, sizeof(eeprom->empty_log));
}

/*
 * One local cycle on the EEPROM. The inferences the access rests on are
 * recorded first, so in strict mode it stops before changing anything; a
 * write then either is accepted or, with the enable clear or a write
 * pending, changes nothing.
 */
bool
febi_eeprom_access(febi_t *febi, const fe_cycle_t *cycle,
    const febi_decoded_t *decoded, uint32_t *word, febi_stop_t *stop)
{
	febi_eeprom_state_t *eeprom = &FEBI_UNIT_OF(febi)->eeprom;
	uint32_t index = decoded->eeprom_index;
	bool data_lane = (decoded->lane_mask & EEPROM_DATA_LANE) != 0;
	bool high_lanes = (decoded->lane_mask & EEPROM_HIGH_LANES) != 0;
	febi_prov_t needed = febi_prov_none();
	uint64_t due_ns;
	bool enabled;

	if (decoded->narrow)
		febi_prov_add(&needed, CM2_INFERENCE_FEBI_VME_LANES);
	if (decoded->eeprom_alias)
		febi_prov_add(&needed, CM2_INFERENCE_FEBI_EEPROM_ALIAS);
	if (high_lanes)
		febi_prov_add(&needed, CM2_INFERENCE_FEBI_EEPROM_HIGH_ZERO);

	if (!cycle->write) {
		if (data_lane && febi_eeprom_empty_log_byte(eeprom, index))
			febi_prov_add(&needed,
			    CM2_INFERENCE_FEBI_EEPROM_EMPTY_LOG);
		/* A read while busy returns the old byte. */
		if (data_lane && eeprom->pending)
			febi_prov_add(&needed,
			    CM2_INFERENCE_FEBI_EEPROM_WRITE);
		if (!febi_record_or_stop(febi, needed, stop))
			return (false);
		*word = eeprom->bytes[index];
		return (true);
	}

	/*
	 * The commit time is checked before anything is recorded, so its
	 * refusal changes nothing. The funnel keeps every stamp's derived
	 * times within the range; a time past it is the caller's bug.
	 */
	if (__builtin_add_overflow(cycle->stamp_ns,
	    cm2_timing_eeprom_write_ns(febi->profile), &due_ns) ||
	    due_ns > CM2_TIME_MAX_NS)
		return (febi_stop_fail(stop, CM2_STOP_FEBI,
		    CM2_ERR_INVALID, "EEPROM write completion past the latest "
		    "time"));

	*word = 0;
	enabled = false;
	if (data_lane) {
		febi_prov_add(&needed, CM2_INFERENCE_FEBI_EEPROM_WRITE);
		enabled = febi_control_bits(febi, FEBI_CSR_EEPROM_WRITE_ENABLE,
		    &needed) != 0;
	}
	if (!febi_record_or_stop(febi, needed, stop))
		return (false);
	if (!data_lane || !enabled || eeprom->pending)
		return (true);

	eeprom->pending = true;
	eeprom->pending_index = (uint16_t)index;
	eeprom->pending_byte = (uint8_t)(cycle->data >> decoded->shift &
	    EEPROM_DATA_LANE);
	eeprom->pending_due_ns = due_ns;
	return (true);
}

/* The accepted write's event: the byte lands and is no longer the log's. */
void
febi_eeprom_commit(febi_eeprom_state_t *eeprom)
{
	uint32_t index = eeprom->pending_index;

	eeprom->bytes[index] = eeprom->pending_byte;
	eeprom->empty_log[index / 8] &= (uint8_t)~(1u << (index % 8));
	eeprom->pending = false;
	eeprom->pending_index = 0;
	eeprom->pending_byte = 0;
	eeprom->pending_due_ns = 0;
}

cm2_status_t
febi_eeprom_identify(const uint8_t *bytes, size_t size,
    cm2_fastpath_set_t fastpaths, bool strict, cm2_febi_eeprom_image_t *image,
    bool *warned, cm2_error_t *warning, cm2_error_t *error)
{
	cm2_input_identity_t identity;
	cm2_febi_eeprom_image_t identified;

	*warned = false;
	if (size != FEBI_EEPROM_BYTES)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "an EEPROM image of %zu bytes; the EEPROM holds %u", size,
		    FEBI_EEPROM_BYTES));

	/*
	 * Built aside and published whole, so bytes may lie inside *image
	 * (an image identified again in place).
	 */
	bzero(&identified, sizeof(identified));
	bcopy(bytes, identified.bytes, FEBI_EEPROM_BYTES);
	cm2_sha256(identified.bytes, FEBI_EEPROM_BYTES, fastpaths,
	    &identified.digest);
	*image = identified;

	/* No EEPROM contents with provenance are known (U6). */
	bzero(&identity, sizeof(identity));
	identity.digest = identified.digest;
	identity.size = FEBI_EEPROM_BYTES;
	identity.known = NULL;
	identity.unknown = true;
	if (strict) {
		(void)cm2_input_unknown_warning(&identity, error);
		return (CM2_ERR_UNKNOWN_INPUT);
	}
	*warned = cm2_input_unknown_warning(&identity, warning);
	return (CM2_OK);
}

cm2_status_t
febi_eeprom_load(const char *path, cm2_fastpath_set_t fastpaths, bool strict,
    cm2_febi_eeprom_image_t *image, bool *warned, cm2_error_t *warning,
    cm2_error_t *error)
{
	cm2_input_request_t request = {
		.role = CM2_INPUT_RECORDED,
		.max_bytes = FEBI_EEPROM_BYTES,
		.fastpaths = fastpaths,
	};
	cm2_input_t input;
	cm2_status_t status;

	*warned = false;
	status = cm2_input_load(path, &request, &input, error);
	if (status != CM2_OK)
		return (status);
	status = febi_eeprom_identify(input.bytes, input.identity.size,
	    fastpaths, strict, image, warned, warning, error);
	cm2_input_free(&input);
	return (status);
}

/* Whether byte index still holds the empty log's zero, marked as such. */
bool
febi_eeprom_empty_log_byte(const febi_eeprom_state_t *eeprom, uint32_t index)
{
	return ((eeprom->empty_log[index / 8] >> (index % 8) & 1) != 0);
}

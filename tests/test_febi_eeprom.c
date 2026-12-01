/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * FEBI EEPROM fixtures (design-febi.md 5.5, 11.1): the 2,048 bytes in the
 * low byte of each word from 0x8000 (manual 10.2) and their aliases, the
 * high lanes, write enable and busy, resets, the empty log, and the
 * image's identity as an input file.
 *
 * The busy time is cost model 1's 1,000,000 ns.
 */

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/inference.h>
#include <cm2/sha256.h>

#include "febi/febi.h"
#include "frontend/frontend.h"
#include "support/febi_rig.h"
#include "harness.h"

#define CSR			0x0000u
#define EEPROM			0x8000u
#define CSR_EEPROM_NOT_BUSY	0x00200000u
#define CSR_EEPROM_WRITE	0x00400000u
#define EEPROM_WRITE_NS		1000000u

static bool
setup(test_context_t *context, febi_rig_t *rig,
    const cm2_febi_eeprom_image_t *image, uint32_t csr)
{
	febi_rig_params_t params;
	fe_cycle_result_t result;
	febi_stop_t stop;
	cm2_error_t error;

	febi_rig_default_params(&params, context->fastpaths);
	params.eeprom = image;
	if (!TEST_REQUIRE_STATUS(context, febi_rig_init(rig, &params, &error),
	    CM2_OK, &error))
		return (false);
	if (!TEST_REQUIRE(context, febi_rig_cycle(rig, 100, CSR, 4, true, csr,
	    NULL, &result, &stop), "setup stopped")) {
		febi_rig_fini(rig);
		return (false);
	}
	return (true);
}

static uint32_t
access_ok(test_context_t *context, febi_rig_t *rig, uint64_t stamp,
    uint32_t offset, uint8_t width, bool write, uint32_t data)
{
	fe_cycle_result_t result;
	febi_stop_t stop;

	if (!febi_rig_cycle(rig, stamp, offset, width, write, data, NULL,
	    &result, &stop)) {
		TEST_CHECK(context, false, "0x%04x stopped: %s", offset,
		    stop.error.message);
		return (0);
	}
	TEST_CHECK(context, result.status == FE_OK &&
	    result.completion_ns == stamp, "0x%04x: OK at the stamp", offset);
	return (result.data);
}

static bool
busy(const febi_rig_t *rig)
{
	febi_registers_t registers;

	febi_inspect(rig->febi, &registers);
	return ((registers.csr & CSR_EEPROM_NOT_BUSY) == 0);
}

/* An image whose byte i is i * 7 + 3, so every byte differs from zero. */
static void
make_image_bytes(uint8_t bytes[FEBI_EEPROM_BYTES])
{
	for (uint32_t i = 0; i < FEBI_EEPROM_BYTES; i++)
		bytes[i] = (uint8_t)(i * 7 + 3);
}

/*
 * febi-eeprom-alias: byte ((offset - 0x8000) / 4) & 0x7FF; both ends of
 * every 8 KB range reach bytes 0 and 2047, and only offsets at or above
 * 0xA000 record the inference.
 */
static void
test_alias_ranges(test_context_t *context)
{
	static const struct {
		uint32_t	offset;
		uint32_t	index;
		bool		alias;
	} ends[] = {
		{ 0x8000, 0, false }, { 0x9ffc, 2047, false },
		{ 0xa000, 0, true }, { 0xbffc, 2047, true },
		{ 0xc000, 0, true }, { 0xdffc, 2047, true },
		{ 0xe000, 0, true }, { 0xfffc, 2047, true },
	};
	uint8_t bytes[FEBI_EEPROM_BYTES];
	cm2_febi_eeprom_image_t image;
	cm2_error_t warning, error;
	febi_rig_t rig;
	bool warned;

	make_image_bytes(bytes);
	if (!TEST_REQUIRE_STATUS(context, febi_eeprom_identify(bytes,
	    sizeof(bytes), context->fastpaths, false, &image, &warned,
	    &warning, &error), CM2_OK, &error))
		return;
	if (!setup(context, &rig, &image, 0))
		return;
	for (size_t i = 0; i < CM2_NITEMS(ends); i++) {
		uint32_t expected = (uint32_t)(uint8_t)(ends[i].index * 7 + 3);

		febi_rig_clear_record(&rig);
		TEST_CHECK(context, access_ok(context, &rig, 200 + i,
		    ends[i].offset + 3, 1, false, 0) == expected,
		    "0x%04x reads byte %u", ends[i].offset, ends[i].index);
		TEST_CHECK(context, febi_rig_recorded(&rig,
		    CM2_INFERENCE_FEBI_EEPROM_ALIAS) == ends[i].alias,
		    "0x%04x %s febi-eeprom-alias", ends[i].offset,
		    ends[i].alias ? "records" : "does not record");
	}
	febi_rig_fini(&rig);
}

/*
 * febi-eeprom-high-zero: a word reads the byte zero-extended; a read that
 * selects a high lane records the choice and a low-byte read does not; a
 * high-lane write changes nothing and records it.
 */
static void
test_high_lanes(test_context_t *context)
{
	febi_rig_t rig;

	if (!setup(context, &rig, NULL, CSR_EEPROM_WRITE))
		return;
	febi_rig_clear_record(&rig);
	(void)access_ok(context, &rig, 200, EEPROM + 3, 1, false, 0);
	TEST_CHECK(context, !febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_EEPROM_HIGH_ZERO), "low-byte read records no "
	    "high-zero");
	TEST_CHECK(context, access_ok(context, &rig, 300, EEPROM, 1, false,
	    0) == 0 && febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_EEPROM_HIGH_ZERO), "a high-lane read is zero "
	    "and records it");

	febi_rig_clear_record(&rig);
	(void)access_ok(context, &rig, 400, EEPROM, 2, true, 0xffffu);
	TEST_CHECK(context, !busy(&rig) && febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_EEPROM_HIGH_ZERO), "a high-lane write is "
	    "ignored and recorded");
	(void)access_ok(context, &rig, 500, EEPROM + 2, 2, true, 0x00a5u);
	TEST_CHECK(context, busy(&rig), "a D16 write of the low lanes is "
	    "accepted");
	TEST_CHECK(context, access_ok(context, &rig, 500 + EEPROM_WRITE_NS,
	    EEPROM, 4, false, 0) == 0xa5u, "the byte, zero-extended");
	febi_rig_fini(&rig);
}

/*
 * febi-eeprom-write: with the enable clear a write is ignored; an enabled
 * write is busy until its event and reads give the old byte meanwhile; a
 * write while busy is ignored; clearing the enable does not cancel.
 */
static void
test_write_enable_and_busy(test_context_t *context)
{
	febi_rig_t rig;

	if (!setup(context, &rig, NULL, 0))
		return;
	febi_rig_clear_record(&rig);
	(void)access_ok(context, &rig, 200, EEPROM + 4, 4, true, 0x11u);
	TEST_CHECK(context, !busy(&rig) && febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_EEPROM_WRITE), "a disabled write is ignored "
	    "and recorded");
	(void)access_ok(context, &rig, 300, CSR, 4, true, CSR_EEPROM_WRITE);
	(void)access_ok(context, &rig, 400, EEPROM + 4, 4, true, 0x22u);
	TEST_CHECK(context, busy(&rig), "busy after an enabled write");
	(void)access_ok(context, &rig, 500, EEPROM + 4, 4, true, 0x33u);
	(void)access_ok(context, &rig, 600, CSR, 4, true, 0);
	febi_rig_clear_record(&rig);
	TEST_CHECK(context, (access_ok(context, &rig, 700, CSR + 1, 1, false,
	    0) & 0x20u) == 0 && febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_EEPROM_WRITE), "reading bit 21 busy records "
	    "febi-eeprom-write");
	febi_rig_clear_record(&rig);
	TEST_CHECK(context, access_ok(context, &rig, 400 + EEPROM_WRITE_NS - 1,
	    EEPROM + 4, 4, false, 0) == 0 && busy(&rig) &&
	    febi_rig_recorded(&rig, CM2_INFERENCE_FEBI_EEPROM_WRITE),
	    "old byte, busy, a nanosecond before, recording the busy read");
	febi_rig_clear_record(&rig);
	TEST_CHECK(context, access_ok(context, &rig, 400 + EEPROM_WRITE_NS,
	    EEPROM + 4, 4, false, 0) == 0x22u && !busy(&rig), "committed at "
	    "its event despite the enable cleared and a second write");
	TEST_CHECK(context, !febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_EEPROM_WRITE), "an idle read records no "
	    "febi-eeprom-write");
	febi_rig_fini(&rig);
}

/* Both resets keep the EEPROM's bytes and its accepted write. */
static void
test_resets_keep_the_eeprom(test_context_t *context)
{
	febi_stop_t stop;
	febi_rig_t rig;

	if (!setup(context, &rig, NULL, CSR_EEPROM_WRITE))
		return;
	(void)access_ok(context, &rig, 200, EEPROM + 8, 4, true, 0x44u);
	(void)access_ok(context, &rig, 300, CSR, 4, true, 0x00800000u);
	TEST_CHECK(context, febi_bus_reset(rig.febi, 400, &stop), "reset");
	TEST_CHECK(context, busy(&rig), "the write survives both resets");
	TEST_CHECK(context, access_ok(context, &rig, 200 + EEPROM_WRITE_NS,
	    EEPROM + 8, 4, false, 0) == 0x44u, "and commits at its event");
	febi_rig_fini(&rig);
}

/*
 * febi-eeprom-empty-log: without an image every byte reads zero with the
 * inference; a written byte no longer carries it, the others still do.
 * With an image no read records it.
 */
static void
test_empty_log_provenance(test_context_t *context)
{
	uint8_t bytes[FEBI_EEPROM_BYTES];
	cm2_febi_eeprom_image_t image;
	cm2_error_t warning, error;
	febi_rig_t rig;
	bool warned;

	if (!setup(context, &rig, NULL, CSR_EEPROM_WRITE))
		return;
	febi_rig_clear_record(&rig);
	(void)access_ok(context, &rig, 200, EEPROM + 0x10 + 3, 1, false, 0);
	TEST_CHECK(context, febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_EEPROM_EMPTY_LOG), "an empty-log byte records "
	    "it");
	(void)access_ok(context, &rig, 300, EEPROM + 0x10 + 3, 1, true, 0x00u);
	febi_rig_clear_record(&rig);
	(void)access_ok(context, &rig, 300 + EEPROM_WRITE_NS, EEPROM + 0x10 + 3,
	    1, false, 0);
	TEST_CHECK(context, !febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_EEPROM_EMPTY_LOG), "a written byte does not, "
	    "even when it wrote zero");
	(void)access_ok(context, &rig, 400 + EEPROM_WRITE_NS, EEPROM + 0x14 + 3,
	    1, false, 0);
	TEST_CHECK(context, febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_EEPROM_EMPTY_LOG), "its neighbor still does");
	febi_rig_fini(&rig);

	make_image_bytes(bytes);
	(void)febi_eeprom_identify(bytes, sizeof(bytes),
	    context->fastpaths, false, &image, &warned, &warning,
	    &error);
	if (!setup(context, &rig, &image, 0))
		return;
	febi_rig_clear_record(&rig);
	(void)access_ok(context, &rig, 200, EEPROM + 3, 1, false, 0);
	TEST_CHECK(context, !febi_rig_recorded(&rig,
	    CM2_INFERENCE_FEBI_EEPROM_EMPTY_LOG), "a supplied image's byte "
	    "records nothing");
	febi_rig_fini(&rig);
}

/*
 * Identity: an image is exactly 2,048 bytes; no EEPROM contents are
 * known, so it draws a warning naming its SHA-256, and strict mode
 * refuses it. The bytes constructed are the bytes hashed. A saved form
 * made with another initial hash is refused.
 */
static void
test_image_identity(test_context_t *context)
{
	uint8_t bytes[FEBI_EEPROM_BYTES];
	char hex[CM2_SHA256_HEX_SIZE], path[PATH_MAX];
	cm2_sha256_digest_t digest;
	cm2_febi_eeprom_image_t image, loaded;
	cm2_error_t warning, error;
	uint8_t saved[FEBI_RIG_SAVED_BYTES];
	febi_state_t state;
	size_t saved_length;
	febi_rig_t rig, other;
	bool warned;

	make_image_bytes(bytes);
	cm2_sha256(bytes, sizeof(bytes), cm2_fastpath_set_none(), &digest);
	cm2_sha256_format_hex(&digest, hex);

	TEST_CHECK_STATUS(context, febi_eeprom_identify(bytes,
	    sizeof(bytes) - 1, context->fastpaths, false, &image,
	    &warned, &warning, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, febi_eeprom_identify(bytes, sizeof(bytes),
	    context->fastpaths, true, &image, &warned, &warning,
	    &error), CM2_ERR_UNKNOWN_INPUT, &error);
	TEST_CHECK(context, strstr(error.message, hex) != NULL, "the refusal "
	    "names the hash: %s", error.message);
	if (!TEST_REQUIRE_STATUS(context, febi_eeprom_identify(bytes,
	    sizeof(bytes), context->fastpaths, false, &image, &warned,
	    &warning, &error), CM2_OK, &error))
		return;
	TEST_CHECK(context, warned && warning.status == CM2_ERR_UNKNOWN_INPUT &&
	    strstr(warning.message, hex) != NULL, "a warning naming the "
	    "hash: %s", warning.message);
	TEST_CHECK(context, bcmp(&image.digest, &digest, sizeof(digest)) == 0,
	    "the image's digest is its bytes'");

	if (test_write_temp_file(context, bytes, sizeof(bytes), path)) {
		TEST_CHECK_STATUS(context, febi_eeprom_load(path,
		    context->fastpaths, false, &loaded, &warned,
		    &warning, &error), CM2_OK, &error);
		TEST_CHECK(context, warned && bcmp(&loaded, &image,
		    sizeof(image)) == 0, "loading the file gives the same "
		    "image");
		(void)unlink(path);
	}

	if (!setup(context, &rig, &image, 0))
		return;
	TEST_CHECK(context, bcmp(febi_eeprom_initial_digest(rig.febi), &digest,
	    sizeof(digest)) == 0, "the unit names the image's hash");
	febi_state(rig.febi, &state);
	saved_length = febi_save(rig.febi, saved, sizeof(saved));
	TEST_CHECK(context, bcmp(state.units[0].eeprom.bytes, bytes,
	    sizeof(bytes)) == 0, "constructed from the bytes hashed");

	if (setup(context, &other, NULL, 0)) {
		TEST_CHECK_STATUS(context, febi_restore(other.febi, saved,
		    saved_length, other.now_ns, &error), CM2_ERR_MISMATCH,
		    &error);
		febi_rig_fini(&other);
	}

	/*
	 * With an image supplied no byte is the empty log's, not even one
	 * that holds zero, as byte 219 of this image does (219 * 7 + 3 is
	 * 0x600).
	 */
	state.units[0].eeprom.empty_log[219 / 8] |= (uint8_t)(1u << (219 % 8));
	saved_length = febi_rig_encode(&rig, &state, saved);
	TEST_CHECK_STATUS(context, febi_restore(rig.febi, saved, saved_length,
	    rig.now_ns, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK(context, strcmp(error.message, "febi_state.units[0].eeprom."
	    "empty_log: marks byte 219 as the empty log's, but the unit's "
	    "EEPROM image was supplied") == 0, "the refusal names the byte "
	    "and the image: %s", error.message);
	febi_rig_fini(&rig);
}

/*
 * Identifying an image in place, its own bytes as the input, leaves the
 * bytes as they were and gives their hash.
 */
static void
test_identify_in_place(test_context_t *context)
{
	uint8_t bytes[FEBI_EEPROM_BYTES];
	cm2_sha256_digest_t digest;
	cm2_febi_eeprom_image_t image;
	cm2_error_t warning, error;
	bool warned;

	make_image_bytes(bytes);
	cm2_sha256(bytes, sizeof(bytes), cm2_fastpath_set_none(), &digest);
	bcopy(bytes, image.bytes, sizeof(bytes));
	TEST_CHECK_STATUS(context, febi_eeprom_identify(image.bytes,
	    sizeof(image.bytes), context->fastpaths, false, &image, &warned,
	    &warning, &error), CM2_OK, &error);
	TEST_CHECK(context, bcmp(image.bytes, bytes, sizeof(bytes)) == 0 &&
	    bcmp(&image.digest, &digest, sizeof(digest)) == 0, "the bytes "
	    "and their hash survive identification in place");
}

/*
 * A write whose commit time would pass the latest time is the funnel's
 * bug (it admits no such stamp): the FEBI's failure, CM2_ERR_INVALID,
 * which records nothing and leaves the EEPROM idle, so the refusal
 * changes nothing.
 */
static void
test_late_write_refusal_changes_nothing(test_context_t *context)
{
	fe_cycle_result_t result;
	febi_stop_t stop;
	febi_rig_t rig;

	if (!setup(context, &rig, NULL, CSR_EEPROM_WRITE))
		return;
	febi_rig_clear_record(&rig);
	TEST_CHECK(context, !febi_rig_cycle(&rig, CM2_TIME_MAX_NS, EEPROM + 4,
	    4, true, 0x55u, NULL, &result, &stop) && stop.raised &&
	    stop.code == 0x03ffffffu && stop.error.status == CM2_ERR_INVALID,
	    "a failure, got %s", stop.error.message);
	TEST_CHECK(context, rig.records == 0 && !busy(&rig), "nothing "
	    "recorded and no write pending (%llu records)",
	    (unsigned long long)rig.records);
	febi_rig_fini(&rig);
}

static const test_case_t cases[] = {
	TEST_CASE(test_late_write_refusal_changes_nothing),
	TEST_CASE(test_alias_ranges),
	TEST_CASE(test_high_lanes),
	TEST_CASE(test_write_enable_and_busy),
	TEST_CASE(test_resets_keep_the_eeprom),
	TEST_CASE(test_empty_log_provenance),
	TEST_CASE(test_image_identity),
	TEST_CASE(test_identify_in_place),
};

int
main(void)
{
	return (test_main("febi_eeprom", cases, CM2_NITEMS(cases)));
}

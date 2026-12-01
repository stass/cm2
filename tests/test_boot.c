/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * cm2_machine_boot() on an image built here, so the loader's register
 * writes are checked on every run of the suite: register 2 for each
 * one-sequencer partition and memory size, and for each sequencer of
 * every partition, ganged ones included; the CSR's set-up word, the
 * route left behind, the run state the start leaves and the run states
 * UCSR0 then selects, the dispatch rewrite, the unknown image's warning
 * and its refusal under the strict switch, and the refusals that write
 * nothing. tests/test_seq_recovered.c boots the recovered images.
 *
 * The image maps address 13 of both layouts to its one pool word, words
 * 0-3 = 0, 16, 0, 0: a literal of 16 with odd parity, the clean jump the
 * loader rewrites; every other address is unused and loads as zeros
 * (docs/cm2-manual.md 15.2). It is the image tests/tools/cm2-boot.sh
 * builds.
 */

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/machine.h>
#include <cm2/microcode.h>
#include <cm2/sha256.h>

#include "febi/febi.h"
#include "support/machine_drive.h"
#include "support/machine_inspect.h"
#include "harness.h"

/*
 * Whether the case runs its every partition and dispatch, under every
 * fast path and none; under the sets between, one partition, since a
 * boot writes 327,680 registers.
 */
static bool
every_variant(const test_context_t *context)
{
	return (cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default()) ||
	    cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_none()));
}

/* A microcycle limit no case reaches. */
#define MICROCYCLES		UINT64_C(100000000)

/* The image's layout: two maps of every address, then the word pool. */
#define MAP_ENTRIES		CM2_CONTROL_STORE_WORDS
#define MAP_BYTES		((size_t)MAP_ENTRIES * 4)
#define POOL_HALFWORDS		8
#define IMAGE_BYTES		(2 * (4 + MAP_BYTES) + 4 + 2 * POOL_HALFWORDS)
#define UNUSED_ADDRESS		UINT32_C(0xffffffff)
#define CLEAN_JUMP_ADDRESS	13
#define CLEAN_JUMP_TARGET	16

/*
 * UCSR0 words (manual 10.3): the halted state with diagnostic mode and
 * the masks, and RESET with the same.
 */
#define UCSR0_HALTED		UINT32_C(0x1c8)
#define UCSR0_RESET		UINT32_C(0x1ce)

/*
 * A one-sequencer partition with its memory size, and register 2 as
 * manual 10.3 builds it: ID 0 in bits 1:0, the machine-size code in
 * bits 4:2 (3 for 8K, 2 for 16K), the processors-per-sequencer code in
 * bits 6:5 (1 for 8K, 0 for 16K) and the memory code in bits 9:8 (0 for
 * 64 Kbit, 1 for 256 Kbit).
 */
typedef struct boot_partition {
	uint32_t	processors;
	uint32_t	memory_bits;
	cm2_fpu_t	fpu;
	uint64_t	register_2;
} boot_partition_t;

static const boot_partition_t partitions[] = {
	{ 8192, 65536, CM2_FPU_NONE, 0x02c },
	{ 8192, 65536, CM2_FPU_WTL3164, 0x02c },
	{ 8192, 262144, CM2_FPU_NONE, 0x12c },
	{ 16384, 65536, CM2_FPU_NONE, 0x008 },
};

static void
put_le32(uint8_t *at, uint32_t value)
{
	at[0] = (uint8_t)value;
	at[1] = (uint8_t)(value >> 8);
	at[2] = (uint8_t)(value >> 16);
	at[3] = (uint8_t)(value >> 24);
}

/*
 * Write the image to a temporary file, its path in path and its digest
 * in digest; length bytes of it, to make a truncated copy.
 */
static bool
write_image(test_context_t *context, size_t length, char path[PATH_MAX],
    cm2_sha256_digest_t *digest)
{
	uint8_t *image = malloc(IMAGE_BYTES);
	uint8_t *at = image;
	bool written;

	if (!TEST_REQUIRE(context, image != NULL, "no memory for the image"))
		return (false);
	for (int map = 0; map < 2; map++) {
		put_le32(at, MAP_ENTRIES);
		at += 4;
		for (uint32_t a = 0; a < MAP_ENTRIES; a++, at += 4)
			put_le32(at, a == CLEAN_JUMP_ADDRESS ? 0 :
			    UNUSED_ADDRESS);
	}
	put_le32(at, POOL_HALFWORDS);
	at += 4;
	bzero(at, 2 * POOL_HALFWORDS);
	at[4] = CLEAN_JUMP_TARGET;	/* halfword 2, the low half of word 1 */
	cm2_sha256(image, length, context->fastpaths, digest);
	written = test_write_temp_file(context, image, length, path);
	free(image);
	return (written);
}

static bool
create_machine(test_context_t *context, const boot_partition_t *partition,
    bool strict, cm2_machine_t **m)
{
	cm2_machine_params_t params;
	cm2_config_t config;
	cm2_error_t error;

	machine_drive_config(&config);
	config.processors = partition->processors;
	config.memory_bits = partition->memory_bits;
	config.fpu = partition->fpu;
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	params.strict = strict;
	return (TEST_REQUIRE_STATUS(context, cm2_machine_create(&config,
	    &params, m, &error), CM2_OK, &error));
}

static uint64_t
seq_read(test_context_t *context, const cm2_machine_t *m, const char *name)
{
	cm2_error_t error;
	uint64_t value = UINT64_MAX;

	TEST_CHECK_STATUS(context, cm2_machine_seq_read(m, 0, name, 0, &value,
	    &error), CM2_OK, &error);
	return (value);
}

/* A register of unit 0, which must answer with FE_OK. */
static uint32_t
febi_read(test_context_t *context, cm2_machine_t *m, uint32_t offset)
{
	cm2_machine_reply_t reply;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, cm2_machine_read(m, 0, offset,
	    &reply, &error), CM2_OK, &error))
		return (UINT32_MAX);
	TEST_CHECK(context, reply.run == CM2_MACHINE_REACHED &&
	    reply.bus == CM2_MACHINE_BUS_OK, "the read of 0x%04x ended with "
	    "bus %u, run %d", offset, reply.bus, (int)reply.run);
	return (reply.value);
}

static void
febi_write(test_context_t *context, cm2_machine_t *m, uint32_t offset,
    uint32_t value)
{
	cm2_machine_reply_t reply;
	cm2_error_t error;

	if (TEST_REQUIRE_STATUS(context, cm2_machine_write(m, 0, offset,
	    value, &reply, &error), CM2_OK, &error))
		TEST_CHECK(context, reply.run == CM2_MACHINE_REACHED &&
		    reply.bus == CM2_MACHINE_BUS_OK, "the write of 0x%04x "
		    "ended with bus %u, run %d", offset, reply.bus,
		    (int)reply.run);
}

/* The unknown image's one warning names its digest. */
static void
check_unknown_warning(test_context_t *context, const cm2_machine_t *m,
    const cm2_sha256_digest_t *digest)
{
	char hex[CM2_SHA256_HEX_SIZE];
	cm2_machine_warning_t warning;
	cm2_error_t error;

	cm2_sha256_format_hex(digest, hex);
	if (!TEST_REQUIRE(context, cm2_machine_warning_count(m) == 1,
	    "the unknown image drew %llu warnings, expected 1",
	    (unsigned long long)cm2_machine_warning_count(m)))
		return;
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_warning(m, 0, &warning,
	    &error), CM2_OK, &error))
		return;
	TEST_CHECK(context, bcmp(&warning.digest, digest,
	    sizeof(*digest)) == 0 && strstr(warning.text, hex) != NULL,
	    "the warning names another file: %s", warning.text);
}

/*
 * Boot each partition and check what the loader's writes left: register
 * 2 with the partition's codes, the CSR's set-up word with no condition
 * latched, R0 routing every core to host 0, modeled time unmoved, and
 * the core running; then UCSR0 halts it and resets it, and run-state
 * follows.
 */
static void
test_boot_registers(test_context_t *context)
{
	cm2_boot_options_t options = { .dispatch = 0 };
	cm2_seq_identity_t identity;
	cm2_sha256_digest_t digest;
	char path[PATH_MAX];
	cm2_machine_t *m;
	cm2_error_t error;
	uint32_t csr;

	if (!write_image(context, IMAGE_BYTES, path, &digest))
		return;
	options.image_path = path;
	for (size_t p = 0; p < CM2_NITEMS(partitions); p++) {
		if (p > 0 && !every_variant(context))
			break;
		if (!create_machine(context, &partitions[p], false, &m))
			break;
		if (!TEST_REQUIRE_STATUS(context, cm2_machine_boot(m, &options,
		    &identity, &error), CM2_OK, &error)) {
			cm2_machine_destroy(m);
			break;
		}
		TEST_CHECK(context, identity.image == NULL,
		    "the image built here is identified as %s",
		    identity.image);
		check_unknown_warning(context, m, &digest);
		TEST_CHECK(context, cm2_machine_now_ns(m) == 0, "the boot "
		    "took until %llu ns",
		    (unsigned long long)cm2_machine_now_ns(m));
		TEST_CHECK(context, seq_read(context, m, "reg2") ==
		    partitions[p].register_2, "%u processors, %u bits: "
		    "register 2 holds 0x%llx, expected 0x%llx",
		    partitions[p].processors, partitions[p].memory_bits,
		    (unsigned long long)seq_read(context, m, "reg2"),
		    (unsigned long long)partitions[p].register_2);
		csr = febi_read(context, m, FEBI_CSR);
		TEST_CHECK(context, (csr & FEBI_CSR_STORED_CONTROLS) ==
		    FEBI_CSR_SETUP && (csr & FEBI_CSR_CONDITIONS &
		    ~(FEBI_CSR_INPUT_EMPTY | FEBI_CSR_INPUT_READY |
		    FEBI_CSR_OUTPUT_READY)) == 0, "the CSR after the boot: "
		    "0x%08x", csr);
		TEST_CHECK(context, febi_read(context, m, FEBI_NEXUS_R0) == 0,
		    "R0 after the boot: 0x%08x",
		    febi_read(context, m, FEBI_NEXUS_R0));
		TEST_CHECK(context, seq_read(context, m, "run-state") ==
		    CM2_SEQ_RUN_RUNNING, "run-state after the start: %llu",
		    (unsigned long long)seq_read(context, m, "run-state"));

		febi_write(context, m, FEBI_UCSR0, UCSR0_HALTED);
		TEST_CHECK(context, seq_read(context, m, "run-state") ==
		    CM2_SEQ_RUN_HALTED, "run-state after the halt: %llu",
		    (unsigned long long)seq_read(context, m, "run-state"));
		febi_write(context, m, FEBI_UCSR0, UCSR0_RESET);
		TEST_CHECK(context, seq_read(context, m, "run-state") ==
		    CM2_SEQ_RUN_RESET, "run-state under RESET: %llu",
		    (unsigned long long)seq_read(context, m, "run-state"));
		cm2_machine_destroy(m);
	}
	(void)unlink(path);
}

/*
 * Each partition the CM-2 was built as, with its sequencer 0's register 2
 * on 64-Kbit memory, as the loader writes register 2 to each sequencer
 * alone with its own ID (manual 10.3; ARC611 etc.sun4/coldboot-paris,
 * _CMI_setup_ucc_reg_2 through _CMI_do_for_each_ucc_writing, static
 * analysis): the ID in bits 1:0, so sequencer x's value adds x; the
 * code of the processors of every attached sequencer in bits 4:2, 0 for
 * 64K, 1 for 32K, 2 for 16K and 3 for 8K; and the code of the processors
 * per sequencer in bits 6:5, 0 for 16K and 1 for 8K.
 */
typedef struct gang_boot {
	cm2_partition_t	partition;
	uint64_t	register_2;
} gang_boot_t;

static const gang_boot_t gang_boots[] = {
	{ { 8192, 1 }, 0x02c },
	{ { 16384, 1 }, 0x008 },
	{ { 16384, 2 }, 0x028 },
	{ { 32768, 2 }, 0x004 },
	{ { 32768, 4 }, 0x024 },
	{ { 65536, 4 }, 0x000 },
};

/*
 * One boot of a partition: the boot meets no stop, so none of its R0
 * writes, each of which leaves one sequencer alone in host 0's write
 * group and then rejoins them all, met gang-skew; every sequencer holds
 * its own register 2 and runs; every store has core 0's digest; and R0
 * is back at 0, host 0's write group the whole machine.
 */
static void
check_gang_boot(test_context_t *context, const char *path,
    const gang_boot_t *gang)
{
	const cm2_partition_t *partition = &gang->partition;
	cm2_boot_options_t options = { .image_path = path };
	cm2_seq_identity_t identity, core_identity;
	cm2_machine_params_t params;
	cm2_machine_route_t route;
	cm2_machine_stop_t stop;
	cm2_config_t config;
	cm2_machine_t *m;
	cm2_error_t error;

	machine_drive_partition_config(&config, partition);
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_create(&config, &params,
	    &m, &error), CM2_OK, &error))
		return;
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_boot(m, &options,
	    &identity, &error), CM2_OK, &error))
		goto out;
	TEST_CHECK_STATUS(context, cm2_machine_stop(m, &stop, &error),
	    CM2_ERR_INVALID, &error);

	for (uint32_t x = 0; x < partition->sequencers; x++) {
		uint64_t register_2 = machine_inspect_register(context, m, x,
		    "reg2", 0);
		uint64_t run_state = machine_inspect_register(context, m, x,
		    "run-state", 0);

		TEST_CHECK(context, register_2 == gang->register_2 + x,
		    "%u/%u: sequencer %u's register 2 holds 0x%llx, expected "
		    "0x%llx", partition->processors, partition->sequencers, x,
		    (unsigned long long)register_2,
		    (unsigned long long)(gang->register_2 + x));
		TEST_CHECK(context, run_state == CM2_SEQ_RUN_RUNNING,
		    "%u/%u: sequencer %u is not running",
		    partition->processors, partition->sequencers, x);
		if (TEST_REQUIRE_STATUS(context, cm2_machine_store_identity(m,
		    x, &core_identity, &error), CM2_OK, &error))
			TEST_CHECK(context, bcmp(&core_identity.digest,
			    &identity.digest, sizeof(identity.digest)) == 0,
			    "%u/%u: sequencer %u's store differs from "
			    "sequencer 0's", partition->processors,
			    partition->sequencers, x);
	}

	TEST_CHECK(context, febi_read(context, m, FEBI_NEXUS_R0) == 0,
	    "%u/%u: R0 after the boot: 0x%08x", partition->processors,
	    partition->sequencers, febi_read(context, m, FEBI_NEXUS_R0));
	cm2_machine_route(m, &route);
	TEST_CHECK(context, route.write_group[0] ==
	    (UINT32_C(1) << partition->sequencers) - 1, "%u/%u: host 0's "
	    "write group after the boot: %x", partition->processors,
	    partition->sequencers, route.write_group[0]);
out:
	cm2_machine_destroy(m);
}

/*
 * The boot of every partition under every fast path and none. Under the
 * sets between, where each 64K boot would add half a second of host
 * time, the boot of the smallest gang, 16,384 processors on two
 * sequencers, stands for them: it takes the same one-at-a-time path.
 */
static void
test_boot_gangs(test_context_t *context)
{
	const cm2_partition_t smallest_gang = { 16384, 2 };
	cm2_sha256_digest_t digest;
	char path[PATH_MAX];
	bool runs;

	if (!write_image(context, IMAGE_BYTES, path, &digest))
		return;
	for (size_t g = 0; g < CM2_NITEMS(gang_boots); g++) {
		runs = every_variant(context) ||
		    (gang_boots[g].partition.processors ==
		    smallest_gang.processors &&
		    gang_boots[g].partition.sequencers ==
		    smallest_gang.sequencers);
		if (runs)
			check_gang_boot(context, path, &gang_boots[g]);
	}
	(void)unlink(path);
}

/* Boot the image with dispatch and return the store's digest. */
static bool
boot_store(test_context_t *context, const char *path, uint16_t dispatch,
    cm2_seq_identity_t *identity)
{
	cm2_boot_options_t options = { .image_path = path,
	    .dispatch = dispatch };
	cm2_machine_t *m;
	cm2_error_t error;
	bool booted;

	if (!create_machine(context, &partitions[0], false, &m))
		return (false);
	booted = TEST_REQUIRE_STATUS(context, cm2_machine_boot(m, &options,
	    identity, &error), CM2_OK, &error);
	cm2_machine_destroy(m);
	return (booted);
}

/*
 * The dispatch rewrite reaches the store: the image's address 13 already
 * jumps to 16, so selecting 16 loads the same store as the image's own,
 * and selecting 15 another.
 */
static void
test_boot_dispatch(test_context_t *context)
{
	cm2_seq_identity_t own, same, other;
	cm2_sha256_digest_t digest;
	char path[PATH_MAX];

	if (!every_variant(context) ||
	    !write_image(context, IMAGE_BYTES, path, &digest))
		return;
	if (boot_store(context, path, 0, &own) &&
	    boot_store(context, path, CLEAN_JUMP_TARGET, &same) &&
	    boot_store(context, path, CLEAN_JUMP_TARGET - 1, &other)) {
		TEST_CHECK(context, bcmp(&own.digest, &same.digest,
		    sizeof(own.digest)) == 0, "rewriting address 13 to the "
		    "target it holds changed the store");
		TEST_CHECK(context, bcmp(&own.digest, &other.digest,
		    sizeof(own.digest)) != 0, "rewriting address 13 to 15 left "
		    "the store unchanged");
	}
	(void)unlink(path);
}

/*
 * A boot refused before its first register write: the status expected
 * and *identity zeroed; on a lenient machine the CSR's HBUS still
 * disabled, as on a fresh machine, and on a strict one, whose read of
 * the CSR would stop the run, no warning logged.
 */
static void
check_refused(test_context_t *context, bool strict, const char *path,
    uint16_t dispatch, cm2_status_t expected, const char *message_part)
{
	cm2_boot_options_t options = { .image_path = path,
	    .dispatch = dispatch };
	cm2_seq_identity_t identity, zero;
	cm2_machine_t *m;
	cm2_error_t error;

	if (!create_machine(context, &partitions[0], strict, &m))
		return;
	memset(&identity, 0xa5, sizeof(identity));
	bzero(&zero, sizeof(zero));
	cm2_error_clear(&error);
	if (TEST_REQUIRE(context, cm2_machine_boot(m, &options, &identity,
	    &error) == expected, "boot of %s with dispatch %u: %s, "
	    "expected %s", path != NULL ? path : "no image",
	    (unsigned int)dispatch, cm2_status_name(error.status),
	    cm2_status_name(expected))) {
		TEST_CHECK(context, message_part == NULL ||
		    strstr(error.message, message_part) != NULL,
		    "the refusal does not say \"%s\": %s", message_part,
		    error.message);
		TEST_CHECK(context, bcmp(&identity, &zero,
		    sizeof(identity)) == 0, "a refused boot left an identity");
		if (strict)
			TEST_CHECK(context, cm2_machine_warning_count(m) == 0,
			    "a strict machine logged a warning");
		else
			TEST_CHECK(context, (febi_read(context, m, FEBI_CSR) &
			    FEBI_CSR_HBUS_ENABLE) == 0,
			    "a refused boot enabled the HBUS");
	}
	cm2_machine_destroy(m);
}

/*
 * Refusals that write nothing: a dispatch cycle outside 14 to 18, no
 * image, a missing file, a truncated image, and under the strict switch
 * the unknown image, refused with its digest and no warning.
 */
static void
test_boot_refusals(test_context_t *context)
{
	char path[PATH_MAX], truncated[PATH_MAX], missing[PATH_MAX];
	char hex[CM2_SHA256_HEX_SIZE];
	cm2_sha256_digest_t digest, truncated_digest;

	if (!write_image(context, IMAGE_BYTES, path, &digest))
		return;
	if (!write_image(context, IMAGE_BYTES / 2, truncated,
	    &truncated_digest)) {
		(void)unlink(path);
		return;
	}
	(void)strlcpy(missing, truncated, sizeof(missing));
	(void)strlcat(missing, ".missing", sizeof(missing));

	check_refused(context, false, path, 13, CM2_ERR_INVALID, "dispatch");
	check_refused(context, false, path, 19, CM2_ERR_INVALID, "dispatch");
	check_refused(context, false, NULL, 0, CM2_ERR_INVALID, NULL);
	check_refused(context, false, missing, 0, CM2_ERR_IO, NULL);
	check_refused(context, false, truncated, 0, CM2_ERR_INVALID, NULL);

	cm2_sha256_format_hex(&digest, hex);
	check_refused(context, true, path, 0, CM2_ERR_UNKNOWN_INPUT, hex);
	check_refused(context, true, path, 0, CM2_ERR_UNKNOWN_INPUT,
	    "refused under the strict switch");
	(void)unlink(path);
	(void)unlink(truncated);
}

static const test_case_t cases[] = {
	TEST_CASE(test_boot_registers),
	TEST_CASE(test_boot_gangs),
	TEST_CASE(test_boot_dispatch),
	TEST_CASE(test_boot_refusals),
};

int
main(void)
{
	return (test_main("boot", cases, CM2_NITEMS(cases)));
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The machine on the recovered control stores, by four criteria, each
 * stated at its case: the boot identifies each known image (1), the core
 * starts at address 0 (2), the loop-back returns every word (3) and an
 * IMP writes one chip slice (4); and the argument mask through which the
 * image's dispatch cycles pass each first FIFO word (companion 4.4;
 * research survey 45). Every case boots a machine with
 * cm2_machine_boot(), the native loader, from the user's files:
 *
 * - CM2_RUNTIME_DIR names the cm-runtime-6104 directory of CMOST 6.1.1,
 *   whose microcode-cm2/ and microcode-cm200/ hold an image and its
 *   symbol file each;
 * - CM2_CMSS61_F6104_DIR names the macrocode/cm2/paris/f6104 directory of
 *   the CMSS 6.1 build (file 2 of tape 2 of cmss61.zip).
 *
 * The cases that need a directory are skipped, with a message, when its
 * variable is unset. Nothing of the files is written here: every word,
 * routine address and dispatch code comes from the user's copies at run
 * time, through the symbol file wherever a routine is named.
 *
 * The machine is the 8,192-processor CM-2 of tests/data/cm2-8k.conf with
 * one sequencer, but for the loop-back on the 65,536-processor machine
 * of four ganged sequencers.
 */

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/assets.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/inference.h>
#include <cm2/machine.h>
#include <cm2/microcode.h>
#include <cm2/sha256.h>

#include "core/machine_impl.h"
#include "febi/febi.h"
#include "seq/seq_known.h"
#include "support/machine_drive.h"
#include "support/machine_inspect.h"
#include "harness.h"

/* A microcycle limit no case reaches unless it means to. */
#define MICROCYCLES		UINT64_C(100000000)

/* The dispatch cycle every recovered image's address 13 jumps to. */
#define IMAGE_DISPATCH		16

/* Words pushed for the loop-back, fewer than the 512 a FIFO holds. */
#define LOOP_WORDS		300

/* Modeled time that takes a started core well into its wait. */
#define SETTLE_NS		UINT64_C(1000000)

/*
 * Register 2 of sequencer 0 on the 8,192-processor, 64-Kbit machine
 * (manual 10.3): ID 0, machine-size code 3 (8K) in bits 4:2, 8K
 * processors per sequencer (code 1) in bits 6:5, memory code 0 (64K
 * bits) in bits 9:8.
 */
#define REGISTER_2_8K		((UINT32_C(3) << 2) | (UINT32_C(1) << 5))

/*
 * The loader's trap routine (manual 10.3): UCSR0 with RESET ERROR and
 * the three masks, which halts the core, then RUN and the masks with
 * the trap number in bits 12:10.
 */
#define UCSR0_TRAP_HALT		UINT32_C(0x1c4)
#define UCSR0_TRAP_6		(UINT32_C(6) << 10 | UINT32_C(0x1c1))

/*
 * The host's start from address 0 (manual 10.3, 16.4 "Restarts"): the
 * reset pulse, which holds RESET, RESET ERROR, DIAGNOSTIC MODE and the
 * three masks in all three writes and adds RUN in the middle one, then
 * RUN with the three masks alone.
 */
#define UCSR0_PULSE_HOLD	UINT32_C(0x1ce)
#define UCSR0_PULSE_RUN		UINT32_C(0x1cf)
#define UCSR0_START_RUN		UINT32_C(0x1c1)

/* Modeled time a macroinstruction is given before the next. */
#define ISSUE_NS		UINT64_C(200000)

/*
 * Criterion 4's set-up, cold boot's values (manual 16.4, steps 3, 7 and
 * 8): the user window 0 to 0x600 and the scratch window 0x600 to
 * 0xFFFFF; scratch location 941, the chip offset; and the IMP stack in
 * the top 284 words of the 16,384-word scratch RAM, with IMP code from
 * location 1,083.
 */
#define USER_LOWER		UINT32_C(0)
#define USER_UPPER		UINT32_C(0x600)
#define SCRATCH_LOWER		UINT32_C(0x600)
#define SCRATCH_UPPER		UINT32_C(0xfffff)
#define SCRATCH_CHIP_OFFSET	UINT32_C(941)
#define IMP_STACK_POINTER	UINT32_C(16384 - 284)
#define IMP_ADDRESS		UINT32_C(1083)

/*
 * The machine's 512 chips of 16 processors, each with 65,536 bits of
 * memory, the first chip 0, and %IMP-SP, register 58 (manual 13.3).
 */
#define MACHINE_CHIPS		(8192 / 16)
#define MEMORY_BITS		65536
#define SLICE_CHIP_OFFSET	0
#define IMP_SP_REGISTER		58

/*
 * The argument mask: register 40, which the dispatch cycle ANDs with
 * the first FIFO word into register 1 (companion 4.4), and the value
 * the start's setup sequence loads into it. Its test issues cold boot's
 * slice of ones of step 4 (manual 16.4, appendix E), a zero-first flag
 * of 1 in bits 31:16 and the data 0xFFFF in bits 15:0, for two
 * addresses other than 0: one before RESET-2901-REGISTERS clears the
 * mask and one after.
 */
#define MASK_REGISTER		40
#define MASK_20_BITS		UINT32_C(0xfffff)
#define ONES_SLICE_WORD		UINT32_C(0x1ffff)
#define ONES_SLICE		UINT16_C(0xffff)
#define TARGET_BEFORE_CLEAR	UINT32_C(5)
#define TARGET_AFTER_CLEAR	UINT32_C(9)

/* The slice the instruction writes, the value and the section. */
#define SLICE_ADDRESS		UINT32_C(0x1234)
#define SLICE_VALUE		UINT32_C(0x8c4f2a61)
#define SLICE_SECTION		UINT32_C(5)
#define SLICE_PATTERN		UINT32_C(0x5aa5)

/* Slots enough to pass from the start to the dispatch cycle's wait. */
#define START_SLOTS		200
/* Slots of the wait watched, and the most addresses its loop visits. */
#define WAIT_SLOTS		200
#define WAIT_ADDRESSES		8

/* One recovered image: where it lies and what the asset table says. */
typedef struct recovered_image {
	const char	*variable;	/* the directory's variable */
	const char	*image;		/* path below the directory */
	const char	*symbols;	/* its symbol file */
	const char	*sha256_hex;	/* the asset table's digest */
	cm2_model_t	 model;		/* the model it is built for */
} recovered_image_t;

static const recovered_image_t images[] = {
	{
		.variable = "CM2_RUNTIME_DIR",
		.image = "microcode-cm2/paris-ucode.cs",
		.symbols = "microcode-cm2/paris-ucode.mis",
		.sha256_hex = "d7186c7e333c176e61382ae0431af16f"
		    "ef73bf252ef54a3bb4ddd92df8f2e12e",
		.model = CM2_MODEL_CM2,
	},
	{
		.variable = "CM2_RUNTIME_DIR",
		.image = "microcode-cm200/paris-ucode.cs",
		.symbols = "microcode-cm200/paris-ucode.mis",
		.sha256_hex = "48541701b7ffda65a8a4f29215f401d3"
		    "74cd2d066e8caaf8fa4609e797cb33a3",
		.model = CM2_MODEL_CM200,
	},
	{
		.variable = "CM2_CMSS61_F6104_DIR",
		.image = "paris-ucode.cs",
		.symbols = "paris-ucode.mis",
		.sha256_hex = "c08be7521c057f4c230775fca6e25806"
		    "50f98ad6a97f97973d2cbd2df30e1150",
		.model = CM2_MODEL_CM2,
	},
};

/* The image the run-time cases boot: CMOST 6.1.1's CM-2 image. */
#define RUNTIME_IMAGE		(&images[0])

/*
 * The machines the cases boot: the test configuration's, and the
 * 65,536-processor machine of four ganged sequencers.
 */
static const cm2_partition_t partition_8k = { 8192, 1 };
static const cm2_partition_t partition_64k = { 65536, 4 };

/*
 * The path of file below the directory variable names, or false when the
 * variable is unset, after printing that the case is skipped once per
 * variable.
 */
static bool
recovered_path(test_context_t *context, const char *variable,
    const char *file, char path[PATH_MAX])
{
	static bool runtime_reported, cmss61_reported;
	bool *reported = strcmp(variable, "CM2_RUNTIME_DIR") == 0 ?
	    &runtime_reported : &cmss61_reported;
	const char *directory = getenv(variable);
	int length;

	if (directory == NULL || directory[0] == '\0') {
		if (!*reported)
			printf("seq_recovered: checks skipped: %s is not set\n",
			    variable);
		*reported = true;
		return (false);
	}
	length = snprintf(path, PATH_MAX, "%s/%s", directory, file);
	return (TEST_REQUIRE(context, length > 0 && length < PATH_MAX,
	    "%s: path too long", variable));
}

/* A lenient machine of the test configuration with these FPUs. */
static bool
create_machine(test_context_t *context, cm2_fpu_t fpu, bool strict,
    cm2_machine_t **m)
{
	cm2_machine_params_t params;
	cm2_config_t config;
	cm2_error_t error;

	machine_drive_config(&config);
	config.fpu = fpu;
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	params.strict = strict;
	return (TEST_REQUIRE_STATUS(context, cm2_machine_create(&config,
	    &params, m, &error), CM2_OK, &error));
}

/*
 * A machine of partition without FPUs booted from image with the image's
 * own dispatch cycle and run SETTLE_NS into its wait; false, with a
 * check failed or the case skipped, otherwise.
 */
static bool
boot_partition_and_settle(test_context_t *context,
    const recovered_image_t *image, const cm2_partition_t *partition,
    cm2_machine_t **m)
{
	cm2_boot_options_t options = { .dispatch = 0 };
	cm2_seq_identity_t identity;
	cm2_machine_params_t params;
	cm2_machine_run_t run;
	char path[PATH_MAX];
	cm2_config_t config;
	cm2_error_t error;

	if (!recovered_path(context, image->variable, image->image, path))
		return (false);
	options.image_path = path;
	machine_drive_partition_config(&config, partition);
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_create(&config, &params,
	    m, &error), CM2_OK, &error))
		return (false);
	if (TEST_REQUIRE_STATUS(context, cm2_machine_boot(*m, &options,
	    &identity, &error), CM2_OK, &error) &&
	    TEST_REQUIRE_STATUS(context, cm2_machine_run(*m, SETTLE_NS, &run,
	    &error), CM2_OK, &error) &&
	    TEST_REQUIRE(context, run == CM2_MACHINE_REACHED,
	    "the boot's run stopped"))
		return (true);
	cm2_machine_destroy(*m);
	return (false);
}

/* boot_partition_and_settle() on the test configuration's machine. */
static bool
boot_and_settle(test_context_t *context, const recovered_image_t *image,
    cm2_machine_t **m)
{
	return (boot_partition_and_settle(context, image, &partition_8k, m));
}

/* The parsed symbol file of image, or NULL with a check failed. */
static cm2_symbols_t *
load_symbols(test_context_t *context, const recovered_image_t *image)
{
	cm2_input_request_t request = {
		.role = CM2_INPUT_SYMBOL_FILE,
		.max_bytes = CM2_SYMBOLS_MAX_BYTES,
		.fastpaths = context->fastpaths,
	};
	cm2_symbols_t *symbols = NULL;
	char path[PATH_MAX];
	cm2_error_t error;
	cm2_input_t input;

	if (!recovered_path(context, image->variable, image->symbols, path))
		return (NULL);
	if (!TEST_REQUIRE_STATUS(context, cm2_input_load(path, &request,
	    &input, &error), CM2_OK, &error))
		return (NULL);
	TEST_CHECK_STATUS(context, cm2_symbols_parse(input.bytes,
	    input.identity.size, &symbols, &error), CM2_OK, &error);
	cm2_input_free(&input);
	return (symbols);
}

static uint32_t	loop_word(uint32_t i);

/* 2901 register index of sequencer 0. */
static uint64_t
seq_register(test_context_t *context, const cm2_machine_t *m,
    uint32_t index)
{
	cm2_error_t error;
	uint64_t value = 0;

	TEST_CHECK_STATUS(context, cm2_machine_seq_read(m, 0, "reg", index,
	    &value, &error), CM2_OK, &error);
	return (value);
}

static uint64_t
seq_read(test_context_t *context, const cm2_machine_t *m, const char *name)
{
	cm2_error_t error;
	uint64_t value = 0;

	TEST_CHECK_STATUS(context, cm2_machine_seq_read(m, 0, name, 0, &value,
	    &error), CM2_OK, &error);
	return (value);
}

/* Run one slot and read the address the core executes next. */
static bool
step_once(test_context_t *context, cm2_machine_t *m, uint64_t *address)
{
	cm2_machine_run_t run;
	cm2_error_t error;
	uint64_t ran;

	if (!TEST_REQUIRE_STATUS(context, cm2_machine_step(m, 1, &ran, &run,
	    &error), CM2_OK, &error) ||
	    !TEST_REQUIRE(context, ran == 1 && run == CM2_MACHINE_REACHED,
	    "a slot did not run: ran %llu, run %d", (unsigned long long)ran,
	    (int)run))
		return (false);
	*address = seq_read(context, m, "micro-address");
	return (true);
}

/* One register access of unit 0 that must complete with FE_OK. */
static bool
machine_access(test_context_t *context, cm2_machine_t *m, bool write,
    uint32_t offset, uint32_t value, uint32_t *read_value)
{
	cm2_machine_reply_t reply;
	cm2_error_t error;
	cm2_status_t status;

	if (write)
		status = cm2_machine_write(m, 0, offset, value, &reply, &error);
	else
		status = cm2_machine_read(m, 0, offset, &reply, &error);
	if (!TEST_REQUIRE_STATUS(context, status, CM2_OK, &error))
		return (false);
	if (read_value != NULL)
		*read_value = reply.value;
	return (TEST_REQUIRE(context, reply.run == CM2_MACHINE_REACHED &&
	    reply.bus == CM2_MACHINE_BUS_OK, "the %s of 0x%04x ended with "
	    "bus %u, run %d", write ? "write" : "read", offset, reply.bus,
	    (int)reply.run));
}

/*
 * Boot image on a machine with these FPUs, selecting dispatch, and check
 * what the boot loaded: the store the table names for image, the layout
 * the FPUs take and the cycle address 13 jumps to; one warning, naming
 * the image's digest, exactly when the image is built for another
 * model; every write at its stamp, so modeled time has not moved, with
 * no HBUS condition latched in the CSR; and register 2 holding the
 * sequencer's configuration.
 */
static void
check_boot(test_context_t *context, const recovered_image_t *image,
    const char *path, cm2_fpu_t fpu, uint16_t dispatch)
{
	cm2_boot_options_t options = { .image_path = path,
	    .dispatch = dispatch };
	cm2_layout_t layout = cm2_layout_for_fpu(fpu);
	uint16_t expected_dispatch = dispatch != 0 ? dispatch :
	    IMAGE_DISPATCH;
	cm2_machine_warning_t warning;
	char warned_hex[CM2_SHA256_HEX_SIZE];
	cm2_seq_identity_t identity;
	cm2_machine_t *m;
	cm2_error_t error;
	uint32_t csr;

	if (!create_machine(context, fpu, false, &m))
		return;
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_boot(m, &options,
	    &identity, &error), CM2_OK, &error))
		goto out;

	TEST_CHECK(context, identity.image != NULL &&
	    strcmp(identity.image, image->sha256_hex) == 0 &&
	    identity.layout == layout &&
	    identity.dispatch == expected_dispatch, "%s, %s layout, "
	    "dispatch %u: identified as %s, %s layout, dispatch %u",
	    image->image, cm2_layout_name(layout),
	    (unsigned int)expected_dispatch,
	    identity.image != NULL ? identity.image : "unknown",
	    cm2_layout_name(identity.layout),
	    (unsigned int)identity.dispatch);

	/*
	 * SPRINT and the FPUs are modeled, so the machine warns of nothing
	 * at creation; a CM-200 image on a CM-2 draws the model's warning.
	 */
	if (image->model == CM2_MODEL_CM2) {
		TEST_CHECK(context, cm2_machine_warning_count(m) == 0,
		    "%s drew %llu warnings, expected none", image->image,
		    (unsigned long long)cm2_machine_warning_count(m));
	} else if (TEST_REQUIRE(context, cm2_machine_warning_count(m) == 1,
	    "%s on a CM-2 drew %llu warnings, expected the model's",
	    image->image, (unsigned long long)cm2_machine_warning_count(m)) &&
	    TEST_REQUIRE_STATUS(context, cm2_machine_warning(m, 0, &warning,
	    &error), CM2_OK, &error)) {
		cm2_sha256_format_hex(&warning.digest, warned_hex);
		TEST_CHECK(context,
		    strcmp(warned_hex, image->sha256_hex) == 0 &&
		    strstr(warning.text, image->sha256_hex) != NULL,
		    "the model's warning names another file: %s",
		    warning.text);
	}

	TEST_CHECK(context, cm2_machine_now_ns(m) == 0, "the boot's writes "
	    "took until %llu ns", (unsigned long long)cm2_machine_now_ns(m));
	TEST_CHECK(context, seq_read(context, m, "reg2") == REGISTER_2_8K,
	    "register 2 holds 0x%llx",
	    (unsigned long long)seq_read(context, m, "reg2"));
	if (machine_access(context, m, false, FEBI_CSR, 0, &csr))
		TEST_CHECK(context, (csr & (FEBI_CSR_TIMEOUT |
		    FEBI_CSR_ACCESS_ERROR | FEBI_CSR_PARITY_ERROR)) == 0 &&
		    (csr & FEBI_CSR_STORED_CONTROLS) == FEBI_CSR_SETUP,
		    "the CSR after the boot: 0x%08x", csr);
out:
	cm2_machine_destroy(m);
}

/*
 * Criterion 1: cm2-emu boot loads each known image in the layout of the
 * configured FPUs, primary without a WTL3164 and alternate with one, and
 * the store's content hash identifies the build, the layout and the
 * dispatch cycle, for the image's own address 13 and, under every fast
 * path and none, for each rewrite to 14 to 18. The CM-200 image loads on
 * the CM-2 with a warning, as a real CM-2 would load it.
 */
static void
test_boot_identifies_build(test_context_t *context)
{
	static const cm2_fpu_t fpus[] = { CM2_FPU_NONE, CM2_FPU_WTL3164 };
	bool every_dispatch = cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default()) ||
	    cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_none());
	char path[PATH_MAX];

	for (size_t i = 0; i < CM2_NITEMS(images); i++) {
		if (!recovered_path(context, images[i].variable,
		    images[i].image, path))
			continue;
		for (size_t f = 0; f < CM2_NITEMS(fpus); f++) {
			check_boot(context, &images[i], path, fpus[f], 0);
			if (!every_dispatch)
				continue;
			for (uint16_t d = SEQ_DISPATCH_FIRST;
			    d < SEQ_DISPATCH_FIRST + SEQ_DISPATCH_COUNT; d++)
				check_boot(context, &images[i], path, fpus[f],
				    d);
		}
	}
}

/*
 * The strict switch: the boot ends at a strict-inference stop no later
 * than the halt's reset pulse, which rests on seq-reset-effects, before
 * the download completes. The call returns CM2_OK with the identity zeroed
 * and the run stopped, and the store is still the fresh machine's.
 */
static void
test_boot_strict(test_context_t *context)
{
	cm2_boot_options_t options = { .dispatch = 0 };
	cm2_seq_identity_t identity, store, fresh_store, zero;
	cm2_machine_stop_t stop;
	char path[PATH_MAX];
	cm2_machine_t *m;
	cm2_error_t error;

	if (!recovered_path(context, RUNTIME_IMAGE->variable,
	    RUNTIME_IMAGE->image, path))
		return;
	options.image_path = path;
	if (!create_machine(context, CM2_FPU_NONE, true, &m))
		return;
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_store_identity(m, 0,
	    &fresh_store, &error), CM2_OK, &error))
		goto out;
	bzero(&zero, sizeof(zero));
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_boot(m, &options,
	    &identity, &error), CM2_OK, &error))
		goto out;
	TEST_CHECK(context, bcmp(&identity, &zero, sizeof(zero)) == 0,
	    "a strict boot reported an identity");
	if (TEST_REQUIRE_STATUS(context, cm2_machine_stop(m, &stop, &error),
	    CM2_OK, &error))
		TEST_CHECK(context, cm2_machine_stop_code(&stop) ==
		    FEBI_OWN_STOP_CODE(FEBI_STOP_STRICT_INFERENCE) &&
		    strstr(stop.explanation.message, "seq-reset-effects") !=
		    NULL, "the strict boot stopped with 0x%08x: %s",
		    cm2_machine_stop_code(&stop), stop.explanation.message);
	if (TEST_REQUIRE_STATUS(context, cm2_machine_store_identity(m, 0,
	    &store, &error), CM2_OK, &error))
		TEST_CHECK(context, bcmp(&store.digest, &fresh_store.digest,
		    sizeof(store.digest)) == 0, "the store changed in a boot "
		    "that stopped at the halt");
out:
	cm2_machine_destroy(m);
}

/*
 * Criterion 2 (manual 10.3): started as the loader starts it, the core
 * runs the reset word and then address 0, the inference
 * seq-start-at-zero, which the run's record names; it passes through
 * the symbol file's routine at address 0 to address 13, which jumps to
 * the dispatch cycle the image selects; and it then waits for input in
 * a loop of a few words, all inside the routine the cycle jumps into,
 * running and with its input FIFO empty, through a millisecond of
 * modeled time.
 */
static void
test_start_at_zero(test_context_t *context)
{
	const cm2_routine_t *start_routine, *wait_routine;
	uint64_t address, wait[WAIT_ADDRESSES];
	cm2_boot_options_t options = { .dispatch = 0 };
	cm2_inference_record_t record;
	cm2_seq_identity_t identity;
	cm2_symbols_t *symbols;
	cm2_machine_run_t run;
	char path[PATH_MAX];
	cm2_machine_t *m;
	cm2_error_t error;
	size_t waits = 0;

	if (!recovered_path(context, RUNTIME_IMAGE->variable,
	    RUNTIME_IMAGE->image, path))
		return;
	options.image_path = path;
	symbols = load_symbols(context, RUNTIME_IMAGE);
	if (symbols == NULL)
		return;
	if (!create_machine(context, CM2_FPU_NONE, false, &m)) {
		cm2_symbols_free(symbols);
		return;
	}
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_boot(m, &options,
	    &identity, &error), CM2_OK, &error))
		goto out;
	start_routine = cm2_symbols_containing(symbols, CM2_LAYOUT_PRIMARY, 0);
	if (!TEST_REQUIRE(context, start_routine != NULL, "the symbol file "
	    "places no routine at address 0"))
		goto out;

	/* The reset word, then address 0. */
	if (!step_once(context, m, &address))
		goto out;
	TEST_CHECK(context, address == 0, "after the reset word the core is "
	    "at 0x%05llx", (unsigned long long)address);
	if (TEST_REQUIRE_STATUS(context, machine_inferences(m, &record,
	    &error), CM2_OK, &error))
		TEST_CHECK(context, cm2_inference_exercised(&record,
		    CM2_INFERENCE_SEQ_START_AT_ZERO, NULL),
		    "the start does not name seq-start-at-zero");

	/*
	 * Through the start routine to address 13, which jumps to the
	 * dispatch cycle; the cycle's own jump enters the waiting routine.
	 */
	for (uint32_t s = 0; s < START_SLOTS &&
	    address != SEQ_DISPATCH_SELECT_ADDRESS; s++) {
		TEST_CHECK(context, cm2_symbols_containing(symbols,
		    CM2_LAYOUT_PRIMARY, (uint32_t)address) == start_routine,
		    "slot %u left the start routine for 0x%05llx",
		    (unsigned int)s, (unsigned long long)address);
		if (!step_once(context, m, &address))
			goto out;
	}
	if (!TEST_REQUIRE(context, address == SEQ_DISPATCH_SELECT_ADDRESS,
	    "address %d not reached in %d slots", SEQ_DISPATCH_SELECT_ADDRESS,
	    START_SLOTS))
		goto out;
	if (!step_once(context, m, &address))
		goto out;
	if (!TEST_REQUIRE(context, address == identity.dispatch, "address %d "
	    "went to 0x%05llx, not to the cycle at %u",
	    SEQ_DISPATCH_SELECT_ADDRESS, (unsigned long long)address,
	    (unsigned int)identity.dispatch))
		goto out;
	if (!step_once(context, m, &address))
		goto out;
	wait_routine = cm2_symbols_containing(symbols, CM2_LAYOUT_PRIMARY,
	    (uint32_t)address);
	if (!TEST_REQUIRE(context, wait_routine != NULL, "the dispatch cycle "
	    "jumped to 0x%05llx, in no routine", (unsigned long long)address))
		goto out;

	/* The wait: a small loop in that routine, through a millisecond. */
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_run(m, SETTLE_NS, &run,
	    &error), CM2_OK, &error))
		goto out;
	address = seq_read(context, m, "micro-address");
	for (uint32_t s = 0; s < WAIT_SLOTS; s++) {
		bool seen = false;

		TEST_CHECK(context, cm2_symbols_containing(symbols,
		    CM2_LAYOUT_PRIMARY, (uint32_t)address) == wait_routine,
		    "the wait left its routine for 0x%05llx",
		    (unsigned long long)address);
		for (size_t w = 0; w < waits; w++)
			seen |= wait[w] == address;
		if (!seen && TEST_REQUIRE(context, waits < WAIT_ADDRESSES,
		    "the wait visits more than %d addresses", WAIT_ADDRESSES))
			wait[waits++] = address;
		if (!step_once(context, m, &address))
			goto out;
	}
	TEST_CHECK(context, seq_read(context, m, "run-state") ==
	    CM2_SEQ_RUN_RUNNING && seq_read(context, m, "ififo-count") == 0,
	    "the waiting core is not running with an empty input FIFO");
out:
	cm2_machine_destroy(m);
	cm2_symbols_free(symbols);
}

/*
 * Push LOOP_WORDS words into the input FIFO, run, and pop the output
 * FIFO: the loop-back must return every word, in order and unchanged,
 * and nothing else, and before the pops every sequencer's output FIFO
 * must hold them all. The words outstanding never reach the FIFO's 512,
 * since the routine does not wait for room in the output FIFO.
 */
static void
check_loop_back(test_context_t *context, cm2_machine_t *m)
{
	cm2_machine_run_t run;
	cm2_error_t error;
	uint32_t popped = 0, word;

	for (uint32_t i = 0; i < LOOP_WORDS; i++) {
		if (!machine_access(context, m, true, FEBI_UCFIFO,
		    loop_word(i), NULL))
			return;
	}
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_run(m, SETTLE_NS, &run,
	    &error), CM2_OK, &error) ||
	    !TEST_REQUIRE(context, run == CM2_MACHINE_REACHED,
	    "the loop-back stopped the run"))
		return;
	TEST_CHECK(context, seq_read(context, m, "ififo-count") == 0,
	    "%llu words were not taken",
	    (unsigned long long)seq_read(context, m, "ififo-count"));
	machine_inspect_output_words(context, m, LOOP_WORDS, loop_word,
	    "after the loop back");

	while (seq_read(context, m, "ofifo-count") > 0 &&
	    popped <= LOOP_WORDS) {
		if (!machine_access(context, m, false, FEBI_UCFIFO, 0, &word))
			return;
		TEST_CHECK(context, popped < LOOP_WORDS &&
		    word == loop_word(popped), "word %u came back as 0x%08x",
		    (unsigned int)popped, word);
		popped++;
	}
	TEST_CHECK(context, popped == LOOP_WORDS, "%u of %u words came back",
	    (unsigned int)popped, (unsigned int)LOOP_WORDS);
}

/* The i-th word pushed: distinct, with bits set across the word. */
static uint32_t
loop_word(uint32_t i)
{
	return (0x9e3779b9u * (i + 1));
}

/*
 * Criterion 3, entered by host trap 6 (manual 10.3; research survey
 * 28, finding 3): the loader's trap routine halts the core with RESET
 * ERROR and the masks, then writes RUN, the masks and trap number 6,
 * and IF-TO-OF-FOREVER returns every input word on the output FIFO.
 */
static void
test_loop_back_by_trap(test_context_t *context)
{
	cm2_machine_t *m;

	if (!boot_and_settle(context, RUNTIME_IMAGE, &m))
		return;
	if (machine_access(context, m, true, FEBI_UCSR0, UCSR0_TRAP_HALT,
	    NULL) &&
	    machine_access(context, m, true, FEBI_UCSR0, UCSR0_TRAP_6, NULL))
		check_loop_back(context, m);
	cm2_machine_destroy(m);
}

/*
 * Criterion 3, entered by its own one-word macroinstruction: the routine
 * has a dispatch code in the symbol file (manual 10.3), which
 * cm2_machine_issue() takes from the user's file, and the waiting
 * dispatch cycle enters it.
 */
static void
test_loop_back_by_macroinstruction(test_context_t *context)
{
	static const uint32_t no_argument[] = { 0 };
	cm2_machine_reply_t reply;
	cm2_symbols_t *symbols;
	cm2_machine_t *m;
	cm2_error_t error;
	size_t pushed;
	bool dropped;

	symbols = load_symbols(context, RUNTIME_IMAGE);
	if (symbols == NULL)
		return;
	if (!boot_and_settle(context, RUNTIME_IMAGE, &m)) {
		cm2_symbols_free(symbols);
		return;
	}
	if (TEST_REQUIRE_STATUS(context, cm2_machine_issue(m, 0, symbols,
	    "IF-TO-OF-FOREVER", no_argument, CM2_NITEMS(no_argument), &pushed,
	    &dropped, &reply, &error), CM2_OK, &error) &&
	    TEST_REQUIRE(context, pushed == 1 && !dropped, "the "
	    "macroinstruction was not delivered"))
		check_loop_back(context, m);
	cm2_machine_destroy(m);
	cm2_symbols_free(symbols);
}

/*
 * Criterion 3 entered by host trap 6 on the 65,536-processor machine of
 * four ganged sequencers, through host 0's write group: the boot left
 * each sequencer its own register 2, the loader's trap routine reaches
 * every sequencer at once, and IF-TO-OF-FOREVER returns every input
 * word. Every member took and copied each word, so every output FIFO is
 * empty once the host's pops, each acting on the whole gang
 * (nexus-gang-read), are done; and every core waits at one address. All
 * members hold the same words, which check_loop_back() reads from each
 * before the pops, so no answer depends on which member the Nexus
 * selects. The case runs under every fast path and none, the two
 * ends of the engine pairs; each set between costs a 64K boot of 2 to 5
 * s of host time.
 */
static void
test_loop_back_on_gang(test_context_t *context)
{
	cm2_machine_t *m;
	uint64_t address;

	if (!cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default()) &&
	    !cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_none()))
		return;
	if (!boot_partition_and_settle(context, RUNTIME_IMAGE, &partition_64k,
	    &m))
		return;
	/* Register 2 of 65,536 processors on 64-Kbit memory: the ID alone. */
	for (uint32_t x = 0; x < partition_64k.sequencers; x++) {
		uint64_t register_2 = machine_inspect_register(context, m, x,
		    "reg2", 0);

		TEST_CHECK(context, register_2 == x,
		    "sequencer %u's register 2: 0x%llx", x,
		    (unsigned long long)register_2);
	}
	if (!machine_access(context, m, true, FEBI_UCSR0, UCSR0_TRAP_HALT,
	    NULL) ||
	    !machine_access(context, m, true, FEBI_UCSR0, UCSR0_TRAP_6, NULL))
		goto out;
	check_loop_back(context, m);

	address = machine_inspect_register(context, m, 0, "micro-address", 0);
	for (uint32_t x = 0; x < partition_64k.sequencers; x++) {
		uint64_t input = machine_inspect_register(context, m, x,
		    "ififo-count", 0);
		uint64_t output = machine_inspect_register(context, m, x,
		    "ofifo-count", 0);
		uint64_t at = machine_inspect_register(context, m, x,
		    "micro-address", 0);
		uint64_t run_state = machine_inspect_register(context, m, x,
		    "run-state", 0);

		TEST_CHECK(context, input == 0 && output == 0 &&
		    at == address && run_state == CM2_SEQ_RUN_RUNNING,
		    "sequencer %u after the loop-back: %llu input and %llu "
		    "output words, at 0x%llx, core 0 at 0x%llx", x,
		    (unsigned long long)input, (unsigned long long)output,
		    (unsigned long long)at, (unsigned long long)address);
	}
out:
	cm2_machine_destroy(m);
}

/*
 * Issue one macroinstruction by its name in the symbol file: its first
 * word with args[0], then the further words; every word must be
 * delivered, and the machine then runs ISSUE_NS, so the input FIFO never
 * holds more than one instruction.
 */
static bool
issue(test_context_t *context, cm2_machine_t *m,
    const cm2_symbols_t *symbols, const char *name, const uint32_t *args,
    size_t nargs)
{
	cm2_machine_reply_t reply;
	cm2_machine_run_t run;
	cm2_error_t error;
	size_t pushed;
	bool dropped;

	if (!TEST_REQUIRE_STATUS(context, cm2_machine_issue(m, 0, symbols,
	    name, args, nargs, &pushed, &dropped, &reply, &error), CM2_OK,
	    &error) ||
	    !TEST_REQUIRE(context, pushed == nargs && !dropped, "%s: %zu of "
	    "%zu words delivered", name, pushed, nargs))
		return (false);
	return (TEST_REQUIRE_STATUS(context, cm2_machine_run(m, ISSUE_NS,
	    &run, &error), CM2_OK, &error) &&
	    TEST_REQUIRE(context, run == CM2_MACHINE_REACHED, "%s stopped "
	    "the run", name));
}

/* The 16 bits of chip's memory at row, through a fresh view. */
static bool
memory_word(test_context_t *context, cm2_machine_t *m, uint32_t chip,
    uint32_t row, uint16_t *word)
{
	cm2_array_item_t item = {
		.kind = CM2_ARRAY_ITEM_MEMORY,
		.field = CM2_ARRAY_MEMORY_DATA,
		.chip = chip,
		.row = row,
	};
	cm2_array_view_t view;
	cm2_error_t error;
	uint64_t value;

	if (!TEST_REQUIRE_STATUS(context, machine_array_view(m, &view, &error),
	    CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, cm2_array_read(&view, &item, &value,
	    &error), CM2_OK, &error))
		return (false);
	*word = (uint16_t)value;
	return (true);
}

/*
 * A step word of an IMP: the routine's IMP inline entry in the primary
 * layout, from the symbol file (manual 13.5).
 */
static bool
step_word(test_context_t *context, const cm2_symbols_t *symbols,
    const char *name, uint32_t *word)
{
	const cm2_routine_t *routine = cm2_symbols_find(symbols, name);

	if (!TEST_REQUIRE(context, routine != NULL &&
	    routine->place[CM2_LAYOUT_PRIMARY].imp_entry != 0, "the symbol "
	    "file gives %s no IMP inline entry", name))
		return (false);
	*word = routine->place[CM2_LAYOUT_PRIMARY].imp_entry;
	return (true);
}

/* One macroinstruction of the set-up: its name and its words. */
typedef struct macro_call {
	const char	*name;
	uint32_t	 words[4];	/* args[0] first, as issue() takes */
	size_t		 count;
} macro_call_t;

/*
 * Set the machine up as cold boot would for the IMP, load the two-step
 * IMP of cmis_step and exit_step, set its registers and run it, each
 * macroinstruction by its name in the symbol file. Before the IMP, a
 * slice write puts SLICE_PATTERN at SLICE_ADDRESS in every chip.
 */
static bool
run_slice_imp(test_context_t *context, cm2_machine_t *m,
    const cm2_symbols_t *symbols, uint32_t cmis_step, uint32_t exit_step)
{
	const macro_call_t calls[] = {
		{ "SET-UC-MADDR-BOUNDS", { 0, USER_LOWER, USER_UPPER }, 3 },
		{ "SET-UC-SCRATCH-BOUNDS", { 0, SCRATCH_LOWER, SCRATCH_UPPER },
		    3 },
		{ "WRITE-TO-UC-SCRATCH-RAM-INTERNAL",
		    { SCRATCH_CHIP_OFFSET, 0 }, 2 },
		{ "IMP-RECEIVE-%IMP-SP", { 0, IMP_STACK_POINTER }, 2 },
		{ "WRITE-SLICE-16-ALWAYS", { SLICE_ADDRESS, SLICE_PATTERN },
		    2 },
		{ "IMP-LOAD-SRAM-INTERNAL",
		    { 2, IMP_ADDRESS, cmis_step, exit_step }, 4 },
		{ "IMP-RECEIVE-%P3", { 0, SLICE_ADDRESS }, 2 },
		{ "IMP-RECEIVE-%A3", { 0, SLICE_VALUE }, 2 },
		{ "IMP-RECEIVE-%P4", { 0, SLICE_SECTION }, 2 },
		{ "EXECUTE-IMP", { IMP_ADDRESS }, 1 },
	};

	for (size_t i = 0; i < CM2_NITEMS(calls); i++) {
		if (!issue(context, m, symbols, calls[i].name, calls[i].words,
		    calls[i].count))
			return (false);
	}
	return (true);
}

/*
 * What chip holds at SLICE_ADDRESS after the IMP: the value's low half
 * in the section's even chip and its high half in the odd one, bit j of
 * the value in processor 32s + j (loadi-bit-order), and the slice
 * write's pattern in every other chip.
 */
static uint16_t
expected_slice_word(uint32_t chip)
{
	uint32_t even_chip = SLICE_CHIP_OFFSET + 2 * SLICE_SECTION;

	if (chip == even_chip)
		return ((uint16_t)(SLICE_VALUE & 0xffff));
	if (chip == even_chip + 1)
		return ((uint16_t)(SLICE_VALUE >> 16));
	return ((uint16_t)SLICE_PATTERN);
}

/*
 * The slice at SLICE_ADDRESS of every chip, then every other address
 * of the section's two chips, which neither the slice write nor the
 * instruction touched and which hold the fresh machine's zeros.
 */
static void
check_slice_memory(test_context_t *context, cm2_machine_t *m)
{
	uint32_t even_chip = SLICE_CHIP_OFFSET + 2 * SLICE_SECTION;
	uint16_t word;

	for (uint32_t chip = 0; chip < MACHINE_CHIPS; chip++) {
		if (!memory_word(context, m, chip, SLICE_ADDRESS, &word))
			return;
		TEST_CHECK(context, word == expected_slice_word(chip),
		    "chip %u holds 0x%04x at the slice, expected 0x%04x",
		    (unsigned int)chip, word, expected_slice_word(chip));
	}
	for (uint32_t chip = even_chip; chip <= even_chip + 1; chip++) {
		for (uint32_t row = 0; row < MEMORY_BITS; row++) {
			if (row == SLICE_ADDRESS)
				continue;
			if (!memory_word(context, m, chip, row, &word))
				return;
			if (!TEST_REQUIRE(context, word == 0, "chip %u holds "
			    "0x%04x at %u", (unsigned int)chip, word,
			    (unsigned int)row))
				return;
		}
	}
}

/*
 * Criterion 4: CMIS-WRITE-CHIP-SLICE-%P3-%A3 [CMIS p. 21], run as the
 * first step of a two-step IMP whose second is IMP-EXIT, puts the
 * 32-bit value in %A3 into the slice at address %P3 of the section
 * numbered by %P4, and only there; IMP-EXIT then pops the IMP's frame,
 * so %IMP-SP holds its value from before, and the run goes on.
 *
 * Without cold boot the machine is set up by the macroinstructions cold
 * boot uses for the same state (manual 16.4, appendix E): the user and
 * scratch windows' bounds; the chip offset at scratch location 941, 0
 * on a machine whose first chip is 0; and %IMP-SP. A slice write first
 * puts a pattern at %P3 in every chip, so that a section the
 * instruction leaves alone shows it. The IMP is loaded with
 * IMP-LOAD-SRAM-INTERNAL, its registers set with IMP-RECEIVE-<register>
 * and it runs with EXECUTE-IMP; both step words are the routines' IMP
 * inline entries in the loaded image's symbol file for the primary
 * layout, the layout loaded (manual 13.5, 14.1).
 *
 * The expectation that bit j of the value lands in processor 32s + j,
 * the low half in the section's even chip, is the inference
 * loadi-bit-order, which the run's record names: the instruction issues
 * a LOADI with each half and a STORE (manual 14.3). That the other
 * sections' memory stays unchanged rests on BETA's version of LOADI,
 * which loads the C latch from memory, so the STORE of a chip the
 * select leaves out writes back what it read (manual 4.3; section 22,
 * question 19).
 */
static void
test_cmis_write_chip_slice(test_context_t *context)
{
	cm2_inference_record_t record;
	uint32_t cmis_step, exit_step;
	cm2_symbols_t *symbols;
	cm2_machine_t *m;
	cm2_error_t error;

	symbols = load_symbols(context, RUNTIME_IMAGE);
	if (symbols == NULL)
		return;
	if (!step_word(context, symbols, "CMIS-WRITE-CHIP-SLICE-%P3-%A3",
	    &cmis_step) ||
	    !step_word(context, symbols, "IMP-EXIT", &exit_step) ||
	    !boot_and_settle(context, RUNTIME_IMAGE, &m)) {
		cm2_symbols_free(symbols);
		return;
	}

	if (run_slice_imp(context, m, symbols, cmis_step, exit_step)) {
		check_slice_memory(context, m);
		TEST_CHECK(context, seq_register(context, m, IMP_SP_REGISTER) ==
		    IMP_STACK_POINTER, "%%IMP-SP holds %llu after IMP-EXIT",
		    (unsigned long long)seq_register(context, m,
		    IMP_SP_REGISTER));
		if (TEST_REQUIRE_STATUS(context, machine_inferences(m, &record,
		    &error), CM2_OK, &error))
			TEST_CHECK(context, cm2_inference_exercised(&record,
			    CM2_INFERENCE_LOADI_BIT_ORDER, NULL), "the record "
			    "does not name loadi-bit-order");
	}
	cm2_machine_destroy(m);
	cm2_symbols_free(symbols);
}

/*
 * Whether every chip holds expected at address; false, with a check
 * failed that names the stage, at the first chip that does not.
 */
static bool
every_chip_holds(test_context_t *context, cm2_machine_t *m,
    const char *stage, uint32_t address, uint16_t expected)
{
	uint16_t word;

	for (uint32_t chip = 0; chip < MACHINE_CHIPS; chip++) {
		if (!memory_word(context, m, chip, address, &word))
			return (false);
		if (!TEST_REQUIRE(context, word == expected, "%s: chip %u "
		    "holds 0x%04x at %u, expected 0x%04x", stage,
		    (unsigned int)chip, word, (unsigned int)address, expected))
			return (false);
	}
	return (true);
}

/* Whether register 40 holds expected; a failed check names the stage. */
static bool
mask_holds(test_context_t *context, const cm2_machine_t *m,
    const char *stage, uint32_t expected)
{
	uint64_t mask = seq_register(context, m, MASK_REGISTER);

	return (TEST_REQUIRE(context, mask == expected, "%s: register %u "
	    "holds 0x%llx, expected 0x%x", stage, (unsigned int)MASK_REGISTER,
	    (unsigned long long)mask, expected));
}

/* Issue cold boot's slice of ones for address. */
static bool
write_ones_slice(test_context_t *context, cm2_machine_t *m,
    const cm2_symbols_t *symbols, uint32_t address)
{
	const uint32_t words[] = { address, ONES_SLICE_WORD };

	return (issue(context, m, symbols, "WRITE-SLICE-16-ALWAYS", words,
	    CM2_NITEMS(words)));
}

/*
 * The host's start from address 0: the reset pulse and RUN, then
 * SETTLE_NS of modeled time, which takes the core through the start's
 * setup sequence into the dispatch cycle's wait.
 */
static bool
start_from_zero(test_context_t *context, cm2_machine_t *m)
{
	static const uint32_t start[] = { UCSR0_PULSE_HOLD, UCSR0_PULSE_RUN,
	    UCSR0_PULSE_HOLD, UCSR0_START_RUN };
	cm2_machine_run_t run;
	cm2_error_t error;
	cm2_status_t status;

	for (size_t i = 0; i < CM2_NITEMS(start); i++) {
		if (!machine_access(context, m, true, FEBI_UCSR0, start[i],
		    NULL))
			return (false);
	}
	status = cm2_machine_run(m, SETTLE_NS, &run, &error);
	if (!TEST_REQUIRE_STATUS(context, status, CM2_OK, &error))
		return (false);
	return (TEST_REQUIRE(context, run == CM2_MACHINE_REACHED,
	    "the start stopped the run"));
}

/*
 * The booted machine holds 0 at the three addresses the slices are
 * checked at (the inference power-up-zero), so a 1 there comes from a
 * slice.
 */
static bool
targets_start_clear(test_context_t *context, cm2_machine_t *m)
{
	const char *stage = "booted";

	if (!every_chip_holds(context, m, stage, 0, 0))
		return (false);
	if (!every_chip_holds(context, m, stage, TARGET_BEFORE_CLEAR, 0))
		return (false);
	return (every_chip_holds(context, m, stage, TARGET_AFTER_CLEAR, 0));
}

/* On the started machine the mask passes the address: the slice lands. */
static bool
slice_lands_when_started(test_context_t *context, cm2_machine_t *m,
    const cm2_symbols_t *symbols)
{
	const char *stage = "started";

	if (!mask_holds(context, m, stage, MASK_20_BITS))
		return (false);
	if (!write_ones_slice(context, m, symbols, TARGET_BEFORE_CLEAR))
		return (false);
	if (!every_chip_holds(context, m, stage, TARGET_BEFORE_CLEAR,
	    ONES_SLICE))
		return (false);
	return (every_chip_holds(context, m, stage, 0, 0));
}

/*
 * After RESET-2901-REGISTERS the mask is 0: the slice meant for
 * TARGET_AFTER_CLEAR lands at address 0.
 */
static bool
slice_lands_at_zero_after_clear(test_context_t *context, cm2_machine_t *m,
    const cm2_symbols_t *symbols)
{
	static const uint32_t no_argument[] = { 0 };
	const char *stage = "after RESET-2901-REGISTERS";

	if (!issue(context, m, symbols, "RESET-2901-REGISTERS", no_argument,
	    CM2_NITEMS(no_argument)))
		return (false);
	if (!mask_holds(context, m, stage, 0))
		return (false);
	if (!write_ones_slice(context, m, symbols, TARGET_AFTER_CLEAR))
		return (false);
	if (!every_chip_holds(context, m, stage, 0, ONES_SLICE))
		return (false);
	return (every_chip_holds(context, m, stage, TARGET_AFTER_CLEAR, 0));
}

/*
 * A start from address 0 reloads the mask: the same slice lands at
 * TARGET_AFTER_CLEAR, which the previous phase left at 0.
 */
static bool
slice_lands_after_restart(test_context_t *context, cm2_machine_t *m,
    const cm2_symbols_t *symbols)
{
	const char *stage = "started again";

	if (!start_from_zero(context, m))
		return (false);
	if (!mask_holds(context, m, stage, MASK_20_BITS))
		return (false);
	if (!write_ones_slice(context, m, symbols, TARGET_AFTER_CLEAR))
		return (false);
	return (every_chip_holds(context, m, stage, TARGET_AFTER_CLEAR,
	    ONES_SLICE));
}

/*
 * A routine finds its first word's argument in register 1 only while
 * register 40 holds 0xFFFFF (companion 4.4): each dispatch cycle ANDs
 * the word with register 40 [ARC61 tape 2, cm-optional
 * paris/hardware/common/f6101/common-ucode-uc.lisp,
 * DIAG-DISPATCH-CYCLE-12-20], and apart from three IMP routines only
 * the start's setup sequence loads it [same file, the word labelled
 * DISPATCH-CYCLE in MACROINSTRUCTION-DISPATCH-12-20; research survey
 * 45, finding 1]. RESET-2901-REGISTERS clears registers 0 to 63 and
 * then reloads 62 and 63 alone [same file], so after it every first
 * argument reads as 0 until the next start (research survey 45,
 * finding 4). Cold boot meets this between step 3's
 * RESET-2901-REGISTERS and the restart that ends step 4 (manual 16.4).
 *
 * The case writes cold boot's slice of ones three times, one phase
 * function each: on the started machine, where it lands at its address;
 * after RESET-2901-REGISTERS, where it lands at address 0 instead; and
 * after a start from address 0, where it lands at its address again.
 * Each phase depends on the state the one before it left, so the first
 * failed check ends the case.
 */
static void
run_argument_mask_phases(test_context_t *context, cm2_machine_t *m,
    const cm2_symbols_t *symbols)
{
	if (!targets_start_clear(context, m))
		return;
	if (!slice_lands_when_started(context, m, symbols))
		return;
	if (!slice_lands_at_zero_after_clear(context, m, symbols))
		return;
	(void)slice_lands_after_restart(context, m, symbols);
}

/* Boot the runtime image and run the argument-mask phases on it. */
static void
test_reset_2901_clears_argument_mask(test_context_t *context)
{
	cm2_symbols_t *symbols;
	cm2_machine_t *m;

	symbols = load_symbols(context, RUNTIME_IMAGE);
	if (symbols == NULL)
		return;
	if (!boot_and_settle(context, RUNTIME_IMAGE, &m)) {
		cm2_symbols_free(symbols);
		return;
	}

	run_argument_mask_phases(context, m, symbols);
	cm2_machine_destroy(m);
	cm2_symbols_free(symbols);
}

static const test_case_t cases[] = {
	TEST_CASE(test_boot_identifies_build),
	TEST_CASE(test_boot_strict),
	TEST_CASE(test_start_at_zero),
	TEST_CASE(test_loop_back_by_trap),
	TEST_CASE(test_loop_back_by_macroinstruction),
	TEST_CASE(test_loop_back_on_gang),
	TEST_CASE(test_cmis_write_chip_slice),
	TEST_CASE(test_reset_2901_clears_argument_mask),
};

int
main(void)
{
	return (test_main("seq_recovered", cases, CM2_NITEMS(cases)));
}

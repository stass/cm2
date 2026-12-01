/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The configuration model: the keys, the values each accepts, and the
 * rules a configuration must meet to describe a machine that existed,
 * and the canonical text and hash that name a configuration. Each rule
 * cites the source it rests on.
 */

#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include <cm2/config.h>
#include <cm2/febi.h>
#include <cm2/sha256.h>

#include "core/config_keys.h"
#include "core/internal.h"
#include "core/machine_sizes.h"

/*
 * Each unit's register block is 64 KB of VME A24 space, at a base whose
 * bits A23-A16 the board's DIP switches set; unit u answers 65,536 x u
 * above unit 0 [ARC611 sys/cmreg.h, sys/cm.config.sun4; manual 10.2].
 * A24 space is the 2^24 bytes that 24 address lines reach, the width
 * the A24 address modifiers select [VMEC1 2.2.2, Table 2-3].
 */
#define FEBI_BLOCK_BYTES	65536
#define VME_A24_BYTES		16777216

/*
 * The address modifier the FEBI decodes, 0x3D (A24 supervisor data).
 * That it answers this one and no other is inference febi-vme-am: the
 * driver's mappings and the runs establish the cycles it is used with,
 * not every modifier the board decodes [research survey 10].
 */
#define FEBI_VME_AM		61

static const cm2_config_value_t model_values[] = {
	{ "cm-2", CM2_MODEL_CM2, true },
	/* Real variants with sizes, clocks and microcode cm2 does not model. */
	{ "cm-2a", CM2_MODEL_CM2A, false },
	{ "cm-200", CM2_MODEL_CM200, false },
};

/*
 * The processor chips' kinds, which the 1991 software tells apart by
 * their status-register serial numbers [ARC61 tape 2, cm-optional
 * defs/beta/f6101/router-memory.lisp; manual section 21]; the Beta's is 1
 * [BETA p. 16]. Every chip has the one kind; a mixed population is a
 * reserved form and is refused.
 */
static const cm2_config_value_t chip_values[] = {
	{ "beta", CM2_CHIP_BETA, true },
	{ "boxer", CM2_CHIP_BOXER, true },
	{ "stud", CM2_CHIP_STUD, true },
};

/*
 * Chip versions as cold boot records them [ARC611 coldboot-paris]. There
 * is no "none": every node has a SPRINT chip, with or without an FPU
 * [CMIS pp. 7, 9].
 */
static const cm2_config_value_t sprint_values[] = {
	{ "version-1", CM2_SPRINT_VERSION_1, true },
	{ "version-2", CM2_SPRINT_VERSION_2, true },
};

/* No FPU, a WTL3132 or a WTL3164 in every node [CMIS p. 9]. */
static const cm2_config_value_t fpu_values[] = {
	{ "none", CM2_FPU_NONE, true },
	{ "wtl3132", CM2_FPU_WTL3132, true },
	{ "wtl3164", CM2_FPU_WTL3164, true },
};

/*
 * The I/O system: none, or one framebuffer at backplane B, 1 to 8, with
 * I/O board number I, 1 to 3, written framebuffer:B:I [manual 16.6]. An
 * I/O board number of 0 is no value: TMC's libraries take the all-zero
 * select for no board, and the Lisp library refuses a board number that
 * is not positive (research survey 58, finding 19; 67, finding 11). A
 * comma-separated list, the form reserved for several boards, is no
 * value either. Each value stands for its io_code().
 */
#define IO_CODE_NONE		0u
#define IO_CODE(b, i)		(CM2_IO_BOARD_IDS * ((b) - 1u) + (i))
#define IO_CODE_INVALID		UINT32_MAX
#define IO_FRAMEBUFFER(b)						\
	{ "framebuffer:" #b ":1", IO_CODE(b, 1u), true },		\
	{ "framebuffer:" #b ":2", IO_CODE(b, 2u), true },		\
	{ "framebuffer:" #b ":3", IO_CODE(b, 3u), true }

static const cm2_config_value_t io_values[] = {
	{ "none", IO_CODE_NONE, true },
	IO_FRAMEBUFFER(1), IO_FRAMEBUFFER(2), IO_FRAMEBUFFER(3),
	IO_FRAMEBUFFER(4), IO_FRAMEBUFFER(5), IO_FRAMEBUFFER(6),
	IO_FRAMEBUFFER(7), IO_FRAMEBUFFER(8),
};

_Static_assert(CM2_IO_BOARD_IDS == 3 && CM2_IO_BACKPLANES == 8,
    "io_values[] names every backplane and board number");

/* The microcontroller the surviving assembler describes [rev-4-uwdefs]. */
static const cm2_config_value_t microcontroller_values[] = {
	{ "rev-4", CM2_MICROCONTROLLER_REV_4, true },
};

/*
 * The rev 3 Nexus is the one whose registers the model implements
 * (manual 3.3). Two other boards are recognized and refused, because
 * their refresh and their register 3 differ from rev 3's, or are not
 * known well enough to model. A rev 2 board doubles the refresh overhead
 * [IMP p. 19], and a comment in TMC's Nexus diagnostic calls a read of
 * the board's register 3 destructive without saying what the read
 * destroys. A single-channel Nexus has a register 3 whose layout is not
 * recovered. [ARC61 tape 2, cm-optional
 * hardware/nexus/diagnostics/f6100/test-rev-3-nexus.lisp,
 * determine-nexus-type; test-s-c-nexus.lisp; manual 21; research survey
 * 16, findings 18, 27.]
 */
static const cm2_config_value_t nexus_values[] = {
	{ "rev-3", CM2_NEXUS_REV_3, true },
	{ "rev-2", CM2_NEXUS_REV_2, false },
	{ "single-channel", CM2_NEXUS_SINGLE_CHANNEL, false },
};

/* The Sun VME FEBI [ARC611 sys/cmreg.h]. */
static const cm2_config_value_t febi_values[] = {
	{ "sun-vme-rev-2", CM2_FEBI_SUN_VME_REV_2, true },
};

/*
 * Every key in the order a configuration file lists them: its name and
 * the values a named key lists.
 */
static const cm2_config_key_spec_t key_specs[CM2_CONFIG_KEY_COUNT] = {
	[CM2_CONFIG_KEY_MODEL] = { "model", model_values,
	    CM2_NITEMS(model_values) },
	[CM2_CONFIG_KEY_CLOCK_HZ] = { "clock-hz", NULL, 0 },
	[CM2_CONFIG_KEY_PROCESSORS] = { "processors", NULL, 0 },
	[CM2_CONFIG_KEY_SEQUENCERS] = { "sequencers", NULL, 0 },
	[CM2_CONFIG_KEY_MEMORY_BITS] = { "memory-bits", NULL, 0 },
	[CM2_CONFIG_KEY_CHIP] = { "chip", chip_values,
	    CM2_NITEMS(chip_values) },
	[CM2_CONFIG_KEY_SPRINT] = { "sprint", sprint_values,
	    CM2_NITEMS(sprint_values) },
	[CM2_CONFIG_KEY_FPU] = { "fpu", fpu_values, CM2_NITEMS(fpu_values) },
	[CM2_CONFIG_KEY_IO] = { "io", io_values, CM2_NITEMS(io_values) },
	[CM2_CONFIG_KEY_MICROCONTROLLER] = { "microcontroller",
	    microcontroller_values, CM2_NITEMS(microcontroller_values) },
	[CM2_CONFIG_KEY_NEXUS] = { "nexus", nexus_values,
	    CM2_NITEMS(nexus_values) },
	[CM2_CONFIG_KEY_FEBI] = { "febi", febi_values,
	    CM2_NITEMS(febi_values) },
	[CM2_CONFIG_KEY_FEBI_UNITS] = { "febi-units", NULL, 0 },
	[CM2_CONFIG_KEY_FEBI_VME_BASE] = { "febi-vme-base", NULL, 0 },
	[CM2_CONFIG_KEY_FEBI_VME_AM] = { "febi-vme-am", NULL, 0 },
};

/* A space-separated list of the accepted values, for a diagnostic. */
typedef struct choice_list {
	char	text[128];
	size_t	used;		/* bytes in text, not counting the NUL */
} choice_list_t;

static void		canonical_line_add(char text[CM2_CONFIG_TEXT_MAX],
			    size_t *used, const char *name, const char *value);
static void		choice_list_add(choice_list_t *list,
			    const char *format, ...) CM2_PRINTFLIKE(2, 3);
static cm2_status_t	check_clock(const cm2_config_t *config,
			    cm2_error_t *error);
static cm2_status_t	check_febi_units(const cm2_config_t *config,
			    cm2_error_t *error);
static cm2_status_t	check_febi_vme_am(const cm2_config_t *config,
			    cm2_error_t *error);
static cm2_status_t	check_febi_vme_base(const cm2_config_t *config,
			    cm2_error_t *error);
static cm2_status_t	check_febi_vme_placement(const cm2_config_t *config,
			    cm2_error_t *error);
static cm2_status_t	check_io_backplane(const cm2_config_t *config,
			    cm2_error_t *error);
static void		check_key(cm2_config_key_t key);
static cm2_status_t	check_memory_size(const cm2_config_t *config,
			    cm2_error_t *error);
static cm2_status_t	check_named_value(const cm2_config_t *config,
			    cm2_config_key_t key, cm2_error_t *error);
static cm2_status_t	check_partition(const cm2_config_t *config,
			    cm2_error_t *error);
static uint32_t		io_code(const cm2_io_config_t *io);
static cm2_io_config_t	io_of_code(uint32_t code);

_Static_assert(CM2_CONFIG_KEY_COUNT < 32,
    "cm2_config_key_set_t has one bit per key");

/*
 * The cross-field rules, checked in this order after every named value is
 * known to be a supported one. Each entry lists the keys its rule relates;
 * a failed rule's diagnostic names the lines that set them.
 */
static const cm2_config_rule_t cross_field_rules[] = {
	{
		.name = "clock",
		.keys = CM2_CONFIG_KEY_BIT(CM2_CONFIG_KEY_MODEL) |
		    CM2_CONFIG_KEY_BIT(CM2_CONFIG_KEY_CLOCK_HZ),
		.check = check_clock,
	},
	{
		.name = "partition",
		.keys = CM2_CONFIG_KEY_BIT(CM2_CONFIG_KEY_PROCESSORS) |
		    CM2_CONFIG_KEY_BIT(CM2_CONFIG_KEY_SEQUENCERS),
		.check = check_partition,
	},
	{
		.name = "I/O backplane",
		.keys = CM2_CONFIG_KEY_BIT(CM2_CONFIG_KEY_IO) |
		    CM2_CONFIG_KEY_BIT(CM2_CONFIG_KEY_PROCESSORS) |
		    CM2_CONFIG_KEY_BIT(CM2_CONFIG_KEY_SEQUENCERS),
		.check = check_io_backplane,
	},
	{
		.name = "memory size",
		.keys = CM2_CONFIG_KEY_BIT(CM2_CONFIG_KEY_MEMORY_BITS),
		.check = check_memory_size,
	},
	{
		.name = "FEBI units",
		.keys = CM2_CONFIG_KEY_BIT(CM2_CONFIG_KEY_FEBI_UNITS),
		.check = check_febi_units,
	},
	{
		.name = "VME base",
		.keys = CM2_CONFIG_KEY_BIT(CM2_CONFIG_KEY_FEBI_VME_BASE),
		.check = check_febi_vme_base,
	},
	{
		.name = "VME placement",
		.keys = CM2_CONFIG_KEY_BIT(CM2_CONFIG_KEY_FEBI_UNITS) |
		    CM2_CONFIG_KEY_BIT(CM2_CONFIG_KEY_FEBI_VME_BASE),
		.check = check_febi_vme_placement,
	},
	{
		.name = "VME address modifier",
		.keys = CM2_CONFIG_KEY_BIT(CM2_CONFIG_KEY_FEBI_VME_AM),
		.check = check_febi_vme_am,
	},
};

const cm2_config_key_spec_t *
cm2_config_key_spec(cm2_config_key_t key)
{
	check_key(key);
	return (&key_specs[key]);
}

const cm2_config_value_t *
cm2_config_value_by_name(const cm2_config_key_spec_t *spec, const char *name,
    size_t name_length)
{
	for (size_t i = 0; i < spec->value_count; i++) {
		const cm2_config_value_t *candidate = &spec->values[i];

		if (strlen(candidate->name) == name_length &&
		    memcmp(candidate->name, name, name_length) == 0)
			return (candidate);
	}
	return (NULL);
}

uint32_t
cm2_config_get(const cm2_config_t *config, cm2_config_key_t key)
{
	check_key(key);
	switch (key) {
	case CM2_CONFIG_KEY_MODEL:
		return ((uint32_t)config->model);
	case CM2_CONFIG_KEY_CLOCK_HZ:
		return (config->clock_hz);
	case CM2_CONFIG_KEY_PROCESSORS:
		return (config->processors);
	case CM2_CONFIG_KEY_SEQUENCERS:
		return (config->sequencers);
	case CM2_CONFIG_KEY_MEMORY_BITS:
		return (config->memory_bits);
	case CM2_CONFIG_KEY_CHIP:
		return ((uint32_t)config->chip);
	case CM2_CONFIG_KEY_SPRINT:
		return ((uint32_t)config->sprint);
	case CM2_CONFIG_KEY_FPU:
		return ((uint32_t)config->fpu);
	case CM2_CONFIG_KEY_IO:
		return (io_code(&config->io));
	case CM2_CONFIG_KEY_MICROCONTROLLER:
		return ((uint32_t)config->microcontroller);
	case CM2_CONFIG_KEY_NEXUS:
		return ((uint32_t)config->nexus);
	case CM2_CONFIG_KEY_FEBI:
		return ((uint32_t)config->febi);
	case CM2_CONFIG_KEY_FEBI_UNITS:
		return (config->febi_units);
	case CM2_CONFIG_KEY_FEBI_VME_BASE:
		return (config->febi_vme_base);
	case CM2_CONFIG_KEY_FEBI_VME_AM:
		return (config->febi_vme_am);
	case CM2_CONFIG_KEY_COUNT:
		break;
	}
	cm2_fatal("configuration key %d has no field", (int)key);
}

void
cm2_config_set(cm2_config_t *config, cm2_config_key_t key, uint32_t value)
{
	check_key(key);
	switch (key) {
	case CM2_CONFIG_KEY_MODEL:
		config->model = (cm2_model_t)value;
		return;
	case CM2_CONFIG_KEY_CLOCK_HZ:
		config->clock_hz = value;
		return;
	case CM2_CONFIG_KEY_PROCESSORS:
		config->processors = value;
		return;
	case CM2_CONFIG_KEY_SEQUENCERS:
		config->sequencers = value;
		return;
	case CM2_CONFIG_KEY_MEMORY_BITS:
		config->memory_bits = value;
		return;
	case CM2_CONFIG_KEY_CHIP:
		config->chip = (cm2_chip_kind_t)value;
		return;
	case CM2_CONFIG_KEY_SPRINT:
		config->sprint = (cm2_sprint_t)value;
		return;
	case CM2_CONFIG_KEY_FPU:
		config->fpu = (cm2_fpu_t)value;
		return;
	case CM2_CONFIG_KEY_IO:
		config->io = io_of_code(value);
		return;
	case CM2_CONFIG_KEY_MICROCONTROLLER:
		config->microcontroller = (cm2_microcontroller_t)value;
		return;
	case CM2_CONFIG_KEY_NEXUS:
		config->nexus = (cm2_nexus_t)value;
		return;
	case CM2_CONFIG_KEY_FEBI:
		config->febi = (cm2_febi_t)value;
		return;
	case CM2_CONFIG_KEY_FEBI_UNITS:
		config->febi_units = value;
		return;
	case CM2_CONFIG_KEY_FEBI_VME_BASE:
		config->febi_vme_base = value;
		return;
	case CM2_CONFIG_KEY_FEBI_VME_AM:
		config->febi_vme_am = value;
		return;
	case CM2_CONFIG_KEY_COUNT:
		break;
	}
	cm2_fatal("configuration key %d has no field", (int)key);
}

const cm2_config_value_t *
cm2_config_value_by_number(const cm2_config_key_spec_t *spec, uint32_t value)
{
	for (size_t i = 0; i < spec->value_count; i++) {
		if (spec->values[i].value == value)
			return (&spec->values[i]);
	}
	return (NULL);
}

const char *
cm2_config_value_name(const cm2_config_t *config, cm2_config_key_t key)
{
	const cm2_config_value_t *value;

	value = cm2_config_value_by_number(cm2_config_key_spec(key),
	    cm2_config_get(config, key));
	return (value != NULL ? value->name : NULL);
}

cm2_status_t
cm2_config_validate(const cm2_config_t *config, cm2_error_t *error)
{
	cm2_config_key_set_t failed;

	return (cm2_config_check(config, &failed, error));
}

/*
 * The one place that decides which keys a failure names: the key being
 * checked for a value check, the table entry's keys for a rule. The
 * checks themselves have no say.
 */
cm2_status_t
cm2_config_check(const cm2_config_t *config, cm2_config_key_set_t *failed,
    cm2_error_t *error)
{
	cm2_status_t status;

	/*
	 * Each key's own value first: the cross-field rules are written for
	 * the supported variants only, so they may assume one.
	 */
	for (int key = 0; key < CM2_CONFIG_KEY_COUNT; key++) {
		status = check_named_value(config, (cm2_config_key_t)key,
		    error);
		if (status != CM2_OK) {
			*failed = CM2_CONFIG_KEY_BIT(key);
			return (status);
		}
	}

	for (size_t i = 0; i < CM2_NITEMS(cross_field_rules); i++) {
		status = cross_field_rules[i].check(config, error);
		if (status != CM2_OK) {
			*failed = cross_field_rules[i].keys;
			return (status);
		}
	}

	*failed = 0;
	return (CM2_OK);
}

size_t
cm2_config_rule_count(void)
{
	return (CM2_NITEMS(cross_field_rules));
}

const cm2_config_rule_t *
cm2_config_rule_at(size_t index)
{
	if (index >= CM2_NITEMS(cross_field_rules))
		cm2_fatal("configuration rule %zu out of range", index);
	return (&cross_field_rules[index]);
}

/*
 * The canonical text walks the key table and reads every value through
 * cm2_config_get(), so a key added to the table enters the text with no
 * edit here. Validation comes first: it proves that every named key holds
 * one of its listed values, which is what lets each be written by name.
 */
cm2_status_t
cm2_config_format(const cm2_config_t *config, char text[CM2_CONFIG_TEXT_MAX],
    size_t *length, cm2_error_t *error)
{
	const cm2_config_value_t *named;
	char number[sizeof("4294967295")];
	cm2_status_t status;
	uint32_t value;
	size_t used;

	text[0] = '\0';
	if (length != NULL)
		*length = 0;
	status = cm2_config_validate(config, error);
	if (status != CM2_OK)
		return (status);

	used = 0;
	for (int key = 0; key < CM2_CONFIG_KEY_COUNT; key++) {
		const cm2_config_key_spec_t *spec = &key_specs[key];

		value = cm2_config_get(config, (cm2_config_key_t)key);
		if (spec->values == NULL) {
			(void)snprintf(number, sizeof(number), "%" PRIu32,
			    value);
			canonical_line_add(text, &used, spec->name, number);
			continue;
		}
		named = cm2_config_value_by_number(spec, value);
		canonical_line_add(text, &used, spec->name, named->name);
	}

	if (length != NULL)
		*length = used;
	return (CM2_OK);
}

cm2_status_t
cm2_config_hash(const cm2_config_t *config, cm2_fastpath_set_t fastpaths,
    cm2_sha256_digest_t *digest, cm2_error_t *error)
{
	char text[CM2_CONFIG_TEXT_MAX];
	cm2_status_t status;
	size_t length;

	bzero(digest, sizeof(*digest));
	status = cm2_config_format(config, text, &length, error);
	if (status != CM2_OK)
		return (status);
	cm2_sha256(text, length, fastpaths, digest);
	return (CM2_OK);
}

/*
 * Normalizing would accept a text that a person edited (a comment, two
 * lines swapped, a trailing blank) and leave the hash naming bytes the
 * file does not hold, so only the canonical bytes themselves pass.
 */
cm2_status_t
cm2_config_from_carried(const uint8_t text[CM2_CONFIG_TEXT_MAX],
    const uint8_t sha256[CM2_SHA256_DIGEST_SIZE], cm2_config_t *config,
    cm2_error_t *error)
{
	char rendered[CM2_CONFIG_TEXT_MAX];
	cm2_sha256_digest_t digest;
	size_t length, rendered_length;
	cm2_error_t why;

	length = 0;
	while (length < CM2_CONFIG_TEXT_MAX && text[length] != 0)
		length++;
	if (length == 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the configuration text is empty"));
	if (length == CM2_CONFIG_TEXT_MAX)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the configuration text fills its %d-byte field, leaving "
		    "no NUL", CM2_CONFIG_TEXT_MAX));
	for (size_t i = length; i < CM2_CONFIG_TEXT_MAX; i++) {
		if (text[i] != 0)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "a nonzero byte follows the configuration text's "
			    "NUL"));
	}

	cm2_error_clear(&why);
	if (cm2_config_parse((const char *)text, length, config, &why) !=
	    CM2_OK)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the configuration text does not parse: %s", why.message));
	if (cm2_config_format(config, rendered, &rendered_length, &why) !=
	    CM2_OK)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the configuration text has no canonical form: %s",
		    why.message));
	if (rendered_length != length || bcmp(rendered, text, length) != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the configuration text is not canonical: it renders to "
		    "other bytes"));

	cm2_sha256(text, length, cm2_fastpath_set_default(), &digest);
	if (bcmp(digest.bytes, sha256, sizeof(digest.bytes)) != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the configuration hash is not the SHA-256 of the "
		    "configuration text"));
	return (CM2_OK);
}

uint64_t
cm2_config_array_memory_bytes(const cm2_config_t *config)
{
	return ((uint64_t)config->processors * config->memory_bits / 8);
}

const char *
cm2_model_display_name(cm2_model_t model)
{
	switch (model) {
	case CM2_MODEL_CM2:
		return ("CM-2");
	case CM2_MODEL_CM2A:
		return ("CM-2a");
	case CM2_MODEL_CM200:
		return ("CM-200");
	}
	cm2_fatal("model %d has no display name", (int)model);
}

/*
 * A named key holds one of its values, and a supported one. Keys that
 * take a number have no value check.
 */
static cm2_status_t
check_named_value(const cm2_config_t *config, cm2_config_key_t key,
    cm2_error_t *error)
{
	const cm2_config_key_spec_t *spec = &key_specs[key];
	const cm2_config_value_t *value;
	uint32_t number;

	if (spec->values == NULL)
		return (CM2_OK);
	number = cm2_config_get(config, key);
	value = cm2_config_value_by_number(spec, number);
	if (value == NULL)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "%s: %u is not a defined value", spec->name, number));
	if (!value->supported)
		return (cm2_error_set(error, CM2_ERR_UNSUPPORTED,
		    "%s %s is not supported by cm2", spec->name, value->name));
	return (CM2_OK);
}

/* The only supported model is the CM-2, which ran at one clock. */
static cm2_status_t
check_clock(const cm2_config_t *config, cm2_error_t *error)
{
	if (config->clock_hz == CM2_CLOCK_HZ)
		return (CM2_OK);
	return (cm2_error_set(error, CM2_ERR_INVALID,
	    "clock-hz %u is not the %s clock of %u Hz", config->clock_hz,
	    cm2_model_display_name(config->model), CM2_CLOCK_HZ));
}

static cm2_status_t
check_partition(const cm2_config_t *config, cm2_error_t *error)
{
	choice_list_t choices = { .used = 0 };

	if (cm2_partition_valid(config->processors, config->sequencers))
		return (CM2_OK);
	for (size_t i = 0; i < CM2_NITEMS(cm2_partitions); i++)
		choice_list_add(&choices, "%u/%u",
		    cm2_partitions[i].processors,
		    cm2_partitions[i].sequencers);
	return (cm2_error_set(error, CM2_ERR_INVALID,
	    "processors %u with sequencers %u is not a %s partition; "
	    "processors/sequencers must be one of %s", config->processors,
	    config->sequencers, cm2_model_display_name(config->model),
	    choices.text));
}

/*
 * A framebuffer sits in a backplane the machine has: section
 * (B - 1) / 2 exists, and B is odd or that section holds 16,384
 * processors, two backplanes, which agrees with the backplane masks
 * TMC's library expects for each machine size [superword-io.lisp,
 * FIND-HARDWARE-DESCRIPTION]. Runs after the partition rule, so the
 * sections are whole backplanes.
 */
static cm2_status_t
check_io_backplane(const cm2_config_t *config, cm2_error_t *error)
{
	choice_list_t choices = { .used = 0 };
	uint32_t backplanes = 0;

	if (!config->io.framebuffer ||
	    cm2_backplane_present(config->processors, config->sequencers,
	    config->io.backplane))
		return (CM2_OK);
	for (uint32_t b = 1; b <= CM2_IO_BACKPLANES; b++) {
		if (!cm2_backplane_present(config->processors,
		    config->sequencers, b))
			continue;
		choice_list_add(&choices, "%u", b);
		backplanes++;
	}
	return (cm2_error_set(error, CM2_ERR_INVALID,
	    "io: backplane %u is not in a machine of %u processors and %u "
	    "sequencer%s; it has backplane%s %s", config->io.backplane,
	    config->processors, config->sequencers,
	    config->sequencers == 1 ? "" : "s", backplanes == 1 ? "" : "s",
	    choices.text));
}

/*
 * The io key's value as its code in io_values[]: 0 for no board,
 * IO_CODE(B, I) for a board, and IO_CODE_INVALID, which no value has, for
 * a structure no value describes, so validation refuses it.
 */
static uint32_t
io_code(const cm2_io_config_t *io)
{
	if (!io->framebuffer)
		return (io->backplane == 0 && io->board_id == 0 ?
		    IO_CODE_NONE : IO_CODE_INVALID);
	if (io->backplane < 1 || io->backplane > CM2_IO_BACKPLANES ||
	    io->board_id < 1 || io->board_id > CM2_IO_BOARD_IDS)
		return (IO_CODE_INVALID);
	return (IO_CODE(io->backplane, io->board_id));
}

/*
 * The structure an io code stands for. A code no value has gives a
 * board at backplane 0, which io_code() maps back to IO_CODE_INVALID.
 */
static cm2_io_config_t
io_of_code(uint32_t code)
{
	cm2_io_config_t io = { .framebuffer = false, .backplane = 0,
	    .board_id = 0 };

	if (code == IO_CODE_NONE)
		return (io);
	io.framebuffer = true;
	if (code > IO_CODE(CM2_IO_BACKPLANES, CM2_IO_BOARD_IDS))
		return (io);
	io.backplane = (uint8_t)((code - 1) / CM2_IO_BOARD_IDS + 1);
	io.board_id = (uint8_t)((code - 1) % CM2_IO_BOARD_IDS + 1);
	return (io);
}

/* A memory size that was built. */
static cm2_status_t
check_memory_size(const cm2_config_t *config, cm2_error_t *error)
{
	choice_list_t choices = { .used = 0 };

	if (cm2_memory_bits_valid(config->memory_bits))
		return (CM2_OK);
	for (size_t i = 0; i < CM2_NITEMS(cm2_memory_bits_built); i++)
		choice_list_add(&choices, "%u", cm2_memory_bits_built[i]);
	return (cm2_error_set(error, CM2_ERR_INVALID,
	    "memory-bits %u is not a memory size that was built; "
	    "it must be one of %s", config->memory_bits, choices.text));
}

static cm2_status_t
check_febi_units(const cm2_config_t *config, cm2_error_t *error)
{
	if (config->febi_units >= 1 && config->febi_units <= CM2_FEBI_UNITS_MAX)
		return (CM2_OK);
	return (cm2_error_set(error, CM2_ERR_INVALID,
	    "febi-units %u is not from 1 to %u, the units the driver defines",
	    config->febi_units, CM2_FEBI_UNITS_MAX));
}

/* The base switches set address bits 23 to 16, so the low 16 are zero. */
static cm2_status_t
check_febi_vme_base(const cm2_config_t *config, cm2_error_t *error)
{
	if (config->febi_vme_base % FEBI_BLOCK_BYTES == 0)
		return (CM2_OK);
	return (cm2_error_set(error, CM2_ERR_INVALID,
	    "febi-vme-base %u is not a multiple of %u",
	    config->febi_vme_base, FEBI_BLOCK_BYTES));
}

/*
 * Every unit's block lies inside A24 space: unit u's block ends at
 * base + 65,536 x (u + 1), so the base may be at most the space's size
 * less all the blocks. The bound is computed in signed 64 bits, never
 * by adding to the base, so no value of either key can wrap it.
 */
static cm2_status_t
check_febi_vme_placement(const cm2_config_t *config, cm2_error_t *error)
{
	int64_t highest_base;

	highest_base = VME_A24_BYTES -
	    (int64_t)FEBI_BLOCK_BYTES * config->febi_units;
	if ((int64_t)config->febi_vme_base <= highest_base)
		return (CM2_OK);
	return (cm2_error_set(error, CM2_ERR_INVALID,
	    "febi-vme-base %u with febi-units %u does not fit in VME A24 "
	    "space: the base must be at most %" PRId64,
	    config->febi_vme_base, config->febi_units, highest_base));
}

static cm2_status_t
check_febi_vme_am(const cm2_config_t *config, cm2_error_t *error)
{
	if (config->febi_vme_am == FEBI_VME_AM)
		return (CM2_OK);
	return (cm2_error_set(error, CM2_ERR_INVALID,
	    "febi-vme-am %u is not %u (0x%02X, A24 supervisor data), the "
	    "address modifier the FEBI decodes", config->febi_vme_am,
	    FEBI_VME_AM, FEBI_VME_AM));
}

/*
 * Add one "name value" line to the canonical text. The longest text is
 * fixed by the key table, and CM2_CONFIG_TEXT_MAX holds it (a test checks
 * the bound against the table), so a line that does not fit is a cm2
 * bug, not an input error.
 */
static void
canonical_line_add(char text[CM2_CONFIG_TEXT_MAX], size_t *used,
    const char *name, const char *value)
{
	size_t room = CM2_CONFIG_TEXT_MAX - *used;
	int written;

	written = snprintf(text + *used, room, "%s %s\n", name, value);
	if (written < 0 || (size_t)written >= room)
		cm2_fatal("canonical configuration text does not fit its "
		    "buffer");
	*used += (size_t)written;
}

/*
 * Add one choice, after a space unless it is the first. The lists are
 * built from the fixed tables above, so one that does not fit is a cm2
 * bug, not an input error.
 */
static void
choice_list_add(choice_list_t *list, const char *format, ...)
{
	va_list arguments;
	size_t room;
	int written;

	if (list->used > 0) {
		if (list->used + 1 >= sizeof(list->text))
			cm2_fatal("choice list does not fit its buffer");
		list->text[list->used++] = ' ';
	}
	room = sizeof(list->text) - list->used;
	va_start(arguments, format);
	written = vsnprintf(list->text + list->used, room, format, arguments);
	va_end(arguments);
	if (written < 0 || (size_t)written >= room)
		cm2_fatal("choice list does not fit its buffer");
	list->used += (size_t)written;
}

/* Key identifiers come from cm2 code, never from input. */
static void
check_key(cm2_config_key_t key)
{
	if ((int)key < 0 || key >= CM2_CONFIG_KEY_COUNT)
		cm2_fatal("configuration key %d out of range", (int)key);
}

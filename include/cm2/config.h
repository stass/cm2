/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Machine configurations.
 *
 * A configuration names the machine cm2 models: the model, its clock, the
 * size of the partition, the memory per processor, and the revision or
 * population of every part that differs between machines. It is read from
 * a text file of "key value" lines, described at cm2_config_parse(), or
 * from "key=value" settings, one per key, which cm2_config_parse_settings()
 * reads through the same table and rules.
 *
 * A configuration describes the CM-2 and its FEBI boards and nothing
 * about the front end that drives them. A parsed configuration has every
 * key set and has passed the cross-field checks of cm2_config_validate();
 * there are no defaults, so a configuration always names its machine
 * explicitly.
 */

#ifndef CM2_CONFIG_H
#define CM2_CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/cdefs.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/sha256.h>

CM2_BEGIN_DECLS

typedef enum cm2_model {
	CM2_MODEL_CM2,
	CM2_MODEL_CM2A,
	CM2_MODEL_CM200
} cm2_model_t;

/*
 * The processor chips' kind, which the 1991 software tells apart by the
 * serial-number field of the chip's status register: Beta 1, Boxer 2,
 * Stud 4. The kinds differ in their router's buffer counts, so the kind is
 * visible to the guest and a configuration must name it.
 */
typedef enum cm2_chip_kind {
	CM2_CHIP_BETA,
	CM2_CHIP_BOXER,
	CM2_CHIP_STUD
} cm2_chip_kind_t;

/*
 * The SPRINT chips' version, as cold boot records it. Every node has a
 * SPRINT chip, with or without an FPU [CMIS pp. 7, 9], so there is no
 * value for a machine without one.
 */
typedef enum cm2_sprint {
	CM2_SPRINT_VERSION_1,	/* transposers A, B and C */
	CM2_SPRINT_VERSION_2	/* transposers A to D */
} cm2_sprint_t;

/* The FPU population; every node has the same type. */
typedef enum cm2_fpu {
	CM2_FPU_NONE,
	CM2_FPU_WTL3132,
	CM2_FPU_WTL3164
} cm2_fpu_t;

/*
 * The machine's I/O system, from the configuration's io key: no board,
 * or one framebuffer in backplane 1 to 8 (TMC's cabinet numbering, the
 * sequencers in the odd backplanes) with I/O board number 1 to 3. The
 * key's values are none and framebuffer:B:I.
 */
typedef struct cm2_io_config {
	bool		framebuffer;	/* one board is installed */
	uint8_t		backplane;	/* 1..8 when framebuffer, else 0 */
	uint8_t		board_id;	/* 1..3 when framebuffer, else 0 */
} cm2_io_config_t;

/* The backplanes and I/O board numbers a framebuffer may have. */
#define CM2_IO_BACKPLANES	8
#define CM2_IO_BOARD_IDS	3

typedef enum cm2_microcontroller {
	CM2_MICROCONTROLLER_REV_4
} cm2_microcontroller_t;

/*
 * The Nexus board's revision. Rev 3 is the one whose registers cm2
 * models; rev 2 and the single-channel Nexus are recognized and refused.
 * Rev 3 comes first, as the CM-2 does in cm2_model_t, so a zeroed
 * configuration names a supported board.
 */
typedef enum cm2_nexus {
	CM2_NEXUS_REV_3,
	CM2_NEXUS_REV_2,
	CM2_NEXUS_SINGLE_CHANNEL
} cm2_nexus_t;

typedef enum cm2_febi {
	CM2_FEBI_SUN_VME_REV_2
} cm2_febi_t;

typedef struct cm2_config {
	uint32_t		clock_hz;
	uint32_t		processors;
	uint32_t		sequencers;
	uint32_t		memory_bits;	/* per processor */
	cm2_model_t		model;
	cm2_chip_kind_t		chip;		/* every chip's kind */
	cm2_sprint_t		sprint;
	cm2_fpu_t		fpu;
	cm2_io_config_t		io;
	cm2_microcontroller_t	microcontroller;
	cm2_nexus_t		nexus;
	cm2_febi_t		febi;
	uint32_t		febi_units;	/* FEBI boards, 1 to 4 */
	uint32_t		febi_vme_base;	/* unit 0's VME A24 address */
	uint32_t		febi_vme_am;	/* VME address modifier */
} cm2_config_t;

/* Largest configuration file accepted, in bytes. */
#define CM2_CONFIG_MAX_BYTES	65536
/* Longest line accepted, in bytes, not counting the newline. */
#define CM2_CONFIG_MAX_LINE	256

/*
 * Parse a configuration from length bytes of text.
 *
 * The text is printable ASCII lines separated by newlines (tabs allowed;
 * no carriage returns). A '#' starts a comment that runs to the end of the
 * line. Every other non-blank line is exactly two tokens separated by
 * spaces or tabs: a key and its value. Every key must appear exactly once;
 * keys and values must be known, and the result must pass
 * cm2_config_validate(). Numbers are decimal without sign or leading
 * zeros.
 *
 * On failure, returns CM2_ERR_INVALID (malformed or inconsistent) or
 * CM2_ERR_UNSUPPORTED (a known value cm2 does not model), and *config is
 * unspecified. The message begins with the lines involved: the line of a
 * malformed or rejected entry, the lines that set the keys a cross-field
 * rule relates, or the last line when a key is missing.
 */
cm2_status_t	cm2_config_parse(const char *text, size_t length,
		    cm2_config_t *config, cm2_error_t *error);

/*
 * Parse a configuration from count settings, each "key=value" as one
 * -s flag gives it: the key before the first '=', the value after it.
 * Each entry goes through the rules cm2_config_parse() applies to a
 * line, then through the same check for missing keys and the same
 * cross-field rules, so equal settings give an equal configuration in
 * any order. A setting longer than CM2_CONFIG_MAX_LINE bytes, one
 * without '=', and an empty key or value, or one holding a blank, a
 * '#' or a byte outside printable ASCII, is malformed. Fails as
 * cm2_config_parse() does, the message naming the setting by its
 * position and key where a file's names a line.
 */
cm2_status_t	cm2_config_parse_settings(const char *const *settings,
		    size_t count, cm2_config_t *config, cm2_error_t *error);

/*
 * Read and parse a configuration file. A file that is not a regular file
 * or is longer than CM2_CONFIG_MAX_BYTES is rejected. The message does not
 * contain the path.
 */
cm2_status_t	cm2_config_load(const char *path, cm2_config_t *config,
		    cm2_error_t *error);

/*
 * Check that a configuration describes a machine that existed: every value
 * is one cm2 models, the clock is the model's, the processor and sequencer
 * counts form a partition the model offered, the memory size is one
 * that was built, and the FEBI units lie where the VME bus can reach
 * them. cm2_config_parse() calls it; callers that build a configuration in code
 * call it themselves.
 */
cm2_status_t	cm2_config_validate(const cm2_config_t *config,
		    cm2_error_t *error);

/*
 * Room for the longest canonical text and its terminating NUL: every key
 * with its longest name or a ten-digit number fits with room to spare.
 */
#define CM2_CONFIG_TEXT_MAX	1024

/*
 * Write the configuration's canonical text into text, NUL-terminated, and
 * its length without the NUL into *length, which may be NULL. For each
 * key, in the key table's fixed order (model first), the text has one
 * line: the key's name, one space, its value (decimal without leading
 * zeros, or the value's name) and a line feed. The text derives from the
 * parsed configuration alone, so a file's comments, blank lines, spacing
 * and line order leave no trace in it, and cm2_config_parse() reads it
 * back to the same configuration.
 *
 * A configuration that does not pass cm2_config_validate() has no
 * canonical text: the call fails as validation does, with text an empty
 * string.
 */
cm2_status_t	cm2_config_format(const cm2_config_t *config,
		    char text[CM2_CONFIG_TEXT_MAX], size_t *length,
		    cm2_error_t *error);

/*
 * The configuration hash: the SHA-256 of the canonical text, which
 * recordings, snapshots and the front panel name the machine by. The
 * fast-path set decides only how the digest is computed, never its value.
 * Fails as cm2_config_format() does, with *digest zeroed.
 */
cm2_status_t	cm2_config_hash(const cm2_config_t *config,
		    cm2_fastpath_set_t fastpaths, cm2_sha256_digest_t *digest,
		    cm2_error_t *error);

/*
 * Read a configuration that a file carries, as a recording's header and a
 * machine snapshot's identity do: text, a field of CM2_CONFIG_TEXT_MAX
 * bytes holding the canonical text, 1 to CM2_CONFIG_TEXT_MAX - 1 bytes,
 * then zero bytes to the field's end; and sha256, the text's hash. The
 * text is untrusted: it must parse, render back to the same bytes and
 * hash to sha256, so the hash always names the bytes the file holds.
 * Fails with CM2_ERR_INVALID naming the rule broken, the message without
 * the file's name, which the caller puts in front.
 */
cm2_status_t	cm2_config_from_carried(
		    const uint8_t text[CM2_CONFIG_TEXT_MAX],
		    const uint8_t sha256[CM2_SHA256_DIGEST_SIZE],
		    cm2_config_t *config, cm2_error_t *error);

/* Bytes of CM memory the configuration describes. */
uint64_t	cm2_config_array_memory_bytes(const cm2_config_t *config);

/* How a model is written in prose, such as "CM-2". */
const char	*cm2_model_display_name(cm2_model_t model);

CM2_END_DECLS

#endif /* CM2_CONFIG_H */

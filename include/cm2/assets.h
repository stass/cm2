/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Input files and their identity.
 *
 * cm2 identifies every input file by the SHA-256 of its contents. The
 * proprietary files cm2 loads itself (microcode images and their symbol
 * files) are looked up in the table of known files, which names the
 * machine variant, build and microcode version each one belongs to. cm2
 * loads them as a real CM-2 would, whatever they are. A file the table
 * does not hold is marked unknown, and anything that records its identity
 * records it as unknown; a known file may contradict the configuration
 * (cm2_input_check_config()) or its partner
 * (cm2_known_file_same_build()). Either draws a warning that names the
 * file, its hash and the contradiction, and the run goes on; the strict
 * switch turns the warning into a refusal. That decision is the caller's:
 * these functions report, and never refuse on their own. The table also
 * holds the firmware images the front end's QEMU may boot, with whether
 * each lacks the device-tree node the launcher must then add. Other inputs
 * (configurations, test programs, user programs) are not looked up; their
 * hash is recorded so a result can name what it ran.
 *
 * cm2_input_load() is the one way to read such a file: it reads the file
 * once, identifies those bytes, and hands the same bytes to the caller, so
 * what a loader parses is always what was identified.
 */

#ifndef CM2_ASSETS_H
#define CM2_ASSETS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/cdefs.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/sha256.h>

CM2_BEGIN_DECLS

typedef enum cm2_asset_kind {
	CM2_ASSET_CONTROL_STORE_IMAGE,	/* paris-ucode.cs */
	CM2_ASSET_SYMBOL_FILE,		/* paris-ucode.mis */
	CM2_ASSET_FIRMWARE		/* the front end's QEMU firmware */
} cm2_asset_kind_t;

/* What the table says of a microcode file: what it was built for. */
typedef struct cm2_known_microcode {
	uint32_t	version;	/* microcode version */
	cm2_model_t	model;		/* the machine it is built for */
} cm2_known_microcode_t;

/* What the table says of a firmware image for the front end's QEMU. */
typedef struct cm2_known_firmware {
	/*
	 * The firmware's device tree has no node for the SPARCserver
	 * 600MP's VME interface, which SunOS needs, so the launcher passes
	 * the NVRAM script that creates it.
	 */
	bool	lacks_vme_node;
} cm2_known_firmware_t;

/*
 * One file of the known-file table. The facts beyond the common ones
 * depend on the kind: microcode for control-store images and symbol
 * files, firmware for firmware (cm2_asset_kind_is_microcode()). Read only
 * the member the kind names.
 */
typedef struct cm2_known_file {
	const char		*sha256_hex;	/* lowercase hexadecimal */
	const char		*name;		/* file name in its release */
	const char		*release;	/* software release carrying it */
	const char		*origin;	/* where the recovered copy lies */
	uint64_t		 size;		/* bytes */
	cm2_asset_kind_t	 kind;
	union {
		cm2_known_microcode_t	microcode;
		cm2_known_firmware_t	firmware;
	};
} cm2_known_file_t;

/* What the caller expects an input file to be. */
typedef enum cm2_input_role {
	CM2_INPUT_ANY_KNOWN,		/* any file of the table */
	CM2_INPUT_CONTROL_STORE_IMAGE,	/* a known control-store image */
	CM2_INPUT_SYMBOL_FILE,		/* a known symbol file */
	CM2_INPUT_FIRMWARE,		/* a known firmware image */
	CM2_INPUT_RECORDED,		/* any file, identified by hash only */
	CM2_INPUT_ROLE_COUNT		/* not a role: the number of roles */
} cm2_input_role_t;

typedef struct cm2_input_request {
	cm2_input_role_t	role;
	size_t			max_bytes;	/* larger files are rejected */
	cm2_fastpath_set_t	fastpaths;
} cm2_input_request_t;

typedef struct cm2_input_identity {
	cm2_sha256_digest_t	 digest;
	size_t			 size;		/* bytes hashed */
	/* The table entry, or NULL for a recorded or unknown input. */
	const cm2_known_file_t	*known;
	/* Looked up in the table and not found: warn its user. */
	bool			 unknown;
} cm2_input_identity_t;

/* An input file read into memory, and the identity of those bytes. */
typedef struct cm2_input {
	uint8_t			*bytes;		/* identity.size bytes */
	cm2_input_identity_t	 identity;
} cm2_input_t;

/* The known-file table, in a fixed order. */
size_t			 cm2_known_file_count(void);
const cm2_known_file_t	*cm2_known_file_at(size_t index);

/* The table entry with this digest and size, or NULL. */
const cm2_known_file_t	*cm2_known_file_find(
			    const cm2_sha256_digest_t *digest, uint64_t size);

/*
 * The table entry whose SHA-256 is hex, 64 lowercase hexadecimal digits,
 * or NULL.
 */
const cm2_known_file_t	*cm2_known_file_by_hex(const char *hex);

/*
 * Read the regular file at path, of at most request->max_bytes bytes, hash
 * what was read, and identify it as request asks:
 *
 * - CM2_INPUT_RECORDED: always succeeds once the file is read; known is
 *   NULL and unknown false.
 * - Otherwise the file is looked up in the table. A file not in it
 *   succeeds with known NULL and unknown true; the caller warns with
 *   cm2_input_unknown_warning(), or refuses it under the strict switch. A
 *   known file of another kind than the role names fails with
 *   CM2_ERR_MISMATCH: a symbol file is no image, which no loader could
 *   parse, so this is not a contradiction of machine identity.
 *
 * On success input holds the bytes and their identity; release it with
 * cm2_input_free(). On failure input is left empty (bytes NULL), so
 * cm2_input_free() is still safe. A max_bytes of SIZE_MAX, which leaves no
 * room for the reader's end-of-file probe, fails with CM2_ERR_INVALID.
 * Reading fails as cm2_read_input() does: CM2_ERR_INVALID for a file that
 * is not regular, is too large or reports a size of 0 but has contents,
 * CM2_ERR_IO for a host failure or a file that changed size while being
 * read, CM2_ERR_NOMEM when memory runs out. The message does not contain
 * the path.
 */
cm2_status_t	cm2_input_load(const char *path,
		    const cm2_input_request_t *request, cm2_input_t *input,
		    cm2_error_t *error);

/* Release what cm2_input_load() read and leave input empty. */
void		cm2_input_free(cm2_input_t *input);

/*
 * For an unknown input, set *warning to the contradiction its user must
 * see, without the path: that the file is not a known one, its SHA-256,
 * and that results are not backed by the checked builds; return true. For
 * a known or recorded input return false and leave *warning alone. Every
 * tool prints this text, as a warning or under the strict switch as a
 * refusal, so all of them say the same thing.
 */
bool		cm2_input_unknown_warning(const cm2_input_identity_t *identity,
		    cm2_error_t *warning);

/*
 * Check that an identified input belongs to the configured machine: a
 * known microcode file must be built for the configured model. Firmware
 * runs in the front end, not in the CM, and recorded and unknown inputs
 * carry no variant; all of these pass. Fails with CM2_ERR_MISMATCH, whose
 * message names the contradiction; the caller warns with it, or refuses
 * the file under the strict switch.
 */
cm2_status_t	cm2_input_check_config(const cm2_input_identity_t *identity,
		    const cm2_config_t *config, cm2_error_t *error);

/*
 * Whether two known files belong to the same build: their entries name the
 * same release and origin. A known symbol file of another build than a
 * known image contradicts it: the caller warns, or refuses the pair under
 * the strict switch. When either file is unknown nothing names a build,
 * and only the unknown file's warning applies.
 */
bool		cm2_known_file_same_build(const cm2_known_file_t *a,
		    const cm2_known_file_t *b);

/* How a kind is written in prose, such as "control-store image". */
const char	*cm2_asset_kind_name(cm2_asset_kind_t kind);

/*
 * Whether a table entry of this kind holds microcode facts (its member
 * microcode) rather than firmware facts (its member firmware).
 */
bool		cm2_asset_kind_is_microcode(cm2_asset_kind_t kind);

/* Room for a known file's description, with its NUL. */
#define CM2_KNOWN_FILE_DESCRIPTION_MAX	128

/*
 * What a known file is, in the words every message uses: the machine,
 * name and kind of a microcode file ("CM-2 paris-ucode.cs control-store
 * image"), the name and kind of a firmware image ("openbios-sparc32
 * firmware image").
 */
void		cm2_known_file_describe(const cm2_known_file_t *known,
		    char text[CM2_KNOWN_FILE_DESCRIPTION_MAX]);

CM2_END_DECLS

#endif /* CM2_ASSETS_H */

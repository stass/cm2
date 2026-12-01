/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * cm2-assets: identify input files by their SHA-256.
 *
 * Each file is read (up to MAX_INPUT_BYTES), hashed and, unless it is of
 * type "other", looked up in the table of known files. A known microcode
 * file is reported with the machine variant and microcode version it
 * belongs to, a known firmware image with whether it lacks the 600MP's
 * vme node; a file not in the table is reported as unknown. With -c, a
 * known microcode file is expected to be built for the configuration's
 * model; one built for another is reported all the same. Either
 * contradiction draws a warning on standard error that names it and the
 * file's SHA-256; -I, the strict switch, refuses the file instead. A
 * known file of another type than -t names is always refused. The types
 * are control-store, symbols, firmware and other. Files of type "other"
 * are only hashed, which records the identity of inputs the table does
 * not cover, such as configurations and test programs. -F hashes with
 * the reference code only, with every fast path off.
 *
 * -K prints, for a control-store image, the digests the known-contents
 * table of the sequencer holds for it (src/seq/seq_known.c): for each
 * layout, the digest of the 65,536 words the loader writes with address
 * 13 rewritten to jump to each of the dispatch cycles at 14 to 18, one
 * line each, "LAYOUT ADDRESS HEX", with "  (as written)" after the line
 * whose words are the layout as the image holds it. A maintainer runs it
 * on a known image to fill the table. The image is identified, warned
 * about or refused as the other files are; a layout whose address 13 is
 * none of the five rewrites is reported after its lines, and fails the
 * run, since the table would then not cover the store cm2-emu boot writes.
 *
 * Paths are printed quoted by cm2_quote_print(), so a path holding a
 * newline or a control character cannot break the one-line-per-file
 * format.
 *
 * Exit status: 0 if every file was identified and the output was written,
 * 1 otherwise.
 */

#include <err.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <cm2/assets.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/microcode.h>
#include <cm2/sha256.h>

#include "seq/seq_known.h"

/* Larger than any recovered file cm2 identifies, small enough to read. */
#define MAX_INPUT_BYTES		((size_t)256 << 20)

/*
 * A known file's contradiction is the message, " (sha256 ", the digest and
 * ")"; its warning or refusal adds at most 33 bytes. Both sizes count the
 * terminating NUL.
 */
#define KNOWN_CONTRADICTION_MAX	\
	(CM2_ERROR_MESSAGE_MAX + CM2_SHA256_HEX_SIZE + 10)
#define CONTRADICTION_TEXT_MAX	(KNOWN_CONTRADICTION_MAX + 40)

typedef struct input_type {
	const char		*name;
	cm2_input_role_t	 role;
} input_type_t;

/* The -t operands, sorted. */
static const input_type_t input_types[] = {
	{ "control-store", CM2_INPUT_CONTROL_STORE_IMAGE },
	{ "firmware", CM2_INPUT_FIRMWARE },
	{ "other", CM2_INPUT_RECORDED },
	{ "symbols", CM2_INPUT_SYMBOL_FILE },
};

static bool	identify_file(const char *path,
		    const cm2_input_request_t *request,
		    const cm2_config_t *config, bool strict);
static bool	print_known_contents(const char *path,
		    cm2_fastpath_set_t fastpaths, bool strict);
static bool	print_layout_digests(const char *path,
		    const cm2_cs_image_t *image, cm2_layout_t layout,
		    cm2_fastpath_set_t fastpaths);
static bool	contradiction(const char *path, const char *message,
		    bool strict);
static void	print_identity(const char *path,
		    const cm2_input_identity_t *identity,
		    cm2_input_role_t role);
static void	print_known_facts(const cm2_known_file_t *known);
static void	warn_file(const char *path, const char *message);
static void	list_known_files(void);
static void	print_known_file(const cm2_known_file_t *known);
static cm2_input_role_t parse_input_type(const char *name);
static bool	finish_output(void);
static void	usage(void) CM2_NORETURN;

int
main(int argc, char *argv[])
{
	cm2_input_request_t request;
	cm2_config_t config;
	cm2_error_t error;
	const char *config_path;
	bool all_identified, known_contents, list, strict, type_given;
	int option;

	config_path = NULL;
	known_contents = false;
	list = false;
	strict = false;
	type_given = false;
	request.role = CM2_INPUT_ANY_KNOWN;
	request.max_bytes = MAX_INPUT_BYTES;
	request.fastpaths = cm2_fastpath_set_default();

	while ((option = getopt(argc, argv, "FIKc:lt:")) != -1) {
		switch (option) {
		case 'F':
			request.fastpaths = cm2_fastpath_set_none();
			break;
		case 'I':
			strict = true;
			break;
		case 'K':
			known_contents = true;
			break;
		case 'c':
			config_path = optarg;
			break;
		case 'l':
			list = true;
			break;
		case 't':
			request.role = parse_input_type(optarg);
			type_given = true;
			break;
		default:
			usage();
		}
	}
	argc -= optind;
	argv += optind;

	if (known_contents) {
		if (argc != 1 || config_path != NULL || list || type_given)
			usage();
		if (!print_known_contents(argv[0], request.fastpaths, strict)) {
			(void)finish_output();
			return (1);
		}
		return (finish_output() ? 0 : 1);
	}
	if (list) {
		if (argc != 0 || config_path != NULL)
			usage();
		list_known_files();
		return (finish_output() ? 0 : 1);
	}
	if (argc == 0)
		usage();

	if (config_path != NULL) {
		cm2_error_clear(&error);
		if (cm2_config_load(config_path, &config, &error) != CM2_OK) {
			warn_file(config_path, error.message);
			return (1);
		}
	}

	all_identified = true;
	for (int i = 0; i < argc; i++) {
		if (!identify_file(argv[i], &request,
		    config_path != NULL ? &config : NULL, strict))
			all_identified = false;
	}
	if (!finish_output())
		return (1);
	return (all_identified ? 0 : 1);
}

/*
 * Identify one file and print its line; false if it was rejected. An
 * unknown file, or a known file built for another model than the
 * configuration's, is reported after a warning, or refused under the
 * strict switch.
 */
static bool
identify_file(const char *path, const cm2_input_request_t *request,
    const cm2_config_t *config, bool strict)
{
	cm2_input_t input;
	cm2_error_t error, warning;
	char hex[CM2_SHA256_HEX_SIZE];
	char text[KNOWN_CONTRADICTION_MAX];

	cm2_error_clear(&error);
	if (cm2_input_load(path, request, &input, &error) != CM2_OK) {
		warn_file(path, error.message);
		return (false);
	}
	if (cm2_input_unknown_warning(&input.identity, &warning) &&
	    !contradiction(path, warning.message, strict)) {
		cm2_input_free(&input);
		return (false);
	}
	if (config != NULL &&
	    cm2_input_check_config(&input.identity, config, &error) != CM2_OK) {
		cm2_sha256_format_hex(&input.identity.digest, hex);
		(void)snprintf(text, sizeof(text), "%s (sha256 %s)",
		    error.message, hex);
		if (!contradiction(path, text, strict)) {
			cm2_input_free(&input);
			return (false);
		}
	}
	print_identity(path, &input.identity, request->role);
	cm2_input_free(&input);
	return (true);
}

/*
 * A file that contradicts what cm2 knows, as message says: it is reported,
 * as a CM-2 would load it, after a warning; the strict switch refuses it
 * instead. Returns whether the file is reported.
 */
static bool
contradiction(const char *path, const char *message, bool strict)
{
	char text[CONTRADICTION_TEXT_MAX];

	if (strict)
		(void)snprintf(text, sizeof(text), "%s; refused under the "
		    "strict switch", message);
	else
		(void)snprintf(text, sizeof(text), "warning: %s", message);
	warn_file(path, text);
	return (!strict);
}

/*
 * -K: identify the image as identify_file() does, parse it, and print the
 * known-contents digests of each layout; false if the image was refused
 * or a layout's digests could not be given in full.
 */
static bool
print_known_contents(const char *path, cm2_fastpath_set_t fastpaths,
    bool strict)
{
	cm2_input_request_t request = {
		.role = CM2_INPUT_CONTROL_STORE_IMAGE,
		.max_bytes = CM2_CS_IMAGE_MAX_BYTES,
		.fastpaths = fastpaths,
	};
	cm2_input_t input;
	cm2_cs_image_t image;
	cm2_error_t error, warning;
	bool complete = true;

	/*
	 * cm2_input_load() bounds the read and refuses a known file of
	 * another kind.
	 */
	cm2_error_clear(&error);
	if (cm2_input_load(path, &request, &input, &error) != CM2_OK) {
		warn_file(path, error.message);
		return (false);
	}
	if (cm2_input_unknown_warning(&input.identity, &warning) &&
	    !contradiction(path, warning.message, strict)) {
		cm2_input_free(&input);
		return (false);
	}

	/* The parse checks every count and index the digests rely on. */
	if (cm2_cs_image_parse(input.bytes, input.identity.size, &image,
	    &error) != CM2_OK) {
		warn_file(path, error.message);
		cm2_input_free(&input);
		return (false);
	}
	for (int layout = 0; layout < CM2_LAYOUT_COUNT; layout++) {
		if (!print_layout_digests(path, &image, (cm2_layout_t)layout,
		    fastpaths))
			complete = false;
	}
	cm2_input_free(&input);
	return (complete);
}

/*
 * The five lines of one layout. When no rewrite of address 13 gives the
 * layout as written, the lines cannot fill the table for this image, so
 * the layout's own digest is named in a warning and the result is false.
 */
static bool
print_layout_digests(const char *path, const cm2_cs_image_t *image,
    cm2_layout_t layout, cm2_fastpath_set_t fastpaths)
{
	seq_known_digests_t digests;
	cm2_sha256_digest_t written;
	cm2_error_t error;
	char hex[CM2_SHA256_HEX_SIZE];
	char text[CM2_ERROR_MESSAGE_MAX];

	cm2_error_clear(&error);
	if (seq_known_layout_digests(image, layout, fastpaths, &digests,
	    &error) != CM2_OK) {
		warn_file(path, error.message);
		return (false);
	}
	for (int i = 0; i < SEQ_DISPATCH_COUNT; i++) {
		cm2_sha256_format_hex(&digests.cycle[i], hex);
		printf("%s %d %s%s\n", cm2_layout_name(layout),
		    SEQ_DISPATCH_FIRST + i, hex,
		    i == digests.written ? "  (as written)" : "");
	}
	if (digests.written >= 0)
		return (true);

	if (cm2_layout_digest(image, layout, fastpaths, &written,
	    &error) != CM2_OK) {
		warn_file(path, error.message);
		return (false);
	}
	cm2_sha256_format_hex(&written, hex);
	(void)snprintf(text, sizeof(text), "the %s layout's address %d jumps "
	    "to none of the dispatch cycles %d to %d (sha256 of the layout as "
	    "written %s)", cm2_layout_name(layout),
	    SEQ_DISPATCH_SELECT_ADDRESS, SEQ_DISPATCH_FIRST,
	    SEQ_DISPATCH_FIRST + SEQ_DISPATCH_COUNT - 1, hex);
	warn_file(path, text);
	return (false);
}

/* One line: digest, quoted path, and what the file is. */
static void
print_identity(const char *path, const cm2_input_identity_t *identity,
    cm2_input_role_t role)
{
	char hex[CM2_SHA256_HEX_SIZE];
	const cm2_known_file_t *known = identity->known;

	cm2_sha256_format_hex(&identity->digest, hex);
	printf("%s  ", hex);
	cm2_quote_print(stdout, path, strlen(path));
	if (known != NULL) {
		printf(": ");
		print_known_facts(known);
		printf(" (%s)\n", known->release);
	} else if (role == CM2_INPUT_RECORDED) {
		printf(": recorded, %zu bytes\n", identity->size);
	} else {
		printf(": unknown, %zu bytes\n", identity->size);
	}
}

/*
 * What a known file is, by the facts of its kind: "CM-2 paris-ucode.cs
 * control-store image, microcode 6104", or "openbios-sparc32 firmware
 * image, lacks the vme node".
 */
static void
print_known_facts(const cm2_known_file_t *known)
{
	char description[CM2_KNOWN_FILE_DESCRIPTION_MAX];

	cm2_known_file_describe(known, description);
	if (cm2_asset_kind_is_microcode(known->kind))
		printf("%s, microcode %" PRIu32, description,
		    known->microcode.version);
	else if (known->firmware.lacks_vme_node)
		printf("%s, lacks the vme node", description);
	else
		printf("%s, has the vme node", description);
}

/* "cm2-assets: 'path': message" on standard error. */
static void
warn_file(const char *path, const char *message)
{
	(void)fflush(stdout);
	(void)fputs("cm2-assets: ", stderr);
	cm2_quote_print(stderr, path, strlen(path));
	(void)fprintf(stderr, ": %s\n", message);
}

static void
list_known_files(void)
{
	for (size_t i = 0; i < cm2_known_file_count(); i++)
		print_known_file(cm2_known_file_at(i));
}

static void
print_known_file(const cm2_known_file_t *known)
{
	printf("%s  %" PRIu64 "  ", known->sha256_hex, known->size);
	print_known_facts(known);
	printf(" (%s; %s)\n", known->release, known->origin);
}

static cm2_input_role_t
parse_input_type(const char *name)
{
	cm2_quoted_t quoted;

	for (size_t i = 0; i < CM2_NITEMS(input_types); i++) {
		if (strcmp(input_types[i].name, name) == 0)
			return (input_types[i].role);
	}
	warnx("unknown type %s: use control-store, firmware, other or symbols",
	    cm2_quote(&quoted, name, strlen(name)));
	usage();
}

/*
 * Whether everything printed reached standard output. A full disk or a
 * closed pipe must not look like success.
 */
static bool
finish_output(void)
{
	if (fflush(stdout) != 0 || ferror(stdout)) {
		warnx("cannot write standard output");
		return (false);
	}
	return (true);
}

static void
usage(void)
{
	(void)fprintf(stderr,
	    "usage: cm2-assets [-FI] [-c config] [-t type] file ...\n"
	    "       cm2-assets [-FI] -K image\n"
	    "       cm2-assets -l\n");
	exit(1);
}

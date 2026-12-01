/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * cm2-dis: list a layout of a control-store image.
 *
 *	cm2-dis [-FI] [-s symbols] -c config image [range ...]
 *	cm2-dis [-FI] [-s symbols] -L layout image [range ...]
 *	cm2-dis -H [-FI] image
 *
 * Each address has one line: the address, the pool index in brackets, the
 * words 3 to 0 in hexadecimal and the word's description, or the address
 * and "unmapped". After a word with a fault comes a comment line with its
 * explanation. Without -s the listing is byte for byte the show output of
 * research/ucdecode.rb for the same image, layout and addresses. With -s,
 * comment lines before an address name the routines that start there, or
 * whose IMP entry or entry after the FIFO pops is there, in the symbol
 * file's order; dispatch codes are not printed. -H prints instead, for
 * each layout, its name and the SHA-256 of the 65,536 words the loader
 * writes in address order, the all-zero word at each unused address, each
 * word as words 0 to 3 in little-endian order.
 *
 * Inputs are identified by their SHA-256. A known image is built for the
 * CM-2, or with -c for the configuration's model, and a known symbol file
 * belongs to a known image's build. Two kinds of file contradict this: an
 * image or symbol file the known-file table does not hold, and a known
 * image built for another model or a known symbol file of another build.
 * Either is listed all the same, as a CM-2 would load it, after a warning
 * on standard error that names the contradiction and the file's SHA-256;
 * -I, the strict switch, refuses it instead. A known file of the wrong
 * kind, such as a symbol file given as the image, is always refused: no
 * loader could parse it. A range is "first" or "first-last", decimal or
 * 0x-prefixed hexadecimal, at most 65535; without one every address is
 * listed.
 *
 * Paths are printed quoted by cm2_quote_print(). The tool writes nothing
 * but its two standard streams: a listing of a recovered image is
 * historical material, which its user keeps in historical/.
 *
 * Exit status: 0 if the listing was written, 1 otherwise.
 */

#include <err.h>
#include <stdbool.h>
#include <stdint.h>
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

/* The longest range operand: "0x" and 5 digits, twice, and the dash. */
#define MAX_RANGE_TEXT		15

/*
 * A known file's contradiction is the message, " (sha256 ", the digest and
 * ")"; its warning or refusal adds at most 33 bytes. Both sizes count the
 * terminating NUL.
 */
#define KNOWN_CONTRADICTION_MAX	\
	(CM2_ERROR_MESSAGE_MAX + CM2_SHA256_HEX_SIZE + 10)
#define CONTRADICTION_TEXT_MAX	(KNOWN_CONTRADICTION_MAX + 40)

typedef struct address_range {
	uint32_t	first;
	uint32_t	last;
} address_range_t;

/* The command line, checked by parse_arguments(). */
typedef struct options {
	cm2_fastpath_set_t	 fastpaths;
	const char		*config_path;	/* -c, or NULL */
	const char		*layout_name;	/* -L, or NULL */
	const char		*symbols_path;	/* -s, or NULL */
	const char		*image_path;
	char *const		*range_texts;	/* each a valid range */
	size_t			 nranges;	/* 0: every address */
	cm2_layout_t		 layout;	/* -L's; primary without */
	bool			 digests_only;	/* -H */
	bool			 strict;	/* -I: refuse, never warn */
} options_t;

/* What a comment line says about a routine at an address. */
typedef enum mark_kind {
	MARK_FIRST,		/* "; NAME" */
	MARK_IMP_ENTRY,		/* "; NAME, IMP entry" */
	MARK_AFTER_POPS		/* "; NAME, after the FIFO pops" */
} mark_kind_t;

/* One comment line of the listing, before the line of its address. */
typedef struct routine_mark {
	uint32_t		 address;
	uint32_t		 routine_index;	/* in file order */
	mark_kind_t		 kind;
	const cm2_routine_t	*routine;
} routine_mark_t;

/* The comment lines of a listing, sorted by address, then file order. */
typedef struct mark_list {
	routine_mark_t	*marks;
	size_t		 count;
} mark_list_t;

/*
 * The opened inputs. Zero-initialized, it owns nothing; close_inputs()
 * frees whatever the stages acquired, however far they got.
 */
typedef struct inputs {
	cm2_input_t	 image_input;
	cm2_input_t	 symbols_input;
	cm2_cs_image_t	 image;		/* parsed from image_input */
	cm2_symbols_t	*symbols;	/* parsed, or NULL without -s */
	mark_list_t	 marks;		/* empty without -s */
	cm2_layout_t	 layout;	/* the layout listed */
} inputs_t;

static void	parse_arguments(int argc, char *argv[], options_t *options);
static bool	parse_range(const char *text, address_range_t *range);
static bool	parse_address(const char *text, size_t length,
		    uint32_t *address);
static bool	parse_layout(const char *name, cm2_layout_t *layout);
static bool	open_image(const options_t *options, inputs_t *inputs);
static bool	open_symbols(const options_t *options, inputs_t *inputs);
static void	close_inputs(inputs_t *inputs);
static bool	load_input(const char *path, cm2_input_role_t role,
		    size_t max_bytes, const options_t *options,
		    cm2_input_t *input);
static bool	contradiction(const char *path, const char *message,
		    bool strict);
static bool	known_contradiction(const char *path,
		    const cm2_input_identity_t *identity, const char *message,
		    bool strict);
static bool	check_image_model(const char *path,
		    const cm2_input_identity_t *identity,
		    const cm2_config_t *config, bool strict);
static bool	check_same_build(const char *symbols_path,
		    const cm2_input_identity_t *image,
		    const cm2_input_identity_t *symbols, bool strict);
static bool	print_digests(const char *path, const cm2_cs_image_t *image,
		    cm2_fastpath_set_t fastpaths);
static bool	collect_marks(const cm2_symbols_t *symbols,
		    cm2_layout_t layout, mark_list_t *list);
static void	add_mark(mark_list_t *list, uint32_t address,
		    uint32_t routine_index, mark_kind_t kind,
		    const cm2_routine_t *routine);
static int	compare_marks(const void *a, const void *b);
static void	write_listing(const options_t *options,
		    const inputs_t *inputs);
static void	list_range(const inputs_t *inputs, address_range_t range);
static void	print_marks(const mark_list_t *marks, uint32_t address);
static void	print_word(const cm2_cs_image_t *image, cm2_layout_t layout,
		    uint32_t address);
static void	warn_file(const char *path, const char *message);
static bool	finish_output(void);
static void	usage(void) CM2_NORETURN;

int
main(int argc, char *argv[])
{
	options_t options;
	inputs_t inputs = { 0 };
	bool ok = false;

	parse_arguments(argc, argv, &options);
	if (!open_image(&options, &inputs))
		goto done;
	if (options.symbols_path != NULL && !open_symbols(&options, &inputs))
		goto done;
	if (options.digests_only) {
		if (!print_digests(options.image_path, &inputs.image,
		    options.fastpaths))
			goto done;
	} else {
		write_listing(&options, &inputs);
	}
	ok = true;

done:
	if (!finish_output())
		ok = false;
	close_inputs(&inputs);
	return (ok ? 0 : 1);
}

/*
 * The options and operands; usage() unless they are -H with the image
 * alone, or exactly one of -L and -c with the image and valid ranges.
 */
static void
parse_arguments(int argc, char *argv[], options_t *options)
{
	int option;

	*options = (options_t){ .fastpaths = cm2_fastpath_set_default(),
	    .layout = CM2_LAYOUT_PRIMARY };
	while ((option = getopt(argc, argv, "FHIL:c:s:")) != -1) {
		switch (option) {
		case 'F':
			options->fastpaths = cm2_fastpath_set_none();
			break;
		case 'H':
			options->digests_only = true;
			break;
		case 'I':
			options->strict = true;
			break;
		case 'L':
			options->layout_name = optarg;
			break;
		case 'c':
			options->config_path = optarg;
			break;
		case 's':
			options->symbols_path = optarg;
			break;
		default:
			usage();
		}
	}
	argc -= optind;
	argv += optind;

	if (argc < 1)
		usage();
	if (options->digests_only && (options->layout_name != NULL ||
	    options->config_path != NULL || options->symbols_path != NULL ||
	    argc != 1))
		usage();
	if (!options->digests_only &&
	    (options->layout_name == NULL) == (options->config_path == NULL))
		usage();
	options->image_path = argv[0];
	options->range_texts = argv + 1;
	options->nranges = (size_t)argc - 1;

	if (options->layout_name != NULL &&
	    !parse_layout(options->layout_name, &options->layout))
		usage();

	for (size_t i = 0; i < options->nranges; i++) {
		const char *text = options->range_texts[i];
		address_range_t range;
		cm2_quoted_t quoted;

		if (parse_range(text, &range))
			continue;
		warnx("bad address range %s",
		    cm2_quote(&quoted, text, strlen(text)));
		usage();
	}
}

/* "first" or "first-last", each decimal or 0x hexadecimal, ascending. */
static bool
parse_range(const char *text, address_range_t *range)
{
	size_t length = strlen(text);
	const char *dash;

	if (length > MAX_RANGE_TEXT)
		return (false);
	dash = strchr(text, '-');
	if (dash == NULL) {
		if (!parse_address(text, length, &range->first))
			return (false);
		range->last = range->first;
	} else if (!parse_address(text, (size_t)(dash - text),
	    &range->first) ||
	    !parse_address(dash + 1, length - (size_t)(dash - text) - 1,
	    &range->last))
		return (false);
	return (range->first <= range->last &&
	    range->last < CM2_CONTROL_STORE_WORDS);
}

/*
 * One address: 1 to 6 decimal digits, or "0x" and 1 to 5 hexadecimal
 * digits, the forms the research tool accepts. Either bound keeps the
 * value below 2^24, so it cannot wrap.
 */
static bool
parse_address(const char *text, size_t length, uint32_t *address)
{
	uint32_t value = 0;

	if (length > 2 && text[0] == '0' && text[1] == 'x') {
		if (length - 2 > 5)
			return (false);
		for (size_t i = 2; i < length; i++) {
			char c = text[i];
			uint32_t digit;

			if (c >= '0' && c <= '9')
				digit = (uint32_t)(c - '0');
			else if (c >= 'a' && c <= 'f')
				digit = (uint32_t)(c - 'a' + 10);
			else if (c >= 'A' && c <= 'F')
				digit = (uint32_t)(c - 'A' + 10);
			else
				return (false);
			value = value * 16 + digit;
		}
	} else {
		if (length < 1 || length > 6)
			return (false);
		for (size_t i = 0; i < length; i++) {
			if (text[i] < '0' || text[i] > '9')
				return (false);
			value = value * 10 + (uint32_t)(text[i] - '0');
		}
	}
	*address = value;
	return (true);
}

static bool
parse_layout(const char *name, cm2_layout_t *layout)
{
	cm2_quoted_t quoted;

	for (int i = 0; i < CM2_LAYOUT_COUNT; i++) {
		if (strcmp(name, cm2_layout_name((cm2_layout_t)i)) == 0) {
			*layout = (cm2_layout_t)i;
			return (true);
		}
	}
	warnx("unknown layout %s: use primary or alternate",
	    cm2_quote(&quoted, name, strlen(name)));
	return (false);
}

/*
 * Load the configuration under -c, which gives the layout; then identify
 * the image, check its model and parse it. False, with a diagnostic, at
 * the first stage that fails.
 */
static bool
open_image(const options_t *options, inputs_t *inputs)
{
	cm2_config_t config;
	cm2_error_t error;

	inputs->layout = options->layout;
	if (options->config_path != NULL) {
		cm2_error_clear(&error);
		if (cm2_config_load(options->config_path, &config, &error) !=
		    CM2_OK) {
			warn_file(options->config_path, error.message);
			return (false);
		}
		inputs->layout = cm2_layout_for_fpu(config.fpu);
	}
	if (!load_input(options->image_path, CM2_INPUT_CONTROL_STORE_IMAGE,
	    CM2_CS_IMAGE_MAX_BYTES, options,
	    &inputs->image_input))
		return (false);
	if (!check_image_model(options->image_path,
	    &inputs->image_input.identity,
	    options->config_path != NULL ? &config : NULL, options->strict))
		return (false);
	cm2_error_clear(&error);
	if (cm2_cs_image_parse(inputs->image_input.bytes,
	    inputs->image_input.identity.size, &inputs->image, &error) !=
	    CM2_OK) {
		warn_file(options->image_path, error.message);
		return (false);
	}
	return (true);
}

/*
 * Identify the symbol file, check that it belongs to the image's build,
 * parse it and collect the comment lines of the listed layout. False,
 * with a diagnostic, at the first stage that fails.
 */
static bool
open_symbols(const options_t *options, inputs_t *inputs)
{
	cm2_error_t error;

	if (!load_input(options->symbols_path, CM2_INPUT_SYMBOL_FILE,
	    CM2_SYMBOLS_MAX_BYTES, options,
	    &inputs->symbols_input))
		return (false);
	if (!check_same_build(options->symbols_path,
	    &inputs->image_input.identity, &inputs->symbols_input.identity,
	    options->strict))
		return (false);
	cm2_error_clear(&error);
	if (cm2_symbols_parse(inputs->symbols_input.bytes,
	    inputs->symbols_input.identity.size, &inputs->symbols, &error) !=
	    CM2_OK) {
		warn_file(options->symbols_path, error.message);
		return (false);
	}
	if (!collect_marks(inputs->symbols, inputs->layout, &inputs->marks)) {
		warnx("no memory for the routines of %zu symbols",
		    cm2_symbols_count(inputs->symbols));
		return (false);
	}
	return (true);
}

static void
close_inputs(inputs_t *inputs)
{
	free(inputs->marks.marks);
	cm2_symbols_free(inputs->symbols);
	cm2_input_free(&inputs->symbols_input);
	cm2_input_free(&inputs->image_input);
}
/*
 * Read and identify one input; false, with a diagnostic, on failure. An
 * unknown file is loaded after a warning, or refused under the strict
 * switch.
 */
static bool
load_input(const char *path, cm2_input_role_t role, size_t max_bytes,
    const options_t *options, cm2_input_t *input)
{
	cm2_input_request_t request;
	cm2_error_t error, warning;

	request.role = role;
	request.max_bytes = max_bytes;
	request.fastpaths = options->fastpaths;
	cm2_error_clear(&error);
	if (cm2_input_load(path, &request, input, &error) != CM2_OK) {
		warn_file(path, error.message);
		return (false);
	}
	if (cm2_input_unknown_warning(&input->identity, &warning) &&
	    !contradiction(path, warning.message, options->strict)) {
		cm2_input_free(input);
		return (false);
	}
	return (true);
}

/*
 * A file that contradicts what cm2 knows, as message says: it is loaded,
 * as a CM-2 would load it, after a warning; the strict switch refuses it
 * instead. Returns whether the run goes on.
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

/* A contradiction of a known file: message and the file's SHA-256. */
static bool
known_contradiction(const char *path, const cm2_input_identity_t *identity,
    const char *message, bool strict)
{
	char hex[CM2_SHA256_HEX_SIZE];
	char text[KNOWN_CONTRADICTION_MAX];

	cm2_sha256_format_hex(&identity->digest, hex);
	(void)snprintf(text, sizeof(text), "%s (sha256 %s)", message, hex);
	return (contradiction(path, text, strict));
}

/*
 * The field table describes the CM-2: a known image must be built for it,
 * or for the configured model, which the configuration only lets be the
 * CM-2. An unknown image names no model and passes.
 */
static bool
check_image_model(const char *path, const cm2_input_identity_t *identity,
    const cm2_config_t *config, bool strict)
{
	const cm2_known_file_t *known = identity->known;
	char description[CM2_KNOWN_FILE_DESCRIPTION_MAX];
	cm2_error_t error;

	cm2_error_clear(&error);
	if (config != NULL) {
		if (cm2_input_check_config(identity, config, &error) ==
		    CM2_OK)
			return (true);
		return (known_contradiction(path, identity, error.message,
		    strict));
	}
	/* Loaded as a control-store image, a known file is microcode. */
	if (known == NULL || known->microcode.model == CM2_MODEL_CM2)
		return (true);
	cm2_known_file_describe(known, description);
	(void)cm2_error_set(&error, CM2_ERR_MISMATCH, "%s is not built for "
	    "the %s", description, cm2_model_display_name(CM2_MODEL_CM2));
	return (known_contradiction(path, identity, error.message, strict));
}

/*
 * A known symbol file annotates only a known image of its own build. When
 * either file is unknown nothing identifies a build, and the pair passes;
 * the unknown file has had its warning.
 */
static bool
check_same_build(const char *symbols_path, const cm2_input_identity_t *image,
    const cm2_input_identity_t *symbols, bool strict)
{
	if (image->known == NULL || symbols->known == NULL ||
	    cm2_known_file_same_build(image->known, symbols->known))
		return (true);
	return (known_contradiction(symbols_path, symbols, "the symbol file "
	    "belongs to another build than the image", strict));
}

/* "primary HEX" and "alternate HEX". */
static bool
print_digests(const char *path, const cm2_cs_image_t *image,
    cm2_fastpath_set_t fastpaths)
{
	for (int i = 0; i < CM2_LAYOUT_COUNT; i++) {
		cm2_layout_t layout = (cm2_layout_t)i;
		char hex[CM2_SHA256_HEX_SIZE];
		cm2_sha256_digest_t digest;
		cm2_error_t error;

		cm2_error_clear(&error);
		if (cm2_layout_digest(image, layout, fastpaths, &digest,
		    &error) != CM2_OK) {
			warn_file(path, error.message);
			return (false);
		}
		cm2_sha256_format_hex(&digest, hex);
		printf("%s %s\n", cm2_layout_name(layout), hex);
	}
	return (true);
}

/*
 * The comment lines for the routines present in the layout, at most three
 * a routine: its first address, its IMP entry and its entry after the FIFO
 * pops. They are sorted by address; at one address, routines come in file
 * order, and a routine's lines in that order. An entry of 0 names no
 * entry; an entry at the routine's first address adds nothing.
 */
static bool
collect_marks(const cm2_symbols_t *symbols, cm2_layout_t layout,
    mark_list_t *list)
{
	size_t count = cm2_symbols_count(symbols);

	list->marks = calloc(count > 0 ? 3 * count : 1,
	    sizeof(*list->marks));
	if (list->marks == NULL)
		return (false);
	list->count = 0;

	for (size_t i = 0; i < count; i++) {
		const cm2_routine_t *routine = cm2_symbols_at(symbols, i);
		const cm2_routine_place_t *place = &routine->place[layout];

		if (!place->present)
			continue;
		add_mark(list, place->first, (uint32_t)i, MARK_FIRST, routine);
		if (place->imp_entry != 0 && place->imp_entry != place->first)
			add_mark(list, place->imp_entry, (uint32_t)i,
			    MARK_IMP_ENTRY, routine);
		if (place->after_pops != 0 &&
		    place->after_pops != place->first)
			add_mark(list, place->after_pops, (uint32_t)i,
			    MARK_AFTER_POPS, routine);
	}
	qsort(list->marks, list->count, sizeof(*list->marks), compare_marks);
	return (true);
}

static void
add_mark(mark_list_t *list, uint32_t address, uint32_t routine_index,
    mark_kind_t kind, const cm2_routine_t *routine)
{
	routine_mark_t *mark = &list->marks[list->count++];

	mark->address = address;
	mark->routine_index = routine_index;
	mark->kind = kind;
	mark->routine = routine;
}

static int
compare_marks(const void *a, const void *b)
{
	const routine_mark_t *left = a, *right = b;

	if (left->address != right->address)
		return (left->address < right->address ? -1 : 1);
	if (left->routine_index != right->routine_index)
		return (left->routine_index < right->routine_index ? -1 : 1);
	if (left->kind != right->kind)
		return (left->kind < right->kind ? -1 : 1);
	return (0);
}

/* Each range of the command line in order, or every address. */
static void
write_listing(const options_t *options, const inputs_t *inputs)
{
	address_range_t every_address = { 0, CM2_CONTROL_STORE_WORDS - 1 };

	if (options->nranges == 0) {
		list_range(inputs, every_address);
		return;
	}
	for (size_t i = 0; i < options->nranges; i++) {
		address_range_t range;

		/* parse_arguments() has accepted every range. */
		(void)parse_range(options->range_texts[i], &range);
		list_range(inputs, range);
	}
}

static void
list_range(const inputs_t *inputs, address_range_t range)
{
	for (uint32_t address = range.first; address <= range.last;
	    address++) {
		print_marks(&inputs->marks, address);
		print_word(&inputs->image, inputs->layout, address);
	}
}

/* The comment lines before an address, found by binary search. */
static void
print_marks(const mark_list_t *marks, uint32_t address)
{
	static const char *const suffixes[] = {
		[MARK_FIRST] = "",
		[MARK_IMP_ENTRY] = ", IMP entry",
		[MARK_AFTER_POPS] = ", after the FIFO pops",
	};
	size_t low = 0, high = marks->count;

	/* Find the first mark at or above the address. */
	while (low < high) {
		size_t middle = low + (high - low) / 2;

		if (marks->marks[middle].address < address)
			low = middle + 1;
		else
			high = middle;
	}
	for (size_t i = low; i < marks->count &&
	    marks->marks[i].address == address; i++)
		printf("; %s%s\n", marks->marks[i].routine->name,
		    suffixes[marks->marks[i].kind]);
}

/*
 * "ADDR [POOL] W3 W2 W1 W0  DESCRIPTION" and, for a word with a fault,
 * ";   EXPLANATION"; or "ADDR unmapped".
 */
static void
print_word(const cm2_cs_image_t *image, cm2_layout_t layout,
    uint32_t address)
{
	char description[CM2_MICROWORD_TEXT_MAX];
	char explanation[CM2_MICROWORD_TEXT_MAX];
	cm2_microword_t word;
	uint32_t pool_index;

	if (!cm2_cs_image_word(image, layout, address, &word, &pool_index)) {
		printf("%5u unmapped\n", (unsigned int)address);
		return;
	}
	(void)cm2_microword_describe(&word, description, sizeof(description));
	printf("%5u [%u] %08x %08x %08x %08x  %s\n", (unsigned int)address,
	    (unsigned int)pool_index, (unsigned int)word.word[3],
	    (unsigned int)word.word[2], (unsigned int)word.word[1],
	    (unsigned int)word.word[0], description);
	if (cm2_microword_explain(&word, explanation,
	    sizeof(explanation)) > 0)
		printf(";   %s\n", explanation);
}

/* "cm2-dis: 'path': message" on standard error. */
static void
warn_file(const char *path, const char *message)
{
	(void)fflush(stdout);
	(void)fputs("cm2-dis: ", stderr);
	cm2_quote_print(stderr, path, strlen(path));
	(void)fprintf(stderr, ": %s\n", message);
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
	    "usage: cm2-dis [-FI] [-s symbols] -c config image [range ...]\n"
	    "       cm2-dis [-FI] [-s symbols] -L layout image [range ...]\n"
	    "       cm2-dis -H [-FI] image\n");
	exit(1);
}

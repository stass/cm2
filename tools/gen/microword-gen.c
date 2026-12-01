/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * microword-gen: generate the C that depends on the microword format.
 *
 *	microword-gen -o root table
 *
 * Reads the field table (research/microword-fields.txt) and writes, under
 * root, at their paths relative to the tree's root, the five files no
 * hand-written code may duplicate: the bundle's record types
 * (include/cm2/bundle_gen.h); the decoded word, its decoder, the field,
 * code and rule metadata and the CLK-CNTL tick table
 * (src/seq/microword_gen.h and .c); and the formation function with its
 * hook prototypes and member metadata (src/seq/microword_form_gen.h and
 * .c). Every bit position, width, selector condition and code value that
 * cm2's C code uses comes from here.
 *
 * The run has four stages, and no file changes unless the first three
 * succeed: name the output paths and read the table, check it
 * (field_table.c), emit the five files into memory, recording every
 * file-scope name they declare and refusing the table if two of those
 * names meet or one meets a macro of a hand-written header they include
 * (declared.c), then write each to a temporary file in its directory and
 * rename the five into place. Every stage reports its own failure and
 * main() frees what the run holds on every path; only running out of
 * memory while emitting, or a fixed buffer too small for a name, stops
 * the program from inside a stage (fail()). The output depends on the
 * table's bytes alone: no time, locale, host or hash order enters it, so
 * "make check-generated" can compare a fresh generation with the
 * committed files byte for byte.
 *
 * Exit status: 0 on success, 1 after one diagnostic line on standard
 * error. A failure before the first rename leaves every file as it was; a
 * failed rename leaves the files renamed before it replaced.
 */

#include <sys/stat.h>

#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/cdefs.h>

#include "declared.h"
#include "field_table.h"

/* The table's path as the generated comments name it. */
#define TABLE_NAME		"research/microword-fields.txt"

#define LINE_COLUMNS		80
#define TAB_COLUMNS		8
/* Enough tabs for any indent the generated code uses. */
#define TABS			"\t\t\t\t\t\t\t\t"
/*
 * The column of the member names of an input structure, past
 * microword_view_bound_error_t; a longer type ends in one tab.
 */
#define FORM_INPUT_NAME_COLUMN	(5 * TAB_COLUMNS)

/* The faults the generated code keeps per word. */
#define UNDEFINED_BITS		64

/*
 * A growing text: a generated file, or a piece of one built before it is
 * wrapped. put() keeps it NUL-terminated once it holds anything; an empty
 * text may have no storage, so read it through text_string().
 */
typedef struct text {
	char	*bytes;
	size_t	 length;
	size_t	 capacity;
} text_t;

#define PATH_BYTES		4096

/* What emits one generated file into memory. */
typedef void	emitter_t(const ft_table_t *table, text_t *out);

/*
 * The gated view reads of all members that share one set of gate
 * fields.
 */
typedef struct gate_group {
	const ft_view_read_t	*first;		/* names the gate fields */
	uint64_t		 gates;		/* bit f: field f */
	uint32_t		 view;		/* MICROWORD_VIEW_ bits */
} gate_group_t;

_Static_assert(FT_MAX_FIELDS <= 64, "a field's bit fits a gate set");
_Static_assert(FT_MAX_VIEW_MEMBERS <= 32,
    "a view member's bit fits the view mask");

/* Whether a code carries one of the read-set attributes. */
typedef bool	code_test_t(const ft_code_t *code);

/* One generated file: its paths, its emitter and its contents. */
typedef struct output {
	const char	*relative_path;	/* under root */
	emitter_t	*emit;
	text_t		 text;
	char		 target[PATH_BYTES];
	char		 temporary[PATH_BYTES];
	bool		 written;	/* the temporary file exists */
} output_t;

/*
 * Where a member lives: the structure that declares it, and how
 * microword_form() and the member metadata reach it, as
 * ARGUMENT->PREFIX NAME within a RECORD_TYPE.
 */
typedef struct member_place {
	const char	*structure;	/* tag of the declaring structure */
	const char	*record_type;	/* the record it lies in */
	const char	*argument;	/* microword_form()'s parameter */
	const char	*prefix;	/* "fields." for a cycle member */
	bool		 in_timing;	/* the timing record holds it */
} member_place_t;

enum {
	OUTPUT_BUNDLE_H,
	OUTPUT_MICROWORD_H,
	OUTPUT_MICROWORD_C,
	OUTPUT_FORM_H,
	OUTPUT_FORM_C,
	OUTPUT_COUNT
};

/*
 * Where the declared-name check finds the hand-written headers the
 * generated files include, relative to the working directory, the
 * tree's root.
 */
static const char *const include_dirs[] = { "include", "src" };

/*
 * Every file-scope name the generated files declare, recorded by
 * declare() where an emitter prints the declaration, so the check
 * covers the names the files declare and not a list kept beside the
 * emitters. The generator emits once per run, so the record is the
 * program's own.
 */
static declared_t declarations;

static bool	read_table_file(const char *path, char **text, size_t *length);
static void	emit_bundle_header(const ft_table_t *table, text_t *out);
static void	emit_record(const ft_table_t *table, text_t *out,
		    const char *tag, const char *comment, bool with_fields);
static void	emit_bit_constants(const ft_table_t *table, text_t *out);
static void	emit_equality(const ft_table_t *table, text_t *out);
static void	emit_comparison(const ft_table_t *table, text_t *out,
		    const char *tag, const char *comment,
		    const char *first_term);
static void	emit_microword_header(const ft_table_t *table, text_t *out);
static void	emit_decoded_word(const ft_table_t *table, text_t *out);
static void	emit_code_constants(const ft_table_t *table, text_t *out);
static void	emit_microword_source(const ft_table_t *table, text_t *out);
static void	emit_code_tables(const ft_table_t *table, text_t *out);
static void	emit_field_infos(const ft_table_t *table, text_t *out);
static void	emit_rule_infos(const ft_table_t *table, text_t *out);
static void	emit_ticks(const ft_table_t *table, text_t *out);
static void	emit_decoder(const ft_table_t *table, text_t *out);
static void	emit_undefined_check(const ft_table_t *table, text_t *out,
		    uint32_t f);
static void	emit_field_value(const ft_table_t *table, text_t *out);
static void	emit_reads_declarations(const ft_table_t *table, text_t *out);
static unsigned int view_constant_column(const ft_table_t *table);
static void	emit_reads(const ft_table_t *table, text_t *out);
static void	emit_register_bits(const ft_table_t *table, text_t *out);
static void	emit_code_reads(const ft_table_t *table, text_t *out,
		    code_test_t *has_attribute, const char *comment,
		    const char *action);
static void	emit_view_reads(const ft_table_t *table, text_t *out);
static void	emit_written_register(const ft_table_t *table, text_t *out);
static const ft_field_t *written_register_field(const ft_table_t *table);
static uint32_t	always_read_view(const ft_table_t *table);
static bool	reads_test_word(const ft_table_t *table);
static uint32_t	collect_gate_groups(const ft_table_t *table,
		    gate_group_t *groups);
static bool	code_reads_status(const ft_code_t *code);
static bool	code_uses_pm(const ft_code_t *code);
static void	emit_form_header(const ft_table_t *table, text_t *out);
static void	emit_form_input(const ft_table_t *table,
		    const ft_member_t *member, text_t *out);
static void	describe_formed_member(const ft_member_t *member,
		    text_t *note);
static void	emit_form_source(const ft_table_t *table, text_t *out);
static void	emit_form_function(const ft_table_t *table,
		    const ft_member_t *member, text_t *out);
static void	emit_member_metadata(const ft_table_t *table, text_t *out);
static void	emit_view_read_metadata(const ft_table_t *table,
		    text_t *out);
static member_place_t member_place(const ft_member_t *member);
static const char *declare(unsigned int line, const char *format, ...)
		    CM2_PRINTFLIKE(2, 3);
static bool	check_declarations(const char *table_path,
		    const output_t *outputs);
static void	emit_file_comment(text_t *out, const char *purpose);
static void	put(text_t *out, const char *format, ...) CM2_PRINTFLIKE(2, 3);
static void	vput(text_t *out, const char *format, va_list arguments)
		    CM2_PRINTFLIKE(2, 0);
static const char *text_string(const text_t *text);
static void	text_free(text_t *text);
static void	format_fixed(char *out, size_t size, const char *format, ...)
		    CM2_PRINTFLIKE(3, 4);
static void	put_comment_lines(text_t *out, unsigned int indent_tabs,
		    const char *text);
static void	put_comment(text_t *out, unsigned int indent_tabs,
		    const char *comment);
static void	put_commentf(text_t *out, unsigned int indent_tabs,
		    const char *format, ...) CM2_PRINTFLIKE(3, 4);
static void	put_statement(text_t *out, unsigned int indent_tabs,
		    const char *statement);
static void	put_statementf(text_t *out, unsigned int indent_tabs,
		    const char *format, ...) CM2_PRINTFLIKE(3, 4);
static void	put_declaration(text_t *out, const char *type,
		    const char *name, unsigned int name_column);
static void	put_define(text_t *out, const char *name, const char *value,
		    unsigned int value_column);
static void	put_condition(text_t *out, const ft_table_t *table,
		    const ft_selection_t *selection);
static void	put_values(text_t *out, const ft_selection_t *selection);
static size_t	sorted_values(const ft_selection_t *selection,
		    uint32_t *values);
static void	put_extraction(text_t *out, const ft_field_t *field);
static unsigned int value_text_length(unsigned int width, uint32_t value);
static size_t	longest_entry(const ft_field_t *field);
static size_t	longest_description(const ft_table_t *table);
static size_t	longest_explanation(const ft_table_t *table);
static unsigned int column_after(unsigned int column, const char *text);
static unsigned int tab_stop_after(unsigned int width);
static unsigned int widest_zero_rule(const ft_table_t *table);
static unsigned int widest_register_field(const ft_table_t *table);
static void	put_gate_condition(text_t *out, const ft_table_t *table,
		    const ft_view_read_t *read);
static void	put_gate_names(text_t *out, const ft_view_read_t *read);
static void	put_view_bits(text_t *out, const ft_table_t *table,
		    uint32_t view);
static void	put_view_names(text_t *out, const ft_table_t *table,
		    uint32_t view);
static const char *list_separator(uint32_t i, uint32_t count,
		    const char *last);
static const char *field_member(const ft_field_t *field, char *out);
static bool	name_outputs(const char *root, output_t *outputs);
static bool	write_temporary(output_t *output, mode_t mode);
static bool	write_outputs(output_t *outputs);
static void	remove_temporaries(output_t *outputs);
static void	fail(const char *format, ...) CM2_PRINTFLIKE(1, 2)
		    CM2_NORETURN;
static void	usage(void) CM2_NORETURN;

int
main(int argc, char *argv[])
{
	static output_t outputs[OUTPUT_COUNT] = {
		[OUTPUT_BUNDLE_H] = {
			.relative_path = "include/cm2/bundle_gen.h",
			.emit = emit_bundle_header },
		[OUTPUT_MICROWORD_H] = {
			.relative_path = "src/seq/microword_gen.h",
			.emit = emit_microword_header },
		[OUTPUT_MICROWORD_C] = {
			.relative_path = "src/seq/microword_gen.c",
			.emit = emit_microword_source },
		[OUTPUT_FORM_H] = {
			.relative_path = "src/seq/microword_form_gen.h",
			.emit = emit_form_header },
		[OUTPUT_FORM_C] = {
			.relative_path = "src/seq/microword_form_gen.c",
			.emit = emit_form_source },
	};
	ft_table_t *table = NULL;
	ft_error_t error;
	const char *root = NULL, *table_path;
	size_t length;
	char *text = NULL;
	int option, status = 1;

	while ((option = getopt(argc, argv, "o:")) != -1) {
		switch (option) {
		case 'o':
			root = optarg;
			break;
		default:
			usage();
		}
	}
	argc -= optind;
	argv += optind;
	if (root == NULL || argc != 1)
		usage();
	table_path = argv[0];

	/* Nothing is written unless the table is sound and the paths fit. */
	if (!name_outputs(root, outputs))
		goto done;
	if (!read_table_file(table_path, &text, &length))
		goto done;
	table = calloc(1, sizeof(*table));
	if (table == NULL) {
		(void)fprintf(stderr, "microword-gen: out of memory\n");
		goto done;
	}
	if (!ft_read(table_path, text, length, table, &error)) {
		(void)fprintf(stderr, "%s\n", error.message);
		goto done;
	}
	if (!ft_check(table_path, table, &error)) {
		(void)fprintf(stderr, "%s\n", error.message);
		goto done;
	}

	/*
	 * Emit every file into memory, recording the names each one
	 * declares, and refuse the table if two of them meet.
	 */
	for (unsigned int i = 0; i < OUTPUT_COUNT; i++) {
		declarations.emitting = i;
		outputs[i].emit(table, &outputs[i].text);
	}
	if (!check_declarations(table_path, outputs))
		goto done;

	/* Write temporaries, then rename them into place. */
	if (!write_outputs(outputs))
		goto done;
	status = 0;

done:
	free(text);
	free(table);
	for (size_t i = 0; i < OUTPUT_COUNT; i++)
		text_free(&outputs[i].text);
	declared_free(&declarations);
	return (status);
}

/* Read at most one byte more than a table may hold. */
static bool
read_table_file(const char *path, char **text, size_t *length)
{
	FILE *file;
	char *bytes;
	size_t got;

	file = fopen(path, "rb");
	if (file == NULL) {
		(void)fprintf(stderr, "microword-gen: %s: %s\n", path,
		    strerror(errno));
		return (false);
	}
	bytes = malloc(FT_TABLE_MAX_BYTES + 1);
	if (bytes == NULL) {
		(void)fprintf(stderr, "microword-gen: out of memory\n");
		(void)fclose(file);
		return (false);
	}
	got = fread(bytes, 1, FT_TABLE_MAX_BYTES + 1, file);
	if (ferror(file)) {
		(void)fprintf(stderr, "microword-gen: %s: cannot read\n",
		    path);
		(void)fclose(file);
		free(bytes);
		return (false);
	}
	(void)fclose(file);
	*text = bytes;
	*length = got;
	return (true);
}

/* --- include/cm2/bundle_gen.h ----------------------------------------- */

static void
emit_bundle_header(const ft_table_t *table, text_t *out)
{
	const char *guard;

	emit_file_comment(out,
	    "The records of the cycle bundle, one member per member line of "
	    "the field table, in the order of the lines. Each member carries "
	    "a raw value kept zero above its width, and 0 is its idle value. "
	    "A section record holds the cycle fields, from which the array "
	    "computes the decoded cycle without knowing the receiving section; "
	    "the chip select, whose meaning depends on the section; and the "
	    "marks of the recorder members, which are not hardware values "
	    "and which only the inference recorders read. A timing record holds "
	    "what only the cost model reads. The member metadata lets other "
	    "subsystems check themselves against the list.");
	guard = declare(0, "CM2_BUNDLE_GEN_H");
	put(out, "#ifndef %s\n#define %s\n\n", guard, guard);
	put(out, "#include <stdbool.h>\n#include <stddef.h>\n"
	    "#include <stdint.h>\n\n#include <cm2/cdefs.h>\n\n"
	    "CM2_BEGIN_DECLS\n\n");

	emit_record(table, out, "cm2_cycle_fields",
	    "The fields of one section record from which the decoded cycle "
	    "is computed, each kept zero above its width. Compare two sets "
	    "with cm2_cycle_fields_equal(), never with memcmp(), which would "
	    "read padding.", false);
	emit_record(table, out, "cm2_section_record",
	    "One section's array-facing values, as its own sequencer drives "
	    "them, and the marks only the inference recorders read.", true);
	emit_record(table, out, "cm2_timing_record",
	    "What only the cost model reads, from the same word and "
	    "sequencer.", false);
	emit_bit_constants(table, out);
	emit_equality(table, out);

	put(out, "/* Which structure a member belongs to. */\n"
	    "typedef enum cm2_bundle_part {\n"
	    "\t%s,\t\t/* a member of cm2_cycle_fields_t */\n"
	    "\t%s,\t\t/* the record's selection input */\n"
	    "\t%s,\t/* a mark the recorders alone read */\n"
	    "\t%s\t\t/* a member of cm2_timing_record_t */\n"
	    "} %s;\n\n", declare(0, "CM2_BUNDLE_PART_CYCLE"),
	    declare(0, "CM2_BUNDLE_PART_SELECT"),
	    declare(0, "CM2_BUNDLE_PART_RECORDER"),
	    declare(0, "CM2_BUNDLE_PART_TIMING"),
	    declare(0, "cm2_bundle_part_t"));
	put(out, "/* One member, as its member line declares it. */\n"
	    "typedef struct cm2_bundle_member {\n"
	    "\tconst char\t\t*name;\t\t/* the C member name */\n"
	    "\tconst char\t\t*field;\t\t/* the field copied, or NULL */\n"
	    "\tconst char *const\t*bits;\t\t/* names from bit 0, or NULL */\n"
	    "\tcm2_bundle_part_t\t part;\n"
	    "\tuint8_t\t\t\t width;\t\t/* the value is below 2^width */\n"
	    "\tuint8_t\t\t\t nbits;\t\t/* the names in bits */\n"
	    "} %s;\n\n", declare(0, "cm2_bundle_member_t"));
	put(out, "#define %s\t%u\n\n", declare(0, "CM2_BUNDLE_MEMBER_COUNT"),
	    (unsigned int)table->nmembers);
	put(out, "/* The members, in the order of their lines. */\n"
	    "extern const cm2_bundle_member_t\n"
	    "    %s[CM2_BUNDLE_MEMBER_COUNT];\n"
	    "extern const size_t\t%s;\n\n", declare(0, "cm2_bundle_members"),
	    declare(0, "cm2_bundle_member_count"));
	put(out, "CM2_END_DECLS\n\n#endif /* CM2_BUNDLE_GEN_H */\n");
}

/*
 * One record structure: the members member_place() puts in it, in line
 * order, after "fields" when with_fields is set.
 */
static void
emit_record(const ft_table_t *table, text_t *out, const char *tag,
    const char *comment, bool with_fields)
{
	unsigned int widest = with_fields ? sizeof("cm2_cycle_fields_t") - 1 :
	    0;
	unsigned int name_column;

	for (uint32_t m = 0; m < table->nmembers; m++) {
		const ft_member_t *member = &table->members[m];
		unsigned int width;

		if (strcmp(member_place(member).structure, tag) != 0)
			continue;
		width = (unsigned int)strlen(ft_member_type(member->width));
		if (width > widest)
			widest = width;
	}
	name_column = tab_stop_after(TAB_COLUMNS + widest);

	put_comment(out, 0, comment);
	put(out, "typedef struct %s {\n", tag);
	if (with_fields)
		put_declaration(out, "cm2_cycle_fields_t", "fields",
		    name_column);
	for (uint32_t m = 0; m < table->nmembers; m++) {
		const ft_member_t *member = &table->members[m];

		if (strcmp(member_place(member).structure, tag) != 0)
			continue;
		if (member->width == 1)
			put_comment(out, 1, member->text);
		else
			put_commentf(out, 1, "%u bits: %s",
			    (unsigned int)member->width, member->text);
		put_declaration(out, ft_member_type(member->width),
		    member->name, name_column);
	}
	put(out, "} %s;\n\n", declare(0, "%s_t", tag));
}

static member_place_t
member_place(const ft_member_t *member)
{
	switch (member->part) {
	case FT_PART_CYCLE:
		return ((member_place_t){ .structure = "cm2_cycle_fields",
		    .record_type = "cm2_section_record_t",
		    .argument = "record", .prefix = "fields." });
	case FT_PART_SELECT:
	case FT_PART_RECORDER:
		return ((member_place_t){ .structure = "cm2_section_record",
		    .record_type = "cm2_section_record_t",
		    .argument = "record", .prefix = "" });
	case FT_PART_TIMING:
		return ((member_place_t){ .structure = "cm2_timing_record",
		    .record_type = "cm2_timing_record_t",
		    .argument = "timing", .prefix = "", .in_timing = true });
	}
	fail("member %s has no part", member->name);
}

/*
 * CM2_<MEMBER>_<BIT> for the bits= names of each member, and
 * CM2_<MEMBER>_NBITS, how many there are.
 */
static void
emit_bit_constants(const ft_table_t *table, text_t *out)
{
	for (uint32_t m = 0; m < table->nmembers; m++) {
		const ft_member_t *member = &table->members[m];
		char upper[FT_NAME_MAX + 1];
		char count[16];
		unsigned int digits, value_column;

		if (member->nbits == 0)
			continue;
		ft_upper_identifier(member->name, upper);
		value_column = (unsigned int)(sizeof("#define CM2__NBITS") - 1 +
		    strlen(upper));
		for (uint32_t i = 0; i < member->nbits; i++) {
			unsigned int length = (unsigned int)(
			    sizeof("#define CM2__") - 1 + strlen(upper) +
			    strlen(member->bit_names[i]));

			if (length > value_column)
				value_column = length;
		}
		value_column = tab_stop_after(value_column);
		digits = (member->width + 3u) / 4u;
		put(out, "/* The bits of %s, from its bits= list, and their "
		    "count. */\n", member->name);
		for (uint32_t i = 0; i < member->nbits; i++) {
			char bit[FT_NAME_MAX + 1];
			char value[16];

			ft_upper_identifier(member->bit_names[i], bit);
			format_fixed(value, sizeof(value), "0x%0*xu",
			    (int)digits, (unsigned int)(UINT32_C(1) << i));
			put_define(out, declare(member->line, "CM2_%s_%s",
			    upper, bit), value, value_column);
		}
		format_fixed(count, sizeof(count), "%u",
		    (unsigned int)member->nbits);
		put_define(out, declare(member->line, "CM2_%s_NBITS", upper),
		    count, value_column);
		put(out, "\n");
	}
}

/*
 * The comparisons of the three structures, member by member in line
 * order, so a member added to the table is compared without an edit and
 * padding is never read: cm2_cycle_fields_equal(); then
 * cm2_section_record_equal(), its cycle fields through the first, and
 * cm2_timing_record_equal().
 */
static void
emit_equality(const ft_table_t *table, text_t *out)
{
	emit_comparison(table, out, "cm2_cycle_fields",
	    "Whether two sets of cycle fields are equal, compared member by "
	    "member.", NULL);
	emit_comparison(table, out, "cm2_section_record",
	    "Whether two section records are equal: their cycle fields and "
	    "every other member.",
	    "cm2_cycle_fields_equal(&a->fields, &b->fields)");
	emit_comparison(table, out, "cm2_timing_record",
	    "Whether two timing records are equal, compared member by member.",
	    NULL);
}

/*
 * One comparison, <tag>_equal(), of the members member_place() puts in
 * structure tag, after first_term when it is not NULL. A structure with
 * no member to compare compares equal.
 */
static void
emit_comparison(const ft_table_t *table, text_t *out, const char *tag,
    const char *comment, const char *first_term)
{
	bool first = true;

	put_comment(out, 0, comment);
	put(out, "static inline bool\n%s(const %s_t *a,\n"
	    "    const %s_t *b)\n{\n\treturn (", declare(0, "%s_equal", tag),
	    tag, tag);
	if (first_term != NULL) {
		put(out, "%s", first_term);
		first = false;
	}
	for (uint32_t m = 0; m < table->nmembers; m++) {
		const ft_member_t *member = &table->members[m];

		if (strcmp(member_place(member).structure, tag) != 0)
			continue;
		if (!first)
			put(out, " &&\n\t    ");
		put(out, "a->%s == b->%s", member->name, member->name);
		first = false;
	}
	if (first)
		put(out, "true");
	put(out, ");\n}\n\n");
}

/* --- src/seq/microword_gen.h ------------------------------------------- */

static void
emit_microword_header(const ft_table_t *table, text_t *out)
{
	unsigned int reserved_width = widest_zero_rule(table);
	const char *guard;

	emit_file_comment(out,
	    "The decoded microword: one member per field of the field table, "
	    "the word's faults, the field identifiers and code constants "
	    "through which hand-written code names fields and codes, and the "
	    "metadata of the fields and rules.");
	guard = declare(0, "CM2_SEQ_MICROWORD_GEN_H");
	put(out, "#ifndef %s\n#define %s\n\n"
	    "#include <stdbool.h>\n#include <stdint.h>\n\n"
	    "#include <cm2/microcode.h>\n\n", guard, guard);

	put(out, "/* The fields, in table order; MICROWORD_FIELD_COUNT is "
	    "their number. */\ntypedef enum microword_field_id {\n");
	for (uint32_t f = 0; f < table->nfields; f++) {
		char upper[FT_NAME_MAX + 1];

		ft_upper_identifier(table->fields[f].name, upper);
		put(out, "\t%s,\n", declare(table->fields[f].line,
		    "MICROWORD_FIELD_%s", upper));
	}
	put(out, "\t%s\n} %s;\n\n", declare(0, "MICROWORD_FIELD_COUNT"),
	    declare(0, "microword_field_id_t"));

	put(out, "/* The rules that make a word undefined, in table order. "
	    "*/\n");
	put(out, "#define %s\t%u\n", declare(0, "MICROWORD_ZERO_RULE_COUNT"),
	    (unsigned int)table->nzero_rules);
	put(out, "#define %s\t%u\n",
	    declare(0, "MICROWORD_REQUIRES_RULE_COUNT"),
	    (unsigned int)table->nrequires_rules);
	put(out, "/* Array sizes for them: C has no empty arrays. */\n");
	put(out, "#define %s\t%u\n", declare(0, "MICROWORD_ZERO_RULE_SLOTS"),
	    table->nzero_rules > 0 ? (unsigned int)table->nzero_rules : 1u);
	put(out, "#define %s\t%u\n\n",
	    declare(0, "MICROWORD_REQUIRES_RULE_SLOTS"),
	    table->nrequires_rules > 0 ?
	    (unsigned int)table->nrequires_rules : 1u);

	put_comment(out, 0,
	    "What a microword holds that the sources do not define. Bits are "
	    "numbered by field identifier and by rule, in table order. An "
	    "undefined code, a set reserved bit or a broken rule makes the "
	    "word undefined; even parity is a condition the board's checker "
	    "detects whatever the word holds.");
	put(out, "typedef struct microword_faults {\n"
	    "\t/* bit f: present enum field f holds a value without a code */\n"
	    "\tuint64_t\tundefined;\n"
	    "\t/* zero rule r: its bits when its condition holds, else 0 */\n"
	    "\t%s\t\treserved_bits[MICROWORD_ZERO_RULE_SLOTS];\n"
	    "\tuint8_t\t\treserved;\t"
	    "/* bit r: zero rule r finds a set bit */\n"
	    "\tuint8_t\t\tbroken;\t\t/* bit c: requires rule c fails */\n"
	    "\tbool\t\teven_parity;\t/* the 128 bits have even parity */\n"
	    "} %s;\n\n", ft_field_type(reserved_width),
	    declare(0, "microword_faults_t"));

	emit_decoded_word(table, out);

	put(out, "typedef enum microword_field_kind {\n"
	    "\t%s,\t\t/* only the listed codes are defined */\n"
	    "\t%s,\t\t/* every value is meaningful */\n"
	    "\t%s,\t\t/* no function is known */\n"
	    "\t%s\t\t/* makes the word's parity odd */\n"
	    "} %s;\n\n", declare(0, "MICROWORD_KIND_ENUM"),
	    declare(0, "MICROWORD_KIND_NUMBER"),
	    declare(0, "MICROWORD_KIND_SPARE"),
	    declare(0, "MICROWORD_KIND_PARITY"),
	    declare(0, "microword_field_kind_t"));
	put(out, "/* A defined code of an enum field. */\n"
	    "typedef struct microword_code {\n"
	    "\tconst char\t*name;\t\t/* the assembler's mnemonic */\n"
	    "\tuint32_t\t value;\n"
	    "} %s;\n\n", declare(0, "microword_code_t"));
	put(out, "/* What the table says about one field. */\n"
	    "typedef struct microword_field_info {\n"
	    "\tconst char\t\t*name;\t\t/* the assembler's identifier */\n"
	    "\tconst microword_code_t\t*codes;\t\t"
	    "/* ascending; NULL if none */\n"
	    "\tuint32_t\t\t ncodes;\n"
	    "\t/* MICROWORD_FIELD_COUNT when the field is present in every "
	    "word. */\n"
	    "\tmicroword_field_id_t\t selector;\n"
	    "\t/* bit v: the field is present when the selector holds v */\n"
	    "\tuint32_t\t\t selector_values;\n"
	    "\tmicroword_field_kind_t\t kind;\n"
	    "\tuint8_t\t\t\t bit;\t\t/* lowest bit, 0-127 */\n"
	    "\tuint8_t\t\t\t width;\t\t/* 1-32 */\n"
	    "\tbool\t\t\t shown_when_zero;\t/* show=always */\n"
	    "} %s;\n\n", declare(0, "microword_field_info_t"));
	put(out, "/* A zero rule: bits first..last must be 0 under the "
	    "condition. */\n"
	    "typedef struct microword_zero_rule {\n"
	    "\tmicroword_field_id_t\tselector;\n"
	    "\t/* bit v: the rule applies when the selector holds v */\n"
	    "\tuint32_t\t\tselector_values;\n"
	    "\tuint8_t\t\t\tfirst;\n"
	    "\tuint8_t\t\t\tlast;\n"
	    "} %s;\n\n", declare(0, "microword_zero_rule_t"));
	put(out, "/*\n"
	    " * A requires rule: when the premise field holds one of its "
	    "values, the\n"
	    " * consequence field must hold one of the allowed values. Both "
	    "lists\n"
	    " * are ascending and without repeats.\n"
	    " */\n"
	    "typedef struct microword_requires_rule {\n"
	    "\tconst uint32_t\t\t*premise_values;\n"
	    "\tconst uint32_t\t\t*allowed_values;\n"
	    "\tmicroword_field_id_t\t premise;\n"
	    "\tmicroword_field_id_t\t consequence;\n"
	    "\tuint32_t\t\t npremise_values;\n"
	    "\tuint32_t\t\t nallowed_values;\n"
	    "} %s;\n\n", declare(0, "microword_requires_rule_t"));
	put(out, "extern const microword_field_info_t\n"
	    "    %s[MICROWORD_FIELD_COUNT];\n"
	    "extern const microword_zero_rule_t\n"
	    "    %s[MICROWORD_ZERO_RULE_SLOTS];\n"
	    "extern const microword_requires_rule_t\n"
	    "    %s[MICROWORD_REQUIRES_RULE_SLOTS];\n\n",
	    declare(0, "microword_fields"), declare(0, "microword_zero_rules"),
	    declare(0, "microword_requires_rules"));

	emit_code_constants(table, out);

	put(out, "/* Ticks per CLK-CNTL code, from the codes' ticks= "
	    "attributes; 0: undefined. */\n");
	put(out, "#define %s\t%u\n", declare(0, "MICROWORD_CLK_CNTL_VALUES"),
	    (unsigned int)(1u << table->fields[table->clk_cntl_field].width));
	put(out, "extern const uint8_t\t%s[MICROWORD_CLK_CNTL_VALUES];\n\n",
	    declare(0, "microword_clk_cntl_ticks"));

	put(out, "/*\n * The longest text microword_describe() and "
	    "microword_explain() can\n * produce for any word, not counting "
	    "the NUL.\n */\n");
	put(out, "#define %s\t%zu\n", declare(0, "MICROWORD_DESCRIBE_LONGEST"),
	    longest_description(table));
	put(out, "#define %s\t%zu\n\n", declare(0, "MICROWORD_EXPLAIN_LONGEST"),
	    longest_explanation(table));

	put(out, "/* Decode raw into *w: every field and every fault. Cannot "
	    "fail. */\n"
	    "void\t\t%s(const cm2_microword_t *raw,\n"
	    "\t\t    microword_t *w);\n\n"
	    "/* The value of field id in *w; 0 for a field absent from the "
	    "word. */\n"
	    "uint32_t\t%s(const microword_t *w,\n"
	    "\t\t    microword_field_id_t id);\n\n",
	    declare(0, "microword_decode"),
	    declare(0, "microword_field_value"));
	emit_reads_declarations(table, out);
	put(out, "#endif /* CM2_SEQ_MICROWORD_GEN_H */\n");
}

/*
 * The read sets: one MICROWORD_VIEW_ bit per view member the table names,
 * microword_reads_t and microword_reads().
 */
static void
emit_reads_declarations(const ft_table_t *table, text_t *out)
{
	unsigned int value_column = view_constant_column(table);

	put_comment(out, 0,
	    "The members of the datapath view that formation reads, one bit "
	    "each, in the order the member lines first name them: those a "
	    "view member copies and those a formed member's view= list "
	    "names.");
	for (uint32_t v = 0; v < table->nview_members; v++) {
		char upper[FT_NAME_MAX + 1], value[16];
		const char *name;

		ft_upper_identifier(table->view_members[v], upper);
		name = declare(table->view_member_lines[v], "MICROWORD_VIEW_%s",
		    upper);
		format_fixed(value, sizeof(value), "0x%08xu",
		    (unsigned int)(UINT32_C(1) << v));
		put_define(out, name, value, value_column);
	}
	put(out, "#define %s\t%u\n", declare(0, "MICROWORD_VIEW_COUNT"),
	    (unsigned int)table->nview_members);
	put(out, "/* The size of microword_view_names[]: C has no empty "
	    "arrays. */\n");
	put(out, "#define %s\t%u\n\n", declare(0, "MICROWORD_VIEW_SLOTS"),
	    table->nview_members > 0 ? (unsigned int)table->nview_members :
	    1u);
	put(out, "/* The view members' names, by bit of the view mask. */\n"
	    "extern const char *const\t%s[MICROWORD_VIEW_SLOTS];\n\n",
	    declare(0, "microword_view_names"));

	put_comment(out, 0,
	    "What a word reads beyond its own bits, from the read-set "
	    "attributes of the field table. Conservative: a word reads "
	    "nothing the set does not name.");
	put(out, "typedef struct microword_reads {\n"
	    "\t/* bit x: register x, which a reads=registers field names */\n"
	    "\tuint64_t\tregisters;\n"
	    "\tuint32_t\tview;\t\t/* MICROWORD_VIEW_ bits formation reads */\n"
	    "\t/* a reads=status code: the status the word before latched */\n"
	    "\tbool\t\tstatus;\n"
	    "\t/* a uses=pm code: it reads, loads, clears or counts it */\n"
	    "\tbool\t\tperf_monitor;\n"
	    "} %s;\n\n", declare(0, "microword_reads_t"));
	put(out, "/* Fill *reads with what the word reads. Cannot fail. */\n"
	    "void\t\t%s(const microword_t *w,\n"
	    "\t\t    microword_reads_t *reads);\n\n",
	    declare(0, "microword_reads"));
	if (written_register_field(table) == NULL)
		return;
	put_comment(out, 0,
	    "The register a word's ALU writes when it writes the register "
	    "file: the writes=registers field, which the generator requires "
	    "to read registers too, so microword_reads() always names it.");
	put(out, "uint32_t\t%s(const microword_t *w);\n\n",
	    declare(0, "microword_written_register"));
}

/* The writes=registers field, or NULL when the table has none. */
static const ft_field_t *
written_register_field(const ft_table_t *table)
{
	for (uint32_t f = 0; f < table->nfields; f++) {
		if (table->fields[f].writes_registers)
			return (&table->fields[f]);
	}
	return (NULL);
}

/* The column of the values of the MICROWORD_VIEW_ constants. */
static unsigned int
view_constant_column(const ft_table_t *table)
{
	unsigned int widest = 0;

	for (uint32_t v = 0; v < table->nview_members; v++) {
		unsigned int length = (unsigned int)(
		    sizeof("#define MICROWORD_VIEW_") - 1 +
		    strlen(table->view_members[v]));

		if (length > widest)
			widest = length;
	}
	return (tab_stop_after(widest));
}

static void
emit_decoded_word(const ft_table_t *table, text_t *out)
{
	put_comment(out, 0,
	    "A decoded microword: one member per field of the field table, in "
	    "table order, each zero-extended from its bits; a field absent "
	    "under its selector's value holds 0. Produced only by "
	    "microword_decode().");
	put(out, "typedef struct microword {\n");
	for (uint32_t f = 0; f < table->nfields; f++) {
		const ft_field_t *field = &table->fields[f];
		char member[FT_NAME_MAX + 1];
		unsigned int last = field->bit + field->width - 1u;
		text_t note = { 0 };

		if (field->width == 1)
			put(&note, "%s, bit %u", field->name,
			    (unsigned int)field->bit);
		else
			put(&note, "%s, bits %u-%u", field->name,
			    (unsigned int)field->bit, last);
		if (field->has_condition) {
			put(&note, ", when %s is ",
			    field->condition.field_name);
			put_values(&note, &field->condition);
		}
		put_comment(out, 1, text_string(&note));
		text_free(&note);
		put_declaration(out, ft_field_type(field->width),
		    field_member(field, member), 3 * TAB_COLUMNS);
	}
	put_declaration(out, "microword_faults_t", "faults", 3 * TAB_COLUMNS);
	put(out, "} %s;\n\n", declare(0, "microword_t"));
}

static void
emit_code_constants(const ft_table_t *table, text_t *out)
{
	put(out, "/*\n * A code value per enum field and code: MICROWORD_ and "
	    "the field and\n * code names, with \"-\" as \"_\".\n */\n");
	for (uint32_t f = 0; f < table->nfields; f++) {
		const ft_field_t *field = &table->fields[f];
		char upper[FT_NAME_MAX + 1];
		unsigned int value_column = 0;

		if (field->ncodes == 0)
			continue;
		ft_upper_identifier(field->name, upper);
		for (uint32_t c = 0; c < field->ncodes; c++) {
			unsigned int length = (unsigned int)(
			    sizeof("#define MICROWORD__") - 1 + strlen(upper) +
			    strlen(field->codes[c].name));

			if (length > value_column)
				value_column = length;
		}
		value_column = tab_stop_after(value_column);
		put(out, "/* %s */\n", field->name);
		for (uint32_t c = 0; c < field->ncodes; c++) {
			char code[FT_NAME_MAX + 1];
			char value[16];

			ft_upper_identifier(field->codes[c].name, code);
			format_fixed(value, sizeof(value), "%u",
			    (unsigned int)field->codes[c].value);
			put_define(out, declare(field->line, "MICROWORD_%s_%s",
			    upper, code), value, value_column);
		}
		put(out, "\n");
	}
}

/* --- src/seq/microword_gen.c ------------------------------------------- */

static void
emit_microword_source(const ft_table_t *table, text_t *out)
{
	emit_file_comment(out,
	    "The microword decoder and the metadata of the fields, codes and "
	    "rules. The decoder is straight-line code: it zeroes the word, "
	    "extracts each field present in every word with a constant shift "
	    "and mask, extracts each conditional field only when its "
	    "selector's value is one of the condition's, tests each rule, and "
	    "folds the 128 bits into the parity bit. Every table indexed by a "
	    "field value has an entry for each value the field can hold.");
	put(out, "#include <stdbool.h>\n#include <stdint.h>\n"
	    "#include <strings.h>\n\n#include <cm2/cdefs.h>\n"
	    "#include <cm2/microcode.h>\n\n#include \"core/internal.h\"\n"
	    "#include \"seq/microword_gen.h\"\n\n");
	put(out, "/* The fault masks have one bit per field and per rule. */\n"
	    "_Static_assert(MICROWORD_FIELD_COUNT <= %d,\n"
	    "    \"faults.undefined has a bit per field\");\n"
	    "_Static_assert(MICROWORD_ZERO_RULE_COUNT <= %d,\n"
	    "    \"faults.reserved has a bit per zero rule\");\n"
	    "_Static_assert(MICROWORD_REQUIRES_RULE_COUNT <= %d,\n"
	    "    \"faults.broken has a bit per requires rule\");\n\n",
	    UNDEFINED_BITS, FT_MAX_ZERO_RULES, FT_MAX_REQUIRES_RULES);
	put(out, "/* A buffer of CM2_MICROWORD_TEXT_MAX bytes holds either "
	    "text whole. */\n"
	    "_Static_assert(MICROWORD_DESCRIBE_LONGEST < "
	    "CM2_MICROWORD_TEXT_MAX,\n"
	    "    \"a description fits CM2_MICROWORD_TEXT_MAX\");\n"
	    "_Static_assert(MICROWORD_EXPLAIN_LONGEST < "
	    "CM2_MICROWORD_TEXT_MAX,\n"
	    "    \"an explanation fits CM2_MICROWORD_TEXT_MAX\");\n\n");

	emit_code_tables(table, out);
	emit_field_infos(table, out);
	emit_rule_infos(table, out);
	emit_ticks(table, out);
	emit_decoder(table, out);
	emit_field_value(table, out);
	emit_reads(table, out);
}

/* Each enum's code list and, where values are undefined, its table. */
static void
emit_code_tables(const ft_table_t *table, text_t *out)
{
	for (uint32_t f = 0; f < table->nfields; f++) {
		const ft_field_t *field = &table->fields[f];
		char member[FT_NAME_MAX + 1], upper[FT_NAME_MAX + 1];
		uint32_t values;
		unsigned int column;

		if (field->kind != FT_KIND_ENUM)
			continue;
		/* An enum is at most 8 bits wide (ft_check()). */
		values = UINT32_C(1) << field->width;
		field_member(field, member);
		ft_upper_identifier(field->name, upper);
		put(out, "/* The codes of %s, ascending by value. */\n",
		    field->name);
		put(out, "static const microword_code_t %s[] = {\n",
		    declare(field->line, "%s_codes", member));
		for (uint32_t c = 0; c < field->ncodes; c++) {
			char code[FT_NAME_MAX + 1];

			ft_upper_identifier(field->codes[c].name, code);
			put_statementf(out, 1, "{ \"%s\", MICROWORD_%s_%s },",
			    field->codes[c].name, upper, code);
		}
		put(out, "};\n\n");

		if (field->ncodes == values)
			continue;
		put(out, "/* Whether each value of %s has a code. */\n",
		    field->name);
		put(out, "static const bool %s[] = {\n\t",
		    declare(field->line, "%s_defined", member));
		column = TAB_COLUMNS;
		for (uint32_t v = 0, c = 0; v < values; v++) {
			bool defined = c < field->ncodes &&
			    field->codes[c].value == v;
			const char *entry = defined ? "true," : "false,";

			if (defined)
				c++;
			if (v > 0) {
				if (column + 1 + strlen(entry) > 72) {
					put(out, "\n\t");
					column = TAB_COLUMNS;
				} else {
					put(out, " ");
					column++;
				}
			}
			put(out, "%s", entry);
			column += (unsigned int)strlen(entry);
		}
		put(out, "\n};\n_Static_assert(CM2_NITEMS(%s_defined) == %u,\n"
		    "    \"one entry per value of %s\");\n\n", member,
		    (unsigned int)values, field->name);
	}
}

static void
emit_field_infos(const ft_table_t *table, text_t *out)
{
	static const char *const kinds[] = {
		[FT_KIND_ENUM] = "MICROWORD_KIND_ENUM",
		[FT_KIND_NUMBER] = "MICROWORD_KIND_NUMBER",
		[FT_KIND_SPARE] = "MICROWORD_KIND_SPARE",
		[FT_KIND_PARITY] = "MICROWORD_KIND_PARITY",
	};

	put(out, "const microword_field_info_t "
	    "microword_fields[MICROWORD_FIELD_COUNT] = {\n");
	for (uint32_t f = 0; f < table->nfields; f++) {
		const ft_field_t *field = &table->fields[f];
		char member[FT_NAME_MAX + 1], upper[FT_NAME_MAX + 1];
		uint32_t selector_values = 0;

		field_member(field, member);
		ft_upper_identifier(field->name, upper);
		put(out, "\t[MICROWORD_FIELD_%s] = {\n", upper);
		put(out, "\t\t.name = \"%s\",\n", field->name);
		if (field->kind == FT_KIND_ENUM) {
			put(out, "\t\t.codes = %s_codes,\n", member);
			put(out, "\t\t.ncodes = CM2_NITEMS(%s_codes),\n",
			    member);
		} else {
			put(out, "\t\t.codes = NULL,\n\t\t.ncodes = 0,\n");
		}
		if (field->has_condition) {
			char selector[FT_NAME_MAX + 1];

			ft_upper_identifier(field->condition.field_name,
			    selector);
			for (uint32_t v = 0; v < field->condition.nvalues; v++)
				selector_values |=
				    UINT32_C(1) << field->condition.values[v];
			put(out, "\t\t.selector = MICROWORD_FIELD_%s,\n",
			    selector);
		} else {
			put(out, "\t\t.selector = MICROWORD_FIELD_COUNT,\n");
		}
		put(out, "\t\t.selector_values = 0x%02xu,\n",
		    (unsigned int)selector_values);
		put(out, "\t\t.kind = %s,\n", kinds[field->kind]);
		put(out, "\t\t.bit = %u,\n\t\t.width = %u,\n",
		    (unsigned int)field->bit, (unsigned int)field->width);
		put(out, "\t\t.shown_when_zero = %s,\n\t},\n",
		    field->show_always ? "true" : "false");
	}
	put(out, "};\n\n");
}

static void
emit_rule_infos(const ft_table_t *table, text_t *out)
{
	uint32_t values[FT_MAX_VALUES];

	put(out, "const microword_zero_rule_t "
	    "microword_zero_rules[MICROWORD_ZERO_RULE_SLOTS] = {\n");
	if (table->nzero_rules == 0)
		put(out, "\t/* No zero rule: this entry is never read. */\n"
		    "\t{ .selector = MICROWORD_FIELD_COUNT },\n");
	for (uint32_t r = 0; r < table->nzero_rules; r++) {
		const ft_zero_rule_t *rule = &table->zero_rules[r];
		char selector[FT_NAME_MAX + 1];
		uint32_t selector_values = 0;

		ft_upper_identifier(rule->condition.field_name, selector);
		for (uint32_t v = 0; v < rule->condition.nvalues; v++)
			selector_values |= UINT32_C(1) <<
			    rule->condition.values[v];
		put(out, "\t{\n\t\t.selector = MICROWORD_FIELD_%s,\n"
		    "\t\t.selector_values = 0x%02xu,\n"
		    "\t\t.first = %u,\n\t\t.last = %u,\n\t},\n", selector,
		    (unsigned int)selector_values, (unsigned int)rule->first,
		    (unsigned int)rule->last);
	}
	put(out, "};\n\n");

	for (uint32_t r = 0; r < table->nrequires_rules; r++) {
		const ft_requires_rule_t *rule = &table->requires_rules[r];
		const ft_selection_t *lists[2] = { &rule->premise,
		    &rule->consequence };
		const char *names[2] = { "premise", "allowed" };

		for (int i = 0; i < 2; i++) {
			size_t count = sorted_values(lists[i], values);

			put(out, "static const uint32_t %s[] = { ",
			    declare(rule->line, "requires_%u_%s",
			    (unsigned int)r, names[i]));
			for (size_t v = 0; v < count; v++)
				put(out, "%s%u", v > 0 ? ", " : "",
				    (unsigned int)values[v]);
			put(out, " };\n");
		}
	}
	if (table->nrequires_rules > 0)
		put(out, "\n");
	put(out, "const microword_requires_rule_t\n"
	    "    microword_requires_rules[MICROWORD_REQUIRES_RULE_SLOTS] = "
	    "{\n");
	if (table->nrequires_rules == 0)
		put(out, "\t/* No requires rule: this entry is never read. */\n"
		    "\t{ .premise = MICROWORD_FIELD_COUNT,\n"
		    "\t    .consequence = MICROWORD_FIELD_COUNT },\n");
	for (uint32_t r = 0; r < table->nrequires_rules; r++) {
		const ft_requires_rule_t *rule = &table->requires_rules[r];
		char premise[FT_NAME_MAX + 1], consequence[FT_NAME_MAX + 1];

		ft_upper_identifier(rule->premise.field_name, premise);
		ft_upper_identifier(rule->consequence.field_name, consequence);
		put(out, "\t{\n\t\t.premise_values = requires_%u_premise,\n"
		    "\t\t.allowed_values = requires_%u_allowed,\n"
		    "\t\t.premise = MICROWORD_FIELD_%s,\n"
		    "\t\t.consequence = MICROWORD_FIELD_%s,\n"
		    "\t\t.npremise_values = CM2_NITEMS(requires_%u_premise),\n"
		    "\t\t.nallowed_values = CM2_NITEMS(requires_%u_allowed),\n"
		    "\t},\n", (unsigned int)r, (unsigned int)r, premise,
		    consequence, (unsigned int)r, (unsigned int)r);
	}
	put(out, "};\n\n");
}

static void
emit_ticks(const ft_table_t *table, text_t *out)
{
	const ft_field_t *clk = &table->fields[table->clk_cntl_field];
	uint32_t values = UINT32_C(1) << clk->width;

	put(out, "const uint8_t "
	    "microword_clk_cntl_ticks[MICROWORD_CLK_CNTL_VALUES] = {\n");
	for (uint32_t v = 0; v < values; v++) {
		uint32_t ticks = 0;
		const char *name = NULL;

		for (uint32_t c = 0; c < clk->ncodes; c++) {
			if (clk->codes[c].value == v) {
				ticks = clk->codes[c].ticks;
				name = clk->codes[c].name;
			}
		}
		if (name != NULL)
			put(out, "\t[%u] = %u,\t/* %s */\n", (unsigned int)v,
			    (unsigned int)ticks, name);
		else
			put(out, "\t[%u] = 0,\n", (unsigned int)v);
	}
	put(out, "};\n\n");
}

/*
 * microword_decode(): zero, the fields present in every word (selectors
 * among them), the conditional fields under their conditions, the
 * undefined codes, the zero rules, the requires rules, the parity.
 */
static void
emit_decoder(const ft_table_t *table, text_t *out)
{
	put(out, "void\nmicroword_decode(const cm2_microword_t *raw, "
	    "microword_t *w)\n{\n\tuint32_t parity;\n\n"
	    "\tbzero(w, sizeof(*w));\n\n");

	put(out, "\t/* The fields present in every word. */\n");
	for (uint32_t f = 0; f < table->nfields; f++) {
		const ft_field_t *field = &table->fields[f];
		char member[FT_NAME_MAX + 1];
		text_t extraction = { 0 };

		if (field->has_condition)
			continue;
		put_extraction(&extraction, field);
		put_statementf(out, 1, "w->%s = %s;",
		    field_member(field, member), text_string(&extraction));
		text_free(&extraction);
	}

	put(out, "\n\t/* The fields present under some values of their "
	    "selector. */\n");
	for (uint32_t f = 0; f < table->nfields; f++) {
		const ft_field_t *field = &table->fields[f];
		char member[FT_NAME_MAX + 1];
		text_t condition = { 0 }, extraction = { 0 };

		if (!field->has_condition)
			continue;
		put_condition(&condition, table, &field->condition);
		put_extraction(&extraction, field);
		put(out, "\t/* %s */\n", field->name);
		put_statementf(out, 1, "if (%s)", text_string(&condition));
		put_statementf(out, 2, "w->%s = %s;",
		    field_member(field, member), text_string(&extraction));
		text_free(&condition);
		text_free(&extraction);
	}

	put(out, "\n\t/* Enum values without a code, where the field is "
	    "present. */\n");
	for (uint32_t f = 0; f < table->nfields; f++)
		emit_undefined_check(table, out, f);

	put(out, "\n\t/* Zero rules: the reserved bits, under their "
	    "condition. */\n");
	for (uint32_t r = 0; r < table->nzero_rules; r++) {
		const ft_zero_rule_t *rule = &table->zero_rules[r];
		ft_field_t bits = { .bit = rule->first,
		    .width = (uint8_t)(rule->last - rule->first + 1) };
		text_t note = { 0 }, condition = { 0 }, extraction = { 0 };

		if (rule->first == rule->last)
			put(&note, "Rule %u: bit %u when %s is ",
			    (unsigned int)r, (unsigned int)rule->first,
			    rule->condition.field_name);
		else
			put(&note, "Rule %u: bits %u-%u when %s is ",
			    (unsigned int)r, (unsigned int)rule->first,
			    (unsigned int)rule->last,
			    rule->condition.field_name);
		put_values(&note, &rule->condition);
		put_condition(&condition, table, &rule->condition);
		/* No rule is wider than an element of reserved_bits. */
		put_extraction(&extraction, &bits);
		put_comment(out, 1, text_string(&note));
		put_statementf(out, 1, "if (%s)", text_string(&condition));
		put_statementf(out, 2, "w->faults.reserved_bits[%u] = %s;",
		    (unsigned int)r, text_string(&extraction));
		text_free(&note);
		text_free(&condition);
		text_free(&extraction);
	}
	for (uint32_t r = 0; r < table->nzero_rules; r++)
		put(out, "\tif (w->faults.reserved_bits[%u] != 0)\n"
		    "\t\tw->faults.reserved |= 0x%02xu;\n", (unsigned int)r,
		    (unsigned int)(1u << r));

	put(out, "\n\t/* Requires rules: a premise whose consequence does not "
	    "hold. */\n");
	for (uint32_t r = 0; r < table->nrequires_rules; r++) {
		const ft_requires_rule_t *rule = &table->requires_rules[r];
		text_t note = { 0 }, premise = { 0 }, consequence = { 0 };

		put(&note, "Rule %u: %s ", (unsigned int)r,
		    rule->premise.field_name);
		put_values(&note, &rule->premise);
		put(&note, " requires %s ", rule->consequence.field_name);
		put_values(&note, &rule->consequence);
		put_condition(&premise, table, &rule->premise);
		put_condition(&consequence, table, &rule->consequence);
		put_comment(out, 1, text_string(&note));
		put_statementf(out, 1, "if ((%s) &&\n!(%s))",
		    text_string(&premise), text_string(&consequence));
		text_free(&note);
		text_free(&premise);
		text_free(&consequence);
		put(out, "\t\tw->faults.broken |= 0x%02xu;\n",
		    (unsigned int)(1u << r));
	}

	put(out, "\n\t/* The parity of all 128 bits, folded into bit 0. */\n"
	    "\tparity = raw->word[0] ^ raw->word[1] ^ raw->word[2] ^ "
	    "raw->word[3];\n"
	    "\tparity ^= parity >> 16;\n\tparity ^= parity >> 8;\n"
	    "\tparity ^= parity >> 4;\n\tparity ^= parity >> 2;\n"
	    "\tparity ^= parity >> 1;\n"
	    "\tw->faults.even_parity = (parity & 0x1u) == 0;\n}\n\n");
}

static void
emit_undefined_check(const ft_table_t *table, text_t *out, uint32_t f)
{
	const ft_field_t *field = &table->fields[f];
	char member[FT_NAME_MAX + 1], upper[FT_NAME_MAX + 1];

	if (field->kind != FT_KIND_ENUM ||
	    field->ncodes == (UINT32_C(1) << field->width))
		return;
	field_member(field, member);
	ft_upper_identifier(field->name, upper);
	if (field->has_condition) {
		text_t condition = { 0 };

		put_condition(&condition, table, &field->condition);
		put_statementf(out, 1, "if ((%s) &&\n!%s_defined[w->%s])",
		    text_string(&condition), member, member);
		text_free(&condition);
	} else {
		put_statementf(out, 1, "if (!%s_defined[w->%s])", member,
		    member);
	}
	put_statementf(out, 2, "w->faults.undefined |= "
	    "UINT64_C(1) << MICROWORD_FIELD_%s;", upper);
}

static void
emit_field_value(const ft_table_t *table, text_t *out)
{
	put(out, "uint32_t\nmicroword_field_value(const microword_t *w, "
	    "microword_field_id_t id)\n{\n\tswitch (id) {\n");
	for (uint32_t f = 0; f < table->nfields; f++) {
		char member[FT_NAME_MAX + 1], upper[FT_NAME_MAX + 1];

		ft_upper_identifier(table->fields[f].name, upper);
		put(out, "\tcase MICROWORD_FIELD_%s:\n\t\treturn (w->%s);\n",
		    upper, field_member(&table->fields[f], member));
	}
	put(out, "\tcase MICROWORD_FIELD_COUNT:\n\t\tbreak;\n\t}\n"
	    "\tcm2_fatal(\"microword field %%d out of range\", (int)id);\n"
	    "}\n");
}

/*
 * The view members' names and microword_reads(). The function sets the
 * registers the reads=registers fields name, through a table, so that no
 * shift depends on the word; the flags of the reads=status and uses=pm
 * codes, by comparing each such field with its codes; and the view
 * members each member's value depends on, those without a gate in every
 * word and the others when a gate field is nonzero.
 */
static void
emit_reads(const ft_table_t *table, text_t *out)
{
	put(out, "\nconst char *const "
	    "microword_view_names[MICROWORD_VIEW_SLOTS] = {\n");
	if (table->nview_members == 0)
		put(out, "\t/* No view member: this entry is never read. */\n"
		    "\tNULL,\n");
	for (uint32_t v = 0; v < table->nview_members; v++)
		put(out, "\t\"%s\",\n", table->view_members[v]);
	put(out, "};\n\n");

	emit_register_bits(table, out);

	/* A table whose read sets do not depend on the word leaves it unused. */
	put(out, "void\nmicroword_reads(const microword_t *w%s, "
	    "microword_reads_t *reads)\n{\n\tbzero(reads, sizeof(*reads));\n",
	    reads_test_word(table) ? "" : " CM2_UNUSED");
	if (widest_register_field(table) > 0) {
		put(out, "\n\t/* The registers the reads=registers fields "
		    "name. */\n");
		for (uint32_t f = 0; f < table->nfields; f++) {
			char member[FT_NAME_MAX + 1];

			if (!table->fields[f].reads_registers)
				continue;
			put_statementf(out, 1, "reads->registers |= "
			    "register_bits[w->%s];",
			    field_member(&table->fields[f], member));
		}
	}
	emit_code_reads(table, out, code_reads_status,
	    "The codes that test the status the word before latched.",
	    "reads->status = true;");
	emit_code_reads(table, out, code_uses_pm,
	    "The codes that read, load, clear or count the performance "
	    "monitor.", "reads->perf_monitor = true;");
	emit_view_reads(table, out);
	put(out, "}\n");
	emit_written_register(table, out);
}

/* microword_written_register(): the writes=registers field's value. */
static void
emit_written_register(const ft_table_t *table, text_t *out)
{
	const ft_field_t *writer = written_register_field(table);
	char member[FT_NAME_MAX + 1];

	if (writer == NULL)
		return;
	put(out, "\nuint32_t\nmicroword_written_register(const microword_t *w)"
	    "\n{\n\treturn (w->%s);\n}\n", field_member(writer, member));
}

/*
 * The table through which microword_reads() turns a register number into
 * its bit of the register set: an entry for every value the widest
 * reads=registers field can hold, so every field value indexes it, each a
 * constant shift. Nothing when no field reads registers.
 */
static void
emit_register_bits(const ft_table_t *table, text_t *out)
{
	unsigned int width = widest_register_field(table);
	uint32_t entries;

	if (width == 0)
		return;
	/* The field is at most 6 bits wide (ft_check()). */
	entries = UINT32_C(1) << width;
	put_comment(out, 0,
	    "Register v's bit of the register set, for each value v a "
	    "reads=registers field can hold.");
	put(out, "static const uint64_t %s[] = {\n",
	    declare(0, "register_bits"));
	for (uint32_t v = 0; v < entries; v++) {
		bool line_start = v % 4 == 0, line_end = v % 4 == 3 ||
		    v + 1 == entries;

		put(out, "%sUINT64_C(1) << %u,%s", line_start ? "\t" : " ",
		    (unsigned int)v, line_end ? "\n" : "");
	}
	put(out, "};\n_Static_assert(CM2_NITEMS(register_bits) == %u,\n"
	    "    \"one entry per value of a %u-bit register field\");\n\n",
	    (unsigned int)entries, width);
}

/*
 * One test per field that has codes with the attribute: the field
 * compared with each such code, in value order, and the action when one
 * matches. A conditional field decodes to 0 where it is absent, so the
 * test of a code of value 0 can only name more than the word reads.
 */
static void
emit_code_reads(const ft_table_t *table, text_t *out,
    code_test_t *has_attribute, const char *comment, const char *action)
{
	bool first_test = true;

	for (uint32_t f = 0; f < table->nfields; f++) {
		const ft_field_t *field = &table->fields[f];
		char member[FT_NAME_MAX + 1], upper[FT_NAME_MAX + 1];
		text_t condition = { 0 };

		field_member(field, member);
		ft_upper_identifier(field->name, upper);
		for (uint32_t c = 0; c < field->ncodes; c++) {
			char code[FT_NAME_MAX + 1];

			if (!has_attribute(&field->codes[c]))
				continue;
			/* One comparison per line, each "||" ending one. */
			ft_upper_identifier(field->codes[c].name, code);
			put(&condition, "%sw->%s == MICROWORD_%s_%s",
			    condition.length > 0 ? " ||\n" : "", member, upper,
			    code);
		}
		if (condition.length == 0)
			continue;
		if (first_test)
			put(out, "\n\t/* %s */\n", comment);
		first_test = false;
		put_statementf(out, 1, "if (%s)", text_string(&condition));
		put_statement(out, 2, action);
		text_free(&condition);
	}
}

/*
 * The view members the members' values depend on: one assignment of
 * those read in every word, then one test per distinct set of gate
 * fields, adding the members read under it that are not read in every
 * word already. A set whose members are all read in every word needs no
 * test.
 */
static void
emit_view_reads(const ft_table_t *table, text_t *out)
{
	gate_group_t groups[FT_MAX_MEMBERS * FT_MAX_VIEW_READS];
	uint32_t always = always_read_view(table);
	uint32_t ngroups = collect_gate_groups(table, groups);


	if (always != 0) {
		text_t bits = { 0 };

		put_view_bits(&bits, table, always);
		put(out, "\n\t/* The view members formation reads in every "
		    "word. */\n");
		put_statementf(out, 1, "reads->view = %s;", text_string(&bits));
		text_free(&bits);
	}
	for (uint32_t i = 0; i < ngroups; i++) {
		uint32_t added = groups[i].view & ~always;
		text_t note = { 0 }, condition = { 0 }, bits = { 0 };

		if (added == 0)
			continue;
		put_view_names(&note, table, added);
		put(&note, ", read when ");
		put_gate_names(&note, groups[i].first);
		put(&note, " is nonzero");
		put_gate_condition(&condition, table, groups[i].first);
		put_view_bits(&bits, table, added);
		put(out, "\n");
		put_comment(out, 1, text_string(&note));
		put_statementf(out, 1, "if (%s)", text_string(&condition));
		put_statementf(out, 2, "reads->view |= %s;",
		    text_string(&bits));
		text_free(&note);
		text_free(&condition);
		text_free(&bits);
	}
}

/* The view members some member reads in every word, as a view mask. */
static uint32_t
always_read_view(const ft_table_t *table)
{
	uint32_t always = 0;

	for (uint32_t m = 0; m < table->nmembers; m++) {
		const ft_member_t *member = &table->members[m];

		for (uint32_t r = 0; r < member->nview_reads; r++) {
			if (member->view_reads[r].ngates == 0)
				always |= UINT32_C(1) <<
				    member->view_reads[r].view;
		}
	}
	return (always);
}

/*
 * Whether microword_reads() tests the word: for a reads=registers field,
 * a reads=status or uses=pm code, or a gated view read of a member not
 * read in every word already, the tests emit_reads() writes.
 */
static bool
reads_test_word(const ft_table_t *table)
{
	gate_group_t groups[FT_MAX_MEMBERS * FT_MAX_VIEW_READS];
	uint32_t always = always_read_view(table);
	uint32_t ngroups = collect_gate_groups(table, groups);

	if (widest_register_field(table) > 0)
		return (true);
	for (uint32_t f = 0; f < table->nfields; f++) {
		for (uint32_t c = 0; c < table->fields[f].ncodes; c++) {
			if (code_reads_status(&table->fields[f].codes[c]) ||
			    code_uses_pm(&table->fields[f].codes[c]))
				return (true);
		}
	}
	for (uint32_t i = 0; i < ngroups; i++) {
		if ((groups[i].view & ~always) != 0)
			return (true);
	}
	return (false);
}

/*
 * The gated view reads of every member, merged by their set of gate
 * fields, in the order the sets first appear; returns the number of sets.
 * groups holds a set per gated read at most.
 */
static uint32_t
collect_gate_groups(const ft_table_t *table, gate_group_t *groups)
{
	uint32_t ngroups = 0;

	for (uint32_t m = 0; m < table->nmembers; m++) {
		const ft_member_t *member = &table->members[m];

		for (uint32_t r = 0; r < member->nview_reads; r++) {
			const ft_view_read_t *read = &member->view_reads[r];
			uint64_t gates = 0;
			uint32_t i = 0;

			if (read->ngates == 0)
				continue;
			/* Field indices are below FT_MAX_FIELDS, 64. */
			for (uint32_t g = 0; g < read->ngates; g++)
				gates |= UINT64_C(1) << read->gates[g];
			while (i < ngroups && groups[i].gates != gates)
				i++;
			if (i == ngroups) {
				groups[i].first = read;
				groups[i].gates = gates;
				groups[i].view = 0;
				ngroups++;
			}
			groups[i].view |= UINT32_C(1) << read->view;
		}
	}
	return (ngroups);
}

static bool
code_reads_status(const ft_code_t *code)
{
	return (code->reads_status);
}

static bool
code_uses_pm(const ft_code_t *code)
{
	return (code->uses_pm);
}

/* --- src/seq/microword_form_gen.h --------------------------------------- */

static void
emit_form_header(const ft_table_t *table, text_t *out)
{
	const char *guard;

	emit_file_comment(out,
	    "Formation: the function that fills one section's records from "
	    "its sequencer's decoded word and datapath view; for each formed "
	    "member, its input structure and the prototype of its "
	    "hand-written hook; and the member metadata the tests walk. A "
	    "hook's only argument is its input structure, which holds the "
	    "fields and the view members its member line names and nothing "
	    "else; its result is masked to the member's width when it is "
	    "stored.");
	guard = declare(0, "CM2_SEQ_MICROWORD_FORM_GEN_H");
	put(out, "#ifndef %s\n#define %s\n\n"
	    "#include <stdbool.h>\n#include <stddef.h>\n#include <stdint.h>\n\n"
	    "#include <cm2/bundle_gen.h>\n\n#include \"seq/microword.h\"\n\n",
	    guard, guard);
	put(out, "/*\n * Form one section's records from its sequencer's "
	    "decoded word and\n * datapath view: assign every member of "
	    "*record and *timing, the\n * recorder marks included. Records no "
	    "inference: the array records the\n * marks when it executes the "
	    "bundle. Reads only its arguments.\n */\n"
	    "void\t%s(const microword_t *w,\n"
	    "\t    const microword_datapath_t *dp,\n"
	    "\t    cm2_section_record_t *record, cm2_timing_record_t "
	    "*timing);\n\n", declare(0, "microword_form"));
	put(out, "/*\n * A formed member's form function: fill its input "
	    "structure from the\n * word and the view, as its member line "
	    "says, and return its hook's\n * result before masking.\n */\n"
	    "typedef uint32_t\t%s(const microword_t *w,\n"
	    "\t\t\t    const microword_datapath_t *dp);\n\n",
	    declare(0, "microword_form_function_t"));
	put(out, "/* The bits of each formed member: a hook's result fits "
	    "them. */\n");
	for (uint32_t m = 0; m < table->nmembers; m++) {
		const ft_member_t *member = &table->members[m];
		char upper[FT_NAME_MAX + 1], value[16];

		if (member->source != FT_SOURCE_FORMED)
			continue;
		ft_upper_identifier(member->name, upper);
		format_fixed(value, sizeof(value), "0x%xu",
		    (unsigned int)ft_width_mask(member->width));
		put_define(out, declare(member->line, "MICROWORD_FORM_%s_MASK",
		    upper), value, 5 * TAB_COLUMNS);
	}
	put(out, "\n");
	for (uint32_t m = 0; m < table->nmembers; m++) {
		if (table->members[m].source == FT_SOURCE_FORMED)
			emit_form_input(table, &table->members[m], out);
	}
	put(out, "/*\n * A member of the datapath view that a member's value "
	    "depends on: read in\n * every word when ngates is 0, otherwise "
	    "only in a word in which one of\n * the gate fields is nonzero.\n"
	    " */\n"
	    "typedef struct microword_view_read {\n"
	    "\tconst microword_field_id_t\t*gates;\t\t/* NULL if none */\n"
	    "\tuint32_t\t\t\t view;\t\t/* a MICROWORD_VIEW_ bit */\n"
	    "\tuint32_t\t\t\t ngates;\n"
	    "} %s;\n\n", declare(0, "microword_view_read_t"));
	put(out, "/*\n * How formation fills each member, indexed as "
	    "cm2_bundle_members[]:\n * the fields it may read (its field= "
	    "field or formed= list), the view\n * members it may read (a view "
	    "member's own, a formed member's view=\n * list), its form "
	    "function, and where it lies in its record.\n */\n"
	    "typedef struct microword_form_member {\n"
	    "\tconst microword_field_id_t\t*reads;\n"
	    "\tconst microword_view_read_t\t*view_reads;\t/* NULL if none */\n"
	    "\tmicroword_form_function_t\t*form;\t\t/* formed only */\n"
	    "\tsize_t\t\t\t\t offset;\t/* in its record */\n"
	    "\tsize_t\t\t\t\t size;\n"
	    "\tuint32_t\t\t\t nreads;\n"
	    "\tuint32_t\t\t\t nview_reads;\n"
	    "\tbool\t\t\t\t in_timing;\t/* timing record */\n"
	    "} %s;\n\n"
	    "extern const microword_form_member_t\n"
	    "    %s[CM2_BUNDLE_MEMBER_COUNT];\n\n"
	    "#endif /* CM2_SEQ_MICROWORD_FORM_GEN_H */\n",
	    declare(0, "microword_form_member_t"),
	    declare(0, "microword_form_members"));
}

/*
 * One formed member's input structure and its hook's prototype. The
 * structure holds the fields of the member's formed= list, each with its
 * type in microword_t, then the view members of its view= list, each with
 * its type in the view; the form function fills a gated view member only
 * when a gate field is nonzero, and leaves it 0 otherwise.
 */
static void
emit_form_input(const ft_table_t *table, const ft_member_t *member,
    text_t *out)
{
	char argument[FT_NAME_MAX + sizeof("const microword_form__in_t *in")];
	const char *hook;
	text_t note = { 0 };

	describe_formed_member(member, &note);
	put_comment(out, 0, text_string(&note));
	text_free(&note);

	put(out, "typedef struct microword_form_%s_in {\n", member->name);
	for (uint32_t i = 0; i < member->nfields; i++) {
		const ft_field_t *field = &table->fields[member->fields[i]];
		char name[FT_NAME_MAX + 1];

		put_declaration(out, ft_field_type(field->width),
		    field_member(field, name), FORM_INPUT_NAME_COLUMN);
	}
	for (uint32_t r = 0; r < member->nview_reads; r++) {
		const ft_view_read_t *read = &member->view_reads[r];
		char type[FT_NAME_MAX + sizeof("microword_view__t")];

		if (read->ngates > 0) {
			text_t gate = { 0 };

			put(&gate, "the view's %s; 0 unless ", read->member);
			put_gate_names(&gate, read);
			put(&gate, " is nonzero");
			put_comment(out, 1, text_string(&gate));
			text_free(&gate);
		} else {
			put(out, "\t/* the view's %s */\n", read->member);
		}
		format_fixed(type, sizeof(type), "microword_view_%s_t",
		    read->member);
		put_declaration(out, type, read->member,
		    FORM_INPUT_NAME_COLUMN);
	}
	put(out, "} %s;\n\n",
	    declare(member->line, "microword_form_%s_in_t", member->name));
	/* "uint32_t<tab>NAME(ARGUMENT);", the argument on its own line if long. */
	hook = declare(member->line, "microword_form_%s", member->name);
	format_fixed(argument, sizeof(argument),
	    "const microword_form_%s_in_t *in", member->name);
	if (2 * TAB_COLUMNS + strlen(hook) + strlen(argument) + 3 <=
	    LINE_COLUMNS)
		put(out, "uint32_t\t%s(%s);\n\n", hook, argument);
	else
		put(out, "uint32_t\t%s(\n\t\t    %s);\n\n", hook, argument);
}

/*
 * "instr (16 bits), from FLAG, ALU-SF and PMODE; and the view's ybus when
 * ARG-INSTR is nonzero: TEXT".
 */
static void
describe_formed_member(const ft_member_t *member, text_t *note)
{
	put(note, "%s (%u bit%s), from ", member->name,
	    (unsigned int)member->width, member->width == 1 ? "" : "s");
	for (uint32_t i = 0; i < member->nfields; i++)
		put(note, "%s%s", list_separator(i, member->nfields, " and "),
		    member->field_names[i]);
	for (uint32_t r = 0; r < member->nview_reads; r++) {
		const ft_view_read_t *read = &member->view_reads[r];

		put(note, "%s", r == 0 ? "; and " :
		    list_separator(r, member->nview_reads, " and "));
		put(note, "the view's %s", read->member);
		if (read->ngates > 0) {
			put(note, " when ");
			put_gate_names(note, read);
			put(note, " is nonzero");
		}
	}
	put(note, ": %s", member->text);
}

/* --- src/seq/microword_form_gen.c --------------------------------------- */

static void
emit_form_source(const ft_table_t *table, text_t *out)
{
	emit_file_comment(out,
	    "microword_form(), one assignment per member in member order, "
	    "the form functions of the formed members, and the member "
	    "metadata. A field= member copies its decoded field, which is "
	    "zero where the field is absent; a view member copies the "
	    "datapath view's member of the same name; a formed= member stores "
	    "its hook's result, which its form function computes from the "
	    "input structure it fills. View and formed values are masked to "
	    "the member's width, so no value wider than its member reaches "
	    "the array side even if a hook or the view is wrong, and a "
	    "one-bit member is converted to bool.");
	put(out, "#include <stdbool.h>\n#include <stddef.h>\n"
	    "#include <stdint.h>\n#include <strings.h>\n\n"
	    "#include <cm2/bundle_gen.h>\n#include <cm2/cdefs.h>\n\n"
	    "#include \"seq/microword.h\"\n"
	    "#include \"seq/microword_form_gen.h\"\n\n");

	for (uint32_t m = 0; m < table->nmembers; m++) {
		if (table->members[m].source == FT_SOURCE_FORMED)
			emit_form_function(table, &table->members[m], out);
	}

	/* A table whose members read no view member leaves the view unused. */
	put(out, "void\nmicroword_form(const microword_t *w, "
	    "const microword_datapath_t *dp%s,\n"
	    "    cm2_section_record_t *record, cm2_timing_record_t *timing)\n"
	    "{\n", table->nview_members == 0 ? " CM2_UNUSED" : "");
	for (uint32_t m = 0; m < table->nmembers; m++) {
		const ft_member_t *member = &table->members[m];
		member_place_t place = member_place(member);
		const char *type = ft_member_type(member->width);
		unsigned int mask = (unsigned int)ft_width_mask(member->width);
		char field[FT_NAME_MAX + 1];
		text_t source = { 0 }, statement = { 0 };

		/* The value before conversion: a field, the view or a hook. */
		switch (member->source) {
		case FT_SOURCE_FIELD:
			put(&source, "w->%s", field_member(
			    &table->fields[member->fields[0]], field));
			break;
		case FT_SOURCE_VIEW:
			put(&source, "dp->%s", member->name);
			break;
		case FT_SOURCE_FORMED:
			put(&source, "form_%s(w, dp)", member->name);
			break;
		}

		/*
		 * A field is canonical already; a view or hook value is
		 * masked. A one-bit member becomes bool.
		 */
		put(&statement, "%s->%s%s = ", place.argument, place.prefix,
		    member->name);
		if (member->source == FT_SOURCE_FIELD && member->width == 1)
			put(&statement, "%s != 0;", text_string(&source));
		else if (member->source == FT_SOURCE_FIELD)
			put(&statement, "%s;", text_string(&source));
		else if (member->width == 1)
			put(&statement, "(%s & 0x1u) != 0;",
			    text_string(&source));
		else if (member->width > 16)
			put(&statement, "%s & 0x%xu;", text_string(&source),
			    mask);
		else
			put(&statement, "(%s)(%s & 0x%xu);", type,
			    text_string(&source), mask);
		put_statement(out, 1, text_string(&statement));
		text_free(&source);
		text_free(&statement);
	}
	put(out, "}\n\n");
	emit_member_metadata(table, out);
}

/*
 * One formed member's form function: clear its input structure, copy the
 * fields of its formed= list, copy each view member of its view= list,
 * a gated one only when a gate field is nonzero, and call its hook. A
 * member without view reads leaves the view unused.
 */
static void
emit_form_function(const ft_table_t *table, const ft_member_t *member,
    text_t *out)
{
	char view[sizeof("const microword_datapath_t *dp CM2_UNUSED")];
	const char *function;

	put_commentf(out, 0, "Fill %s's input structure from its member line; "
	    "call its hook.", member->name);
	function = declare(member->line, "form_%s", member->name);
	format_fixed(view, sizeof(view), "const microword_datapath_t *dp%s",
	    member->nview_reads == 0 ? " CM2_UNUSED" : "");
	/* The arguments on one line if they fit, else the view's on a second. */
	if (strlen(function) + strlen("(const microword_t *w, ") +
	    strlen(view) + 1 <= LINE_COLUMNS)
		put(out, "static uint32_t\n%s(const microword_t *w, %s)\n{\n",
		    function, view);
	else
		put(out, "static uint32_t\n%s(const microword_t *w,\n    %s)\n{\n",
		    function, view);
	put(out, "\tmicroword_form_%s_in_t in;\n\n"
	    "\tbzero(&in, sizeof(in));\n", member->name);
	for (uint32_t i = 0; i < member->nfields; i++) {
		char name[FT_NAME_MAX + 1];

		field_member(&table->fields[member->fields[i]], name);
		put_statementf(out, 1, "in.%s = w->%s;", name, name);
	}
	for (uint32_t r = 0; r < member->nview_reads; r++) {
		const ft_view_read_t *read = &member->view_reads[r];
		text_t condition = { 0 };

		if (read->ngates == 0) {
			put_statementf(out, 1, "in.%s = dp->%s;", read->member,
			    read->member);
			continue;
		}
		put_gate_condition(&condition, table, read);
		put_statementf(out, 1, "if (%s)", text_string(&condition));
		put_statementf(out, 2, "in.%s = dp->%s;", read->member,
		    read->member);
		text_free(&condition);
	}
	put(out, "\treturn (microword_form_%s(&in));\n}\n\n", member->name);
}

static void
emit_member_metadata(const ft_table_t *table, text_t *out)
{
	static const char *const parts[] = {
		[FT_PART_CYCLE] = "CM2_BUNDLE_PART_CYCLE",
		[FT_PART_SELECT] = "CM2_BUNDLE_PART_SELECT",
		[FT_PART_RECORDER] = "CM2_BUNDLE_PART_RECORDER",
		[FT_PART_TIMING] = "CM2_BUNDLE_PART_TIMING",
	};

	for (uint32_t m = 0; m < table->nmembers; m++) {
		const ft_member_t *member = &table->members[m];

		if (member->nbits == 0)
			continue;
		put(out, "static const char *const %s[] = {\n",
		    declare(member->line, "%s_bits", member->name));
		for (uint32_t i = 0; i < member->nbits; i++)
			put(out, "\t\"%s\",\n", member->bit_names[i]);
		put(out, "};\n\n");
	}
	put(out, "const cm2_bundle_member_t "
	    "cm2_bundle_members[CM2_BUNDLE_MEMBER_COUNT] = {\n");
	for (uint32_t m = 0; m < table->nmembers; m++) {
		const ft_member_t *member = &table->members[m];

		put(out, "\t{\n\t\t.name = \"%s\",\n", member->name);
		if (member->source == FT_SOURCE_FIELD)
			put(out, "\t\t.field = \"%s\",\n",
			    member->field_names[0]);
		else
			put(out, "\t\t.field = NULL,\n");
		if (member->nbits > 0)
			put(out, "\t\t.bits = %s_bits,\n", member->name);
		else
			put(out, "\t\t.bits = NULL,\n");
		put(out, "\t\t.part = %s,\n\t\t.width = %u,\n\t\t.nbits = %u,\n"
		    "\t},\n", parts[member->part], (unsigned int)member->width,
		    (unsigned int)member->nbits);
	}
	put(out, "};\n\nconst size_t cm2_bundle_member_count = "
	    "CM2_BUNDLE_MEMBER_COUNT;\n\n");

	for (uint32_t m = 0; m < table->nmembers; m++) {
		const ft_member_t *member = &table->members[m];

		if (member->nfields == 0)
			continue;
		put(out, "static const microword_field_id_t %s[] = {\n",
		    declare(member->line, "%s_reads", member->name));
		for (uint32_t i = 0; i < member->nfields; i++) {
			char upper[FT_NAME_MAX + 1];

			ft_upper_identifier(member->field_names[i], upper);
			put(out, "\tMICROWORD_FIELD_%s,\n", upper);
		}
		put(out, "};\n\n");
	}
	emit_view_read_metadata(table, out);
	put(out, "const microword_form_member_t\n"
	    "    microword_form_members[CM2_BUNDLE_MEMBER_COUNT] = {\n");
	for (uint32_t m = 0; m < table->nmembers; m++) {
		const ft_member_t *member = &table->members[m];
		member_place_t place = member_place(member);

		put(out, "\t{\n");
		if (member->nfields > 0)
			put(out, "\t\t.reads = %s_reads,\n", member->name);
		else
			put(out, "\t\t.reads = NULL,\n");
		if (member->nview_reads > 0)
			put(out, "\t\t.view_reads = %s_view_reads,\n",
			    member->name);
		else
			put(out, "\t\t.view_reads = NULL,\n");
		if (member->source == FT_SOURCE_FORMED)
			put(out, "\t\t.form = form_%s,\n",
			    member->name);
		else
			put(out, "\t\t.form = NULL,\n");
		put_statementf(out, 2, ".offset = offsetof(%s, %s%s),",
		    place.record_type, place.prefix, member->name);
		put_statementf(out, 2, ".size = sizeof(((%s *)NULL)->%s%s),",
		    place.record_type, place.prefix, member->name);
		put(out, "\t\t.nreads = %u,\n\t\t.nview_reads = %u,\n"
		    "\t\t.in_timing = %s,\n\t},\n",
		    (unsigned int)member->nfields,
		    (unsigned int)member->nview_reads,
		    place.in_timing ? "true" : "false");
	}
	put(out, "};\n");
}

/*
 * Each member's view reads: the gate fields of each gated read, then the
 * member's list of reads.
 */
static void
emit_view_read_metadata(const ft_table_t *table, text_t *out)
{
	for (uint32_t m = 0; m < table->nmembers; m++) {
		const ft_member_t *member = &table->members[m];

		if (member->nview_reads == 0)
			continue;
		for (uint32_t r = 0; r < member->nview_reads; r++) {
			const ft_view_read_t *read = &member->view_reads[r];

			if (read->ngates == 0)
				continue;
			put(out, "static const microword_field_id_t %s[] = {\n",
			    declare(member->line, "%s_view_%u_gates",
			    member->name, (unsigned int)r));
			for (uint32_t g = 0; g < read->ngates; g++) {
				char upper[FT_NAME_MAX + 1];

				ft_upper_identifier(read->gate_names[g],
				    upper);
				put(out, "\tMICROWORD_FIELD_%s,\n", upper);
			}
			put(out, "};\n\n");
		}
		put(out, "static const microword_view_read_t %s[] = {\n",
		    declare(member->line, "%s_view_reads", member->name));
		for (uint32_t r = 0; r < member->nview_reads; r++) {
			const ft_view_read_t *read = &member->view_reads[r];
			char upper[FT_NAME_MAX + 1];

			ft_upper_identifier(read->member, upper);
			put(out, "\t{\n");
			if (read->ngates > 0)
				put(out, "\t\t.gates = %s_view_%u_gates,\n",
				    member->name, (unsigned int)r);
			else
				put(out, "\t\t.gates = NULL,\n");
			put(out, "\t\t.view = MICROWORD_VIEW_%s,\n", upper);
			if (read->ngates > 0)
				put(out, "\t\t.ngates = CM2_NITEMS(%s_view_%u_"
				    "gates),\n", member->name, (unsigned int)r);
			else
				put(out, "\t\t.ngates = 0,\n");
			put(out, "\t},\n");
		}
		put(out, "};\n\n");
	}
}

/* --- Declared names ------------------------------------------------------ */

/*
 * Record a file-scope name the output being emitted declares, made from
 * table line line (0 for a fixed name), and return it for printing. The
 * name stays valid for the rest of the run.
 */
static const char *
declare(unsigned int line, const char *format, ...)
{
	va_list arguments;
	const char *name;

	va_start(arguments, format);
	name = declared_vadd(&declarations, line, format, arguments);
	va_end(arguments);
	if (name == NULL)
		fail("a generated name does not fit its buffer or memory");
	return (name);
}

/*
 * Refuse the table if two names the emitters recorded meet, or one meets
 * a macro of a hand-written header the generated files include
 * (declared.c). The three headers' names are visible wherever they are
 * included; the two sources' names are static.
 */
static bool
check_declarations(const char *table_path, const output_t *outputs)
{
	declared_output_t files[OUTPUT_COUNT];

	for (size_t i = 0; i < OUTPUT_COUNT; i++) {
		files[i].path = outputs[i].relative_path;
		files[i].text = text_string(&outputs[i].text);
		files[i].length = outputs[i].text.length;
		files[i].header = i == OUTPUT_BUNDLE_H ||
		    i == OUTPUT_MICROWORD_H || i == OUTPUT_FORM_H;
	}
	return (declared_check(&declarations, "microword-gen", table_path,
	    files, OUTPUT_COUNT, include_dirs, CM2_NITEMS(include_dirs)));
}

/* --- Text helpers ------------------------------------------------------- */

/* The SPDX line and a comment naming the generator, then the purpose. */
static void
emit_file_comment(text_t *out, const char *purpose)
{
	put(out, "/* SPDX-License-Identifier: BSD-2-Clause */\n\n");
	put(out, "/*\n * Generated by tools/gen/microword-gen from "
	    "%s.\n * Change the table and run \"make generate\"; do not edit "
	    "this file.\n *\n", TABLE_NAME);
	put_comment_lines(out, 0, purpose);
	put(out, " */\n\n");
}

/* Append formatted text, growing the text as needed. */
static void
put(text_t *out, const char *format, ...)
{
	va_list arguments;

	va_start(arguments, format);
	vput(out, format, arguments);
	va_end(arguments);
}

static void
vput(text_t *out, const char *format, va_list arguments)
{
	int needed;

	for (;;) {
		size_t room = out->capacity - out->length;
		va_list attempt;

		va_copy(attempt, arguments);
		needed = vsnprintf(out->bytes == NULL ? NULL :
		    out->bytes + out->length, room, format, attempt);
		va_end(attempt);
		if (needed < 0)
			fail("cannot format output");
		if ((size_t)needed < room)
			break;
		out->capacity = (out->capacity + (size_t)needed + 1) * 2;
		out->bytes = realloc(out->bytes, out->capacity);
		if (out->bytes == NULL)
			fail("out of memory");
	}
	out->length += (size_t)needed;
}

static const char *
text_string(const text_t *text)
{
	return (text->bytes != NULL ? text->bytes : "");
}

static void
text_free(text_t *text)
{
	free(text->bytes);
	bzero(text, sizeof(*text));
}

/*
 * Format into a fixed buffer that must hold the whole text. Only names
 * and numbers of bounded length go through here; a text cut short would
 * make wrong C, so one that does not fit stops the generator.
 */
static void
format_fixed(char *out, size_t size, const char *format, ...)
{
	va_list arguments;
	int needed;

	va_start(arguments, format);
	needed = vsnprintf(out, size, format, arguments);
	va_end(arguments);
	if (needed < 0 || (size_t)needed >= size)
		fail("a generated name does not fit its buffer");
}

/*
 * A block comment at indent_tabs, wrapped at 80 columns: on one line when
 * it fits, otherwise opening and closing lines around " * " lines.
 */
static void
put_comment(text_t *out, unsigned int indent_tabs, const char *comment)
{
	unsigned int indent = indent_tabs * TAB_COLUMNS;

	if (indent + 6 + strlen(comment) <= LINE_COLUMNS) {
		put(out, "%.*s/* %s */\n", (int)indent_tabs, TABS, comment);
		return;
	}
	put(out, "%.*s/*\n", (int)indent_tabs, TABS);
	put_comment_lines(out, indent_tabs, comment);
	put(out, "%.*s */\n", (int)indent_tabs, TABS);
}

/* put_comment() of a formatted comment. */
static void
put_commentf(text_t *out, unsigned int indent_tabs, const char *format, ...)
{
	text_t comment = { 0 };
	va_list arguments;

	va_start(arguments, format);
	vput(&comment, format, arguments);
	va_end(arguments);
	put_comment(out, indent_tabs, text_string(&comment));
	text_free(&comment);
}

/* The text as " * " lines of a block comment, wrapped at 80 columns. */
static void
put_comment_lines(text_t *out, unsigned int indent_tabs, const char *text)
{
	unsigned int indent = indent_tabs * TAB_COLUMNS;
	unsigned int column = 0;
	const char *word = text;
	bool first = true;

	while (*word != '\0') {
		size_t length = strcspn(word, " ");

		if (first || column + 1 + length > LINE_COLUMNS) {
			if (!first)
				put(out, "\n");
			first = false;
			put(out, "%.*s * %.*s", (int)indent_tabs, TABS,
			    (int)length, word);
			column = indent + 3 + (unsigned int)length;
		} else {
			put(out, " %.*s", (int)length, word);
			column += 1 + (unsigned int)length;
		}
		word += length;
		while (*word == ' ')
			word++;
	}
	put(out, "\n");
}

/*
 * A statement at indent_tabs. A "\n" in it is a preferred break; a line
 * still longer than 80 columns is broken after an operator or a comma,
 * so the operator ends the line. Continuation lines are indented four
 * columns beyond the statement.
 */
static void
put_statement(text_t *out, unsigned int indent_tabs, const char *statement)
{
	unsigned int indent = indent_tabs * TAB_COLUMNS;
	unsigned int column = indent;
	const char *word = statement;
	bool line_start = true;

	put(out, "%.*s", (int)indent_tabs, TABS);
	while (*word != '\0') {
		size_t length;
		bool forced = false;

		if (*word == '\n') {
			forced = true;
			word++;
		}
		while (*word == ' ')
			word++;
		length = strcspn(word, " \n");
		if (length == 0)
			continue;
		if (!line_start && (forced ||
		    column + 1 + length > LINE_COLUMNS)) {
			put(out, "\n%.*s    ", (int)indent_tabs,
			    TABS);
			column = indent + 4;
		} else if (!line_start) {
			put(out, " ");
			column++;
		}
		put(out, "%.*s", (int)length, word);
		column += (unsigned int)length;
		line_start = false;
		word += length;
	}
	put(out, "\n");
}

/* put_statement() of a formatted statement. */
static void
put_statementf(text_t *out, unsigned int indent_tabs, const char *format,
    ...)
{
	text_t statement = { 0 };
	va_list arguments;

	va_start(arguments, format);
	vput(&statement, format, arguments);
	va_end(arguments);
	put_statement(out, indent_tabs, text_string(&statement));
	text_free(&statement);
}

/* "\tTYPE<tabs>NAME;" with NAME at name_column. */
static void
put_declaration(text_t *out, const char *type, const char *name,
    unsigned int name_column)
{
	unsigned int column = TAB_COLUMNS + (unsigned int)strlen(type);

	put(out, "\t%s", type);
	do {
		put(out, "\t");
		column = tab_stop_after(column);
	} while (column < name_column);
	put(out, "%s;\n", name);
}

/* "#define NAME<tabs>VALUE" with VALUE at value_column. */
static void
put_define(text_t *out, const char *name, const char *value,
    unsigned int value_column)
{
	unsigned int column = column_after(0, "#define ") +
	    (unsigned int)strlen(name);

	put(out, "#define %s", name);
	do {
		put(out, "\t");
		column = tab_stop_after(column);
	} while (column < value_column);
	put(out, "%s\n", value);
}

/* "w->sel == 1 || w->sel == 2", the selection's values ascending. */
static void
put_condition(text_t *out, const ft_table_t *table,
    const ft_selection_t *selection)
{
	uint32_t values[FT_MAX_VALUES];
	size_t count = sorted_values(selection, values);
	char member[FT_NAME_MAX + 1];

	field_member(&table->fields[selection->field], member);
	for (size_t v = 0; v < count; v++)
		put(out, "%sw->%s == %u", v > 0 ? " || " : "", member,
		    (unsigned int)values[v]);
}

/* "1, 2, 3 or 4", the selection's values ascending. */
static void
put_values(text_t *out, const ft_selection_t *selection)
{
	uint32_t values[FT_MAX_VALUES];
	size_t count = sorted_values(selection, values);

	for (size_t v = 0; v < count; v++)
		put(out, "%s%u", v == 0 ? "" : v + 1 == count ? " or " : ", ",
		    (unsigned int)values[v]);
}

/* The selection's values, ascending and without repeats; their count. */
static size_t
sorted_values(const ft_selection_t *selection, uint32_t *values)
{
	size_t count = 0;

	for (uint32_t i = 0; i < selection->nvalues; i++) {
		uint32_t value = selection->values[i];
		size_t at = 0;

		while (at < count && values[at] < value)
			at++;
		if (at < count && values[at] == value)
			continue;
		for (size_t k = count; k > at; k--)
			values[k] = values[k - 1];
		values[at] = value;
		count++;
	}
	return (count);
}

/*
 * The expression that extracts a field from its 32-bit word with a
 * constant shift and mask, cast to the field's type when it is narrower.
 */
static void
put_extraction(text_t *out, const ft_field_t *field)
{
	unsigned int word = field->bit / 32u, shift = field->bit % 32u;
	bool narrow = strcmp(ft_field_type(field->width), "uint32_t") != 0;

	if (narrow)
		put(out, "(%s)(", ft_field_type(field->width));
	if (shift == 0)
		put(out, "raw->word[%u]", word);
	else
		put(out, "(raw->word[%u] >> %u)", word, shift);
	if (field->width != 32)
		put(out, " & 0x%xu", (unsigned int)ft_width_mask(field->width));
	if (narrow)
		put(out, ")");
}

/* How many characters describe() renders for a value of this width. */
static unsigned int
value_text_length(unsigned int width, uint32_t value)
{
	char text[16];

	if (width > 4)
		format_fixed(text, sizeof(text), "0x%x", (unsigned int)value);
	else
		format_fixed(text, sizeof(text), "%u", (unsigned int)value);
	return ((unsigned int)strlen(text));
}

/* The longest "NAME=VALUE(MNEMONIC)" a field can render. */
static size_t
longest_entry(const ft_field_t *field)
{
	size_t longest = value_text_length(field->width,
	    ft_width_mask(field->width));

	for (uint32_t c = 0; c < field->ncodes; c++) {
		size_t length = value_text_length(field->width,
		    field->codes[c].value) + 2 + strlen(field->codes[c].name);

		if (length > longest)
			longest = length;
	}
	return (strlen(field->name) + 1 + longest);
}

/*
 * The longest description: the most a word can render, with every field
 * present under some selector value at its widest. With one selector, the
 * fields present under each of its values are summed and the most taken;
 * with several, every field is counted, a bound that holds for any word.
 */
static size_t
longest_description(const ft_table_t *table)
{
	int selector = -1;
	bool one_selector = true;
	size_t longest = 0;

	for (uint32_t f = 0; f < table->nfields; f++) {
		const ft_field_t *field = &table->fields[f];

		if (!field->has_condition)
			continue;
		if (selector >= 0 && selector != field->condition.field)
			one_selector = false;
		selector = field->condition.field;
	}

	if (selector < 0 || !one_selector) {
		for (uint32_t f = 0; f < table->nfields; f++)
			longest += longest_entry(&table->fields[f]) + 1;
		return (longest);
	}
	for (uint32_t value = 0;
	    value < (UINT32_C(1) << table->fields[selector].width); value++) {
		size_t length = 0;

		for (uint32_t f = 0; f < table->nfields; f++) {
			if (ft_field_present_at(&table->fields[f], value))
				length += longest_entry(&table->fields[f]) + 1;
		}
		if (length > longest)
			longest = length;
	}
	/* One separator fewer than entries. */
	return (longest - 1);
}

/* A bound on the explanation: every clause at its longest, joined. */
static size_t
longest_explanation(const ft_table_t *table)
{
	size_t longest = strlen("even parity");

	for (uint32_t f = 0; f < table->nfields; f++) {
		const ft_field_t *field = &table->fields[f];

		if (field->kind != FT_KIND_ENUM)
			continue;
		longest += 2 + strlen(field->name) + strlen(" holds ") +
		    value_text_length(field->width,
		    ft_width_mask(field->width)) +
		    strlen(", which no code defines");
	}
	for (uint32_t r = 0; r < table->nzero_rules; r++) {
		const ft_zero_rule_t *rule = &table->zero_rules[r];
		const ft_field_t *selector =
		    &table->fields[rule->condition.field];
		unsigned int width = rule->last - rule->first + 1u;

		longest += 2 + strlen("bits 127-127 hold ") +
		    value_text_length(width, ft_width_mask(width)) +
		    strlen(", which ") + strlen(selector->name) + 1 +
		    value_text_length(selector->width,
		    ft_width_mask(selector->width)) + strlen(" reserves");
	}
	for (uint32_t r = 0; r < table->nrequires_rules; r++) {
		const ft_requires_rule_t *rule = &table->requires_rules[r];
		const ft_field_t *premise = &table->fields[rule->premise.field];
		const ft_field_t *consequence =
		    &table->fields[rule->consequence.field];
		size_t value = value_text_length(consequence->width,
		    ft_width_mask(consequence->width));

		longest += 2 + strlen(premise->name) + 1 +
		    value_text_length(premise->width,
		    ft_width_mask(premise->width)) + strlen(" requires ") +
		    strlen(consequence->name) + 1 +
		    rule->consequence.nvalues * (value + 2) + strlen(" or ") +
		    strlen(", not ") + value;
	}
	return (longest);
}

/* The column after text that starts at column (no tabs in text). */
static unsigned int
column_after(unsigned int column, const char *text)
{
	return (column + (unsigned int)strlen(text));
}

/* The first tab stop after a column of width. */
static unsigned int
tab_stop_after(unsigned int width)
{
	return ((width / TAB_COLUMNS + 1) * TAB_COLUMNS);
}

static unsigned int
widest_zero_rule(const ft_table_t *table)
{
	unsigned int widest = 1;

	for (uint32_t r = 0; r < table->nzero_rules; r++) {
		unsigned int width = table->zero_rules[r].last -
		    table->zero_rules[r].first + 1u;

		if (width > widest)
			widest = width;
	}
	return (widest);
}

/* The width of the widest reads=registers field; 0 when there is none. */
static unsigned int
widest_register_field(const ft_table_t *table)
{
	unsigned int widest = 0;

	for (uint32_t f = 0; f < table->nfields; f++) {
		const ft_field_t *field = &table->fields[f];

		if (field->reads_registers && field->width > widest)
			widest = field->width;
	}
	return (widest);
}

/* "w->arg_instr != 0 || w->cm_op_sf != 0": a gate field is nonzero. */
static void
put_gate_condition(text_t *out, const ft_table_t *table,
    const ft_view_read_t *read)
{
	for (uint32_t g = 0; g < read->ngates; g++) {
		char member[FT_NAME_MAX + 1];

		/* One test per line, each "||" ending one. */
		put(out, "%sw->%s != 0", g > 0 ? " ||\n" : "",
		    field_member(&table->fields[read->gates[g]], member));
	}
}

/* "ARG-INSTR", "CM-OP-SF or SPRINT-OP-SF": the gate fields, joined. */
static void
put_gate_names(text_t *out, const ft_view_read_t *read)
{
	for (uint32_t g = 0; g < read->ngates; g++)
		put(out, "%s%s", list_separator(g, read->ngates, " or "),
		    read->gate_names[g]);
}

/* "MICROWORD_VIEW_YBUS | MICROWORD_VIEW_ODD": the view bits of a mask. */
static void
put_view_bits(text_t *out, const ft_table_t *table, uint32_t view)
{
	bool first = true;

	for (uint32_t v = 0; v < table->nview_members; v++) {
		char upper[FT_NAME_MAX + 1];

		if ((view & (UINT32_C(1) << v)) == 0)
			continue;
		ft_upper_identifier(table->view_members[v], upper);
		put(out, "%sMICROWORD_VIEW_%s", first ? "" : " | ", upper);
		first = false;
	}
}

/* "ybus and odd": the view members of a mask, joined. */
static void
put_view_names(text_t *out, const ft_table_t *table, uint32_t view)
{
	uint32_t count = 0, listed = 0;

	for (uint32_t v = 0; v < table->nview_members; v++)
		count += (view >> v) & 1u;
	for (uint32_t v = 0; v < table->nview_members; v++) {
		if ((view & (UINT32_C(1) << v)) == 0)
			continue;
		put(out, "%s%s", list_separator(listed, count, " and "),
		    table->view_members[v]);
		listed++;
	}
}

/*
 * What goes before item i of count in a list: nothing before the first,
 * last before the last of two or more, and ", " otherwise.
 */
static const char *
list_separator(uint32_t i, uint32_t count, const char *last)
{
	if (i == 0)
		return ("");
	return (i + 1 == count ? last : ", ");
}

static const char *
field_member(const ft_field_t *field, char *out)
{
	ft_lower_identifier(field->name, out);
	return (out);
}

/* --- Writing ------------------------------------------------------------ */

/*
 * Each file's target path and the mkstemp() template of its temporary,
 * both under root; false, with a diagnostic, when they do not fit.
 */
static bool
name_outputs(const char *root, output_t *outputs)
{
	for (size_t i = 0; i < OUTPUT_COUNT; i++) {
		output_t *output = &outputs[i];
		int target, temporary;

		target = snprintf(output->target, sizeof(output->target),
		    "%s/%s", root, output->relative_path);
		temporary = snprintf(output->temporary,
		    sizeof(output->temporary), "%s.tmp.XXXXXX",
		    output->target);
		if (target < 0 || (size_t)target >= sizeof(output->target) ||
		    temporary < 0 ||
		    (size_t)temporary >= sizeof(output->temporary)) {
			(void)fprintf(stderr, "microword-gen: %s: path too "
			    "long\n", root);
			return (false);
		}
	}
	return (true);
}

/*
 * Write each file to a temporary file in its target directory; only when
 * all five are written, rename them into place one after another.
 */
static bool
write_outputs(output_t *outputs)
{
	mode_t umask_bits;

	/* umask() can only be read by setting it; put it back at once. */
	umask_bits = umask(022);
	(void)umask(umask_bits);

	for (size_t i = 0; i < OUTPUT_COUNT; i++) {
		if (!write_temporary(&outputs[i],
		    (mode_t)(0666 & ~umask_bits))) {
			remove_temporaries(outputs);
			return (false);
		}
	}

	for (size_t i = 0; i < OUTPUT_COUNT; i++) {
		output_t *output = &outputs[i];

		if (rename(output->temporary, output->target) != 0) {
			(void)fprintf(stderr, "microword-gen: %s: %s\n",
			    output->target, strerror(errno));
			remove_temporaries(outputs);
			return (false);
		}
		output->written = false;
	}
	return (true);
}

/*
 * Create the output's temporary file with the given mode and write its
 * text; false, with a diagnostic, on any failure. The file is closed on
 * every path, and output->written is set once it exists, so the caller
 * can remove it.
 */
static bool
write_temporary(output_t *output, mode_t mode)
{
	FILE *file;
	size_t written;
	int fd, closed;

	fd = mkstemp(output->temporary);
	if (fd < 0) {
		(void)fprintf(stderr, "microword-gen: %s: %s\n",
		    output->temporary, strerror(errno));
		return (false);
	}
	output->written = true;
	/* mkstemp() makes the file private; give it a source's mode. */
	if (fchmod(fd, mode) != 0) {
		(void)fprintf(stderr, "microword-gen: %s: %s\n",
		    output->temporary, strerror(errno));
		(void)close(fd);
		return (false);
	}
	file = fdopen(fd, "wb");
	if (file == NULL) {
		(void)fprintf(stderr, "microword-gen: %s: %s\n",
		    output->temporary, strerror(errno));
		(void)close(fd);
		return (false);
	}
	written = fwrite(text_string(&output->text), 1, output->text.length,
	    file);
	closed = fclose(file);
	if (written != output->text.length || closed != 0) {
		(void)fprintf(stderr, "microword-gen: %s: cannot write\n",
		    output->temporary);
		return (false);
	}
	return (true);
}

static void
remove_temporaries(output_t *outputs)
{
	for (size_t i = 0; i < OUTPUT_COUNT; i++) {
		if (outputs[i].written)
			(void)unlink(outputs[i].temporary);
		outputs[i].written = false;
	}
}

static void
fail(const char *format, ...)
{
	va_list arguments;

	(void)fputs("microword-gen: ", stderr);
	va_start(arguments, format);
	(void)vfprintf(stderr, format, arguments);
	va_end(arguments);
	(void)fputs("\n", stderr);
	exit(1);
}

static void
usage(void)
{
	(void)fprintf(stderr, "usage: microword-gen -o root table\n");
	exit(1);
}

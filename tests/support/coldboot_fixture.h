/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The cold-boot macroinstruction table, read at run time from the user's
 * copy (research survey 22): one line per use of a microcode routine
 * (kind M) or host action (kind H), in cold-boot order, each line 16
 * tab-separated columns. Nothing of the table is written into cm2's
 * tree; routine names and dispatch codes exist only in the bytes the
 * caller reads.
 *
 * The table describes each use for a human reader, so only part of each
 * line has a machine-readable form, and this module reads exactly that
 * part:
 *
 * - the layout column's FIFO word templates, "[H|L]" for a 12/20 word
 *   (bits 31:20 and 19:0) and "{H|L}" for a 16/16 word, whose halves are
 *   field names or numbers, and its "set F = (LDB (BYTE s p) X)" clauses,
 *   which split a parameter X into the field F;
 * - the values column's assignments "NAME=EXPR" (EXPR without spaces),
 *   the form "value EXPR", which names a parameter split into HIGH and
 *   LOW or HI-VALUE and LO-VALUE halves, parenthesized remarks, groups
 *   separated by ", then " (one issue each), and after the first ", "
 *   outside parentheses one of the repeat forms "v = A..B", "for v = E,
 *   E, ..." and "followed by one raw [data] word EXPR";
 * - the numeric columns and a numeric repeat count.
 *
 * Anything else in the values column, such as a loop given in words, is
 * residue: the line parses, records that it has residue, and its caller
 * must supply what the words say before the line can be issued.
 *
 * Expressions are C-like over unsigned 64-bit values: numbers (decimal or
 * 0x hexadecimal), names the caller resolves, the unary - ~ !, the binary
 * * / % + - << >> < <= > >= == != & ^ | && ||, the conditional ?: and
 * the functions bitcount() and bitlength(). Arithmetic wraps; a shift by
 * 64 or more, a division by zero, nesting deeper than
 * COLDBOOT_EXPR_DEPTH_MAX and an unknown name are errors.
 *
 * The table is untrusted input: every read is bounds-checked, every limit
 * below is enforced with a diagnostic naming the line, and nothing in it
 * drives unbounded recursion.
 */

#ifndef CM2_TESTS_COLDBOOT_FIXTURE_H
#define CM2_TESTS_COLDBOOT_FIXTURE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/error.h>

/* Limits on the table. */
#define COLDBOOT_FILE_MAX_BYTES		(1024 * 1024)
#define COLDBOOT_LINES_MAX		1024	/* table lines */
#define COLDBOOT_COLUMNS		16
#define COLDBOOT_TEXT_MAX		128	/* a name or an expression */
#define COLDBOOT_TEMPLATES_MAX		8	/* FIFO words in a layout */
#define COLDBOOT_SPLITS_MAX		4	/* set clauses in a layout */
#define COLDBOOT_ASSIGNMENTS_MAX	12	/* in one group */
#define COLDBOOT_GROUPS_MAX		4	/* ", then " groups */
#define COLDBOOT_LIST_MAX		16	/* items of "for v = ..." */
#define COLDBOOT_FIELDS_MAX		24	/* fields of one issue */
#define COLDBOOT_EXPR_DEPTH_MAX		32	/* nesting of an expression */

/* A dispatch code fills bits 31:20 of a first word; the argument 19:0. */
#define COLDBOOT_CODE_MAX		UINT32_C(0xfff)
#define COLDBOOT_ARGUMENT_MAX		UINT32_C(0xfffff)

/* The FIFO words one issue pushes: the templates and a raw word. */
#define COLDBOOT_WORDS_MAX		(COLDBOOT_TEMPLATES_MAX + 1)

typedef enum coldboot_kind {
	COLDBOOT_USE,		/* M: a microcode routine's use */
	COLDBOOT_HOST		/* H: an action of the host alone */
} coldboot_kind_t;

/* One FIFO word of a layout: its two halves, field names or numbers. */
typedef struct coldboot_template {
	char	high[COLDBOOT_TEXT_MAX];
	char	low[COLDBOOT_TEXT_MAX];
	bool	halves_16;	/* {H|L}; otherwise [H|L], 12/20 */
} coldboot_template_t;

/* "set FIELD = (LDB (BYTE size position) SOURCE)". */
typedef struct coldboot_split {
	char		field[COLDBOOT_TEXT_MAX];
	char		source[COLDBOOT_TEXT_MAX];
	uint32_t	size;
	uint32_t	position;
} coldboot_split_t;

/* "NAME=EXPR"; the form "value EXPR" is stored as VALUE. */
typedef struct coldboot_assignment {
	char	name[COLDBOOT_TEXT_MAX];
	char	expr[COLDBOOT_TEXT_MAX];
} coldboot_assignment_t;

/* The assignments of one issue. */
typedef struct coldboot_group {
	coldboot_assignment_t	assignment[COLDBOOT_ASSIGNMENTS_MAX];
	size_t			count;
} coldboot_group_t;

/* How the values column says the line repeats, after its first ", ". */
typedef enum coldboot_repeat_form {
	COLDBOOT_REPEAT_NONE,		/* nothing after the assignments */
	COLDBOOT_REPEAT_RANGE,		/* "v = first..last", inclusive */
	COLDBOOT_REPEAT_LIST,		/* "for v = E, E, ..." */
	COLDBOOT_REPEAT_RAW_WORD	/* "followed by one raw word E" */
} coldboot_repeat_form_t;

typedef struct coldboot_repeat {
	coldboot_repeat_form_t	form;
	char			variable;	/* RANGE and LIST */
	char			first[COLDBOOT_TEXT_MAX];	/* RANGE */
	char			last[COLDBOOT_TEXT_MAX];	/* RANGE */
	char			item[COLDBOOT_LIST_MAX][COLDBOOT_TEXT_MAX];
	size_t			items;				/* LIST */
	char			raw_word[COLDBOOT_TEXT_MAX];	/* RAW_WORD */
} coldboot_repeat_t;

/*
 * One table line. The text columns point into the table's own copy of
 * the file and stay valid until coldboot_fixture_free().
 */
typedef struct coldboot_line {
	coldboot_template_t	 template[COLDBOOT_TEMPLATES_MAX];
	coldboot_split_t	 split[COLDBOOT_SPLITS_MAX];
	coldboot_group_t	 group[COLDBOOT_GROUPS_MAX];
	coldboot_repeat_t	 repeat;
	const char		*routine;	/* M; "-" for H */
	const char		*values;	/* the column as written */
	const char		*origin;
	const char		*readback;
	const char		*repeat_text;	/* the repeat column */
	size_t			 templates;
	size_t			 splits;
	size_t			 groups;
	coldboot_kind_t		 kind;
	uint32_t		 seq;		/* the table's line number */
	uint32_t		 step;		/* cold-boot step, manual 16.4 */
	uint32_t		 code;		/* code A, the ARC611 file's */
	uint32_t		 words;		/* END-UC-CALL count, or 0 */
	uint32_t		 repeat_count;	/* when repeat_numeric */
	bool			 repeat_numeric;
	bool			 residue;	/* values text left unread */
} coldboot_line_t;

typedef struct coldboot_fixture {
	coldboot_line_t	*line;
	size_t		 count;
	char		*text;		/* the file, columns NUL-terminated */
} coldboot_fixture_t;

/*
 * Parse length bytes of the table. Comment lines start with '#'; every
 * other line is one table line, and lines number from 1 in order. On
 * success the caller owns *fixture and releases it with
 * coldboot_fixture_free(). Fails with CM2_ERR_INVALID, naming the line,
 * for anything outside the grammar or the limits above, and with
 * CM2_ERR_NOMEM; *fixture is then empty.
 */
cm2_status_t	coldboot_fixture_parse(const char *bytes, size_t length,
		    coldboot_fixture_t *fixture, cm2_error_t *error);

/* Release a parsed table; an empty or zeroed one is accepted. */
void		coldboot_fixture_free(coldboot_fixture_t *fixture);

/* The line numbered seq, or NULL. */
const coldboot_line_t	*coldboot_fixture_line(
			    const coldboot_fixture_t *fixture, uint32_t seq);

/*
 * The caller's names: whether name, length bytes not NUL-terminated,
 * has a value, and if so the value.
 */
typedef bool	coldboot_lookup_t(void *self, const char *name, size_t length,
		    uint64_t *value);

/*
 * Evaluate a NUL-terminated expression. Fails with CM2_ERR_INVALID,
 * naming the problem, for a malformed expression, an unknown name, a
 * division by zero, a shift by 64 or more or nesting deeper than
 * COLDBOOT_EXPR_DEPTH_MAX.
 */
cm2_status_t	coldboot_eval(const char *expr, coldboot_lookup_t *lookup,
		    void *self, uint64_t *value, cm2_error_t *error);

/* The fields of one issue, by name as the layout writes them. */
typedef struct coldboot_fields {
	struct {
		char		name[COLDBOOT_TEXT_MAX];
		uint64_t	value;
	} entry[COLDBOOT_FIELDS_MAX];
	size_t	count;
} coldboot_fields_t;

/*
 * The value of the field name in fields, where a '_' in name also
 * matches a '-' in the field's name, so that expressions can reach a
 * field such as HI-VALUE as HI_VALUE.
 */
bool		coldboot_fields_get(const coldboot_fields_t *fields,
		    const char *name, size_t length, uint64_t *value);

/* Set the field name, adding it or replacing its value. */
cm2_status_t	coldboot_fields_set(coldboot_fields_t *fields,
		    const char *name, uint64_t value, cm2_error_t *error);

/*
 * Evaluate group's assignments into *fields, each expression against the
 * fields set so far and then lookup. An assignment to a field *fields
 * already holds is passed over, so that values the caller sets first
 * replace the column's words for them.
 */
cm2_status_t	coldboot_eval_group(const coldboot_line_t *line, size_t group,
		    coldboot_lookup_t *lookup, void *self,
		    coldboot_fields_t *fields, cm2_error_t *error);

/*
 * The words one issue pushes, in cm2_machine_issue()'s form: args[0] is
 * the first template's 20-bit argument, whose high half must be the
 * line's code, and each further template and the raw word, if any, is a
 * whole word. A half that names a field without a value takes it from a
 * set clause's split, or the high or low 16 bits of VALUE for HIGH,
 * HI-VALUE, LOW and LO-VALUE. Fails with CM2_ERR_INVALID for a half
 * without a value or one too wide for its place.
 */
cm2_status_t	coldboot_pack(const coldboot_line_t *line,
		    const coldboot_fields_t *fields, coldboot_lookup_t *lookup,
		    void *self, uint32_t args[COLDBOOT_WORDS_MAX],
		    size_t *nargs, cm2_error_t *error);

#endif /* CM2_TESTS_COLDBOOT_FIXTURE_H */

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The microword generator's reader of the field table.
 *
 * research/microword-fields.txt describes the CM-2 microword: its fields,
 * their codes, the rules that make a word undefined, and the members of
 * the cycle bundle formed from them. Its header defines the directives.
 * ft_read() turns the text into an ft_table_t, refusing anything
 * malformed; ft_check() then refuses any table the generated C could not
 * describe correctly: names that are repeated or do not make valid C
 * identifiers, fields that do not nest and tile the 128 bits, conditions
 * and rules the generated code cannot test with comparisons, members
 * whose sources do not exist, and read-set attributes the generated
 * microword_reads() could not express. One property is left to the
 * generator: that the file-scope names the generated files declare are
 * unique, which it checks on the names it emits, so that no list of them
 * can fall out of step with the emitters.
 *
 * The table is input to the build, so it is handled as untrusted: every
 * count is bounded by the limits below, every line is scanned once with
 * an index that only moves forward, and a refusal is one diagnostic,
 * "TABLE:LINE: message", in the error record. The research reader,
 * research/ucdecode.rb, reads the same grammar independently, so the two
 * readings can be compared word by word.
 *
 * This file and field_table.c link nothing from libcm2: the generator must
 * build when the generated files are stale or missing.
 */

#ifndef CM2_TOOLS_GEN_FIELD_TABLE_H
#define CM2_TOOLS_GEN_FIELD_TABLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The table's own limits, shared with the research reader. */
#define FT_TABLE_MAX_BYTES	(1024 * 1024)
#define FT_MAX_LINES		10000
#define FT_MAX_LINE		1000

/* The longest field, code, source or bit name, and member name. */
#define FT_NAME_MAX		48

#define FT_WORD_BITS		128
#define FT_MAX_FIELD_WIDTH	32

/*
 * What the generated code can describe: fault masks of 64, 8 and 8 bits,
 * defined-code tables of at most 256 entries, and selector conditions kept
 * as a 32-bit set of values.
 */
#define FT_MAX_FIELDS		64
#define FT_MAX_ZERO_RULES	8
#define FT_MAX_REQUIRES_RULES	8
#define FT_MAX_ENUM_WIDTH	8
#define FT_MAX_CODES		(1 << FT_MAX_ENUM_WIDTH)
#define FT_MAX_SELECTOR_WIDTH	5

/*
 * The read sets: microword_reads_t keeps the registers a word reads as a
 * 64-bit set, so a reads=registers field is at most 6 bits wide, and the
 * view members formation reads as a 32-bit set.
 */
#define FT_MAX_REGISTER_WIDTH	6
#define FT_MAX_VIEW_MEMBERS	32

/* Bounds of the reader's own storage. */
#define FT_MAX_SOURCES		64
#define FT_MAX_MEMBERS		64
#define FT_MAX_FORMED		16	/* fields in one formed= list */
#define FT_MAX_VIEW_READS	8	/* reads in one view= list */
#define FT_MAX_GATES		8	/* gate fields of one view read */
#define FT_MAX_VALUES		64	/* values in one FIELD:v,... list */
#define FT_MAX_CITES		1024
#define FT_MAX_CITE		200	/* longest citation text kept */

/* The member text kept for the generated comment. */
#define FT_MEMBER_TEXT_MAX	FT_MAX_LINE

typedef enum ft_kind {
	FT_KIND_ENUM,		/* only the listed codes are defined */
	FT_KIND_NUMBER,		/* every value is meaningful */
	FT_KIND_SPARE,		/* no function is known */
	FT_KIND_PARITY		/* makes the word's parity odd */
} ft_kind_t;

typedef struct ft_code {
	char		name[FT_NAME_MAX + 1];
	uint32_t	value;
	uint32_t	ticks;		/* the ticks= attribute; 0 if absent */
	bool		has_ticks;
	bool		reads_status;	/* reads=status */
	bool		uses_pm;	/* uses=pm */
} ft_code_t;

/*
 * "FIELD:v,v,...": a field and a set of its values, kept as written: in
 * any order, and repeats allowed. The generator sorts them and drops
 * repeats where order shows in its output. field is the index of the
 * named field once the table has been read; the name may refer to a field
 * defined further down.
 */
typedef struct ft_selection {
	char		field_name[FT_NAME_MAX + 1];
	uint32_t	values[FT_MAX_VALUES];
	uint32_t	nvalues;
	unsigned int	line;
	int		field;
} ft_selection_t;

typedef struct ft_field {
	char		name[FT_NAME_MAX + 1];
	ft_code_t	codes[FT_MAX_CODES];	/* ascending by value */
	ft_selection_t	condition;		/* if has_condition */
	uint32_t	ncodes;
	unsigned int	line;
	ft_kind_t	kind;
	uint8_t		bit;			/* lowest bit, 0-127 */
	uint8_t		width;			/* 1-32 */
	bool		has_condition;
	bool		show_always;
	bool		reads_registers;	/* reads=registers */
	bool		writes_registers;	/* writes=registers */
	bool		has_kind;
	bool		cited;
} ft_field_t;

/* Bits first..last must be 0 under the condition. */
typedef struct ft_zero_rule {
	ft_selection_t	condition;
	unsigned int	line;
	uint8_t		first;
	uint8_t		last;
} ft_zero_rule_t;

/* Under the premise, the consequence field must hold one of its values. */
typedef struct ft_requires_rule {
	ft_selection_t	premise;
	ft_selection_t	consequence;
	unsigned int	line;
} ft_requires_rule_t;

typedef enum ft_part {
	FT_PART_CYCLE,		/* a member of the cycle fields */
	FT_PART_SELECT,		/* the record's selection input */
	FT_PART_RECORDER,	/* a mark only the inference recorders read */
	FT_PART_TIMING		/* a member of the timing record */
} ft_part_t;

typedef enum ft_source {
	FT_SOURCE_FIELD,	/* a copy of one field */
	FT_SOURCE_VIEW,		/* a copy of the datapath view's member */
	FT_SOURCE_FORMED	/* computed by a hand-written hook */
} ft_source_t;

/*
 * One member of the sequencer's datapath view that a bundle member's value
 * depends on, named as microword_datapath_t names it: read in every word
 * when ngates is 0, otherwise only in a word in which one of the gate
 * fields is nonzero. view is its index in the table's view_members, set by
 * ft_check().
 */
typedef struct ft_view_read {
	char		member[FT_NAME_MAX + 1];
	char		gate_names[FT_MAX_GATES][FT_NAME_MAX + 1];
	int		gates[FT_MAX_GATES];	/* resolved field indices */
	uint32_t	ngates;
	uint32_t	view;
} ft_view_read_t;

typedef struct ft_member {
	char		name[FT_NAME_MAX + 1];
	char		text[FT_MEMBER_TEXT_MAX + 1];
	char		field_names[FT_MAX_FORMED][FT_NAME_MAX + 1];
	char		bit_names[FT_MAX_FIELD_WIDTH][FT_NAME_MAX + 1];
	/*
	 * The view members the value depends on: for a view member the
	 * view's member of its own name, read in every word; for a formed
	 * member its view= list; none for a field= member.
	 */
	ft_view_read_t	view_reads[FT_MAX_VIEW_READS];
	int		fields[FT_MAX_FORMED];	/* resolved field indices */
	uint32_t	nfields;		/* 1 for field=, 0 for view */
	uint32_t	nbits;
	uint32_t	nview_reads;
	unsigned int	line;
	ft_part_t	part;
	ft_source_t	source;
	uint8_t		width;			/* 1-32 */
} ft_member_t;

typedef struct ft_table {
	ft_field_t		fields[FT_MAX_FIELDS];
	ft_member_t		members[FT_MAX_MEMBERS];
	ft_zero_rule_t		zero_rules[FT_MAX_ZERO_RULES];
	ft_requires_rule_t	requires_rules[FT_MAX_REQUIRES_RULES];
	char			sources[FT_MAX_SOURCES][FT_NAME_MAX + 1];
	/*
	 * Set by ft_check(): every view member a member reads, in the order
	 * of first appearance in the member lines, and the line of the
	 * member that first reads it.
	 */
	char			view_members[FT_MAX_VIEW_MEMBERS]
				    [FT_NAME_MAX + 1];
	unsigned int		view_member_lines[FT_MAX_VIEW_MEMBERS];
	uint32_t		nfields;
	uint32_t		nmembers;
	uint32_t		nzero_rules;
	uint32_t		nrequires_rules;
	uint32_t		nsources;
	uint32_t		nview_members;	/* set by ft_check() */
	int			parity_field;	/* set by ft_check() */
	int			clk_cntl_field;	/* set by ft_check() */
} ft_table_t;

#define FT_ERROR_MAX		512

typedef struct ft_error {
	char	message[FT_ERROR_MAX];
} ft_error_t;

/*
 * Read length bytes of table text into *table, which the caller provides
 * (it is large: allocate it). path names the table in diagnostics only.
 * Returns false with a diagnostic in *error for a malformed table.
 */
bool	ft_read(const char *path, const char *text, size_t length,
	    ft_table_t *table, ft_error_t *error);

/*
 * Check that a table ft_read() accepted has every property the generated
 * code relies on; returns false with a diagnostic otherwise.
 */
bool	ft_check(const char *path, ft_table_t *table, ft_error_t *error);

/*
 * Whether the field is present when its selector holds value: always for
 * a field without a condition.
 */
bool	ft_field_present_at(const ft_field_t *field, uint32_t value);

/*
 * The C forms of names: the field member "dp_source" and the constant
 * part "DP_SOURCE" of "DP-SOURCE". out must hold FT_NAME_MAX + 1 bytes.
 */
void	ft_lower_identifier(const char *name, char *out);
void	ft_upper_identifier(const char *name, char *out);

/*
 * The C type of a decoded field of width bits, the narrowest unsigned
 * type that holds it, and of a bundle member, which is bool for one bit.
 */
const char	*ft_field_type(unsigned int width);
const char	*ft_member_type(unsigned int width);

/* The mask of width bits, as an unsigned integer. */
uint32_t	ft_width_mask(unsigned int width);

#endif /* CM2_TOOLS_GEN_FIELD_TABLE_H */

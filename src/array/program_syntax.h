/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The test-program syntax both directions share: the symbolic names of
 * field values, and the rendering of bundles and elements as test-program
 * lines. The parser (testprog.c) reads what the renderer writes, so a
 * trace replays as a program.
 */

#ifndef CM2_ARRAY_PROGRAM_SYNTAX_H
#define CM2_ARRAY_PROGRAM_SYNTAX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <cm2/array.h>
#include <cm2/bundle.h>

#include "array/array_tables.h"
#include "sprint/sprint.h"

/* A symbolic value of a field. */
typedef struct syntax_symbol {
	const char	*name;
	uint32_t	 value;
} syntax_symbol_t;

typedef struct syntax_symbols {
	const syntax_symbol_t	*symbols;
	size_t			 count;
} syntax_symbols_t;

/* Flag numbers 0-7 by name [BETA p. 5; manual 4.1]. */
extern const syntax_symbols_t	syntax_flags;
/* WE-CNTL codes by name. */
extern const syntax_symbols_t	syntax_write_enables;
/* The source fields' values, and a pipeline entry's read kinds. */
extern const syntax_symbols_t	syntax_alu_sum_sources;
extern const syntax_symbols_t	syntax_cond_sources;
extern const syntax_symbols_t	syntax_read_kinds;
/* The chip kinds of the machine line and the configuration. */
extern const syntax_symbols_t	syntax_chip_kinds;
/* A part's states, by cm2_array_part_state_t. */
extern const syntax_symbols_t	syntax_part_states;

/* The sense outputs as expect sense names them, by cm2_array_output_t. */
#define SYNTAX_OUTPUT_COUNT	4
extern const char *const	syntax_output_names[SYNTAX_OUTPUT_COUNT];

/* The value of a name in a table; false when the table has no such name. */
bool		syntax_lookup(const syntax_symbols_t *table, const char *name,
		    size_t length, uint32_t *value);
/* The name of a value, or NULL. */
const char	*syntax_name(const syntax_symbols_t *table, uint32_t value);

/* The symbols, if any, an element's field takes in test programs. */
const syntax_symbols_t *syntax_item_symbols(cm2_array_item_kind_t kind,
		    uint32_t field);

/* The opcode names a bundle line starts with. */
typedef enum syntax_op {
	SYNTAX_OP_NOP,
	SYNTAX_OP_LOADA,
	SYNTAX_OP_LOADB,
	SYNTAX_OP_STORE,
	SYNTAX_OP_READ,
	SYNTAX_OP_LOADI,
	SYNTAX_OP_ROUTE,
	SYNTAX_OP_RUG,
	SYNTAX_OP_RUG_W_C,
	SYNTAX_OP_RUG_R_C,
	SYNTAX_OP_RUG_W_A,
	SYNTAX_OP_RUG_R_A,
	SYNTAX_OP_RUG_NEWS,
	SYNTAX_OP_RUG_CUBE,
	SYNTAX_OP_RAW,
	SYNTAX_OP_COUNT
} syntax_op_t;

typedef struct syntax_op_info {
	const char	*name;
	uint8_t		 cm_op;		/* the CM opcode it issues */
	bool		 rug_preset;	/* sets INSTR's rw, ac and news */
	uint8_t		 rug_op;	/* their value, R/W + 2 A/C + 4 NEWS */
} syntax_op_info_t;

extern const syntax_op_info_t	syntax_ops[SYNTAX_OP_COUNT];

/*
 * The names of a bundle line. A line of an opcode name takes the INSTR
 * fields of its opcode, but those the name presets and ROUTE's INSTR<15>,
 * which the odd field sets with the flip-flop, and every bundle field
 * with a name; a raw line takes opcode= and instr= and the bundle
 * fields. A line whose opcode takes no INSTR field, nop or read, takes
 * instead the INSTR fields of the layout of its SPRINT operation
 * (sprint_instr_fields[]), the value its sprint-op= gives without a
 * section suffix (design-sprint-fpu.md 7.5). Every line also takes one
 * name for each named bit of the record's inference masks, formed from
 * cm2_bundle_members[]: the
 * member's name with each "_" as "-", then "-" and the bit's name, in
 * lowercase (provenance-maddr, seq-marks-seq-start-at-zero). The parser
 * and the renderer both read this one description, so what one writes the
 * other reads.
 */
typedef enum syntax_field_kind {
	SYNTAX_FIELD_INSTR,		/* an INSTR field of the opcode */
	SYNTAX_FIELD_BUNDLE,		/* a bundle field */
	SYNTAX_FIELD_ROUTE_ODD,		/* ROUTE's odd: flip-flop, INSTR<15> */
	SYNTAX_FIELD_RAW_OPCODE,	/* raw's opcode= */
	SYNTAX_FIELD_RAW_INSTR,		/* raw's instr= */
	SYNTAX_FIELD_MARK,		/* one bit of an inference mask */
	SYNTAX_FIELD_SPRINT_INSTR	/* an INSTR field of a SPRINT layout */
} syntax_field_kind_t;

/* How a field's values are written. */
typedef enum syntax_values {
	SYNTAX_VALUES_NUMBER,		/* numbers only */
	SYNTAX_VALUES_SYMBOLS,		/* a name from symbols, or a number */
	SYNTAX_VALUES_RUG_REGISTER,	/* a RUG register's name, or a number */
	SYNTAX_VALUES_CODES,		/* a named code only; 0 has no name */
	SYNTAX_VALUES_SPRINT_NAMES	/* a sprint_names name, or a number */
} syntax_values_t;

/*
 * The longest name: a mark's, a member's name and a bit's name of at most
 * 48 characters each, the field table's limit (design-microword.md 5.5),
 * the hyphen between them and the NUL.
 */
#define SYNTAX_NAME_MAX		(48 + 1 + 48 + 1)

typedef struct syntax_field {
	char			 name[SYNTAX_NAME_MAX];
	syntax_field_kind_t	 kind;
	instr_field_id_t	 instr;		/* for SYNTAX_FIELD_INSTR */
	bundle_field_id_t	 bundle;	/* for BUNDLE and ROUTE_ODD */
	bundle_recorder_id_t	 recorder;	/* for SYNTAX_FIELD_MARK */
	unsigned int		 bit;		/* likewise */
	const sprint_instr_field_t *sprint;	/* for SPRINT_INSTR */
	unsigned int		 width;
	syntax_values_t		 values;
	const syntax_symbols_t	*symbols;	/* for SYNTAX_VALUES_SYMBOLS */
	const sprint_names_t	*sprint_names;	/* for SPRINT_NAMES */
	bool			 hex;		/* numbers written in hex */
} syntax_field_t;

/* The most mark bits a line names: 32 per inference mask at most. */
#define SYNTAX_MARK_BITS_MAX	((int)BUNDLE_RECORDER_COUNT * 32)

/*
 * The most INSTR fields a SPRINT layout names: its fields are distinct
 * bits of the 16-bit INSTR.
 */
#define SYNTAX_SPRINT_FIELDS_MAX	16

/* The most names one line takes. */
#define SYNTAX_LINE_FIELDS_MAX						\
	((int)INSTR_FIELD_COUNT + SYNTAX_SPRINT_FIELDS_MAX +		\
	(int)BUNDLE_FIELD_COUNT + 2 + SYNTAX_MARK_BITS_MAX)

/*
 * A bundle's mask of clocked sections, as a bundle line names it; it
 * takes no section suffix, and a line without it clocks every section.
 */
#define SYNTAX_CLOCKED_KEY	"clocked"

/*
 * Fill fields with the names a line of op takes, with the INSTR names of
 * the SPRINT operation sprint_op where the line takes them; returns their
 * count.
 */
size_t		syntax_line_fields(syntax_op_t op, uint32_t sprint_op,
		    syntax_field_t *fields);

/*
 * Fill field with sprint-op= as a line of op takes it, which every
 * bundle line does: the field whose unsuffixed value picks the SPRINT
 * layout of the line's INSTR names.
 */
void		syntax_sprint_op_field(syntax_op_t op, syntax_field_t *field);
/* Set the record's opcode and INSTR to what the name alone gives. */
void		syntax_line_start(syntax_op_t op,
		    cm2_section_record_t *record);
uint32_t	syntax_field_get(const syntax_field_t *field,
		    const cm2_section_record_t *record);
void		syntax_field_set(const syntax_field_t *field,
		    cm2_section_record_t *record, uint32_t value);
/* The name of a field's value, or NULL. */
const char	*syntax_field_value_name(const syntax_field_t *field,
		    uint32_t value);
/* The value of a field's value name; false when it has no such name. */
bool		syntax_field_value_lookup(const syntax_field_t *field,
		    const char *name, size_t length, uint32_t *value);

#define SYNTAX_UNNAMED_COMMENT						\
	" # fields without a test-program name are not shown"

/*
 * Write one bundle as a bundle line, without its line end: the opcode,
 * clocked= when the bundle does not clock every one of the sections, then
 * each field the first clocked section's record sets, then each field in
 * which another clocked section's record differs, with its section
 * suffix. The records of the sections outside the mask are not read.
 * Fields the syntax cannot name (unnamed ENC codes) are listed in a
 * trailing comment. On a line that takes SPRINT's INSTR names, they are
 * those of the first clocked section's SPRINT operation; a bundle with
 * INSTR bits that layout does not name is written as raw.
 */
void		syntax_render_bundle(FILE *stream, const cm2_bundle_t *bundle,
		    uint32_t sections);

/*
 * The keys of init and expect lines, which the parser and the renderer
 * both read. An element's indices are written as the keys of the index
 * bits its kind uses (cm2_array_field_info_t.uses); a field of an element
 * by its name in the item table; the value of a plane, a written bit or a
 * RUG read under the value key.
 */
typedef enum syntax_index_key {
	SYNTAX_KEY_CHIP,
	SYNTAX_KEY_ROW,
	SYNTAX_KEY_SECTION,
	SYNTAX_KEY_ENTRY,
	SYNTAX_INDEX_KEY_COUNT
} syntax_index_key_t;

typedef struct syntax_index_key_info {
	const char	*name;
	uint8_t		 uses;		/* its CM2_ARRAY_USES_* bit */
} syntax_index_key_info_t;

extern const syntax_index_key_info_t
		syntax_index_keys[SYNTAX_INDEX_KEY_COUNT];

#define SYNTAX_VALUE_KEY	"value"

/*
 * The index of an init or expect sprint line in the one array of several
 * elements its path passes, if any (design-sprint-fpu.md 7.5).
 */
#define SYNTAX_SPRINT_INDEX_KEY	"index"

/*
 * An entry of the inference record, restored by an init line: init
 * inference NAME cycle=N, NAME as the inference registry names it.
 */
#define SYNTAX_INFERENCE_TARGET	"inference"
#define SYNTAX_INFERENCE_CYCLE_KEY	"cycle"

/*
 * A repeat of a period of several bundles: repeat N period=P, followed by
 * the period's P bundle lines.
 */
#define SYNTAX_PERIOD_KEY	"period"

/*
 * A field packed into one element, as a pipeline line names it: its bits
 * in the element, and whether its width on a line is instead one bit per
 * sense line of the section (array_section_lines()).
 */
typedef struct syntax_packed_key {
	const char		*name;
	unsigned int		 shift;
	unsigned int		 width;
	bool			 per_line;
	bool			 hex;
	const syntax_symbols_t	*symbols;
} syntax_packed_key_t;

typedef struct syntax_packed_keys {
	const syntax_packed_key_t	*keys;
	size_t				 count;
} syntax_packed_keys_t;

/* A pipeline entry's outputs, and the read-data register. */
extern const syntax_packed_keys_t	syntax_outputs_keys;
extern const syntax_packed_keys_t	syntax_rdata_keys;

/*
 * Write the init line, with its line end, that restores one element to
 * value. A memory element is written with both fields of its word,
 * reading the other from the array, so the line restores the word
 * exactly.
 */
void		syntax_render_init(FILE *stream, const cm2_array_t *array,
		    const cm2_array_item_t *item, uint64_t value);

#endif /* CM2_ARRAY_PROGRAM_SYNTAX_H */

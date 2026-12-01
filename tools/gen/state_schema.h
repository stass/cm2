/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The state schema generator's reader and model.
 *
 * A schema file declares the owners of one subsystem's state, one
 * directive per line: the output files, the headers they include, the
 * context type every hook receives, enumerations, and owners with their
 * reset kinds, fields and members, each described by its "means" lines.
 * ss_read() turns the text into an ss_schema_t, refusing what a line
 * cannot be: bad syntax, an unknown directive or attribute, an attribute
 * given twice, a malformed number, a bad name, a name that resolves to
 * nothing or to two declarations, and every check on numbers or on one
 * line alone. Checks that relate lines are Datalog constraints, which
 * state-gen evaluates on the facts the model gives (tools/gen/state.dl).
 *
 * The schema is a developer's file, still read as untrusted: the file,
 * its lines, its names and every count are bounded by the limits below,
 * each line is scanned once, and a refusal is one diagnostic,
 * "FILE:LINE: message", in the error record.
 *
 * The model's texts point into the reader's own copy of the file, so it
 * lives as long as the schema. This file and state_schema.c link nothing
 * from libcm2: the generator must build when its outputs are stale.
 */

#ifndef CM2_TOOLS_GEN_STATE_SCHEMA_H
#define CM2_TOOLS_GEN_STATE_SCHEMA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The file's limits, the microword field table's. */
#define SS_MAX_BYTES		(1024 * 1024)
#define SS_MAX_LINE		1000
#define SS_MAX_LINES		10000

/* The longest name, not counting its NUL. */
#define SS_NAME_MAX		47
/* The longest C type, C constant or header path, not counting its NUL. */
#define SS_TEXT_MAX		127

#define SS_MAX_OWNERS		64
#define SS_MAX_FIELDS		512	/* in one owner */
#define SS_MAX_MEMBERS		512	/* in one owner */
#define SS_MAX_RESET_KINDS	8	/* in one owner */
#define SS_MAX_VALUES		256	/* in one enumeration */
#define SS_MAX_ENUMS		64
#define SS_MAX_HEADERS		32	/* include lines, and uses lines */
#define SS_MAX_BYTES_LENGTH	(1024 * 1024)	/* N of a bytes:N kind */

#define SS_ERROR_MAX		(SS_MAX_LINE + 256)

/* The output line's files, in its order. */
typedef enum ss_output {
	SS_OUTPUT_TYPES,	/* the types header */
	SS_OUTPUT_FUNCTIONS,	/* the functions header */
	SS_OUTPUT_SOURCE,	/* the source, for public owners */
	SS_OUTPUT_PRIVATE,	/* the private include, for private owners */
	SS_OUTPUT_COUNT
} ss_output_t;

typedef enum ss_form {
	SS_FORM_GENERATED,	/* the emitter writes the struct */
	SS_FORM_PRIVATE,	/* one owning file keeps the struct */
	SS_FORM_DECLARED	/* another header declares the struct */
} ss_form_t;

typedef enum ss_role {
	SS_ROLE_CANONICAL,
	SS_ROLE_PARAMETER,
	SS_ROLE_TRANSIENT
} ss_role_t;

typedef enum ss_kind {
	SS_KIND_UINT,
	SS_KIND_BOOL,
	SS_KIND_ENUM,
	SS_KIND_BYTES,
	SS_KIND_PROV,
	SS_KIND_RECORD,
	SS_KIND_OWNER
} ss_kind_t;

/* An owner's hooks=, as bits. */
#define SS_HOOK_RELATIONS	0x1u
#define SS_HOOK_RESET		0x2u
#define SS_HOOK_LIVE		0x4u

/*
 * A number or a C constant the generator cannot evaluate: a count, a
 * bound or a value. constant is NULL for a number.
 */
typedef struct ss_quantity {
	const char	*constant;
	uint64_t	 number;
} ss_quantity_t;

/*
 * A value a reset rule or a restore= gives. An enumeration value is
 * kept as its number and its name; a C constant only as its text.
 */
typedef struct ss_value {
	ss_quantity_t	 quantity;
	const char	*enum_value;	/* the value's name, or NULL */
} ss_value_t;

typedef enum ss_rule_kind {
	SS_RULE_KEEP,
	SS_RULE_ZERO,		/* the value 0 */
	SS_RULE_VALUE,		/* any other value */
	SS_RULE_NESTED,
	SS_RULE_HOOK
} ss_rule_kind_t;

/* One reset.KIND=RULE attribute. */
typedef struct ss_rule {
	const char	*reset_kind;	/* the KIND as written */
	ss_rule_kind_t	 kind;
	ss_value_t	 value;		/* SS_RULE_ZERO and SS_RULE_VALUE */
} ss_rule_t;

typedef struct ss_enum {
	const char	*name;
	const char	*prefix;
	unsigned int	 line;
	const char	*values[SS_MAX_VALUES];
	unsigned int	 value_lines[SS_MAX_VALUES];
	uint32_t	 value_count;
} ss_enum_t;

/* No field: an index of ss_field_t that names none. */
#define SS_NONE			UINT32_MAX

typedef struct ss_field {
	const char	*name;
	unsigned int	 line;
	uint32_t	 owner;		/* index in ss_schema_t.owners */
	ss_kind_t	 kind;
	/*
	 * For SS_KIND_UINT the width N, for SS_KIND_ENUM the width W of its
	 * encoding, for SS_KIND_BOOL 1; for SS_KIND_BYTES the length N in
	 * bytes; otherwise 0.
	 */
	uint32_t	 width;
	uint32_t	 enum_index;	/* SS_KIND_ENUM */
	uint32_t	 nested;	/* SS_KIND_OWNER: the owner index */
	ss_role_t	 role;
	bool		 array;		/* count= given */
	ss_quantity_t	 count;		/* 1 when no count= */
	const char	*ctype;		/* ctype=, or NULL */
	ss_quantity_t	 maximum;	/* max= or the kind's largest */
	ss_quantity_t	 mask;		/* mask= or the kind's whole width */
	bool		 mask_given;
	bool		 check;
	bool		 live;
	/* length=: the length field's index, or SS_NONE */
	uint32_t	 length;
	const char	*unless_name;	/* unless= as written, or NULL */
	uint32_t	 unless;	/* resolved once its owner ends */
	bool		 restore_given;
	ss_value_t	 restore;
	ss_rule_t	 rules[SS_MAX_RESET_KINDS];
	uint32_t	 rule_count;
	const char	*means;		/* NULL when no means line */
	/* Whether a later field's length= names this one. */
	bool		 is_length;
	/* CM2_SCHEMA_ set bits, from the rules' covers rows. */
	uint32_t	 sets;
} ss_field_t;

typedef struct ss_member {
	const char	*name;
	unsigned int	 line;
	const char	*ctype;
	bool		 array;
	ss_quantity_t	 count;
	const char	*means;
} ss_member_t;

typedef struct ss_owner {
	const char	*name;
	unsigned int	 line;
	ss_form_t	 form;
	uint32_t	 hooks;		/* SS_HOOK_ bits */
	bool		 restore;	/* write T_restore() */
	const char	*reset_kinds[SS_MAX_RESET_KINDS];
	unsigned int	 reset_lines[SS_MAX_RESET_KINDS];
	uint32_t	 reset_count;
	uint32_t	 first_field;	/* fields are contiguous, in order */
	uint32_t	 field_count;
	uint32_t	 first_member;
	uint32_t	 member_count;
	const char	*means;
} ss_owner_t;

/*
 * A declaration in line order: an enumeration or an owner. The emitters
 * walk these so the outputs follow the file.
 */
typedef struct ss_declaration {
	bool		is_owner;
	uint32_t	index;
} ss_declaration_t;

typedef struct ss_schema {
	const char		*outputs[SS_OUTPUT_COUNT];	/* NULL: none */
	unsigned int		 output_line;
	/* The one file that includes the private include, or NULL. */
	const char		*owning;
	unsigned int		 owning_line;
	const char		*includes[SS_MAX_HEADERS];
	uint32_t		 include_count;
	const char		*uses[SS_MAX_HEADERS];
	uint32_t		 use_count;
	const char		*context;
	ss_enum_t		*enums;		/* SS_MAX_ENUMS of them */
	uint32_t		 enum_count;
	ss_owner_t		 owners[SS_MAX_OWNERS];
	uint32_t		 owner_count;
	ss_declaration_t	 declarations[SS_MAX_ENUMS + SS_MAX_OWNERS];
	uint32_t		 declaration_count;
	ss_field_t		*fields;	/* in line order */
	uint32_t		 field_count;
	ss_member_t		*members;	/* in line order */
	uint32_t		 member_count;
	unsigned int		 line_count;
	bool			 has_private;
	bool			 has_prov;
	bool			 has_record;
	/* The reader's copy of the file and the means texts. */
	char			*text;
	char			*means_text;
} ss_schema_t;

typedef struct ss_error {
	char	message[SS_ERROR_MAX];
} ss_error_t;

/*
 * Read length bytes of text, the file at path (named in diagnostics),
 * into schema. Returns false with the diagnostic in error; schema then
 * holds what was read so far, and ss_free() releases it either way.
 */
bool		ss_read(const char *path, const char *text, size_t length,
		    ss_schema_t *schema, ss_error_t *error);

void		ss_free(ss_schema_t *schema);

/* The field's element count and maximum as numbers, when they are. */
bool		ss_quantity_is_number(ss_quantity_t quantity);

/* The widest value of a kind's width, 2^width - 1. */
uint64_t	ss_width_max(uint32_t width);

/* The bytes of one uN or enumeration element's encoding. */
uint32_t	ss_encoded_bytes(const ss_field_t *field);

/* Whether an owner is public: generated or declared. */
bool		ss_owner_is_public(const ss_owner_t *owner);

/* The field a resolved index names in its owner, by name; SS_NONE. */
uint32_t	ss_find_field(const ss_schema_t *schema, uint32_t owner,
		    const char *name);

#endif /* CM2_TOOLS_GEN_STATE_SCHEMA_H */

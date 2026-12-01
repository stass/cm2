/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The array side's fixed tables: the bundle fields the array consumes,
 * the INSTR layout of each opcode, the check-bit code, the flipper's
 * exchangers and the RUG register map. Each is the one place its facts
 * are written down; the decoder, the engines, the test-program parser and
 * the trace renderer all read them from here.
 */

#ifndef CM2_ARRAY_TABLES_H
#define CM2_ARRAY_TABLES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/array.h>
#include <cm2/bundle.h>

#include "array/array_types.h"

/* Bundle fields, in bundle_fields.c. */

/* The array-facing fields of a section record. */
typedef enum bundle_field_id {
	BUNDLE_FIELD_CM_OP,
	BUNDLE_FIELD_INSTR,
	BUNDLE_FIELD_MADDR,
	BUNDLE_FIELD_WE_CNTL,
	BUNDLE_FIELD_ODD,
	BUNDLE_FIELD_CHIP_SELECT,
	BUNDLE_FIELD_ENC_A,
	BUNDLE_FIELD_ENC_B,
	BUNDLE_FIELD_CUBE_CNTL,
	BUNDLE_FIELD_IO_CNTL,
	BUNDLE_FIELD_IO_SELECT,
	BUNDLE_FIELD_SPRINT_OP,
	BUNDLE_FIELD_FP_INSTR,
	BUNDLE_FIELD_FP_LD_STAT,
	BUNDLE_FIELD_FP_DYNAMIC,
	BUNDLE_FIELD_COUNT
} bundle_field_id_t;

/* The codes of the encoded fields the array side acts on (companion 3.9). */
#define ENC_A_LATCH_LED			2
#define ENC_A_CM_PARITY_ERROR		14
#define ENC_B_MATRIX_PARITY_ERROR	2
#define ENC_B_CM_RW			5

/* Who acts on a field, or on one code of an encoded field. */
typedef enum bundle_owner_kind {
	BUNDLE_OWNER_CHIPS,		/* the processor chips */
	BUNDLE_OWNER_MEMORY,		/* the memory port */
	BUNDLE_OWNER_PART,		/* a part, named beside it */
	BUNDLE_OWNER_LIGHTS,		/* the front-panel lights: no state */
	BUNDLE_OWNER_SEQUENCER		/* the sequencer or the cost model */
} bundle_owner_kind_t;

typedef struct bundle_owner {
	bundle_owner_kind_t	kind;
	cm2_array_part_t	part;		/* for BUNDLE_OWNER_PART */
} bundle_owner_t;

/* One named code of an encoded field (ENC-FLD-A, ENC-FLD-B). */
typedef struct bundle_code {
	uint8_t		 code;
	const char	*name;		/* the test-program name */
	bundle_owner_t	 owner;
} bundle_code_t;

typedef struct bundle_field {
	const char	*member;	/* its cm2_bundle_members[] name */
	const char	*name;		/* the microword field's name */
	const char	*program_name;	/* the test-program name, or NULL */
	uint8_t		 width;
	bundle_owner_t	 owner;		/* for a field without codes */
	uint8_t		 also_read_by;	/* bit p: part p may read it too */
	bool		 zero_is_idle;	/* the value 0 acts on nothing */
	bool		 operand;	/* never acts: read with another field */
	const bundle_code_t *codes;	/* the codes array-side parts own */
	size_t		 code_count;
} bundle_field_t;

extern const bundle_field_t	bundle_fields[BUNDLE_FIELD_COUNT];

uint32_t	bundle_field_get(const cm2_section_record_t *record,
		    bundle_field_id_t id);
void		bundle_field_set(cm2_section_record_t *record,
		    bundle_field_id_t id, uint32_t value);

/*
 * The owners a record's cycle fields act on: the owner of each field
 * that holds other than its idle value 0 (every field without an idle
 * value acts) and of each code an encoded field holds. An operand field
 * acts on nothing: its owner reads it only in a cycle that another of
 * its fields makes act. Chip select is
 * the selection's, not the cycle's, and is not among the fields.
 */
array_field_owners_t bundle_fields_owners(const cm2_cycle_fields_t *fields);

/*
 * Whether the field table lists a field for a part: the part owns it,
 * reads it too, or owns one of its codes.
 */
bool	bundle_field_lists_part(bundle_field_id_t id, cm2_array_part_t part);

/*
 * The record's inference masks: the field table's recorder members, which
 * are no hardware value. A bit beyond the names cm2_bundle_members[]
 * gives is not canonical. A member that marks inferences names each bit
 * as the inference registry names the inference it marks, which the
 * array records whenever a record sets the bit; the provenance member
 * instead names values, and the array records a provenance bit's
 * inference only where the cycle uses the value (array_provenance_rows[]).
 * A unit test holds this table to the members.
 */
typedef enum bundle_recorder_id {
	BUNDLE_RECORDER_PROVENANCE,
	BUNDLE_RECORDER_INFERRED,
	BUNDLE_RECORDER_SEQ_MARKS,
	BUNDLE_RECORDER_COUNT
} bundle_recorder_id_t;

typedef struct bundle_recorder {
	const char	*member;	/* its cm2_bundle_members[] name */
	uint8_t		 nbits;		/* the bits the member names */
	bool		 marks_inferences; /* each bit names an inference */
} bundle_recorder_t;

extern const bundle_recorder_t	bundle_recorders[BUNDLE_RECORDER_COUNT];

uint32_t	bundle_recorder_get(const cm2_section_record_t *record,
		    bundle_recorder_id_t id);
/* value must set no bit beyond the member's names; callers check it. */
void		bundle_recorder_set(cm2_section_record_t *record,
		    bundle_recorder_id_t id, uint32_t value);
/* The member a recorder row describes, found by name; NULL if none. */
const cm2_bundle_member_t *bundle_recorder_member(bundle_recorder_id_t id);

/* INSTR layout, in instr_fields.c. */

/* Every INSTR field of every opcode, an index into instr_fields[]. */
typedef enum instr_field_id {
	INSTR_LOADA_FLAGR,
	INSTR_LOADA_BSEL,
	INSTR_LOADA_ALUC,
	INSTR_LOADA_PMODE,
	INSTR_LOADB_COND,
	INSTR_LOADB_INV,
	INSTR_LOADB_ALUS,
	INSTR_LOADB_PMODE,
	INSTR_STORE_FLAGW,
	INSTR_STORE_EDGE,
	INSTR_STORE_CUBE,
	INSTR_STORE_PMODE,
	INSTR_LOADI_DATA,
	INSTR_ROUTE_CYCLE,
	INSTR_ROUTE_CHECK,
	INSTR_ROUTE_XOR,
	INSTR_ROUTE_SNARF,
	INSTR_ROUTE_ODD,
	INSTR_RUG_RW,
	INSTR_RUG_AC,
	INSTR_RUG_NEWS,
	INSTR_RUG_REG,
	INSTR_RUG_PMODE,
	INSTR_FIELD_COUNT
} instr_field_id_t;

/* One INSTR field of one opcode [BETA p. 7]. */
typedef struct instr_field {
	const char	*name;		/* test-program and trace name */
	array_op_t	 op;
	uint8_t		 low_bit;
	uint8_t		 width;
} instr_field_t;

extern const instr_field_t	instr_fields[INSTR_FIELD_COUNT];
extern const size_t		instr_field_count;
/* Per opcode: the INSTR bits BETA p. 7 requires to be 0. */
extern const uint16_t		instr_mbz_mask[ARRAY_OP_COUNT];
/* Per opcode: the bits no chip reads (NOP's, and READ's driven pins). */
extern const uint16_t		instr_dont_care_mask[ARRAY_OP_COUNT];

/* The value of a field in an INSTR word, and a word with it replaced. */
uint16_t	instr_get(uint16_t instr, instr_field_id_t id);
uint16_t	instr_put(uint16_t instr, instr_field_id_t id, uint16_t value);

/* The field of op with the given name; false when op has none. */
bool		instr_field_find(array_op_t op, const char *name,
		    size_t length, instr_field_id_t *id);

/* The mask of a field's bits within INSTR. */
uint16_t	instr_field_mask(instr_field_id_t id);

/* The bits a chip reads of op's INSTR: its fields and must-be-zero bits. */
uint16_t	instr_read_bits(array_op_t op);

/* ROUTE's snarf codes [manual 7.2, after router-utils.sbin4]. */
typedef enum route_snarf {
	ROUTE_SNARF_NONE = 0,
	ROUTE_SNARF_LATCH_EMPTY = 1,
	ROUTE_SNARF_RESET_DETECTORS = 2,
	ROUTE_SNARF_LATCH_MESSAGE_PRESENT = 3,
	ROUTE_SNARF_RESERVED = 4,
	ROUTE_SNARF_MATCH = 5,
	ROUTE_SNARF_LATCH_CELL_ADDRESS = 6,
	ROUTE_SNARF_LATCH_DELIVER = 7
} route_snarf_t;

/* The check-bit code, in ecc.c. */

/* The check bits of the zero word in ECC mode, E(0). */
#define ECC_ZERO_CHECK		0x0f
#define ECC_CHECK_MASK		0x3f

/* What a syndrome says about the word read. */
typedef enum ecc_class {
	ECC_CLEAN,			/* no error */
	ECC_DATA_BIT,			/* data bit `bit` was wrong */
	ECC_CHECK_BIT,			/* check bit `bit` was wrong */
	ECC_UNCORRECTABLE_EVEN,		/* an even syndrome: detected */
	ECC_UNCORRECTABLE_ODD		/* odd, matching no column */
} ecc_class_t;

typedef struct ecc_syndrome {
	ecc_class_t	class;
	uint8_t		bit;
} ecc_syndrome_t;

/* The six row masks of the code, bit i of a mask for memory pin i. */
extern const uint16_t		ecc_row_masks[6];
/* The 64 syndromes, by value. */
extern const ecc_syndrome_t	ecc_syndromes[64];

/* E(D), the ECC-mode check bits [BETA pp. 21-22]. */
uint8_t		ecc_check_bits(uint16_t data);
/* P(D), the parity-mode check bits [BETA p. 21]. */
uint8_t		ecc_parity_check_bits(uint16_t data);
/* G(D): E(D) in ECC mode, P(D) in parity mode. */
uint8_t		ecc_mode_check_bits(uint16_t data, bool parity_mode);

/* What a chip receives and raises when it reads a word D with checks K. */
typedef struct ecc_read {
	uint16_t	data;		/* the word delivered, corrected */
	uint8_t		syndrome;	/* K XOR G(D) */
	uint8_t		errors;		/* ARRAY_ERROR_BIT() codes */
	bool		corrected;	/* a data bit was inverted */
	bool		odd_uncorrectable;	/* a syndrome of odd weight */
} ecc_read_t;

/* The memory check a chip makes when it loads a word, in one mode. */
ecc_read_t	ecc_check_read(uint16_t data, uint8_t check,
		    bool parity_mode);

/* The flipper, in flipper.c. */

/* One exchanger of BETA Table I. */
typedef struct flip_exchanger {
	uint8_t		stage;
	uint8_t		low;		/* the positions it exchanges */
	uint8_t		high;
} flip_exchanger_t;

/* Indexed by control bit: flip0 holds bits 0-15, flip1 bits 16-31. */
extern const flip_exchanger_t	flip_exchangers[32];

/*
 * Permute a chip's 16 values (bit p: processor p's) through the network
 * the control bits set; bit p of the result drives memory pin p.
 */
uint16_t	flip_apply(uint16_t flip0, uint16_t flip1, uint16_t values);

/* The RUG register map, in rug.c. */

/* RUG registers the chips own, by number [BETA pp. 14-18]. */
#define RUG_REG_REQUEST		1	/* the flag-6 plane */
#define RUG_REG_FLIP0		17
#define RUG_REG_FLIP1		18
#define RUG_REG_ERROR		19
#define RUG_REG_STATUS		21
#define RUG_REG_CUBE_CONTROL	22
#define RUG_REG_CUBE_OUT	26
#define RUG_REG_CUBE_IN		27
#define RUG_REG_SPREAD		29
#define RUG_REG_ILLEGAL		30
#define RUG_REG_SINK		31
#define RUG_REG_COUNT		32

/*
 * The Which-Dims-Send code of cube-control (RUG_REG_CUBE_CONTROL) under
 * which a chip's cube pins carry the router's wire outputs and a LOADA
 * with BSEL loads B from the route bus [BETA pp. 7, 23].
 */
#define CUBE_ROUTER_WIRES	19

/* One field of a chip register: a per-chip element at a bit position. */
typedef struct rug_field {
	const char		*name;
	uint8_t			 low_bit;
	uint8_t			 width;
	cm2_array_chip_field_t	 element;	/* where the chip keeps it */
	bool			 writable;	/* a RUG write sets it */
} rug_field_t;

/* What a register is and who owns it. */
typedef enum rug_owner {
	RUG_OWNER_ROUTER,
	RUG_OWNER_CHIPS
} rug_owner_t;

typedef struct rug_register {
	const char		*name;		/* test-program name */
	rug_owner_t		 owner;
	const rug_field_t	*fields;	/* chip registers, from bit 0 */
	size_t			 field_count;
} rug_register_t;

extern const rug_register_t	rug_registers[RUG_REG_COUNT];

/* A register by its test-program name; false when none has it. */
bool		rug_register_find(const char *name, size_t length,
		    uint8_t *reg);

#endif /* CM2_ARRAY_TABLES_H */

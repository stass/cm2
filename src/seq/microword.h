/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The microword decoder's internal interface.
 *
 * The decoded word, the field identifiers, the code constants and the
 * metadata of the fields and rules are generated from the field table
 * into microword_gen.h; they are the only names through which cm2 code
 * reaches a field or a code. This header adds what is written by hand:
 * the datapath view through which a sequencer contributes to its
 * section's records, whose member names the field table's view members
 * must match, and the functions that test a decoded word, set the
 * fields of a raw word and render a decoded word as text. Every function
 * is pure and reentrant: it reads its arguments and the generated constant
 * tables, and writes only through its output pointers.
 */

#ifndef CM2_SEQ_MICROWORD_H
#define CM2_SEQ_MICROWORD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/microcode.h>

#include "seq/microword_gen.h"

/*
 * The type of each member of the datapath view, microword_view_NAME_t for
 * member NAME. The view declares its members with them, and a formed
 * member's generated input structure declares the view members its view=
 * list names with them too, so each view member has one type, written
 * once, wherever it is copied. A view member the field table names
 * without a type here fails to compile.
 */
typedef uint32_t	microword_view_ybus_t;
typedef uint32_t	microword_view_maddr_t;
typedef uint32_t	microword_view_seq_marks_t;
typedef uint16_t	microword_view_chip_select_t;
typedef uint16_t	microword_view_io_select_t;
typedef uint8_t		microword_view_loads_t;
typedef bool		microword_view_odd_t;
typedef bool		microword_view_new_page_t;
typedef bool		microword_view_bound_error_t;

/*
 * What one sequencer's datapath contributes to its section's records for
 * one microword. The sequencer fills it from its computation of the word,
 * before it commits, so each register value is what the output registers
 * capture at the end of the word's cycle, and each flag says what the word
 * does. Every member is canonical: below 2^width of the register or signal
 * it copies. Formation masks each value it takes from the view all the
 * same, so a view that broke this contract could make a record wrong only
 * within the record's widths.
 */
typedef struct microword_datapath {
	microword_view_ybus_t		ybus;		/* the word's Y bus, 32 bits */
	microword_view_maddr_t		maddr;		/* 20 bits: MADDR after the word */
	/*
	 * CM2_SEQ_MARKS_ bits: the readings the sequencer's execution of the
	 * word rests on, each set where the sequencer applies it, after the
	 * trap logic's selection. A trapped word, whose branch-address bus
	 * carries the trap vector, and a branch not taken mark neither
	 * NEXT-ADDRESS-EVERY-FORMAT nor COUNT-EVERY-FORMAT.
	 */
	microword_view_seq_marks_t	seq_marks;
	microword_view_chip_select_t	chip_select;	/* 13 bits: after the word */
	microword_view_io_select_t	io_select;	/* 10 bits: after the word */
	/*
	 * CM2_PROVENANCE_MADDR, _CHIP_SELECT, _ODD and _IO_SELECT for the
	 * registers the word loads, the odd flip-flop counting as loaded
	 * when the word resets or toggles it; set where the sequencer
	 * decides each load.
	 */
	microword_view_loads_t		loads;
	microword_view_odd_t		odd;		/* the odd flip-flop during the word */
	/*
	 * NEW PAGE: the word's MADDR load opens a row, from the row lines and
	 * the page mode the sequencer applies at the load; the page mode
	 * itself stays in the sequencer.
	 */
	microword_view_new_page_t	new_page;
	/*
	 * Any of the bounds checkers' three comparisons fails on the word's
	 * ALU output, whatever the word's BOUND-CHK says.
	 */
	microword_view_bound_error_t	bound_error;
} microword_datapath_t;

/* Whether the word has no undefined code, reserved bit or broken rule. */
bool		microword_defined(const microword_t *w);

/*
 * Whether field id is present in *w: always for a field without a
 * condition, otherwise when its selector holds one of the condition's
 * values.
 */
bool		microword_field_present(const microword_t *w,
		    microword_field_id_t id);

/*
 * Set field id of *raw to value and return true, leaving every other bit
 * as it was; return false, changing nothing, when value does not fit the
 * field's width. A field set under a selector value outside its
 * condition is stored all the same and decodes as absent. For tests and
 * tools.
 */
bool		microword_field_set(cm2_microword_t *raw,
		    microword_field_id_t id, uint32_t value);

/* Set the parity field so that the 128 bits have odd parity. */
void		microword_set_parity(cm2_microword_t *raw);

/*
 * Render the word's present fields, or its faults, writing at most size
 * bytes including the NUL (text may be NULL when size is 0); return the
 * length the whole text needs, as snprintf() does. A buffer of
 * CM2_MICROWORD_TEXT_MAX bytes always holds the whole text.
 *
 * The description lists the present fields in table order, separated by
 * single spaces, each as NAME=VALUE with (MNEMONIC) appended when the
 * value is a defined code; VALUE is decimal for fields up to 4 bits and
 * 0x and lowercase hexadecimal for wider ones. Zero values are left out
 * but for the fields marked shown_when_zero.
 *
 * The explanation names each fault in a clause, the clauses separated by
 * "; ": the undefined codes field by field, the zero rules that find a
 * set bit, the requires rules that do not hold, then even parity. It is
 * empty for a word without a fault.
 */
size_t		microword_describe(const microword_t *w, char *text,
		    size_t size);
size_t		microword_explain(const microword_t *w, char *text,
		    size_t size);

#endif /* CM2_SEQ_MICROWORD_H */

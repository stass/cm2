/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * A rig for the SPRINT part's tests (docs/design-sprint-fpu.md 11): the
 * engine-test machine with SPRINT's model of one version and no FPUs,
 * the SPRINT words of 6.1 built from their fields, each issued as one
 * bundle that clocks every section and observed, and the part's state
 * read back through its readers, which take it from the array's funnel.
 * Memory words are stored with their ECC check bits, or with chosen bits
 * inverted, through the array's restore.
 */

#ifndef CM2_TESTS_SPRINT_RIG_H
#define CM2_TESTS_SPRINT_RIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/inference.h>

#include "array/generator.h"
#include "sprint/sprint.h"

typedef struct sprint_rig {
	array_gen_machine_t	machine;
	cm2_sprint_t		version;
	cm2_fpu_t		fpu;
	uint32_t		processors;
	uint32_t		memory_bits;
	uint32_t		sections;
	cm2_fastpath_set_t	fastpaths;
	bool			strict;
	uint8_t			clocked;	/* the sections words clock */
} sprint_rig_t;

/* SPRINT-OP values (6.1). */
#define SPRINT_RIG_NOP		0
#define SPRINT_RIG_SOP		1
#define SPRINT_RIG_LBL		2
#define SPRINT_RIG_LBH		3
#define SPRINT_RIG_RUG		4
#define SPRINT_RIG_ISOP		5

/* Devices and pointer controls (6.1). */
#define SPRINT_RIG_SINK		0
#define SPRINT_RIG_BYPASS	1
#define SPRINT_RIG_STATUS	2
#define SPRINT_RIG_TA		3
#define SPRINT_RIG_TB		4
#define SPRINT_RIG_TC		5
#define SPRINT_RIG_TD		6
#define SPRINT_RIG_CONDITION	7
#define SPRINT_RIG_PC_ADD	1
#define SPRINT_RIG_PC_CLEAR	2

/* A machine of 32 to 65,536 processors in 1, 2 or 4 sections. */
cm2_status_t	sprint_rig_open(sprint_rig_t *rig, uint32_t processors,
		    uint32_t memory_bits, uint32_t sections,
		    cm2_sprint_t version, cm2_fastpath_set_t fastpaths,
		    cm2_error_t *error);
/* The same with FPUs of a type. */
cm2_status_t	sprint_rig_open_fpu(sprint_rig_t *rig, uint32_t processors,
		    uint32_t memory_bits, uint32_t sections,
		    cm2_sprint_t version, cm2_fpu_t fpu,
		    cm2_fastpath_set_t fastpaths, cm2_error_t *error);
/* The same as a strict machine: the first inference exercised stops it. */
cm2_status_t	sprint_rig_open_strict_fpu(sprint_rig_t *rig,
		    uint32_t processors, uint32_t memory_bits,
		    uint32_t sections, cm2_sprint_t version, cm2_fpu_t fpu,
		    cm2_fastpath_set_t fastpaths, cm2_error_t *error);
void		sprint_rig_close(sprint_rig_t *rig);

/*
 * A fresh rig of rig's configuration, at copy, holding rig's state: the
 * array's canonical state first, then the part's saved form, taken and
 * read through its schema hooks of the part interface as a snapshot
 * takes it, through the part's restore, whose relations it must pass;
 * and rig's inference record, so the two compare equal. CM2_OK, or the
 * failing step's status with what failed in error, with nothing left
 * open.
 */
cm2_status_t	sprint_rig_copy(sprint_rig_t *rig, sprint_rig_t *copy,
		    cm2_error_t *error);
/*
 * The same, the copy a strict machine whatever the rig is: a test sets
 * state up leniently and then sees the first inference the next word
 * exercises.
 */
cm2_status_t	sprint_rig_copy_strict(sprint_rig_t *rig, sprint_rig_t *copy,
		    cm2_error_t *error);

/*
 * Whether two rigs' machines differ in any canonical state, memory and
 * the part included; the first difference goes into difference.
 */
bool		sprint_rig_differ(sprint_rig_t *a, sprint_rig_t *b,
		    char *difference, size_t size);

/*
 * Whether the rig's machine can be saved and restored as it stands: its
 * copy (sprint_rig_copy()) is made and does not differ from it. CM2_OK,
 * or the failing step's status with what failed in error.
 */
cm2_status_t	sprint_rig_restorable(sprint_rig_t *rig, cm2_error_t *error);

/*
 * Section s's count of clocked bundles, the N against which the part's
 * restore checks its relations; UINT64_MAX when the array refuses the
 * read.
 */
uint64_t	sprint_rig_clocked(sprint_rig_t *rig, uint32_t section);

/*
 * Continue the rig on a fresh machine whose inference record is empty:
 * the machine's state, copied as sprint_rig_copy() copies it, into
 * a machine rebuilt in place. A test checks what one phase records this
 * way, since nothing removes an entry from a machine's record. Any
 * failure aborts.
 */
void		sprint_rig_renew(sprint_rig_t *rig);

/*
 * An SOP's fields: each bus's direction (1 a read, SPRINT driving the
 * bus), device and pointer control, and the status capture's SB-WE and
 * SB-PC. A field left out is 0: an MB or FB write of the sink with no
 * pointer control, which is no transfer, and no capture.
 */
typedef struct sprint_rig_sop_fields {
	uint32_t	mb_read, mb_device, mb_pc;
	uint32_t	fb_read, fb_device, fb_pc;
	uint32_t	sb_write, sb_pc;
} sprint_rig_sop_fields_t;

/* The INSTR of an SOP from the fields named, as in
   SPRINT_RIG_SOP_FIELDS(.mb_device = SPRINT_RIG_TA). */
#define SPRINT_RIG_SOP_FIELDS(...)					\
	sprint_rig_sop((sprint_rig_sop_fields_t){ __VA_ARGS__ })
uint16_t	sprint_rig_sop(sprint_rig_sop_fields_t fields);

/*
 * An ISOP's fields (6.1): EVEN-ODD (1 odd), the offset read's device
 * and pointer control, and the memory-bus transfer's direction (1 a
 * read), device and pointer control. A field left out is 0: even, an
 * offset read of the sink with no pointer control, and an MB write of
 * the sink with none, which is no transfer.
 */
typedef struct sprint_rig_isop_fields {
	uint32_t	odd;
	uint32_t	offset_device, offset_pc;
	uint32_t	mb_read, mb_device, mb_pc;
} sprint_rig_isop_fields_t;

/* The INSTR of an ISOP from the fields named, as in
   SPRINT_RIG_ISOP_FIELDS(.odd = 1, .mb_read = 1). */
#define SPRINT_RIG_ISOP_FIELDS(...)					\
	sprint_rig_isop((sprint_rig_isop_fields_t){ __VA_ARGS__ })
uint16_t	sprint_rig_isop(sprint_rig_isop_fields_t fields);

/* The INSTR of a SPRINT-RUG word, from its fields. */
uint16_t	sprint_rig_rug(bool read, uint32_t reg, bool mb_enable);

/*
 * A bundle of one word in every section the rig clocks: SPRINT-OP and
 * INSTR, MADDR and the write enable, the chips' opcode NOP.
 */
cm2_bundle_t	sprint_rig_bundle(const sprint_rig_t *rig, uint32_t op,
		    uint32_t instr, uint32_t maddr, uint8_t we_cntl);

/*
 * A bundle's FPU fields in every section it clocks: LD STAT, STALL
 * negated (the dynamic word) and fp_instr<23:0>.
 */
void		sprint_rig_set_fpu(cm2_bundle_t *bundle, bool ld_stat,
		    bool dynamic, uint32_t fp_instr);

/* Issue a bundle and observe after it, which executes it. */
cm2_status_t	sprint_rig_run(sprint_rig_t *rig, const cm2_bundle_t *bundle,
		    cm2_error_t *error);
/* The same, giving the marks issue derived for the bundle. */
cm2_status_t	sprint_rig_run_marked(sprint_rig_t *rig,
		    const cm2_bundle_t *bundle, cm2_array_issued_t *issued,
		    cm2_error_t *error);
/* The same for one word. */
cm2_status_t	sprint_rig_word(sprint_rig_t *rig, uint32_t op,
		    uint32_t instr, uint32_t maddr, uint8_t we_cntl,
		    cm2_error_t *error);
/* One word with FPU fields beside a SPRINT operation. */
cm2_status_t	sprint_rig_fpu_word(sprint_rig_t *rig, uint32_t op,
		    uint32_t instr, bool ld_stat, bool dynamic,
		    uint32_t fp_instr, cm2_error_t *error);

/*
 * Words that set state the way the 1991 code does: the bypass by LBL and
 * LBH; a register by loading the bypass and writing it with SPRINT-RUG;
 * a register read into the bypass.
 */
cm2_status_t	sprint_rig_load_bypass(sprint_rig_t *rig, uint32_t value,
		    cm2_error_t *error);
cm2_status_t	sprint_rig_write_register(sprint_rig_t *rig, uint32_t reg,
		    uint32_t value, cm2_error_t *error);
cm2_status_t	sprint_rig_read_register(sprint_rig_t *rig, uint32_t reg,
		    cm2_error_t *error);

/* The part's elements, through its readers; false when unreadable. */
bool		sprint_rig_node(sprint_rig_t *rig, uint32_t node,
		    sprint_node_t *element);
bool		sprint_rig_control(sprint_rig_t *rig, uint32_t section,
		    sprint_control_t *element);
bool		sprint_rig_block(sprint_rig_t *rig, uint32_t block,
		    sprint_block_t *element);

/*
 * Node n's memory word at a row: chip 2n holds bits 15:0, chip 2n + 1
 * bits 31:16. Storing gives each half its ECC check bits XOR flips_lo or
 * flips_hi.
 */
bool		sprint_rig_store(sprint_rig_t *rig, uint32_t node, uint32_t row,
		    uint32_t word, uint8_t flips_lo, uint8_t flips_hi);
uint32_t	sprint_rig_memory(sprint_rig_t *rig, uint32_t node,
		    uint32_t row);
uint8_t		sprint_rig_check(sprint_rig_t *rig, uint32_t chip,
		    uint32_t row);

/*
 * The stop's reason and action, "none" without a stop, and the
 * inference record, read with nothing queued (each word is observed).
 */
const char	*sprint_rig_stop(sprint_rig_t *rig);
const char	*sprint_rig_stop_action(sprint_rig_t *rig);
/* The inference a strict-inference stop names; CM2_INFERENCE_NONE else. */
cm2_inference_t	sprint_rig_stop_inference(sprint_rig_t *rig);
bool		sprint_rig_recorded(const sprint_rig_t *rig,
		    cm2_inference_t inference);

/* A sense output sampled now (cm2_array_sample()), 0xdead when refused. */
uint16_t	sprint_rig_sample(sprint_rig_t *rig, cm2_array_output_t output,
		    uint32_t section);

#endif /* CM2_TESTS_SPRINT_RIG_H */

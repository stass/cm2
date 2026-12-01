/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The inference registry: one entry per inference cm2 makes, with its
 * statement and evidence, and the record a machine keeps of the
 * inferences its runs exercised. Source tags are the manual's (BETA, CMIS,
 * SEQSCH, TS87, TS90, ARC61, ARC611, DEF5, IMP, AM2901, IDT402, IDT410,
 * IDT7201, P627); "ARC61 tape 2" paths are in the cm-optional tree of
 * CMSS 6.1 tape 2, and ARC611 paths in the cmss611 archive. VMEC1 is the
 * VMEbus specification. Page numbers are PDF pages, SEQSCH is cited by
 * sheet. "companion" is the manual's companion on the sequencer and its
 * microcode.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <cm2/inference.h>

#include "core/internal.h"

static void	check_inference(cm2_inference_t inference);

/* Indexed by cm2_inference_t; test_inference.c checks every entry. */
static const cm2_inference_info_t inference_infos[CM2_INFERENCE_COUNT] = {
	[CM2_INFERENCE_POWER_UP_ZERO] = {
		.name = "power-up-zero",
		.owner = "design-array.md 6.4",
		.statement = "latches, registers, pending errors and sense "
		    "pipelines start at zero, and memory holds zero words with "
		    "valid check bits",
		.evidence = "no source gives power-up contents; the software "
		    "initializes the RUG registers and clears the flags "
		    "[BETA p. 26], and cold boot clears memory [TS87 p. 30]",
	},
	[CM2_INFERENCE_INSTR_UNUSED_BITS_IGNORED] = {
		.name = "instr-unused-bits-ignored",
		.owner = "design-array.md 5.2",
		.statement = "INSTR bits an opcode requires to be 0 are "
		    "ignored when set",
		.evidence = "BETA requires them to be 0 [BETA p. 7]; the "
		    "6.1.04 microcode sets them in 73 literal array words, "
		    "each of which also issues a SPRINT operation (research "
		    "survey 19, findings 1-2)",
	},
	[CM2_INFERENCE_RUG_RESERVED_NO_OP] = {
		.name = "rug-reserved-no-op",
		.owner = "design-array.md 6.3",
		.statement = "RUG operation 6 (write, A latch, NEWS) does "
		    "nothing but latch CS",
		.evidence = "reserved by BETA [BETA p. 10]; the 6.1.04 "
		    "microcode issues it in 58 literal words, none of which "
		    "writes memory or issues a SPRINT operation (research "
		    "survey 19, finding 3)",
	},
	[CM2_INFERENCE_CHIP_SELECT_DECODE] = {
		.name = "chip-select-decode",
		.owner = "design-array.md 6.8",
		.statement = "with bit 12 clear a section's chip-select bits "
		    "11:0 select the chip of that section with that physical "
		    "address; with bit 12 set a READ or LOADI addresses "
		    "register bits 4:0 of the section's board bits 11:5; all "
		    "of it for register 2 holding the values the 1991 loader "
		    "writes, which the model does not read",
		.evidence = "the 1991 routines form chip-select values as "
		    "physical chip addresses and board numbers [ARC61 tape 2 "
		    "cmis/uc/f6101/mi-read-write.lisp]; cold boot's "
		    "chip-offset probe relies on only the section holding the "
		    "chip answering [ARC61 tape 2 "
		    "paris/hardware/random/f6102/"
		    "shuffle-and-transpose-uc.lisp]; "
		    "the register and its lines [SEQSCH sheets 33, 36]; the "
		    "boards' decode is unknown (manual 22, question 15)",
	},
	[CM2_INFERENCE_CHIP_SELECT_UNMATCHED] = {
		.name = "chip-select-unmatched",
		.owner = "design-array.md 6.8",
		.statement = "a chip-select value that names no chip or board "
		    "of a section selects nothing in that section",
		.evidence = "the 1991 slice reads take all ones from every "
		    "section but the one holding the chip, and the "
		    "chip-offset probe takes a nonzero word to mean that no "
		    "chip answered [ARC61 tape 2 "
		    "cmis/uc/f6101/mi-read-write.lisp, "
		    "paris/hardware/random/f6102/"
		    "shuffle-and-transpose-uc.lisp]",
	},
	[CM2_INFERENCE_UNDRIVEN_BUS_ONES] = {
		.name = "undriven-bus-ones",
		.owner = "design-array.md 6.8",
		.statement = "a section's instruction bus that nothing drives "
		    "in a READ or a register read reads 0xFFFF, on a present "
		    "backplane or an absent one",
		.evidence = "the 1991 slice-read comments say every sequencer "
		    "but the selected chip's assembles all ones [ARC61 tape 2 "
		    "cmis/uc/f6101/mi-read-write.lisp]; BETA gives the bus "
		    "even parity to catch an all-ones word [BETA p. 7]; "
		    "companion 2.11; TMC's framebuffer and CMIOC presence "
		    "tests and its vertical-sync wait across a gang work only "
		    "if a register read no board answers gives 0xFFFF, and "
		    "TMC's comment gives no value for an absent backplane "
		    "(research survey 67, finding 7)",
	},
	[CM2_INFERENCE_BOARD_STATUS] = {
		.name = "board-status",
		.owner = "design-array.md 7.2",
		.statement = "a matrix board's status register reads with bits "
		    "11:0 zero, configuration not busy, and the memory-part "
		    "code of the configured size: 1, 2 or 4 for 64K, 256K or "
		    "1M bits per processor, and 0 for a size without a code, "
		    "which TMC's decoder reports as no memory",
		.evidence = "the layout and error mask are the 1991 software's "
		    "(manual 5.8); TMC's status tester expects bits 11:0, "
		    "DC-on among them, to read 0, skips configuration busy and "
		    "computes the code from the memory size [ARC61 tape 2 "
		    "diagnostics/chip/f6102/matrix-rug-tester.sbin4; research "
		    "survey 39]; the model raises no board error and has no "
		    "configuration memory",
	},
	[CM2_INFERENCE_STATUS_CS_SENSE] = {
		.name = "status-cs-sense",
		.owner = "design-array.md 5.4",
		.statement = "the cs field of the status register reads 1 when "
		    "the chip is selected in the reading cycle",
		.evidence = "BETA's comment names the field after the "
		    "chip-select pin [BETA p. 16]",
	},
	[CM2_INFERENCE_ERROR_REGISTER_CONTENTS] = {
		.name = "error-register-contents",
		.owner = "design-array.md 6.7",
		.statement = "every recorded error loads the syndrome field "
		    "with the cycle's syndrome, and codes raised together set "
		    "their bits together",
		.evidence = "BETA has both fields written on an error [BETA "
		    "p. 14] and the syndrome on memory errors [BETA p. 22]; "
		    "the 1991 error finder reads several bits [ARC61 tape 2 "
		    "hardware/error/f6101/find-cm-error.lisp]",
	},
	[CM2_INFERENCE_ERROR_PIN_ENABLES] = {
		.name = "error-pin-enables",
		.owner = "design-array.md 6.7",
		.statement = "the error pin of bundle k's errors follows "
		    "Error-Enable and Signal-All-Errors as they stand after "
		    "bundle k",
		.evidence = "BETA gives the pin's cycle, not when it samples "
		    "the enables [BETA pp. 21-22]",
	},
	[CM2_INFERENCE_PARTIAL_WRITE] = {
		.name = "partial-write",
		.owner = "design-array.md 6.6",
		.statement = "WE LO writes data lanes 0-7, WE HI lanes 8-15, "
		    "and the check lanes are written with either",
		.evidence = "ROUTE drives one half of the memory pins and "
		    "reads the other [BETA p. 9]; WE LO and WE HI come from "
		    "WE-CNTL (companion 3.11); nothing read places the check "
		    "bits",
	},
	[CM2_INFERENCE_ROUTE_CHECK_LANES] = {
		.name = "route-check-lanes",
		.owner = "design-array.md 6.6",
		.statement = "in ROUTE the chip drives its check lanes with "
		    "the parity-mode check bits of the resolved data lanes",
		.evidence = "in parity mode check pin 0 carries even parity "
		    "and pins 1-5 copy data pins 1-5, and ROUTE keeps each "
		    "half of even weight [BETA p. 21]; other readings fit the "
		    "same text",
	},
	[CM2_INFERENCE_MEMORY_CHECK_IN_LOADI] = {
		.name = "memory-check-in-loadi",
		.owner = "design-array.md 6.3",
		.statement = "LOADI checks the word it loads into C",
		.evidence = "memory is checked when read into the chip [BETA "
		    "p. 21] and LOADI has a mode [BETA p. 9]; the pin table "
		    "lists only instruction errors for LOADI [BETA p. 29]",
	},
	[CM2_INFERENCE_PENDING_ERROR_ANY_OPCODE] = {
		.name = "pending-error-any-opcode",
		.owner = "design-array.md 6.7",
		.statement = "bundle k's errors are recorded and signalled "
		    "whatever bundle k+1 is",
		.evidence = "BETA's NOP and unselected READ drive no error "
		    "[BETA pp. 7, 29], which would lose errors that the "
		    "microcode follows with NOPs",
	},
	[CM2_INFERENCE_ILLEGAL_RUG_READ] = {
		.name = "illegal-rug-read",
		.owner = "design-array.md 5.4",
		.statement = "a RUG read of register 30 returns 0 and raises "
		    "the illegal-RUG error, code 5",
		.evidence = "BETA says writes raise the error and reads return "
		    "zeros [BETA pp. 17-18]; the code's name covers reads "
		    "[BETA p. 14]",
	},
	[CM2_INFERENCE_RUG_SPY_WRITABLE] = {
		.name = "rug-spy-writable",
		.owner = "design-array.md 5.4",
		.statement = "RUG writes set the status register's input and "
		    "global latches",
		.evidence = "BETA types both as spy fields, loaded by the chip "
		    "and from the RUG [BETA pp. 15-16]; the 1991 write mask "
		    "writes status, error and spy fields [ARC61 tape 2 "
		    "defs/beta/f6101/interpret-rug.lisp]",
	},
	[CM2_INFERENCE_RUG_READ_SIDE_EFFECTS] = {
		.name = "rug-read-side-effects",
		.owner = "design-array.md 6.3",
		.statement = "RUG-R-A and RUG-R-C load ALU-SUM and COND",
		.evidence = "the cycle definitions say so; a note on the same "
		    "page says the implementation may not [BETA p. 9]",
	},
	[CM2_INFERENCE_IO_PIN_RELEASED] = {
		.name = "io-pin-released",
		.owner = "design-array.md 6.3",
		.statement = "a LOADA whose chip's I/O line no board drives "
		    "loads 0 into the I/O latch",
		.evidence = "nothing read covers the released pin",
	},
	[CM2_INFERENCE_GLOBAL_LINE_TIMING] = {
		.name = "global-line-timing",
		.owner = "design-array.md 6.10",
		.statement = "a global sample sees the line of the bundle "
		    "issued two cycles before it, and only that bundle's",
		.evidence = "the 1991 microcode samples at that distance "
		    "[ARC61 tape 2 paris/hardware/common/f6101/"
		    "execute-nano-instr.lisp]",
	},
	[CM2_INFERENCE_READ_DATA_TIMING] = {
		.name = "read-data-timing",
		.owner = "design-array.md 6.10",
		.statement = "a READ's word reaches the read-data register "
		    "two cycles after the READ and stays until the next "
		    "READ's word replaces it",
		.evidence = "the 1991 slice reads take the register two words "
		    "after a READ in one routine and three in the others; May "
		    "1991 comments describe a third-cycle latch (companion "
		    "2.11; research survey 19, finding 12)",
	},
	[CM2_INFERENCE_ERROR_SENSE_PATH] = {
		.name = "error-sense-path",
		.owner = "design-array.md 6.10",
		.statement = "the error lines a sample sees carry the errors "
		    "of the bundle issued three cycles before it",
		.evidence = "BETA pp. 21, 29; companion 2.5; SEQSCH sheet 34; "
		    "against it, BETA p. 28's error during the current cycle",
	},
	[CM2_INFERENCE_SECTION_HALVES] = {
		.name = "section-halves",
		.owner = "design-array.md 6.10",
		.statement = "line h of a section serves the chips whose index "
		    "within the section has bit 9 equal to h",
		.evidence = "two global and two CM error lines per sequencer "
		    "[SEQSCH sheets 5, 38, 40-41]; chip-select bit 9 delayed "
		    "into the read-data and quarter PALs [SEQSCH sheet 34]",
	},
	[CM2_INFERENCE_MEMORY_ADDRESS_ALIAS] = {
		.name = "memory-address-alias",
		.owner = "design-array.md 5.5",
		.statement = "a memory of 2^m bits per processor decodes "
		    "MADDR lines 0 to m - 1 and ignores the lines above, for "
		    "the sequencer's lines and for SPRINT's RAS/CAS register "
		    "placed on the same lines",
		.evidence = "design 5.2; the boards' wiring of rows and "
		    "columns to the lines, an inference rated strong (manual "
		    "5.3); under it the sequencer's rearrangement and SPRINT's "
		    "settings agree on every pin (research survey 23)",
	},
	[CM2_INFERENCE_RUG_UNUSED_BITS] = {
		.name = "rug-unused-bits",
		.owner = "design-array.md 5.4",
		.statement = "unused bits of the status, cube-control and "
		    "router registers read 0",
		.evidence = "nothing read covers them",
	},
	[CM2_INFERENCE_LOADI_BIT_ORDER] = {
		.name = "loadi-bit-order",
		.owner = "design-array.md 6.8",
		.statement = "LOADI gives INSTR bit p to processor p",
		.evidence = "no source states it; companion 3.11 infers it; "
		    "the 1991 routines that select one processor shift a one "
		    "to the processor's position within its chip and pass it "
		    "to a LOADI as data, and the CMIS manual gives their "
		    "effect, that processor's context flag set and every "
		    "other cleared, which needs this order though it states "
		    "none [ARC61 tape 2 cmis/uc/f6101/mi-read-write.lisp, "
		    "processor-to-mask-and-chip, called by "
		    "CMIS-SELECT-PROCESSOR and "
		    "CMIS-SELECT-PROCESSOR-INTERNAL; CMIS p. 20; research "
		    "survey 30, findings 1-2]; no file of ARC611's run-time "
		    "libraries, programs and microcode directories, or of "
		    "tape 2's cm-optional tree, names the routines except "
		    "where they are defined",
	},
	[CM2_INFERENCE_UNCORRECTABLE_SYNDROME] = {
		.name = "uncorrectable-syndrome",
		.owner = "design-array.md 6.6",
		.statement = "an odd syndrome that matches no column is "
		    "uncorrectable, and the chip delivers the word as read",
		.evidence = "BETA guarantees detection only of even syndromes "
		    "[BETA p. 22]; the 1991 syndrome table treats every other "
		    "syndrome as uncorrectable [ARC61 tape 2 "
		    "defs/beta/f6101/ecc.lisp]",
	},
	[CM2_INFERENCE_PARITY_ERROR_EXECUTES] = {
		.name = "parity-error-executes",
		.owner = "design-array.md 6.3",
		.statement = "a cycle with an instruction-parity error still "
		    "executes",
		.evidence = "nothing read says the chip suppresses it",
	},
	[CM2_INFERENCE_READ_DATA_CORRECTED] = {
		.name = "read-data-corrected",
		.owner = "design-array.md 6.3",
		.statement = "READ drives the corrected word",
		.evidence = "the chip corrects what it reads [BETA pp. 14, "
		    "21]; READ drives the data read [BETA p. 8]",
	},
	[CM2_INFERENCE_CUBE_CHIP_PARITY] = {
		.name = "cube-chip-parity",
		.owner = "design-array.md 6.9",
		.statement = "the group CUBE-CNTL calls even is the "
		    "even-parity group, the chips whose physical chip address "
		    "has an even number of 1s, and the group it calls odd is "
		    "the odd-parity group",
		.evidence = "CUBE-CNTL names an even and an odd group of "
		    "chips [companion 3.11]; BETA's NEWS cycle pairs sending "
		    "on the even chips with latching on the odd ones and the "
		    "reverse [BETA p. 24]; the 1991 NEWS microcode sends from "
		    "the even group to the odd and back, each chip on the "
		    "wire where its Gray-coded address along the axis and "
		    "its successor's differ, so NEWS along every axis of a "
		    "geometry spanning the chips works only if the groups "
		    "are the address-parity classes [ARC61 tape 2 "
		    "paris/hardware/news-scan/f6100/news-uc.lisp, "
		    "paris/hardware/mechanisms/f6101/vp-mechanism-uc.lisp; "
		    "research survey 30, findings 3-5; manual 7.1, an "
		    "inference there]; the NEWS code runs both phases and is "
		    "symmetric in the naming, so that the even group is the "
		    "even-parity one rests on the names alone, and the "
		    "physical address on board wiring no drawing shows and "
		    "on cold boot's even/odd bit, the parity of a chip's "
		    "physical number (manual 16.4)",
	},
	[CM2_INFERENCE_NEXT_ADDRESS_EVERY_FORMAT] = {
		.name = "next-address-every-format",
		.owner = "design-microword.md 16.2",
		.statement = "the branch-address bus takes LIT<17:0> under "
		    "every LIT-VERT value",
		.evidence = "the trap-mux PALs take LIT<17:4> without LIT-VERT "
		    "[SEQSCH sheet 22]; 101 reachable branch words outside "
		    "format 3 jump within their routines (research survey "
		    "13); the shuffle routines' source asks for it [S-SHUF]; "
		    "TMC's linker fixes up bits 32-49 in such words (research "
		    "survey 18.4)",
	},
	[CM2_INFERENCE_COUNT_EVERY_FORMAT] = {
		.name = "count-every-format",
		.owner = "design-microword.md 16.2",
		.statement = "the counter loads LIT<15:0> from the "
		    "branch-address bus under every LIT-VERT value",
		.evidence = "the counter loads from the bus the branch address "
		    "uses; 29 LDCT words load it in formats 0 and 1 (research "
		    "survey 21, finding 3)",
	},
	[CM2_INFERENCE_ALU_BYTE_EVERY_FORMAT] = {
		.name = "alu-byte-every-format",
		.owner = "design-microword.md 16.2",
		.statement = "INSTR<11:4> takes microword bits 56-63 under "
		    "every LIT-VERT value, LIT-32 and FP-NULL included",
		.evidence = "the documentation's equation has no LIT-VERT "
		    "term [S-UWDEFS]; 28 LOADI words in format 0 need it, 20 "
		    "of them in a routine whose source names the whole "
		    "instruction as one constant [S-FLIP] (research survey "
		    "21, finding 2); the "
		    "descriptions of LIT-VERT's codes name the ALU field in "
		    "format 6 (finding 11)",
	},
	[CM2_INFERENCE_INSTR_ROUTE_ODD] = {
		.name = "instr-route-odd",
		.owner = "design-microword.md 16.2",
		.statement = "the documentation's \"OP6\" is CM opcode 6, "
		    "ROUTE, so INSTR<15> is the odd flip-flop in ROUTE",
		.evidence = "ROUTE's bit 15 is ODD [BETA p. 7]; the PAL "
		    "forming INSTR<15:12> takes the odd flip-flop and the "
		    "opcode and has a ROUTEOP output [SEQSCH sheet 31]; the "
		    "March 1987 definition gives opcode 6 as ROUTE with bit 15 "
		    "the ODD flag (research survey 24)",
	},
	[CM2_INFERENCE_MADDR_SAME_WORD] = {
		.name = "maddr-same-word",
		.owner = "design-microword.md 16.2",
		.statement = "MADDR loaded by a word is in effect for that "
		    "word's own nanoinstruction",
		.evidence = "the MADDR PALs and the instruction PALs are both "
		    "registered outputs [SEQSCH sheets 29, 31]; the front-end "
		    "routines that make one access load MADDR in the word that "
		    "issues it (companion 2.5)",
	},
	[CM2_INFERENCE_CHIP_SELECT_SAME_WORD] = {
		.name = "chip-select-same-word",
		.owner = "design-microword.md 16.2",
		.statement = "chip select loaded by a word is in effect for "
		    "that word's own nanoinstruction",
		.evidence = "the 1991 slice-read routine loads it in the word "
		    "that issues its second READ [ARC61 tape 2, "
		    "paris/hardware/common/f6101/common-ucode-uc.lisp, "
		    "EXECUTE-READ-32] (design-array.md 5.1)",
	},
	[CM2_INFERENCE_ODD_BEFORE_CHANGE] = {
		.name = "odd-before-change",
		.owner = "design-microword.md 16.2",
		.statement = "a word's nanoinstruction and write enables take "
		    "the odd flip-flop as it stood before the word's own "
		    "change",
		.evidence = "the outputs are registered at the edge that also "
		    "changes the flip-flop [SEQSCH sheets 29, 31]; no word of "
		    "the image depends on it (research survey 21, finding 5)",
	},
	[CM2_INFERENCE_PAGE_MODE_SAME_WORD] = {
		.name = "page-mode-same-word",
		.owner = "design-microword.md 16.2",
		.statement = "the page mode a word sets applies to that word's "
		    "own MADDR load",
		.evidence = "the same pipeline argument as for MADDR; the "
		    "new-page PALs combine the page mode with the row "
		    "comparison into a registered signal [SEQSCH sheet 29]; "
		    "no word of the image depends on it (research survey 21, "
		    "finding 5)",
	},
	[CM2_INFERENCE_STATIC_FPARG_ABSENT] = {
		.name = "static-fparg-absent",
		.owner = "design-microword.md 16.2",
		.statement = "STATIC-FPARG-INSTR has no effect on a CM-2 "
		    "sequencer",
		.evidence = "the bit is a later sequencer change that the "
		    "loader treats as marking a CM-200 (research survey 16, "
		    "finding 45)",
	},
	[CM2_INFERENCE_OPCODE_IGNORES_BOUND_ERROR] = {
		.name = "opcode-ignores-bound-error",
		.owner = "design-microword.md 16.2",
		.statement = "the CM and SPRINT operations a word issues reach "
		    "the boards as the microword gives them, whatever the "
		    "bounds comparisons say",
		.evidence = "the opcode PAL takes the three bound errors "
		    "without BOUND-CHK [SEQSCH sheet 32]; what it does with "
		    "them is unknown (companion 2.8; research survey 16.3, "
		    "finding 34); a NOP issues nothing to suppress or alter "
		    "(an inference)",
	},
	[CM2_INFERENCE_SEQ_START_AT_ZERO] = {
		.name = "seq-start-at-zero",
		.owner = "design-sequencer.md 6.5",
		.statement = "a start after reset runs the reset word, a jump "
		    "to address 0 that empties the stack",
		.evidence = "the loader's routine names; SEQ-I cleared to JZ "
		    "(companion 4.8, a strong inference)",
	},
	[CM2_INFERENCE_SEQ_BRANCH_TIMING] = {
		.name = "seq-branch-timing",
		.owner = "design-sequencer.md 6.4",
		.statement = "a transfer has no delay slot: its target "
		    "executes in the next slot; JMAP and CJV are plain jumps; "
		    "the bank bits follow the model's rules",
		.evidence = "companion 2.2, 2.4, 2.5; the BANKSW PAL or a "
		    "timed branch on a board would settle it",
	},
	[CM2_INFERENCE_SEQ_ALU_SHIFT_ENDS] = {
		.name = "seq-alu-shift-ends",
		.owner = "design-sequencer.md 6.3",
		.statement = "register-file and Q shifts fill with 0, and Q "
		    "does not feed the register file's end",
		.evidence = "companion 2.6; [DEF5 p. 20]; the shift "
		    "multiplexers' wiring is not recovered",
	},
	[CM2_INFERENCE_SEQ_ALU_LOGIC_CARRY] = {
		.name = "seq-alu-logic-carry",
		.owner = "design-sequencer.md 6.3",
		.statement = "the carry a logic function produces is the "
		    "2901's group terms composed by lookahead",
		.evidence = "[AM2901 p. 5-8, figure 9]; [IDT402]; the "
		    "49C402A's own carry equations are not in hand",
	},
	[CM2_INFERENCE_SEQ_IFIFO_MODEL] = {
		.name = "seq-ififo-model",
		.owner = "design-sequencer.md 6.6",
		.statement = "the input FIFO has a prefetching holding register "
		    "refilled at each slot's commit, outside the capacity; a "
		    "pop of an empty register is ignored; parity is checked "
		    "at the refill; empty is the chips' flag, as HSTAT shows "
		    "it too, and the holding register does not count",
		.evidence = "the 1991 FIFO test expects the chips empty after "
		    "one word to a core that pops nothing, full after 513, "
		    "and UCSR0 bit 18 set while the register holds the only "
		    "word [ARC61 tape 2 diagnostics/microcontroller/f6100/"
		    "uc-fifo.sbin4] (research survey 31, finding 2); "
		    "companion 2.10; [IDT7201 pp. 4, 10]; [SEQSCH sheets 1, "
		    "38]; HSTAT's bit passes the undrawn Nexus, and the U140 "
		    "equations are not recovered",
	},
	[CM2_INFERENCE_SEQ_OFIFO_MODEL] = {
		.name = "seq-ofifo-model",
		.owner = "design-sequencer.md 6.6",
		.statement = "the output FIFO's half registers follow the "
		    "model's rules; a push to full chips is held as one "
		    "pending word, which the next host pop's commit writes "
		    "to the chips; forced parity corrupts the pushed word; a "
		    "load of the registers while a word is pending is the "
		    "stop ofifo-overrun, not part of the reading",
		.evidence = "the field definitions [ARC611 "
		    "rev-4-uwdefs-ram]; [IDT7201 p. 4]; [SEQSCH sheet 3]; "
		    "four 1991 diagnostics expect a word pushed while the "
		    "chips hold 512 to be read after them [ARC61 tape 2 "
		    "diagnostics/microcontroller/f6100/uc-fifo.sbin4] "
		    "(research survey 31, finding 4); the U216 equations are "
		    "not recovered",
	},
	[CM2_INFERENCE_SEQ_FIFO_LINES] = {
		.name = "seq-fifo-lines",
		.owner = "design-sequencer.md 6.6",
		.statement = "input ready means room for at least 256 words, "
		    "and condition 6 is true from 257 words",
		.evidence = "manual 10.2; condition 6's half-full sense is "
		    "drawn [SEQSCH sheets 2, 21, 38], and the 1991 branch "
		    "test expects it from 257 words if the name OFIR is "
		    "condition 6 inverted, by the assembler's naming rule "
		    "(research survey 31, finding 5); the U186 equations are "
		    "not recovered",
	},
	[CM2_INFERENCE_SEQ_TRAP_MODEL] = {
		.name = "seq-trap-model",
		.owner = "design-sequencer.md 6.8",
		.statement = "a trap takes one slot; the sources have a fixed "
		    "priority; vectors 0 and 3 keep RUN and save the word of "
		    "the deciding slot, vector 0 through the composite error "
		    "the slot after the latch; host vectors change neither "
		    "the enable nor RUN and save nothing; the trapped word's "
		    "other fields execute",
		.evidence = "companion 3.7, 4.7 (the trap diagnostic's "
		    "expectations); [DEF5 p. 18] (the priority and the host "
		    "vectors); a registered TRAP PAL that sees every source "
		    "[SEQSCH sheet 22]",
	},
	[CM2_INFERENCE_SEQ_COMPOSITE_ERROR] = {
		.name = "seq-composite-error",
		.owner = "design-sequencer.md 6.8",
		.statement = "every error latch counts into the composite "
		    "error under its mask",
		.evidence = "companion 4.7; the error PAL equations are not "
		    "recovered",
	},
	[CM2_INFERENCE_SEQ_BOUNDS_MODEL] = {
		.name = "seq-bounds-model",
		.owner = "design-sequencer.md 6.7",
		.statement = "in a word with BOUND-CHK 0 that does not load "
		    "MADDR, one that loads nothing or loads a bound "
		    "register, the bounds checkers compare as for a MADDR "
		    "load, inclusively and with the bound registers as "
		    "committed, and latch a failing comparison",
		.evidence = "manual 5.6; [SEQSCH sheets 22, 30] (BOUND-CHK "
		    "alone gates the errors); TMC's MADDR diagnostic "
		    "expects no error from its checked bound loads "
		    "[research survey 38, finding 6]; the U292 and EREGA "
		    "PAL equations are not recovered",
	},
	[CM2_INFERENCE_SEQ_MADDR_LINE_18] = {
		.name = "seq-maddr-line-18",
		.owner = "design-sequencer.md 6.7",
		.statement = "memory-size code 1 places address bit p9 on "
		    "MADDR line 18",
		.evidence = "manual 5.3; research survey 23, finding 8; the "
		    "1991 board's MADDR PALs are not recovered",
	},
	[CM2_INFERENCE_SEQ_NEW_PAGE_ROWS] = {
		.name = "seq-new-page-rows",
		.owner = "design-sequencer.md 6.7",
		.statement = "NEW PAGE compares the row lines, above the "
		    "installed memory size too",
		.evidence = "manual 5.4; [SEQSCH sheet 29]; the new-page PAL "
		    "equations are not recovered",
	},
	[CM2_INFERENCE_SEQ_TIME_SHARE_FROM_Y] = {
		.name = "seq-time-share-from-y",
		.owner = "design-sequencer.md 6.2",
		.statement = "the time-sharing register loads from the Y bus",
		.evidence = "the field definitions [ARC611 rev-4-uwdefs-ram], "
		    "against [SEQSCH sheet 4]; six loads of the image that "
		    "tell the readings apart and the comments of "
		    "common-ucode-uc.lisp (research survey 27, finding 5; "
		    "companion 2.10)",
	},
	[CM2_INFERENCE_SEQ_DBUS_LAYOUTS] = {
		.name = "seq-dbus-layouts",
		.owner = "design-sequencer.md 6.2",
		.statement = "the chip-select D-bus source and the op and FP "
		    "source have the model's bit layouts",
		.evidence = "the field definitions [ARC611 rev-4-uwdefs-ram]; "
		    "[DEF5 p. 6]; companion 3.12; the D-bus drivers' wiring "
		    "is not recovered",
	},
	[CM2_INFERENCE_SEQ_SCRATCH_MODEL] = {
		.name = "seq-scratch-model",
		.owner = "design-sequencer.md 6.2",
		.statement = "the scratch RAM's counter wraps and latches, its "
		    "write timing and its forced parity follow the model's "
		    "rules",
		.evidence = "[IMP p. 21]; [SEQSCH sheet 14]; the scratch PALs "
		    "are not recovered",
	},
	[CM2_INFERENCE_SEQ_GLOBAL_PATH] = {
		.name = "seq-global-path",
		.owner = "design-sequencer.md 6.10",
		.statement = "a sequencer ORs its section's two global lines, "
		    "and its source latch selects that OR or the shift "
		    "register as its global output",
		.evidence = "manual 7.6, which leaves how a sequencer combines "
		    "its two lines open",
	},
	[CM2_INFERENCE_SEQ_STACK_MODEL] = {
		.name = "seq-stack-model",
		.owner = "design-sequencer.md 6.4",
		.statement = "stack full latches when a push leaves 33 entries",
		.evidence = "[SEQSCH sheets 21-22]; [IDT410]; the stack-full "
		    "term is not recovered",
	},
	[CM2_INFERENCE_SEQ_BREAKPOINT_HOLD] = {
		.name = "seq-breakpoint-hold",
		.owner = "design-sequencer.md 6.5",
		.statement = "a breakpoint holds the sequencer before its word "
		    "executes, and the trap image shows the word; a hold on "
		    "the word of trap vector 0 or 3 keeps the trap's image "
		    "and saves none",
		.evidence = "the field definitions [ARC611 rev-4-uwdefs-ram]; "
		    "companion 4.7; no source covers the vector case; the "
		    "clock state machine's program is not recovered",
	},
	[CM2_INFERENCE_SEQ_CM_ERROR_HALVES] = {
		.name = "seq-cm-error-halves",
		.owner = "design-sequencer.md 6.8",
		.statement = "half 0's error line sets the lower CM error bit "
		    "and half 1's the upper",
		.evidence = "an upper and a lower bit (manual 8.5); two error "
		    "lines per sequencer [SEQSCH sheets 5, 38, 40-41]; "
		    "chip-index bit 9 divides a section (section-halves); "
		    "pairing lower with half 0 follows the names only",
	},
	[CM2_INFERENCE_SEQ_RDATA_PARITY] = {
		.name = "seq-rdata-parity",
		.owner = "design-sequencer.md 6.8",
		.statement = "read-data parity never latches an error",
		.evidence = "manual 5.7; the checker's enable is not recovered",
	},
	[CM2_INFERENCE_SEQ_PM_MODEL] = {
		.name = "seq-pm-model",
		.owner = "design-sequencer.md 6.2",
		.statement = "PERF-MON codes act on the next slot; the monitor "
		    "counts once per LS edge, and not while the core runs no "
		    "slot; a load or a clear of the count in a slot replaces "
		    "that slot's count",
		.evidence = "the field definitions [ARC611 rev-4-uwdefs-ram]; "
		    "manual 9.4; design-timing.md 16.3; the monitor's clock "
		    "logic is not recovered",
	},
	[CM2_INFERENCE_SEQ_SPARE_BITS] = {
		.name = "seq-spare-bits",
		.owner = "design-sequencer.md 6.2",
		.statement = "the microword's spare bits do nothing",
		.evidence = "the field definitions name them spare [ARC611 "
		    "rev-4-uwdefs-ram]; on the July 1987 board WCS-SP-1 and "
		    "WCS-SP-6 reach only the control-store parity tree "
		    "[SEQSCH]; no source gives any a function",
	},
	[CM2_INFERENCE_SEQ_UCCSD_WORD_ORDER] = {
		.name = "seq-uccsd-word-order",
		.owner = "design-sequencer.md 7.2",
		.statement = "UCCSD carries words 0 to 3 of a microword in "
		    "order, and its cursor wraps",
		.evidence = "companion 6; [DEF5 p. 19]; the 1987 board's write "
		    "path is not recovered",
	},
	[CM2_INFERENCE_SEQ_HOST_REGISTERS] = {
		.name = "seq-host-registers",
		.owner = "design-sequencer.md 5.4, 7.2",
		.statement = "written UCSR0 bits read back, bits 30:29 "
		    "included; UCSR0 bits 16 to 21 read 1 when their "
		    "condition holds; UCSR1's reserved bits read 1; a "
		    "running core's UCCSA read carries its bank bits; "
		    "register reads have good parity",
		.evidence = "manual 8.5, 10.2: the rev 4 drawing's "
		    "non-inverting buffers, against the March 1987 "
		    "definition's ready sense",
	},
	[CM2_INFERENCE_SEQ_RESET_EFFECTS] = {
		.name = "seq-reset-effects",
		.owner = "design-sequencer.md 6.5",
		.statement = "RESET leaves U140 marking the input holding "
		    "register empty while the register keeps its word, and "
		    "clears the trap enable; a reset held active keeps every "
		    "member it clears cleared, so a write to a core held in "
		    "reset leaves it equal to its reset image",
		.evidence = "RESET empties both FIFOs: the reset nets reach "
		    "both FIFOs' chips, the output registers and U140 "
		    "[SEQSCH sheets 1, 3, 4, 27], and the 1991 FIFO test "
		    "expects both empty after a reset [ARC61 tape 2 "
		    "diagnostics/microcontroller/f6100/uc-fifo.sbin4] "
		    "(research survey 31, finding 1); the holding register "
		    "has no clear [SEQSCH sheet 1]; U140's and the trap "
		    "PAL's equations are not recovered",
	},
	[CM2_INFERENCE_SEQ_REGISTERS_2_3] = {
		.name = "seq-registers-2-3",
		.owner = "design-sequencer.md 5.3",
		.statement = "register 2 keeps bits 10:0 and reads them back "
		    "at once, bit 11 reads 0, and bits 31:12, which no "
		    "drawing shows driven, read 1 as UCSR1's undriven bits "
		    "do; register 3 reads 0xFFFFFFFF, the state in which "
		    "bit 31 turns the EEPROM's outputs off; a write of "
		    "register 3 and one that sets register 2 bit 11, which "
		    "would drive the sequencer EEPROM, are the stop "
		    "nvm-access, not part of the reading",
		.evidence = "manual 10.3 and 8.5 (the bus pull-ups); [SEQSCH "
		    "sheet 6] with the ALS652's function table; TMC's "
		    "hard-error report reads register 3 on every hard "
		    "error and only prints it (research survey 68); no dump of "
		    "the EEPROM with its provenance is known",
	},
	[CM2_INFERENCE_NEXUS_SIGNAL_PATH] = {
		.name = "nexus-signal-path",
		.owner = "design-partitions.md 6.4",
		.statement = "the Nexus groups the sequencers by R0's write "
		    "ports, one group per host for ports that name it with "
		    "the disable bit clear and a group of one for each port "
		    "with it set; writes reach the host's write group; every "
		    "member of a group receives in the same slot, with no "
		    "added cycle, the OR of the group's global outputs and "
		    "FIFO lines formed from the group's lines; a host's input "
		    "lines and exception come from its write group and its "
		    "output lines from its read source, absent values when "
		    "it has none; a direct read answers from the named "
		    "sequencer, and without the direct bit the read port's "
		    "sequencer field selects nothing",
		.evidence = "manual 3.3, 7.6; companion 2.3, 2.10; [P627 "
		    "FIG. 5]; research survey 16.2, finding 19; the driver "
		    "and the loader leave the read port's sequencer field at "
		    "different values for one gang (research survey 52, "
		    "finding 14); the Nexus schematic or its PAL equations "
		    "are not recovered",
	},
	[CM2_INFERENCE_NEXUS_ERROR_COMBINE] = {
		.name = "nexus-error-combine",
		.owner = "design-partitions.md 6.5",
		.statement = "NEXUS ERROR, status register 1 bit 31 and a "
		    "host's exception are the OR of the committed composite "
		    "errors of the consumer's group, for a host its write "
		    "group",
		.evidence = "companion 4.7; [DEF5 p. 30]; the Nexus's error "
		    "logic and the sequencer's error PAL equations are not "
		    "recovered",
	},
	[CM2_INFERENCE_NEXUS_GANG_READ] = {
		.name = "nexus-gang-read",
		.owner = "design-partitions.md 6.3",
		.statement = "a host read acts on every sequencer of its "
		    "source's group, and waits until each can",
		.evidence = "the loader's scratch-RAM sizing has every member "
		    "of a gang answer each round while the host reads one "
		    "word, and the SPRINT configuration read that follows "
		    "would return a stale counter if a read removed the "
		    "source's word alone [ARC611 etc.sun4/coldboot-paris, "
		    "static analysis] (manual 16.4, step 8; research survey "
		    "52, findings 6 and 23)",
	},
	[CM2_INFERENCE_NEXUS_READ_ARBITRATION] = {
		.name = "nexus-read-arbitration",
		.owner = "design-partitions.md 6.3",
		.statement = "without the direct bit, a POP answers from the "
		    "member of the read group whose section the quarter tag "
		    "of the lowest member's oldest output word names, or from "
		    "the lowest member when no member holds that section, a "
		    "word's tag being the two chip-select bits above its "
		    "section's chip bits as the pushing word finds the "
		    "register; a register read without the direct bit "
		    "answers from the lowest member; the tags are those of "
		    "register 2 holding the values the 1991 loader writes, "
		    "which the model does not read",
		.evidence = "manual 3.3: without the direct bit the "
		    "sequencers decide; the output FIFO latches the QTR PAL's "
		    "QTR with each word's upper half, the PAL takes "
		    "chip-select bits 11:8 delayed by two clock stages, and "
		    "it drives MEM QTR to the Nexus with the oldest word's QTR "
		    "among its inputs [SEQSCH sheets 3, 34, 42] (manual 5.8; "
		    "research survey 52, findings 16, 18 and 19); cold boot "
		    "sizes a 65,536-processor gang as 65,536 through reads "
		    "only the holder's section answers, as 16,384 under a "
		    "lowest-member rule (research survey 52, findings 11 and "
		    "12); the driver's suspend reads a gang's status register "
		    "0 and UCCSA without the direct bit (research survey "
		    "52.1, finding 24); the Nexus drawing and the QTR PAL's "
		    "equations would settle it (manual 22, question 6)",
	},
	[CM2_INFERENCE_FEBI_UNIT_CHAIN] = {
		.name = "febi-unit-chain",
		.owner = "design-partitions.md 6.13",
		.statement = "an interrupt acknowledge is offered to the FEBI "
		    "units in ascending unit number, and the first that "
		    "requests its level answers",
		.evidence = "the VME daisy chain runs in slot order [VMEC1 "
		    "chapter 4, rule 4.4]; nothing fixes the units' slots, "
		    "which only an installation's slot order settles",
	},
	[CM2_INFERENCE_HALTED_SECTION_UNCLOCKED] = {
		.name = "halted-section-unclocked",
		.owner = "design-partitions.md 6.2",
		.statement = "a sequencer that runs no slot clocks no cycle of "
		    "its section: the section's chips, memory and latches "
		    "keep their state, and its sense pipeline and error "
		    "check advance only with its own clocked bundles; such a "
		    "sequencer still sends the Nexus its global output, from "
		    "its committed source latch and shift register or its "
		    "section's lines as they stand",
		.evidence = "the clock state machine makes the processor "
		    "boards' clock and takes RUN, BREAKPOINT, CONTINUE and "
		    "COMP TRAP [SEQSCH sheet 20] (research survey 16.3, "
		    "finding 26); against it, the constant clock of the "
		    "error-capture PALs may run while the sequencer is "
		    "halted (companion 3.8)",
	},
	[CM2_INFERENCE_FEBI_VME_LANES] = {
		.name = "febi-vme-lanes",
		.owner = "design-febi.md 5.1",
		.statement = "the FEBI decodes aligned D8, D16 and D32 accesses "
		    "within one word in big-endian VME byte order; a "
		    "misaligned or word-crossing cycle never reaches it, "
		    "because the funnel refuses one as a protocol error, no "
		    "source giving the board's answer; a local partial write "
		    "changes only its selected writable lanes",
		.evidence = "manual 10.2 gives the register map, not the "
		    "narrow-cycle decode; vbutil's _test_access_err expects "
		    "access error from a D16 store to read-only registers "
		    "[ARC611 etc.sun4/vbutil, static analysis], which "
		    "supports D16 decode and permission-first ordering only",
	},
	[CM2_INFERENCE_FEBI_CSR_WRITE_ONE_CLEAR] = {
		.name = "febi-csr-write-one-clear",
		.owner = "design-febi.md 5.2",
		.statement = "writing one to a CSR condition bit clears it and "
		    "writing zero preserves it; the controls take the values "
		    "written; a CSR write rests on this only where the other "
		    "reading, condition bits that store what is written, "
		    "leaves different latches after the write's soft reset "
		    "and the access's sampling: when the write pulses no soft "
		    "reset and a selected latch that is set, or written one, "
		    "has no FIFO or CM-exception condition true after the "
		    "access to set it again",
		.evidence = "the manual's inference (manual 10.2, 16.2; "
		    "question 25), supported by the driver's clear before a "
		    "Nexus read, its interrupt handler and HBUS-dirty reset, "
		    "and by the loader",
	},
	[CM2_INFERENCE_FEBI_CONDITION_LEVEL] = {
		.name = "febi-condition-level",
		.owner = "design-febi.md 5.2",
		.statement = "the FIFO and CM-exception latches sample their "
		    "live conditions after each access or signal-changing "
		    "commit, so a condition still true sets its latch again "
		    "after a clear, and a slot's effects are sampled from the "
		    "first whole nanosecond after its start; access, timeout "
		    "and parity set on their events; enables gate the "
		    "interrupt only",
		.evidence = "vbutil's _InterruptTest clears the latches with "
		    "the input FIFO still empty and expects the condition and "
		    "an interrupt again [ARC611 etc.sun4/vbutil, static "
		    "analysis] (research survey 26), for the IFMT, IFIR and "
		    "OFOR latches only; against it, sys/cmreg.h describes "
		    "becoming empty or ready (manual 10.2); the CM-exception "
		    "latch's level sampling is the model's own extension",
	},
	[CM2_INFERENCE_FEBI_HSTAT_ERRORS] = {
		.name = "febi-hstat-errors",
		.owner = "design-febi.md 5.3",
		.statement = "HSTAT bit 2 is the OR of the access, timeout and "
		    "parity latches; bit 4 remembers an attempted HBUS access "
		    "while disabled until the timeout latch is cleared; bit 7 "
		    "is input ready with neither bit 2 nor the CM exception; "
		    "bit 15 is output ready with bit 2 clear; unassigned bits "
		    "read zero",
		.evidence = "manual 10.2 gives the fields, not the composition "
		    "of the pending error or the lifetime of the disabled "
		    "indication",
	},
	[CM2_INFERENCE_FEBI_HBUS_METADATA] = {
		.name = "febi-hbus-metadata",
		.owner = "design-febi.md 5.3",
		.statement = "a launched HBUS transaction records its select "
		    "and write data at issue and successful read data at "
		    "completion; a failed read keeps the last data; the "
		    "retained parity bit is the transmitted one, odd over "
		    "the word unless forced; validity changes only on an "
		    "acknowledged transfer; a local last-data write replaces "
		    "that storage without an HBUS cycle and clears its "
		    "metadata provenance",
		.evidence = "manual 10.1, 10.2 establish the fields, not these "
		    "sampling or parity conventions",
	},
	[CM2_INFERENCE_FEBI_HBUS_SELECT] = {
		.name = "febi-hbus-select",
		.owner = "design-febi.md 5.3",
		.statement = "the HBUS register selects follow the Lisp "
		    "register numbers: FIFO 4 read and 1 write, UCSR0 5 and "
		    "2, UCSR1 6, UCSR2 7, Nexus R0 8 and 9, Nexus shadow 10 "
		    "and 11, UCCSA 12 and 13, UCCSD 14 and 15; the no-op "
		    "keeps the previous select",
		.evidence = "manual 10.1; vmefebi-low-level.c lines 511-547 "
		    "[ARC611]; no select is established for the no-op",
	},
	[CM2_INFERENCE_FEBI_EEPROM_ALIAS] = {
		.name = "febi-eeprom-alias",
		.owner = "design-febi.md 5.5",
		.statement = "the EEPROM byte an offset selects is ((offset - "
		    "0x8000) / 4) & 0x7FF, so the four 8 KB ranges of the "
		    "window reach the same 2,048 bytes",
		.evidence = "manual 10.2 gives the documented words at "
		    "0x8000-0x9FFC and a reserved window of 8,192 words, not "
		    "the address decode",
	},
	[CM2_INFERENCE_FEBI_EEPROM_HIGH_ZERO] = {
		.name = "febi-eeprom-high-zero",
		.owner = "design-febi.md 5.5",
		.statement = "an EEPROM word reads as its byte zero-extended, "
		    "and a write to the high three lanes changes no byte",
		.evidence = "manual 10.2 gives the low byte only; no source "
		    "gives the high bits",
	},
	[CM2_INFERENCE_FEBI_EEPROM_EMPTY_LOG] = {
		.name = "febi-eeprom-empty-log",
		.owner = "design-febi.md 5.5",
		.statement = "without an EEPROM image the FEBI's EEPROM holds "
		    "zero bytes, an empty maintenance log",
		.evidence = "manual 10.2: the EEPROM holds a maintenance log "
		    "and the factory contents are unknown",
	},
	[CM2_INFERENCE_FEBI_EEPROM_WRITE] = {
		.name = "febi-eeprom-write",
		.owner = "design-febi.md 5.5",
		.statement = "an enabled low-byte write is accepted at its "
		    "stamp, clears not-busy and commits the byte at the cost "
		    "model's completion event; reads while busy return the "
		    "old byte; writes while busy or with the enable clear are "
		    "ignored; clearing the enable does not cancel an accepted "
		    "write",
		.evidence = "the examined utility writes with the enable set "
		    "and waits for not-busy (manual 10.2); the busy timing "
		    "and the exceptional-write rules are unknown",
	},
	[CM2_INFERENCE_FEBI_FIFO_WAIT] = {
		.name = "febi-fifo-wait",
		.owner = "design-febi.md 6.2",
		.statement = "a read of an empty output FIFO waits for a word "
		    "until the HBUS limit or the master deadline, with no "
		    "partial pop",
		.evidence = "the board acknowledges such a read and the empty "
		    "chips leave the data undriven [SEQSCH sheets 7, 8; "
		    "IDT7201 p. 4]; the driver's read path waits once for "
		    "output ready, then reads every requested word before it "
		    "tests for a timeout [ARC611 sys/cm.c] (manual 12.1; "
		    "research survey 31, finding 6); the Nexus and the FEBI "
		    "are not drawn",
	},
	[CM2_INFERENCE_FEBI_HBUS_DIRTY] = {
		.name = "febi-hbus-dirty",
		.owner = "design-febi.md 6.2",
		.statement = "a decoded D32 FIFO read or write with HBUS "
		    "enabled sets HBUS dirty when its transaction launches, "
		    "even if it is not acknowledged or its wait expires; no "
		    "other access sets it",
		.evidence = "sys/cm.c names the counter cms_ififo_busy_ticks "
		    "and IdleTimer reads UCSR0 after sampling dirty [ARC611 "
		    "sys/cm.c]; vbutil treats dirty on a Nexus-status read "
		    "as a board correction (research survey 16, finding 23); "
		    "the exact activity is unknown (manual 10.2)",
	},
	[CM2_INFERENCE_FEBI_MISSING_TARGET] = {
		.name = "febi-missing-target",
		.owner = "design-febi.md 6.3",
		.statement = "no-op reads and writes, accesses with HBUS "
		    "disabled and routes with no selected sequencer wait, "
		    "unacknowledged, for the HBUS or master expiry without "
		    "reaching a target",
		.evidence = "manual 10.2 sets timeout for the no-op and for a "
		    "disabled access but specifies neither the no-op's "
		    "directions nor the disabled cycle's completion time",
	},
	[CM2_INFERENCE_FEBI_ERROR_RESPONSE] = {
		.name = "febi-error-response",
		.owner = "design-febi.md 6.3",
		.statement = "at an HBUS expiry or a write to a read-only "
		    "register (HSTAT, UCSR1 or UCSR2), CSR bit 16 selects BERR "
		    "instead of OK; a failed read returned as OK "
		    "reads all ones in its selected lanes; a master expiry "
		    "returns TIMEOUT whatever bit 16 says; none of these "
		    "affects the target",
		.evidence = "the diagnostic expects a bus error from "
		    "read-only writes (research survey 16, finding 21); "
		    "manual 10.2 establishes the latch and bit 16's name, "
		    "not every reply value",
	},
	[CM2_INFERENCE_FEBI_PARITY_POLICY] = {
		.name = "febi-parity-policy",
		.owner = "design-febi.md 6.3",
		.statement = "outgoing data carries odd parity, complemented "
		    "when forced; an input push keeps its parity flag for "
		    "the sequencer to check; with checking on, a bad register "
		    "write is suppressed, a register read with a mismatch or "
		    "invalid indication reports a parity error without side "
		    "effect and a bad output word is consumed and reported; "
		    "unacknowledged routes expire unchecked; only a forced "
		    "transfer the FEBI puts on the HBUS, acknowledged and not "
		    "suppressed by its own check, raises the Nexus parity "
		    "event, so a dropped push does and a suppressed R0 or "
		    "shadow write does not; disable-on-error clears the HBUS "
		    "enable on an access, timeout or parity error or a CM "
		    "exception",
		.evidence = "manual 10.2 names the parity controls and error "
		    "but not the checking and suppression rules; "
		    "vmefebi-code.lisp lines 871-873 supports disabling HBUS "
		    "on a CM exception [ARC611]",
	},
	[CM2_INFERENCE_FEBI_DEADLINE_ABORT] = {
		.name = "febi-deadline-abort",
		.owner = "design-febi.md 6.4",
		.statement = "at the master deadline an unfinished cycle is "
		    "cancelled whole: the timeout latch sets, "
		    "disable-on-error applies, issued metadata and a "
		    "launched FIFO access's dirty bit remain, a failed read "
		    "keeps the last data, and no push, pop, register write, "
		    "cursor movement or reset of that transfer happens then "
		    "or later; a deadline that ties the HBUS expiry in one "
		    "tick wins, and when H is the earlier nanosecond of that "
		    "tick the target is cancelled at H with no HBUS-expiry "
		    "effect and the timeout follows at D",
		.evidence = "the residual state after an externally "
		    "terminated cycle is unknown (manual 22, question 6)",
	},
	[CM2_INFERENCE_NEXUS_ACCESS_CONTROL] = {
		.name = "nexus-access-control",
		.owner = "design-febi.md 8.2",
		.statement = "R0 bit 30 clears the old access field before the "
		    "same write installs its other writable fields, a "
		    "replacement claim included; a shadow access needs a "
		    "nonzero R1-R3 selection owned by the calling host, and "
		    "another host's claim leaves it unacknowledged",
		.evidence = "the driver's cm_write_nexstat writes bit 30 with "
		    "its own claim and verifies it [ARC611 sys/cm.c lines "
		    "2683-2694]; against it only the name of "
		    "clear-nexus-busy-bits in test-rev-3-nexus.lisp, never "
		    "checked (manual 3.3; research survey 26, finding 8)",
	},
	[CM2_INFERENCE_NEXUS_NVRAM_ENABLE] = {
		.name = "nexus-nvram-enable",
		.owner = "design-febi.md 8.3",
		.statement = "R2's NVRAM output and chip enables are active "
		    "low, and 0xC0000000 is the powered-down control pattern; "
		    "every R2 bit stores its written value",
		.evidence = "the manual's inference (manual 3.3); the rev 3 "
		    "register walk excludes only bits 31, 30 and 8, and "
		    "write-nexus-nvram preserves bits 15:9 "
		    "(test-rev-3-nexus.lisp lines 303, 896)",
	},
	[CM2_INFERENCE_NEXUS_R3_STORAGE] = {
		.name = "nexus-r3-storage",
		.owner = "design-febi.md 8.3",
		.statement = "R3 bits 30:17, the exception disables and the "
		    "clock code store their written values; parity-error "
		    "bits are retained events whose reset bits read zero, "
		    "and writing reset with a coincident parity event leaves "
		    "the event set; thermal warnings read zero; bit 31 reads "
		    "one while the NVRAM is idle and powered down",
		.evidence = "write-nexus-nvram treats zero in bit 31 as busy "
		    "and the commented clock setter masks bit 31 "
		    "(test-rev-3-nexus.lisp lines 840, 892-904); the error "
		    "mask and warning writes are not established (manual "
		    "3.3; research survey 16, finding 18)",
	},
	[CM2_INFERENCE_FEBI_IRQ_LATCHED] = {
		.name = "febi-irq-latched",
		.owner = "design-febi.md 9.1",
		.statement = "the interrupt enables test the latched "
		    "conditions, a change of level moves the request "
		    "atomically, and IACK clears no condition",
		.evidence = "manual 10.2, 16.2 give the conditions and enables, "
		    "and the driver clears conditions in its handler, but "
		    "they do not state these rules",
	},
	[CM2_INFERENCE_FEBI_LOCAL_RESET] = {
		.name = "febi-local-reset",
		.owner = "design-febi.md 10.1",
		.statement = "construction and VME bus reset zero the CSR "
		    "controls, retained transaction state and vector, clear "
		    "the latches and cancel an HBUS transfer; soft reset is a "
		    "pulse that reads zero, clears the latches, the last HBUS "
		    "data and its transaction metadata and cancels a "
		    "transfer, storing "
		    "the other controls its write selects and keeping the "
		    "vector; after either reset live-condition sampling "
		    "resumes; neither touches the EEPROM and its accepted "
		    "write, the Nexus or the sequencer; for the controls "
		    "construction and a bus reset leave the evidence leaves "
		    "two states, zero and the driver's set-up word "
		    "0x001A00B2, and a decision rests on this only when the "
		    "two give it different results; neither records it "
		    "itself, and a soft reset records it at once",
		.evidence = "manual 10.2, 16.2 describe the driver's "
		    "disable, reset and setup sequence, not the electrical "
		    "reset effects; the set-up word is CM_CSR_INIT in ARC611 "
		    "sys/cmreg.h, written by cmreset in sys/cm.c",
	},
	[CM2_INFERENCE_NEXUS_POWER_UP] = {
		.name = "nexus-power-up",
		.owner = "design-febi.md 10.1",
		.statement = "a new machine's Nexus is in the state cmpowerup "
		    "leaves: R0 routing zero, R1 zero, R2 0xC0000000 and R3 "
		    "reading 0x80000924, not electrical power-up",
		.evidence = "manual 3.3; research survey 16, finding 19 "
		    "(the software's 0x7FFF reset and disable write); "
		    "against it, test-nexus-powerup-state in "
		    "test-rev-3-nexus.lisp expects R2 and R3 mostly zero at "
		    "electrical startup",
	},
	[CM2_INFERENCE_FEBI_DISCONNECTED_IMAGE] = {
		.name = "febi-disconnected-image",
		.owner = "design-febi.md 10.2",
		.statement = "a disconnected FEBI reads zero except a CSR of "
		    "0xF0200000 and an HSTAT of 0x00000034, which report "
		    "errors and no FIFO readiness, so the driver's error "
		    "check after its R0 read records no host port for it; "
		    "writes and reset complete at their stamp and change "
		    "nothing, IACK passes, and IRQ and credit are zero",
		.evidence = "the driver's clear before an R0 read finds an "
		    "error after the read and skips the interface (manual "
		    "16.2); that this image succeeds is an inference",
	},
	[CM2_INFERENCE_FEBI_VME_AM] = {
		.name = "febi-vme-am",
		.owner = "design-febi.md 14.1",
		.statement = "the FEBI answers only address modifier 0x3D, "
		    "supervisor-data A24",
		.evidence = "the mappings and runs establish the cycles used, "
		    "not every modifier the board decodes (evidence map 10; "
		    "research survey 10); vbutil's _TestAmode expects a "
		    "corrected board not to answer A32 cycles [ARC611 "
		    "etc.sun4/vbutil, static analysis]",
	},
	[CM2_INFERENCE_FEBI_IFIFO_FULL] = {
		.name = "febi-ififo-full",
		.owner = "design-febi.md 6.2",
		.statement = "a write to a full input FIFO completes at its "
		    "stamp like an accepted one, with the same bookkeeping, "
		    "enqueues nothing and sets no condition",
		.evidence = "the sequencer board acknowledges every FIFO "
		    "access whatever the FIFOs hold, the chips ignore the "
		    "write, nothing records it, and no full line leaves the "
		    "board [SEQSCH sheets 1, 2, 7, 8, 42; IDT7201 p. 4] "
		    "(manual 12.1; research survey 31, finding 3); that the "
		    "Nexus and the FEBI pass the acknowledge on unchanged is "
		    "the inference",
	},
	[CM2_INFERENCE_SEQ_DIAGNOSTIC_MODE] = {
		.name = "seq-diagnostic-mode",
		.owner = "design-sequencer.md 6.5",
		.statement = "with UCSR0 bit 3 set, a sequencer executes its "
		    "words as with the bit clear, the array lines it samples "
		    "read as they would, and a word whose own record is idle "
		    "sends the boards nothing they act on; a word that would "
		    "itself send a bundle that is not idle is the stop "
		    "diagnostic-mode, not part of the reading",
		.evidence = "the March 1987 definition forces the opcodes and "
		    "controls sent to the boards to no-operations in the "
		    "mode [DEF5 p. 14]; TMC's 1991 sequencer diagnostics run "
		    "with the bit set by default and expect the sequencer's "
		    "own units to work (research survey 33, finding 12); the "
		    "1991 board's equations for the mode are not recovered",
	},
	[CM2_INFERENCE_CUBE_CNTL_PINS] = {
		.name = "cube-cntl-pins",
		.owner = "design-router.md 6.2",
		.statement = "the microword's four cube signals reach every "
		    "chip's SENDR and LATCHR pins as their names say",
		.evidence = "the signal names (companion 3.11); no board "
		    "drawing shows the wiring (design 7)",
	},
	[CM2_INFERENCE_CUBE_PIN_UNDRIVEN] = {
		.name = "cube-pin-undriven",
		.owner = "design-router.md 6.1",
		.statement = "a cube pin that no chip drives reads 0 when a "
		    "chip latches it",
		.evidence = "none; the least surprising value, and the 1991 "
		    "router software routes on machines whose absent "
		    "dimensions' pins have no far chip, which works only if "
		    "they read 0 or something else keeps their bits out",
	},
	[CM2_INFERENCE_CUBE_GROUP_CUT] = {
		.name = "cube-group-cut",
		.owner = "design-router.md 6.1",
		.statement = "a cube wire whose far chip is in another "
		    "partition group or an unclocked section carries "
		    "nothing, so the pin carries only its own chip's drive",
		.evidence = "register 2's machine-size code presumably cuts "
		    "the wires through the DIM PAL, whose equations are not "
		    "drawn (SEQSCH sheet 34); cutting by group makes each "
		    "group the machine it would be alone (decision D25)",
	},
	[CM2_INFERENCE_CUBE_TRANSFER_POST_LOAD] = {
		.name = "cube-transfer-post-load",
		.owner = "design-router.md 6.2",
		.statement = "a cube transfer sends the R and cube-select its "
		    "own cycle loads, and latches through the cube-select, "
		    "I/O latch and edge latch its own cycle loads",
		.evidence = "LATCHR is unclocked, the latch open while the "
		    "pin is asserted [BETA pp. 24-25]; BETA's NEWS cycle; the "
		    "1991 NEWS loop's single STORE per processor loads "
		    "cube-select and both sends and latches (ARC61 tape 2 "
		    "paris/hardware/news-scan/f6100/news-uc.lisp)",
	},
	[CM2_INFERENCE_CUBE_OUT_REGISTER] = {
		.name = "cube-out-register",
		.owner = "design-router.md 5.2",
		.statement = "RUG register 26 reads the router's wire output "
		    "on a chip whose Which-Dims-Send is 19",
		.evidence = "TMC's heart switch tests read the register under "
		    "Which-Dims-Send 19 and list the values as the wire "
		    "outputs (heart-tester.lisp); BETA gives no reading "
		    "[BETA p. 17]",
	},
	[CM2_INFERENCE_REQUEST_WRITE] = {
		.name = "request-write",
		.owner = "design-router.md 6.6",
		.statement = "a STORE to flag 6 loads the router's REQUEST "
		    "latch from R in every processor, whatever COND",
		.evidence = "a write of flag 6 strobes what the last LOADB "
		    "read into the request latch [BETA p. 5]; the 1991 send "
		    "writes flag 6 in llsrs whose COND is the test flag, "
		    "which its set-up clears before the first petit cycle, "
		    "so under a write masked by COND no send could request "
		    "(router-uc.lisp, the llsr macro, DELIVERY-SETUP and "
		    "phase 1); BETA lets some route ops load the latch "
		    "[BETA p. 15], but the send names flag 6 as the write "
		    "flag only in the two llsrs that inject and the sink "
		    "flag in every other, which matters only if the STORE "
		    "loads it (research survey 48, finding 3)",
	},
	[CM2_INFERENCE_ROUTER_TRANSFERS] = {
		.name = "router-transfers",
		.owner = "design-router.md 6.5",
		.statement = "a LOADA copies RBP into RBI, the last exit bits "
		    "into heart-out and each parity unit's first latch into "
		    "its second; a STORE copies RBP into RBI and loads the "
		    "parity command from its CUBE field",
		.evidence = "BETA's STORE loads RBI from RBP [BETA p. 8]; the "
		    "heart tester's flush and hold-merge sequences, its "
		    "switch lists for heart-out, the function-box tester's "
		    "comment and the message-parity tester (research survey "
		    "40, findings 2 and 7; 40.1, finding 11)",
	},
	[CM2_INFERENCE_ROUTER_HEART_PATH] = {
		.name = "router-heart-path",
		.owner = "design-router.md 6.8",
		.statement = "the heart's forward data path: modes from the "
		    "last ROUTE's cycle field, two latches per cell, valved "
		    "rows to the wires, merged rows to the next column",
		.evidence = "every heart-out and cube-out value of TMC's "
		    "forward heart switch test, nine variants failing "
		    "(research survey 40, finding 2; 40.1, finding 11); the "
		    "CM-1 router's heart (manual 7.2)",
	},
	[CM2_INFERENCE_ROUTER_HEART_BACKWARD] = {
		.name = "router-heart-backward",
		.owner = "design-router.md 6.9",
		.statement = "the heart's backward data path: the entry latch, "
		    "one latch per cell, the wire inputs latched in H, the "
		    "wires, the exit through the grant mapping; the router "
		    "output is the bits leaving column 0 in the ROUTE, which "
		    "S(0) takes; wire 11 carries the bit the next ROUTE's "
		    "entry takes as the LOADA will load it, RBP's or under a "
		    "select the output-end unit's first latch's; every "
		    "column shifts whatever the last cycle field",
		.evidence = "every value of TMC's backward heart switch test "
		    "for its core (research survey 40, finding 3); the trace "
		    "table, BWD-INIT and BWD-ROUTE of backward.lisp for the "
		    "rest (research survey 40.1, finding 14); for the "
		    "output's timing, the buffer words of TMC's backward "
		    "router tester (backward-router-tester.lisp, "
		    "SIMPLE-BACKWARD-PETIT-CYCLE) and of the 1991 get "
		    "(backward.lisp, BWD-INIT, BWD-LLSR and DO-PETIT-CYCLE), "
		    "and for it and wire 11's RBP the full system's gets at "
		    "8,192 and 65,536 processors (research survey 59); none "
		    "for wire 11 under a select, or for the columns shifting "
		    "after a cycle field under which a forward ROUTE holds",
	},
	[CM2_INFERENCE_ROUTER_GRANT] = {
		.name = "router-grant",
		.owner = "design-router.md 6.6",
		.statement = "the j-th requesting processor is granted the "
		    "j-th free injector row; flag 6 reads NOT REQUEST OR "
		    "granted; ROUTE leaves REQUEST alone",
		.evidence = "the grant tester, whose read of REQUEST after "
		    "its ROUTE expects the value it wrote (ARC61 tape 2 "
		    "diagnostics/router/component/f6101/grant-tester.lisp; "
		    "research survey 49, finding 7); the 1991 router "
		    "microcode keeps its send flag where flag 6 reads 0 "
		    "(manual 7.2)",
	},
	[CM2_INFERENCE_ROUTER_SNARF] = {
		.name = "router-snarf",
		.owner = "design-router.md 6.10",
		.statement = "the address checker's checks accumulate in one "
		    "zero detector per combining row, read this ROUTE's exit "
		    "bits, and its actions load the fields design-router.md "
		    "6.10 gives",
		.evidence = "the snarfifier tester's expected values and "
		    "comments; the 1991 schedule (research survey 40, "
		    "finding 5; 40.1, finding 17)",
	},
	[CM2_INFERENCE_ROUTER_COMBINE] = {
		.name = "router-combine",
		.owner = "design-router.md 6.11",
		.statement = "the match boxes compare heart-out until a match, "
		    "which sets matched and resets the combiner; folds follow "
		    "from the boxes; the combiner latches hold while matched "
		    "is clear and across a register write that changes the "
		    "classes, and a class of one leaves them alone",
		.evidence = "manual 7.2; the match-box and function-box "
		    "testers; for the boxes stopping at the match, simplicity "
		    "alone; none for the latches holding",
	},
	[CM2_INFERENCE_ROUTER_EJECT] = {
		.name = "router-eject",
		.owner = "design-router.md 6.12",
		.statement = "three stages per combining row after the "
		    "combiner, which every ROUTE shifts in either direction; "
		    "deliver-p gates the last stage's input, and a latch "
		    "deliver loads that stage with the deliver-p it "
		    "replaces; the forward route bus is the OR of the last "
		    "stage's bits of the rows whose cell address names the "
		    "processor",
		.evidence = "the 1991 send's and SPRINT's receive schedules, "
		    "which take a bit from the bus five llsrs after it "
		    "leaves the heart (router-uc.lisp; sprint-router.lisp, "
		    "phase 3); TMC's comment that latch deliver presents the "
		    "old deliver-p (sprint-router.lisp, the llsr macro); the "
		    "ejector tester's four ROUTEs (ejector-tester.lisp); two "
		    "rows delivering to one processor are ORed (manual 7.2); "
		    "for the gate's place and the backward shift, simplicity "
		    "alone (research survey 49, findings 1-4)",
	},
	[CM2_INFERENCE_ROUTER_PARITY] = {
		.name = "router-parity",
		.owner = "design-router.md 6.13",
		.statement = "two parity units of two latches per row, acting "
		    "in ROUTE under the last STORE's CUBE field as design-"
		    "router.md 6.13's table gives; a checking unit raises the "
		    "error where its second latch is 1 under a set "
		    "message-present bit, its bits in the checking ROUTE "
		    "entering only its first latch",
		.evidence = "BETA p. 21; the message-parity and backward "
		    "router testers; the 1991 router microcode (research "
		    "survey 40, findings 7-9); for the check, the 1991 check "
		    "of cycle 24, the Boxer note and the message-parity "
		    "tester's pump (research survey 49, finding 6)",
	},
	[CM2_INFERENCE_ROUTER_BUFFER_WRITE] = {
		.name = "router-buffer-write",
		.owner = "design-router.md 6.14",
		.statement = "ROUTE writes the router output into the buffer "
		    "word directly; the model keeps no RBO or EMPTYP latch",
		.evidence = "simplicity alone: nothing observed separates it "
		    "from BETA's RBO latch, which a STORE loads [BETA pp. "
		    "8-9] (research survey 40.1, finding 13)",
	},
	[CM2_INFERENCE_ROUTER_MESSAGE_PRESENT] = {
		.name = "router-message-present",
		.owner = "design-router.md 6.15",
		.statement = "in ROUTE the global pin carries the OR of the "
		    "router's forward message-present bits, gated by "
		    "Global-Enable as in STORE, in either direction",
		.evidence = "in ROUTE the chip drives its I/O and LED-CS pins "
		    "from the OR of its MSG-P latches [BETA p. 9]; the 1991 "
		    "microcode tests that every buffer is empty through the "
		    "global result (manual 7.2)",
	},
	[CM2_INFERENCE_ROUTE_MEMORY_CHECK] = {
		.name = "route-memory-check",
		.owner = "design-router.md 6.14",
		.statement = "in ROUTE the chip compares the stored check bit "
		    "0 of the buffer word with the even parity of the "
		    "resolved data lanes, as a parity-mode read does",
		.evidence = "ROUTE runs in parity mode, and BETA keeps each "
		    "half of a buffer word even and requires the buffers "
		    "zeroed in parity mode before routing [BETA p. 21]",
	},
	[CM2_INFERENCE_SPRINT_UNUSED_BITS_IGNORED] = {
		.name = "sprint-unused-bits-ignored",
		.owner = "design-sprint-fpu.md 6.1",
		.statement = "a set unused bit of SPRINT's INSTR layouts "
		    "changes nothing",
		.evidence = "the 1991 field lists give the bits no field [ARC61 "
		    "tape 2, cm-optional "
		    "defs/beta/f6101/sprint-chip-specification.sbin4]; no "
		    "literal SOP of the 6.1.04 image sets bit 9 (research "
		    "survey 44, finding 2)",
	},
	[CM2_INFERENCE_SPRINT_POINTER_ONCE] = {
		.name = "sprint-pointer-once",
		.owner = "design-sprint-fpu.md 6.1",
		.statement = "equal pointer controls that reach one pointer in "
		    "one SOP move it once",
		.evidence = "CMIS forbids the pair in its own instructions and "
		    "notes that a float-bus write advances both pointers "
		    "[CMIS p. 28]; the 1991 WTL3164 routines store each "
		    "column once only if the pointer moves once per word "
		    "(research survey 44, finding 3)",
	},
	[CM2_INFERENCE_SPRINT_CHART_UNDEFINED] = {
		.name = "sprint-chart-undefined",
		.owner = "design-sprint-fpu.md 6.1",
		.statement = "an SOP pair the July 1987 chart calls undefined "
		    "executes by the two-phase rule: its reads see the state "
		    "before the word and its writes take effect after it",
		.evidence = "the chart marks the pairs [VAS87 p. 28]; the 1991 "
		    "code relies on the two-phase result in charted pairs, "
		    "among them the bypass's one-cycle pipeline [CMIS p. 33] "
		    "(research survey 44, finding 3)",
	},
	[CM2_INFERENCE_SPRINT_SINK_DEVICE] = {
		.name = "sprint-sink-device",
		.owner = "design-sprint-fpu.md 6.3",
		.statement = "a read of the sink drives transposer A's "
		    "pointer, zero-extended, and a write of it latches and "
		    "checks nothing",
		.evidence = "the sink-pointer test uses the sink's offset as "
		    "transposer A's pointer [ARC61 tape 2, cm-optional "
		    "diagnostics/sprint/f6100/indirect-address-tests.sbin4]; "
		    "no source gives the data the sink drives on the buses",
	},
	[CM2_INFERENCE_SPRINT_STATUS_SLICES] = {
		.name = "sprint-status-slices",
		.owner = "design-sprint-fpu.md 6.3",
		.statement = "the status transposer holds 13 slices of 32 "
		    "bits; slices 13 to 31 read 0 and take no write",
		.evidence = "thirteen status lines enter the status transposer "
		    "[CMIS pp. 9, 37; P547 col. 7]; TMC's status read takes "
		    "16 slices [ARC61 tape 2, cm-optional "
		    "paris/hardware/sprint/f6100/basic-sop-uc.lisp]",
	},
	[CM2_INFERENCE_SPRINT_FB_NO_PATH] = {
		.name = "sprint-fb-no-path",
		.owner = "design-sprint-fpu.md 6.3",
		.statement = "a float-bus transfer of the status transposer or "
		    "the condition register latches nothing, drives nothing "
		    "and moves no pointer, and an ISOP's offset read of "
		    "either forms no address",
		.evidence = "the 1991 device access table gives neither device "
		    "a float-bus path [ARC61 tape 2, cm-optional "
		    "defs/beta/f6101/sprint-chip-specification.sbin4]; the "
		    "image's float-bus status transfers lie in cube-swap words "
		    "(research survey 44, finding 4)",
	},
	[CM2_INFERENCE_SPRINT_POINTERLESS_PC] = {
		.name = "sprint-pointerless-pc",
		.owner = "design-sprint-fpu.md 6.3",
		.statement = "a pointer control naming the bypass or the "
		    "condition register changes nothing",
		.evidence = "the 1987 manual lists both among the devices "
		    "whose pointer control is ignored [VAS87 p. 12]; the 1991 "
		    "SOPs that set one never depend on it (research survey "
		    "44, finding 2)",
	},
	[CM2_INFERENCE_SPRINT_TURNAROUND] = {
		.name = "sprint-turnaround",
		.owner = "design-sprint-fpu.md 6.3",
		.statement = "the word after a SPRINT write sees it committed: "
		    "a transposer read after an MB write of it, a use of the "
		    "condition bit after an MB write of the condition "
		    "register, an SOP or ISOP after a SPRINT-RUG write, a "
		    "register-4 write after an SOP or ISOP",
		.evidence = "the 1987 manual forbids these pairs for timing "
		    "[VAS87 pp. 10, 15, 28-29]; the 1991 code keeps the rules "
		    "in all but a few pairs, and reads the bypass in the word "
		    "after writing it (research survey 44, findings 6, 7)",
	},
	[CM2_INFERENCE_SPRINT_SERIAL_NUMBER] = {
		.name = "sprint-serial-number",
		.owner = "design-sprint-fpu.md 6.4",
		.statement = "register 4's bits 15:12 read 0 on a version-1 "
		    "SPRINT and 1 on a version-2 SPRINT",
		.evidence = "the 1991 definitions make the field the chip's "
		    "read-only serial number [ARC61 tape 2, cm-optional "
		    "defs/beta/f6101/sprint-chip-specification.sbin4]; the "
		    "values are read from its name and TMC's initialization",
	},
	[CM2_INFERENCE_SPRINT_VERSION_1] = {
		.name = "sprint-version-1",
		.owner = "design-sprint-fpu.md 6.4",
		.statement = "a version-1 SPRINT's register 5 reads 0 in bits "
		    "19:15, which its write mask drops",
		.evidence = "a three-transposer SPRINT has no pointer D [ARC61 "
		    "tape 2, cm-optional defs/beta/f6101/interpret-rug.lisp]; "
		    "TMC's initialization comment gives 0x7FFFF and the "
		    "revision probe tests bits 19:15 together",
	},
	[CM2_INFERENCE_SPRINT_STATUS_WRITE] = {
		.name = "sprint-status-write",
		.owner = "design-sprint-fpu.md 6.4",
		.statement = "a SPRINT-RUG write of register 3 replaces the "
		    "status register with the masked value",
		.evidence = "the 1991 software writes register 3 only with 0 "
		    "[ARC61 tape 2, cm-optional "
		    "hardware/error/f6101/find-cm-error.lisp]",
	},
	[CM2_INFERENCE_SPRINT_FB_REGISTERS] = {
		.name = "sprint-fb-registers",
		.owner = "design-sprint-fpu.md 6.4",
		.statement = "SPRINT-RUG registers 8 and 9 hold what is "
		    "written",
		.evidence = "the 1991 definitions name them the float bus's "
		    "halves [ARC61 tape 2, cm-optional "
		    "defs/beta/f6101/sprint-chip-specification.sbin4]; what "
		    "they hold outside functional test mode is unknown",
	},
	[CM2_INFERENCE_SPRINT_RUG_READ_HIGH] = {
		.name = "sprint-rug-read-high",
		.owner = "design-sprint-fpu.md 6.4",
		.statement = "a SPRINT-RUG read clears bypass bits 31:20",
		.evidence = "TMC clears the bypass before such a read in one "
		    "routine and not in another [ARC61 tape 2, cm-optional "
		    "paris/hardware/sprint/f6100/rug-accessors.lisp]",
	},
	[CM2_INFERENCE_FLOAT_BUS_UNDRIVEN_ONES] = {
		.name = "float-bus-undriven-ones",
		.owner = "design-sprint-fpu.md 6.6",
		.statement = "a float bus nothing drives reads all ones",
		.evidence = "no source says what an undriven float bus reads; "
		    "the reading follows the array's undriven instruction "
		    "bus, and any bus that keeps one value across the latches "
		    "gives cold boot's FPU probe the same answer on a machine "
		    "without FPUs (manual 22, question 16)",
	},
	[CM2_INFERENCE_SPRINT_DECODED_STATUS] = {
		.name = "sprint-decoded-status",
		.owner = "design-sprint-fpu.md 6.6",
		.statement = "status lines 5 to 12, which SPRINT decodes from "
		    "the FPU's outputs, read 0",
		.evidence = "SPRINT decodes eight lines from the FPU's status "
		    "[CMIS p. 9; P547 col. 7], and no source gives the "
		    "decoding; only routines that copy the status transposer "
		    "read those slices (research survey 44, finding 5)",
	},
	[CM2_INFERENCE_FPU_ABSENT_INPUTS] = {
		.name = "fpu-absent-inputs",
		.owner = "design-sprint-fpu.md 6.6",
		.statement = "on a node without an FPU, status lines 0 to 4 "
		    "read 0",
		.evidence = "no source describes the lines of a node without "
		    "an FPU, where nothing drives them",
	},
	[CM2_INFERENCE_SPRINT_CHECK_BITS] = {
		.name = "sprint-check-bits",
		.owner = "design-sprint-fpu.md 6.7",
		.statement = "each half of a word SPRINT stores carries the "
		    "processor chips' ECC check bits of that half",
		.evidence = "each half's six check-bit pins join the ECC pins "
		    "of that half's processor chip [ARC61 tape 2, cm-optional "
		    "defs/beta/f6101/sprint-chip-specification.sbin4, the "
		    "pinout; VAS87 p. 3], and the 1991 code has the chips "
		    "load SPRINT-driven lanes in ECC mode (research survey "
		    "44, finding 10; manual 22, question 20)",
	},
	[CM2_INFERENCE_SPRINT_LOAD_CHECK] = {
		.name = "sprint-load-check",
		.owner = "design-sprint-fpu.md 6.7",
		.statement = "a later load error replaces its half's syndrome, "
		    "the halves are checked independently, and a SPRINT-RUG "
		    "write with MB-ENABLE checks its word as an MB write does",
		.evidence = "SPRINT checks and corrects its loads per half "
		    "[VAS87 p. 10]; the ECC tests' sticky-syndrome test [ARC61 "
		    "tape 2, cm-optional "
		    "diagnostics/sprint/f6100/ecc-tests.sbin4]; no source says "
		    "whether a SPRINT-RUG write's load passes the checker",
	},
	[CM2_INFERENCE_SPRINT_OUTPUTS] = {
		.name = "sprint-outputs",
		.owner = "design-sprint-fpu.md 6.7",
		.statement = "SPRINT's error output strobes once per "
		    "detection, and its global output reaches the global "
		    "sample three cycles after its word, one more than a "
		    "STORE's",
		.evidence = "the 1987 manual describes the strobe [VAS87 p. "
		    "10]; TMC's diagnostics sample SPRINT's global three "
		    "words after the word that raises it [ARC61 tape 2, "
		    "cm-optional paris/hardware/sprint/f6100/"
		    "indirect-address.lisp, diag-general-accessors.lisp] "
		    "(research survey 44, finding 11)",
	},
	[CM2_INFERENCE_SPRINT_POWER_UP_ZERO] = {
		.name = "sprint-power-up-zero",
		.owner = "design-sprint-fpu.md 6.7",
		.statement = "SPRINT state no operation has loaded reads 0",
		.evidence = "SPRINT has no reset pin [ARC61 tape 2, cm-optional "
		    "defs/beta/f6101/sprint-chip-specification.sbin4, the "
		    "pinout], and no source gives its power-up contents",
	},
	[CM2_INFERENCE_SPRINT_BOUND_COMPARE] = {
		.name = "sprint-bound-compare",
		.owner = "design-sprint-fpu.md 6.5",
		.statement = "an offset equal to VP-SIZE is out of range",
		.evidence = "TMC's comparator test treats an offset equal to the "
		    "bound as out of range [ARC61 tape 2, cm-optional "
		    "diagnostics/sprint/f6100/indirect-address-tests.sbin4], "
		    "while CMIS says an error occurs when the offset exceeds "
		    "it [CMIS p. 38]; the limits the 1991 software loads fit "
		    "the test [ARC61 tape 2, cm-optional "
		    "paris/hardware/sprint/f6100/aref-aset-uc.lisp]",
	},
	[CM2_INFERENCE_SPRINT_OFFSET_SOURCE] = {
		.name = "sprint-offset-source",
		.owner = "design-sprint-fpu.md 6.5",
		.statement = "offset bits 31:20 are ignored; the sink's and the "
		    "bypass's condition bit comes from transposer A's pointer; "
		    "the offset is the device's own word",
		.evidence = "the sink-pointer test shows the sink's condition "
		    "bit [ARC61 tape 2, cm-optional "
		    "diagnostics/sprint/f6100/indirect-address-tests.sbin4]; "
		    "no source shows the bypass's, the ignored bits or the "
		    "offset of a conditional read",
	},
	[CM2_INFERENCE_SPRINT_RAS_CAS_ORDER] = {
		.name = "sprint-ras-cas-order",
		.owner = "design-sprint-fpu.md 6.4",
		.statement = "an address landing at the end of a word that "
		    "writes register 7 lands over the written value",
		.evidence = "the pipeline loads RAS/CAS at the end of the word "
		    "after the one that formed the address [ARC61 tape 2, "
		    "cm-optional "
		    "diagnostics/sprint/f6100/indirect-address-tests.sbin4, "
		    "the pin test; VAS87 p. 13], and a SPRINT-RUG write "
		    "loads it from the bypass [VAS87 p. 9]; no source orders "
		    "the two loads in one word",
	},
	[CM2_INFERENCE_SPRINT_EVEN_ODD] = {
		.name = "sprint-even-odd",
		.owner = "design-sprint-fpu.md 6.5",
		.statement = "a SPRINT an ISOP deselects drives the bypass for "
		    "an MB read, latches nothing for an MB write and ignores "
		    "the MB pointer control, while it still reaches memory at "
		    "its own row and forms its next address",
		.evidence = "the 1987 manual describes the deselected SPRINT "
		    "[VAS87 p. 13]; the 1991 software sets every chip odd and "
		    "issues only odd ISOPs, so it never deselects one [ARC61 "
		    "tape 2, cm-optional "
		    "paris/hardware/sprint/f6100/sprint-init.lisp; research "
		    "survey 44, finding 8]",
	},
	[CM2_INFERENCE_SPRINT_ISOP_STATUS] = {
		.name = "sprint-isop-status",
		.owner = "design-sprint-fpu.md 6.5",
		.statement = "an ISOP's MB write of the status transposer "
		    "checks the word into register 3 but writes no slice, and "
		    "an ISOP's MB pointer control on the status transposer "
		    "moves no status pointer",
		.evidence = "the 1987 manual has an ISOP's MB transfer run as "
		    "an SOP's and the status pointer and transposer untouched "
		    "by any ISOP [VAS87 p. 13]; the model reads the two "
		    "statements together, and no source shows an ISOP that "
		    "names the status transposer",
	},
	[CM2_INFERENCE_ROUTER_HEART_DECISION] = {
		.name = "router-heart-decision",
		.owner = "design-router.md 6.7",
		.statement = "a column valves its topmost row whose message "
		    "wants the dimension, or with desperation routing the "
		    "first row with every row above it full, unless its wire "
		    "is bad, and merges every row from the first hole down",
		.evidence = "fits all 115 completions of the 1991 decision "
		    "table (router-utils.sbin4) and every hold-merge, "
		    "desperation and all-bad-wire value of TMC's heart "
		    "tester (research survey 40, finding 1; 40.1, findings 11 "
		    "and 12); RTR89's CM-1 algorithm (manual 7.2); strong",
	},
	[CM2_INFERENCE_ROUTER_PARITY_BOXER] = {
		.name = "router-parity-boxer",
		.owner = "design-router.md 6.13",
		.statement = "a Boxer checks message parity in ROUTE like the "
		    "other chip kinds; its erratum, a check on the "
		    "instructions after the enabling STORE, is not reproduced",
		.evidence = "the 1991 router microcode's erratum note and the "
		    "STORE it issues after each checking ROUTE to cancel the "
		    "enable (router-uc.lisp); for software that cancels it so, "
		    "the same error from the same values, a bundle apart",
	},
	[CM2_INFERENCE_ROUTER_PARITY_CUBE3] = {
		.name = "router-parity-cube3",
		.owner = "design-router.md 6.13",
		.statement = "the router takes its parity command from "
		    "CUBE<2:0> of the last STORE's CUBE field, and CUBE<3> "
		    "does nothing to the router",
		.evidence = "TMC's table gives eight parity commands "
		    "(router-utils.sbin4); SPRINT's overwrite send issues its "
		    "ROUTEs after STOREs with CUBE 8 or 9, whose CUBE<3> is "
		    "SPRINT's post-add bit, store-to-TA ORing the parity code "
		    "into CUBE<1:0> only (sprint-router.lisp; "
		    "instr-bits.lisp); the send passes its parity check only "
		    "if 9 acts as 1 (research survey 51)",
	},
	[CM2_INFERENCE_FLOAT_BUS_CONFLICT] = {
		.name = "float-bus-conflict",
		.owner = "design-sprint-fpu.md 6.6",
		.statement = "a float bus SPRINT and the FPU both drive carries "
		    "SPRINT's word",
		.evidence = "no source describes two drivers on the float bus; "
		    "the WTL3132 data sheet asks for two I/O nops between an "
		    "fstore and an fload [WTL3132 data sheet pp. 22, 35]",
	},
	[CM2_INFERENCE_WTL3132_STATUS_WIRING] = {
		.name = "wtl3132-status-wiring",
		.owner = "design-sprint-fpu.md 6.6",
		.statement = "on a WTL3132 board, status line 0 carries the "
		    "FPEX pin's level as driven, without inversion, so it "
		    "reads 1 while Status is clear under M8 clear (at "
		    "power-up and with M5 clear among them); lines 1 and 2 "
		    "carry the Zero flag and FPCN, as Paris reads them; lines "
		    "3 and 4 read 0",
		.evidence = "Paris reads slice 1 as the zero flag and slice 2 "
		    "as FPCN [ARC61 tape 2, cm-optional paris/hardware/fp/"
		    "wtl3132/f6101/wtl3132-vp-macros.lisp, wtl3132-uc.lisp], "
		    "while TMC's documents put FPCN on pin 0 and the zero "
		    "output on pin 1 [VAS87 p. 3; CMIS p. 37] (research survey "
		    "44, finding 5); the data sheet gives FPEX's polarity by "
		    "M8 [WTL3132 p. 28], and no source shows whether the board "
		    "inverts it",
	},
	[CM2_INFERENCE_FPU_POWER_UP_ZERO] = {
		.name = "fpu-power-up-zero",
		.owner = "design-fpu.md 5.2",
		.statement = "FPU state its section has not written reads 0",
		.evidence = "no source gives the FPUs' power-up contents, and "
		    "cold boot never initializes the WTL3132's temporaries, "
		    "Condition or Status, against the data sheet's advice "
		    "[WTL3132 data sheet p. 39; ARC61 tape 2, cm-optional "
		    "paris/hardware/sprint/f6100/wtl3132-init-uc.lisp]",
	},
	[CM2_INFERENCE_WTL3132_ENCN] = {
		.name = "wtl3132-encn",
		.owner = "design-fpu.md 6.1",
		.statement = "the WTL3132's one Encn field bit drives Encn0 and "
		    "Encn1 is 0, so an enabled instruction sets Zero to "
		    "result = 0 and Condition to result <= 0",
		.evidence = "TMC's field lists have one Encn bit [ARC61 tape 2, "
		    "cm-optional defs/beta/f6101/wtl3132-spec.sbin4; VAS87 p. "
		    "25], and TMC's compare table needs that encoding "
		    "[WTL3132 data sheet p. 28, Fig. 33; paris/hardware/fp/"
		    "wtl3132/f6101/utilities.lisp]",
	},
	[CM2_INFERENCE_WTL3132_STALL] = {
		.name = "wtl3132-stall",
		.owner = "design-fpu.md 6.1",
		.statement = "on a WTL3132 board, the instruction formed in "
		    "word w executes when word w + 1 is a dynamic word and is "
		    "cancelled otherwise, and the dynamic latch holds through "
		    "every other word",
		.evidence = "the documented STALL [VAS87 p. 22; WTL3132 data "
		    "sheet p. 30] contradicts the 6.1.04 image's multiply "
		    "pass and FPU probe; TMC calls the board's stall timing "
		    "broken and pads its runs [ARC61 tape 2, cm-optional "
		    "cmis/uc/f6101/mi-fpu-pipes.lisp]; one other rule fits "
		    "the image (research survey 44, finding 13)",
	},
	[CM2_INFERENCE_WTL3132_C_BUS] = {
		.name = "wtl3132-c-bus",
		.owner = "design-fpu.md 6.1",
		.statement = "a WTL3132 C-bus operand other than a floadrc's "
		    "own, MBin as well as ABin, takes the result written in "
		    "the instruction's second cycle, or 0 when none is "
		    "written; a floadrc forming in that cycle does not reach "
		    "it",
		.evidence = "the data sheet describes only a floadrc's own "
		    "C-bus inputs, which MBin and ABin receive by the end of "
		    "the first cycle, skewed by one cycle from the "
		    "programmer's view as ABin is not delayed, and calls the "
		    "pre-empted register undefined [WTL3132 data sheet p. 24]",
	},
	[CM2_INFERENCE_WTL3132_MISC] = {
		.name = "wtl3132-misc",
		.owner = "design-fpu.md 6.1",
		.statement = "fclsr and fstsr write no register, fstsr drives 0 "
		    "in bits 31:1, and with M8 set Status follows each "
		    "arithmetic instruction, cleared by one that does not "
		    "overflow",
		.evidence = "the data sheet guarantees only the status word's "
		    "bit 0 and recommends discarding both functions' C-bus "
		    "result [WTL3132 data sheet pp. 14, 28]",
	},
	[CM2_INFERENCE_WTL3132_RESERVED_OP] = {
		.name = "wtl3132-reserved-op",
		.owner = "design-fpu.md 6.1",
		.statement = "a WTL3132 instruction with a reserved F, misc or "
		    "ABin code writes no register, temporary or flag, and its "
		    "I/O control acts",
		.evidence = "the data sheet reserves the codes without a "
		    "meaning [WTL3132 data sheet pp. 12, 18]; cold boot's "
		    "WTL3164 probe issues them on a WTL3132",
	},
	[CM2_INFERENCE_WTL3132_UNDERFLOW_STATUS] = {
		.name = "wtl3132-underflow-status",
		.owner = "design-fpu.md 6.1",
		.statement = "an underflowing WTL3132 fadd, fsub or fsubr sets "
		    "Status as an overflow does, and no other underflow does",
		.evidence = "TMC observed that adds that underflow raise FPEX "
		    "and multiplies do not [CMIS p. 37; ARC61 tape 2, "
		    "cm-optional paris/hardware/fp/wtl3132/f6101/"
		    "wtl3132-vp-macros.lisp]",
	},
	[CM2_INFERENCE_WTL3132_M2_UNDERFLOW] = {
		.name = "wtl3132-m2-underflow",
		.owner = "design-fpu.md 6.1",
		.statement = "with mode bit M2 set, every underflowing WTL3132 "
		    "arithmetic instruction sets Status",
		.evidence = "the data sheet reserves M2 [WTL3132 data sheet p. "
		    "37]; TMC's initialization calls it the control that "
		    "signals FPEX on underflow and leaves it clear [ARC61 tape "
		    "2, cm-optional paris/hardware/sprint/f6100/"
		    "wtl3132-init-uc.lisp; FPALG pp. 81, 83]",
	},
	[CM2_INFERENCE_WTL3132_MODE_BITS] = {
		.name = "wtl3132-mode-bits",
		.owner = "design-fpu.md 6.1",
		.statement = "WTL3132 mode bits M6, M9 and M12, and the reserved "
		    "M7 and M10, change nothing in the model",
		.evidence = "they select bus and pin options of the board's "
		    "wiring or are reserved [WTL3132 data sheet pp. 37-38]",
	},
	[CM2_INFERENCE_WTL3132_MODE_CHANGE] = {
		.name = "wtl3132-mode-change",
		.owner = "design-fpu.md 6.1",
		.statement = "a WTL3132 instruction computes under the mode in "
		    "effect when it is decided",
		.evidence = "the data sheet leaves a mode change's effect on "
		    "instructions in flight undefined and tells software to "
		    "discard the three results after an fmode [WTL3132 data "
		    "sheet pp. 14, 39]",
	},
	[CM2_INFERENCE_WTL3132_SAME_CYCLE] = {
		.name = "wtl3132-same-cycle",
		.owner = "design-fpu.md 6.1",
		.statement = "a C and a D write of one WTL3132 register in one "
		    "cycle leave the D word; a temporary read in the cycle of "
		    "its write gives the old value; a pre-empted C write takes "
		    "the loaded word; fclsr's clear follows a Status update of "
		    "its cycle",
		.evidence = "the data sheet leaves these combinations "
		    "undefined [WTL3132 data sheet pp. 9, 17, 22, 24, 35]",
	},
	[CM2_INFERENCE_WTL3132_SPECIAL_OPERANDS] = {
		.name = "wtl3132-special-operands",
		.owner = "design-fpu.md 6.3",
		.statement = "a WTL3132 operand with exponent field 255 is "
		    "finite: 2^128 with its sign in fadd, fsub and fsubr, "
		    "1.f x 2^128 in the fused functions",
		.evidence = "the data sheet says such operands are not "
		    "detected and that the ALU-only functions clamp NaNs to "
		    "infinity, without the arithmetic that follows [WTL3132 "
		    "data sheet pp. 14, 43]",
	},
	[CM2_INFERENCE_WTL3132_FUSED_ROUNDING] = {
		.name = "wtl3132-fused-rounding",
		.owner = "design-fpu.md 6.3",
		.statement = "the WTL3132's fused functions round once, as if "
		    "the product and the sum were exact",
		.evidence = "the data sheet bounds the error by 3 units in the "
		    "last place and gives no internal width [WTL3132 data "
		    "sheet p. 43; CMIS p. 9]",
	},
	[CM2_INFERENCE_WTL3132_UNDERFLOW] = {
		.name = "wtl3132-underflow",
		.owner = "design-fpu.md 6.3",
		.statement = "the WTL3132 judges tininess after rounding, and a "
		    "flushed result keeps its sign",
		.evidence = "the data sheet replaces denormal results by zero "
		    "and gives neither the sign nor when tininess is judged "
		    "[WTL3132 data sheet p. 43]",
	},
	[CM2_INFERENCE_WTL3132_ZERO_SIGN] = {
		.name = "wtl3132-zero-sign",
		.owner = "design-fpu.md 6.3",
		.statement = "an exact zero WTL3132 sum is +0, and with ABin = "
		    "0.0 fmna and fmns give the negated product",
		.evidence = "the data sheet gives zero's sign for fmac's "
		    "product alone [WTL3132 data sheet pp. 13, 43]",
	},
	[CM2_INFERENCE_WTL3132_FLOAT_RANGE] = {
		.name = "wtl3132-float-range",
		.owner = "design-fpu.md 6.3",
		.statement = "WTL3132 float converts bits 23:0 and ignores bits "
		    "31:24",
		.evidence = "the data sheet leaves float's result undefined for "
		    "an operand without a consistent sign extension [WTL3132 "
		    "data sheet p. 42]",
	},
	[CM2_INFERENCE_WTL3132_FIX] = {
		.name = "wtl3132-fix",
		.owner = "design-fpu.md 6.3",
		.statement = "WTL3132 fix rounding to nearest sends ties to even",
		.evidence = "the data sheet says only that M1 selects rounding "
		    "to nearest [WTL3132 data sheet pp. 37, 42]",
	},
	[CM2_INFERENCE_WTL3132_FLUT_TABLE] = {
		.name = "wtl3132-flut-table",
		.owner = "design-fpu.md 6.3",
		.statement = "the WTL3132's reciprocal seed is the rounded "
		    "reciprocal of the operand's top seven fraction bits' "
		    "midpoint; a denormal reads as zero; exponents 253 to 255 "
		    "give zero with the operand's sign",
		.evidence = "the data sheet gives the seed's accuracy and two "
		    "edge results but not the ROM [WTL3132 data sheet pp. "
		    "40-41]",
	},
	[CM2_INFERENCE_WTL3164_INTEGER_POSITION] = {
		.name = "wtl3164-integer-position",
		.owner = "design-fpu.md 6.2",
		.statement = "a WTL3164 integer sits in register bits 52:21, and "
		    "an integer load clears the other bits",
		.evidence = "a 32-bit integer occupies bits 52:21, and an "
		    "integer load or result clears the other bits [WTL3164 pp. "
		    "42, 117, 125, 137]; the data sheet settles it, and no "
		    "model records it",
	},
	[CM2_INFERENCE_WTL3164_BYPASS] = {
		.name = "wtl3164-bypass",
		.owner = "design-fpu.md 6.2",
		.statement = "with SR1's bypass bit set, a WTL3164 register a "
		    "result or a load writes at the end of the issuing word "
		    "gives the written value to an operand or a store; with "
		    "it clear, the old value",
		.evidence = "the slides show comparators matching the read and "
		    "write addresses [WT3X64 p. 13]; the window is not given",
	},
	[CM2_INFERENCE_WTL3164_STATUS_LINES] = {
		.name = "wtl3164-status-lines",
		.owner = "design-fpu.md 6.2",
		.statement = "a WTL3164 word without a dynamic part drives no "
		    "status code, so the lines hold the latest result's code "
		    "across it",
		.evidence = "the data sheet gives the code an instruction "
		    "drives and FPEX's timing [WTL3164 pp. 64-65, 74-75] but "
		    "not the lines between instructions; TMC's captures follow "
		    "an unchained result by one word and a divide's by one or "
		    "two [ARC61 tape 2, cm-optional "
		    "cmis/uc/f6101/mi-w64-pipes.lisp]",
	},
	[CM2_INFERENCE_WTL3164_DIVIDE_TIMING] = {
		.name = "wtl3164-divide-timing",
		.owner = "design-fpu.md 6.2",
		.statement = "the WTL3164's divide clock runs at twice CLK, so "
		    "L is 10 and 17 words for single and double divides and 16 "
		    "and 30 for single and double square roots",
		.evidence = "the latencies at twice CLK [WTL3164 p. 60; WT3X64 "
		    "p. 16]; TMC's pipes give the same [ARC61 tape 2, "
		    "cm-optional cmis/uc/f6101/mi-w64-pipes.lisp]",
	},
	[CM2_INFERENCE_WTL3164_DIVIDE_OVERLAP] = {
		.name = "wtl3164-divide-overlap",
		.owner = "design-fpu.md 6.2",
		.statement = "a WTL3164 long issue while a long operation is "
		    "due two or more words later is ignored: it writes nothing, "
		    "raises nothing, drives no code and occupies no unit, its "
		    "transfer happens and the code register takes its word; one "
		    "issued later is accepted and both complete",
		.evidence = "the second operation is ignored until the first "
		    "reaches the multiplier's second stage [WTL3164 pp. 60, "
		    "100]; TMC's delay pipes issue each operation in the word "
		    "before the previous one lands [ARC61 tape 2, cm-optional "
		    "cmis/uc/f6101/mi-w64-pipes.lisp]",
	},
	[CM2_INFERENCE_WTL3164_IO_MODE] = {
		.name = "wtl3164-io-mode",
		.owner = "design-fpu.md 6.2",
		.statement = "WTL3164 I/O mode 0 transfers as mode 8",
		.evidence = "only mode 0 is described [NS32580 pp. 21-22] and "
		    "cold boot loads mode 8 [ARC61 tape 2, cm-optional "
		    "paris/hardware/sprint/f6100/wtl3164-init-uc.lisp]",
	},
	[CM2_INFERENCE_WTL3164_CHAINED] = {
		.name = "wtl3164-chained",
		.owner = "design-fpu.md 6.2",
		.statement = "a WTL3164 latch holds a chained product as a "
		    "register would, and MBIN 0 passes X or Y through the "
		    "multiplier as FPASS or DFPASS of the instruction's "
		    "precision does",
		.evidence = "the data sheet says only that the register "
		    "formats do not apply to the latches [WTL3164 p. 42], and "
		    "calls MBIN 0's product a pass [p. 153]",
	},
	[CM2_INFERENCE_WTL3164_COMPARE] = {
		.name = "wtl3164-compare",
		.owner = "design-fpu.md 6.2",
		.statement = "a WTL3164 compare reads a denormal as zero and "
		    "raises no DNRM under either setting of DNRM CONTROL; a "
		    "greater or less compare of unordered operands raises NaN, "
		    "not INV",
		.evidence = "the compare map marks the NaN flag alone and DNRM "
		    "CONTROL among the bits that change the result [WTL3164 "
		    "p. 115], and p. 114 makes a denormal zero under DNRM "
		    "CONTROL 0 but gives no value under 1; p. 161 lists a "
		    "greater or less compare of unordered operands among the "
		    "invalid operations",
	},
	[CM2_INFERENCE_WTL3164_CONVERSIONS] = {
		.name = "wtl3164-conversions",
		.owner = "design-fpu.md 6.2",
		.statement = "a WTL3164 conversion to integer of an operand "
		    "whose rounded value is outside the signed 32-bit range "
		    "gives the largest integer of its sign, and of a NaN "
		    "0x7FFFFFFF",
		.evidence = "the data sheet gives FIX's and FIXR's rounding, "
		    "IOVF for a result outside the range and NaN for a NaN "
		    "operand [WTL3164 pp. 130, 132, 161] but not the value "
		    "delivered; Weitek's predecessor gives these values "
		    "[WTL1164 pp. 40-41], the controller delivers the "
		    "largest or smallest integer [NS32580 pp. 7-8], and the "
		    "WTL3132 clamps by sign [WTL3132 data sheet p. 42]",
	},
	[CM2_INFERENCE_WTL3164_UNDEFINED_OP] = {
		.name = "wtl3164-undefined-op",
		.owner = "design-fpu.md 6.2",
		.statement = "a WTL3164 code word no row of the listing "
		    "matches writes nothing, raises nothing, drives no code "
		    "and occupies no unit; its transfer happens and the code "
		    "register takes its word",
		.evidence = "the data sheet calls reserved codes unpredictable "
		    "[WTL3164 p. 102] and makes the transfer field "
		    "independent of the operation [p. 19]; TMC's routines "
		    "issue such words (research survey 62)",
	},
	[CM2_INFERENCE_WTL3164_STATUS_REGISTERS] = {
		.name = "wtl3164-status-registers",
		.owner = "design-fpu.md 6.2",
		.statement = "WTL3164 SR4 to SR10 and SR11's bits 3:0 hold "
		    "what a status load or RESET wrote",
		.evidence = "the chip fills SR4 to SR10 and SR11's divide "
		    "status as results land [WTL3164 pp. 76-81; WT3X64 p. "
		    "24]; no recovered routine reads their values (research "
		    "survey 57, finding 20)",
	},
	[CM2_INFERENCE_WTL3164_STATUS_STORE] = {
		.name = "wtl3164-status-store",
		.owner = "design-fpu.md 6.2",
		.statement = "WTL3164 STATUS-STORE drives 0 in bus bits 23:0",
		.evidence = "cold boot compares the stored words whole with "
		    "0x48000000, 0x01000000 and 0x28000000 [ARC61 tape 2, "
		    "cm-optional paris/hardware/sprint/f6100/"
		    "wtl3164-init-uc.lisp]",
	},
	[CM2_INFERENCE_WTL3164_STATUS_SELECT] = {
		.name = "wtl3164-status-select",
		.owner = "design-fpu.md 6.2",
		.statement = "a WTL3164 status-register select of 12 to 15 "
		    "names no register: a status load loads nothing and a "
		    "status store drives nothing",
		.evidence = "the listing gives no status register transfer "
		    "with ABIN and MBIN both 1, so such a word is a reserved "
		    "encoding [WTL3164 pp. 148, 150]; the data sheet settles "
		    "it, and no model records it",
	},
	[CM2_INFERENCE_WTL3164_UNDERFLOW] = {
		.name = "wtl3164-underflow",
		.owner = "design-fpu.md 6.2",
		.statement = "in FAST mode a WTL3164 tiny result is zero with "
		    "the result's sign, sets UNF and INX, and raises no FPEX "
		    "for UNF",
		.evidence = "FAST mode delivers zero for a tiny result "
		    "[WTL3164 p. 71, figure 66; NS32580 p. 22], figure 66 "
		    "lists the underflow exception for IEEE mode alone, p. 73 "
		    "sets a sticky flag for every exception, and UNF has no "
		    "enable [p. 67]; no source gives the zero's sign",
	},
	[CM2_INFERENCE_WTL3164_EXCEPTIONS] = {
		.name = "wtl3164-exceptions",
		.owner = "design-fpu.md 6.2",
		.statement = "a WTL3164 NaN operand of either kind raises NaN, "
		    "not INV",
		.evidence = "the data sheet lists an operation with a NaN "
		    "operand among the invalid ones [WTL3164 p. 161], but the "
		    "chip has a NaN exception and code of its own, which "
		    "outrank INV's [pp. 64, 67-68], and the compare map marks "
		    "the NaN flag alone [p. 115]",
	},
	[CM2_INFERENCE_WTL3164_DENORMAL_OPERAND] = {
		.name = "wtl3164-denormal-operand",
		.owner = "design-fpu.md 6.2",
		.statement = "a WTL3164 denormal operand reads as zero with "
		    "its sign, under DNRM CONTROL 1 too",
		.evidence = "DNRM CONTROL 0 makes a denormal input zero "
		    "[WTL3164 p. 73], and the units cannot operate on a "
		    "denormal [p. 159]; no source gives the value read under "
		    "DNRM CONTROL 1 or the zero's sign",
	},
	[CM2_INFERENCE_WTL3164_NAN] = {
		.name = "wtl3164-nan",
		.owner = "design-fpu.md 6.2",
		.statement = "a WTL3164 NaN result is the default NaN, all "
		    "ones below the sign, and NEG and FABS change only a "
		    "NaN's sign",
		.evidence = "the default NaN [WTL3164 pp. 159, 161] and the "
		    "sign functions [pp. 136, 159]; the data sheet settles it, "
		    "and no model records it",
	},
	[CM2_INFERENCE_WTL3164_TRAP_RESULTS] = {
		.name = "wtl3164-trap-results",
		.owner = "design-fpu.md 6.2",
		.statement = "a WTL3164 overflow with OVF enabled delivers the "
		    "data sheet's infinity or largest finite value, not IEEE "
		    "754's trap-enabled result scaled by 2^-192 or 2^-1536",
		.evidence = "the data sheet gives the overflow result by the "
		    "rounding mode [WTL3164 p. 161], and no map marks the OVF "
		    "enable among the bits that change a result [pp. 110-139]; "
		    "Paris documents a biased result on machines with "
		    "double-precision accelerators [PARIS60 p. 707]",
	},
	[CM2_INFERENCE_WTL3164_PRECISION_CONVERSIONS] = {
		.name = "wtl3164-precision-conversions",
		.owner = "design-fpu.md 6.2",
		.statement = "WTL3164 FDCNVT converts single to double precision "
		    "and DFCNVT double to single",
		.evidence = "FDCNVT widens and DFCNVT narrows [WTL3164 pp. "
		    "130-131]; the data sheet settles it, and no model records "
		    "it",
	},
	[CM2_INFERENCE_WTL3164_LOAD_RESULT_ORDER] = {
		.name = "wtl3164-load-result-order",
		.owner = "design-fpu.md 6.2",
		.statement = "a WTL3164 load at the end of a word wins over a "
		    "result landing in the same register then",
		.evidence = "the register file's priority puts a load above "
		    "the ALU and the multiplier [WTL3164 p. 45], and "
		    "wtl3164-load-supersedes carries the status registers and "
		    "the half loads; the data sheet settles it, and no model "
		    "records it",
	},
	[CM2_INFERENCE_WTL3164_SAME_CLOCK_CODE] = {
		.name = "wtl3164-same-clock-code",
		.owner = "design-fpu.md 6.2",
		.statement = "when an ALU result and a multiplier or "
		    "divide-unit result land at the end of one clock, the "
		    "WTL3164's lines keep the ALU's code, which the pins show "
		    "at the end of that clock",
		.evidence = "the WTL3164 drives one status code at a time "
		    "[NS32580 p. 21; WT3X64 p. 18]; no source says which "
		    "unit's code the lines keep when two finish together",
	},
	[CM2_INFERENCE_WTL3132_MONADIC_FLAGS] = {
		.name = "wtl3132-monadic-flags",
		.owner = "design-fpu.md 6.1",
		.statement = "under Encn, fabs with M1 set writes Zero and "
		    "Condition 0, fix and float with M1 set write Condition 0 "
		    "for an operand in range, and with M1 clear fix and float "
		    "leave both flags unchanged",
		.evidence = "the data sheet tabulates the flags of the six "
		    "arithmetic functions [WTL3132 pp. 25-26, Figs. 32, 33] "
		    "and gives fix and float's range test [WTL3132 p. 40]; "
		    "the monadic functions' other flag effects are not given",
	},
	[CM2_INFERENCE_WTL3132_BYPASS_PRECEDENCE] = {
		.name = "wtl3132-bypass-precedence",
		.owner = "design-fpu.md 6.1",
		.statement = "with WTL3132 modes M3 and M0 both set, an "
		    "instruction that loads register Aadd = Cadd in the cycle "
		    "a result's C write to that register finishes takes A from "
		    "the float bus (input bypass), not the finishing result "
		    "(internal bypass)",
		.evidence = "the data sheet describes each bypass mode alone "
		    "[WTL3132 data sheet pp. 9, 20, 23]",
	},
	[CM2_INFERENCE_BOARD_STATUS_LOADI] = {
		.name = "board-status-loadi",
		.owner = "design-array.md 7.2",
		.statement = "an inference, not a documented behavior: a LOADI "
		    "addressed to a matrix board's register 0, the status "
		    "register, changes nothing on the board",
		.evidence = "such LOADIs come from two places. One is the "
		    "write of cold boot's search for the highest chip, at "
		    "chip select 0x1000 on a machine of 128 boards, whose "
		    "limit is 4096 less the offset whatever the read back "
		    "answers [ARC611 etc.sun4/coldboot-paris, "
		    "__CMI_find_high_chip_address, static analysis; research "
		    "survey 55]. The other follows cmverify's hot-board "
		    "check, which leaves the chip-select register naming the "
		    "last board's status register, so routines that issue a "
		    "LOADI without loading the register address their LOADIs "
		    "to it [ARC611 etc.sun4/cmverify, static analysis; ARC611 "
		    "microcode-cm2/paris-ucode.cs; research survey 56]. "
		    "cmverify's manual page prints a run with the check on a "
		    "real machine whose later groups all report 0 errors "
		    "[ARC611 man/CMOST/man8/cmverify.8]. The 1991 matrix-RUG "
		    "routines write registers 1 and 2 with LOADI and only "
		    "read register 0 [ARC61 tape 2 "
		    "paris/hardware/common/f6101/common-ucode-interface.lisp]; "
		    "cold boot's sequencer register 2 holds no NVM enable, so "
		    "an alias of the EEPROM's write would not write (manual "
		    "10.3); no source gives the board's decode of a write "
		    "(research survey 55)",
	},
	[CM2_INFERENCE_RESERVED_FLAG_WRITE] = {
		.name = "reserved-flag-write",
		.owner = "design-array.md 6.4",
		.statement = "a STORE whose write flag is 4 or 5 writes no "
		    "flag, as one that writes flag 7, and its other "
		    "actions are those of any STORE; a read of flag 4 or 5 "
		    "stays a decode-time stop",
		.evidence = "BETA marks flags 4 and 5 not writable and leaves "
		    "the effect of a write undefined [BETA p. 5]; the 1991 "
		    "definitions count 4 writable flags of 8 [ARC61 tape 2 "
		    "defs/beta/f6101/constant.lisp]. TMC's 1991 chip test "
		    "writes all ones, then all zeros, into flags 4 to 7 under "
		    "a COND of 1 and requires flags 0 to 3 unchanged after "
		    "each write, and it never reads flags 4 to 7, whose "
		    "expected values it gives as don't-care [ARC61 tape 2 "
		    "diagnostics/chip/f6102/contract-flagtest.sbin4, static "
		    "analysis]. The 6.1.04 microcode's "
		    "PHYSICAL-OFFCHIP-SWAP-ALWAYS passes its cube dimension "
		    "where PHYSICAL-NEWS-ALWAYS-INTERNAL takes the mask its "
		    "STOREs XOR into their INSTR, so a dimension of 2 or 3, "
		    "and of 10 or 11 on a machine of 2,048 chips or more, "
		    "writes flag 5 or 4 with a carry of 0 [ARC611 "
		    "microcode-cm2/paris-ucode.cs; ARC61 tape 2 "
		    "paris/hardware/news-scan/f6100/scan-news-uc.lisp, "
		    "news-uc.lisp; research survey 61]. No source says "
		    "whether the write changes state beyond flags 0 to 3",
	},
	[CM2_INFERENCE_WTL3164_INTEGER_RESULTS] = {
		.name = "wtl3164-integer-results",
		.owner = "design-fpu.md 6.2",
		.statement = "WTL3164 FADDI and the integer MONADIC functions "
		    "raise IOVF on signed 32-bit overflow, FMULIL when its "
		    "signed product exceeds 32 bits, FMULIM never; FADDI's "
		    "four forms, FNEGI, FADDIC and FNEGIB write the carry, "
		    "and FABSI, FMULIL and FMULIM leave it",
		.evidence = "the status maps mark IOVF for these instructions "
		    "without its condition [WTL3164 p. 124]; Paris's WTL3164 "
		    "integer multiplies read IOVF's code after FMULIL to set "
		    "the overflow flag [ARC61 tape 2, cm-optional "
		    "paris/hardware/fp/wtl3164/f6101/"
		    "signed-integer-multiplies.lisp]; "
		    "p. 81 lists the carry's writers, while the maps mark the "
		    "carry written by FMULIL and FMULIM too (figure 125, p. "
		    "124), only read by FADDIC and FSUBIRC (figure 126) and "
		    "untouched by FNEGI and FADDIC (figure 154, p. 139)",
	},
	[CM2_INFERENCE_WTL3164_LOGICAL] = {
		.name = "wtl3164-logical",
		.owner = "design-fpu.md 6.2",
		.statement = "the WTL3164's logical functions other than MOV "
		    "drive no status code; minimum and maximum compare their "
		    "64-bit operands as sign-magnitude values and give the "
		    "first operand on a tie",
		.evidence = "MOV drives no status code and logical functions "
		    "change no status register [WTL3164 pp. 81, 137]; minimum "
		    "and maximum serve floating values of either precision "
		    "and unsigned integers [p. 128] without giving the "
		    "comparison",
	},
	[CM2_INFERENCE_WTL3164_WRAP] = {
		.name = "wtl3164-wrap",
		.owner = "design-fpu.md 6.2",
		.statement = "a WTL3164 unwrap rounds to nearest even whatever "
		    "the mode, FUDI and DFUDI with a sticky bit below the "
		    "fraction; no wrap function sets a sticky flag or raises "
		    "FPEX; FDW and DFDW pass an operand that is not denormal; "
		    "every wrap function drives its result's class code",
		.evidence = "the WTL3164's map for these functions marks no "
		    "rounding mode, sticky flag or FPEX TAKEN [WTL3164 p. "
		    "135]; Weitek's predecessor tabulates the values [WTL1164 "
		    "pp. 41-42]",
	},
	[CM2_INFERENCE_WTL3164_CODE_REGISTER] = {
		.name = "wtl3164-code-register",
		.owner = "design-fpu.md 6.2",
		.statement = "the WTL3164's code register is one word per "
		    "section, written in every node even where FPEX TAKEN is "
		    "set; a word that is not remembered, or that no row "
		    "matches, issues from it as reserved",
		.evidence = "the chip keeps an older word while FPEX TAKEN is "
		    "set [WTL3164 pp. 87, 90-92], which would make EXCR issue "
		    "different instructions in one section",
	},
	[CM2_INFERENCE_WTL3164_DNRM_FPEX] = {
		.name = "wtl3164-dnrm-fpex",
		.owner = "design-fpu.md 6.2",
		.statement = "under DNRM CONTROL 1 a WTL3164 denormal operand "
		    "raises FPEX as an enabled source exception does",
		.evidence = "DNRM CONTROL 1 makes a denormal input \"cause "
		    "exception\", and DNRM has no enable bit [WTL3164 p. 67]",
	},
	[CM2_INFERENCE_WTL3164_STATUS_CLASSES] = {
		.name = "wtl3164-status-classes",
		.owner = "design-fpu.md 6.2",
		.statement = "WTL3164 status codes 0 to 7, 10 and 11 class the "
		    "delivered value and 8, 9 and 12 to 15 outrank them: a "
		    "zero drives 0 or 1 even when inexact, and an integer "
		    "result's code classes its value",
		.evidence = "the sheet gives the codes and says the highest "
		    "that applies wins [WTL3164 p. 64], not which of the "
		    "value classes apply to an inexact zero or an integer",
	},
	[CM2_INFERENCE_WTL3164_LONG_SOURCE_FPEX] = {
		.name = "wtl3164-long-source-fpex",
		.owner = "design-fpu.md 6.2",
		.statement = "a WTL3164 divide's or square root's source "
		    "exceptions raise FPEX, set FPEX TAKEN and join SR3 at the "
		    "end of its issue word",
		.evidence = "the divide unit reads its operands in its issue "
		    "word [WTL3164 p. 58] and source exceptions are detected "
		    "in stage 1 [pp. 52, 74-75]; TMC's divide pipes find "
		    "division by zero in the captured status code with FPEX "
		    "clear [ARC61 tape 2, cm-optional "
		    "cmis/uc/f6101/mi-w64-pipes.lisp]",
	},
	[CM2_INFERENCE_WTL3164_FPEX_TAKEN] = {
		.name = "wtl3164-fpex-taken",
		.owner = "design-fpu.md 6.2",
		.statement = "a WTL3164 result exception sets FPEX TAKEN with "
		    "FPEX, at the end of the word its result lands in",
		.evidence = "the chip sets FPEX TAKEN two cycles after the "
		    "cycle that detected the exception [WTL3164 p. 81; figure "
		    "71, p. 75], one word after the landing",
	},
	[CM2_INFERENCE_WTL3164_UNF_CONTROL] = {
		.name = "wtl3164-unf-control",
		.owner = "design-fpu.md 6.2",
		.statement = "in WTL3164 IEEE mode with UNF CONTROL 1 a tiny "
		    "result is IEEE 754's denormal",
		.evidence = "UNF CONTROL 1 gives a \"rounded\" underflow "
		    "result [WTL3164 p. 67], which the sheet does not "
		    "describe further",
	},
	[CM2_INFERENCE_WTL3164_UNROUNDED] = {
		.name = "wtl3164-unrounded",
		.owner = "design-fpu.md 6.2",
		.statement = "a WTL3164 unrounded number's exponent field "
		    "holds the biased exponent modulo 2^8 or 2^11, a field E "
		    "reading as E - 2^8 or E - 2^11 for E >= 1 and as 0 for E "
		    "= 0, DFCNVT's below the range the sheet gives as well; "
		    "an unrounded result raises INX when its rounding was "
		    "inexact",
		.evidence = "the sheet gives the unrounded numbers' range, "
		    "down to a biased exponent of -171 for single precision, "
		    "not their encoding [WTL3164 pp. 159-160], and a double "
		    "operand of DFCNVT reaches 2^-1022, below that range; the "
		    "predecessor's unwrap examples fit the encoding [WTL1164 "
		    "p. 42]",
	},
	[CM2_INFERENCE_WTL3164_TRANSFER_BITS] = {
		.name = "wtl3164-transfer-bits",
		.owner = "design-fpu.md 6.2",
		.statement = "a WTL3164 status or code register load ignores "
		    "bus bits 23:0",
		.evidence = "the sheet requires those bits to be zero [WTL3164 "
		    "pp. 69, 93] and does not say what other bits do",
	},
	[CM2_INFERENCE_WTL3164_LOAD_SUPERSEDES] = {
		.name = "wtl3164-load-supersedes",
		.owner = "design-fpu.md 6.2",
		.statement = "a WTL3164 load is the last writer of its word: a "
		    "load of one half leaves a landing result's other half, a "
		    "status load leaves the loaded value, RESET leaves every "
		    "status register zero",
		.evidence = "the sheet orders a load before the ALU and the "
		    "multiplier for a whole register [WTL3164 p. 45] and "
		    "leaves the other cases open",
	},
	[CM2_INFERENCE_IO_SELECT_DECODE] = {
		.name = "io-select-decode",
		.owner = "design-framebuffer.md 5.8",
		.statement = "section u's sequencer drives backplane 2u + 1 "
		    "and, in a section of 16,384 processors, backplane "
		    "2u + 2; I/O select bit k + 1 names backplane k and bits "
		    "1:0 an I/O board number, 0 naming no board; a board "
		    "answers a command when its section's select names its "
		    "backplane and its number, the section's number standing "
		    "for the sequencer ID",
		.evidence = "the IO SEL PAL takes Y-bus bits 9:0, the board's "
		    "ID and the load, and drives the own and buffered board "
		    "selects [SEQSCH sheets 33, 40, 41]; TMC's mask layout "
		    "[io-microcode.lisp, COMBINE-BACKPLANE-MASK-AND-IO-BOARD]; "
		    "sequencers in odd backplanes, buffer boards in even ones "
		    "[manual 16.6]; research survey 67, findings 1, 7, 11",
	},
	[CM2_INFERENCE_IO_SELECT_SAME_WORD] = {
		.name = "io-select-same-word",
		.owner = "design-framebuffer.md 5.8",
		.statement = "an I/O command issued by a word that loads the "
		    "I/O select goes to the select that word loads",
		.evidence = "the IOCNTL PAL registers the command lines on the "
		    "microcode clock and the IO SEL PAL is registered "
		    "[SEQSCH sheet 33], as the chip-select register is for a "
		    "READ in its loading word; no word of the 6.1.04 CM-2 "
		    "image that loads the select carries an I/O command "
		    "(research survey 70, finding 5)",
	},
	[CM2_INFERENCE_IO_READY_ALWAYS] = {
		.name = "io-ready-always",
		.owner = "design-framebuffer.md 5.8",
		.statement = "the I/O ready line that branch conditions 4 and "
		    "11 and UCSR0 bit 15 show reads 1 on every machine; UCSR0 "
		    "bit 15 is taken to be the sequencer's LOCAL IO READY",
		.evidence = "TMC's I/O microcode tests ready only to wait, and "
		    "no source says when a board drops it (research survey "
		    "67, finding 8); the SunOS driver names UCSR0 bit 15 only "
		    "in its bit names [ARC611 sys/cm.c]; SEQSCH sheet 4's "
		    "LOCAL IO READY appears to reach the host-readable bus",
	},
	[CM2_INFERENCE_IO_REGISTER_BUS] = {
		.name = "io-register-bus",
		.owner = "design-framebuffer.md 5.8",
		.statement = "a register command addresses the register its "
		    "MADDR lines name; WRITE-REG takes its own word's INSTR; "
		    "READ-REG makes the selected board drive its section's "
		    "instruction bus in the READ-REG's word, and the word "
		    "reaches RDATA as a READ's does",
		.evidence = "the microcode puts the register in MADDR and the "
		    "value on INSTR in the WRITE-REG word and holds it a word "
		    "more [old-ucmacros.lisp, LOAD-IO-REGISTER-NUMBER; "
		    "fb-ucode-new.lisp, FB-IO-WRITE-INNER]; MADDR addresses "
		    "I/O registers [companion 2.8]; the CMIOC and framebuffer "
		    "routines take RDATA two words after a READ-REG (research "
		    "survey 58, finding 5; 67, finding 7)",
	},
	[CM2_INFERENCE_FB_READBACK_COPY] = {
		.name = "fb-readback-copy",
		.owner = "design-framebuffer.md 5.8",
		.statement = "a READ-REG of register R drives the readback "
		    "register's value and then loads the readback register "
		    "with R's value; a WRITE-REG loads the readback register "
		    "only at 0x30, a choice no source decides",
		.evidence = "the read routine issues READ-REG at the register, "
		    "waits nine words and takes RDATA after a READ-REG at "
		    "0x30 (research survey 58, finding 5); the library names "
		    "0x30 the register that echoes the last value written "
		    "and tests presence through it [constants.lisp; "
		    "low-level.lisp, TEST-READBACK-IO-MASK] (research survey "
		    "67, finding 7)",
	},
	[CM2_INFERENCE_FB_STATUS] = {
		.name = "fb-status",
		.owner = "design-framebuffer.md 5.8",
		.statement = "STATUS reads 0x003F, with bit 6 set during "
		    "vertical sync: bits 0 to 5 hold their idle, error-free "
		    "values and bits 15:11 read 0; the raster repeats every "
		    "116,666 bundles of the board's section, a sixtieth of "
		    "the 7 MHz clock's periods, and is in sync for the first "
		    "329, 3 lines of a frame of 1,061; the board raises no "
		    "I/O error",
		.evidence = "the bit layout [constants.lisp] and the library's "
		    "waits on bits 3 and 6 (research survey 58, findings 6, "
		    "11, 12); the high-resolution monitor's 60 Hz [TS87 p. "
		    "37]; the Sony values' frame of 1,061 lines with a sync "
		    "pulse of 3 (research survey 67, finding 10, an inference "
		    "there)",
	},
	[CM2_INFERENCE_FB_SCRATCH_SIZE] = {
		.name = "fb-scratch-size",
		.owner = "design-framebuffer.md 5.8",
		.statement = "scratch memory holds 65,536 words, one for each "
		    "AUTOINC value",
		.evidence = "the library uses words below 0x2800: state words "
		    "0 to 24, the colour tables at 0x400 to 0x708 and "
		    "scan-line tables at 4,096 and 8,192 (research survey 58, "
		    "finding 10); no source gives the size",
	},
	[CM2_INFERENCE_FB_LUT_GO] = {
		.name = "fb-lut-go",
		.owner = "design-framebuffer.md 5.8",
		.statement = "LUT-GO leaves AUTOINC and scratch memory "
		    "unchanged",
		.evidence = "LOAD-LUTS sets AUTOINC to 0x400, touches LUT-GO "
		    "and waits for STATUS bit 3 (research survey 58, finding "
		    "12); no source says what LUT-GO does to AUTOINC",
	},
	[CM2_INFERENCE_FB_POWER_UP] = {
		.name = "fb-power-up",
		.owner = "design-framebuffer.md 5.8",
		.statement = "the board powers up with every register, scratch "
		    "word and pixel 0",
		.evidence = "no source gives the board's power-up contents; "
		    "TMC's library initializes what it uses (research survey "
		    "58, findings 10, 13)",
	},
	[CM2_INFERENCE_WTL3164_MODE_CHANGE] = {
		.name = "wtl3164-mode-change",
		.owner = "design-fpu.md 6.2",
		.statement = "a WTL3164 operation in flight when SR0, SR1 or "
		    "SR2 is loaded completes under the modes it issued with",
		.evidence = "a mode change takes effect in the next word, and "
		    "the sheet warns only that it may corrupt work in "
		    "progress [WTL3164 p. 66]",
	},
	[CM2_INFERENCE_WTL3164_INX_ENABLE] = {
		.name = "wtl3164-inx-enable",
		.owner = "design-fpu.md 6.2",
		.statement = "the WTL3164's INX enable changes no result; it "
		    "only lets INX raise FPEX",
		.evidence = "the add, multiply, divide and chained status "
		    "maps mark the INX enable among the bits that change "
		    "their results, without saying how [WTL3164 pp. 110, 112, "
		    "118, 122]; the precision conversion's map marks UNF "
		    "CONTROL there instead [p. 134], the bit p. 67 makes "
		    "result-changing, and p. 73 makes INX EN an enable",
	},
	[CM2_INFERENCE_IO_BLOCK_LINES] = {
		.name = "io-block-lines",
		.owner = "design-framebuffer.md 5.8",
		.statement = "the A forms of READ-BLOCK and WRITE-BLOCK reach "
		    "bank A of the board's backplane, chips 0 to 255 of it, "
		    "and the B forms bank B; in a WRITE-BLOCK the board reads "
		    "each bank chip's global latch where Global-Enable is set "
		    "and 1 where it is clear, and drives no line; in a "
		    "READ-BLOCK it drives each bank chip's line with the "
		    "superword's bit for the chip's line, its index in the "
		    "backplane modulo 256, the levels holding until the "
		    "section's next block command, and releases every other "
		    "chip's line",
		.evidence = "the sequencer's PAL decodes the I/O controls into "
		    "READ IO A and B and LOAD IO A and B beside the processor "
		    "board selects [SEQSCH sheets 33, 40-42]; one bank "
		    "transfers at a time [TS90 p. 102]; the wedge is "
		    "self-address bit 12 [old-ucmacros.lisp]; the chip's "
		    "global pin is its I/O pin [BETA pp. 7-9; manual 11.1]; "
		    "LOADA k follows READ-BLOCK k + 1 (research survey 58, "
		    "finding 8; 67, findings 1-3)",
	},
	[CM2_INFERENCE_FB_READ_PIPE] = {
		.name = "fb-read-pipe",
		.owner = "design-framebuffer.md 5.8",
		.statement = "each READ-BLOCK the board answers drives the "
		    "superword the previous one fetched, 0 after SET-XFER-GO, "
		    "and fetches the superword at the transfer address",
		.evidence = "every read primes the pipe with one more "
		    "READ-BLOCK, a bogus read to fill the pipe, and LOADA k "
		    "latches superword k after READ-BLOCK k + 1 "
		    "[fb-ucode-new.lisp; superdiags.lisp] (research survey 67, "
		    "finding 3)",
	},
	[CM2_INFERENCE_FB_STEPPING] = {
		.name = "fb-stepping",
		.owner = "design-framebuffer.md 5.8",
		.statement = "the transfer address counts quarter blocks; "
		    "SET-XFER-GO sets it to 4 x START-ADDRESS, plus 2 with "
		    "XFERCNTL bit 9; a superword access advances it by 4 and "
		    "a serial access by 2, but every WIDTH-th access since "
		    "SET-XFER-GO by OFFSET instead; WIDTH and OFFSET are read "
		    "when used, WIDTH 0 meaning 65,536",
		.evidence = "the reading reproduces the live library's "
		    "superword tile, serial tile and WRITE-PIXEL cases, and "
		    "the two alternatives tried each fail one (research "
		    "survey 67, finding 5)",
	},
	[CM2_INFERENCE_FB_ADDRESS_WRAP] = {
		.name = "fb-address-wrap",
		.owner = "design-framebuffer.md 5.8",
		.statement = "an address step past the end of video memory "
		    "wraps modulo 2^18 quarter blocks",
		.evidence = "no live software goes there (research survey 67, "
		    "finding 5)",
	},
	[CM2_INFERENCE_FB_PLANE_MAP] = {
		.name = "fb-plane-map",
		.owner = "design-framebuffer.md 5.8",
		.statement = "XFERCNTL's eight-plane group ending at plane 7 is "
		    "planes 0 to 7, and in a superword access board b of the "
		    "bank, chips 32b to 32b + 31 of it, feeds plane b, chip "
		    "8y + x of the board pixel (x, y) of the block",
		.evidence = "TMC's oracle maps chip k of board b to pixel "
		    "(k mod 8, (k div 8) mod 4) and plane b [verifiers.lisp, "
		    "FIND-X-Y-Z-VALUE]; the live software writes 7 as the last "
		    "plane of an eight-plane group (research survey 58, "
		    "finding 8; 67, finding 6)",
	},
	[CM2_INFERENCE_FB_OVERLAY_PLANES] = {
		.name = "fb-overlay-planes",
		.owner = "design-framebuffer.md 5.8",
		.statement = "the overlay buffer has planes 0 to 3; a write to "
		    "planes 4 to 7 changes nothing and a read of them gives 0",
		.evidence = "the overlay is 4 bits deep [TS90 p. 115], 28 "
		    "planes in all [TS87 p. 36]; INITIALIZE-DISPLAY clears it "
		    "with superword writes, and no source says what they do "
		    "to planes 4 to 7 (research survey 58, findings 2, 13)",
	},
};

const cm2_inference_info_t *
cm2_inference_info(cm2_inference_t inference)
{
	check_inference(inference);
	if (inference == CM2_INFERENCE_NONE)
		cm2_fatal("CM2_INFERENCE_NONE has no registry entry");
	return (&inference_infos[inference]);
}

cm2_inference_t
cm2_inference_by_name(const char *name, size_t length)
{
	for (int id = CM2_INFERENCE_NONE + 1; id < CM2_INFERENCE_COUNT; id++) {
		const char *candidate = inference_infos[id].name;

		if (strlen(candidate) == length &&
		    memcmp(candidate, name, length) == 0)
			return ((cm2_inference_t)id);
	}
	return (CM2_INFERENCE_NONE);
}

void
cm2_inference_record_init(cm2_inference_record_t *record)
{
	for (int id = 0; id < CM2_INFERENCE_COUNT; id++)
		record->first_cycle[id] = CM2_INFERENCE_NOT_EXERCISED;
}

void
cm2_inference_exercise(cm2_inference_record_t *record,
    cm2_inference_t inference, uint64_t cycle)
{
	check_inference(inference);
	if (inference == CM2_INFERENCE_NONE)
		cm2_fatal("CM2_INFERENCE_NONE exercised");
	if (cycle < record->first_cycle[inference])
		record->first_cycle[inference] = cycle;
}

bool
cm2_inference_exercised(const cm2_inference_record_t *record,
    cm2_inference_t inference, uint64_t *cycle)
{
	check_inference(inference);
	if (record->first_cycle[inference] == CM2_INFERENCE_NOT_EXERCISED)
		return (false);
	if (cycle != NULL)
		*cycle = record->first_cycle[inference];
	return (true);
}

bool
cm2_inference_record_empty(const cm2_inference_record_t *record)
{
	for (int id = CM2_INFERENCE_NONE + 1; id < CM2_INFERENCE_COUNT; id++) {
		if (record->first_cycle[id] != CM2_INFERENCE_NOT_EXERCISED)
			return (false);
	}
	return (true);
}

/* Inference identifiers come from cm2 code, never from input. */
static void
check_inference(cm2_inference_t inference)
{
	if ((int)inference < 0 || inference >= CM2_INFERENCE_COUNT)
		cm2_fatal("inference %d out of range", (int)inference);
}

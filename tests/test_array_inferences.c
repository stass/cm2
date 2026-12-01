/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Every inference the array records is recorded exactly when its
 * condition holds, and strict mode stops at it.
 *
 * A scenario is a pair of program bodies for one inference: one whose
 * last statement exercises it, and a near miss that differs from it only
 * in what the condition reads (an address, a register, a chip select, the
 * order of the same bundles). The test builds three test programs from
 * them and runs each through the test-program runner, differentially, so
 * that both engines run it and must agree:
 *
 * - the exercising body, then "expect inferences" naming the inference
 *   and the others the scenario says it records, exactly;
 * - the same body in strict mode, then "expect stop strict-inference
 *   inference NAME" right after the statement that stops, naming the
 *   inference itself. The one exception, read-data-corrected, says why;
 * - the near miss, then "expect inferences" with exactly what it records,
 *   never the inference.
 *
 * The harness runs every case under each fast-path set, the empty set
 * among them, so the runner's main machine is in turn the packed and the
 * reference engine. Where a condition has several disjuncts, each has a
 * scenario of its own.
 *
 * The inferences a bundle record's masks mark are the array's to record
 * as well (design-array.md 5.2): every bit of inferred and seq_marks
 * whenever the record sets it, and each bit of provenance where the
 * cycle uses the value it marks. test_mask_scenarios makes a scenario for
 * each bit of the first kind from cm2_bundle_members[], a NOP setting the
 * bit against a plain NOP; the provenance bits have scenarios of their
 * own below, a cycle that uses the value against one that does not.
 *
 * test_every_inference_is_covered fails for an inference the array
 * records that has neither a scenario nor a deferral with its reason.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include <cm2/bundle.h>
#include <cm2/inference.h>
#include <cm2/testprog.h>

#include "array/array_impl.h"
#include "array/array_tables.h"
#include "harness.h"

/*
 * One inference's scenario. Bodies follow the machine line. The other
 * inferences each body records are names separated by spaces; the near
 * miss's may be "none".
 */
typedef struct inference_scenario {
	const char	*inference;
	const char	*machine;
	const char	*exercise;
	const char	*exercise_also;
	const char	*near_miss;
	const char	*near_miss_records;
	/* The inference the strict stop names, when precedence makes it
	 * another than the scenario's, and why. NULL: the inference. */
	const char	*strict_names;
	const char	*strict_reason;
} inference_scenario_t;

/* An inference the array records that no scenario exercises yet, and why. */
typedef struct inference_deferred {
	const char	*inference;
	const char	*reason;
} inference_deferred_t;

#define MACHINE_32	"machine processors 32 memory-bits 64 chip beta\n"
#define MACHINE_16K	"machine processors 16384 memory-bits 64 chip beta\n"
#define MACHINE_32_IO	\
	"machine processors 32 memory-bits 64 chip beta io none\n"
#define WRITTEN		"init written all\n"

/*
 * The zero word with check bits E(0) XOR 0x03, an even syndrome no column
 * matches, so a check finds it uncorrectable; 0x0001 with E(0), whose
 * syndrome 0x31 is data bit 0's column, a corrected error [BETA pp.
 * 21-22].
 */
#define UNCORRECTABLE_0_0	\
	"init memory chip=0 row=0 data=0x0000 check=0x0c\n"
#define CORRECTED_0_0		\
	"init memory chip=0 row=0 data=0x0001 check=0x0f\n"
#define CORRECTED_0_1		\
	"init memory chip=0 row=1 data=0x0001 check=0x0f\n"
#define CORRECTED_1_1		\
	"init memory chip=1 row=1 data=0x0001 check=0x0f\n"

static const inference_scenario_t scenarios[] = {
	/* A step reads an item whose written bit is clear. */
	{ .inference = "power-up-zero", .machine = MACHINE_32,
	    .exercise = "loada addr=0 flagr=carry\n", .exercise_also = "",
	    .near_miss = WRITTEN "loada addr=0 flagr=carry\n",
	    .near_miss_records = "none" },
	/* A cycle has must-be-zero INSTR bits set: LOADA's bit 12. */
	{ .inference = "instr-unused-bits-ignored", .machine = MACHINE_32,
	    .exercise = WRITTEN "raw opcode=1 instr=0x1000\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "raw opcode=1 instr=0x0000\n",
	    .near_miss_records = "none" },
	/*
	 * A STORE that writes flag 4, against one that writes flag 7; one
	 * that writes flag 5, against one that writes flag 0.
	 */
	{ .inference = "reserved-flag-write", .machine = MACHINE_32,
	    .exercise = WRITTEN "store flagw=flag4\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "store flagw=zero\n",
	    .near_miss_records = "none" },
	{ .inference = "reserved-flag-write", .machine = MACHINE_32,
	    .exercise = WRITTEN "store flagw=flag5\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "store flagw=carry\n",
	    .near_miss_records = "none" },
	/* RUG operation 6 (rw 0, ac 1, news 1), against operation 2. */
	{ .inference = "rug-reserved-no-op", .machine = MACHINE_32,
	    .exercise = WRITTEN "rug rw=0 ac=1 news=1 reg=sink\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "rug rw=0 ac=1 news=0 reg=sink\n",
	    .near_miss_records = "none" },
	/* A READ whose chip select names a chip of the section, or none. */
	{ .inference = "chip-select-decode", .machine = MACHINE_32,
	    .exercise = WRITTEN "read addr=0 chip-select=1\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "read addr=0 chip-select=100\n",
	    .near_miss_records = "chip-select-unmatched" },
	{ .inference = "chip-select-unmatched", .machine = MACHINE_32,
	    .exercise = WRITTEN "read addr=0 chip-select=100\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "read addr=0 chip-select=1\n",
	    .near_miss_records = "chip-select-decode" },
	/*
	 * A status read: its chip select names chip 0, or no chip. Chip 0's
	 * CS latch holds 1, so where the value names no chip, the cs field
	 * differs from the latch.
	 */
	{ .inference = "chip-select-decode", .machine = MACHINE_32,
	    .exercise = WRITTEN "init chip chip=0 cs-latch=1\n"
	    "rug-r-a reg=status chip-select=0\n",
	    .exercise_also = "rug-unused-bits",
	    .near_miss = WRITTEN "init chip chip=0 cs-latch=1\n"
	    "rug-r-a reg=status chip-select=100\n",
	    .near_miss_records =
	    "chip-select-unmatched status-cs-sense rug-unused-bits" },
	/*
	 * A STORE reads a COND that a LOADI loaded under its selection,
	 * against the same bundles with the LOADB, which reloads COND,
	 * after the LOADI.
	 */
	{ .inference = "chip-select-decode", .machine = MACHINE_32,
	    .exercise = WRITTEN "loadb addr=0\n"
	    "loadi addr=0 data=0 chip-select=1\n"
	    "store addr=0 flagw=zero\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "loadi addr=0 data=0 chip-select=1\n"
	    "loadb addr=0\n"
	    "store addr=0 flagw=zero\n",
	    .near_miss_records = "none" },
	{ .inference = "chip-select-unmatched", .machine = MACHINE_32,
	    .exercise = WRITTEN "loadb addr=0\n"
	    "loadi addr=0 data=0 chip-select=100\n"
	    "store addr=0 flagw=zero\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "loadi addr=0 data=0 chip-select=100\n"
	    "loadb addr=0\n"
	    "store addr=0 flagw=zero\n",
	    .near_miss_records = "none" },
	/*
	 * A read-data sample takes a word nothing drove: the read-data
	 * register restored as undriven, against the same word driven.
	 * Neither sample is three cycles after a READ, so both record
	 * read-data-timing. A READ cannot serve, since in strict mode it
	 * stops first on its chip select.
	 */
	{ .inference = "undriven-bus-ones", .machine = MACHINE_32,
	    .exercise = WRITTEN
	    "init pipeline section=0 rdata=0xffff rdata-undriven=1\n"
	    "expect sense read=0xffff\n",
	    .exercise_also = "read-data-timing",
	    .near_miss = WRITTEN
	    "init pipeline section=0 rdata=0xffff rdata-undriven=0\n"
	    "expect sense read=0xffff\n",
	    .near_miss_records = "read-data-timing" },
	/*
	 * A status read on a chip whose selection differs from its CS
	 * latch: chip 0's latch holds 1 or 0, and the value selects no chip.
	 */
	{ .inference = "status-cs-sense", .machine = MACHINE_32,
	    .exercise = WRITTEN "init chip chip=0 cs-latch=1\n"
	    "rug-r-a reg=status chip-select=100\n",
	    .exercise_also = "chip-select-unmatched rug-unused-bits",
	    .near_miss = WRITTEN "init chip chip=0 cs-latch=0\n"
	    "rug-r-a reg=status chip-select=100\n",
	    .near_miss_records = "chip-select-unmatched rug-unused-bits" },
	/*
	 * An error without a memory error is recorded: the illegal
	 * register's code 5, which the next bundle records, against a write
	 * of the sink, which raises nothing.
	 */
	{ .inference = "error-register-contents", .machine = MACHINE_32,
	    .exercise = WRITTEN "rug-w-a reg=illegal-30 addr=2\n"
	    "loadb addr=0\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "rug-w-a reg=sink addr=2\n"
	    "loadb addr=0\n",
	    .near_miss_records = "none" },
	/*
	 * Several codes at once: both chips read a corrected word as the
	 * RUG write loads C, so each raises code 3 and, writing register
	 * 30, code 5 with it; against a write of the sink, code 3 alone.
	 */
	{ .inference = "error-register-contents", .machine = MACHINE_32,
	    .exercise = WRITTEN CORRECTED_0_1 CORRECTED_1_1
	    "rug-w-a reg=illegal-30 addr=1\n"
	    "loadb addr=0\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN CORRECTED_0_1 CORRECTED_1_1
	    "rug-w-a reg=sink addr=1\n"
	    "loadb addr=0\n",
	    .near_miss_records = "none" },
	/*
	 * Bundle k raises an error and bundle k+1 writes register 19,
	 * against bundle k+1 writing the sink.
	 */
	{ .inference = "error-pin-enables", .machine = MACHINE_32,
	    .exercise = WRITTEN "rug-w-a reg=illegal-30\n"
	    "rug-w-a reg=error\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "rug-w-a reg=illegal-30\n"
	    "rug-w-a reg=sink\n",
	    .near_miss_records = "error-register-contents" },
	/*
	 * Bundle k raises an error and writes register 19 itself: a forced
	 * parity error in a write of register 19, against one in a write of
	 * the sink.
	 */
	{ .inference = "error-pin-enables", .machine = MACHINE_32,
	    .exercise = WRITTEN "rug-w-a reg=error enc=cm-parity-error\n",
	    .exercise_also = "parity-error-executes",
	    .near_miss = WRITTEN "rug-w-a reg=sink enc=cm-parity-error\n",
	    .near_miss_records = "parity-error-executes" },
	/* A write with one enable, either half, against both halves. */
	{ .inference = "partial-write", .machine = MACHINE_32,
	    .exercise = WRITTEN "store addr=3 we-cntl=lo-on-odd odd=1\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "store addr=3 we-cntl=hi-lo odd=1\n",
	    .near_miss_records = "none" },
	{ .inference = "partial-write", .machine = MACHINE_32,
	    .exercise = WRITTEN "store addr=3 we-cntl=lo-on-odd odd=0\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "store addr=3 we-cntl=hi-lo odd=0\n",
	    .near_miss_records = "none" },
	/* A LOADI's check finds an error, against the same word clean. */
	{ .inference = "memory-check-in-loadi", .machine = MACHINE_32,
	    .exercise = WRITTEN CORRECTED_1_1 "loadi addr=1 data=0\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "loadi addr=1 data=0\n",
	    .near_miss_records = "none" },
	/*
	 * Bundle k+1 is a NOP while chip 1 has an error pending, against a
	 * LOADB there.
	 */
	{ .inference = "pending-error-any-opcode", .machine = MACHINE_32,
	    .exercise = WRITTEN CORRECTED_1_1 "loada addr=1\n" "nop\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN CORRECTED_1_1 "loada addr=1\n"
	    "loadb addr=0\n",
	    .near_miss_records = "none" },
	/*
	 * Bundle k+1 is a READ that does not select chip 0, which has an
	 * error pending, against one that does.
	 */
	{ .inference = "pending-error-any-opcode", .machine = MACHINE_32,
	    .exercise = WRITTEN CORRECTED_0_1 "loada addr=1\n"
	    "read addr=0 chip-select=1\n",
	    .exercise_also = "chip-select-decode",
	    .near_miss = WRITTEN CORRECTED_0_1 "loada addr=1\n"
	    "read addr=0 chip-select=0\n",
	    .near_miss_records = "chip-select-decode" },
	/* A RUG read of register 30, against one of the sink. */
	{ .inference = "illegal-rug-read", .machine = MACHINE_32,
	    .exercise = WRITTEN "rug-r-a reg=illegal-30\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "rug-r-a reg=sink\n",
	    .near_miss_records = "none" },
	/*
	 * A RUG write of the status register that changes chip 0's global
	 * latch (bit 3), against one that changes Parity-p (bit 0) alone.
	 */
	{ .inference = "rug-spy-writable", .machine = MACHINE_32,
	    .exercise = WRITTEN "init plane a chip=0 value=0x0008\n"
	    "rug-w-a reg=status\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "init plane a chip=0 value=0x0001\n"
	    "rug-w-a reg=status\n",
	    .near_miss_records = "none" },
	/*
	 * A STORE uses the ALU-SUM and COND a RUG read loaded, against the
	 * same bundles with the LOADB, which reloads both, between them.
	 */
	{ .inference = "rug-read-side-effects", .machine = MACHINE_32,
	    .exercise = WRITTEN "loadb addr=0\n"
	    "rug-r-a reg=sink\n"
	    "store addr=2 flagw=zero we-cntl=hi-lo\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "rug-r-a reg=sink\n"
	    "loadb addr=0\n"
	    "store addr=2 flagw=zero we-cntl=hi-lo\n",
	    .near_miss_records = "none" },
	/*
	 * A status read returns the I/O latch that a LOADA loaded from the
	 * released pin, against the same bundles with the RUG write of the
	 * status register, which loads the latch itself, after the LOADA.
	 * Every RUG cycle latches its selection, so both select no chip.
	 */
	{ .inference = "io-pin-released", .machine = MACHINE_32,
	    .exercise = WRITTEN "rug-w-a reg=status chip-select=100\n"
	    "loada addr=0\n"
	    "rug-r-a reg=status chip-select=100\n",
	    .exercise_also = "chip-select-unmatched rug-unused-bits",
	    .near_miss = WRITTEN "loada addr=0\n"
	    "rug-w-a reg=status chip-select=100\n"
	    "rug-r-a reg=status chip-select=100\n",
	    .near_miss_records = "chip-select-unmatched rug-unused-bits" },
	/*
	 * A global sample two cycles after a NOP, against one two cycles
	 * after a STORE with no global cycle before or after it.
	 */
	{ .inference = "global-line-timing", .machine = MACHINE_32,
	    .exercise = WRITTEN "nop\n" "nop\n" "expect sense global=0\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "store flagw=zero\n" "nop\n"
	    "expect sense global=0\n",
	    .near_miss_records = "none" },
	/*
	 * A read-data sample whose bundle M-2 was a READ, against one whose
	 * bundle M-3 was and M-2 was not, the one case in which a latency of
	 * 3 gives the same word. In cycle 0, pipeline entry 1 holds bundle
	 * M-2 and entry 0 bundle M-3.
	 */
	{ .inference = "read-data-timing", .machine = MACHINE_32,
	    .exercise = WRITTEN
	    "init pipeline section=0 entry=1 read=driven read-data=0x1234\n"
	    "expect sense read=0x1234\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN
	    "init pipeline section=0 entry=0 read=driven read-data=0x1234\n"
	    "expect sense read=0x1234\n",
	    .near_miss_records = "none" },
	/*
	 * An error sample with an error line asserted in the cycle before:
	 * the illegal register's code 5 on chip 0 with Error-Enable set,
	 * against the same error with the pin disabled.
	 */
	{ .inference = "error-sense-path", .machine = MACHINE_32,
	    .exercise = WRITTEN "init chip chip=0 error-enable=1\n"
	    "rug-w-a reg=illegal-30\n" "expect sense error=0\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "init chip chip=0 error-enable=0\n"
	    "rug-w-a reg=illegal-30\n" "expect sense error=0\n",
	    .near_miss_records = "none" },
	/*
	 * A halt sample with an error line pending: chip 0's illegal
	 * register write with Error-Enable set, against the same write with
	 * the pin disabled, whose halt sample reads 0.
	 */
	{ .inference = "halted-section-unclocked", .machine = MACHINE_32,
	    .exercise = WRITTEN "init chip chip=0 error-enable=1\n"
	    "rug-w-a reg=illegal-30\n" "expect sense halt=1\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "init chip chip=0 error-enable=0\n"
	    "rug-w-a reg=illegal-30\n" "expect sense halt=0\n",
	    .near_miss_records = "none" },
	/*
	 * In a section of 16,384 processors, a global sample whose halves
	 * differ: chip 0 drives half 0's line and chip 512 of half 1 does
	 * not; against chip 512 driving half 1's line as well.
	 */
	{ .inference = "section-halves", .machine = MACHINE_16K,
	    .exercise = WRITTEN "init chip chip=0 global-enable=1\n"
	    "init plane cond chip=0 value=0x0001\n"
	    "init plane cond chip=512 value=0x0001\n"
	    "init machine alu-carry=0xff\n"
	    "store flagw=zero\n" "nop\n" "expect sense global=0x1\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "init chip chip=0 global-enable=1\n"
	    "init plane cond chip=0 value=0x0001\n"
	    "init plane cond chip=512 value=0x0001\n"
	    "init machine alu-carry=0xff\n"
	    "init chip chip=512 global-enable=1\n"
	    "store flagw=zero\n" "nop\n" "expect sense global=0x3\n",
	    .near_miss_records = "none" },
	/* A LOADA above the 64-bit memory, against one at its last row. */
	{ .inference = "memory-address-alias", .machine = MACHINE_32,
	    .exercise = WRITTEN "loada addr=64\n", .exercise_also = "",
	    .near_miss = WRITTEN "loada addr=63\n",
	    .near_miss_records = "none" },
	/* A RUG read of register 22, against one of flip0. */
	{ .inference = "rug-unused-bits", .machine = MACHINE_32,
	    .exercise = WRITTEN "rug-r-a reg=cube-control\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "rug-r-a reg=flip0\n",
	    .near_miss_records = "none" },
	/* A LOADI of data other than 0x0000 and 0xFFFF. */
	{ .inference = "loadi-bit-order", .machine = MACHINE_32,
	    .exercise = WRITTEN "loadi addr=0 data=0x0001\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "loadi addr=0 data=0xffff\n",
	    .near_miss_records = "none" },
	/* A check finds an uncorrectable syndrome, against a corrected one. */
	{ .inference = "uncorrectable-syndrome", .machine = MACHINE_32,
	    .exercise = WRITTEN UNCORRECTABLE_0_0 "loada addr=0\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN CORRECTED_0_0 "loada addr=0\n",
	    .near_miss_records = "none" },
	/* A forced parity error in a LOADA, against one in a NOP. */
	{ .inference = "parity-error-executes", .machine = MACHINE_32,
	    .exercise = WRITTEN "loada addr=0 enc=cm-parity-error\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "nop enc=cm-parity-error\n",
	    .near_miss_records = "none" },
	/*
	 * The provenance mask marks a value its own word loaded. MADDR's
	 * bit records where an action reads or writes memory: a LOADA,
	 * against a NOP, which uses no marked value.
	 */
	{ .inference = "maddr-same-word", .machine = MACHINE_32,
	    .exercise = WRITTEN "loada addr=0 provenance-maddr=1\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "nop addr=0 provenance-maddr=1\n",
	    .near_miss_records = "none" },
	/*
	 * ... and a STORE that writes memory under WE-CNTL 1, against RUG
	 * operation 6, which touches no memory.
	 */
	{ .inference = "maddr-same-word", .machine = MACHINE_32,
	    .exercise = WRITTEN
	    "store addr=0 we-cntl=hi-lo provenance-maddr=1\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN
	    "rug rw=0 ac=1 news=1 reg=sink provenance-maddr=1\n",
	    .near_miss_records = "rug-reserved-no-op" },
	/*
	 * The odd flip-flop's bit: WE-CNTL 2 follows it, and writes one
	 * half of the word; WE-CNTL 1 follows nothing.
	 */
	{ .inference = "odd-before-change", .machine = MACHINE_32,
	    .exercise = WRITTEN
	    "store addr=0 we-cntl=lo-on-odd provenance-odd=1\n",
	    .exercise_also = "partial-write",
	    .near_miss = WRITTEN
	    "store addr=0 we-cntl=hi-lo provenance-odd=1\n",
	    .near_miss_records = "none",
	    .strict_names = "partial-write",
	    .strict_reason = "a write of one half records partial-write in "
	    "the same cycle, and the registry lists it first" },
	/*
	 * The ALU byte's bit: a LOADB reads INSTR<11:4>; a READ's selected
	 * chip drives the instruction pins, so no chip reads them.
	 */
	{ .inference = "alu-byte-every-format", .machine = MACHINE_32,
	    .exercise = WRITTEN "loadb addr=0 provenance-alu-byte=1\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN
	    "read addr=0 chip-select=1 provenance-alu-byte=1\n",
	    .near_miss_records = "chip-select-decode" },
	/*
	 * The I/O select's bit records in a cycle in which the I/O part
	 * acts: a WRITE-BLOCK, against a NOP, in which it does not.
	 */
	{ .inference = "io-select-same-word", .machine = MACHINE_32_IO,
	    .exercise = WRITTEN "nop io-cntl=4 provenance-io-select=1\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "nop provenance-io-select=1\n",
	    .near_miss_records = "none" },
	/*
	 * Chip select's bit is recorded with the selection's outcome: by a
	 * READ, against the READ of a chip select an earlier word loaded.
	 */
	{ .inference = "chip-select-same-word", .machine = MACHINE_32,
	    .exercise = WRITTEN
	    "read addr=0 chip-select=1 provenance-chip-select=1\n",
	    .exercise_also = "chip-select-decode",
	    .near_miss = WRITTEN "read addr=0 chip-select=1\n",
	    .near_miss_records = "chip-select-decode",
	    .strict_names = "chip-select-decode",
	    .strict_reason = "the READ records chip-select-decode with "
	    "chip-select-same-word, and the registry lists it first" },
	/*
	 * ... and by the STORE that reads a COND the LOADI loaded under a
	 * chip select of its own word, against the bit on the STORE, which
	 * observes no selection.
	 */
	{ .inference = "chip-select-same-word", .machine = MACHINE_32,
	    .exercise = WRITTEN "loadb addr=0\n"
	    "loadi addr=0 data=0 chip-select=100 provenance-chip-select=1\n"
	    "store addr=0 flagw=zero\n",
	    .exercise_also = "chip-select-unmatched",
	    .near_miss = WRITTEN "loadb addr=0\n"
	    "loadi addr=0 data=0 chip-select=100\n"
	    "store addr=0 flagw=zero provenance-chip-select=1\n",
	    .near_miss_records = "chip-select-unmatched",
	    .strict_names = "chip-select-unmatched",
	    .strict_reason = "the STORE records chip-select-unmatched with "
	    "chip-select-same-word, and the registry lists it first" },
	/*
	 * ... by a status read, against a LOADA, which observes no
	 * selection.
	 */
	{ .inference = "chip-select-same-word", .machine = MACHINE_32,
	    .exercise = WRITTEN "init chip chip=0 cs-latch=1\n"
	    "rug-r-a reg=status chip-select=0 provenance-chip-select=1\n",
	    .exercise_also = "chip-select-decode rug-unused-bits",
	    .near_miss = WRITTEN "loada addr=0 provenance-chip-select=1\n",
	    .near_miss_records = "none",
	    .strict_names = "chip-select-decode",
	    .strict_reason = "the status read records chip-select-decode with "
	    "chip-select-same-word, and the registry lists it first" },
	/*
	 * ... and not by a LOADI whose COND a LOADB loads before the STORE
	 * reads it.
	 */
	{ .inference = "chip-select-same-word", .machine = MACHINE_32,
	    .exercise = WRITTEN
	    "loadi addr=0 data=0 chip-select=1 provenance-chip-select=1\n"
	    "store addr=0 flagw=zero\n",
	    .exercise_also = "chip-select-decode",
	    .near_miss = WRITTEN
	    "loadi addr=0 data=0 chip-select=1 provenance-chip-select=1\n"
	    "loadb addr=0\n"
	    "store addr=0 flagw=zero\n",
	    .near_miss_records = "none",
	    .strict_names = "chip-select-decode",
	    .strict_reason = "the STORE records chip-select-decode with "
	    "chip-select-same-word, and the registry lists it first" },
	/*
	 * The ALU byte's bit in a LOADI, which loads A from INSTR, against a
	 * NOP.
	 */
	{ .inference = "alu-byte-every-format", .machine = MACHINE_32,
	    .exercise = WRITTEN
	    "loadi addr=0 data=0xffff provenance-alu-byte=1\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "nop provenance-alu-byte=1\n",
	    .near_miss_records = "none" },
	/*
	 * ... and in a STORE whose ALU byte sets only must-be-zero bits
	 * 6:4, which the decode reads, against the same STORE unmarked.
	 */
	{ .inference = "alu-byte-every-format", .machine = MACHINE_32,
	    .exercise = WRITTEN
	    "raw opcode=3 instr=0x0070 provenance-alu-byte=1\n",
	    .exercise_also = "instr-unused-bits-ignored",
	    .near_miss = WRITTEN "raw opcode=3 instr=0x0070\n",
	    .near_miss_records = "instr-unused-bits-ignored",
	    .strict_names = "instr-unused-bits-ignored",
	    .strict_reason = "the STORE records instr-unused-bits-ignored "
	    "in the same cycle, and the registry lists it first" },
	/*
	 * A READ of a matrix board's status register, against a READ of a
	 * chip; both record the selection's outcome. The strict stop names
	 * board-status, which the board records on its first chip, before
	 * chip-select-decode, which the READ records on no chip.
	 */
	{ .inference = "board-status", .machine = MACHINE_32,
	    .exercise = WRITTEN "read addr=0 chip-select=0x1000\n",
	    .exercise_also = "chip-select-decode",
	    .near_miss = WRITTEN "read addr=0 chip-select=0\n",
	    .near_miss_records = "chip-select-decode" },
	/*
	 * A LOADI to a matrix board's status register, against one to its
	 * bus-parity clear, which the board also takes without a change.
	 */
	{ .inference = "board-status-loadi", .machine = MACHINE_32,
	    .exercise = WRITTEN "loadi addr=0 chip-select=0x1000\n",
	    .exercise_also = "",
	    .near_miss = WRITTEN "loadi addr=0 chip-select=0x1002\n",
	    .near_miss_records = "none" },
	/* A READ's check corrects a bit, against the same word clean. */
	{ .inference = "read-data-corrected", .machine = MACHINE_32,
	    .exercise = WRITTEN CORRECTED_1_1 "read addr=1 chip-select=1\n",
	    .exercise_also = "chip-select-decode",
	    .near_miss = WRITTEN "read addr=1 chip-select=1\n",
	    .near_miss_records = "chip-select-decode",
	    .strict_names = "chip-select-decode",
	    .strict_reason = "every READ that selects a chip records "
	    "chip-select-decode on that chip in the same cycle, and the "
	    "registry lists it first, so the strict stop names it" },
};

/*
 * Whether a recorder member's bits each mark an inference, recorded
 * whenever a record sets them (bundle_recorders[]). The provenance
 * member's bits record only where a cycle uses the value they mark, so
 * the scenarios above exercise them.
 */
static bool
member_marks_inferences(const cm2_bundle_member_t *member)
{
	for (int r = 0; r < BUNDLE_RECORDER_COUNT; r++) {
		if (strcmp(bundle_recorders[r].member, member->name) == 0)
			return (bundle_recorders[r].marks_inferences);
	}
	return (false);
}

/* The longest inference or test-program name a mask bit gives. */
#define MASK_NAME_MAX		128

static const inference_deferred_t deferred[] = {
	{ "route-check-lanes",
	    "only a router part drives a ROUTE's data lanes, and programs "
	    "install no part; test_array_api.c "
	    "test_route_check_lanes_recording covers it with a test router" },
	{ "cube-chip-parity",
	    "its recorder runs only with the cube-wire part modeled, which "
	    "the array cannot model until the part interface resolves the "
	    "cube pins" },
};

/* Where a program came from, for the runner's failure reports. */
typedef struct program_site {
	test_context_t	*context;
	const char	*inference;
	const char	*role;
} program_site_t;

static void
report_failure(void *self, uint32_t line, const char *message)
{
	program_site_t *site = self;

	TEST_CHECK(site->context, false, "%s, %s program, line %u: %s",
	    site->inference, site->role, line, message);
}

/*
 * Parse a program and run it through the runner, differentially, with
 * the case's fast paths. Every expectation must hold, at least one must
 * be checked, and the run must not stop unless an expectation says so.
 */
static void
run_scenario_program(test_context_t *context, const char *text,
    const char *inference, const char *role)
{
	program_site_t site = { context, inference, role };
	cm2_testprog_options_t options;
	cm2_testprog_result_t result;
	cm2_testprog_t *program;
	cm2_error_t error;
	uint32_t line;

	if (cm2_testprog_parse(text, strlen(text), &program, &line,
	    &error) != CM2_OK) {
		TEST_CHECK(context, false, "%s, %s program, line %u: %s",
		    inference, role, line, error.message);
		return;
	}
	bzero(&options, sizeof(options));
	options.fastpaths = context->fastpaths;
	options.fastpath_label = context->fastpath_label;
	options.differential = true;
	options.report = report_failure;
	options.report_self = &site;
	if (TEST_REQUIRE_STATUS(context, cm2_testprog_run(program, &options,
	    &result, &error), CM2_OK, &error))
		TEST_CHECK(context, result.expectations > 0, "%s, %s program "
		    "checked nothing", inference, role);
	cm2_testprog_free(program);
}

/* Write a program into text; false, after a failure, when it is cut. */
static bool
compose(test_context_t *context, char *text, size_t size,
    const char *inference, const char *role, const char *format, ...)
    CM2_PRINTFLIKE(6, 7);

static bool
compose(test_context_t *context, char *text, size_t size,
    const char *inference, const char *role, const char *format, ...)
{
	va_list arguments;
	int length;

	va_start(arguments, format);
	length = vsnprintf(text, size, format, arguments);
	va_end(arguments);
	return (TEST_REQUIRE(context, length >= 0 && (size_t)length < size,
	    "%s, %s program: longer than %zu bytes", inference, role, size));
}

/* Whether a list of names separated by spaces holds the name. */
static bool
list_names(const char *list, const char *name)
{
	size_t length = strlen(name);

	for (const char *at = strstr(list, name); at != NULL;
	    at = strstr(at + 1, name)) {
		bool starts = at == list || at[-1] == ' ';
		bool ends = at[length] == '\0' || at[length] == ' ';

		if (starts && ends)
			return (true);
	}
	return (false);
}

static void
check_scenario(test_context_t *context, const inference_scenario_t *scenario)
{
	const char *name = scenario->inference;
	const char *stop_names = scenario->strict_names != NULL ?
	    scenario->strict_names : name;
	char text[4096];

	TEST_CHECK(context, cm2_inference_by_name(name, strlen(name)) !=
	    CM2_INFERENCE_NONE, "%s: no registry entry", name);
	TEST_CHECK(context, !list_names(scenario->exercise_also, name) &&
	    !list_names(scenario->near_miss_records, name), "%s: the "
	    "scenario lists its own inference among the others", name);
	TEST_CHECK(context, (scenario->strict_names == NULL) ==
	    (scenario->strict_reason == NULL), "%s: a strict exception "
	    "needs its reason, and a reason its exception", name);

	if (compose(context, text, sizeof(text), name, "exercising",
	    "cm2-array-test 1\n%s%sexpect inferences %s %s\n",
	    scenario->machine, scenario->exercise, name,
	    scenario->exercise_also))
		run_scenario_program(context, text, name, "exercising");

	if (compose(context, text, sizeof(text), name, "strict",
	    "cm2-array-test 1\n%sstrict on\n%s"
	    "expect stop strict-inference inference %s\n",
	    scenario->machine, scenario->exercise, stop_names))
		run_scenario_program(context, text, name, "strict");

	if (compose(context, text, sizeof(text), name, "near-miss",
	    "cm2-array-test 1\n%s%sexpect inferences %s\n",
	    scenario->machine, scenario->near_miss,
	    scenario->near_miss_records))
		run_scenario_program(context, text, name, "near-miss");
}

static void
test_scenarios(test_context_t *context)
{
	for (size_t i = 0; i < CM2_NITEMS(scenarios); i++)
		check_scenario(context, &scenarios[i]);
}

/*
 * A mask bit's names: the inference, the bit's name in lowercase, and
 * the test-program name, the member's name with each "_" as "-", "-",
 * then the inference.
 */
static void
mask_bit_names(const cm2_bundle_member_t *member, unsigned int bit,
    char inference[MASK_NAME_MAX], char program_name[MASK_NAME_MAX])
{
	char *c;

	(void)snprintf(inference, MASK_NAME_MAX, "%s", member->bits[bit]);
	for (c = inference; *c != '\0'; c++)
		*c = (char)(*c >= 'A' && *c <= 'Z' ? *c - 'A' + 'a' : *c);
	(void)snprintf(program_name, MASK_NAME_MAX, "%s-%s", member->name,
	    inference);
	for (c = program_name; *c != '\0'; c++)
		if (*c == '_')
			*c = '-';
}

/*
 * Whether an inference is one a record's masks mark: a bit of inferred or
 * seq_marks names it, or, unless every_record, the array's row for a bit
 * of provenance records it. With every_record, only the bits that record
 * whenever a record sets them.
 */
static bool
mask_marks(const char *name, bool every_record)
{
	for (size_t r = 0; r < array_provenance_row_count && !every_record;
	    r++) {
		if (strcmp(cm2_inference_info(
		    array_provenance_rows[r].inference)->name, name) == 0)
			return (true);
	}
	for (size_t m = 0; m < cm2_bundle_member_count; m++) {
		const cm2_bundle_member_t *member = &cm2_bundle_members[m];

		if (member->part != CM2_BUNDLE_PART_RECORDER ||
		    member->bits == NULL || !member_marks_inferences(member))
			continue;
		for (unsigned int bit = 0; bit < member->nbits; bit++) {
			char inference[MASK_NAME_MAX], program[MASK_NAME_MAX];

			mask_bit_names(member, bit, inference, program);
			if (strcmp(inference, name) == 0)
				return (true);
		}
	}
	return (false);
}

/*
 * Each bit of inferred and seq_marks records its inference whenever a
 * clocked record sets it: a NOP that sets the bit, against a plain NOP,
 * which records nothing.
 */
static void
test_mask_scenarios(test_context_t *context)
{
	for (size_t m = 0; m < cm2_bundle_member_count; m++) {
		const cm2_bundle_member_t *member = &cm2_bundle_members[m];

		if (member->part != CM2_BUNDLE_PART_RECORDER ||
		    member->bits == NULL || !member_marks_inferences(member))
			continue;
		for (unsigned int bit = 0; bit < member->nbits; bit++) {
			char inference[MASK_NAME_MAX], program[MASK_NAME_MAX];
			char exercise[2 * MASK_NAME_MAX];
			inference_scenario_t scenario = {
				.inference = inference,
				.machine = MACHINE_32,
				.exercise = exercise,
				.exercise_also = "",
				.near_miss = WRITTEN "nop\n",
				.near_miss_records = "none",
			};

			mask_bit_names(member, bit, inference, program);
			(void)snprintf(exercise, sizeof(exercise),
			    WRITTEN "nop %s=1\n", program);
			check_scenario(context, &scenario);
		}
	}
}

/*
 * Whether the array records an inference: the registry names the array
 * as its owner, or a bit of a record's masks marks it.
 */
static bool
array_records(const cm2_inference_info_t *info)
{
	static const char owner[] = "design-array.md";

	return (strncmp(info->owner, owner, sizeof(owner) - 1) == 0 ||
	    mask_marks(info->name, false));
}

/*
 * Every registry entry the array records has a scenario or a deferral
 * with its reason, never both, and no other entry has either. Every name
 * the tables give is a registry entry, so a renamed entry fails too.
 */
static void
test_every_inference_is_covered(test_context_t *context)
{
	for (size_t d = 0; d < CM2_NITEMS(deferred); d++)
		TEST_CHECK(context, cm2_inference_by_name(deferred[d].inference,
		    strlen(deferred[d].inference)) != CM2_INFERENCE_NONE &&
		    deferred[d].reason[0] != '\0', "deferred %s: no registry "
		    "entry or no reason", deferred[d].inference);

	for (int i = CM2_INFERENCE_NONE + 1; i < CM2_INFERENCE_COUNT; i++) {
		const cm2_inference_info_t *info =
		    cm2_inference_info((cm2_inference_t)i);
		bool exercised = false, is_deferred = false;

		for (size_t s = 0; s < CM2_NITEMS(scenarios); s++)
			exercised |= strcmp(scenarios[s].inference,
			    info->name) == 0;
		exercised |= mask_marks(info->name, true);
		for (size_t d = 0; d < CM2_NITEMS(deferred); d++)
			is_deferred |= strcmp(deferred[d].inference,
			    info->name) == 0;
		if (array_records(info))
			TEST_CHECK(context, exercised != is_deferred,
			    "%s: %s", info->name, exercised ?
			    "both exercised and deferred" :
			    "neither exercised nor deferred with a reason");
		else
			TEST_CHECK(context, !exercised && !is_deferred,
			    "%s is recorded by %s, not by the array",
			    info->name, info->owner);
	}
}

static const test_case_t cases[] = {
	TEST_CASE(test_every_inference_is_covered),
	TEST_CASE(test_scenarios),
	TEST_CASE(test_mask_scenarios),
};

int
main(void)
{
	return (test_main("array_inferences", cases, CM2_NITEMS(cases)));
}

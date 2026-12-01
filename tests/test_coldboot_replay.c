/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Cold boot's own macroinstruction sequence, replayed on the machine:
 * the macroinstructions and host actions coldboot-paris performs, in its
 * order, issued through the native API.
 *
 * The test reads, at run time, the user's copies of
 *
 * - the cold-boot table coldboot-macros-6104.txt and its companion
 *   coldboot-scratch-values-6104.txt (research survey 22), from the
 *   directory CM2_COLDBOOT_FIXTURE_DIR names; each must have the SHA-256
 *   the survey records, since the host's part below is written for that
 *   table, line by line;
 * - CMOST 6.1.1's CM-2 image and its symbol file, from CM2_RUNTIME_DIR.
 *
 * Without both variables the replay is skipped with a message. Routine
 * names and dispatch codes come only from those files, and so do
 * argument values, except where host_rules[] computes one as the host
 * does; a use's routine is issued by its name, which the symbol file
 * resolves.
 *
 * The machine is the 8,192-processor CM-2 of tests/data/cm2-8k.conf,
 * or, for test_replay_gang(), the same machine grown to 65,536
 * processors on four ganged sequencers, with the same parts as
 * tools/frontend/conf/cm2-64k.conf, which the host attaches whole, or,
 * for test_replay_wtl3132() and test_replay_wtl3164(), the 8,192-processor
 * machine with WTL3132s or WTL3164s, replayed to the end of step 6,
 * booted with cm2_machine_boot() and run lenient, since cold boot rests on
 * recorded inferences. The replay then walks the table in order. A use
 * (kind M) is issued once per iteration through cm2_machine_issue(), and
 * the machine runs until the sequencer is back in the dispatch cycle's
 * wait with its input FIFO empty. A host action (kind H) is done through
 * the FEBI registers as the host does it: the restarts, step 6's reload,
 * step 8's dispatch-cycle rewrite and its hot-board register reads.
 *
 * The table describes the host program for a human reader, so the parts
 * that are host logic -- loops given in words, conditions, what the host
 * does with an answer and what a healthy machine answers -- are written
 * here, in host_rules[], keyed by table line number. They hold only
 * numbers and expressions over the table's own symbols (its header
 * defines CT0, SML, PML, MSK, OFF, LIM, RD, VPS, S, T32, V4, SRL, TOP),
 * the host symbols set_host_symbols() and restart() set, and the current
 * issue's fields; never a routine name or code.
 *
 * The replay ends at the first of: a modeled stop; an answer other than
 * the one a healthy machine of the configuration gives; a use that does
 * not return to the dispatch wait; a line the host part cannot perform;
 * or the table's end. The report gives, per cold-boot step, the uses run,
 * the answers and how they compare, where and why the replay ended, and
 * the inference record. The check passes when the replay reaches the
 * table's end, every answer as expected, and every fast-path set reaches
 * it at the same cycle and time with the same answers and the same
 * inference record.
 *
 * The snapshot-continue case saves the machine inside one use's routine
 * and between two uses, goes on with a machine restored from each
 * snapshot beside the saved one, every call made on both, and requires
 * the two to agree after every call and to save to equal snapshots, and
 * the saved replay to end as one never saved.
 *
 * Two variables explore past the end, for research and never in a
 * normal run: CM2_COLDBOOT_SKIP lists table lines (comma-separated) the
 * replay passes over, and CM2_COLDBOOT_EXPLORE=N replays up to N times,
 * each time also passing over the line the previous replay ended in, and
 * records mismatches without ending there. Skipped lines are not cold
 * boot, so an explored run only maps what lies beyond the end.
 */

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/array.h>
#include <cm2/assets.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/inference.h>
#include <cm2/inspect.h>
#include <cm2/machine.h>
#include <cm2/microcode.h>
#include <cm2/sha256.h>

#include "core/inspect_impl.h"
#include "core/machine_impl.h"
#include "febi/febi.h"
#include "sprint/sprint.h"
#include "support/coldboot_fixture.h"
#include "support/machine_drive.h"
#include "support/machine_pairs.h"
#include "support/seq_fixture.h"
#include "harness.h"

/* The table files, and the SHA-256 research survey 22 records for each. */
#define TABLE_FILE		"coldboot-macros-6104.txt"
#define TABLE_SHA256		"3fb0bed56610679759d29c67b141fca7" \
				"319ac57650550690172364ba84efb2f6"
#define SCRATCH_FILE		"coldboot-scratch-values-6104.txt"
#define SCRATCH_SHA256		"07cba3be7cd7c476fd71903bcedbab3f" \
				"6b1e6e9bfc7d17a638ffbcd9e0f284a6"

/* The image and symbol file below CM2_RUNTIME_DIR. */
#define IMAGE_FILE		"microcode-cm2/paris-ucode.cs"
#define SYMBOLS_FILE		"microcode-cm2/paris-ucode.mis"

/* A microcycle limit the replay never reaches. */
#define MICROCYCLES		UINT64_C(100000000000)

/*
 * Running a use until the core waits again: chunks of modeled time that
 * double from the first to the largest, up to the limit.
 */
#define IDLE_CHUNK_FIRST_NS	UINT64_C(2000)
#define IDLE_CHUNK_MAX_NS	UINT64_C(1000000)
#define IDLE_LIMIT_NS		UINT64_C(5000000000)

/*
 * The time-sharing register's reply to the host, bits 1:0, and its idle
 * value (manual 10.2, UCSR0 bits 28:27; manual 17). The register loads
 * from the Y-bus, the reading seq-time-share-from-y (manual 8.2's table;
 * research survey 27, finding 5).
 */
#define TIME_SHARE_REPLY	UINT64_C(3)
#define TIME_SHARE_IDLE		UINT64_C(1)

/*
 * The first address above the fixed low addresses, 0 to 19, through
 * which every start from 0 passes on its way to a dispatch cycle
 * (companion 4.4, 4.8).
 */
#define START_PATH_END		20

/* Bounds on the host's own tables. */
#define HOST_SYMBOLS_MAX	64
#define HOST_NAME_MAX		24
#define LOOPS_MAX		3
#define SCRATCH_ENTRIES_MAX	4096
#define SCRATCH_LINE_MAX	256
#define EXPLORE_RUNS_MAX	400

#define STEP_LAST		8	/* steps number 1 to 8 */

/* UCSR0 words of the host's restart (manual 10.3, 16.4). */
#define UCSR0_RUN		UINT32_C(0x001)
#define UCSR0_RESET_PULSE_HOLD	UINT32_C(0x1ce)
#define UCSR0_RESET_PULSE_RUN	UINT32_C(0x1cf)
#define UCSR0_DIAGNOSTIC	UINT32_C(0x008)
#define UCSR0_MASKS_SHIFT	6
#define UCSR0_REGISTER_2_MODE	UINT32_C(0x2000)

/*
 * The restart's flag argument (research survey 22, finding 3). Bit 0,
 * which makes the run-time library stop ignoring CM errors, writes no
 * register (research survey 47), so the replay has nothing to do for it.
 */
#define RESTART_DIAGNOSTIC	UINT32_C(0x02)	/* diagnostic mode */
#define RESTART_MASKS_SHIFT	2		/* bits 4:2, the masks */
#define RESTART_NO_START	UINT32_C(0x20)	/* leave it stopped */

/*
 * Step 6's reload: its line, and its two restarts, the first with every
 * error masked, in diagnostic mode and left stopped, the second with
 * every error masked and started.
 */
#define RELOAD_LINE		170
#define RELOAD_HALT_FLAGS	UINT32_C(0x3e)
#define RELOAD_START_FLAGS	UINT32_C(0x1c)

/*
 * The error masks the boot leaves in UCSR0: its start sets RUN with all
 * three (src/core/boot.c, the loader's start; manual 10.3).
 */
#define BOOT_ERROR_MASKS	(UINT32_C(7) << UCSR0_MASKS_SHIFT)

/*
 * The dispatch-cycle rewrite (manual 16.4, step 8; companion 3.12):
 * address 13 jumps through its literal, word 1 (bits 63:32), to one of
 * the dispatch cycles at 14 to 18; the image's own jumps to 16 (companion
 * 4.4); word 2 bit 24 is the parity bit (bit 88), which makes the 128
 * bits odd.
 */
#define DISPATCH_SELECT_ADDRESS	13
#define IMAGE_DISPATCH_TARGET	16
#define MICROWORD_LITERAL	1
#define MICROWORD_PARITY_WORD	2
#define MICROWORD_PARITY_BIT	UINT32_C(0x01000000)

/*
 * The BREAKPOINT bit, bit 70, word 2 bit 6: a word with it set holds the
 * core before it executes (companion 3.12). Only a test sets it.
 */
#define MICROWORD_BREAKPOINT_WORD 2
#define MICROWORD_BREAKPOINT_BIT UINT32_C(0x00000040)

/*
 * The dispatch codes the symbol file gives the six dispatch-cycle
 * routines, which addresses 14 to 19 jump to (companion 4.4). Their
 * places come from the symbol file at run time.
 */
#define DISPATCH_CYCLE_CODE_FIRST	51
#define DISPATCH_CYCLE_CODE_LAST	56

/* The line of step 8's dispatch-cycle rewrite. */
#define DISPATCH_CYCLE_LINE	296

/*
 * Step 5's upward chip probe on the 65,536-processor gang: its read's
 * line, the drain after it, which ends the bounded gang replay, and what
 * a healthy gang answers, 0x88 in both halves from boards 0 to 127 and
 * board 0's status register, 0x1000 on 64K bits, at chip select 0x1000.
 */
#define GANG_PROBE_READ_LINE	70
/*
 * The last line of step 6, after the FPU probe, the WTL3132's
 * initialization and the reload, where the replays on machines with
 * FPUs end.
 */
#define STEP6_LAST_LINE		193
/*
 * Step 6's WTL3132 initialization after the probe (line 162), and the
 * mode it sets, M3, M4, M5, M7, M8 and M10 [ARC61 tape 2, cm-optional
 * paris/hardware/sprint/f6100/wtl3132-init-uc.lisp; research survey 44,
 * finding 12].
 */
#define WTL3132_MODE_LINE	162
#define WTL3132_COLD_MODE	0x5b8
#define GANG_PROBE_LAST_LINE	71
/*
 * Step 4's memory clear (line 35), which the bounded gang replay passes
 * over: 16 rounds over every processor's memory, which without the packed
 * engine take far longer than the rest of the bounded replay.
 */
#define GANG_PROBE_SKIPPED_LINE	35
#define GANG_PROBE_READS	129	/* boards 0 to 128 */
#define GANG_PROBE_CHIP		UINT32_C(0x00880088)
#define GANG_PROBE_STATUS	UINT32_C(0x10001000)

/*
 * Nexus R0's fields the hot-board check uses (manual 3.3): the host's
 * HBUS port in bits 30:29, writing bit 30 breaking a claim; the access
 * field, the register in bits 27:26 and the claiming host in 25:24; one
 * 3-bit read port per host n at bit 12 + 3n, bit 2 of it "direct"; and
 * the ports, bits 23:0.
 */
#define NEXUS_R0_PORT_SHIFT	29
#define NEXUS_R0_PORT_MASK	UINT32_C(3)
#define NEXUS_R0_BREAK_CLAIM	UINT32_C(0x40000000)
#define NEXUS_R0_REGISTER_SHIFT	26
#define NEXUS_R0_CLAIM_SHIFT	24
#define NEXUS_R0_ACCESS		UINT32_C(0x0f000000)
#define NEXUS_R0_READ_SHIFT	12
#define NEXUS_R0_READ_WIDTH	3
#define NEXUS_R0_PORT_FIELD	UINT32_C(7)
#define NEXUS_R0_PORT_DIRECT	UINT32_C(4)
#define NEXUS_R0_PORTS		UINT32_C(0x00ffffff)
/* Sequencer x's 3-bit write port at bit 3x: the host, bit 2 "disable". */
#define NEXUS_R0_WRITE_WIDTH	3
#define NEXUS_R0_WRITE_DISABLE	UINT32_C(4)
/*
 * The host the replay drives, the machine's one FEBI unit, and the
 * unused host the loader parks the other sequencers at while it writes
 * one sequencer's register 2.
 */
#define REPLAY_HOST		0u
#define REPLAY_UNUSED_HOST	1u
#define NEXUS_R0_CHECKED	UINT32_C(0x1fffffff)	/* the loader's */
#define NEXUS_R3		3

/*
 * The thermal warnings the hot-board check logs: status register 1 bits
 * 16 (the sequencer) and 17 (its buffer board), and Nexus R3 bits 12, 13
 * and 14 (transceiver boards 2 and 1, the Nexus) (manual 3.3, 8.5;
 * research survey 47).
 */
#define UCSR1_THERMAL		UINT32_C(0x00030000)
#define NEXUS_R3_THERMAL	UINT32_C(0x00007000)

/*
 * Each memory size: the memory probe's answer, which the host keeps as
 * MSK (manual 16.4's table), and register 2's memory code (manual 10.3).
 */
static const struct {
	uint32_t	memory_bits;	/* per processor */
	uint64_t	probe_answer;
	uint32_t	memory_code;
} memory_sizes[] = {
	{ 65536, 0x40, 0 },
	{ 262144, 0x100, 1 },
	{ 1048576, 0x400, 2 },
};

/* One FEBI register write of the host's restart. */
typedef struct host_write {
	uint32_t	offset;
	uint32_t	value;
} host_write_t;

/* Register 2's fields (manual 10.3). */
#define REG2_SIZE_SHIFT		2
#define REG2_PER_SEQ_SHIFT	5
#define REG2_MEMORY_SHIFT	8

/* What a host action line does. */
typedef enum host_action {
	HOST_USE,		/* an M line: issue it */
	HOST_RESTART,		/* reset and start from 0 */
	HOST_COMPUTE,		/* host arithmetic only: the after list */
	HOST_CHECK_CSR,		/* no HBUS timeout or FEBI error remains */
	HOST_RELOAD,		/* download the image again */
	HOST_DISPATCH_CYCLE,	/* stop, rewrite address 13, start from 0 */
	HOST_HOT_BOARDS		/* the host registers' thermal warnings */
} host_action_t;

/*
 * The host's part of one table line. Every string is an expression, or
 * a list of "NAME=EXPR" separated by ';', over the table's symbols, the
 * host flags, the current issue's fields (a field's '-' written '_'),
 * the loop variables and, in answer and expect, W, the answer word.
 *
 * - loop: the line, or with body > 1 the body of that many lines from
 *   it, runs once for each value of loop_var from loop_first while below
 *   loop_end, in steps of loop_step (1 when 0), and ends early after an
 *   iteration in which until is nonzero.
 * - when: the line is issued only when nonzero.
 * - defines: fields set before the values column's are read, which
 *   replace its words for those fields, and which its expressions see.
 * - reads: one answer word comes back per issue; answer then sets host
 *   symbols and expect is what a healthy machine meets.
 * - after: host symbols set once the line or body is done, whether its
 *   condition let it issue or not; after_expect is what a healthy
 *   machine meets then.
 *
 * A body rule (body > 1) describes the loop alone: it takes only the
 * loop fields, until, after and after_expect. Since the rule of the
 * body's first line is the body's, that line runs without a rule of its
 * own; the body's later lines use their own rules. test_host_rules()
 * holds the rules to this and to one rule per line, in table order.
 */
typedef struct host_rule {
	uint32_t	 seq;
	host_action_t	 action;
	uint32_t	 restart_flags;
	uint32_t	 dispatch_target;	/* where address 13 jumps */
	uint32_t	 body;
	char		 loop_var;
	const char	*loop_first;
	const char	*loop_end;
	uint32_t	 loop_step;
	const char	*until;
	const char	*when;
	const char	*defines;
	bool		 reads;
	bool		 scratch_table;	/* one issue per companion entry */
	const char	*answer;
	const char	*expect;
	const char	*after;
	const char	*after_expect;
} host_rule_t;

/* Shorthands for the rules that recur. */
#define RESTART(line, flags)						\
	{ .seq = (line), .action = HOST_RESTART, .restart_flags = (flags) }
/* An answer read and ignored, as the host does after draining. */
#define DRAIN(line)		{ .seq = (line), .reads = true }
/*
 * A memory clear's answer: its end address, the word count plus the
 * start address (manual Appendix E), the two fields the table's layout
 * calls NWORDS and START-MADDR.
 */
#define CLEAR_END(line, condition)					\
	{ .seq = (line), .when = (condition), .reads = true,		\
	    .expect = "W==NWORDS+START_MADDR" }
/* SPRINT's configuration register as read: its halves swapped. */
#define READ_V4(line, condition)					\
	{ .seq = (line), .when = (condition), .reads = true,		\
	    .answer = "V4=((W<<16)|(W>>16))&0xffffffff" }
/* The memory-size code of SPRINT's configuration register. */
#define SPRINT_SIZE(line, condition)					\
	{ .seq = (line), .when = (condition),				\
	    .defines = "M=MSK==0x40?0:(MSK==0x100?0x80:0x100)" }
#define ONLY_WHEN(line, condition)	{ .seq = (line), .when = (condition) }

/*
 * The host's part of the 6.1.04 cold-boot table, line by line, from the
 * table's own words and manual 16.4. Lines not listed are plain uses.
 */
static const host_rule_t host_rules[] = {
	/* Step 3. */
	RESTART(1, 0x1c),

	/* Step 4: RUG registers 3 to 14, then the memory clear. */
	{ .seq = 19, .loop_var = 'r', .loop_first = "3", .loop_end = "15" },
	CLEAR_END(35, NULL),
	{ .seq = 40, .loop_var = 'r', .loop_first = "3", .loop_end = "15" },
	DRAIN(65),
	RESTART(66, 0x1c),

	/*
	 * Step 5, the chip probe: boards from 0 until one answers 0x88,
	 * which gives OFF; then boards from OFF/32 to 128 while they answer,
	 * which gives LIM. No answer at all fails cold boot.
	 */
	{ .seq = 67, .body = 2, .loop_var = 'b', .loop_first = "0",
	    .loop_end = "128", .until = "FOUND", .after = "OFF=b*32",
	    .after_expect = "FOUND&&OFF==FIRST_CHIP" },
	{ .seq = 68, .reads = true, .answer = "FOUND=(W&0xffff)==0x88" },
	{ .seq = 69, .body = 2, .loop_var = 'b', .loop_first = "OFF/32",
	    .loop_end = "129", .until = "!FOUND",
	    .after = "LIM=(FOUND?4096:b*32)-OFF",
	    .after_expect = "LIM==CHIPS" },
	{ .seq = 70, .reads = true, .answer = "FOUND=(W&0xffff)==0x88" },
	DRAIN(71),
	RESTART(72, 0x1c),

	/* The memory probe, its answers ORed over the boards. */
	{ .seq = 76, .loop_var = 'c', .loop_first = "OFF",
	    .loop_end = "OFF+LIM", .loop_step = 32, .reads = true,
	    .answer = "PROBE=PROBE|(W&0xffff)",
	    .after = "MSK=PROBE==0x40?0x40:(PROBE==0x400?0x400:0x100);"
	    "PML=MSK*1024", .after_expect = "PROBE==PROBE_EXPECTED" },
	DRAIN(77),
	RESTART(78, 0x1c),
	{ .seq = 82, .loop_var = 'k', .loop_first = "0",
	    .loop_end = "PML/0x10000", .reads = true,
	    .expect = "W==NWORDS+START_MADDR" },
	/*
	 * The machine's globals: the router dimensions RD, the VP size,
	 * and the NEWS x and y address lengths X and Y that step 7 writes
	 * to scratch RAM. The host takes the grid of 2^PB processors, PB
	 * the bits of the processor count, from two tables of x and y
	 * dimension limits indexed by PB, and X and Y are the bits of each
	 * limit. The tables give 2^X * 2^Y = 2^PB at every index, so Y is
	 * PB - X, and X runs 0 1 2 2 2 3 3 4 4 4 5 6 6 6 7 7 7 for PB 0
	 * to 16 [ARC611 cm-runtime-6104/etc.sun4/coldboot-paris, the
	 * x and y dimension-limit tables its cube-to-x-y translation reads,
	 * read as data; the lengths taken with its how-many-bits function;
	 * the walk is docs/research-survey.md 46].
	 */
	{ .seq = 83, .action = HOST_COMPUTE,
	    .after = "RD=bitlength(LIM-1);VPS=(PML-SML)&~15;"
	    "PB=bitlength(LIM*16-1);X=PB<=2?PB:(PB<=4?2:(PB<=6?3:"
	    "(PB<=9?4:(PB==10?5:(PB<=13?6:7)))));Y=PB-X" },

	/* Step 6: SPRINT, its revision, the FPU probe and the reload. */
	{ .seq = 88, .action = HOST_COMPUTE },
	READ_V4(93, NULL),
	SPRINT_SIZE(94, NULL),
	READ_V4(96, NULL),
	CLEAR_END(98, NULL),
	ONLY_WHEN(104, "NTRANSPOSERS>3"),
	{ .seq = 111, .reads = true,
	    .answer = "NTRANSPOSERS=(W&0xffff)!=0?3:4",
	    .expect = "((W&0xffff)!=0?3:4)==TRANSPOSERS_EXPECTED" },
	CLEAR_END(113, NULL),
	/*
	 * The FPU probe's answers: a node that fails a round trip makes the
	 * answer nonzero, so a healthy machine fails the WTL3132's unless it
	 * has WTL3132s and the WTL3164's unless it has WTL3164s.
	 */
	{ .seq = 128, .reads = true, .answer = "F3132=F3132|(W!=0)",
	    .expect = "(W!=0)==(HAS3132==0)" },
	{ .seq = 130, .when = "F3132==0", .reads = true,
	    .answer = "F3132=F3132|(W!=0)",
	    .expect = "(W!=0)==(HAS3132==0)" },
	{ .seq = 139, .reads = true, .answer = "F3164=F3164|(W!=0)",
	    .expect = "(W!=0)==(HAS3164==0)" },
	{ .seq = 141, .when = "F3164==0", .reads = true,
	    .answer = "F3164=F3164|(W!=0)",
	    .expect = "(W!=0)==(HAS3164==0)" },
	{ .seq = 143, .when = "F3164==0", .reads = true,
	    .answer = "F3164=F3164|(W!=0)",
	    .expect = "(W!=0)==(HAS3164==0)",
	    .after = "W3132=F3132==0&&F3164!=0;W3164=F3132!=0&&F3164==0;"
	    "MIXED=F3132!=0&&F3164!=0" },
	READ_V4(148, NULL),
	SPRINT_SIZE(149, NULL),
	READ_V4(151, NULL),
	CLEAR_END(153, NULL),
	ONLY_WHEN(159, "NTRANSPOSERS>3"),
	ONLY_WHEN(162, "W3132"),
	CLEAR_END(163, "W3132"),
	ONLY_WHEN(164, "W3132"),
	ONLY_WHEN(165, "W3132"),
	ONLY_WHEN(166, "W3132"),
	/* A CM-2 sequencer lacks the change, so the test answers nonzero. */
	{ .seq = 167, .reads = true, .answer = "CM3P=W==0", .expect = "W!=0" },
	/* The CM-2 primary layout is loaded: reload for CM-200 or WTL3164. */
	{ .seq = 168, .action = HOST_COMPUTE,
	    .after = "RELOAD=CM3P!=0||W3164!=0" },
	{ .seq = 169, .when = "RELOAD", .reads = true },
	{ .seq = 170, .action = HOST_RELOAD, .when = "RELOAD" },
	ONLY_WHEN(171, "RELOAD"), ONLY_WHEN(172, "RELOAD"),
	ONLY_WHEN(173, "RELOAD"), ONLY_WHEN(174, "RELOAD"),
	READ_V4(175, "RELOAD"),
	SPRINT_SIZE(176, "RELOAD"),
	ONLY_WHEN(177, "RELOAD"),
	READ_V4(178, "RELOAD"),
	ONLY_WHEN(179, "RELOAD"),
	CLEAR_END(180, "RELOAD"),
	ONLY_WHEN(181, "RELOAD"), ONLY_WHEN(182, "RELOAD"),
	ONLY_WHEN(183, "RELOAD"), ONLY_WHEN(184, "RELOAD"),
	ONLY_WHEN(185, "RELOAD"),
	ONLY_WHEN(186, "RELOAD&&NTRANSPOSERS>3"),
	ONLY_WHEN(187, "RELOAD"), ONLY_WHEN(188, "RELOAD"),
	ONLY_WHEN(189, "RELOAD&&W3132"),
	CLEAR_END(190, "RELOAD&&W3132"),
	ONLY_WHEN(191, "RELOAD&&W3132"), ONLY_WHEN(192, "RELOAD&&W3132"),
	ONLY_WHEN(193, "RELOAD&&W3132"),

	/* Step 7: scratch values, errors, router and self-addresses. */
	{ .seq = 195, .scratch_table = true },
	/* The buffer-board flag: processors per sequencer coded 0. */
	{ .seq = 208, .defines = "VALUE=((REG2>>5)&3)==0" },
	READ_V4(210, NULL),
	READ_V4(215, NULL),
	DRAIN(217),
	RESTART(218, 0x01),
	{ .seq = 221, .defines = "DATA=((1<<(12-RD))-1)<<RD" },
	{ .seq = 226, .body = 10, .loop_var = 'i', .loop_first = "0",
	    .loop_end = "RD" },
	{ .seq = 231, .defines = "FLIP0=(i&1?0xff:0)|(i&2?0xff00:0);"
	    "FLIP1=(i&4?0xff:0)|(i&8?0xff00:0)" },
	{ .seq = 241, .body = 5, .loop_var = 'j', .loop_first = "0",
	    .loop_end = "4" },
	{ .seq = 242, .defines = "FLIP0=(j==0?0xff:0)|(j==1?0xff00:0);"
	    "FLIP1=(j==2?0xff:0)|(j==3?0xff00:0)" },
	ONLY_WHEN(254, "bitcount(OFF)&1"),

	/* Step 8: scratch-RAM size, IMPs and the checks. */
	{ .seq = 275, .action = HOST_COMPUTE },
	{ .seq = 277, .loop_var = 's', .loop_first = "0", .loop_end = "1",
	    .reads = true, .answer = "SRL=(W&0xffff)==0xffff?0x10000:0x4000",
	    .expect = "(W&0xffff)==SCRATCH_ANSWER_EXPECTED" },
	{ .seq = 278, .action = HOST_COMPUTE, .after = "TOP=SRL-284" },
	{ .seq = 281, .loop_var = 'b', .loop_first = "OFF/32",
	    .loop_end = "LIM/32" },
	READ_V4(287, NULL),
	DRAIN(295),
	/* Dispatch cycle 1: the table writes word 1 as 0xf. */
	{ .seq = 296, .action = HOST_DISPATCH_CYCLE, .dispatch_target = 15 },
	{ .seq = 297, .action = HOST_HOT_BOARDS },
	{ .seq = 298, .loop_var = 'b', .loop_first = "OFF/32",
	    .loop_end = "(OFF+LIM)/32", .reads = true,
	    .expect = "(W&0x100)==0" },
	{ .seq = 301, .reads = true, .expect = "(W&0xffff)==ERROR_WRITTEN" },
	{ .seq = 302, .action = HOST_CHECK_CSR },
};

/* One companion entry: a scratch-RAM location and its value. */
typedef struct scratch_entry {
	uint32_t	location;
	uint32_t	value;
} scratch_entry_t;

typedef struct scratch_table {
	scratch_entry_t	*entry;
	size_t		 count;
} scratch_table_t;

/* The inputs, read once per process. */
typedef struct replay_inputs {
	coldboot_fixture_t	 table;
	scratch_table_t		 scratch;
	cm2_symbols_t		*symbols;
	cm2_input_t		 image_input;	/* image's bytes */
	cm2_cs_image_t		 image;		/* the words downloaded */
	char			 image_path[PATH_MAX];
	bool			 loaded;
	bool			 skipped;	/* a variable is unset */
	bool			 failed;	/* a file did not load */
} replay_inputs_t;

/* How a replay ended. */
typedef enum replay_end {
	REPLAY_COMPLETE,	/* the table's end */
	REPLAY_STOPPED,		/* a modeled stop */
	REPLAY_MISMATCH,	/* what a healthy machine does not do */
	REPLAY_TIMEOUT,		/* a use did not return to the wait */
	REPLAY_HOST_GAP,	/* a line the host part cannot perform */
	REPLAY_FAILED,		/* an API call failed */
	REPLAY_RESTORED_DIFFERS	/* a restored machine disagreed */
} replay_end_t;

static const char *const replay_end_names[] = {
	[REPLAY_COMPLETE] = "completed",
	[REPLAY_STOPPED] = "modeled stop",
	[REPLAY_MISMATCH] = "mismatch",
	[REPLAY_TIMEOUT] = "no return to the dispatch wait",
	[REPLAY_HOST_GAP] = "line not replayed",
	[REPLAY_FAILED] = "API failure",
	[REPLAY_RESTORED_DIFFERS] = "the restored machine differs",
};

/* What a replay runs after the boot. */
typedef enum replay_scope {
	REPLAY_SCOPE_TABLE,	/* the whole table */
	REPLAY_SCOPE_RELOAD,	/* step 6's reload alone */
	REPLAY_SCOPE_GANG,	/* the whole table on the 64K gang */
	REPLAY_SCOPE_GANG_PROBE, /* the gang up to step 5's chip probe */
	REPLAY_SCOPE_WTL3132,	/* the 8K machine with WTL3132s, to step 6 */
	REPLAY_SCOPE_WTL3164,	/* the 8K machine with WTL3164s, to step 6 */
	REPLAY_SCOPES
} replay_scope_t;

/* What became of one table line. */
typedef enum line_state {
	LINE_NOT_REACHED,
	LINE_DONE,		/* every iteration issued or performed */
	LINE_NOT_ISSUED,	/* its condition was false */
	LINE_SKIPPED,		/* CM2_COLDBOOT_SKIP or exploration */
	LINE_ENDED		/* the replay ended in it */
} line_state_t;

/* The answers of one line. */
typedef struct line_answers {
	char		first_mismatch[160];	/* while exploring */
	uint64_t	count;
	uint64_t	as_expected;
	uint64_t	mismatched;
	uint32_t	first;		/* the first answer word */
	uint32_t	last;
} line_answers_t;

typedef struct line_record {
	line_answers_t	answers;
	uint64_t	issues;
	line_state_t	state;
} line_record_t;

/* A host symbol: the table's, the host flags and the expectations. */
typedef struct host_symbol {
	char		name[HOST_NAME_MAX];
	uint64_t	value;
} host_symbol_t;

/* A loop variable in force. */
typedef struct loop_binding {
	uint64_t	value;
	char		variable;
} loop_binding_t;

/* Where a use's iterations come from. */
typedef enum iteration_source {
	ITERATE_GROUPS,		/* once per ", then " group, usually one */
	ITERATE_COUNTER,	/* a variable from first in steps */
	ITERATE_LIST,		/* a variable over the values column's list */
	ITERATE_SCRATCH		/* a and v over the companion entries */
} iteration_source_t;

typedef struct iteration_plan {
	iteration_source_t	source;
	uint64_t		first;
	uint64_t		step;
	uint64_t		count;
	char			variable;
} iteration_plan_t;

/* The end of a replay; all but the text is compared across fast paths. */
typedef struct replay_outcome {
	char		message[CM2_ERROR_MESSAGE_MAX + 128];
	char		where[64];	/* the loop values at the end */
	uint64_t	stop_cycle;
	uint64_t	issues;
	uint64_t	answers_hash;	/* every answer word, folded in order */
	uint64_t	waits_hash;	/* microcycles and time at each wait */
	uint64_t	waits;
	uint64_t	microcycles;	/* run by the end */
	uint64_t	now_ns;
	uint64_t	state_digest;	/* the machine's, memory included */
	uint64_t	mismatches;	/* recorded without ending, exploring */
	cm2_inference_record_t inferences;	/* the machine's, at the end */
	replay_end_t	end;
	uint32_t	end_seq;	/* 0: outside any line */
	uint32_t	stop_code;
} replay_outcome_t;

/* Where a snapshot-continue replay saves (test_replay_continue()). */
typedef enum save_point {
	SAVE_INSIDE,		/* inside a use's routine */
	SAVE_BETWEEN,		/* in the dispatch wait between two uses */
	SAVE_POINTS
} save_point_t;

static const char *const save_point_names[] = {
	[SAVE_INSIDE] = "inside a use's routine",
	[SAVE_BETWEEN] = "between two uses",
};

/* One replay in progress. */
typedef struct replay {
	replay_outcome_t		 outcome;
	coldboot_fields_t		 fields;	/* the issue's */
	host_symbol_t			 symbol[HOST_SYMBOLS_MAX];
	loop_binding_t			 loop[LOOPS_MAX];
	cm2_inference_record_t		 boot_inferences;
	cm2_seq_identity_t		 boot_store;	/* as booted */
	cm2_layout_t			 store_layout;	/* last downloaded */
	const replay_inputs_t		*inputs;
	cm2_config_t			 config;	/* the machine's */
	cm2_machine_t			*m;
	line_record_t			*lines;		/* by seq - 1 */
	const bool			*skip;	/* by seq - 1, or NULL */
	uint32_t			 last_seq; /* the last line; 0: all */
	cm2_fastpath_set_t		 fastpaths;
	uint64_t			 answer;	/* W */
	/* The uses issued, each one macroinstruction on every sequencer. */
	uint64_t			 macros;
	size_t				 symbols;
	size_t				 loops;
	bool				 answer_bound;
	bool				 exploring;	/* mismatches go on */
	bool				 ended;
	uint32_t			 error_masks;	/* UCSR0's, last set */
	/* Attached to the array at the machine's creation, or NULL. */
	const cm2_array_trace_sink_t	*sink;
	/*
	 * A snapshot-continue replay's (test_replay_continue()): where it
	 * saves, the use at or after which it saves inside a routine and
	 * the wait at which it saves between two, 0 for none; the saves
	 * made at each point; the machine restored at the last save, NULL
	 * before the first, which takes every call the walk makes on m
	 * from then on and must answer it as m does; the point it was
	 * saved at; and the calls mirrored on the machine restored at each
	 * point.
	 */
	uint64_t			 save_inside_issue;
	uint64_t			 save_between_wait;
	uint32_t			 saves[SAVE_POINTS];
	cm2_machine_t			*restored;
	save_point_t			 restored_at;
	uint64_t			 mirrored_calls[SAVE_POINTS];
} replay_t;

static replay_inputs_t	inputs;
/*
 * The gang of REPLAY_SCOPE_GANG: 65,536 processors on four sequencers,
 * attached whole from host 0, with the 8K machine's other parts.
 */
static const cm2_partition_t gang_partition = { 65536, 4 };
/*
 * The default fast-path set's outcome of each scope, which every other
 * set's must equal.
 */
static replay_outcome_t	reference_outcome[REPLAY_SCOPES];
static bool		reference_outcome_set[REPLAY_SCOPES];

static bool	load_inputs(test_context_t *context);
static void	free_inputs(void);
static bool	read_input(test_context_t *context, const char *variable,
		    const char *file, cm2_input_role_t role,
		    const char *expected_hex, cm2_input_t *input);
static bool	scratch_column(char **pos, int base, uint64_t *value);
static bool	parse_scratch_table(const char *bytes, size_t length,
		    scratch_table_t *table, cm2_error_t *error);
static bool	parse_skip_list(test_context_t *context, const char *text,
		    bool *skip, size_t count);
static replay_t	*replay_new(test_context_t *context,
		    cm2_fastpath_set_t fastpaths, const bool *skip);
static void	replay_destroy(replay_t *r);
static bool	replay_run(test_context_t *context, replay_t *r,
		    replay_scope_t scope);
static bool	replay_finish(test_context_t *context, replay_t *r);
static void	run_reload_alone(replay_t *r);
static bool	replay_start(replay_t *r);
static void	set_host_symbols(replay_t *r);
static void	run_lines(replay_t *r);
static void	run_body(replay_t *r, const coldboot_line_t *first,
		    const host_rule_t *rule);
static void	run_line(replay_t *r, const coldboot_line_t *line,
		    const host_rule_t *rule, bool in_body);
static bool	plan_iterations(replay_t *r, const coldboot_line_t *line,
		    const host_rule_t *rule, bool in_body,
		    iteration_plan_t *plan);
static bool	bind_iteration(replay_t *r, const coldboot_line_t *line,
		    const iteration_plan_t *plan, uint64_t n, size_t *group);
static void	run_host_action(replay_t *r, const coldboot_line_t *line,
		    const host_rule_t *rule);
static void	check_macroinstructions(replay_t *r,
		    const coldboot_line_t *line, bool issued, uint16_t code);
static void	issue_use(replay_t *r, const coldboot_line_t *line,
		    const host_rule_t *rule, size_t group);
static void	restart(replay_t *r, const coldboot_line_t *line,
		    uint32_t flags);
static bool	start_from_0(replay_t *r, const coldboot_line_t *line,
		    uint32_t masks);
static bool	restart_writes(replay_t *r, const coldboot_line_t *line,
		    uint32_t memory_code, uint32_t masks, uint32_t diagnostic);
static uint32_t	loader_register_2(const cm2_config_t *config, uint32_t n,
		    uint32_t memory_code);
static bool	write_registers_2(replay_t *r, const coldboot_line_t *line,
		    uint32_t memory_code);
static bool	write_register_2(replay_t *r, const coldboot_line_t *line,
		    uint32_t register_2);
static void	reload(replay_t *r, const coldboot_line_t *line);
static void	set_dispatch_cycle(replay_t *r, const coldboot_line_t *line,
		    uint32_t target);
static bool	read_microword(replay_t *r, const coldboot_line_t *line,
		    uint32_t address, cm2_microword_t *word);
static bool	write_microword(replay_t *r, const coldboot_line_t *line,
		    uint32_t address, const cm2_microword_t *word);
static bool	microword_parity_odd(const cm2_microword_t *word);
static void	check_store(replay_t *r, const coldboot_line_t *line,
		    uint32_t dispatch);
static void	check_hot_boards(replay_t *r, const coldboot_line_t *line);
static void	check_status_registers_1(replay_t *r,
		    const coldboot_line_t *line);
static bool	read_nexus_register(replay_t *r, const coldboot_line_t *line,
		    uint32_t n, uint32_t *value);
static uint32_t	nexus_host_port(uint32_t r0);
static bool	nexus_read_r0(replay_t *r, const coldboot_line_t *line,
		    uint32_t *r0);
static bool	nexus_write_r0(replay_t *r, const coldboot_line_t *line,
		    uint32_t value, uint32_t mask);
static bool	hbus_clean(replay_t *r, const coldboot_line_t *line);
static void	record_answer(replay_t *r, const coldboot_line_t *line,
		    uint32_t word);
static void	tally_answers(replay_t *r, const coldboot_line_t *line,
		    uint64_t words, bool healthy);
static void	run_to_wait(replay_t *r, const coldboot_line_t *line);
static bool	core_waiting(replay_t *r, const coldboot_line_t *line,
		    uint64_t *address);
static bool	in_dispatch_cycle(const replay_t *r, uint64_t address);
static void	fold_wait(replay_t *r);
static bool	seq_register(replay_t *r, const coldboot_line_t *line,
		    const char *name, uint32_t index, uint64_t *value);
static bool	store_identity(replay_t *r, const coldboot_line_t *line,
		    cm2_seq_identity_t *store);
static void	start_into_loop(test_context_t *context, uint32_t loop);
static bool	halt_core(replay_t *r, uint32_t *ucsr0);
static bool	read_answer(replay_t *r, const coldboot_line_t *line,
		    uint32_t *word);
static void	check_answer(replay_t *r, const coldboot_line_t *line,
		    const host_rule_t *rule, uint32_t word);
static void	check_output_drained(replay_t *r,
		    const coldboot_line_t *line);
static bool	machine_write(replay_t *r, const coldboot_line_t *line,
		    uint32_t offset, uint32_t value);
static bool	machine_writes(replay_t *r, const coldboot_line_t *line,
		    const host_write_t *writes, size_t count);
static bool	machine_read(replay_t *r, const coldboot_line_t *line,
		    uint32_t offset, uint32_t *value);
static bool	machine_issue(replay_t *r, const coldboot_line_t *line,
		    const uint32_t *args, size_t nargs, size_t *pushed,
		    bool *dropped, cm2_machine_reply_t *reply);
static bool	machine_run(replay_t *r, const coldboot_line_t *line,
		    uint64_t ns, cm2_machine_run_t *run);
static void	replay_machine_params(const replay_t *r,
		    cm2_machine_params_t *params);
static bool	saves_inside_now(const replay_t *r,
		    const coldboot_line_t *line);
static void	continue_from_snapshot(replay_t *r,
		    const coldboot_line_t *line, save_point_t point);
static bool	mirror_issue(replay_t *r, const coldboot_line_t *line,
		    const uint32_t *args, size_t nargs, size_t pushed,
		    bool dropped, const cm2_machine_reply_t *reply);
static bool	mirror_run(replay_t *r, const coldboot_line_t *line,
		    uint64_t ns, cm2_machine_run_t run);
static bool	mirror_access(replay_t *r, const coldboot_line_t *line,
		    bool write, uint32_t offset, uint32_t value,
		    const cm2_machine_reply_t *reply);
static bool	mirror_agrees(replay_t *r, const coldboot_line_t *line,
		    const char *call, cm2_status_t status,
		    const cm2_error_t *error, bool answered_alike);
static bool	replies_equal(const cm2_machine_reply_t *a,
		    const cm2_machine_reply_t *b);
static void	end_with_stop(replay_t *r, const coldboot_line_t *line);
static void	end_replay(replay_t *r, replay_end_t end,
		    const coldboot_line_t *line, const char *format, ...)
		    CM2_PRINTFLIKE(4, 5);
static void	mismatch(replay_t *r, const coldboot_line_t *line,
		    const char *format, ...) CM2_PRINTFLIKE(3, 4);
static bool	eval(replay_t *r, const coldboot_line_t *line,
		    const char *expr, uint64_t *value);
static bool	assign_list(replay_t *r, const coldboot_line_t *line,
		    const char *list, bool to_fields);
static bool	host_set(replay_t *r, const char *name, uint64_t value);
static bool	push_loop(replay_t *r, const coldboot_line_t *line,
		    char variable);
static bool	replay_lookup(void *self, const char *name, size_t length,
		    uint64_t *value);
static const host_rule_t *find_rule(uint32_t seq);
static void	describe_loops(const replay_t *r, char *text, size_t size);
static void	print_report(replay_t *r, const char *label);
static void	print_steps(const replay_t *r);
static void	print_answers(const replay_t *r);
static void	print_inferences(replay_t *r);
static bool	rule_reads_residue(const host_rule_t *rule);
static bool	finish_rule(replay_t *r, const coldboot_line_t *line,
		    const host_rule_t *rule);
static bool	outcomes_equal(const replay_outcome_t *a,
		    const replay_outcome_t *b);
static replay_t	*replay_lenient(test_context_t *context,
		    cm2_fastpath_set_t fastpaths, const bool *skip,
		    replay_scope_t scope);
static bool	replay_reference(test_context_t *context, const bool *skip,
		    replay_scope_t scope);
static void	check_reference(test_context_t *context, const replay_t *r,
		    const bool *skip, replay_scope_t scope);

/* --- Inputs ------------------------------------------------------------- */

/*
 * The table, its companion, the symbol file and the image's path, each
 * table file checked against the digest the host part is written for.
 * False, with the replay skipped or a check failed, otherwise.
 */
static bool
load_inputs(test_context_t *context)
{
	cm2_input_t table_input, scratch_input, symbols_input;
	cm2_input_t *image_input = &inputs.image_input;
	const char *fixture_dir, *runtime_dir;
	cm2_error_t error = { 0 };
	bool ok = false;

	if (inputs.loaded)
		return (true);
	if (inputs.skipped || inputs.failed)
		return (false);
	fixture_dir = getenv("CM2_COLDBOOT_FIXTURE_DIR");
	runtime_dir = getenv("CM2_RUNTIME_DIR");
	if (fixture_dir == NULL || fixture_dir[0] == '\0' ||
	    runtime_dir == NULL || runtime_dir[0] == '\0') {
		printf("coldboot_replay: replay skipped: "
		    "CM2_COLDBOOT_FIXTURE_DIR and CM2_RUNTIME_DIR must both "
		    "be set\n");
		inputs.skipped = true;
		return (false);
	}

	/* A failure on any path below is reported once, not per case. */
	inputs.failed = true;
	if (!TEST_REQUIRE(context, snprintf(inputs.image_path, PATH_MAX,
	    "%s/%s", runtime_dir, IMAGE_FILE) < PATH_MAX,
	    "CM2_RUNTIME_DIR is too long"))
		return (false);

	if (!read_input(context, "CM2_COLDBOOT_FIXTURE_DIR", TABLE_FILE,
	    CM2_INPUT_RECORDED, TABLE_SHA256, &table_input))
		return (false);
	if (!read_input(context, "CM2_COLDBOOT_FIXTURE_DIR", SCRATCH_FILE,
	    CM2_INPUT_RECORDED, SCRATCH_SHA256, &scratch_input)) {
		cm2_input_free(&table_input);
		return (false);
	}
	if (!read_input(context, "CM2_RUNTIME_DIR", SYMBOLS_FILE,
	    CM2_INPUT_SYMBOL_FILE, NULL, &symbols_input)) {
		cm2_input_free(&scratch_input);
		cm2_input_free(&table_input);
		return (false);
	}
	if (!read_input(context, "CM2_RUNTIME_DIR", IMAGE_FILE,
	    CM2_INPUT_CONTROL_STORE_IMAGE, NULL, image_input)) {
		cm2_input_free(&symbols_input);
		cm2_input_free(&scratch_input);
		cm2_input_free(&table_input);
		return (false);
	}

	ok = TEST_REQUIRE_STATUS(context, coldboot_fixture_parse(
	    (const char *)table_input.bytes, table_input.identity.size,
	    &inputs.table, &error), CM2_OK, &error);
	if (ok)
		ok = TEST_REQUIRE(context, parse_scratch_table(
		    (const char *)scratch_input.bytes,
		    scratch_input.identity.size, &inputs.scratch, &error),
		    "%s: %s", SCRATCH_FILE, error.message);
	if (ok)
		ok = TEST_REQUIRE_STATUS(context, cm2_symbols_parse(
		    symbols_input.bytes, symbols_input.identity.size,
		    &inputs.symbols, &error), CM2_OK, &error);
	if (ok)
		ok = TEST_REQUIRE_STATUS(context, cm2_cs_image_parse(
		    image_input->bytes, image_input->identity.size,
		    &inputs.image, &error), CM2_OK, &error);
	cm2_input_free(&symbols_input);
	cm2_input_free(&scratch_input);
	cm2_input_free(&table_input);
	if (!ok)
		free_inputs();
	inputs.failed = !ok;
	inputs.loaded = ok;
	return (ok);
}

/* Release what load_inputs() parsed; an empty set is accepted. */
static void
free_inputs(void)
{
	coldboot_fixture_free(&inputs.table);
	free(inputs.scratch.entry);
	inputs.scratch.entry = NULL;
	inputs.scratch.count = 0;
	cm2_symbols_free(inputs.symbols);
	inputs.symbols = NULL;
	cm2_input_free(&inputs.image_input);
	bzero(&inputs.image, sizeof(inputs.image));
}

/*
 * One file below a directory variable, read once through
 * cm2_input_load(); its digest must be expected_hex when that is not
 * NULL.
 */
static bool
read_input(test_context_t *context, const char *variable, const char *file,
    cm2_input_role_t role, const char *expected_hex, cm2_input_t *input)
{
	cm2_input_request_t request = {
		.role = role,
		.max_bytes = role == CM2_INPUT_SYMBOL_FILE ?
		    CM2_SYMBOLS_MAX_BYTES :
		    role == CM2_INPUT_CONTROL_STORE_IMAGE ?
		    CM2_CS_IMAGE_MAX_BYTES : COLDBOOT_FILE_MAX_BYTES,
		.fastpaths = cm2_fastpath_set_default(),
	};
	char path[PATH_MAX], hex[CM2_SHA256_HEX_SIZE];
	cm2_error_t error = { 0 };

	if (!TEST_REQUIRE(context, snprintf(path, PATH_MAX, "%s/%s",
	    getenv(variable), file) < PATH_MAX, "%s is too long", variable) ||
	    !TEST_REQUIRE_STATUS(context, cm2_input_load(path, &request, input,
	    &error), CM2_OK, &error))
		return (false);
	if (expected_hex == NULL)
		return (true);
	cm2_sha256_format_hex(&input->identity.digest, hex);
	if (TEST_REQUIRE(context, strcmp(hex, expected_hex) == 0, "%s has "
	    "SHA-256 %s; the host part is written for %s", file, hex,
	    expected_hex))
		return (true);
	cm2_input_free(input);
	return (false);
}

/*
 * The companion table: one line per write, in call order, with the
 * columns seq, location, value, HIGH, LOW, call and note; seq counts
 * from 1, and HIGH and LOW must be the value's halves.
 */
static bool
parse_scratch_table(const char *bytes, size_t length, scratch_table_t *table,
    cm2_error_t *error)
{
	const char *line = bytes, *end = bytes + length;

	bzero(table, sizeof(*table));
	table->entry = calloc(SCRATCH_ENTRIES_MAX, sizeof(*table->entry));
	if (table->entry == NULL) {
		(void)cm2_error_set(error, CM2_ERR_NOMEM, "no memory");
		return (false);
	}
	while (line < end) {
		const char *next = memchr(line, '\n', (size_t)(end - line));
		uint64_t seq, location, value, high, low;
		char text[SCRATCH_LINE_MAX];
		size_t line_length;
		char *pos = text;

		if (next == NULL)
			next = end;
		line_length = (size_t)(next - line);
		if (line_length == 0 || line[0] == '#') {
			line = next == end ? end : next + 1;
			continue;
		}
		if (line_length >= sizeof(text) ||
		    table->count == SCRATCH_ENTRIES_MAX) {
			(void)cm2_error_set(error, CM2_ERR_INVALID, "entry %zu "
			    "is too long, or there are too many",
			    table->count + 1);
			return (false);
		}
		bcopy(line, text, line_length);
		text[line_length] = '\0';
		if (!scratch_column(&pos, 10, &seq) ||
		    !scratch_column(&pos, 10, &location) ||
		    !scratch_column(&pos, 16, &value) ||
		    !scratch_column(&pos, 16, &high) ||
		    !scratch_column(&pos, 16, &low) ||
		    seq != table->count + 1 ||
		    location > COLDBOOT_ARGUMENT_MAX || value > UINT32_MAX ||
		    high != (value >> 16) || low != (value & 0xffff)) {
			(void)cm2_error_set(error, CM2_ERR_INVALID, "entry %zu "
			    "is malformed", table->count + 1);
			return (false);
		}
		table->entry[table->count].location = (uint32_t)location;
		table->entry[table->count].value = (uint32_t)value;
		table->count++;
		line = next == end ? end : next + 1;
	}
	return (true);
}

/*
 * The number at *pos in base, which a tab must end; *pos moves past the
 * tab. False for an empty, malformed or out-of-range number.
 */
static bool
scratch_column(char **pos, int base, uint64_t *value)
{
	unsigned long long number;
	char *stop;

	/* strtoull() would also take spaces and a sign. */
	if (!isxdigit((unsigned char)**pos))
		return (false);
	errno = 0;
	number = strtoull(*pos, &stop, base);
	if (errno != 0 || stop == *pos || *stop != '\t')
		return (false);
	*value = number;
	*pos = stop + 1;
	return (true);
}

/* A comma-separated list of table lines into skip, indexed by seq - 1. */
static bool
parse_skip_list(test_context_t *context, const char *text, bool *skip,
    size_t count)
{
	const char *pos = text;

	while (*pos != '\0') {
		char *end;
		unsigned long seq = strtoul(pos, &end, 10);

		if (!TEST_REQUIRE(context, end != pos && seq >= 1 &&
		    seq <= count && (*end == ',' || *end == '\0'),
		    "CM2_COLDBOOT_SKIP: \"%s\" is not a list of table lines",
		    text))
			return (false);
		skip[seq - 1] = true;
		pos = *end == ',' ? end + 1 : end;
	}
	return (true);
}

/* --- The replay --------------------------------------------------------- */

/*
 * A replay of the inputs under fastpaths, passing over the lines skip
 * marks (NULL for none), with its machine not yet created; NULL, with a
 * check failed, when it cannot be allocated. replay_destroy() releases
 * it.
 */
static replay_t *
replay_new(test_context_t *context, cm2_fastpath_set_t fastpaths,
    const bool *skip)
{
	replay_t *r;

	r = calloc(1, sizeof(*r));
	if (!TEST_REQUIRE(context, r != NULL, "no memory"))
		return (NULL);
	r->lines = calloc(inputs.table.count, sizeof(*r->lines));
	if (!TEST_REQUIRE(context, r->lines != NULL, "no memory")) {
		free(r);
		return (NULL);
	}
	r->inputs = &inputs;
	machine_drive_config(&r->config);
	r->fastpaths = fastpaths;
	r->skip = skip;
	return (r);
}

/* Release a replay, its machine and its records; NULL is accepted. */
static void
replay_destroy(replay_t *r)
{
	if (r == NULL)
		return;
	cm2_machine_destroy(r->m);
	cm2_machine_destroy(r->restored);
	free(r->lines);
	free(r);
}

/*
 * Boot and run what scope asks for: the whole table, on the 8K machine
 * or on the 64K gang; the table on the gang up to the end of step 5's
 * chip probe; or step 6's reload alone on the booted 8K machine
 * (test_replay_reload()). False, with a check failed, when the outcome
 * cannot be read; the machine is kept for the report.
 */
static bool
replay_run(test_context_t *context, replay_t *r, replay_scope_t scope)
{
	if (scope == REPLAY_SCOPE_GANG || scope == REPLAY_SCOPE_GANG_PROBE)
		machine_drive_partition_config(&r->config, &gang_partition);
	if (scope == REPLAY_SCOPE_GANG_PROBE)
		r->last_seq = GANG_PROBE_LAST_LINE;
	if (scope == REPLAY_SCOPE_WTL3132 || scope == REPLAY_SCOPE_WTL3164) {
		r->config.fpu = scope == REPLAY_SCOPE_WTL3132 ?
		    CM2_FPU_WTL3132 : CM2_FPU_WTL3164;
		r->last_seq = STEP6_LAST_LINE;
	}
	if (replay_start(r)) {
		if (scope == REPLAY_SCOPE_RELOAD)
			run_reload_alone(r);
		else
			run_lines(r);
	}
	return (replay_finish(context, r));
}

/*
 * The outcome once the replay has ended or run out of lines: the table's
 * end when nothing ended it, the modeled time, the machine's state digest
 * with its memory, and the inference record. False, with a check failed,
 * when the digest or the record cannot be read.
 */
static bool
replay_finish(test_context_t *context, replay_t *r)
{
	cm2_error_t error = { 0 };

	if (!r->ended) {
		r->outcome.end = REPLAY_COMPLETE;
		r->ended = true;
	}
	cm2_inference_record_init(&r->outcome.inferences);
	if (r->m == NULL)
		return (true);
	r->outcome.now_ns = cm2_machine_now_ns(r->m);
	r->outcome.microcycles = machine_microcycles(r->m);
	if (!TEST_REQUIRE_STATUS(context, machine_state_digest(r->m, true,
	    &r->outcome.state_digest, &error), CM2_OK, &error))
		return (false);
	return (TEST_REQUIRE_STATUS(context, machine_inferences(r->m,
	    &r->outcome.inferences, &error), CM2_OK, &error));
}

/*
 * Step 6's reload alone: line 170's rule, as the table's walk would run
 * it, with the probes' outcome set to WTL3164, which asks for the
 * alternate layout. Cold boot runs the reload only when its probes ask
 * for another image (line 168), and so never on this machine.
 */
static void
run_reload_alone(replay_t *r)
{
	const coldboot_line_t *line =
	    coldboot_fixture_line(&r->inputs->table, RELOAD_LINE);

	if (line == NULL || line->kind != COLDBOOT_HOST) {
		end_replay(r, REPLAY_HOST_GAP, NULL, "line %d is not a host "
		    "action", RELOAD_LINE);
		return;
	}
	if (!host_set(r, "RELOAD", 1))
		return;
	if (!host_set(r, "W3164", 1))
		return;
	run_line(r, line, find_rule(RELOAD_LINE), false);
}

/*
 * The machine booted from the image and run into the dispatch wait, with
 * the host symbols at their values before the first restart.
 */
static bool
replay_start(replay_t *r)
{
	cm2_boot_options_t options = { .image_path = r->inputs->image_path };
	char image_hex[CM2_SHA256_HEX_SIZE];
	cm2_machine_params_t params;
	cm2_error_t error = { 0 };

	replay_machine_params(r, &params);
	if (cm2_machine_create(&r->config, &params, &r->m, &error) !=
	    CM2_OK) {
		end_replay(r, REPLAY_FAILED, NULL, "%s", error.message);
		return (false);
	}
	if (r->sink != NULL && cm2_array_trace_attach(machine_array(r->m),
	    r->sink, &error) != CM2_OK) {
		end_replay(r, REPLAY_FAILED, NULL, "the sink: %s",
		    error.message);
		return (false);
	}
	if (cm2_machine_boot(r->m, &options, &r->boot_store, &error) !=
	    CM2_OK) {
		end_replay(r, REPLAY_FAILED, NULL, "the boot failed: %s",
		    error.message);
		return (false);
	}
	/*
	 * The boot reads the image from its path again; the image it
	 * loaded must be the one load_inputs() checked, whose words the
	 * reload and the rewrite compare against.
	 */
	cm2_sha256_format_hex(&r->inputs->image_input.identity.digest,
	    image_hex);
	if (r->boot_store.image == NULL) {
		end_replay(r, REPLAY_FAILED, NULL, "the booted image is not "
		    "in the known-contents table");
		return (false);
	}
	if (strcmp(r->boot_store.image, image_hex) != 0) {
		end_replay(r, REPLAY_FAILED, NULL, "the boot loaded image %s, "
		    "not the image read, %s", r->boot_store.image, image_hex);
		return (false);
	}
	r->store_layout = r->boot_store.layout;
	r->error_masks = BOOT_ERROR_MASKS;
	run_to_wait(r, NULL);
	if (r->ended)
		return (false);
	if (machine_inferences(r->m, &r->boot_inferences, &error) != CM2_OK) {
		end_replay(r, REPLAY_FAILED, NULL, "%s", error.message);
		return (false);
	}
	set_host_symbols(r);
	return (!r->ended);
}

/*
 * The host symbols before the first restart: the table's compiled-in
 * locations and the memory size it starts from (its header; manual
 * 16.4), the host flags at their initial values, and what a healthy
 * machine of this configuration answers: its first chip and chip count,
 * the memory probe's answer for its memory size (manual 16.4's table),
 * its SPRINT's transposers and its scratch RAM's last address, 16K words
 * on a rev-4 sequencer; the chips' ERROR register as step 7 writes it,
 * 0xE (manual 16.4), which a chip that logged no memory error reads back
 * unchanged (bit 14 an uncorrectable and bit 13 a correctable error, by
 * the table's note on its read); and its FPU type, HAS3132 and HAS3164,
 * which decide the FPU probe's answers.
 */
static void
set_host_symbols(replay_t *r)
{
	const cm2_config_t *config = &r->config;
	uint64_t probe = 0;

	for (size_t i = 0; i < CM2_NITEMS(memory_sizes); i++) {
		if (memory_sizes[i].memory_bits == config->memory_bits)
			probe = memory_sizes[i].probe_answer;
	}
	if (probe == 0) {
		end_replay(r, REPLAY_HOST_GAP, NULL, "no memory probe answer "
		    "is known for %u bits a processor",
		    (unsigned int)config->memory_bits);
		return;
	}

	(void)host_set(r, "CT0", 393);
	(void)host_set(r, "SML", 0x600);
	(void)host_set(r, "PML", 0x100000);
	(void)host_set(r, "MSK", 0x400);
	(void)host_set(r, "S", 1024);
	(void)host_set(r, "T32", 432);
	(void)host_set(r, "RD", 0);

	(void)host_set(r, "NTRANSPOSERS", 3);
	(void)host_set(r, "PROBE", 0);
	(void)host_set(r, "FOUND", 0);
	(void)host_set(r, "F3132", 0);
	(void)host_set(r, "F3164", 0);
	(void)host_set(r, "W3132", 0);
	(void)host_set(r, "W3164", 0);
	(void)host_set(r, "MIXED", 0);
	(void)host_set(r, "CM3P", 0);
	(void)host_set(r, "RELOAD", 0);

	(void)host_set(r, "FIRST_CHIP", 0);
	(void)host_set(r, "CHIPS", config->processors / 16);
	(void)host_set(r, "PROBE_EXPECTED", probe);
	(void)host_set(r, "TRANSPOSERS_EXPECTED",
	    config->sprint == CM2_SPRINT_VERSION_1 ? 3 : 4);
	(void)host_set(r, "SCRATCH_ANSWER_EXPECTED", 16384 - 1);
	(void)host_set(r, "ERROR_WRITTEN", 0xe);
	(void)host_set(r, "HAS3132", config->fpu == CM2_FPU_WTL3132);
	(void)host_set(r, "HAS3164", config->fpu == CM2_FPU_WTL3164);
}

/*
 * Every line of the table in order, each with its rule; a rule with a
 * body takes the body's lines with it.
 */
static void
run_lines(replay_t *r)
{
	const coldboot_fixture_t *table = &r->inputs->table;
	size_t i = 0;

	while (i < table->count && !r->ended) {
		const coldboot_line_t *line = &table->line[i];
		const host_rule_t *rule = find_rule(line->seq);

		if (r->last_seq != 0 && line->seq > r->last_seq)
			return;
		if (rule != NULL && rule->body > 1) {
			if (i + rule->body > table->count) {
				end_replay(r, REPLAY_HOST_GAP, line, "the "
				    "body runs past the table's end");
				return;
			}
			run_body(r, line, rule);
			i += rule->body;
			continue;
		}
		run_line(r, line, rule, false);
		i++;
	}
}

/*
 * A loop over a body of consecutive lines, whose own repeat columns name
 * the loop: each iteration runs every line of the body once, in order.
 * The loop variable keeps the value it ended at, which after reads.
 */
static void
run_body(replay_t *r, const coldboot_line_t *first, const host_rule_t *rule)
{
	const coldboot_fixture_t *table = &r->inputs->table;
	uint64_t step = rule->loop_step == 0 ? 1 : rule->loop_step;
	uint64_t value, end, until;
	loop_binding_t *binding;

	if (!eval(r, first, rule->loop_first, &value))
		return;
	if (!eval(r, first, rule->loop_end, &end))
		return;
	if (!push_loop(r, first, rule->loop_var))
		return;
	binding = &r->loop[r->loops - 1];

	for (; value < end; value += step) {
		binding->value = value;
		for (size_t k = 0; k < rule->body && !r->ended; k++) {
			const coldboot_line_t *line =
			    &table->line[first->seq - 1 + k];

			/* The first line's rule is the body's own. */
			run_line(r, line, k == 0 ? NULL : find_rule(line->seq),
			    true);
		}
		if (r->ended)
			break;
		if (rule->until != NULL) {
			if (!eval(r, first, rule->until, &until) || until != 0)
				break;
		}
	}
	binding->value = value;

	/* after and after_expect see the loop variable where it ended. */
	if (!r->ended)
		(void)finish_rule(r, first, rule);
	r->loops--;
}

/*
 * A rule's closing part, whether its line issued or not: the after list,
 * then after_expect, a mismatch when it does not hold. False when the
 * replay ended.
 */
static bool
finish_rule(replay_t *r, const coldboot_line_t *line,
    const host_rule_t *rule)
{
	uint64_t holds;

	if (rule->after != NULL && !assign_list(r, line, rule->after, false))
		return (false);
	if (rule->after_expect == NULL)
		return (true);
	if (!eval(r, line, rule->after_expect, &holds))
		return (false);
	if (holds == 0)
		mismatch(r, line, "afterwards, %s does not hold",
		    rule->after_expect);
	return (!r->ended);
}

/*
 * One line: a host action, or a use issued once per planned iteration,
 * each with its answer read and checked; then the rule's after list.
 */
static void
run_line(replay_t *r, const coldboot_line_t *line, const host_rule_t *rule,
    bool in_body)
{
	line_record_t *record = &r->lines[line->seq - 1];
	iteration_plan_t plan;
	size_t loops_before = r->loops;
	uint64_t condition;

	if (r->skip != NULL && r->skip[line->seq - 1]) {
		record->state = LINE_SKIPPED;
		return;
	}
	if (rule != NULL && rule->when != NULL) {
		if (!eval(r, line, rule->when, &condition))
			return;
		if (condition == 0) {
			record->state = LINE_NOT_ISSUED;
			(void)finish_rule(r, line, rule);
			return;
		}
	}
	if (line->kind == COLDBOOT_HOST) {
		run_host_action(r, line, rule);
		if (!r->ended)
			check_macroinstructions(r, line, false, 0);
		if (!r->ended)
			record->state = LINE_DONE;
		return;
	}

	/* The loop variables plan_iterations() pushes end with the line. */
	if (!plan_iterations(r, line, rule, in_body, &plan)) {
		r->loops = loops_before;
		return;
	}
	for (uint64_t n = 0; n < plan.count && !r->ended; n++) {
		size_t group = 0;

		if (!bind_iteration(r, line, &plan, n, &group))
			break;
		issue_use(r, line, rule, group);
	}
	r->loops = loops_before;
	if (r->ended)
		return;
	if (rule != NULL && !finish_rule(r, line, rule))
		return;
	record->state = LINE_DONE;
}

/*
 * Where a use's iterations come from: the companion table, the rule's
 * loop, the values column's range or list, or its groups. The line must
 * be readable as far as the replay needs it -- residue only where a rule
 * says what the words mean -- and outside a body a numeric repeat column
 * must agree with the count, so that a misread loop cannot pass unseen.
 * Pushes the loop variables the plan binds.
 */
static bool
plan_iterations(replay_t *r, const coldboot_line_t *line,
    const host_rule_t *rule, bool in_body, iteration_plan_t *plan)
{
	const coldboot_repeat_t *repeat = &line->repeat;
	uint64_t last;

	bzero(plan, sizeof(*plan));
	plan->step = 1;
	if (rule != NULL && rule->scratch_table) {
		plan->source = ITERATE_SCRATCH;
		plan->count = r->inputs->scratch.count;
	} else if (rule != NULL && rule->loop_var != '\0') {
		plan->source = ITERATE_COUNTER;
		plan->variable = rule->loop_var;
		if (rule->loop_step != 0)
			plan->step = rule->loop_step;
		if (!eval(r, line, rule->loop_first, &plan->first) ||
		    !eval(r, line, rule->loop_end, &last))
			return (false);
		plan->count = last > plan->first ?
		    (last - plan->first + plan->step - 1) / plan->step : 0;
	} else if (repeat->form == COLDBOOT_REPEAT_RANGE) {
		plan->source = ITERATE_COUNTER;
		plan->variable = repeat->variable;
		if (!eval(r, line, repeat->first, &plan->first) ||
		    !eval(r, line, repeat->last, &last))
			return (false);
		plan->count = last >= plan->first ? last - plan->first + 1 : 0;
	} else if (repeat->form == COLDBOOT_REPEAT_LIST) {
		plan->source = ITERATE_LIST;
		plan->variable = repeat->variable;
		plan->count = repeat->items;
	} else {
		plan->source = ITERATE_GROUPS;
		plan->count = line->groups;
	}

	if (line->residue && !rule_reads_residue(rule)) {
		end_replay(r, REPLAY_HOST_GAP, line, "its values column is "
		    "not machine-readable: \"%s\"", line->values);
		return (false);
	}
	if (plan->source != ITERATE_GROUPS && line->groups > 1) {
		end_replay(r, REPLAY_HOST_GAP, line, "it repeats %zu groups, "
		    "which the replay does not", line->groups);
		return (false);
	}
	if (!in_body && line->repeat_numeric &&
	    line->repeat_count != plan->count) {
		end_replay(r, REPLAY_HOST_GAP, line, "the table repeats it "
		    "%u times, the replay %llu",
		    (unsigned int)line->repeat_count,
		    (unsigned long long)plan->count);
		return (false);
	}
	/*
	 * A repeat in words, such as a condition, is followed only where the
	 * rule's when gives the condition.
	 */
	if (!in_body && !line->repeat_numeric &&
	    plan->source == ITERATE_GROUPS && (rule == NULL ||
	    rule->when == NULL)) {
		end_replay(r, REPLAY_HOST_GAP, line, "its repeat \"%s\" is "
		    "not a count the replay can follow", line->repeat_text);
		return (false);
	}

	switch (plan->source) {
	case ITERATE_SCRATCH:
		if (!push_loop(r, line, 'a'))
			return (false);
		return (push_loop(r, line, 'v'));
	case ITERATE_COUNTER:
	case ITERATE_LIST:
		return (push_loop(r, line, plan->variable));
	case ITERATE_GROUPS:
	default:
		return (true);
	}
}

/*
 * Whether rule says what a line's unread values words mean: it gives the
 * loop, the companion table or the fields the words describe.
 */
static bool
rule_reads_residue(const host_rule_t *rule)
{
	return (rule != NULL && (rule->loop_var != '\0' ||
	    rule->scratch_table || rule->defines != NULL));
}

/* Bind iteration n's loop variables, or choose its group. */
static bool
bind_iteration(replay_t *r, const coldboot_line_t *line,
    const iteration_plan_t *plan, uint64_t n, size_t *group)
{
	switch (plan->source) {
	case ITERATE_SCRATCH:
		/* plan_iterations() pushed a, then v. */
		r->loop[r->loops - 2].value =
		    r->inputs->scratch.entry[n].location;
		r->loop[r->loops - 1].value = r->inputs->scratch.entry[n].value;
		return (true);
	case ITERATE_COUNTER:
		r->loop[r->loops - 1].value = plan->first + n * plan->step;
		return (true);
	case ITERATE_LIST:
		return (eval(r, line, line->repeat.item[n],
		    &r->loop[r->loops - 1].value));
	case ITERATE_GROUPS:
	default:
		*group = (size_t)n;
		return (true);
	}
}

/* A host action line. */
static void
run_host_action(replay_t *r, const coldboot_line_t *line,
    const host_rule_t *rule)
{
	uint32_t csr;

	if (rule == NULL) {
		end_replay(r, REPLAY_HOST_GAP, line, "a host action the "
		    "replay does not know: \"%.80s\"", line->values);
		return;
	}
	switch (rule->action) {
	case HOST_RESTART:
		restart(r, line, rule->restart_flags);
		break;
	case HOST_RELOAD:
		reload(r, line);
		break;
	case HOST_DISPATCH_CYCLE:
		set_dispatch_cycle(r, line, rule->dispatch_target);
		break;
	case HOST_HOT_BOARDS:
		check_hot_boards(r, line);
		break;
	case HOST_COMPUTE:
		(void)finish_rule(r, line, rule);
		break;
	case HOST_CHECK_CSR:
		if (!machine_read(r, line, FEBI_CSR, &csr))
			break;
		if ((csr & (FEBI_CSR_TIMEOUT | FEBI_CSR_ACCESS_ERROR |
		    FEBI_CSR_PARITY_ERROR)) != 0)
			mismatch(r, line, "the CSR reads 0x%08x: an HBUS "
			    "timeout or a FEBI error remains", csr);
		break;
	case HOST_USE:
	default:
		end_replay(r, REPLAY_HOST_GAP, line, "a host action without "
		    "a host rule");
		break;
	}
}

/*
 * One issue of a use: its fields from the rule's defines and the values
 * column, its words packed from the layout, pushed by the routine's name
 * in the symbol file, run until the core waits again, and its answer, if
 * the host reads one, read and checked. A use that leaves a word in the
 * output FIFO the host does not read is a mismatch too, since the host's
 * next read would take it.
 */
static void
issue_use(replay_t *r, const coldboot_line_t *line, const host_rule_t *rule,
    size_t group)
{
	uint32_t args[COLDBOOT_WORDS_MAX], word;
	const cm2_routine_t *routine;
	cm2_machine_reply_t reply;
	size_t nargs, pushed;
	cm2_error_t error = { 0 };
	bool dropped;

	routine = cm2_symbols_find(r->inputs->symbols, line->routine);
	if (routine == NULL || routine->dispatch != line->code) {
		end_replay(r, REPLAY_HOST_GAP, line, "the symbol file %s",
		    routine == NULL ? "lacks the routine" :
		    "gives the routine another code");
		return;
	}
	bzero(&r->fields, sizeof(r->fields));
	if (rule != NULL && rule->defines != NULL &&
	    !assign_list(r, line, rule->defines, true))
		return;
	if (coldboot_eval_group(line, group, replay_lookup, r, &r->fields,
	    &error) != CM2_OK) {
		end_replay(r, REPLAY_HOST_GAP, line, "%s", error.message);
		return;
	}
	if (coldboot_pack(line, &r->fields, replay_lookup, r, args, &nargs,
	    &error) != CM2_OK) {
		end_replay(r, REPLAY_HOST_GAP, line, "%s", error.message);
		return;
	}

	if (!machine_issue(r, line, args, nargs, &pushed, &dropped, &reply))
		return;
	if (reply.run == CM2_MACHINE_STOPPED) {
		end_with_stop(r, line);
		return;
	}
	if (pushed != nargs || dropped) {
		end_replay(r, REPLAY_FAILED, line, "%zu of %zu words were "
		    "delivered", pushed, nargs);
		return;
	}
	r->lines[line->seq - 1].issues++;
	r->outcome.issues++;

	run_to_wait(r, line);
	if (r->ended)
		return;
	r->macros++;
	check_macroinstructions(r, line, true, (uint16_t)line->code);
	if (r->ended)
		return;
	if (rule != NULL && rule->reads) {
		if (!read_answer(r, line, &word))
			return;
		check_answer(r, line, rule, word);
		if (r->ended)
			return;
	}
	check_output_drained(r, line);
}

/*
 * The feed's inference on a run (research survey 71, finding 5): each
 * issued use is one macroinstruction on every sequencer, its code the
 * dispatch code the symbol file gives the routine, and a host action
 * starts none. After a use, issued, each sequencer has counted every
 * use so far and its newest code is code; after a host action, the
 * count has not grown.
 */
static void
check_macroinstructions(replay_t *r, const coldboot_line_t *line,
    bool issued, uint16_t code)
{
	uint16_t codes[CM2_SEQ_MACROS_RECENT];
	uint64_t count;
	uint32_t kept;

	for (uint32_t x = 0; x < r->config.sequencers; x++) {
		cm2_machine_seq_macros(r->m, x, &count, codes, &kept);
		if (count != r->macros) {
			mismatch(r, line, "sequencer %u has started %llu "
			    "macroinstructions, not %llu", x,
			    (unsigned long long)count,
			    (unsigned long long)r->macros);
			return;
		}
		if (issued && (kept == 0 || codes[0] != code)) {
			mismatch(r, line, "sequencer %u's newest "
			    "macroinstruction is code %u, not %u", x,
			    kept == 0 ? 0u : (unsigned int)codes[0],
			    (unsigned int)code);
			return;
		}
	}
}

/*
 * The host's restart (manual 16.4, "Restarts"; manual 10.3). The reset
 * writes set the FEBI up again, pulse the sequencers' reset with every
 * error report masked, rebuild each sequencer's register 2 from the
 * program's memory size (MSK), and leave the masks and diagnostic mode
 * the flags ask for.
 * Unless the flags say to leave the core stopped, the start pulses the
 * reset again and sets RUN with those masks, and the core runs into its
 * wait. The start writes no diagnostic bit, so a started core leaves
 * diagnostic mode (__CMI_start_ucc_from_0; research survey 47,
 * finding 3). The masks become the replay's error masks, which line
 * 296's start reuses, once the reset writes have completed.
 */
static void
restart(replay_t *r, const coldboot_line_t *line, uint32_t flags)
{
	uint32_t masks = ((flags >> RESTART_MASKS_SHIFT) & 7) <<
	    UCSR0_MASKS_SHIFT;
	uint32_t diagnostic = (flags & RESTART_DIAGNOSTIC) != 0 ?
	    UCSR0_DIAGNOSTIC : 0;
	uint32_t memory_code = UINT32_MAX;
	uint64_t msk;

	if (!eval(r, line, "MSK", &msk))
		return;
	for (size_t i = 0; i < CM2_NITEMS(memory_sizes); i++) {
		if (memory_sizes[i].probe_answer == msk)
			memory_code = memory_sizes[i].memory_code;
	}
	if (memory_code == UINT32_MAX) {
		end_replay(r, REPLAY_HOST_GAP, line, "MSK 0x%llx names no "
		    "memory size", (unsigned long long)msk);
		return;
	}
	if (!host_set(r, "REG2", loader_register_2(&r->config, 0,
	    memory_code)))
		return;

	if (!restart_writes(r, line, memory_code, masks, diagnostic))
		return;
	r->error_masks = masks;
	if ((flags & RESTART_NO_START) != 0)
		return;
	if (start_from_0(r, line, masks))
		run_to_wait(r, line);
}

/*
 * The restart's reset writes, which leave the cores stopped with masks
 * and diagnostic, UCSR0's diagnostic bit or 0, in UCSR0: the reset pulse
 * to the whole write group, register 2 to each sequencer alone with
 * memory code memory_code, and the masks to the whole group again. True
 * when every write completed.
 */
static bool
restart_writes(replay_t *r, const coldboot_line_t *line,
    uint32_t memory_code, uint32_t masks, uint32_t diagnostic)
{
	const host_write_t reset_writes[] = {
		{ FEBI_CSR, FEBI_CSR_SETUP },
		{ FEBI_UCSR0, UCSR0_RESET_PULSE_HOLD },
		{ FEBI_UCSR0, UCSR0_RESET_PULSE_RUN },
		{ FEBI_UCSR0, UCSR0_RESET_PULSE_HOLD },
	};
	const host_write_t mask_write = { FEBI_UCSR0, masks | diagnostic };

	if (!machine_writes(r, line, reset_writes, CM2_NITEMS(reset_writes)))
		return (false);
	if (!write_registers_2(r, line, memory_code))
		return (false);
	return (machine_writes(r, line, &mask_write, 1));
}

/*
 * The loader's register 2 for sequencer n of a machine attached whole,
 * with memory code memory_code: n | dim << 2 | config << 5 | mem << 8,
 * config coding the processors per sequencer (0 for 16,384, 2 for 4,096,
 * 1 otherwise) and dim the attached processors (0 for 65,536, 1 for
 * 32,768, 2 for 16,384, 3 for 8,192, 4 otherwise) (manual 10.3; research
 * survey 52, findings 4 and 5). src/core/boot.c computes the same value
 * for cm2-emu's own loader; this one is kept apart on purpose, an
 * independent reading of the 1991 loader for the replay to check the
 * machine against.
 */
static uint32_t
loader_register_2(const cm2_config_t *config, uint32_t n,
    uint32_t memory_code)
{
	uint32_t per_sequencer = config->processors / config->sequencers;
	uint32_t per_code, size_code;

	per_code = per_sequencer == 16384 ? 0 : per_sequencer == 4096 ? 2 : 1;
	switch (config->processors) {
	case 65536:
		size_code = 0;
		break;
	case 32768:
		size_code = 1;
		break;
	case 16384:
		size_code = 2;
		break;
	case 8192:
		size_code = 3;
		break;
	default:
		size_code = 4;
		break;
	}
	return (n | size_code << REG2_SIZE_SHIFT |
	    per_code << REG2_PER_SEQ_SHIFT |
	    memory_code << REG2_MEMORY_SHIFT);
}

/*
 * Register 2 written to each attached sequencer n alone, as the loader's
 * _CMI_do_for_each_ucc_writing runs _CMI_setup_ucc_reg_2 for host 0, the
 * only host the replay drives: R0 points host 0's read port at n with
 * the direct bit and leaves n alone in host 0's write group, every other
 * sequencer's write port naming host 1, the unused host the loader picks
 * (_CMI_find_unused_host, the lowest one), with the disable bit set;
 * register 2 is written; and R0's ports are written back as they were
 * (research survey 52, finding 5). The loader also moves host 1's read
 * port, which no host of this machine reads through. src/core/boot.c's
 * route_alone() writes other values for cm2-emu's own loader; these are
 * the 1991 loader's, kept apart on purpose. True when every access
 * completed.
 */
static bool
write_registers_2(replay_t *r, const coldboot_line_t *line,
    uint32_t memory_code)
{
	const uint32_t read_port_shift = NEXUS_R0_READ_SHIFT;
	uint32_t saved_r0, ports, mask, field;

	if (!nexus_read_r0(r, line, &saved_r0))
		return (false);
	if (nexus_host_port(saved_r0) != REPLAY_HOST) {
		end_replay(r, REPLAY_HOST_GAP, line, "the replay drives host "
		    "%u, not host %u", REPLAY_HOST,
		    (unsigned int)nexus_host_port(saved_r0));
		return (false);
	}
	for (uint32_t n = 0; n < r->config.sequencers; n++) {
		ports = (n | NEXUS_R0_PORT_DIRECT) << read_port_shift;
		mask = NEXUS_R0_PORT_FIELD << read_port_shift;
		for (uint32_t x = 0; x < r->config.sequencers; x++) {
			uint32_t shift = NEXUS_R0_WRITE_WIDTH * x;

			field = x == n ? REPLAY_HOST :
			    REPLAY_UNUSED_HOST | NEXUS_R0_WRITE_DISABLE;
			ports |= field << shift;
			mask |= NEXUS_R0_PORT_FIELD << shift;
		}
		if (!nexus_write_r0(r, line, ports, mask))
			return (false);
		if (!write_register_2(r, line,
		    loader_register_2(&r->config, n, memory_code)))
			return (false);
	}
	return (nexus_write_r0(r, line, saved_r0, NEXUS_R0_PORTS));
}

/* Register 2 written through UCCSA in register-2 mode, then held. */
static bool
write_register_2(replay_t *r, const coldboot_line_t *line,
    uint32_t register_2)
{
	const host_write_t writes[] = {
		{ FEBI_UCSR0, UCSR0_REGISTER_2_MODE | UCSR0_RESET_PULSE_HOLD },
		{ FEBI_UCCSA, register_2 },
		{ FEBI_UCSR0, UCSR0_RESET_PULSE_HOLD },
	};

	return (machine_writes(r, line, writes, CM2_NITEMS(writes)));
}

/*
 * The loader's start from address 0, __CMI_start_ucc_from_0: the reset
 * pulse, then RUN with the error masks masks (manual 10.3, "Start";
 * research survey 47, finding 3). True when every write completed.
 */
static bool
start_from_0(replay_t *r, const coldboot_line_t *line, uint32_t masks)
{
	const host_write_t start_writes[] = {
		{ FEBI_UCSR0, UCSR0_RESET_PULSE_HOLD },
		{ FEBI_UCSR0, UCSR0_RESET_PULSE_RUN },
		{ FEBI_UCSR0, UCSR0_RESET_PULSE_HOLD },
		{ FEBI_UCSR0, UCSR0_RUN | masks },
	};

	return (machine_writes(r, line, start_writes,
	    CM2_NITEMS(start_writes)));
}

/*
 * Step 6's reload, run when the probes ask for another image (line 168):
 * the restart that leaves the core stopped in diagnostic mode with every
 * error masked; the image's layout for the FPU type found, the alternate
 * for WTL3164 and the primary otherwise, downloaded and verified; and the
 * restart that starts it (line 170; manual 10.3, 16.4). The download
 * reads UCSR0, then writes each address's microword through UCCSA and
 * UCCSD and checks for an HBUS error after each
 * (_CMI_download_control_store); the verification reads each microword
 * back, as a healthy machine stores it, and checks for an HBUS error
 * (_CMI_verify_control_store) [ARC611
 * cm-runtime-6104/etc.sun4/coldboot-paris, read as data; research survey
 * 47]. The store must then be that layout, address 13 jumping where the
 * image's does. A reload from the CM-200 directory, which the CM-200
 * test asks for (CM3P), needs an image the replay does not read.
 */
static void
reload(replay_t *r, const coldboot_line_t *line)
{
	cm2_microword_t expected, stored;
	cm2_layout_t layout;
	uint64_t cm3p, w3164;
	uint32_t ucsr0;

	if (!eval(r, line, "CM3P", &cm3p))
		return;
	if (!eval(r, line, "W3164", &w3164))
		return;
	if (cm3p != 0) {
		end_replay(r, REPLAY_HOST_GAP, line, "the reload takes the "
		    "CM-200 directory's image, which the replay does not "
		    "read");
		return;
	}
	layout = w3164 != 0 ? CM2_LAYOUT_ALTERNATE : CM2_LAYOUT_PRIMARY;

	restart(r, line, RELOAD_HALT_FLAGS);
	if (r->ended)
		return;

	/*
	 * The download begins with a read of UCSR0 it does not use. An
	 * address the layout leaves unused yields the zero word, which is
	 * what the download writes there (research survey 47, finding 8);
	 * the "mapped" result is not needed.
	 */
	if (!machine_read(r, line, FEBI_UCSR0, &ucsr0))
		return;
	for (uint32_t address = 0; address < CM2_CONTROL_STORE_WORDS;
	    address++) {
		(void)cm2_cs_image_word(&r->inputs->image, layout, address,
		    &expected, NULL);
		if (!write_microword(r, line, address, &expected))
			return;
		if (!hbus_clean(r, line))
			return;
	}

	for (uint32_t address = 0; address < CM2_CONTROL_STORE_WORDS;
	    address++) {
		(void)cm2_cs_image_word(&r->inputs->image, layout, address,
		    &expected, NULL);
		if (!read_microword(r, line, address, &stored))
			return;
		if (bcmp(&stored, &expected, sizeof(stored)) != 0) {
			mismatch(r, line, "control-store address %u reads "
			    "back otherwise than written",
			    (unsigned int)address);
			return;
		}
		if (!hbus_clean(r, line))
			return;
	}

	r->store_layout = layout;
	restart(r, line, RELOAD_START_FLAGS);
	if (!r->ended)
		check_store(r, line, IMAGE_DISPATCH_TARGET);
}

/*
 * Step 8's dispatch-cycle rewrite, as _CMI_set_default_dispatch_cycle
 * makes it after its drain (line 295): the core stopped by clearing RUN
 * in UCSR0 as read (__CMI_stop_ucc); address 13's microword read; its
 * literal replaced by target, the address the table gives, and its
 * parity bit toggled when the 128 bits are then even; the word written
 * back; and the start from 0, with the error masks of step 7's restart
 * [ARC611 cm-runtime-6104/etc.sun4/coldboot-paris, read as data;
 * research survey 47]. The four words read back are the line's answers:
 * a healthy machine returns the word the last download wrote, the
 * image's, which jumps to 16 with odd parity. Afterwards the machine
 * must hold the image's layout with address 13 jumping to target, as its
 * known-contents table names it.
 */
static void
set_dispatch_cycle(replay_t *r, const coldboot_line_t *line, uint32_t target)
{
	cm2_microword_t word, image_word;
	uint32_t ucsr0;
	bool healthy;

	if (!machine_read(r, line, FEBI_UCSR0, &ucsr0))
		return;
	if (!machine_write(r, line, FEBI_UCSR0, ucsr0 & ~UCSR0_RUN))
		return;
	if (!read_microword(r, line, DISPATCH_SELECT_ADDRESS, &word))
		return;
	for (size_t k = 0; k < CM2_NITEMS(word.word); k++)
		record_answer(r, line, word.word[k]);
	/* Address 13 is mapped in both layouts (companion 4.4). */
	(void)cm2_cs_image_word(&r->inputs->image, r->store_layout,
	    DISPATCH_SELECT_ADDRESS, &image_word, NULL);
	healthy = bcmp(&word, &image_word, sizeof(word)) == 0;
	tally_answers(r, line, CM2_NITEMS(word.word), healthy);
	if (!healthy)
		mismatch(r, line, "address 13 reads 0x%08x 0x%08x 0x%08x "
		    "0x%08x, not the image's 0x%08x 0x%08x 0x%08x 0x%08x",
		    word.word[0], word.word[1], word.word[2], word.word[3],
		    image_word.word[0], image_word.word[1],
		    image_word.word[2], image_word.word[3]);
	if (r->ended)
		return;

	word.word[MICROWORD_LITERAL] = target;
	if (!microword_parity_odd(&word))
		word.word[MICROWORD_PARITY_WORD] ^= MICROWORD_PARITY_BIT;
	if (!write_microword(r, line, DISPATCH_SELECT_ADDRESS, &word))
		return;
	if (!start_from_0(r, line, r->error_masks))
		return;
	run_to_wait(r, line);
	if (!r->ended)
		check_store(r, line, target);
}

/*
 * A microword through the control-store window: the address to UCCSA,
 * then four reads of UCCSD, words 0 to 3 (manual 10.3).
 */
static bool
read_microword(replay_t *r, const coldboot_line_t *line, uint32_t address,
    cm2_microword_t *word)
{
	if (!machine_write(r, line, FEBI_UCCSA, address))
		return (false);
	for (size_t k = 0; k < CM2_NITEMS(word->word); k++) {
		if (!machine_read(r, line, FEBI_UCCSD, &word->word[k]))
			return (false);
	}
	return (true);
}

/* The address to UCCSA, then words 0 to 3 to UCCSD (manual 10.3). */
static bool
write_microword(replay_t *r, const coldboot_line_t *line, uint32_t address,
    const cm2_microword_t *word)
{
	if (!machine_write(r, line, FEBI_UCCSA, address))
		return (false);
	for (size_t k = 0; k < CM2_NITEMS(word->word); k++) {
		if (!machine_write(r, line, FEBI_UCCSD, word->word[k]))
			return (false);
	}
	return (true);
}

/* Whether the 128 bits hold an odd number of ones. */
static bool
microword_parity_odd(const cm2_microword_t *word)
{
	uint32_t folded = word->word[0] ^ word->word[1] ^ word->word[2] ^
	    word->word[3];

	folded ^= folded >> 16;
	folded ^= folded >> 8;
	folded ^= folded >> 4;
	folded ^= folded >> 2;
	folded ^= folded >> 1;
	return ((folded & 1) != 0);
}

/*
 * After a download or rewrite: the store core 0 runs is the booted
 * image's layout the last download wrote, with address 13 jumping to
 * dispatch, as the machine's known-contents table names it
 * (design-sequencer.md 6.11).
 */
static void
check_store(replay_t *r, const coldboot_line_t *line, uint32_t dispatch)
{
	cm2_seq_identity_t store;

	if (!store_identity(r, line, &store))
		return;
	if (store.image == NULL || r->boot_store.image == NULL ||
	    strcmp(store.image, r->boot_store.image) != 0 ||
	    store.layout != r->store_layout || store.dispatch != dispatch)
		mismatch(r, line, "the control store is not the image's %s "
		    "layout with address 13 jumping to %u",
		    cm2_layout_name(r->store_layout), (unsigned int)dispatch);
}

/*
 * The hot-board check's host registers, read before its board reads
 * (line 298), as __CMI_check_for_hot_boards reads them [ARC611
 * cm-runtime-6104/etc.sun4/coldboot-paris, read as data; research survey
 * 47]:
 *
 * - each attached sequencer's status register 1, with this host's Nexus
 *   read port pointed at the sequencer, direct, and R0's ports restored
 *   after the last (check_status_registers_1());
 * - Nexus R3, through R0's access field, and R0 restored
 *   (read_nexus_register()).
 *
 * The words read are the line's answers. The host logs a thermal warning
 * for each warning bit set, and a healthy machine sets none. The program
 * takes the Nexus lock and its own port number from the driver, which
 * the replay does not model: the port is the one R0 bits 30:29 read
 * (manual 3.3), and no other host contends for the lock.
 */
static void
check_hot_boards(replay_t *r, const coldboot_line_t *line)
{
	uint32_t r3;

	check_status_registers_1(r, line);
	if (r->ended)
		return;
	if (!read_nexus_register(r, line, NEXUS_R3, &r3))
		return;
	record_answer(r, line, r3);
	tally_answers(r, line, 1, (r3 & NEXUS_R3_THERMAL) == 0);
	if ((r3 & NEXUS_R3_THERMAL) != 0)
		mismatch(r, line, "Nexus R3 reads 0x%08x: a thermal warning",
		    r3);
}

/*
 * Each attached sequencer's status register 1, with this host's Nexus
 * read port pointed at the sequencer, direct, and R0's ports restored
 * after the last (_CMI_do_for_each_ucc; research survey 47, finding 5).
 * Each word read is an answer of the line.
 */
static void
check_status_registers_1(replay_t *r, const coldboot_line_t *line)
{
	uint32_t saved_r0, ucsr1, read_port_shift, read_port_mask;

	if (!nexus_read_r0(r, line, &saved_r0))
		return;
	read_port_shift = NEXUS_R0_READ_SHIFT +
	    NEXUS_R0_READ_WIDTH * nexus_host_port(saved_r0);
	read_port_mask = NEXUS_R0_PORT_FIELD << read_port_shift;
	for (uint32_t seq = 0; seq < r->config.sequencers; seq++) {
		if (!nexus_write_r0(r, line, (seq | NEXUS_R0_PORT_DIRECT) <<
		    read_port_shift, read_port_mask))
			return;
		if (!machine_read(r, line, FEBI_UCSR1, &ucsr1))
			return;
		record_answer(r, line, ucsr1);
		tally_answers(r, line, 1, (ucsr1 & UCSR1_THERMAL) == 0);
		if ((ucsr1 & UCSR1_THERMAL) != 0)
			mismatch(r, line, "sequencer %u's status register 1 "
			    "reads 0x%08x: a thermal warning",
			    (unsigned int)seq, ucsr1);
		if (r->ended)
			return;
	}
	/* A failed write has ended the replay or recorded its mismatch. */
	(void)nexus_write_r0(r, line, saved_r0, NEXUS_R0_PORTS);
}

/*
 * Nexus register n, 1 to 3, through the shadow register: R0's access
 * field set to n and this host's port, the shadow register read, and R0
 * written back as read (_rnr123; research survey 47, finding 6). False
 * when the replay ended.
 */
static bool
read_nexus_register(replay_t *r, const coldboot_line_t *line, uint32_t n,
    uint32_t *value)
{
	uint32_t r0, access;

	if (!nexus_read_r0(r, line, &r0))
		return (false);
	access = n << NEXUS_R0_REGISTER_SHIFT |
	    nexus_host_port(r0) << NEXUS_R0_CLAIM_SHIFT;
	if (!nexus_write_r0(r, line, access, NEXUS_R0_ACCESS))
		return (false);
	if (!machine_read(r, line, FEBI_NEXUS_SHADOW, value))
		return (false);
	return (nexus_write_r0(r, line, r0, UINT32_MAX));
}

/* This host's HBUS port, R0 bits 30:29 (manual 3.3). */
static uint32_t
nexus_host_port(uint32_t r0)
{
	return ((r0 >> NEXUS_R0_PORT_SHIFT) & NEXUS_R0_PORT_MASK);
}

/*
 * Nexus R0 as the loader reads it (__CMI_read_nexus_reg0): between two
 * checks for an HBUS error, each of which must find none.
 */
static bool
nexus_read_r0(replay_t *r, const coldboot_line_t *line, uint32_t *r0)
{
	if (!hbus_clean(r, line))
		return (false);
	if (!machine_read(r, line, FEBI_NEXUS_R0, r0))
		return (false);
	return (hbus_clean(r, line));
}

/*
 * A masked write of Nexus R0 as the loader makes it (_wnr0): the CSR
 * read; R0 read, and written with the bits of mask from value and the
 * others as read, but bit 30, which breaks a claim, cleared unless mask
 * holds it; R0 read back; the CSR written back as read; and a check for
 * an HBUS error. A healthy machine reads back the bits of mask, as far as
 * bits 28:0, as written; a loader would retry otherwise.
 */
static bool
nexus_write_r0(replay_t *r, const coldboot_line_t *line, uint32_t value,
    uint32_t mask)
{
	uint32_t saved_csr, r0, written, readback;

	if (!machine_read(r, line, FEBI_CSR, &saved_csr))
		return (false);
	if (!machine_read(r, line, FEBI_NEXUS_R0, &r0))
		return (false);
	written = (r0 & ~(mask | NEXUS_R0_BREAK_CLAIM)) | (value & mask);
	if (!machine_write(r, line, FEBI_NEXUS_R0, written))
		return (false);
	if (!machine_read(r, line, FEBI_NEXUS_R0, &readback))
		return (false);
	if (!machine_write(r, line, FEBI_CSR, saved_csr))
		return (false);
	if (!hbus_clean(r, line))
		return (false);
	if (((readback ^ value) & mask & NEXUS_R0_CHECKED) != 0) {
		mismatch(r, line, "Nexus R0 reads back 0x%08x after a write "
		    "of 0x%08x under mask 0x%08x", readback, value, mask);
		return (false);
	}
	return (true);
}

/*
 * The loader's check for an HBUS error (_CMI_did_hbus_error_occur): the
 * CSR shows no timeout or parity error, and then HSTAT no error pending.
 * Either is a mismatch. That the routine reads the CSR and HSTAT is an
 * inference from the names of the pointers it reads through (research
 * survey 47, finding 7).
 */
static bool
hbus_clean(replay_t *r, const coldboot_line_t *line)
{
	uint32_t csr, hstat;

	if (!machine_read(r, line, FEBI_CSR, &csr))
		return (false);
	if ((csr & (FEBI_CSR_TIMEOUT | FEBI_CSR_PARITY_ERROR)) != 0) {
		mismatch(r, line, "an HBUS error: the CSR reads 0x%08x", csr);
		return (false);
	}
	if (!machine_read(r, line, FEBI_HSTAT, &hstat))
		return (false);
	if ((hstat & FEBI_HSTAT_ERROR_PENDING) != 0) {
		mismatch(r, line, "an HBUS error: HSTAT reads 0x%08x", hstat);
		return (false);
	}
	return (true);
}

/* The writes in order, each of which must complete. */
static bool
machine_writes(replay_t *r, const coldboot_line_t *line,
    const host_write_t *writes, size_t count)
{
	for (size_t i = 0; i < count; i++) {
		if (!machine_write(r, line, writes[i].offset, writes[i].value))
			return (false);
	}
	return (true);
}

/*
 * Run in chunks until the core waits in a dispatch cycle with nothing to
 * read, or until the limit. The wait must be seen at two checks in a
 * row, at least IDLE_CHUNK_FIRST_NS apart: on entry to a dispatch cycle
 * the reply still holds the value the last cycle left, until the
 * cycle's own load a few microcycles later (core_waiting()), and the
 * second check falls after that. The microcycles run and the time at
 * that check are folded into the outcome, so that fast-path sets are
 * compared at every wait, not at the end alone.
 */
static void
run_to_wait(replay_t *r, const coldboot_line_t *line)
{
	uint64_t chunk = IDLE_CHUNK_FIRST_NS, elapsed = 0, address = 0;
	const cm2_routine_t *routine;
	cm2_machine_run_t run;
	int waiting = 0;

	while (elapsed < IDLE_LIMIT_NS) {
		if (!machine_run(r, line, chunk, &run))
			return;
		if (run == CM2_MACHINE_STOPPED) {
			end_with_stop(r, line);
			return;
		}
		elapsed += chunk;
		if (core_waiting(r, line, &address))
			waiting++;
		else
			waiting = 0;
		if (r->ended)
			return;
		if (waiting == 0 && elapsed == IDLE_CHUNK_FIRST_NS &&
		    saves_inside_now(r, line)) {
			continue_from_snapshot(r, line, SAVE_INSIDE);
			if (r->ended)
				return;
		}
		if (waiting == 2) {
			fold_wait(r);
			if (r->save_between_wait != 0 &&
			    r->outcome.waits == r->save_between_wait)
				continue_from_snapshot(r, line, SAVE_BETWEEN);
			return;
		}
		if (chunk < IDLE_CHUNK_MAX_NS)
			chunk *= 2;
	}
	routine = cm2_symbols_containing(r->inputs->symbols, r->store_layout,
	    (uint32_t)address);
	end_replay(r, REPLAY_TIMEOUT, line, "not back in the dispatch wait "
	    "after %llu ns: at 0x%05llx, in %s", (unsigned long long)elapsed,
	    (unsigned long long)address,
	    routine != NULL ? routine->name : "no routine");
}

/* A wait seen: the microcycles run so far and the time, into the hash. */
static void
fold_wait(replay_t *r)
{
	const uint64_t values[] = { machine_microcycles(r->m),
	    cm2_machine_now_ns(r->m) };

	for (size_t i = 0; i < CM2_NITEMS(values); i++)
		r->outcome.waits_hash = (r->outcome.waits_hash ^ values[i]) *
		    UINT64_C(0x100000001b3);
	r->outcome.waits++;
}

/*
 * Whether the core waits in a dispatch cycle with nothing to read, at
 * *address, its next micro-address:
 *
 * - it runs: RUN set, RESET clear and no breakpoint holding it;
 * - it has executed the reset word, so that its micro-address and stack
 *   are its own and not those the reset left;
 * - its wait is a dispatch cycle's: the micro-address lies in a
 *   dispatch-cycle routine, or, when the stack holds a return address,
 *   the bottom one does (in_dispatch_cycle());
 * - its time-sharing reply, bits 1:0 of the time-sharing register, is
 *   idle (manual 10.2, UCSR0 bits 28:27; manual 17);
 * - neither the input FIFO's chips nor its holding register holds a word.
 *
 * Each dispatch cycle pops the stack on entry and waits with it empty;
 * the routine the wait of cycles 15 and 18 calls to blink the lights
 * runs with the cycle's return address at the bottom of the stack
 * (companion 4.4; the replay observes depth 0 in cycle 16's wait and
 * depth 1 in cycle 15's call). Every dispatch cycle loads the reply idle
 * before it waits and 0 once a word arrives (companion 4.4), so the test
 * holds whichever cycle address 13 selects; that the load takes the
 * Y-bus is the reading seq-time-share-from-y (manual 8.2's table;
 * research survey 27, finding 5). A reset leaves the reply as it was,
 * idle from the last wait, so the reply alone cannot tell a wait from a
 * loop elsewhere: the dispatch-cycle condition does, and a core looping
 * outside those routines, the start path's addresses 0 to 19 among them,
 * fails the test until run_to_wait() times out.
 */
static bool
core_waiting(replay_t *r, const coldboot_line_t *line, uint64_t *address)
{
	uint64_t run_state, reset_word_next, depth, frame, time_share;
	uint64_t ififo, head_full;

	if (!seq_register(r, line, "micro-address", 0, address))
		return (false);
	if (!seq_register(r, line, "run-state", 0, &run_state))
		return (false);
	if (!seq_register(r, line, "reset_word_next", 0, &reset_word_next))
		return (false);
	if (!seq_register(r, line, "stack_depth", 0, &depth))
		return (false);
	frame = *address;
	if (depth > 0 && !seq_register(r, line, "stack", 0, &frame))
		return (false);
	if (!seq_register(r, line, "time_share", 0, &time_share))
		return (false);
	if (!seq_register(r, line, "ififo-count", 0, &ififo))
		return (false);
	if (!seq_register(r, line, "ififo_head_full", 0, &head_full))
		return (false);
	return (run_state == CM2_SEQ_RUN_RUNNING && reset_word_next == 0 &&
	    in_dispatch_cycle(r, frame) &&
	    (time_share & TIME_SHARE_REPLY) == TIME_SHARE_IDLE &&
	    ififo == 0 && head_full == 0);
}

/*
 * Whether address lies in one of the dispatch-cycle routines of the
 * store's layout, as the symbol file places them: a routine whose
 * dispatch code is 51 to 56 (companion 4.4).
 */
static bool
in_dispatch_cycle(const replay_t *r, uint64_t address)
{
	const cm2_routine_t *routine;

	if (address > UINT32_MAX)
		return (false);
	routine = cm2_symbols_containing(r->inputs->symbols, r->store_layout,
	    (uint32_t)address);
	return (routine != NULL &&
	    routine->dispatch >= DISPATCH_CYCLE_CODE_FIRST &&
	    routine->dispatch <= DISPATCH_CYCLE_CODE_LAST);
}

/*
 * Core 0's register name, element index, read for a decision the walk
 * takes in line (NULL: outside any line). With a restored machine beside
 * m, the register is read on both and must hold the same value there,
 * so that the decision is also the one the restored machine leads to.
 * False, with the replay ended, when a machine refuses the read or the
 * two disagree.
 */
static bool
seq_register(replay_t *r, const coldboot_line_t *line, const char *name,
    uint32_t index, uint64_t *value)
{
	cm2_error_t error = { 0 };
	uint64_t restored_value;

	if (cm2_machine_seq_read(r->m, 0, name, index, value, &error) !=
	    CM2_OK) {
		end_replay(r, REPLAY_FAILED, line, "%s", error.message);
		return (false);
	}
	if (r->restored == NULL)
		return (true);

	if (cm2_machine_seq_read(r->restored, 0, name, index, &restored_value,
	    &error) != CM2_OK) {
		end_replay(r, REPLAY_RESTORED_DIFFERS, line, "the read of %s "
		    "failed on the machine restored %s: %s", name,
		    save_point_names[r->restored_at], error.message);
		return (false);
	}
	if (restored_value != *value) {
		end_replay(r, REPLAY_RESTORED_DIFFERS, line, "core 0's %s[%u] "
		    "is 0x%llx, and 0x%llx on the machine restored %s", name,
		    (unsigned int)index, (unsigned long long)*value,
		    (unsigned long long)restored_value,
		    save_point_names[r->restored_at]);
		return (false);
	}
	return (true);
}

/*
 * Core 0's control store as the known-contents table names it, read as
 * seq_register() reads a register: on m and, beside it, on a restored
 * machine, whose store must have the same digest. False, with the replay
 * ended, when a machine refuses the read or the two disagree.
 */
static bool
store_identity(replay_t *r, const coldboot_line_t *line,
    cm2_seq_identity_t *store)
{
	cm2_seq_identity_t restored_store;
	cm2_error_t error = { 0 };

	if (cm2_machine_store_identity(r->m, 0, store, &error) != CM2_OK) {
		end_replay(r, REPLAY_FAILED, line, "%s", error.message);
		return (false);
	}
	if (r->restored == NULL)
		return (true);

	if (cm2_machine_store_identity(r->restored, 0, &restored_store,
	    &error) != CM2_OK) {
		end_replay(r, REPLAY_RESTORED_DIFFERS, line, "the store's "
		    "identity failed on the machine restored %s: %s",
		    save_point_names[r->restored_at], error.message);
		return (false);
	}
	if (bcmp(&restored_store.digest, &store->digest,
	    sizeof(store->digest)) != 0) {
		end_replay(r, REPLAY_RESTORED_DIFFERS, line, "core 0's control "
		    "store differs on the machine restored %s",
		    save_point_names[r->restored_at]);
		return (false);
	}
	return (true);
}

/*
 * One answer word as the C library takes it: HSTAT must show the output
 * FIFO ready (bit 15) and no CM exception (bit 5), then one load from the
 * FIFO register (research survey 28, finding 2).
 */
static bool
read_answer(replay_t *r, const coldboot_line_t *line, uint32_t *word)
{
	uint32_t hstat;

	if (!machine_read(r, line, FEBI_HSTAT, &hstat))
		return (false);
	if ((hstat & FEBI_HSTAT_OUTPUT_READY_OK) == 0 ||
	    (hstat & FEBI_HSTAT_CM_EXCEPTION) != 0) {
		mismatch(r, line, "no answer: HSTAT reads 0x%04x", hstat);
		return (false);
	}
	return (machine_read(r, line, FEBI_UCFIFO, word));
}

/* What the host does with an answer, and whether it is as expected. */
static void
check_answer(replay_t *r, const coldboot_line_t *line,
    const host_rule_t *rule, uint32_t word)
{
	uint64_t holds;

	record_answer(r, line, word);
	r->answer = word;
	r->answer_bound = true;
	if (rule->answer != NULL && !assign_list(r, line, rule->answer,
	    false)) {
		r->answer_bound = false;
		return;
	}
	if (rule->expect != NULL && eval(r, line, rule->expect, &holds)) {
		tally_answers(r, line, 1, holds != 0);
		if (holds == 0)
			mismatch(r, line, "answer 0x%08x: %s does not hold",
			    word, rule->expect);
	}
	r->answer_bound = false;
}

/*
 * One word the host read for line, kept in the line's record and folded
 * into the outcome's hash of every answer.
 */
static void
record_answer(replay_t *r, const coldboot_line_t *line, uint32_t word)
{
	line_answers_t *answers = &r->lines[line->seq - 1].answers;

	if (answers->count == 0)
		answers->first = word;
	answers->last = word;
	answers->count++;
	r->outcome.answers_hash = (r->outcome.answers_hash ^ word) *
	    UINT64_C(0x100000001b3);
}

/* Count words of line's answers as checked, healthy or not. */
static void
tally_answers(replay_t *r, const coldboot_line_t *line, uint64_t words,
    bool healthy)
{
	line_answers_t *answers = &r->lines[line->seq - 1].answers;

	if (healthy)
		answers->as_expected += words;
	else
		answers->mismatched += words;
}

/* No word is left in the output FIFO after a use and its answer. */
static void
check_output_drained(replay_t *r, const coldboot_line_t *line)
{
	uint64_t ofifo;

	if (!seq_register(r, line, "ofifo-count", 0, &ofifo))
		return;
	if (ofifo != 0)
		mismatch(r, line, "%llu words left in the output FIFO, which "
		    "the host does not read", (unsigned long long)ofifo);
}

/*
 * The issue of a use's words by its routine's name, mirrored on a
 * restored machine. False, with the replay ended, when the call or its
 * mirror failed.
 */
static bool
machine_issue(replay_t *r, const coldboot_line_t *line, const uint32_t *args,
    size_t nargs, size_t *pushed, bool *dropped, cm2_machine_reply_t *reply)
{
	cm2_error_t error = { 0 };

	if (cm2_machine_issue(r->m, 0, r->inputs->symbols, line->routine,
	    args, nargs, pushed, dropped, reply, &error) != CM2_OK) {
		end_replay(r, REPLAY_FAILED, line, "%s", error.message);
		return (false);
	}
	if (r->restored != NULL && !mirror_issue(r, line, args, nargs,
	    *pushed, *dropped, reply))
		return (false);
	return (true);
}

/*
 * A run of ns, mirrored on a restored machine. False, with the replay
 * ended, when the call or its mirror failed.
 */
static bool
machine_run(replay_t *r, const coldboot_line_t *line, uint64_t ns,
    cm2_machine_run_t *run)
{
	cm2_error_t error = { 0 };

	if (cm2_machine_run(r->m, ns, run, &error) != CM2_OK) {
		end_replay(r, REPLAY_FAILED, line, "%s", error.message);
		return (false);
	}
	if (r->restored != NULL && !mirror_run(r, line, ns, *run))
		return (false);
	return (true);
}

/* One register write of unit 0 that must complete with FE_OK. */
static bool
machine_write(replay_t *r, const coldboot_line_t *line, uint32_t offset,
    uint32_t value)
{
	cm2_machine_reply_t reply;
	cm2_error_t error = { 0 };

	if (r->ended)
		return (false);
	if (cm2_machine_write(r->m, 0, offset, value, &reply, &error) !=
	    CM2_OK) {
		end_replay(r, REPLAY_FAILED, line, "%s", error.message);
		return (false);
	}
	if (r->restored != NULL && !mirror_access(r, line, true, offset,
	    value, &reply))
		return (false);
	if (reply.run == CM2_MACHINE_STOPPED) {
		end_with_stop(r, line);
		return (false);
	}
	if (reply.bus != CM2_MACHINE_BUS_OK) {
		mismatch(r, line, "the write of 0x%08x to 0x%04x ended with "
		    "bus status %u", value, offset, reply.bus);
		return (false);
	}
	return (true);
}

/* One register read of unit 0 that must complete with FE_OK. */
static bool
machine_read(replay_t *r, const coldboot_line_t *line, uint32_t offset,
    uint32_t *value)
{
	cm2_machine_reply_t reply;
	cm2_error_t error = { 0 };

	if (r->ended)
		return (false);
	if (cm2_machine_read(r->m, 0, offset, &reply, &error) != CM2_OK) {
		end_replay(r, REPLAY_FAILED, line, "%s", error.message);
		return (false);
	}
	if (r->restored != NULL && !mirror_access(r, line, false, offset, 0,
	    &reply))
		return (false);
	if (reply.run == CM2_MACHINE_STOPPED) {
		end_with_stop(r, line);
		return (false);
	}
	if (reply.bus != CM2_MACHINE_BUS_OK) {
		mismatch(r, line, "the read of 0x%04x ended with bus status "
		    "%u", offset, reply.bus);
		return (false);
	}
	*value = reply.value;
	return (true);
}

/*
 * The run ended in a modeled stop: the stop record, whose explanation
 * names the part and action of a part-unmodeled stop.
 */
static void
end_with_stop(replay_t *r, const coldboot_line_t *line)
{
	cm2_machine_stop_t stop;
	cm2_error_t error = { 0 };

	if (cm2_machine_stop(r->m, &stop, &error) != CM2_OK) {
		end_replay(r, REPLAY_FAILED, line, "%s", error.message);
		return;
	}
	end_replay(r, REPLAY_STOPPED, line, "%s", stop.explanation.message);
	r->outcome.stop_code = cm2_machine_stop_code(&stop);
	r->outcome.stop_cycle = stop.cycle;
}

/* End the replay in line (NULL: outside any line) for the reason given. */
static void
end_replay(replay_t *r, replay_end_t end, const coldboot_line_t *line,
    const char *format, ...)
{
	va_list ap;

	if (r->ended)
		return;
	r->ended = true;
	r->outcome.end = end;
	r->outcome.end_seq = line != NULL ? line->seq : 0;
	if (line != NULL && r->lines != NULL)
		r->lines[line->seq - 1].state = LINE_ENDED;
	describe_loops(r, r->outcome.where, sizeof(r->outcome.where));
	va_start(ap, format);
	(void)vsnprintf(r->outcome.message, sizeof(r->outcome.message), format,
	    ap);
	va_end(ap);
}

/*
 * What a healthy machine does not do: the end of the replay, or while
 * exploring a note on the line that lets the replay go on.
 */
static void
mismatch(replay_t *r, const coldboot_line_t *line, const char *format, ...)
{
	char text[sizeof(r->outcome.message)];
	line_answers_t *answers;
	va_list ap;

	va_start(ap, format);
	(void)vsnprintf(text, sizeof(text), format, ap);
	va_end(ap);
	if (!r->exploring) {
		end_replay(r, REPLAY_MISMATCH, line, "%s", text);
		return;
	}
	r->outcome.mismatches++;
	if (line == NULL)
		return;
	answers = &r->lines[line->seq - 1].answers;
	if (answers->first_mismatch[0] == '\0')
		(void)snprintf(answers->first_mismatch,
		    sizeof(answers->first_mismatch), "%s", text);
}

/* Evaluate expr against the replay's names; false ends the replay. */
static bool
eval(replay_t *r, const coldboot_line_t *line, const char *expr,
    uint64_t *value)
{
	cm2_error_t error = { 0 };

	if (coldboot_eval(expr, replay_lookup, r, value, &error) == CM2_OK)
		return (true);
	end_replay(r, REPLAY_HOST_GAP, line, "%s", error.message);
	return (false);
}

/*
 * A list "NAME=EXPR;NAME=EXPR" evaluated in order into host symbols or,
 * with to_fields, the issue's fields.
 */
static bool
assign_list(replay_t *r, const coldboot_line_t *line, const char *list,
    bool to_fields)
{
	const char *pos = list;

	while (*pos != '\0') {
		char name[HOST_NAME_MAX], expr[COLDBOOT_TEXT_MAX];
		const char *end = strchr(pos, ';');
		const char *equals = strchr(pos, '=');
		size_t name_length, expr_length;
		cm2_error_t error = { 0 };
		uint64_t value;

		if (end == NULL)
			end = pos + strlen(pos);
		if (equals == NULL || equals > end) {
			end_replay(r, REPLAY_HOST_GAP, line, "host rule \"%s\" "
			    "is not NAME=EXPR", list);
			return (false);
		}
		name_length = (size_t)(equals - pos);
		expr_length = (size_t)(end - equals - 1);
		if (name_length >= sizeof(name) ||
		    expr_length >= sizeof(expr)) {
			end_replay(r, REPLAY_HOST_GAP, line, "host rule \"%s\" "
			    "is too long", list);
			return (false);
		}
		bcopy(pos, name, name_length);
		name[name_length] = '\0';
		bcopy(equals + 1, expr, expr_length);
		expr[expr_length] = '\0';

		if (!eval(r, line, expr, &value))
			return (false);
		if (to_fields) {
			if (coldboot_fields_set(&r->fields, name, value,
			    &error) != CM2_OK) {
				end_replay(r, REPLAY_HOST_GAP, line, "%s",
				    error.message);
				return (false);
			}
		} else if (!host_set(r, name, value)) {
			return (false);
		}
		pos = *end == ';' ? end + 1 : end;
	}
	return (true);
}

/* Set a host symbol, adding it when new. */
static bool
host_set(replay_t *r, const char *name, uint64_t value)
{
	for (size_t i = 0; i < r->symbols; i++) {
		if (strcmp(r->symbol[i].name, name) == 0) {
			r->symbol[i].value = value;
			return (true);
		}
	}
	if (r->symbols == HOST_SYMBOLS_MAX || strlen(name) >= HOST_NAME_MAX) {
		end_replay(r, REPLAY_FAILED, NULL, "no room for host symbol "
		    "%s", name);
		return (false);
	}
	(void)snprintf(r->symbol[r->symbols].name, HOST_NAME_MAX, "%s", name);
	r->symbol[r->symbols].value = value;
	r->symbols++;
	return (true);
}

/* Bring a loop variable into force; its value is set per iteration. */
static bool
push_loop(replay_t *r, const coldboot_line_t *line, char variable)
{
	if (r->loops == LOOPS_MAX) {
		end_replay(r, REPLAY_HOST_GAP, line, "loops nest more than %d "
		    "deep", LOOPS_MAX);
		return (false);
	}
	r->loop[r->loops].variable = variable;
	r->loop[r->loops].value = 0;
	r->loops++;
	return (true);
}

/*
 * The names an expression can reach, innermost first: the answer word W,
 * the loop variables, the issue's fields and the host symbols.
 */
static bool
replay_lookup(void *self, const char *name, size_t length, uint64_t *value)
{
	const replay_t *r = self;

	if (length == 1 && name[0] == 'W' && r->answer_bound) {
		*value = r->answer;
		return (true);
	}
	for (size_t i = r->loops; i > 0; i--) {
		if (length == 1 && r->loop[i - 1].variable == name[0]) {
			*value = r->loop[i - 1].value;
			return (true);
		}
	}
	if (coldboot_fields_get(&r->fields, name, length, value))
		return (true);
	for (size_t i = 0; i < r->symbols; i++) {
		if (strlen(r->symbol[i].name) == length &&
		    strncmp(r->symbol[i].name, name, length) == 0) {
			*value = r->symbol[i].value;
			return (true);
		}
	}
	return (false);
}

static const host_rule_t *
find_rule(uint32_t seq)
{
	for (size_t i = 0; i < CM2_NITEMS(host_rules); i++) {
		if (host_rules[i].seq == seq)
			return (&host_rules[i]);
	}
	return (NULL);
}

/* The loop variables in force, as "b=3 k=0". */
static void
describe_loops(const replay_t *r, char *text, size_t size)
{
	size_t used = 0;

	text[0] = '\0';
	for (size_t i = 0; i < r->loops && used < size; i++) {
		int n = snprintf(text + used, size - used, "%s%c=%llu",
		    i == 0 ? "" : " ", r->loop[i].variable,
		    (unsigned long long)r->loop[i].value);

		if (n < 0)
			break;
		used += (size_t)n;
	}
}

/* --- Saves and restored machines --------------------------------------- */

/*
 * A snapshot-continue replay (test_replay_continue()) saves the machine
 * at two rest points of the walk, inside a use's routine and between two
 * uses, and goes on with a machine restored from each snapshot beside
 * the saved one. Four checks compare the two machines, and any
 * difference ends the replay with REPLAY_RESTORED_DIFFERS:
 *
 * - Right after the restore, the restored machine must save to the bytes
 *   the save of m wrote (machine_pair_saves_alike()), which shows that
 *   every field a snapshot holds starts as m had it, before a call can
 *   overwrite one.
 * - The walk changes m only through machine_issue(), machine_run(),
 *   machine_write() and machine_read(), and each makes its call on the
 *   restored machine too (mirror_issue(), mirror_run(),
 *   mirror_access()), which must answer it as m does and then agree with
 *   m in the time, the stop record, the inference record and the
 *   microcycles drawn (machine_pair_compare_saved()).
 * - The walk reads machine state to steer itself only through
 *   seq_register() (core 0's registers) and store_identity() (its
 *   control store's identity), which read both machines and require the
 *   same value, or from the replies and the stop record, which the
 *   second check compares.
 * - At the next save or at the table's end, the two must save to equal
 *   snapshots (machine_pair_same_snapshot()).
 *
 * Between the first check and the last, state that no reply shows and no
 * decision reads is not compared: a call that changed it on one machine
 * alone shows only at the next save or the end.
 */

/* The parameters every machine of a replay is built or restored with. */
static void
replay_machine_params(const replay_t *r, cm2_machine_params_t *params)
{
	machine_drive_params(params, r->fastpaths, MICROCYCLES);
}

/*
 * Whether this first chunk of a use's run is where the replay saves
 * inside a routine: the first use at or after save_inside_issue whose
 * core has not yet returned to its wait, which the caller has checked.
 */
static bool
saves_inside_now(const replay_t *r, const coldboot_line_t *line)
{
	return (r->save_inside_issue != 0 && r->saves[SAVE_INSIDE] == 0 &&
	    line != NULL && line->kind == COLDBOOT_USE &&
	    r->outcome.issues >= r->save_inside_issue);
}

/*
 * Save m at this rest point, point, to a temporary file removed at once,
 * and go on with a machine restored from it, whose restore must report
 * the save's digest and which must then save to the same bytes; the
 * restore takes the limits and fast paths m was built with. A machine
 * restored at an earlier save must first save to
 * the same snapshot as m, which ends its continuation. A failure ends
 * the replay.
 */
static void
continue_from_snapshot(replay_t *r, const coldboot_line_t *line,
    save_point_t point)
{
	cm2_machine_restore_params_t restore;
	cm2_sha256_digest_t saved, read;
	cm2_machine_params_t params;
	cm2_machine_t *restored;
	cm2_error_t error = { 0 };
	const char *difference, *dir;
	char path[PATH_MAX], why[512];
	cm2_status_t status;
	int fd;

	r->saves[point]++;
	if (r->restored != NULL) {
		difference = machine_pair_same_snapshot(r->m, r->restored,
		    FE_ROUTE_NATIVE_API, why, sizeof(why));
		if (difference != NULL) {
			end_replay(r, REPLAY_RESTORED_DIFFERS, line, "the "
			    "machine restored %s: %s",
			    save_point_names[r->restored_at], difference);
			return;
		}
	}

	dir = getenv("TMPDIR");
	if (dir == NULL || dir[0] == '\0')
		dir = "/tmp";
	if (snprintf(path, sizeof(path), "%s/cm2-coldboot-XXXXXX", dir) >=
	    (int)sizeof(path)) {
		end_replay(r, REPLAY_FAILED, line, "TMPDIR is too long");
		return;
	}
	fd = mkstemp(path);
	if (fd < 0) {
		end_replay(r, REPLAY_FAILED, line, "no temporary file");
		return;
	}
	(void)unlink(path);

	if (cm2_machine_save(r->m, fd, &saved, &error) != CM2_OK) {
		(void)close(fd);
		end_replay(r, REPLAY_FAILED, line, "the save %s after %llu "
		    "issues failed: %s", save_point_names[point],
		    (unsigned long long)r->outcome.issues, error.message);
		return;
	}
	if (lseek(fd, 0, SEEK_SET) != 0) {
		(void)close(fd);
		end_replay(r, REPLAY_FAILED, line, "the snapshot does not "
		    "seek");
		return;
	}
	replay_machine_params(r, &params);
	bzero(&restore, sizeof(restore));
	restore.limits = params.limits;
	restore.fastpaths = params.fastpaths;
	restore.febi_eeprom = params.febi_eeprom;
	status = cm2_machine_restore(fd, NULL, &restore, &restored, &read,
	    &error);
	(void)close(fd);
	if (status != CM2_OK) {
		end_replay(r, REPLAY_FAILED, line, "the restore %s after %llu "
		    "issues failed: %s", save_point_names[point],
		    (unsigned long long)r->outcome.issues, error.message);
		return;
	}

	cm2_machine_destroy(r->restored);
	r->restored = restored;
	r->restored_at = point;
	if (bcmp(&saved, &read, sizeof(saved)) != 0) {
		end_replay(r, REPLAY_RESTORED_DIFFERS, line, "the restore read "
		    "other bytes than the save wrote");
		return;
	}
	difference = machine_pair_saves_alike(restored, FE_ROUTE_NATIVE_API,
	    &saved, why, sizeof(why));
	if (difference != NULL)
		end_replay(r, REPLAY_RESTORED_DIFFERS, line, "the machine "
		    "restored %s: %s", save_point_names[point], difference);
}

/* The issue m took, on the restored machine. */
static bool
mirror_issue(replay_t *r, const coldboot_line_t *line, const uint32_t *args,
    size_t nargs, size_t pushed, bool dropped,
    const cm2_machine_reply_t *reply)
{
	cm2_machine_reply_t restored_reply = { 0 };
	cm2_error_t error = { 0 };
	cm2_status_t status;
	size_t restored_pushed = 0;
	bool restored_dropped = false;

	status = cm2_machine_issue(r->restored, 0, r->inputs->symbols,
	    line->routine, args, nargs, &restored_pushed, &restored_dropped,
	    &restored_reply, &error);
	return (mirror_agrees(r, line, "an issue", status, &error,
	    restored_pushed == pushed && restored_dropped == dropped &&
	    replies_equal(&restored_reply, reply)));
}

/* The run of ns that m took, on the restored machine. */
static bool
mirror_run(replay_t *r, const coldboot_line_t *line, uint64_t ns,
    cm2_machine_run_t run)
{
	cm2_machine_run_t restored_run = CM2_MACHINE_REACHED;
	cm2_error_t error = { 0 };
	cm2_status_t status;

	status = cm2_machine_run(r->restored, ns, &restored_run, &error);
	return (mirror_agrees(r, line, "a run", status, &error,
	    restored_run == run));
}

/* The register write of value, or read, that m took at offset. */
static bool
mirror_access(replay_t *r, const coldboot_line_t *line, bool write,
    uint32_t offset, uint32_t value, const cm2_machine_reply_t *reply)
{
	cm2_machine_reply_t restored_reply = { 0 };
	cm2_error_t error = { 0 };
	cm2_status_t status;

	if (write)
		status = cm2_machine_write(r->restored, 0, offset, value,
		    &restored_reply, &error);
	else
		status = cm2_machine_read(r->restored, 0, offset,
		    &restored_reply, &error);
	return (mirror_agrees(r, line, write ? "a write" : "a read", status,
	    &error, replies_equal(&restored_reply, reply)));
}

/*
 * After a call made on both machines, whose call on the restored machine
 * returned status and error: the call must have succeeded and answered
 * alike, and the restored machine then agree with m in the time, the
 * stop record, the inference record and the microcycles drawn.
 * answered_alike is read only when the call succeeded.
 */
static bool
mirror_agrees(replay_t *r, const coldboot_line_t *line, const char *call,
    cm2_status_t status, const cm2_error_t *error, bool answered_alike)
{
	uint64_t calls = ++r->mirrored_calls[r->restored_at];
	const char *point = save_point_names[r->restored_at];
	const char *difference;
	char why[512];

	if (status != CM2_OK) {
		end_replay(r, REPLAY_RESTORED_DIFFERS, line, "%s, call %llu "
		    "after the save %s, failed on the restored machine: %s",
		    call, (unsigned long long)calls, point, error->message);
		return (false);
	}
	if (!answered_alike) {
		end_replay(r, REPLAY_RESTORED_DIFFERS, line, "%s, call %llu "
		    "after the save %s, was answered otherwise", call,
		    (unsigned long long)calls, point);
		return (false);
	}
	difference = machine_pair_compare_saved(r->m, r->restored,
	    (size_t)calls, why, sizeof(why));
	if (difference != NULL) {
		end_replay(r, REPLAY_RESTORED_DIFFERS, line, "%s, call %llu "
		    "after the save %s: %s", call, (unsigned long long)calls,
		    point, difference);
		return (false);
	}
	return (true);
}

static bool
replies_equal(const cm2_machine_reply_t *a, const cm2_machine_reply_t *b)
{
	return (a->completion_ns == b->completion_ns && a->value == b->value &&
	    a->bus == b->bus && a->run == b->run);
}

/* --- The report --------------------------------------------------------- */

/* The whole report: steps, answers, the end and the inference record. */
static void
print_report(replay_t *r, const char *label)
{
	const coldboot_line_t *end_line = coldboot_fixture_line(
	    &r->inputs->table, r->outcome.end_seq);

	printf("coldboot_replay [%s]: table %s, %zu lines; lenient\n", label,
	    TABLE_SHA256, r->inputs->table.count);
	print_steps(r);
	print_answers(r);
	printf("  end: %s", replay_end_names[r->outcome.end]);
	if (end_line != NULL)
		printf(" in line %u (step %u, %s%s%s)",
		    (unsigned int)end_line->seq,
		    (unsigned int)end_line->step, end_line->routine,
		    r->outcome.where[0] != '\0' ? ", " : "", r->outcome.where);
	printf(": %s\n", r->outcome.end == REPLAY_COMPLETE ? "-" :
	    r->outcome.message);
	printf("  issues %llu, modeled time %llu ns, stop cycle %llu, "
	    "mismatches passed while exploring %llu\n",
	    (unsigned long long)r->outcome.issues,
	    (unsigned long long)r->outcome.now_ns,
	    (unsigned long long)r->outcome.stop_cycle,
	    (unsigned long long)r->outcome.mismatches);
	printf("  host symbols:");
	for (size_t i = 0; i < r->symbols; i++)
		printf(" %s=0x%llx", r->symbol[i].name,
		    (unsigned long long)r->symbol[i].value);
	printf("\n");
	print_inferences(r);
}

/* Per step: the uses and host actions and what became of them. */
static void
print_steps(const replay_t *r)
{
	const coldboot_fixture_t *table = &r->inputs->table;

	for (uint32_t step = 1; step <= STEP_LAST; step++) {
		uint64_t uses = 0, hosts = 0, done = 0, not_issued = 0;
		uint64_t skipped = 0, issues = 0, answers = 0, expected = 0;
		uint32_t ended = 0;

		for (size_t i = 0; i < table->count; i++) {
			const coldboot_line_t *line = &table->line[i];
			const line_record_t *record = &r->lines[i];

			if (line->step != step)
				continue;
			if (line->kind == COLDBOOT_USE)
				uses++;
			else
				hosts++;
			done += record->state == LINE_DONE;
			not_issued += record->state == LINE_NOT_ISSUED;
			skipped += record->state == LINE_SKIPPED;
			if (record->state == LINE_ENDED)
				ended = line->seq;
			issues += record->issues;
			answers += record->answers.count;
			expected += record->answers.as_expected;
		}
		if (uses + hosts == 0)
			continue;
		printf("  step %u: %llu lines (%llu uses, %llu host actions): "
		    "%llu done, %llu not issued, %llu skipped; %llu issues; "
		    "%llu answers, %llu checked as expected",
		    (unsigned int)step, (unsigned long long)(uses + hosts),
		    (unsigned long long)uses, (unsigned long long)hosts,
		    (unsigned long long)done, (unsigned long long)not_issued,
		    (unsigned long long)skipped, (unsigned long long)issues,
		    (unsigned long long)answers, (unsigned long long)expected);
		if (ended != 0)
			printf("; ended in line %u", (unsigned int)ended);
		printf("\n");
	}
}

/* Every line that read answers, with how they compared. */
static void
print_answers(const replay_t *r)
{
	const coldboot_fixture_t *table = &r->inputs->table;

	for (size_t i = 0; i < table->count; i++) {
		const line_answers_t *a = &r->lines[i].answers;

		if (a->count == 0 && a->first_mismatch[0] == '\0')
			continue;
		if (a->count == 0) {
			printf("  line %u (%s): %s\n",
			    (unsigned int)table->line[i].seq,
			    table->line[i].routine, a->first_mismatch);
			continue;
		}
		printf("  answers of line %u (%s): %llu, first 0x%08x, last "
		    "0x%08x; ", (unsigned int)table->line[i].seq,
		    table->line[i].routine, (unsigned long long)a->count,
		    a->first, a->last);
		if (a->as_expected + a->mismatched != 0)
			printf("%llu as expected, %llu not\n",
			    (unsigned long long)a->as_expected,
			    (unsigned long long)a->mismatched);
		else
			printf("recorded, no expectation\n");
		if (a->first_mismatch[0] != '\0')
			printf("    first mismatch: %s\n", a->first_mismatch);
	}
}

/*
 * The inference record: those the boot and its run into the first
 * dispatch wait exercised, then those the replay exercised first, in the
 * order it first did, with the first cycle. A strict machine would stop
 * at the first access resting on any of them.
 */
static void
print_inferences(replay_t *r)
{
	cm2_inference_t order[CM2_INFERENCE_COUNT];
	uint64_t cycle[CM2_INFERENCE_COUNT];
	cm2_inference_record_t record;
	size_t count = 0;
	cm2_error_t error = { 0 };

	printf("  inferences exercised by the boot and its first wait:");
	for (int i = 1; i < CM2_INFERENCE_COUNT; i++) {
		if (cm2_inference_exercised(&r->boot_inferences,
		    (cm2_inference_t)i, NULL))
			printf(" %s", cm2_inference_info(
			    (cm2_inference_t)i)->name);
	}
	printf("\n");
	if (r->m == NULL || machine_inferences(r->m, &record, &error) !=
	    CM2_OK) {
		printf("  the record after the replay could not be read\n");
		return;
	}

	/* Insertion by first cycle. */
	for (int i = 1; i < CM2_INFERENCE_COUNT; i++) {
		uint64_t first;
		size_t k;

		if (!cm2_inference_exercised(&record, (cm2_inference_t)i,
		    &first) || cm2_inference_exercised(&r->boot_inferences,
		    (cm2_inference_t)i, NULL))
			continue;
		for (k = count; k > 0 && cycle[k - 1] > first; k--) {
			order[k] = order[k - 1];
			cycle[k] = cycle[k - 1];
		}
		order[k] = (cm2_inference_t)i;
		cycle[k] = first;
		count++;
	}
	printf("  inferences first exercised by the replay:");
	if (count == 0)
		printf(" none");
	for (size_t k = 0; k < count; k++)
		printf(" %s (cycle %llu)", cm2_inference_info(order[k])->name,
		    (unsigned long long)cycle[k]);
	printf("\n");
}

/*
 * The same end, at the same cycle and time, after the same answers and
 * the same waits, each seen after the same microcycles at the same time,
 * with the same inferences first exercised at the same cycles, in the
 * same machine state.
 */
static bool
outcomes_equal(const replay_outcome_t *a, const replay_outcome_t *b)
{
	return (a->end == b->end && a->end_seq == b->end_seq &&
	    a->stop_code == b->stop_code && a->stop_cycle == b->stop_cycle &&
	    a->issues == b->issues && a->answers_hash == b->answers_hash &&
	    a->waits == b->waits && a->waits_hash == b->waits_hash &&
	    a->microcycles == b->microcycles &&
	    a->now_ns == b->now_ns && a->state_digest == b->state_digest &&
	    strcmp(a->where, b->where) == 0 &&
	    bcmp(&a->inferences, &b->inferences, sizeof(a->inferences)) == 0);
}

/*
 * A replay of scope under fastpaths, passing over the lines skip marks
 * (NULL for none); NULL, with a check failed, when it could not run. The
 * caller releases it with replay_destroy().
 */
static replay_t *
replay_lenient(test_context_t *context, cm2_fastpath_set_t fastpaths,
    const bool *skip, replay_scope_t scope)
{
	replay_t *r;

	r = replay_new(context, fastpaths, skip);
	if (r == NULL)
		return (NULL);
	if (!replay_run(context, r, scope)) {
		replay_destroy(r);
		return (NULL);
	}
	return (r);
}

/*
 * The reference outcome of scope for a set other than the default when
 * the default set has not run in this process, as when make check runs
 * each set in a process of its own (harness.h): a replay under the
 * default set, which prints nothing; the default set's own run checks
 * its end. Each other set's process thus replays twice. That is
 * accepted: the default replay is the fastest of all (about 5 s on the
 * primary host, against up to 240 s for a set without the packed
 * engine), so the extra replays add under a tenth to the test's CPU
 * time, the processes run side by side, and the comparison with the
 * default set is the check that fast paths do not change the machine.
 */
static bool
replay_reference(test_context_t *context, const bool *skip,
    replay_scope_t scope)
{
	replay_t *r;

	r = replay_lenient(context, cm2_fastpath_set_default(), skip, scope);
	if (r == NULL)
		return (false);
	reference_outcome[scope] = r->outcome;
	reference_outcome_set[scope] = true;
	replay_destroy(r);
	return (true);
}

/*
 * Every fast-path set must end a replay of scope as the default set did:
 * the default set's outcome becomes the reference, and any other set's is
 * compared with it.
 */
static void
check_reference(test_context_t *context, const replay_t *r,
    const bool *skip, replay_scope_t scope)
{
	const replay_outcome_t *reference = &reference_outcome[scope];

	if (cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default())) {
		reference_outcome[scope] = r->outcome;
		reference_outcome_set[scope] = true;
		return;
	}
	if (!reference_outcome_set[scope] &&
	    !replay_reference(context, skip, scope))
		return;
	TEST_CHECK(context, outcomes_equal(&r->outcome, reference),
	    "the replay ended in line %u at cycle %llu, %llu ns, %llu "
	    "microcycles, %llu issues, %llu waits, state 0x%016llx; the "
	    "default fast-path set in line %u at cycle %llu, %llu ns, %llu "
	    "microcycles, %llu issues, %llu waits, state 0x%016llx",
	    (unsigned int)r->outcome.end_seq,
	    (unsigned long long)r->outcome.stop_cycle,
	    (unsigned long long)r->outcome.now_ns,
	    (unsigned long long)r->outcome.microcycles,
	    (unsigned long long)r->outcome.issues,
	    (unsigned long long)r->outcome.waits,
	    (unsigned long long)r->outcome.state_digest,
	    (unsigned int)reference->end_seq,
	    (unsigned long long)reference->stop_cycle,
	    (unsigned long long)reference->now_ns,
	    (unsigned long long)reference->microcycles,
	    (unsigned long long)reference->issues,
	    (unsigned long long)reference->waits,
	    (unsigned long long)reference->state_digest);
}

/* --- The display after cold boot ---------------------------------------- */

/*
 * How long the idle machine is watched at most, and in what slices: a
 * plane lasts about 51 ms of the 8K machine's modeled time, 360,000
 * cycles, so 3 s holds the planes checked with room to spare.
 */
#define DISPLAY_SLICE_NS	UINT64_C(1000000)
#define DISPLAY_LIMIT_NS	UINT64_C(3000000000)
/* The planes checked: four processor bits and at most 12 chip bits. */
#define DISPLAY_STROBES_MAX	16

/* One strobe the idle machine made: its cycle and every light's latch. */
typedef struct display_strobe {
	uint64_t	cycle;
	bool		lit[CM2_ARRAY_MAX_PROCESSORS / 16];
} display_strobe_t;

/* Section 0's last strobe cycle, through the observation read. */
static bool
display_latched_at(cm2_machine_t *m, uint64_t *cycle)
{
	cm2_array_item_t item = { .kind = CM2_ARRAY_ITEM_SECTION,
	    .field = CM2_ARRAY_SECTION_LIGHT_LATCHED_AT };
	cm2_array_view_t view;

	return (machine_array_view(m, &view, NULL) == CM2_OK &&
	    cm2_array_read_observation(&view, &item, cycle, NULL) == CM2_OK);
}

/*
 * Run the idle machine in slices and keep the first wanted strobes it
 * makes: a slice after which section 0's light-latched-at has moved
 * holds one, whose latches the inspection functions read. The plane wait
 * is far longer than a slice (manual 11.4), so no slice holds two.
 */
static size_t
watch_display(test_context_t *context, cm2_machine_t *m,
    display_strobe_t *strobes, size_t wanted, uint32_t chips)
{
	cm2_light_reading_t readings[CM2_ARRAY_MAX_PROCESSORS / 16];
	cm2_lights_sample_t sample = { .count = chips, .lights = readings };
	cm2_inspection_t inspection;
	uint64_t last = 0, now = 0;
	cm2_machine_run_t run;
	cm2_error_t error = { 0 };
	size_t count = 0;

	cm2_inspection_init(&inspection, m);
	if (!TEST_REQUIRE(context, display_latched_at(m, &last), "the "
	    "lights cannot be read"))
		return (0);
	for (uint64_t elapsed = 0; elapsed < DISPLAY_LIMIT_NS &&
	    count < wanted; elapsed += DISPLAY_SLICE_NS) {
		if (!TEST_REQUIRE_STATUS(context, cm2_machine_run(m,
		    DISPLAY_SLICE_NS, &run, &error), CM2_OK, &error) ||
		    !TEST_REQUIRE(context, run != CM2_MACHINE_STOPPED, "the "
		    "idle machine stopped") ||
		    !TEST_REQUIRE(context, display_latched_at(m, &now), "the "
		    "lights cannot be read"))
			break;
		if (now == last)
			continue;
		last = now;
		if (!TEST_REQUIRE_STATUS(context, cm2_inspect_lights(
		    &inspection, &sample, &error), CM2_OK, &error))
			break;
		strobes[count].cycle = now;
		for (uint32_t c = 0; c < chips; c++)
			strobes[count].lit[c] = readings[c].lit;
		count++;
	}
	return (count);
}

/*
 * Which plane a strobe shows: -1 for every light dark, b for chip-number
 * bit b (the chips whose bit b is 0 lit, the others dark), -2 for any
 * other pattern.
 */
static int
display_plane(const display_strobe_t *strobe, uint32_t chips)
{
	bool dark = true;

	for (uint32_t c = 0; c < chips; c++)
		dark = dark && !strobe->lit[c];
	if (dark)
		return (-1);
	for (int b = 0; (UINT32_C(1) << b) < chips; b++) {
		bool match = true;

		for (uint32_t c = 0; c < chips && match; c++)
			match = strobe->lit[c] == (((c >> b) & 1) == 0);
		if (match)
			return (b);
	}
	return (-2);
}

/*
 * The display after cold boot (manual 11.4, "Defaults", an inference). With
 * the 1991 microcode and coldboot-paris, the idle machine shows, from the
 * self-address field that the scan covers first, four planes with every
 * light dark, the processor bits, which differ within every chip, and then
 * one plane per chip-number bit, lighting the chips whose bit is 0, since a
 * light is lit when every processor of its chip holds 0 [PARIS60 p. 307].
 * Planes after those are not checked: whether cold boot leaves data above
 * the field that would add planes has not been checked (manual 11.4). Under
 * the alternative reading of light-capture the chip-number planes would
 * show their complement, so this pins light-capture and light-lit together.
 */
static void
check_display(test_context_t *context, replay_t *r)
{
	const cm2_config_t *config = machine_config(r->m);
	uint32_t chips = config->processors / 16;
	display_strobe_t *strobes;
	size_t planes, count;
	uint32_t bits = 0;

	while ((UINT32_C(1) << bits) < chips)
		bits++;
	planes = 4 + bits;
	strobes = calloc(DISPLAY_STROBES_MAX, sizeof(*strobes));
	if (!TEST_REQUIRE(context, strobes != NULL, "no memory") ||
	    !TEST_REQUIRE(context, planes <= DISPLAY_STROBES_MAX, "%zu "
	    "planes to check", planes)) {
		free(strobes);
		return;
	}
	count = watch_display(context, r->m, strobes, planes, chips);
	TEST_CHECK(context, count == planes, "the idle machine strobed %zu "
	    "times in %llu ns", count, (unsigned long long)DISPLAY_LIMIT_NS);
	for (size_t p = 0; p < count; p++) {
		int expected = p < 4 ? -1 : (int)(p - 4);
		int shown = display_plane(&strobes[p], chips);

		TEST_CHECK(context, shown == expected, "plane %zu of the scan, "
		    "at cycle %llu, shows %d (-1 dark, -2 no chip bit), "
		    "expected %d", p, (unsigned long long)strobes[p].cycle,
		    shown, expected);
	}
	if (count == planes)
		printf("coldboot_replay [display, %s]: %zu planes from cycle "
		    "%llu: four dark, then chip-number bits 0 to %u\n",
		    context->fastpath_label, count,
		    (unsigned long long)strobes[0].cycle, bits - 1);
	free(strobes);
}

/* --- Cases -------------------------------------------------------------- */

/*
 * The replay under the context's fast paths: it must run to the table's
 * end, and every other fast-path set must end as the default set did.
 * The default set, which the harness runs first, prints the report; the
 * others print their end.
 */
static void
test_replay_lenient(test_context_t *context)
{
	const char *skip_text = getenv("CM2_COLDBOOT_SKIP");
	replay_t *r = NULL;
	bool *skip = NULL;

	if (!load_inputs(context))
		return;
	if (skip_text != NULL && skip_text[0] != '\0') {
		skip = calloc(inputs.table.count, sizeof(*skip));
		if (!TEST_REQUIRE(context, skip != NULL, "no memory") ||
		    !parse_skip_list(context, skip_text, skip,
		    inputs.table.count))
			goto out;
	}
	r = replay_lenient(context, context->fastpaths, skip,
	    REPLAY_SCOPE_TABLE);
	if (r == NULL)
		goto out;

	if (cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default()))
		print_report(r, context->fastpath_label);
	else if (r->outcome.end == REPLAY_COMPLETE)
		printf("coldboot_replay [%s]: completed after %llu issues, "
		    "%llu ns\n", context->fastpath_label,
		    (unsigned long long)r->outcome.issues,
		    (unsigned long long)r->outcome.now_ns);
	else
		printf("coldboot_replay [%s]: %s in line %u at cycle %llu\n",
		    context->fastpath_label, replay_end_names[r->outcome.end],
		    (unsigned int)r->outcome.end_seq,
		    (unsigned long long)r->outcome.stop_cycle);
	TEST_CHECK(context, r->outcome.end == REPLAY_COMPLETE, "the replay "
	    "ended in line %u: %s: %s", (unsigned int)r->outcome.end_seq,
	    replay_end_names[r->outcome.end], r->outcome.message);
	check_reference(context, r, skip, REPLAY_SCOPE_TABLE);
	if (r->outcome.end == REPLAY_COMPLETE && skip == NULL)
		check_display(context, r);
out:
	replay_destroy(r);
	free(skip);
}

/* The clocked records with an I/O command that a replay issued. */
typedef struct io_records {
	uint64_t	commands;	/* records with an IO-CNTL code */
	uint64_t	marked;		/* of them, with a provenance bit */
	uint32_t	first_marked;	/* the first such record's bits */
} io_records_t;

static void
count_io_records(io_records_t *records, uint32_t sections,
    const cm2_bundle_t *bundle)
{
	for (uint32_t s = 0; s < sections; s++) {
		const cm2_section_record_t *record = &bundle->section[s];

		if ((bundle->clocked & (1u << s)) == 0 ||
		    record->fields.io_cntl == 0)
			continue;
		records->commands++;
		if (record->provenance == 0)
			continue;
		if (records->marked++ == 0)
			records->first_marked = record->provenance;
	}
}

static void
io_sink_begin(void *self CM2_UNUSED, const cm2_array_t *array CM2_UNUSED)
{
}

static void
io_sink_bundle(void *self, uint64_t cycle CM2_UNUSED, uint32_t sections,
    const cm2_bundle_t *bundle)
{
	count_io_records(self, sections, bundle);
}

/* A repeat's copies hold its period's records; one copy shows them. */
static void
io_sink_repeat(void *self, uint64_t cycle CM2_UNUSED,
    uint64_t count CM2_UNUSED, uint32_t period, uint32_t sections,
    const cm2_bundle_t *bundles)
{
	for (uint32_t p = 0; p < period; p++)
		count_io_records(self, sections, &bundles[p]);
}

/*
 * Cold boot's I/O word carries no provenance bit: replayed with io none
 * and a sink on the array from the machine's creation, every clocked
 * record that carries an IO-CNTL code, those of cold boot's broadcast
 * WRITE-REG to register 0 (manual 16.4; research survey 58, finding 24),
 * has provenance 0, so the step driver records no inference through the
 * I/O part. Run under the default set alone: the records are the
 * microcode's, the same in every set.
 */
static void
test_replay_io_provenance(test_context_t *context)
{
	io_records_t records = { 0 };
	const cm2_array_trace_sink_t sink = {
		.self = &records,
		.begin = io_sink_begin,
		.bundle = io_sink_bundle,
		.repeat = io_sink_repeat,
	};
	replay_t *r;

	if (!cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default()) || !load_inputs(context))
		return;
	r = replay_new(context, context->fastpaths, NULL);
	if (r == NULL)
		return;
	r->sink = &sink;
	if (replay_run(context, r, REPLAY_SCOPE_TABLE)) {
		TEST_CHECK(context, r->outcome.end == REPLAY_COMPLETE,
		    "the replay ended in line %u: %s: %s",
		    (unsigned int)r->outcome.end_seq,
		    replay_end_names[r->outcome.end], r->outcome.message);
		TEST_CHECK(context, records.commands != 0 &&
		    records.marked == 0, "%llu records with an I/O command, "
		    "%llu of them with provenance, the first 0x%x",
		    (unsigned long long)records.commands,
		    (unsigned long long)records.marked,
		    (unsigned int)records.first_marked);
		if (records.marked == 0)
			printf("coldboot_replay [io provenance]: %llu records "
			    "with an I/O command, none with provenance\n",
			    (unsigned long long)records.commands);
	}
	replay_destroy(r);
}

/*
 * The replay on the 65,536-processor gang of four sequencers, which the
 * host drives as one machine; it must run to the table's end. Step 5's
 * upward chip probe (lines 69 and 70) writes 0x88 to board b's first
 * chip and reads it back without the direct bit, going on to b + 1 only
 * while the answer is 0x88. Each read is answered by the member whose
 * section holds the chip, so boards 0 to 127 answer 0x88, and at b = 128
 * chip select 0x1000 reads board 0's status register, 0x1000 on 64K bits,
 * from core 0, which ends the search: OFF 0, LIM 4,096 chips, RD 12 and
 * 2^16 processors. A lowest-member rule would end it at b = 32 with LIM
 * 1,024 (research survey 52, finding 12).
 *
 * The gang's replay costs about eight times the 8K machine's, and far
 * more under the sets runs_gang() leaves out. Every set that runs it must
 * end as the default set did, machine state included; the default set
 * prints the report.
 */
/* What cold boot finds on the gang, by the table's host symbols. */
static const struct {
	const char	*name;
	uint64_t	 value;
} gang_symbols[] = {
	{ "OFF", 0 },		/* the first chip */
	{ "LIM", 4096 },	/* the chips */
	{ "RD", 12 },		/* the chip address's bits */
	{ "PB", 16 },		/* 65,536 processors */
	{ "MSK", 0x40 },	/* 64K bits a processor */
};

/*
 * Whether the context's set runs the gang's replay: every set that keeps
 * the packed engine, the chips-alone pass and SPRINT's lazy settling.
 * Without any one of them the array executes every bundle processor by
 * processor (drain() and execute_bundle()), and the gang's 65,536
 * processors take more than 15 minutes a set. On the primary host, an
 * Apple M4 Max: with the ten sets that run it side by side at a load of
 * about 10, the default set's job took 49 s and each other set's, which
 * replays the default set too, 95 to 99 s; with 13 sets side by side at
 * a load of 57 to 84, each of those three ran past 15 minutes. The set
 * without any fast path lacks all three.
 */
static bool
runs_gang(const test_context_t *context)
{
	return (cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_ARRAY_PACKED) &&
	    cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_ARRAY_CHIPS_ALONE) &&
	    cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_SPRINT_LAZY));
}

/* Whether the gang's upward probe read what a healthy gang answers. */
static void
check_gang_probe(test_context_t *context, const replay_t *r)
{
	const line_answers_t *reads =
	    &r->lines[GANG_PROBE_READ_LINE - 1].answers;

	TEST_CHECK(context, reads->count == GANG_PROBE_READS &&
	    reads->first == GANG_PROBE_CHIP &&
	    reads->last == GANG_PROBE_STATUS, "the upward probe read %llu "
	    "answers, first 0x%08x, last 0x%08x",
	    (unsigned long long)reads->count, (unsigned int)reads->first,
	    (unsigned int)reads->last);
}

static void
test_replay_gang(test_context_t *context)
{
	uint64_t value;
	replay_t *r;

	if (!runs_gang(context) || !load_inputs(context))
		return;
	r = replay_lenient(context, context->fastpaths, NULL,
	    REPLAY_SCOPE_GANG);
	if (r == NULL)
		return;
	if (cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default()))
		print_report(r, "gang");
	else
		printf("coldboot_replay [gang, %s]: %s after %llu issues, "
		    "%llu ns\n", context->fastpath_label,
		    replay_end_names[r->outcome.end],
		    (unsigned long long)r->outcome.issues,
		    (unsigned long long)r->outcome.now_ns);
	TEST_CHECK(context, r->outcome.end == REPLAY_COMPLETE, "the gang's "
	    "replay ended in line %u (%s): %s: %s",
	    (unsigned int)r->outcome.end_seq, r->outcome.where,
	    replay_end_names[r->outcome.end], r->outcome.message);
	check_gang_probe(context, r);
	for (size_t i = 0; i < CM2_NITEMS(gang_symbols); i++) {
		const char *name = gang_symbols[i].name;
		bool known = replay_lookup(r, name, strlen(name), &value);

		TEST_CHECK(context, known && value == gang_symbols[i].value,
		    "cold boot's %s is %s0x%llx, not 0x%llx", name,
		    known ? "" : "unset, ", known ? (unsigned long long)value :
		    0ull, (unsigned long long)gang_symbols[i].value);
	}
	check_reference(context, r, NULL, REPLAY_SCOPE_GANG);
	replay_destroy(r);
}

/*
 * The gang's replay up to the end of step 5's chip probe (line 71),
 * under every fast-path set, the sets runs_gang() leaves out included:
 * the boot, steps 3 and 4 but step 4's memory clear, which the bound
 * passes over, and the probe, whose reads come from the member each
 * output word's quarter tag names. It must read what a healthy gang
 * answers and end as the default set did: the same answers and waits at
 * the same microcycles and modeled time, the same inference record and
 * the same machine state, memory included. On the primary host, an
 * Apple M4 Max, with five sets side by side and a load that rose from
 * 10 to 200 under other work, the case took 18 s without any fast path,
 * the default set's bounded replay for reference included, and 5 to
 * 14 s under the other sets.
 */
static void
test_replay_gang_probe(test_context_t *context)
{
	replay_t *r = NULL;
	bool *skip;

	if (!load_inputs(context))
		return;
	skip = calloc(inputs.table.count, sizeof(*skip));
	if (!TEST_REQUIRE(context, skip != NULL, "no memory"))
		return;
	skip[GANG_PROBE_SKIPPED_LINE - 1] = true;
	r = replay_lenient(context, context->fastpaths, skip,
	    REPLAY_SCOPE_GANG_PROBE);
	if (r == NULL)
		goto out;
	printf("coldboot_replay [gang probe, %s]: %s after %llu issues, "
	    "%llu ns\n", context->fastpath_label,
	    replay_end_names[r->outcome.end],
	    (unsigned long long)r->outcome.issues,
	    (unsigned long long)r->outcome.now_ns);
	TEST_CHECK(context, r->outcome.end == REPLAY_COMPLETE, "the gang's "
	    "replay to line %d ended in line %u (%s): %s: %s",
	    GANG_PROBE_LAST_LINE, (unsigned int)r->outcome.end_seq,
	    r->outcome.where, replay_end_names[r->outcome.end],
	    r->outcome.message);
	check_gang_probe(context, r);
	check_reference(context, r, skip, REPLAY_SCOPE_GANG_PROBE);
out:
	replay_destroy(r);
	free(skip);
}

/* A host symbol's value, without ending the replay; false when unset. */
static bool
host_value(const replay_t *r, const char *name, uint64_t *value)
{
	for (size_t i = 0; i < r->symbols; i++) {
		if (strcmp(r->symbol[i].name, name) == 0) {
			*value = r->symbol[i].value;
			return (true);
		}
	}
	return (false);
}

/*
 * The FPU type cold boot's probe chose: true when exactly the flag of
 * the machine's FPU, W3132 or W3164, is set and neither the other nor
 * MIXED is.
 */
static bool
probe_chose(test_context_t *context, const replay_t *r, bool wtl3132)
{
	uint64_t w3132 = 0, w3164 = 0, mixed = 0;

	if (!TEST_REQUIRE(context, host_value(r, "W3132", &w3132),
	    "the probe's flag W3132 is unset"))
		return (false);
	if (!TEST_REQUIRE(context, host_value(r, "W3164", &w3164),
	    "the probe's flag W3164 is unset"))
		return (false);
	if (!TEST_REQUIRE(context, host_value(r, "MIXED", &mixed),
	    "the probe's flag MIXED is unset"))
		return (false);
	return (TEST_REQUIRE(context, w3132 == (wtl3132 ? 1 : 0) &&
	    w3164 == (wtl3132 ? 0 : 1) && mixed == 0, "the probe chose "
	    "W3132 %llu, W3164 %llu, MIXED %llu on a %s machine",
	    (unsigned long long)w3132, (unsigned long long)w3164,
	    (unsigned long long)mixed, wtl3132 ? "WTL3132" : "WTL3164"));
}

/* Print a bounded FPU replay's end, as the other cases print theirs. */
static void
print_fpu_replay(test_context_t *context, const replay_t *r,
    const char *name)
{
	printf("coldboot_replay [%s, %s]: %s after %llu issues, %llu ns\n",
	    name, context->fastpath_label, replay_end_names[r->outcome.end],
	    (unsigned long long)r->outcome.issues,
	    (unsigned long long)r->outcome.now_ns);
}

/*
 * Cold boot to the end of step 6 on the 8K CM-2 with WTL3132s, the
 * pins of the board's STALL rule (wtl3132-stall) that the 6.1.04 image's
 * words give, besides the table's own expectations:
 * - the probe's WTL3132 round trip, a word sent through the FPU and
 *   stored back, matches in every node, and its WTL3164 test fails, so
 *   the probe chooses the WTL3132 (lines 117 to 143);
 * - the initialization's fmode takes effect with 0x5B8, the mode its
 *   source asks for and its word unpacks to [ARC61 tape 2, cm-optional
 *   paris/hardware/sprint/f6100/wtl3132-init-uc.lisp; the image;
 *   research survey 44, finding 12]: every section's mode register
 *   holds it after line 162's INIT-WTL3132-MODE-REG and the lines after it.
 * Every other fast-path set must end the replay as the default set did.
 */
static void
test_replay_wtl3132(test_context_t *context)
{
	sprint_control_t control;
	cm2_array_view_t view;
	cm2_error_t error = { 0 };
	uint32_t sections;
	replay_t *r;

	if (!load_inputs(context))
		return;
	r = replay_lenient(context, context->fastpaths, NULL,
	    REPLAY_SCOPE_WTL3132);
	if (r == NULL)
		return;
	print_fpu_replay(context, r, "wtl3132");
	if (!TEST_REQUIRE(context, r->outcome.end == REPLAY_COMPLETE, "the "
	    "replay to line %d ended in line %u (%s): %s: %s", STEP6_LAST_LINE,
	    (unsigned int)r->outcome.end_seq, r->outcome.where,
	    replay_end_names[r->outcome.end], r->outcome.message))
		goto out;
	(void)probe_chose(context, r, true);
	TEST_CHECK(context, r->lines[WTL3132_MODE_LINE - 1].state ==
	    LINE_DONE, "line %d's initialization did not run",
	    WTL3132_MODE_LINE);
	if (!TEST_REQUIRE_STATUS(context, machine_array_view(r->m, &view,
	    &error), CM2_OK, &error))
		goto out;
	sections = cm2_array_parameters(view.array)->sections;
	for (uint32_t s = 0; s < sections; s++) {
		if (!TEST_REQUIRE_STATUS(context, sprint_control_state(&view, s,
		    &control, &error), CM2_OK, &error))
			goto out;
		TEST_CHECK(context, control.fpu.mode == WTL3132_COLD_MODE,
		    "section %u's WTL3132 mode is 0x%03x after its "
		    "initialization, not 0x%03x", s,
		    (unsigned int)control.fpu.mode,
		    (unsigned int)WTL3132_COLD_MODE);
	}
	check_reference(context, r, NULL, REPLAY_SCOPE_WTL3132);
out:
	replay_destroy(r);
}

/*
 * Cold boot to the end of step 6 on the 8K CM-2 with WTL3164s: the
 * probe runs both FPUs' initializations and tests through the WTL3164
 * model, fails the WTL3132's round trip and passes the WTL3164's, whose
 * three mode words, stored by WTL3164-STORE-MODE-REGISTERS after
 * WTL3164-INITIALIZE, compare equal to 0x48000000, 0x01000000 and
 * 0x28000000 (lines 131 to 143); so it chooses the WTL3164 and step 6
 * reloads the image's alternate layout (line 170). Every node then holds
 * the status registers the initialization loads, SR1 0x48, SR0 0x01 and
 * SR2 0x28 [ARC61 tape 2, cm-optional
 * paris/hardware/sprint/f6100/wtl3164-init-uc.lisp; manual 6.3]. A CM-200,
 * whose CM-200 test asks for the CM-200 directory's image, is not a
 * configuration cm2 builds, so this is the CM-2 with WTL3164s. Every
 * other fast-path set must end the replay as the default set did.
 */
static void
test_replay_wtl3164(test_context_t *context)
{
	static const struct {
		uint32_t	sr;
		uint8_t		value;
	} cold_status[] = { { 1, 0x48 }, { 0, 0x01 }, { 2, 0x28 } };
	cm2_array_view_t view;
	cm2_error_t error = { 0 };
	replay_t *r;
	uint32_t nodes;

	if (!load_inputs(context))
		return;
	r = replay_lenient(context, context->fastpaths, NULL,
	    REPLAY_SCOPE_WTL3164);
	if (r == NULL)
		return;
	print_fpu_replay(context, r, "wtl3164");
	if (!TEST_REQUIRE(context, r->outcome.end == REPLAY_COMPLETE, "the "
	    "replay to line %d ended in line %u (%s): %s: %s", STEP6_LAST_LINE,
	    (unsigned int)r->outcome.end_seq, r->outcome.where,
	    replay_end_names[r->outcome.end], r->outcome.message))
		goto out;
	(void)probe_chose(context, r, false);
	TEST_CHECK(context, r->lines[RELOAD_LINE - 1].state == LINE_DONE &&
	    r->store_layout == CM2_LAYOUT_ALTERNATE, "line %d's reload left "
	    "the %s layout", RELOAD_LINE, cm2_layout_name(r->store_layout));
	nodes = r->config.processors / 32;
	if (!TEST_REQUIRE_STATUS(context, machine_array_view(r->m, &view,
	    &error), CM2_OK, &error))
		goto out;
	for (uint32_t n = 0; n < nodes; n++) {
		sprint_node_t node;

		if (!TEST_REQUIRE_STATUS(context, sprint_node_state(&view, n,
		    &node, &error), CM2_OK, &error))
			break;
		for (size_t i = 0; i < CM2_NITEMS(cold_status); i++) {
			uint8_t sr = node.wtl3164[0].sr[cold_status[i].sr];

			if (!TEST_REQUIRE(context, sr == cold_status[i].value,
			    "node %u holds SR%u 0x%02x, not 0x%02x", n,
			    cold_status[i].sr, sr, cold_status[i].value))
				goto checked;
		}
	}
checked:
	check_reference(context, r, NULL, REPLAY_SCOPE_WTL3164);
out:
	replay_destroy(r);
}

/*
 * The host rules themselves, without the table: one rule per line, in
 * table order, and a body rule only with the fields run_body() reads.
 */
static void
test_host_rules(test_context_t *context)
{
	for (size_t i = 0; i < CM2_NITEMS(host_rules); i++) {
		const host_rule_t *rule = &host_rules[i];

		TEST_CHECK(context, i == 0 || host_rules[i - 1].seq < rule->seq,
		    "the rule of line %u is out of order or doubled",
		    (unsigned int)rule->seq);
		if (rule->body <= 1)
			continue;
		TEST_CHECK(context, rule->loop_var != '\0' &&
		    rule->when == NULL && rule->defines == NULL &&
		    !rule->reads && !rule->scratch_table &&
		    rule->answer == NULL && rule->expect == NULL &&
		    rule->action == HOST_USE, "the body rule of line %u has "
		    "fields a body does not use", (unsigned int)rule->seq);
	}
}

/*
 * Stop core 0 as __CMI_stop_ucc does, clearing RUN in UCSR0 as read
 * (research survey 47, finding 1), leaving *ucsr0 as read. False when
 * the replay ended.
 */
static bool
halt_core(replay_t *r, uint32_t *ucsr0)
{
	if (!machine_read(r, NULL, FEBI_UCSR0, ucsr0))
		return (false);
	return (machine_write(r, NULL, FEBI_UCSR0, *ucsr0 & ~UCSR0_RUN));
}

/*
 * A start that never reaches a dispatch wait must not pass for one: on
 * the booted machine, line 296's rewrite with address 13 made to jump to
 * loop, where a word jumping to itself waits when loop is not 13 itself.
 * The word is address 13's own with its literal set to loop and its
 * parity kept odd. The replay must time out in line 296 with the core
 * at loop. Runs under the default fast paths only.
 */
static void
start_into_loop(test_context_t *context, uint32_t loop)
{
	const coldboot_line_t *line;
	cm2_microword_t word;
	uint64_t address = 0;
	uint32_t ucsr0;
	replay_t *r;

	line = coldboot_fixture_line(&inputs.table, DISPATCH_CYCLE_LINE);
	if (!TEST_REQUIRE(context, line != NULL, "the table has no line %d",
	    DISPATCH_CYCLE_LINE))
		return;
	r = replay_new(context, context->fastpaths, NULL);
	if (r == NULL)
		return;
	if (!TEST_REQUIRE(context, replay_start(r), "the boot ended the "
	    "replay: %s: %s", replay_end_names[r->outcome.end],
	    r->outcome.message))
		goto out;
	if (loop != DISPATCH_SELECT_ADDRESS) {
		(void)cm2_cs_image_word(&r->inputs->image, r->store_layout,
		    DISPATCH_SELECT_ADDRESS, &word, NULL);
		word.word[MICROWORD_LITERAL] = loop;
		if (!microword_parity_odd(&word))
			word.word[MICROWORD_PARITY_WORD] ^=
			    MICROWORD_PARITY_BIT;
		if (!halt_core(r, &ucsr0))
			goto failed;
		if (!write_microword(r, NULL, loop, &word))
			goto failed;
	}
	set_dispatch_cycle(r, line, loop);
	TEST_CHECK(context, r->outcome.end == REPLAY_TIMEOUT &&
	    r->outcome.end_seq == DISPATCH_CYCLE_LINE, "the replay ended in "
	    "line %u with %s: %s", (unsigned int)r->outcome.end_seq,
	    replay_end_names[r->outcome.end], r->outcome.message);
	if (r->m != NULL && cm2_machine_seq_read(r->m, 0, "micro-address", 0,
	    &address, &(cm2_error_t){ 0 }) == CM2_OK)
		TEST_CHECK(context, address == loop, "the core is at 0x%05llx, "
		    "not at the loop at 0x%05x", (unsigned long long)address,
		    (unsigned int)loop);
	goto out;
failed:
	TEST_CHECK(context, false, "the loop word could not be written: %s",
	    r->outcome.message);
out:
	replay_destroy(r);
}

/* The start into a loop at address 13 itself, in the start path. */
static void
test_replay_start_without_wait(test_context_t *context)
{
	if (!cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default()) || !load_inputs(context))
		return;
	start_into_loop(context, DISPATCH_SELECT_ADDRESS);
}

/*
 * The start into a loop above the start path and outside every
 * dispatch-cycle routine: at the first address above 19 that the
 * layout leaves unused, found at run time.
 */
static void
test_replay_loop_outside_cycle(test_context_t *context)
{
	replay_t probe = { .inputs = &inputs };
	cm2_microword_t unused_word;
	uint32_t loop;

	if (!cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default()) || !load_inputs(context))
		return;
	probe.store_layout = CM2_LAYOUT_PRIMARY;
	for (loop = START_PATH_END;
	    loop < CM2_CONTROL_STORE_WORDS; loop++) {
		if (!cm2_cs_image_word(&inputs.image, probe.store_layout, loop,
		    &unused_word, NULL) && !in_dispatch_cycle(&probe, loop))
			break;
	}
	if (!TEST_REQUIRE(context, loop < CM2_CONTROL_STORE_WORDS, "the "
	    "primary layout leaves no address above 19 unused"))
		return;
	start_into_loop(context, loop);
}

/*
 * A core that is not running must not count as waiting, though it stands
 * in its dispatch wait with the reply idle and the input FIFO empty:
 * first halted, by clearing RUN, then held at a breakpoint set in the
 * word the wait goes to next. Runs under the default fast paths only.
 */
static void
test_replay_stopped_core(test_context_t *context)
{
	cm2_error_t error = { 0 };
	cm2_machine_run_t run;
	cm2_microword_t word;
	uint64_t address, state = 0;
	uint32_t ucsr0;
	replay_t *r;

	if (!cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default()) || !load_inputs(context))
		return;
	r = replay_new(context, context->fastpaths, NULL);
	if (r == NULL)
		return;
	if (!replay_start(r))
		goto failed;
	if (!TEST_REQUIRE(context, core_waiting(r, NULL, &address),
	    "the booted core does not wait"))
		goto out;

	if (!halt_core(r, &ucsr0))
		goto failed;
	if (!seq_register(r, NULL, "run-state", 0, &state))
		goto failed;
	TEST_CHECK(context, state == CM2_SEQ_RUN_HALTED, "run state %llu, "
	    "not halted", (unsigned long long)state);
	TEST_CHECK(context, !core_waiting(r, NULL, &address), "a halted core "
	    "counts as waiting");

	/* The breakpoint, with the parity bit toggled to keep it odd. */
	if (!read_microword(r, NULL, (uint32_t)address, &word))
		goto failed;
	word.word[MICROWORD_BREAKPOINT_WORD] ^= MICROWORD_BREAKPOINT_BIT;
	word.word[MICROWORD_PARITY_WORD] ^= MICROWORD_PARITY_BIT;
	if (!write_microword(r, NULL, (uint32_t)address, &word))
		goto failed;
	if (!machine_write(r, NULL, FEBI_UCSR0, ucsr0))
		goto failed;
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_run(r->m,
	    IDLE_CHUNK_FIRST_NS, &run, &error), CM2_OK, &error))
		goto out;
	if (!seq_register(r, NULL, "run-state", 0, &state))
		goto failed;
	TEST_CHECK(context, state == CM2_SEQ_RUN_HELD, "run state %llu, "
	    "not held", (unsigned long long)state);
	TEST_CHECK(context, !core_waiting(r, NULL, &address),
	    "a held core counts as waiting");
	goto out;
failed:
	TEST_CHECK(context, false, "the replay ended: %s: %s",
	    replay_end_names[r->outcome.end], r->outcome.message);
out:
	replay_destroy(r);
}

/*
 * The walk's decisions read the restored machine too. The booted machine
 * is saved and restored in its dispatch wait, where core_waiting() holds
 * on both; then the restored machine's core alone is halted, by a write
 * made on it directly rather than through the mirrored machine_write().
 * The saved machine still waits, so a check that read it alone would
 * find the core waiting; the next core_waiting() must instead end the
 * replay at its run-state read with the restored machine differing.
 * Runs under the default fast paths only.
 */
static void
test_replay_restored_reads(test_context_t *context)
{
	cm2_machine_reply_t reply;
	cm2_error_t error = { 0 };
	uint64_t address;
	uint32_t ucsr0;
	replay_t *r;

	if (!cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default()) || !load_inputs(context))
		return;
	r = replay_new(context, context->fastpaths, NULL);
	if (r == NULL)
		return;
	if (!replay_start(r))
		goto failed;
	continue_from_snapshot(r, NULL, SAVE_BETWEEN);
	if (r->ended)
		goto failed;
	if (!TEST_REQUIRE(context, core_waiting(r, NULL, &address),
	    "the saved and restored cores do not both wait: %s",
	    r->ended ? r->outcome.message : "the replay goes on"))
		goto out;

	if (!machine_read(r, NULL, FEBI_UCSR0, &ucsr0))
		goto failed;
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_write(r->restored, 0,
	    FEBI_UCSR0, ucsr0 & ~UCSR0_RUN, &reply, &error), CM2_OK, &error))
		goto out;
	TEST_CHECK(context, !core_waiting(r, NULL, &address) &&
	    r->outcome.end == REPLAY_RESTORED_DIFFERS &&
	    strstr(r->outcome.message, "run-state") != NULL, "the halt of "
	    "the restored core alone ended the replay with %s: %s",
	    r->ended ? replay_end_names[r->outcome.end] : "nothing",
	    r->outcome.message);
	goto out;
failed:
	TEST_CHECK(context, false, "the replay ended: %s: %s",
	    replay_end_names[r->outcome.end], r->outcome.message);
out:
	replay_destroy(r);
}

/*
 * Step 6's reload (run_reload_alone()) under the context's fast paths.
 * The reload checks every word it writes and the store's identity
 * afterwards, and ends the replay if any check fails; the test requires
 * that it ran to completion, which leaves the core back in its dispatch
 * wait, and that every fast-path set ends it as the default set did.
 * Since those checks follow the layout the reload chose, the test also
 * requires, on its own, the layout WTL3164 asks for, the alternate, both
 * as the replay recorded it and as the machine identifies its store.
 */
static void
test_replay_reload(test_context_t *context)
{
	cm2_seq_identity_t store;
	cm2_error_t error = { 0 };
	replay_t *r;

	if (!load_inputs(context))
		return;
	if (!TEST_REQUIRE(context, find_rule(RELOAD_LINE) != NULL &&
	    find_rule(RELOAD_LINE)->action == HOST_RELOAD, "line %d is not "
	    "the reload", RELOAD_LINE))
		return;
	r = replay_lenient(context, context->fastpaths, NULL,
	    REPLAY_SCOPE_RELOAD);
	if (r == NULL)
		return;
	if (TEST_REQUIRE(context, r->outcome.end == REPLAY_COMPLETE &&
	    r->lines[RELOAD_LINE - 1].state == LINE_DONE, "the reload ended "
	    "the replay: %s: %s", replay_end_names[r->outcome.end],
	    r->outcome.message))
		printf("coldboot_replay [reload, %s]: the %s layout "
		    "downloaded and verified; the core waits at %llu ns\n",
		    context->fastpath_label, cm2_layout_name(r->store_layout),
		    (unsigned long long)r->outcome.now_ns);
	TEST_CHECK(context, r->store_layout == CM2_LAYOUT_ALTERNATE, "the "
	    "reload recorded the %s layout", cm2_layout_name(r->store_layout));
	if (r->m != NULL && TEST_REQUIRE_STATUS(context,
	    cm2_machine_store_identity(r->m, 0, &store, &error), CM2_OK,
	    &error))
		TEST_CHECK(context, store.image != NULL &&
		    store.layout == CM2_LAYOUT_ALTERNATE &&
		    store.dispatch == IMAGE_DISPATCH_TARGET, "the store is "
		    "%s, the %s layout with address 13 jumping to %u",
		    store.image != NULL ? "a known image" : "no known image",
		    cm2_layout_name(store.layout),
		    (unsigned int)store.dispatch);
	check_reference(context, r, NULL, REPLAY_SCOPE_RELOAD);
	replay_destroy(r);
}

/*
 * The replay saved inside a macroinstruction and between two, and
 * continued on the machines restored from the snapshots (the walk's
 * saves above): inside the routine of a use drawn from the table's first
 * half, after the first chunk of its run, and in the dispatch wait drawn
 * from the second half. Each restored machine must take at least one
 * call, answer every later call as the saved one does and agree with it
 * after each, until it saves to the same snapshot as the saved one at
 * the next save or, for the one restored last, which must be there, at
 * the table's end; and the saved machine must end as the replay that was
 * never saved, the default set's, which every set must equal anyway
 * (save against no save). It runs under the sets that run the gang's
 * replay, for the same reason: under the others the replay takes minutes
 * a set, and this case runs it once more.
 */
static void
test_replay_continue(test_context_t *context)
{
	const replay_outcome_t *straight =
	    &reference_outcome[REPLAY_SCOPE_TABLE];
	uint64_t rng = UINT64_C(0x5eedc01db007);
	const char *difference;
	replay_t *r;
	char why[512];

	if (!runs_gang(context) || !load_inputs(context))
		return;
	if (!reference_outcome_set[REPLAY_SCOPE_TABLE] &&
	    !replay_reference(context, NULL, REPLAY_SCOPE_TABLE))
		return;
	if (!TEST_REQUIRE(context, straight->end == REPLAY_COMPLETE &&
	    straight->issues >= 2 && straight->waits >= 2, "the replay that "
	    "was not saved ended in line %u: %s",
	    (unsigned int)straight->end_seq, straight->message))
		return;
	r = replay_new(context, context->fastpaths, NULL);
	if (r == NULL)
		return;
	r->save_inside_issue = 1 + seq_fixture_random(&rng) %
	    (straight->issues / 2);
	r->save_between_wait = straight->waits / 2 + 1 +
	    seq_fixture_random(&rng) % (straight->waits / 2);
	if (!replay_run(context, r, REPLAY_SCOPE_TABLE))
		goto out;

	if (!TEST_REQUIRE(context, r->outcome.end == REPLAY_COMPLETE, "the "
	    "continued replay ended in line %u: %s: %s",
	    (unsigned int)r->outcome.end_seq,
	    replay_end_names[r->outcome.end], r->outcome.message))
		goto out;
	TEST_CHECK(context, r->saves[SAVE_INSIDE] == 1 &&
	    r->saves[SAVE_BETWEEN] == 1, "saved %u times inside a routine "
	    "from use %llu and %u times at wait %llu",
	    (unsigned int)r->saves[SAVE_INSIDE],
	    (unsigned long long)r->save_inside_issue,
	    (unsigned int)r->saves[SAVE_BETWEEN],
	    (unsigned long long)r->save_between_wait);
	for (int point = 0; point < SAVE_POINTS; point++)
		TEST_CHECK(context, r->mirrored_calls[point] > 0, "no call "
		    "was mirrored on the machine restored %s",
		    save_point_names[point]);
	if (!TEST_REQUIRE(context, r->restored != NULL, "no restored machine "
	    "ran to the end"))
		goto out;
	difference = machine_pair_same_snapshot(r->m, r->restored,
	    FE_ROUTE_NATIVE_API, why, sizeof(why));
	TEST_CHECK(context, difference == NULL, "the machine restored %s: %s",
	    save_point_names[r->restored_at],
	    difference != NULL ? difference : "");
	TEST_CHECK(context, outcomes_equal(&r->outcome, straight), "the "
	    "saved replay ended at %llu ns after %llu microcycles, %llu "
	    "issues and %llu waits, state 0x%016llx; the replay that was not "
	    "saved at %llu ns after %llu microcycles, %llu issues and %llu "
	    "waits, state 0x%016llx",
	    (unsigned long long)r->outcome.now_ns,
	    (unsigned long long)r->outcome.microcycles,
	    (unsigned long long)r->outcome.issues,
	    (unsigned long long)r->outcome.waits,
	    (unsigned long long)r->outcome.state_digest,
	    (unsigned long long)straight->now_ns,
	    (unsigned long long)straight->microcycles,
	    (unsigned long long)straight->issues,
	    (unsigned long long)straight->waits,
	    (unsigned long long)straight->state_digest);
	printf("coldboot_replay [continue, %s]: saved inside use %llu and at "
	    "wait %llu; %llu and %llu calls on the restored machines "
	    "agreed\n", context->fastpath_label,
	    (unsigned long long)r->save_inside_issue,
	    (unsigned long long)r->save_between_wait,
	    (unsigned long long)r->mirrored_calls[SAVE_INSIDE],
	    (unsigned long long)r->mirrored_calls[SAVE_BETWEEN]);
out:
	replay_destroy(r);
}

/*
 * The strict switch: cold boot cannot begin, since the boot itself rests
 * on an inference (design-sequencer.md 7.4). The report names it.
 */
static void
test_replay_strict(test_context_t *context)
{
	cm2_boot_options_t options = { .image_path = inputs.image_path };
	cm2_machine_params_t params;
	cm2_seq_identity_t identity;
	cm2_machine_stop_t stop;
	cm2_machine_t *m = NULL;
	cm2_config_t config;
	cm2_error_t error = { 0 };

	if (!cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default()) || !load_inputs(context))
		return;
	machine_drive_config(&config);
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	params.strict = true;
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_create(&config, &params,
	    &m, &error), CM2_OK, &error))
		return;
	if (TEST_REQUIRE_STATUS(context, cm2_machine_boot(m, &options,
	    &identity, &error), CM2_OK, &error) &&
	    TEST_REQUIRE_STATUS(context, cm2_machine_stop(m, &stop, &error),
	    CM2_OK, &error)) {
		printf("coldboot_replay [strict]: the boot stops before line "
		    "1: %s\n", stop.explanation.message);
		TEST_CHECK(context, cm2_machine_stop_code(&stop) ==
		    FEBI_OWN_STOP_CODE(FEBI_STOP_STRICT_INFERENCE),
		    "the strict boot stopped with 0x%08x: %s",
		    cm2_machine_stop_code(&stop), stop.explanation.message);
	}
	cm2_machine_destroy(m);
}

/*
 * Exploration (CM2_COLDBOOT_EXPLORE=N): replays, each passing over the
 * lines the earlier ones ended in, to map every end in table order. Runs
 * under the default fast paths only and checks nothing about the ends.
 */
static void
test_replay_explore(test_context_t *context)
{
	const char *runs_text = getenv("CM2_COLDBOOT_EXPLORE");
	unsigned long runs;
	replay_t *r = NULL;
	bool *skip = NULL;
	char *end;

	if (runs_text == NULL || runs_text[0] == '\0' ||
	    !cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default()) || !load_inputs(context))
		return;
	runs = strtoul(runs_text, &end, 10);
	if (!TEST_REQUIRE(context, *end == '\0' && runs >= 1 &&
	    runs <= EXPLORE_RUNS_MAX, "CM2_COLDBOOT_EXPLORE: \"%s\" is not 1 "
	    "to %d", runs_text, EXPLORE_RUNS_MAX))
		return;
	skip = calloc(inputs.table.count, sizeof(*skip));
	if (!TEST_REQUIRE(context, skip != NULL, "no memory"))
		return;
	if (getenv("CM2_COLDBOOT_SKIP") != NULL &&
	    !parse_skip_list(context, getenv("CM2_COLDBOOT_SKIP"), skip,
	    inputs.table.count))
		goto out;

	for (unsigned long run = 1; run <= runs; run++) {
		const coldboot_line_t *line;

		r = replay_new(context, context->fastpaths, skip);
		if (r == NULL)
			goto out;
		r->exploring = true;
		if (!replay_run(context, r, REPLAY_SCOPE_TABLE))
			goto out;
		line = coldboot_fixture_line(&inputs.table, r->outcome.end_seq);
		printf("coldboot_replay [explore %lu]: %s in line %u (step %u, "
		    "%s %s): %s\n", run, replay_end_names[r->outcome.end],
		    (unsigned int)r->outcome.end_seq,
		    line != NULL ? (unsigned int)line->step : 0,
		    line != NULL ? line->routine : "-", r->outcome.where,
		    r->outcome.message);
		if (r->outcome.end == REPLAY_COMPLETE || line == NULL ||
		    run == runs) {
			print_report(r, "explored");
			break;
		}
		skip[line->seq - 1] = true;
		replay_destroy(r);
		r = NULL;
	}
out:
	replay_destroy(r);
	free(skip);
}

static const test_case_t cases[] = {
	TEST_CASE(test_host_rules),
	TEST_CASE(test_replay_lenient),
	TEST_CASE(test_replay_io_provenance),
	TEST_CASE(test_replay_gang),
	TEST_CASE(test_replay_gang_probe),
	TEST_CASE(test_replay_wtl3132),
	TEST_CASE(test_replay_wtl3164),
	TEST_CASE(test_replay_start_without_wait),
	TEST_CASE(test_replay_loop_outside_cycle),
	TEST_CASE(test_replay_stopped_core),
	TEST_CASE(test_replay_restored_reads),
	TEST_CASE(test_replay_reload),
	TEST_CASE(test_replay_continue),
	TEST_CASE(test_replay_strict),
	TEST_CASE(test_replay_explore),
};

int
main(void)
{
	int status = test_main("coldboot_replay", cases, CM2_NITEMS(cases));

	free_inputs();
	return (status);
}

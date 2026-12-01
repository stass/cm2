/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * A booted Paris machine for test cases: the 8,192-processor CM-2 of
 * tests/data/cm2-8k.conf (machine_drive_config()), one sequencer of
 * microcontroller revision 4, SPRINT version 1 and no FPU, with the chips
 * of a kind the case names, booted with cm2_machine_boot() from CMOST
 * 6.1.1's CM-2 image (microcode version 6104; research survey section
 * 34) and driven through the native API by routine names.
 *
 * CM2_RUNTIME_DIR names the cm-runtime-6104 directory, whose
 * microcode-cm2/ holds the image and its symbol file. When it is unset,
 * every call that needs it prints once that the suite's checks that need
 * it are skipped, and fails with no check failed, so a case returns
 * quietly. Every routine's dispatch code comes from the user's symbol
 * file at run time; nothing here names a code.
 *
 * The set-up. A fresh boot is not cold boot (manual 16.4), and the
 * routines the tests issue rest on some of what cold boot sets up.
 * paris_cold_boot[] is a subset of cold boot's own macroinstructions, in
 * cold boot's order, with the values cold boot passes on this machine,
 * as historical/fixtures/coldboot-macros-6104.txt (SHA-256
 * 3fb0bed56610679759d29c67b141fca7319ac57650550690172364ba84efb2f6)
 * records them; each step cites its fixture records. Nothing is written
 * through any other path, and no state is set that the fixture does not
 * give. The set-up stands in for cold boot and does not replace it.
 *
 * Each step belongs to the least set-up that needs it: PARIS_SET_UP_BASIC
 * holds what the integer, global and SPRINT routines of the tests rest
 * on (tests/test_paris_smoke.c), PARIS_SET_UP_ROUTER adds what a router
 * send rests on: the scratch RAM's delivery flags, the bad-wire register
 * and the router's own set-up. A set-up issues its steps and those of
 * every lesser one, in the table's order.
 *
 * Only test cases link this, through the harness.
 */

#ifndef CM2_TESTS_PARIS_MACHINE_H
#define CM2_TESTS_PARIS_MACHINE_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/config.h>
#include <cm2/machine.h>
#include <cm2/microcode.h>

#include "harness.h"

/* The image and its symbol file, below CM2_RUNTIME_DIR. */
#define PARIS_RUNTIME_VARIABLE	"CM2_RUNTIME_DIR"
#define PARIS_IMAGE_FILE	"microcode-cm2/paris-ucode.cs"
#define PARIS_SYMBOL_FILE	"microcode-cm2/paris-ucode.mis"

/* The machine's shape. */
#define PARIS_PROCESSORS	8192
#define PARIS_CHIP_PROCESSORS	16
#define PARIS_CHIPS		(PARIS_PROCESSORS / PARIS_CHIP_PROCESSORS)

/*
 * Cold boot's values on this machine (fixture records 80 to 87): the
 * bound windows, 0 to 0x600 and 0x600 to the memory size less one; 9
 * router dimensions, the integer length of 511, the last chip, and chip
 * offset 0; a VP ratio of 1; the flags at 256 to 259; and the VP
 * increment VPS of every operand and flag, the memory above 0x600
 * rounded down to a multiple of 16.
 */
#define PARIS_USER_LOWER	UINT32_C(0)
#define PARIS_USER_UPPER	UINT32_C(0x600)
#define PARIS_SCRATCH_LOWER	UINT32_C(0x600)
#define PARIS_SCRATCH_UPPER	UINT32_C(0xffff)
#define PARIS_ROUTER_DIMENSIONS	UINT32_C(9)
#define PARIS_CHIP_OFFSET	UINT32_C(0)
#define PARIS_VP_RATIO		UINT32_C(1)
#define PARIS_VPS		UINT32_C(0xfa00)
#define PARIS_CONTEXT_FLAG	UINT32_C(256)
#define PARIS_TEST_FLAG		UINT32_C(257)
#define PARIS_CARRY_FLAG	UINT32_C(258)
#define PARIS_OVERFLOW_FLAG	UINT32_C(259)

/*
 * The chips' RUG registers cold boot writes (fixture records 212, 213
 * and 221): a zeroed slice at 393 as the source, then register 19,
 * error, with 0xe, which sets the global enable a chip needs before it
 * drives its global pin (manual 7.6) [BETA pp. 16, 28-29]; and register
 * 24, the bad wires, with ones in bits 9 to 11, the dimensions this
 * machine lacks.
 */
#define PARIS_RUG_SOURCE	UINT32_C(393)
#define PARIS_RUG_ERROR_ADDRESS	(UINT32_C(19) << 4)
#define PARIS_RUG_ERROR_VALUE	UINT32_C(0xe)
#define PARIS_RUG_BAD_WIRE_ADDRESS (UINT32_C(24) << 4)
#define PARIS_RUG_BAD_WIRE_VALUE UINT32_C(0xe00)

/*
 * The scratch RAM's delivery flags (fixture records 206 and 207, the
 * host's __CMI_delivery_returns_time_p and
 * __CMI_delivery_error_on_timeout_p): no petit-cycle count is answered,
 * and a send that times out raises a microcontroller error.
 */
#define PARIS_SCRATCH_RETURNS_TIME	UINT32_C(951)
#define PARIS_SCRATCH_TIMEOUT_ERROR	UINT32_C(952)

/* A 12/20 word: high in bits 31:20, low in bits 19:0 (manual E). */
#define PARIS_WORD_12_20(high, low)					\
	(((uint32_t)(high) << 20) | (uint32_t)(low))
/* A 16/16 word: high in bits 31:16, low in bits 15:0 (manual E). */
#define PARIS_WORD_16_16(high, low)					\
	(((uint32_t)(high) << 16) | (uint32_t)(low))

/* A first word's argument fills bits 19:0, its dispatch code 31:20. */
#define PARIS_ARGUMENT_MAX	UINT32_C(0xfffff)
#define PARIS_DISPATCH_MAX	UINT32_C(0xfff)

/*
 * The run paris_start_machine() gives a booted machine, modeled time
 * that takes the started core well into the dispatch cycle's wait.
 */
#define PARIS_SETTLE_NS		UINT64_C(1000000)

/* The most words one macroinstruction of the tests takes: a send's. */
#define PARIS_STEP_WORDS_MAX	9

/*
 * One macroinstruction: its routine's name and its words, the first
 * word's argument first (manual Appendix E). PARIS_STEP() fills count
 * from the words given, so the two cannot disagree.
 */
typedef struct paris_step {
	const char	*name;
	uint32_t	 words[PARIS_STEP_WORDS_MAX];
	size_t		 count;
} paris_step_t;

#define PARIS_STEP(routine, ...)					\
	{ .name = (routine), .words = { __VA_ARGS__ },			\
	    .count = sizeof((uint32_t[]){ __VA_ARGS__ }) /		\
	    sizeof(uint32_t) }

/* The set-ups, each holding every lesser one (header comment). */
typedef enum paris_set_up {
	PARIS_SET_UP_BASIC,
	PARIS_SET_UP_ROUTER
} paris_set_up_t;

/* A step of the cold-boot set-up and the least set-up that issues it. */
typedef struct paris_cold_boot_step {
	paris_step_t	step;
	paris_set_up_t	set_up;
} paris_cold_boot_step_t;

extern const paris_cold_boot_step_t	paris_cold_boot[];
extern const size_t			paris_cold_boot_count;

/* A booted machine, its symbol file, and the routine the core waits in. */
typedef struct paris_machine {
	cm2_machine_t		*m;
	cm2_symbols_t		*symbols;
	const cm2_routine_t	*wait_routine;	/* the dispatch cycle's wait */
} paris_machine_t;

/*
 * What watches a macroinstruction as it runs: the chunk of modeled time
 * between looks, the most modeled time the run may take, and a look at
 * the machine after each chunk, which returns false, with a check
 * failed, to end the run.
 */
typedef struct paris_watch {
	uint64_t	 chunk_ns;
	uint64_t	 limit_ns;
	bool		(*look)(test_context_t *context,
			    const paris_machine_t *pm, void *self);
	void		*self;
} paris_watch_t;

/*
 * The path of file below CM2_RUNTIME_DIR, or false when the variable is
 * unset, after printing once that the checks are skipped, or when the
 * path is too long, with a check failed.
 */
bool		paris_runtime_path(test_context_t *context, const char *file,
		    char path[PATH_MAX]);

/* The parsed symbol file, or NULL with a check failed or none (unset). */
cm2_symbols_t	*paris_load_symbols(test_context_t *context);

/*
 * Boot a lenient machine of chip kind kind with a microcycle limit of
 * microcycles and no other limit, from the image with its own dispatch
 * cycle, run it into the dispatch cycle's wait, and note the routine it
 * waits in. Returns false, with a check failed or the checks skipped,
 * and nothing left allocated, otherwise. paris_stop_machine() destroys
 * what a start made.
 */
bool		paris_start_machine(test_context_t *context,
		    cm2_chip_kind_t kind, uint64_t microcycles,
		    paris_machine_t *pm);
void		paris_stop_machine(paris_machine_t *pm);

/*
 * The routine holding the core's next micro-address, or NULL; a read
 * that fails records a failure.
 */
const cm2_routine_t *paris_current_routine(test_context_t *context,
		    const paris_machine_t *pm);

/*
 * Whether the core waits in the dispatch cycle's wait with every input
 * word taken; a read that fails records a failure.
 */
bool		paris_core_waits(test_context_t *context,
		    const paris_machine_t *pm);

/*
 * The first word of routine name's macroinstruction with argument in
 * bits 19:0 and the routine's dispatch code, from symbols, in bits
 * 31:20. False, with a check failed, when the symbol file names no
 * 12-bit code for the routine or the argument is wider than 20 bits.
 */
bool		paris_first_word(test_context_t *context,
		    const cm2_symbols_t *symbols, const char *name,
		    uint32_t argument, uint32_t *word);

/*
 * Issue one macroinstruction by its name in the symbol file, every word
 * delivered, and run the machine in chunks of modeled time, 2 ms or
 * watch's, until the core waits for the next, at most 400 ms or watch's
 * limit; watch, when not NULL, looks after each chunk. A stop, a failed
 * look, or a core still elsewhere at the limit fails the check, saying
 * where the core is or the stop. paris_issue() is the same unwatched, and
 * paris_issue_steps() issues steps in order, each of which must
 * complete.
 */
bool		paris_issue_watched(test_context_t *context,
		    const paris_machine_t *pm, const char *name,
		    const uint32_t *args, size_t nargs,
		    const paris_watch_t *watch);
bool		paris_issue(test_context_t *context, const paris_machine_t *pm,
		    const char *name, const uint32_t *args, size_t nargs);
bool		paris_issue_steps(test_context_t *context,
		    const paris_machine_t *pm, const paris_step_t *steps,
		    size_t count);

/* Issue the steps of paris_cold_boot[] that set_up holds, in order. */
bool		paris_set_up_as_cold_boot(test_context_t *context,
		    const paris_machine_t *pm, paris_set_up_t set_up);

/*
 * Pop exactly count answers from the output FIFO into words: the FIFO
 * must hold that many and no more. name names the answers in failures.
 */
bool		paris_read_answers(test_context_t *context,
		    const paris_machine_t *pm, const char *name,
		    uint32_t *words, size_t count);

/*
 * Every processor's value of a field of length bits at address, read
 * from processor memory through a fresh view of the array: bit i of the
 * value at address + i, the fieldwise layout (manual 5.2), and processor
 * 16c + j of chip c on its memory data pin j. *Inference:* the pin
 * order; no source states it.
 */
bool		paris_read_field(test_context_t *context,
		    const paris_machine_t *pm, uint32_t address,
		    uint32_t length, uint32_t values[PARIS_PROCESSORS]);

#endif /* CM2_TESTS_PARIS_MACHINE_H */

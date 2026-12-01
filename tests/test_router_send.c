/*
 * Paris sends through the 6.1.04 image's router routines, driven through
 * the native API on tests/support/paris_machine.h's booted machine, and
 * checked against a message-level oracle written here. The machines are
 * that file's 8,192-processor CM-2 with Beta chips, as
 * tests/data/cm2-8k.conf names them, and the same machine with Boxer
 * chips, each booted from CMOST 6.1.1's CM-2 image (microcode version
 * 6104; research survey 34).
 *
 * CM2_RUNTIME_DIR names the cm-runtime-6104 directory, whose
 * microcode-cm2/ holds the image and its symbol file; the checks are
 * skipped, with a message, when it is unset. Every routine's dispatch
 * code comes from the user's symbol file at run time, through
 * cm2_machine_issue(); this file names routines only.
 *
 * The send. At a VP ratio of 1 the Paris library sends without SPRINT
 * (router-fe.lisp on tape 2, SEND-SPRINT-DECISION: SPRINT sending starts
 * at a purely virtual cube address of two bits), by one macroinstruction
 * per combiner, OCM:SEND-WITH-OVERWRITE, OCM:SEND-WITH-ADD,
 * OCM:SEND-WITH-LOGIOR or OCM:SEND-WITH-UNSIGNED-MAX (VP-REGULAR-SEND).
 * Each takes nine 12/20 words, every value in bits 19:0 and bits 31:20
 * of the words after the first 0: the destination field, the address
 * field, the source field, the length, the VP increments of the
 * destination, the address and the source, the notify field and its VP
 * increment (router/f6102/router-entrypoints.lisp, generated from the
 * microcode's argument list). The address field holds the destination's
 * physical processor address, its four processor bits first, then its
 * chip address (router-uc.lisp, DELIVERY-RELATIVIZE-ADDRESS, which XORs
 * the chip address bits with the self address that cold boot leaves at
 * the location the fixture's record 247 names). The microcode clears
 * the notify field and sets it where a message arrives, and combines
 * what arrives with the destination where it arrives: overwrite stores
 * one message, add adds, logior ORs, and unsigned max keeps the larger,
 * each with the destination as it was (router-uc.lisp, DELIVERY-SETUP
 * and the combiners SEND-WITH-OVERWRITE-COMBINER to
 * SEND-WITH-UNSIGNED-MAX-COMBINER). Only processors whose context flag
 * is set send: DELIVERY-SETUP copies the context flag for the delivery
 * loop.
 *
 * The oracle. A send is a set of messages, one from each selected
 * processor, to the processor its address field names. Each destination
 * receives the combination of the messages addressed to it, under add
 * the sum modulo 2^length, under logior the OR, under unsigned max the
 * largest, under overwrite one of them; a processor that receives none
 * keeps its destination and has its notify bit clear. The oracle works
 * on values read from memory before the send and knows nothing of
 * petit cycles, rows, wires or parity: it is the specification the
 * cycle-by-cycle router must meet. Each send also states how many
 * processors it selects, so a send that selected none, and so expected
 * nothing to change, cannot pass for one that worked.
 *
 * The sends, on each machine in turn: a permutation, every processor
 * sending to the next; groups of four senders sharing a destination,
 * first on one chip, then across four chips, under each combiner, under
 * unsigned max with half the destinations larger than every message;
 * and a buffered send, four processors of every chip each sending
 * across every dimension, which must reach the state in which a latch
 * deliver that loaded empty-p would cut off a waiting message
 * (run_buffered()).
 * Destinations start at values no source takes, so a destination the
 * send must leave alone or combine with is never mistaken for a message.
 *
 * Errors. Cold boot's write of 0xe to the chips' error register, which
 * the set-up repeats, sets Error-Enable [BETA pp. 16, 21-22], so a
 * message-parity error (code 0) would drive each chip's error pin. Every
 * send checks every chip's error code register for code 0 afterwards.
 *
 * The machine's state. A fresh boot is not cold boot (manual 16.4). The
 * set-up is paris_machine.h's router set-up, PARIS_SET_UP_ROUTER, a
 * subset of cold boot's own macroinstructions with the values cold boot
 * passes on this machine, followed here by cold boot's computation of
 * every processor's physical self address, as historical/fixtures/
 * coldboot-macros-6104.txt (SHA-256 3fb0bed56610679759d29c67b141fca7
 * 319ac57650550690172364ba84efb2f6) records it. It stands in for cold
 * boot and does not replace it. Nothing is written through any other
 * path.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/machine.h>

#include "core/machine_impl.h"
#include "net/net.h"
#include "support/paris_machine.h"
#include "harness.h"

/* A microcycle limit no case reaches unless a routine runs away. */
#define MICROCYCLES		UINT64_C(1000000000)

/*
 * The chunk a watched send runs in: below one microcycle at 7 MHz, so
 * that the watch sees the routers between any two bundles that are a
 * microcycle or more apart; and the most modeled time a watched send
 * may take, about ten times the 0.4 ms the buffered send takes on
 * either kind, so that a send that never ends fails after 40,000 looks
 * rather than the four million of the unwatched limit.
 */
#define WATCH_CHUNK_NS		UINT64_C(100)
#define WATCH_LIMIT_NS		UINT64_C(4000000)

#define PROCESSOR_BITS		4	/* a chip's processors, address bits */
#define ADDRESS_LENGTH		13	/* the processor address bits */

/*
 * Where cold boot computes the self addresses (fixture records 223 to
 * 247): the scratch field S of 34 bits, its context save at S + 34 and
 * swap space at S + 35, and the self address's own field, 16 bits,
 * processor bits first.
 */
#define SELF_WORK		UINT32_C(1024)		/* S */
#define SELF_ADDRESS		UINT32_C(261)
#define SELF_LENGTH		UINT32_C(16)

/*
 * The program's fields, in the VP memory above 0x600: the address field
 * of ADDRESS_LENGTH bits, a constant to add to it, the source, the
 * destination, the notify bit, a scratch copy of the address, and the
 * multiplier and product of the sources' hash.
 */
#define FIELD_ADDRESS		UINT32_C(0x1000)
#define FIELD_STEP		UINT32_C(0x1010)
#define FIELD_SOURCE		UINT32_C(0x1020)
#define FIELD_DEST		UINT32_C(0x1040)
#define FIELD_NOTIFY		UINT32_C(0x1060)
#define FIELD_SCRATCH		UINT32_C(0x1070)
#define FIELD_PRODUCT		UINT32_C(0x1080)
#define FIELD_MULTIPLIER	UINT32_C(0x10a0)
#define MESSAGE_LENGTH		UINT32_C(32)
#define PRODUCT_LENGTH		UINT32_C(32)

/*
 * The sources' hash: the self address times HASH_MULTIPLIER, an odd
 * constant (Knuth's multiplicative hashing, 2^16 over the golden ratio),
 * whose low HASH_LENGTH bits are distinct for every self address, with
 * the HASH_TOP_LENGTH bits above them set (prepare_sources()).
 */
#define HASH_MULTIPLIER		UINT32_C(0x9e37)
#define HASH_LENGTH		UINT32_C(13)
#define HASH_TOP_LENGTH		(MESSAGE_LENGTH / 2 - HASH_LENGTH)

/* How a send combines the messages that reach one destination. */
typedef enum combiner {
	COMBINE_OVERWRITE,
	COMBINE_ADD,
	COMBINE_LOGIOR,
	COMBINE_UNSIGNED_MAX
} combiner_t;

/* A combiner's routine and its name in failures. */
typedef struct send_routine {
	combiner_t	 combiner;
	const char	*routine;
	const char	*name;
} send_routine_t;

static const send_routine_t send_routines[] = {
	{ COMBINE_OVERWRITE, "OCM:SEND-WITH-OVERWRITE", "overwrite" },
	{ COMBINE_ADD, "OCM:SEND-WITH-ADD", "add" },
	{ COMBINE_LOGIOR, "OCM:SEND-WITH-LOGIOR", "logior" },
	{ COMBINE_UNSIGNED_MAX, "OCM:SEND-WITH-UNSIGNED-MAX", "unsigned max" },
};

/*
 * Every processor's fields, read from memory: before a send what the
 * oracle reads (read_send_inputs()), after it what the send changes
 * (read_send_results()).
 */
typedef struct send_fields {
	uint32_t	address[PARIS_PROCESSORS];
	uint32_t	source[PARIS_PROCESSORS];
	uint32_t	dest[PARIS_PROCESSORS];
	uint32_t	notify[PARIS_PROCESSORS];
	uint32_t	context[PARIS_PROCESSORS];
} send_fields_t;

/*
 * What the oracle expects of a send: each processor's destination and
 * notify bit after it, and the messages addressed to processor p,
 * messages[first[p]] to messages[first[p + 1] - 1], of which under
 * overwrite its destination must be one; how many processors send and
 * how many receive; and how many receivers keep their destination as it
 * was, under unsigned max those whose destination is larger than every
 * message addressed to them.
 */
typedef struct send_expectation {
	uint32_t	dest[PARIS_PROCESSORS];
	uint32_t	notify[PARIS_PROCESSORS];
	uint32_t	first[PARIS_PROCESSORS + 1];
	uint32_t	messages[PARIS_PROCESSORS];
	uint32_t	senders;
	uint32_t	notified;
	uint32_t	kept;
} send_expectation_t;

/*
 * The word of flipper masks cold boot's self-address computation passes
 * to PHYSICAL-FLIP-INTERNAL for a set of flipper groups: flip 0 has bits
 * 7:0 set when groups has bit 0 and bits 15:8 when it has bit 1, flip 1
 * likewise for bits 2 and 3; the word carries flip 1 in bits 31:16. For
 * router dimension i the groups are i itself (fixture record 229), and
 * for processor bit j the one group j, 1 << j (record 242).
 */
static uint32_t
self_address_flips(uint32_t groups)
{
	uint32_t flip0 = ((groups & 1) != 0 ? 0xffu : 0) |
	    ((groups & 2) != 0 ? 0xff00u : 0);
	uint32_t flip1 = ((groups & 4) != 0 ? 0xffu : 0) |
	    ((groups & 8) != 0 ? 0xff00u : 0);

	return (PARIS_WORD_16_16(flip1, flip0));
}

/*
 * Cold boot's computation of every processor's physical self address
 * (fixture records 223 to 247), with its values on this machine, issued
 * as the fixture gives it: the 34-bit constant 1 at S with processor
 * 0's bit cleared; for each router dimension the context saved, a flip,
 * a cube swap and the flip back, the context restored and loaded from
 * S, the swapped bits moved into S and the dimension's address bit set
 * from S; SET-FIRST-PROC-ON-CHIP; for each of the four processor bits a
 * flip, the context loaded from S, the flipped bits moved into S and
 * the bit set from S; then the 16 address bits moved to the self
 * address's own field. check_self_addresses() checks the result.
 */
static bool
compute_self_addresses(test_context_t *context, const paris_machine_t *pm)
{
	const paris_step_t start[] = {
		/* 223: no argument. */
		PARIS_STEP("PHYSICAL-SET-CONTEXT", 0),
		/* 224: destination; length : value. */
		PARIS_STEP("PHYSICAL-LOAD-CONSTANT-16", SELF_WORK,
		    PARIS_WORD_12_20(16, 1)),
		PARIS_STEP("PHYSICAL-LOAD-CONSTANT-16", SELF_WORK + 16,
		    PARIS_WORD_12_20(16, 0)),
		PARIS_STEP("PHYSICAL-LOAD-CONSTANT-16", SELF_WORK + 32,
		    PARIS_WORD_12_20(2, 0)),
		/* 225: processor; 0 : destination; 0 : length; the value. */
		PARIS_STEP("PHYSICAL-WRITE-PROCESSOR-N", 0,
		    PARIS_WORD_12_20(0, SELF_WORK), PARIS_WORD_12_20(0, 1), 0),
	};
	const paris_step_t middle[] = {
		/* 236: no argument; 237: destination. */
		PARIS_STEP("PHYSICAL-SET-CONTEXT", 0),
		PARIS_STEP("SET-FIRST-PROC-ON-CHIP", SELF_WORK),
		/* 238: destination; length : source. */
		PARIS_STEP("PHYSICAL-LOGNOT", SELF_WORK,
		    PARIS_WORD_12_20(1, SELF_WORK)),
		/* 239: address. */
		PARIS_STEP("PHYSICAL-LOAD-CONTEXT-ALWAYS", SELF_WORK),
		/* 240: destination; length : value. */
		PARIS_STEP("PHYSICAL-LOAD-CONSTANT-16", SELF_WORK + 1,
		    PARIS_WORD_12_20(16, 0)),
		PARIS_STEP("PHYSICAL-LOAD-CONSTANT-16", SELF_WORK + 17,
		    PARIS_WORD_12_20(16, 0)),
		PARIS_STEP("PHYSICAL-LOAD-CONSTANT-16", SELF_WORK + 33,
		    PARIS_WORD_12_20(1, 0)),
	};
	const paris_step_t finish[] = {
		/* 246: no argument; 247: destination; 0 : source; 0 : length */
		PARIS_STEP("PHYSICAL-SET-CONTEXT", 0),
		PARIS_STEP("PHYSICAL-MOVE", SELF_ADDRESS,
		    PARIS_WORD_12_20(0, SELF_WORK + 1),
		    PARIS_WORD_12_20(0, SELF_LENGTH)),
	};

	if (!paris_issue_steps(context, pm, start, CM2_NITEMS(start)))
		return (false);
	for (uint32_t i = 0; i < PARIS_ROUTER_DIMENSIONS; i++) {
		const paris_step_t dimension[] = {
			/* 226 to 228: save the context at S + 34. */
			PARIS_STEP("PHYSICAL-SET-CONTEXT", 0),
			PARIS_STEP("PHYSICAL-STORE-CONTEXT", SELF_WORK + 34),
			PARIS_STEP("PHYSICAL-SET-CONTEXT", 0),
			/* 229: destination; length : source; the flips. */
			PARIS_STEP("PHYSICAL-FLIP-INTERNAL", SELF_WORK + 17,
			    PARIS_WORD_12_20(17, SELF_WORK),
			    self_address_flips(i)),
			/* 230: destination; length : source. */
			PARIS_STEP("PHYSICAL-CUBE-SWAP-INTERNAL",
			    SELF_WORK + 35, PARIS_WORD_12_20(17,
			    SELF_WORK + 17)),
			/* 231: the flip back. */
			PARIS_STEP("PHYSICAL-FLIP-INTERNAL", SELF_WORK + 17,
			    PARIS_WORD_12_20(17, SELF_WORK + 35),
			    self_address_flips(i)),
			/* 232, 233: the context restored, then from S. */
			PARIS_STEP("PHYSICAL-LOAD-CONTEXT", SELF_WORK + 34),
			PARIS_STEP("PHYSICAL-LOAD-CONTEXT-ALWAYS", SELF_WORK),
			/* 234: destination; 0 : source; 0 : length. */
			PARIS_STEP("PHYSICAL-MOVE", SELF_WORK,
			    PARIS_WORD_12_20(0, SELF_WORK + 17),
			    PARIS_WORD_12_20(0, 17)),
			/* 235: destination; length : source. */
			PARIS_STEP("PHYSICAL-LOGNOT", SELF_WORK + 5 + i,
			    PARIS_WORD_12_20(1, SELF_WORK)),
		};

		if (!paris_issue_steps(context, pm, dimension,
		    CM2_NITEMS(dimension)))
			return (false);
	}
	if (!paris_issue_steps(context, pm, middle, CM2_NITEMS(middle)))
		return (false);
	for (uint32_t j = 0; j < PROCESSOR_BITS; j++) {
		const paris_step_t bit[] = {
			/* 241: no argument; 242: as 229, group j. */
			PARIS_STEP("PHYSICAL-SET-CONTEXT", 0),
			PARIS_STEP("PHYSICAL-FLIP-INTERNAL", SELF_WORK + 17,
			    PARIS_WORD_12_20(17, SELF_WORK),
			    self_address_flips(1U << j)),
			/* 243: address. */
			PARIS_STEP("PHYSICAL-LOAD-CONTEXT-ALWAYS", SELF_WORK),
			/* 244: destination; 0 : source; 0 : length. */
			PARIS_STEP("PHYSICAL-MOVE", SELF_WORK,
			    PARIS_WORD_12_20(0, SELF_WORK + 17),
			    PARIS_WORD_12_20(0, 17)),
			/* 245: destination; length : source. */
			PARIS_STEP("PHYSICAL-LOGNOT", SELF_WORK + 1 + j,
			    PARIS_WORD_12_20(1, SELF_WORK)),
		};

		if (!paris_issue_steps(context, pm, bit, CM2_NITEMS(bit)))
			return (false);
	}
	return (paris_issue_steps(context, pm, finish, CM2_NITEMS(finish)));
}

/* Every processor's self address must be its own number. */
static bool
check_self_addresses(test_context_t *context, const paris_machine_t *pm)
{
	static uint32_t self[PARIS_PROCESSORS];

	if (!paris_read_field(context, pm, SELF_ADDRESS, SELF_LENGTH, self))
		return (false);
	for (uint32_t p = 0; p < PARIS_PROCESSORS; p++) {
		if (!TEST_REQUIRE(context, self[p] == p, "processor %u's "
		    "self address is 0x%x", (unsigned int)p, self[p]))
			return (false);
	}
	return (true);
}

/* Cold boot's router set-up and every processor's self address. */
static bool
set_up_router_machine(test_context_t *context, const paris_machine_t *pm)
{
	if (!paris_set_up_as_cold_boot(context, pm, PARIS_SET_UP_ROUTER))
		return (false);
	if (!compute_self_addresses(context, pm))
		return (false);
	return (check_self_addresses(context, pm));
}

/*
 * A booted machine of kind, set up by set_up_router_machine(), or false
 * with nothing left allocated.
 */
static bool
open_router_machine(test_context_t *context, cm2_chip_kind_t kind,
    paris_machine_t *pm)
{
	if (!paris_start_machine(context, kind, MICROCYCLES, pm))
		return (false);
	if (set_up_router_machine(context, pm))
		return (true);
	paris_stop_machine(pm);
	return (false);
}

/*
 * Every chip's error code register must be free of code 0, message
 * parity [BETA p. 16].
 */
static bool
check_no_parity_error(test_context_t *context, const paris_machine_t *pm,
    const char *what)
{
	cm2_array_item_t item = {
		.kind = CM2_ARRAY_ITEM_CHIP,
		.field = CM2_ARRAY_CHIP_ERROR_CODE,
	};
	cm2_array_view_t view;
	cm2_error_t error;
	uint64_t codes;

	if (!TEST_REQUIRE_STATUS(context, machine_array_view(pm->m, &view,
	    &error), CM2_OK, &error))
		return (false);
	for (uint32_t chip = 0; chip < PARIS_CHIPS; chip++) {
		item.chip = chip;
		if (!TEST_REQUIRE_STATUS(context, cm2_array_read(&view, &item,
		    &codes, &error), CM2_OK, &error))
			return (false);
		if (!TEST_REQUIRE(context, (codes & 1) == 0, "%s: chip %u "
		    "raised message parity (error codes 0x%llx)", what,
		    (unsigned int)chip, (unsigned long long)codes))
			return (false);
	}
	return (true);
}

/* A field read from every processor, and where its values go. */
typedef struct field_read {
	uint32_t	 address;
	uint32_t	 length;
	uint32_t	*values;
} field_read_t;

/* Every processor's value of each of count fields, from memory. */
static bool
read_fields(test_context_t *context, const paris_machine_t *pm,
    const field_read_t *reads, size_t count)
{
	for (size_t i = 0; i < count; i++) {
		if (!paris_read_field(context, pm, reads[i].address,
		    reads[i].length, reads[i].values))
			return (false);
	}
	return (true);
}

/*
 * What the oracle reads before a send: every processor's address,
 * source, destination and context flag.
 */
static bool
read_send_inputs(test_context_t *context, const paris_machine_t *pm,
    send_fields_t *fields)
{
	const field_read_t reads[] = {
		{ FIELD_ADDRESS, ADDRESS_LENGTH, fields->address },
		{ FIELD_SOURCE, MESSAGE_LENGTH, fields->source },
		{ FIELD_DEST, MESSAGE_LENGTH, fields->dest },
		{ PARIS_CONTEXT_FLAG, 1, fields->context },
	};

	return (read_fields(context, pm, reads, CM2_NITEMS(reads)));
}

/*
 * What a send changes, the fields the check compares: every processor's
 * destination and notify bit.
 */
static bool
read_send_results(test_context_t *context, const paris_machine_t *pm,
    send_fields_t *fields)
{
	const field_read_t reads[] = {
		{ FIELD_DEST, MESSAGE_LENGTH, fields->dest },
		{ FIELD_NOTIFY, 1, fields->notify },
	};

	return (read_fields(context, pm, reads, CM2_NITEMS(reads)));
}

/* value combined with message under combiner, in MESSAGE_LENGTH bits. */
static uint32_t
combine(combiner_t combiner, uint32_t value, uint32_t message)
{
	switch (combiner) {
	case COMBINE_OVERWRITE:
		return (message);
	case COMBINE_ADD:
		return (value + message);
	case COMBINE_LOGIOR:
		return (value | message);
	case COMBINE_UNSIGNED_MAX:
		return (value > message ? value : message);
	}
	return (value);
}

/*
 * The oracle: from the fields before a send, what the send must leave
 * (header comment). Each selected sender's message goes to the processor
 * its address names. Under overwrite the destination is one of the
 * messages, so want->dest holds the last of them and the check asks only
 * for membership in the target's list (destination_ok()); the lists are
 * gathered by target in two passes, a count and a placement, so that
 * the check scans only the target's own messages. Last, the receivers
 * left with the destination they had are counted.
 */
static void
oracle(combiner_t combiner, const send_fields_t *before,
    send_expectation_t *want)
{
	uint32_t next[PARIS_PROCESSORS];

	bcopy(before->dest, want->dest, sizeof(want->dest));
	bzero(want->notify, sizeof(want->notify));
	bzero(want->first, sizeof(want->first));
	want->senders = 0;
	want->notified = 0;
	for (uint32_t s = 0; s < PARIS_PROCESSORS; s++) {
		uint32_t target = before->address[s];

		if (before->context[s] == 0)
			continue;
		want->senders++;
		want->dest[target] = combine(combiner, want->dest[target],
		    before->source[s]);
		want->notified += want->notify[target] == 0 ? 1 : 0;
		want->notify[target] = 1;
		want->first[target + 1]++;
	}

	/* first[p + 1] holds p's count; make it the end of p's list. */
	for (uint32_t p = 0; p < PARIS_PROCESSORS; p++) {
		want->first[p + 1] += want->first[p];
		next[p] = want->first[p];
	}
	for (uint32_t s = 0; s < PARIS_PROCESSORS; s++) {
		if (before->context[s] != 0)
			want->messages[next[before->address[s]]++] =
			    before->source[s];
	}

	want->kept = 0;
	for (uint32_t p = 0; p < PARIS_PROCESSORS; p++) {
		if (want->notify[p] != 0 && want->dest[p] == before->dest[p])
			want->kept++;
	}
}

/*
 * Whether processor p's destination after the send, got, is what the
 * oracle allows: its expected value, or under overwrite, where messages
 * arrived, any one of them.
 */
static bool
destination_ok(combiner_t combiner, const send_expectation_t *want,
    uint32_t p, uint32_t got)
{
	if (combiner != COMBINE_OVERWRITE || want->notify[p] == 0)
		return (got == want->dest[p]);
	for (uint32_t m = want->first[p]; m < want->first[p + 1]; m++) {
		if (want->messages[m] == got)
			return (true);
	}
	return (false);
}

/*
 * Send with routine from the fields in memory, watched by watch unless it
 * is NULL. Exactly senders processors must be selected before the send,
 * and at least one processor must be a destination. Under unsigned max
 * some receivers, but not all, must have a destination larger than
 * every message they receive, so that both a receive that discarded the
 * destination and one that never took a message would fail. Then every
 * processor's destination and notify bit must be what the oracle
 * expects, and no chip may have raised message parity.
 */
static bool
send_and_check(test_context_t *context, const paris_machine_t *pm,
    const send_routine_t *routine, const paris_watch_t *watch,
    uint32_t senders, const char *what)
{
	/* destination; then 0 : each value (router-entrypoints.lisp). */
	const uint32_t words[] = { FIELD_DEST,
	    PARIS_WORD_12_20(0, FIELD_ADDRESS),
	    PARIS_WORD_12_20(0, FIELD_SOURCE),
	    PARIS_WORD_12_20(0, MESSAGE_LENGTH),
	    PARIS_WORD_12_20(0, PARIS_VPS), PARIS_WORD_12_20(0, PARIS_VPS),
	    PARIS_WORD_12_20(0, PARIS_VPS), PARIS_WORD_12_20(0, FIELD_NOTIFY),
	    PARIS_WORD_12_20(0, PARIS_VPS) };
	static send_fields_t before, after;
	static send_expectation_t want;

	if (!read_send_inputs(context, pm, &before))
		return (false);
	oracle(routine->combiner, &before, &want);
	if (!TEST_REQUIRE(context, want.senders == senders && want.notified > 0,
	    "%s, %s send: %u processors selected, expected %u, sending to %u "
	    "destinations", what, routine->name, want.senders, senders,
	    want.notified))
		return (false);
	if (!TEST_REQUIRE(context, routine->combiner != COMBINE_UNSIGNED_MAX ||
	    (want.kept > 0 && want.kept < want.notified), "%s, %s send: %u of "
	    "%u receivers keep a destination larger than their messages, "
	    "expected some but not all", what, routine->name, want.kept,
	    want.notified))
		return (false);

	if (!paris_issue_watched(context, pm, routine->routine, words,
	    CM2_NITEMS(words), watch))
		return (false);

	if (!read_send_results(context, pm, &after))
		return (false);
	for (uint32_t p = 0; p < PARIS_PROCESSORS; p++) {
		bool dest_ok = destination_ok(routine->combiner, &want, p,
		    after.dest[p]);

		if (!TEST_REQUIRE(context, dest_ok &&
		    after.notify[p] == want.notify[p], "%s, %s send: "
		    "processor %u received 0x%08x with notify %u, expected "
		    "0x%08x with notify %u", what, routine->name,
		    (unsigned int)p, after.dest[p], after.notify[p],
		    want.dest[p], want.notify[p]))
			return (false);
	}
	return (check_no_parity_error(context, pm, what));
}

/*
 * Every processor selected, and each processor's source: its self
 * address in bits 15:0, and in bits 31:16 a hash of it, its product
 * with HASH_MULTIPLIER in bits 28:16 and ones in bits 31:29. Under
 * overwrite a destination that took some bits from one message and the
 * rest from another would almost never equal a third sender's message,
 * as it could if each bit of the high half followed one bit of the low
 * half, as the complement does; and bits 26 to 31 are never all 0,
 * which run_buffered() rests on.
 */
static bool
prepare_sources(test_context_t *context, const paris_machine_t *pm)
{
	const paris_step_t steps[] = {
		/* No argument (fixture record 219). */
		PARIS_STEP("PHYSICAL-SET-CONTEXT", 0),
		/* destination; 0 : source; 0 : length. */
		PARIS_STEP("PHYSICAL-MOVE-ALWAYS", FIELD_SOURCE,
		    PARIS_WORD_12_20(0, SELF_ADDRESS),
		    PARIS_WORD_12_20(0, SELF_LENGTH)),
		/* destination; length; the constant. */
		PARIS_STEP("MOVE-CONSTANT-INTERNAL-ALWAYS", FIELD_MULTIPLIER,
		    SELF_LENGTH, HASH_MULTIPLIER),
		/*
		 * destination; destination length : source 1; source 1
		 * length : source 2; source 2 length : 0, the words
		 * CM:u-multiply-3-3L issues (integer/f6101/
		 * integer-entrypoints.lisp on tape 2, mult-divide.lisp).
		 */
		PARIS_STEP("OCM:UNSIGNED-MULTIPLY", FIELD_PRODUCT,
		    PARIS_WORD_12_20(PRODUCT_LENGTH, SELF_ADDRESS),
		    PARIS_WORD_12_20(SELF_LENGTH, FIELD_MULTIPLIER),
		    PARIS_WORD_12_20(SELF_LENGTH, 0)),
		PARIS_STEP("PHYSICAL-MOVE-ALWAYS", FIELD_SOURCE + SELF_LENGTH,
		    PARIS_WORD_12_20(0, FIELD_PRODUCT),
		    PARIS_WORD_12_20(0, HASH_LENGTH)),
		PARIS_STEP("MOVE-CONSTANT-INTERNAL-ALWAYS",
		    FIELD_SOURCE + SELF_LENGTH + HASH_LENGTH, HASH_TOP_LENGTH,
		    (UINT32_C(1) << HASH_TOP_LENGTH) - 1),
	};

	return (paris_issue_steps(context, pm, steps, CM2_NITEMS(steps)));
}

/*
 * Each processor's destination: the complement of its self address in
 * bits 15:0 and the address in bits 31:16. Its bits 15:0 are 0xe000 or
 * more and a source's are below 2^13, so it equals no source, a
 * destination left as it was is never taken for a message, and every
 * combiner but overwrite folds a value other than 0 into what arrives
 * (router-uc.lisp: overwrite receives in place, add, logior and
 * unsigned max into a temporary that the combiner folds into the
 * destination).
 */
static bool
prepare_destinations(test_context_t *context, const paris_machine_t *pm)
{
	const paris_step_t steps[] = {
		/* destination; length : source. */
		PARIS_STEP("OCM:LOGNOT-ALWAYS", FIELD_DEST,
		    PARIS_WORD_12_20(SELF_LENGTH, SELF_ADDRESS)),
		/* destination; 0 : source; 0 : length. */
		PARIS_STEP("PHYSICAL-MOVE-ALWAYS", FIELD_DEST + SELF_LENGTH,
		    PARIS_WORD_12_20(0, SELF_ADDRESS),
		    PARIS_WORD_12_20(0, SELF_LENGTH)),
	};

	return (paris_issue_steps(context, pm, steps, CM2_NITEMS(steps)));
}

/*
 * Destinations larger than every message: bits 31:16 set to 0xffff in
 * each processor whose self-address bit 3 is set, half the receivers of
 * a combining send. Such a destination's low half, the complement of
 * the self address (prepare_destinations()), is 0xe000 or more, and
 * every source's low half is below 0x2000 (prepare_sources()), so the
 * raised destination is larger than every message. Under unsigned max
 * these destinations must keep their value and have their notify bit
 * set, while the others, below every source, must take the largest
 * message.
 *
 * The move is conditional: VP routines such as MOVE-CONSTANT-INTERNAL
 * take their context from the context flag's field (research survey
 * 34), which a PHYSICAL- context load does not write, so the bit is
 * copied into that field, and OCMI::SET-CONTEXT, cold boot's record
 * 220, selects every processor again afterwards. CM:u-move-constant-1L
 * of fewer than 32 bits issues MOVE-CONSTANT-INTERNAL, the destination
 * and the length, then the constant as one raw word
 * (integer/f6101/initial-paris-functions.lisp and
 * integer-entrypoints.lisp on tape 2).
 */
static bool
raise_some_destinations(test_context_t *context, const paris_machine_t *pm)
{
	const paris_step_t steps[] = {
		/* destination; 0 : source; 0 : length. */
		PARIS_STEP("PHYSICAL-MOVE-ALWAYS", PARIS_CONTEXT_FLAG,
		    PARIS_WORD_12_20(0, SELF_ADDRESS + 3),
		    PARIS_WORD_12_20(0, 1)),
		/* destination; length; the constant. */
		PARIS_STEP("MOVE-CONSTANT-INTERNAL", FIELD_DEST + SELF_LENGTH,
		    SELF_LENGTH, 0xffff),
		/* No argument. */
		PARIS_STEP("OCMI::SET-CONTEXT", 0),
	};

	return (paris_issue_steps(context, pm, steps, CM2_NITEMS(steps)));
}

/* Each processor's address: its self address plus step, wrapped. */
static bool
address_self_plus(test_context_t *context, const paris_machine_t *pm,
    uint32_t step)
{
	const paris_step_t steps[] = {
		PARIS_STEP("PHYSICAL-MOVE-ALWAYS", FIELD_SCRATCH,
		    PARIS_WORD_12_20(0, SELF_ADDRESS),
		    PARIS_WORD_12_20(0, ADDRESS_LENGTH)),
		/* destination; length; the constant. */
		PARIS_STEP("MOVE-CONSTANT-INTERNAL-ALWAYS", FIELD_STEP,
		    ADDRESS_LENGTH, step),
		/* destination; length : source 1; 0 : source 2. */
		PARIS_STEP("U-ADD-3", FIELD_ADDRESS,
		    PARIS_WORD_12_20(ADDRESS_LENGTH, FIELD_SCRATCH),
		    PARIS_WORD_12_20(0, FIELD_STEP)),
	};

	return (paris_issue_steps(context, pm, steps, CM2_NITEMS(steps)));
}

/*
 * Each processor's address: its self address with count bits from bit
 * first cleared, so that 2^count senders share each destination.
 */
static bool
address_self_cleared(test_context_t *context, const paris_machine_t *pm,
    uint32_t first, uint32_t count)
{
	const paris_step_t steps[] = {
		PARIS_STEP("PHYSICAL-MOVE-ALWAYS", FIELD_ADDRESS,
		    PARIS_WORD_12_20(0, SELF_ADDRESS),
		    PARIS_WORD_12_20(0, ADDRESS_LENGTH)),
		PARIS_STEP("MOVE-CONSTANT-INTERNAL-ALWAYS",
		    FIELD_ADDRESS + first, count, 0),
	};

	return (paris_issue_steps(context, pm, steps, CM2_NITEMS(steps)));
}

/*
 * One send under each combiner from the fields in memory, each into the
 * destinations prepare_destinations() writes, under unsigned max some of
 * them raised above every message by raise_some_destinations(), each
 * from every processor and checked against the oracle. Under add and
 * logior the destinations prepare_destinations() writes already show a
 * receive that discarded them, and overwrite discards them by rule.
 */
static bool
send_under_each_combiner(test_context_t *context, const paris_machine_t *pm,
    const char *what)
{
	for (size_t r = 0; r < CM2_NITEMS(send_routines); r++) {
		if (!prepare_destinations(context, pm))
			return (false);
		if (send_routines[r].combiner == COMBINE_UNSIGNED_MAX) {
			if (!raise_some_destinations(context, pm))
				return (false);
		}
		if (!send_and_check(context, pm, &send_routines[r], NULL,
		    PARIS_PROCESSORS, what))
			return (false);
	}
	return (true);
}

/*
 * Every processor sends its source to the next, one message each, so
 * the combiner does not matter and overwrite stands for all four.
 */
static bool
run_permutation(test_context_t *context, const paris_machine_t *pm,
    const char *what)
{
	if (!prepare_sources(context, pm))
		return (false);
	if (!address_self_plus(context, pm, 1))
		return (false);
	if (!prepare_destinations(context, pm))
		return (false);
	return (send_and_check(context, pm, &send_routines[0], NULL,
	    PARIS_PROCESSORS, what));
}

/*
 * Groups of four senders share a destination: first four processors of
 * one chip (address bits 0 and 1 cleared), then four processors on four
 * chips (bits 4 and 5, the first two chip bits).
 */
static bool
run_combining(test_context_t *context, const paris_machine_t *pm,
    const char *what)
{
	static const uint32_t first_bits[] = { 0, PROCESSOR_BITS };

	if (!prepare_sources(context, pm))
		return (false);
	for (size_t f = 0; f < CM2_NITEMS(first_bits); f++) {
		if (!address_self_cleared(context, pm, first_bits[f], 2))
			return (false);
		if (!send_under_each_combiner(context, pm, what))
			return (false);
	}
	return (true);
}

/*
 * The routers' committed state, every bundle issued so far executed, or
 * NULL with a check failed.
 */
static const router_state_t *
machine_routers(test_context_t *context, const paris_machine_t *pm)
{
	const cm2_array_params_t *params;
	cm2_array_view_t view;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, machine_array_view(pm->m, &view,
	    &error), CM2_OK, &error))
		return (NULL);
	params = cm2_array_parameters(machine_array(pm->m));
	if (!TEST_REQUIRE(context,
	    params->part_self[CM2_ARRAY_PART_ROUTER] != NULL,
	    "the machine has no router"))
		return (NULL);
	return (router_current(params->part_self[CM2_ARRAY_PART_ROUTER]));
}

/* What the buffered send's watch has found over its looks. */
typedef struct buffer_watch {
	uint32_t	rows;		/* B, the kind's buffer rows */
	uint32_t	looks;		/* chips seen just after cycle 44 */
	bool		fed_row_empty;	/* the case the send must reach */
} buffer_watch_t;

/*
 * A look at every router between bundles. A router whose last ROUTE had
 * cycle field 44 is between the send's latch deliver of cycle 44 and the
 * next ROUTE, which no other bundle of the llsr changes; there, a row
 * whose empty-p is clear, so that its buffer still feeds the heart, and
 * to which latch empty-p's formula, its zero detector OR NOT its
 * message-present bit, gives 1, is the case the send must reach. Rows
 * without a checker have a zero detector of 0. No two of the send's
 * messages share a destination, so none folds into another and each
 * row's message-present bit out of the combiner is its forward
 * message-present bit.
 */
static bool
look_at_latch_deliver(test_context_t *context, const paris_machine_t *pm,
    void *self)
{
	buffer_watch_t *watch = self;
	const router_state_t *routers = machine_routers(context, pm);
	uint32_t every_row = (1U << watch->rows) - 1;

	if (routers == NULL)
		return (false);
	for (uint32_t chip = 0; chip < PARIS_CHIPS; chip++) {
		const router_live_t *live = &routers->chip[chip].live;
		uint32_t latch_empty;

		if (live->backward || live->last_cycle != 44)
			continue;
		watch->looks++;
		latch_empty = (live->checking | ~(uint32_t)live->fwd_msgp) &
		    every_row;
		if ((~(uint32_t)live->empty_p & latch_empty) != 0)
			watch->fed_row_empty = true;
	}
	return (true);
}

/*
 * A buffered send: processors 0 to 3 of each chip, four, no more than a
 * chip's injectors on either kind, so every message enters in the first
 * petit cycle and nobody requests after it, each send a 32-bit value to
 * the processor of the same number on the chip whose address is the
 * complement of its own, so that every message crosses every dimension
 * and the four of a chip compete for each wire, and some wait in the
 * buffers for later petit cycles. The values' bits 26 to 31, which enter
 * the heart after cycle 44, are never all 0 (prepare_sources()). Read
 * between bundles, some row whose empty-p is clear must get 1 from latch
 * empty-p's formula at the latch deliver of cycle 44: under a latch
 * deliver that loaded empty-p, that row's input would turn to 0 for the
 * rest of its waiting message, and the oracle or the parity check would
 * fail. The snarfifier tester's header comment has latch deliver load
 * empty-p (snarfifier-tester.lisp on tape 2); research survey 40.1,
 * finding 17, gives the reading the router follows.
 */
static bool
run_buffered(test_context_t *context, const paris_machine_t *pm,
    uint32_t rows, const char *what)
{
	enum { SENDERS_PER_CHIP = 4 };
	const paris_step_t steps[] = {
		/*
		 * The senders, processor bits 2 and 3 clear: destination;
		 * length : source 1; 0 : source 2.
		 */
		PARIS_STEP("OCM:LOGNOR-ALWAYS-3", PARIS_CONTEXT_FLAG,
		    PARIS_WORD_12_20(1, SELF_ADDRESS + 2),
		    PARIS_WORD_12_20(0, SELF_ADDRESS + 3)),
		/* The address: the processor bits, then the chip bits... */
		PARIS_STEP("PHYSICAL-MOVE-ALWAYS", FIELD_ADDRESS,
		    PARIS_WORD_12_20(0, SELF_ADDRESS),
		    PARIS_WORD_12_20(0, PROCESSOR_BITS)),
		/* ...complemented: destination; length : source. */
		PARIS_STEP("OCM:LOGNOT-ALWAYS", FIELD_ADDRESS + PROCESSOR_BITS,
		    PARIS_WORD_12_20(ADDRESS_LENGTH - PROCESSOR_BITS,
		    SELF_ADDRESS + PROCESSOR_BITS)),
	};
	buffer_watch_t found = { .rows = rows };
	paris_watch_t watch = {
		.chunk_ns = WATCH_CHUNK_NS, .limit_ns = WATCH_LIMIT_NS,
		.look = look_at_latch_deliver, .self = &found,
	};

	if (!prepare_sources(context, pm))
		return (false);
	if (!paris_issue_steps(context, pm, steps, CM2_NITEMS(steps)))
		return (false);
	if (!prepare_destinations(context, pm))
		return (false);
	if (!send_and_check(context, pm, &send_routines[0], &watch,
	    SENDERS_PER_CHIP * PARIS_CHIPS, what))
		return (false);
	return (TEST_REQUIRE(context, found.looks > 0 && found.fed_row_empty,
	    "%s buffered send: %u looks after a latch deliver of cycle 44, "
	    "%s a fed row that latch empty-p would empty", what, found.looks,
	    found.fed_row_empty ? "with" : "without"));
}

/* A chip kind the sends run on, and its buffer rows B. */
typedef struct send_kind {
	cm2_chip_kind_t	 kind;
	const char	*name;
	uint32_t	 rows;
} send_kind_t;

static const send_kind_t send_kinds[] = {
	{ CM2_CHIP_BETA, "beta", 5 },
	{ CM2_CHIP_BOXER, "boxer", 7 },
};

/*
 * The sends on one machine, each from the state the one before left:
 * the permutation, the combining sends, and the buffered send, which
 * leaves only some processors selected. A failed send ends the run.
 */
static bool
run_sends(test_context_t *context, const paris_machine_t *pm,
    const send_kind_t *sk)
{
	if (!run_permutation(context, pm, sk->name))
		return (false);
	if (!run_combining(context, pm, sk->name))
		return (false);
	return (run_buffered(context, pm, sk->rows, sk->name));
}

/*
 * The sends on one machine of each chip kind, in turn. One machine a
 * kind keeps the cold-boot set-up to two runs a fast-path set.
 */
static void
test_sends(test_context_t *context)
{
	for (size_t k = 0; k < CM2_NITEMS(send_kinds); k++) {
		paris_machine_t pm;

		if (!open_router_machine(context, send_kinds[k].kind, &pm))
			return;
		(void)run_sends(context, &pm, &send_kinds[k]);
		paris_stop_machine(&pm);
	}
}

static const test_case_t cases[] = {
	TEST_CASE(test_sends),
};

int
main(void)
{
	return (test_main("router_send", cases, CM2_NITEMS(cases)));
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Fuzz target for the FEBI and Nexus model (design-febi.md 11.5), behind
 * the test rig's minimal sequencer (tests/support/febi_rig.h).
 *
 * An input is a 5-byte header that configures the rig, then operations of
 * 8 bytes each (a short tail is ignored):
 *
 *   header 0   bit 0 strict, bit 1 register reads fail parity, bit 2
 *              UCCSA and UCCSD writes stop, bit 3 R0 writes skew the gang;
 *              bits 4, 5 and 6 make the lines, every preparation and a
 *              read's parity flag rest on an inference; bit 7 an EEPROM
 *              image is supplied (else the empty log)
 *   header 1   input FIFO capacity, byte * 4 words
 *   header 2   input ready at this much free room
 *   header 3   the machine stops at byte * 250,000 ns; 0 for never
 *   header 4   bit 0 the sequencer is in reset, so a push stops with
 *              push-in-reset; bit 1 an applied register write's halt
 *              sample stops the machine; the other bits are ignored
 *
 *   op 0       bits 2:0 the kind (below), bits 4:3 width 1, 2, 4, 4,
 *              bit 5 write, bit 6 a master deadline, bit 7 long steps
 *   op 1       the stamp advances by byte * 13 ns, or byte * 65,536 ns
 *              with long steps, from the later of the last stamp and the
 *              last completion
 *   op 2..3    offset in the block, little-endian, aligned down to the
 *              cycle's width (the funnel refuses a misaligned cycle); or
 *              the kind's argument
 *   op 4..7    data, little-endian, cut to the width for cycles; a
 *              deadline lies (data & 0x3ffff) ns after the stamp
 *
 * Kinds: 0 and 1 a cycle; 2 a posted write to the posting window at the
 * offset's word; 3 a slot (op 2 bits 1:0 consume, produce, exception,
 * halt; op 3 ticks past the scheduler; data the count, word or flag; the
 * write bit the produced word's parity); 4 an interrupt acknowledge at
 * level op 2 % 7 + 1; 5 a bus reset; 6 an interrupt collection; 7 a save
 * and restore into a fresh unit.
 *
 * Every operation runs on two rigs built alike: on the first a posting
 * write is posted when the unit accepts it, and on the second it is
 * always synchronous. After each operation:
 * - the rigs are equal (febi_rig_equal()): posting changes nothing a
 *   later access can observe (P5);
 * - a completed cycle has a status of OK, BERR or TIMEOUT, a completion
 *   from its stamp to its deadline, TIMEOUT only exactly at a deadline,
 *   and read data no wider than the cycle; both rigs give the same reply;
 * - a stop has a status other than CM2_OK, a diagnostic, and a code that
 *   is one of the FEBI's own stops or the sequencer's gang-skew when the
 *   FEBI raised it (never a failure) and none when another part raised
 *   it; both rigs stop alike; the rigs are then built again, as a new
 *   run;
 * - the credit is at most FE_CREDIT_MAX; a post with credit, when no slot
 *   can run before it, is accepted; a post stops only when another part
 *   stops the machine; a refused post leaves the unit equal to a twin
 *   taken before it and run to the same cut; interrupt levels keep bit 7
 *   clear; a claimed acknowledge returns the vector's low byte;
 * - a saved state restores into a fresh unit equal to the original, and
 *   the run goes on with the restored unit.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#include <cm2/cdefs.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/inference.h>
#include <cm2/sha256.h>

#include "febi/febi.h"
#include "frontend/frontend.h"
#include "frontend/port.h"
#include "support/febi_rig.h"
#include "fuzz.h"

#define HEADER_BYTES	5
#define OP_BYTES	8
#define OPS_MAX		512

#define HEADER_STRICT		0x01
#define HEADER_BAD_PARITY	0x02
#define HEADER_STOP_WRITES	0x04
#define HEADER_SKEW		0x08
#define HEADER_LINES_PROV	0x10
#define HEADER_REPLY_PROV	0x20
#define HEADER_PARITY_PROV	0x40
#define HEADER_EEPROM		0x80
#define HEADER_IN_RESET		0x01	/* in header byte 4 */
#define HEADER_HALT_STOP	0x02	/* in header byte 4 */

#define OP_WRITE	0x20
#define OP_DEADLINE	0x40
#define OP_LONG_STEP	0x80

typedef enum op_kind {
	OP_CYCLE,
	OP_CYCLE_TOO,
	OP_POST,
	OP_SLOT,
	OP_IACK,
	OP_RESET,
	OP_IRQ,
	OP_SAVE_RESTORE
} op_kind_t;

typedef struct op {
	uint64_t	stamp_ns;
	uint64_t	deadline_ns;
	op_kind_t	kind;
	uint32_t	data;
	uint16_t	argument;	/* the offset, or the kind's argument */
	uint8_t		width;
	bool		write;
	bool		has_deadline;
} op_t;

/*
 * The rigs. A FEBI keeps its rig's address, so rigs never move: a restore
 * builds the spare and swaps the pointers.
 */
static febi_rig_t	rig_storage[3];
static febi_rig_t	*posting = &rig_storage[0];
static febi_rig_t	*synchronous = &rig_storage[1];
static febi_rig_t	*spare = &rig_storage[2];
static cm2_febi_eeprom_image_t image;

static bool	build_rigs(const febi_rig_params_t *params);
static void	check_refusal(uint64_t stamp_ns);
static void	check_cycle(const op_t *op, bool done_p, bool done_s,
		    const fe_cycle_result_t *rp, const fe_cycle_result_t *rs,
		    const febi_stop_t *sp, const febi_stop_t *ss);
static void	check_stop(const febi_stop_t *stop);
static void	check_stops(bool done_p, bool done_s, const febi_stop_t *sp,
		    const febi_stop_t *ss);
static void	fail_input(const char *what) CM2_NORETURN;
static void	free_rigs(void);
static void	read_op(const uint8_t *bytes, uint64_t *stamp, op_t *op);
static void	read_params(const uint8_t *header, febi_rig_params_t *params);
static bool	run_cycle(const op_t *op, uint64_t *last_completion);
static bool	run_iack(const op_t *op);
static bool	run_irq(const op_t *op);
static bool	run_op(const op_t *op, uint64_t *last_completion);
static bool	run_post(const op_t *op, uint64_t *last_completion);
static bool	run_reset(const op_t *op);
static void	run_slot(const op_t *op);
static bool	save_and_restore(void);

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	febi_rig_params_t params;
	uint64_t stamp = 1000, last_completion = 0;
	size_t ops;

	if (size < HEADER_BYTES)
		return (0);
	read_params(data, &params);
	if (!build_rigs(&params))
		return (0);
	ops = (size - HEADER_BYTES) / OP_BYTES;
	if (ops > OPS_MAX)
		ops = OPS_MAX;
	for (size_t i = 0; i < ops; i++) {
		op_t op;

		if (last_completion > stamp)
			stamp = last_completion;
		read_op(data + HEADER_BYTES + i * OP_BYTES, &stamp, &op);
		if (run_op(&op, &last_completion)) {
			if (!febi_rig_equal(posting, synchronous))
				fail_input("the twins differ");
			continue;
		}
		/* A modeled stop ends the run; the next one starts afresh. */
		free_rigs();
		if (!build_rigs(&params))
			return (0);
		stamp = 1000;
		last_completion = 0;
	}
	if (!save_and_restore())
		fail_input("the final state does not restore");
	free_rigs();
	return (0);
}

static void
read_params(const uint8_t *header, febi_rig_params_t *params)
{
	uint32_t inference = CM2_SEQ_PROV_UCCSD_ORDER;

	febi_rig_default_params(params, cm2_fastpath_set_default());
	params->strict = (header[0] & HEADER_STRICT) != 0;
	params->bad_read_parity = (header[0] & HEADER_BAD_PARITY) != 0;
	params->stop_register_writes = (header[0] & HEADER_STOP_WRITES) != 0;
	params->skew = (header[0] & HEADER_SKEW) != 0;
	if ((header[0] & HEADER_LINES_PROV) != 0)
		params->lines_prov = inference;
	if ((header[0] & HEADER_REPLY_PROV) != 0)
		params->reply_prov = inference;
	if ((header[0] & HEADER_PARITY_PROV) != 0)
		params->parity_prov = inference;
	if ((header[0] & HEADER_EEPROM) != 0) {
		for (uint32_t i = 0; i < FEBI_EEPROM_BYTES; i++)
			image.bytes[i] = (uint8_t)(i * 13 + 1);
		cm2_sha256(image.bytes, sizeof(image.bytes),
		    cm2_fastpath_set_default(), &image.digest);
		params->eeprom = &image;
	}
	params->input_capacity = 4u * header[1];
	params->ready_room = header[2];
	if (header[3] != 0)
		params->stop_at_ns = 250000u * (uint64_t)header[3];
	params->in_reset = (header[4] & HEADER_IN_RESET) != 0;
	params->halt_stop = (header[4] & HEADER_HALT_STOP) != 0;
}

/* Both twins, or neither; a failure other than memory is a bug. */
static bool
build_rigs(const febi_rig_params_t *params)
{
	cm2_error_t error;

	if (febi_rig_init(posting, params, &error) != CM2_OK) {
		if (error.status != CM2_ERR_NOMEM)
			fail_input(error.message);
		return (false);
	}
	if (febi_rig_init(synchronous, params, &error) != CM2_OK) {
		febi_rig_fini(posting);
		if (error.status != CM2_ERR_NOMEM)
			fail_input(error.message);
		return (false);
	}
	return (true);
}

static void
free_rigs(void)
{
	febi_rig_fini(posting);
	febi_rig_fini(synchronous);
}

static uint32_t
read_le32(const uint8_t *bytes)
{
	return ((uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
	    (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24);
}

static void
read_op(const uint8_t *bytes, uint64_t *stamp, op_t *op)
{
	static const uint8_t widths[4] = { 1, 2, 4, 4 };
	uint64_t step = (bytes[0] & OP_LONG_STEP) != 0 ? 65536 : 13;

	*stamp += step * bytes[1];
	op->stamp_ns = *stamp;
	op->kind = (op_kind_t)(bytes[0] & 7);
	op->width = widths[(bytes[0] >> 3) & 3];
	op->write = (bytes[0] & OP_WRITE) != 0;
	op->argument = (uint16_t)(bytes[2] | bytes[3] << 8);
	op->data = read_le32(bytes + 4);
	op->has_deadline = (bytes[0] & OP_DEADLINE) != 0;
	op->deadline_ns = op->stamp_ns + (op->data & 0x3ffffu);
	if (op->width < 4)
		op->data &= (UINT32_C(1) << (8 * op->width)) - 1;
}

/* Run one operation on both twins; false when the run stopped. */
static bool
run_op(const op_t *op, uint64_t *last_completion)
{
	switch (op->kind) {
	case OP_CYCLE:
	case OP_CYCLE_TOO:
		return (run_cycle(op, last_completion));
	case OP_POST:
		return (run_post(op, last_completion));
	case OP_SLOT:
		run_slot(op);
		return (true);
	case OP_IACK:
		*last_completion = op->stamp_ns;
		return (run_iack(op));
	case OP_RESET:
		*last_completion = op->stamp_ns;
		return (run_reset(op));
	case OP_IRQ:
		return (run_irq(op));
	case OP_SAVE_RESTORE:
		if (!save_and_restore())
			fail_input("a reached state does not restore");
		return (true);
	}
	fail_input("operation kind");
}

static bool
run_cycle(const op_t *op, uint64_t *last_completion)
{
	const uint64_t *deadline = op->has_deadline ? &op->deadline_ns : NULL;
	uint32_t offset = op->argument & ~((uint32_t)op->width - 1);
	fe_cycle_result_t rp, rs;
	febi_stop_t sp, ss;
	bool done_p, done_s;

	done_p = febi_rig_cycle(posting, op->stamp_ns, offset, op->width,
	    op->write, op->data, deadline, &rp, &sp);
	done_s = febi_rig_cycle(synchronous, op->stamp_ns, offset, op->width,
	    op->write, op->data, deadline, &rs, &ss);
	check_cycle(op, done_p, done_s, &rp, &rs, &sp, &ss);
	if (done_p)
		*last_completion = rp.completion_ns;
	return (done_p);
}

/*
 * The posting twin posts; when the unit refuses, it issues the cycle
 * synchronously as the funnel's credit-zero path does, after checking
 * that the refusal left the unit as a twin taken before the post and run
 * to the same access cut. The synchronous twin always issues the cycle.
 * A post whose stamp the machine has already reached runs no slot first,
 * so a credit granted just before it must hold.
 */
static bool
run_post(const op_t *op, uint64_t *last_completion)
{
	op_t cycle = {
		.stamp_ns = op->stamp_ns,
		.kind = OP_CYCLE,
		.data = op->data,
		.argument = (uint16_t)(febi_posting_range().first +
		    (op->argument & 0x3fcu)),
		.width = 4,
		.write = true,
	};
	fe_cycle_t posted = {
		.stamp_ns = cycle.stamp_ns,
		.offset = cycle.argument,
		.data = cycle.data,
		.width = 4,
		.write = true,
	};
	bool no_slot_first = op->stamp_ns <= posting->now_ns;
	uint32_t credit = febi_rig_credit(posting);
	fe_cycle_result_t rp, rs;
	febi_stop_t sp, ss;
	bool accepted, done_p, done_s, have_before;
	cm2_error_t error;

	if (credit > FE_CREDIT_MAX)
		fail_input("credit above the cap");
	have_before = febi_rig_clone(spare, posting, &error) == CM2_OK;
	if (!have_before && error.status != CM2_ERR_NOMEM)
		fail_input(error.message);
	if (!febi_post(posting->febi, &posted, &accepted, &sp)) {
		if (have_before)
			febi_rig_fini(spare);
		check_stop(&sp);
		if (sp.raised)
			fail_input("a post stopped other than by the machine");
		return (false);
	}
	if (credit > 0 && no_slot_first && !accepted)
		fail_input("a post refused within its credit");
	if (have_before) {
		if (!accepted)
			check_refusal(cycle.stamp_ns);
		febi_rig_fini(spare);
	}
	if (accepted) {
		bzero(&rp, sizeof(rp));
		rp.status = FE_OK;
		rp.completion_ns = cycle.stamp_ns;
		done_p = true;
	} else {
		done_p = febi_rig_cycle(posting, cycle.stamp_ns,
		    cycle.argument, 4, true, cycle.data, NULL, &rp, &sp);
	}
	done_s = febi_rig_cycle(synchronous, cycle.stamp_ns, cycle.argument,
	    4, true, cycle.data, NULL, &rs, &ss);
	check_cycle(&cycle, done_p, done_s, &rp, &rs, &sp, &ss);
	if (done_p)
		*last_completion = rp.completion_ns;
	return (done_p);
}

/*
 * A refused post changes nothing but the advance to its cut: the twin
 * taken before it (the spare), run to the same cut, equals the posting
 * twin.
 */
static void
check_refusal(uint64_t stamp_ns)
{
	cm2_error_t error;
	bool stopped;

	if (febi_rig_machine_ops.advance(spare, stamp_ns, &stopped,
	    &error) != CM2_OK || stopped)
		fail_input("the twin before a refused post does not reach its "
		    "cut");
	if (!febi_rig_equal(spare, posting))
		fail_input("a refused post changed the unit");
}

/* A slot after everything the scheduler has reached, on both twins. */
static void
run_slot(const op_t *op)
{
	febi_rig_t *twins[2] = { posting, synchronous };
	uint64_t tick = febi_rig_first_tick(posting->now_ns) + 1 +
	    (op->argument >> 8);

	if (posting->slot_count == FEBI_RIG_MAX_SLOTS)
		return;
	if (posting->slot_count > 0 &&
	    posting->slots[posting->slot_count - 1].start_tick >= tick)
		tick = posting->slots[posting->slot_count - 1].start_tick + 1;
	for (int i = 0; i < 2; i++) {
		switch (op->argument & 3) {
		case 0:
			febi_rig_consume_at(twins[i], tick, op->data % 600);
			break;
		case 1:
			febi_rig_produce_at(twins[i], tick, op->data,
			    op->write);
			break;
		case 2:
			febi_rig_exception_at(twins[i], tick,
			    (op->data & 1) != 0);
			break;
		default:
			febi_rig_halt_at(twins[i], tick);
			break;
		}
	}
}

static bool
run_iack(const op_t *op)
{
	uint8_t level = (uint8_t)(op->argument % 7 + 1);
	fe_iack_result_t ip, is;
	febi_registers_t registers;
	febi_stop_t sp, ss;
	bool done_p, done_s;

	done_p = febi_acknowledge(posting->febi, level, op->stamp_ns, &ip,
	    &sp);
	done_s = febi_acknowledge(synchronous->febi, level, op->stamp_ns, &is,
	    &ss);
	check_stops(done_p, done_s, &sp, &ss);
	if (!done_p)
		return (false);
	if (ip.claimed != is.claimed || ip.vector != is.vector)
		fail_input("the twins' acknowledges differ");
	febi_inspect(posting->febi, &registers);
	if (ip.claimed && ip.vector != (registers.vector & 0xff))
		fail_input("a claim without the vector's low byte");
	return (true);
}

static bool
run_reset(const op_t *op)
{
	febi_stop_t sp, ss;
	bool done_p, done_s;

	done_p = febi_bus_reset(posting->febi, op->stamp_ns, &sp);
	done_s = febi_bus_reset(synchronous->febi, op->stamp_ns, &ss);
	check_stops(done_p, done_s, &sp, &ss);
	return (done_p);
}

static bool
run_irq(const op_t *op)
{
	uint8_t levels_p, levels_s;
	febi_stop_t sp, ss;
	bool done_p, done_s;

	done_p = febi_collect_irq(posting->febi, op->stamp_ns, &levels_p,
	    &sp);
	done_s = febi_collect_irq(synchronous->febi, op->stamp_ns, &levels_s,
	    &ss);
	check_stops(done_p, done_s, &sp, &ss);
	if (!done_p)
		return (false);
	if (levels_p != levels_s || (levels_p & 0x80) != 0 ||
	    levels_p != febi_irq_levels(posting->febi))
		fail_input("interrupt levels");
	if (febi_rig_credit(posting) > FE_CREDIT_MAX ||
	    febi_rig_credit(posting) != febi_rig_credit(synchronous))
		fail_input("credit");
	return (true);
}

/*
 * Restore the posting twin's state into the spare, check it equals the
 * original, and carry on with the restored one.
 */
static bool
save_and_restore(void)
{
	febi_rig_t *original = posting;
	cm2_error_t error;

	if (febi_rig_clone(spare, original, &error) != CM2_OK)
		return (error.status == CM2_ERR_NOMEM);
	if (!febi_rig_equal(spare, original)) {
		febi_rig_fini(spare);
		return (false);
	}
	febi_rig_fini(original);
	posting = spare;
	spare = original;
	return (true);
}

static void
check_cycle(const op_t *op, bool done_p, bool done_s,
    const fe_cycle_result_t *rp, const fe_cycle_result_t *rs,
    const febi_stop_t *sp, const febi_stop_t *ss)
{
	check_stops(done_p, done_s, sp, ss);
	if (!done_p)
		return;
	if (rp->status != rs->status || rp->data != rs->data ||
	    rp->completion_ns != rs->completion_ns)
		fail_input("the twins' replies differ");
	switch (rp->status) {
	case FE_OK:
	case FE_BERR:
		break;
	case FE_TIMEOUT:
		if (!op->has_deadline || rp->completion_ns != op->deadline_ns)
			fail_input("a timeout away from the deadline");
		break;
	case FE_PASS:
	case FE_DISCONNECT:
	default:
		fail_input("a cycle status");
	}
	if (rp->completion_ns < op->stamp_ns ||
	    (op->has_deadline && rp->completion_ns > op->deadline_ns))
		fail_input("a completion outside the stamp and deadline");
	if (op->width < 4 && rp->data >> (8 * op->width) != 0)
		fail_input("read data wider than the cycle");
}

/* Both twins completed, or both stopped alike with a well-formed stop. */
static void
check_stops(bool done_p, bool done_s, const febi_stop_t *sp,
    const febi_stop_t *ss)
{
	if (done_p != done_s)
		fail_input("one twin stopped");
	if (done_p)
		return;
	check_stop(sp);
	check_stop(ss);
	if (sp->raised != ss->raised || sp->code != ss->code ||
	    sp->inference != ss->inference)
		fail_input("the twins stopped differently");
}

/*
 * A well-formed stop: a status and a diagnostic, and a code that says who
 * raised it. A stop the FEBI raises is one of its own or the sequencer's
 * gang-skew, never a failure, which the rig gives no cause for; a stop
 * raised elsewhere (the machine's stop time, the rig sequencer's stops)
 * carries no code.
 */
static void
check_stop(const febi_stop_t *stop)
{
	uint32_t source = stop->code >> 24, reason = stop->code & 0xffffffu;

	if (stop->error.status == CM2_OK || stop->error.message[0] == '\0')
		fail_input("a stop without a status or diagnostic");
	if (!stop->raised) {
		if (stop->code != 0)
			fail_input("a stop raised elsewhere with a code");
		return;
	}
	if (source == CM2_STOP_FEBI && reason < FEBI_STOP_REASON_COUNT)
		return;
	if (stop->code == CM2_STOP_CODE(CM2_STOP_SEQUENCER,
	    CM2_SEQ_STOP_GANG_SKEW))
		return;
	fail_input(stop->error.message);
}

static void
fail_input(const char *what)
{
	fprintf(stderr, "fuzz_febi: %s\n", what);
	abort();
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * FEBI differential fixtures (design-febi.md 6.5, 11.2 to 11.4, P5): a
 * posted write equals the synchronous write on the same stamp, a post the
 * unit refuses changes nothing, the credit and the wait boundaries follow
 * the adapter's capacity and thresholds rather than any fixed FIFO, and a
 * saved state restores to a unit whose continuation is the original's.
 *
 * Two runs are equal when the FEBI states, the rigs' sequencers and the
 * inference logs are equal: those are everything a later access can
 * observe.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include <cm2/error.h>
#include <cm2/inference.h>

#include "febi/febi.h"
#include "frontend/frontend.h"
#include "support/febi_rig.h"
#include "harness.h"

#define CSR			0x0000u
#define VECTOR			0x0400u
#define HSTAT			0x0c00u
#define NEXUS_R0		0x1000u
#define NEXUS_SHADOW		0x1400u
#define UCSR1			0x1c00u
#define UCCSA			0x2400u
#define NOOP			0x2c00u
#define UCFIFO			0x4000u
#define EEPROM			0x8000u

#define CSR_ENABLE_INPUT_READY	0x00000200u
#define CSR_FORCE_PARITY	0x00000800u
#define CSR_CHECK_PARITY	0x00020000u
#define CSR_HBUS_ENABLE		0x00100000u
#define CSR_EEPROM_WRITE	0x00400000u
#define HSTAT_INPUT_READY	0x0001u
#define EEPROM_WRITE_NS		1000000u

static bool
setup(test_context_t *context, febi_rig_t *rig,
    const febi_rig_params_t *params, uint32_t csr)
{
	fe_cycle_result_t result;
	febi_stop_t stop;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, febi_rig_init(rig, params, &error),
	    CM2_OK, &error))
		return (false);
	if (!TEST_REQUIRE(context, febi_rig_cycle(rig, 100, CSR, 4, true,
	    csr, NULL, &result, &stop), "CSR setup stopped: %s",
	    stop.error.message)) {
		febi_rig_fini(rig);
		return (false);
	}
	return (true);
}

static bool
post(febi_rig_t *rig, uint64_t stamp, uint32_t offset, uint32_t data,
    bool *accepted, febi_stop_t *stop)
{
	fe_cycle_t cycle;

	bzero(&cycle, sizeof(cycle));
	cycle.stamp_ns = stamp;
	cycle.offset = offset;
	cycle.width = 4;
	cycle.write = true;
	cycle.data = data;
	return (febi_post(rig->febi, &cycle, accepted, stop));
}

/* Script the same slots into a rig: consumers and an exception pulse. */
static void
script(febi_rig_t *rig)
{
	febi_rig_consume_at(rig, 40, 3);
	febi_rig_exception_at(rig, 55, true);
	febi_rig_consume_at(rig, 90, 5);
	febi_rig_exception_at(rig, 120, false);
	febi_rig_consume_at(rig, 200, 16);
}

/*
 * P5: the posted run and the synchronous run see the same writes at the
 * same stamps, through a FIFO that fills, drains and fills again. A post
 * within the credit is accepted; a refused post changes nothing, and the
 * synchronous write the funnel then issues makes the runs equal again.
 */
static void
test_posted_equals_synchronous(test_context_t *context)
{
	febi_rig_params_t params;
	febi_rig_t sync, posted;
	uint32_t credit, refused = 0;

	febi_rig_default_params(&params, context->fastpaths);
	params.input_capacity = 8;
	params.ready_room = 4;
	if (!setup(context, &sync, &params, CSR_HBUS_ENABLE |
	    CSR_ENABLE_INPUT_READY))
		return;
	if (!setup(context, &posted, &params, CSR_HBUS_ENABLE |
	    CSR_ENABLE_INPUT_READY)) {
		febi_rig_fini(&sync);
		return;
	}
	script(&sync);
	script(&posted);
	credit = febi_rig_credit(&posted);
	TEST_CHECK(context, credit == 8, "the credit is the room: %u", credit);

	for (uint32_t i = 0; i < 24; i++) {
		uint64_t stamp = 500 + 211 * (uint64_t)i;
		uint32_t data = 0x01010101u * i ^ 0x80000000u;
		fe_cycle_result_t result;
		febi_state_t before, after;
		febi_stop_t stop;
		bool accepted;

		if (!TEST_REQUIRE(context, febi_rig_cycle(&sync, stamp, UCFIFO,
		    4, true, data, NULL, &result, &stop), "synchronous "
		    "write %u stopped: %s", i, stop.error.message))
			break;
		febi_state(posted.febi, &before);
		if (!TEST_REQUIRE(context, post(&posted, stamp, UCFIFO, data,
		    &accepted, &stop), "post %u stopped: %s", i,
		    stop.error.message))
			break;
		if (accepted) {
			TEST_CHECK(context, result.status == FE_OK &&
			    result.completion_ns == stamp, "an accepted post's "
			    "synchronous twin completes at the stamp");
		} else {
			febi_state(posted.febi, &after);
			TEST_CHECK(context, credit == 0, "post %u refused "
			    "within a credit of %u", i, credit);
			TEST_CHECK(context,
			    febi_rig_state_equal(&posted, &before, &after),
			    "a refused post changes nothing");
			refused++;
			if (!TEST_REQUIRE(context, febi_rig_cycle(&posted,
			    stamp, UCFIFO, 4, true, data, NULL, &result,
			    &stop), "fallback %u stopped", i))
				break;
		}
		TEST_CHECK(context, febi_rig_equal(&sync, &posted),
		    "runs differ after write %u", i);
		credit = febi_rig_credit(&posted);
		TEST_CHECK(context, credit == febi_rig_credit(&sync) &&
		    credit == params.input_capacity - posted.input_count,
		    "the credit after write %u is the room", i);
	}
	TEST_CHECK(context, refused > 0, "the FIFO never filled");
	febi_rig_fini(&sync);
	febi_rig_fini(&posted);
}

/*
 * An accepted post records what it rests on in the synchronous write's
 * order: what reaching the target rests on first, then the decision. Here
 * R0 rests on nexus-access-control (an R0 write that breaks a claim) and
 * every preparation on seq-uccsd-word-order, an entry earlier in the
 * registry, so recording both in one call would put them in the other
 * order.
 */
static void
test_posted_records_in_order(test_context_t *context)
{
	febi_rig_params_t params;
	fe_cycle_result_t result;
	febi_rig_t sync, posted;
	febi_stop_t stop;
	bool accepted;

	febi_rig_default_params(&params, context->fastpaths);
	params.reply_prov = CM2_SEQ_PROV_UCCSD_ORDER;
	if (!setup(context, &sync, &params, CSR_HBUS_ENABLE))
		return;
	if (!setup(context, &posted, &params, CSR_HBUS_ENABLE)) {
		febi_rig_fini(&sync);
		return;
	}
	if (!TEST_REQUIRE(context, febi_rig_cycle(&sync, 200, NEXUS_R0, 4,
	    true, 0x40000000u, NULL, &result, &stop) &&
	    febi_rig_cycle(&posted, 200, NEXUS_R0, 4, true, 0x40000000u,
	    NULL, &result, &stop), "the R0 writes stopped: %s",
	    stop.error.message))
		goto out;
	febi_rig_clear_record(&sync);
	febi_rig_clear_record(&posted);
	if (!TEST_REQUIRE(context, febi_rig_cycle(&sync, 1000, UCFIFO, 4, true,
	    0x1234u, NULL, &result, &stop) && post(&posted, 1000, UCFIFO,
	    0x1234u, &accepted, &stop) && accepted, "the writes did not "
	    "complete: %s", stop.error.message))
		goto out;
	TEST_CHECK(context, sync.log_count == 2 && sync.log[0] ==
	    CM2_INFERENCE_NEXUS_ACCESS_CONTROL &&
	    sync.log[1] == CM2_INFERENCE_SEQ_UCCSD_WORD_ORDER, "the synchronous "
	    "write records R0's entry, then the preparation's");
	TEST_CHECK(context, febi_rig_equal(&sync, &posted), "the post records "
	    "in another order");
out:
	febi_rig_fini(&sync);
	febi_rig_fini(&posted);
}

/*
 * A post that would wait, fault or stop is refused with nothing changed:
 * a full FIFO, forced parity, a disabled HBUS, a sequencer in reset, and
 * a strict unit whose push would use an inference. The credit asks the
 * same question, whether the write would be an immediate push
 * (design-febi.md 6.5), so it is zero for each of them. The same strict
 * unit without the inference accepts the post and grants the capacity,
 * so that refusal is the inference's.
 */
static void
test_refused_posts_change_nothing(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint32_t	csr;
		bool		full;
		bool		in_reset;
		bool		strict;
		bool		inference;
		bool		credit;
		bool		accept;
	} posts[] = {
		{ .what = "a full FIFO", .csr = CSR_HBUS_ENABLE, .full = true },
		{ .what = "forced parity", .csr = CSR_HBUS_ENABLE |
		    CSR_FORCE_PARITY },
		{ .what = "a disabled HBUS", .csr = 0 },
		{ .what = "a sequencer in reset", .csr = CSR_HBUS_ENABLE,
		    .in_reset = true },
		{ .what = "strict, the push resting on an inference",
		    .csr = CSR_HBUS_ENABLE, .strict = true, .inference = true },
		{ .what = "strict, no inference", .csr = CSR_HBUS_ENABLE,
		    .strict = true, .credit = true, .accept = true },
	};

	for (size_t i = 0; i < CM2_NITEMS(posts); i++) {
		febi_rig_params_t params;
		febi_state_t before, after;
		febi_stop_t stop;
		febi_rig_t rig;
		uint64_t pushes;
		bool accepted;

		febi_rig_default_params(&params, context->fastpaths);
		params.input_capacity = 4;
		params.in_reset = posts[i].in_reset;
		if (posts[i].inference)
			params.reply_prov = CM2_SEQ_PROV_UCCSD_ORDER;
		params.strict = posts[i].strict;
		if (!setup(context, &rig, &params, posts[i].csr))
			continue;
		if (posts[i].full)
			febi_rig_fill_input(&rig, 4);
		febi_state(rig.febi, &before);
		pushes = rig.pushes;
		febi_rig_clear_record(&rig);
		TEST_CHECK(context, (febi_rig_credit(&rig) != 0) ==
		    posts[i].credit, "%s: credit %u", posts[i].what,
		    febi_rig_credit(&rig));
		TEST_CHECK(context, post(&rig, 1000, UCFIFO, 0x1234u,
		    &accepted, &stop) && accepted == posts[i].accept &&
		    !rig.stop_recorded,
		    "%s: %s", posts[i].what, posts[i].accept ? "accepted" :
		    "refused");
		febi_state(rig.febi, &after);
		if (posts[i].accept)
			TEST_CHECK(context, rig.pushes == pushes + 1,
			    "%s: pushed", posts[i].what);
		else
			TEST_CHECK(context,
			    febi_rig_state_equal(&rig, &before, &after) &&
			    rig.pushes == pushes && rig.log_count == 0,
			    "%s: nothing changed or recorded", posts[i].what);
		febi_rig_fini(&rig);
	}
}

/*
 * The credit passes the same admission as a synchronous D32 write to the
 * FIFO (the HBUS enable, the route, the target) before the sequencer's
 * capacity counts: with the HBUS disabled it is 0 although the route has
 * a target and its chips are empty, and so it is with the host's write
 * port disabled, which leaves no target. With all three it is the
 * capacity, 4 words here.
 */
static void
test_credit_follows_the_admission(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint32_t	csr;
		uint32_t	r0;
		uint32_t	credit;
	} cases[] = {
		{ "the HBUS disabled, a target, empty chips", 0, 0, 0 },
		{ "the write port disabled", CSR_HBUS_ENABLE, 0x00000004u, 0 },
		{ "enabled, routed, empty chips", CSR_HBUS_ENABLE, 0, 4 },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		febi_rig_params_t params;
		fe_cycle_result_t result;
		febi_stop_t stop;
		febi_rig_t rig;

		febi_rig_default_params(&params, context->fastpaths);
		params.input_capacity = 4;
		if (!setup(context, &rig, &params, CSR_HBUS_ENABLE))
			return;
		if (!TEST_REQUIRE(context, febi_rig_cycle(&rig, 200, NEXUS_R0,
		    4, true, cases[i].r0, NULL, &result, &stop) &&
		    febi_rig_cycle(&rig, 300, CSR, 4, true, cases[i].csr, NULL,
		    &result, &stop), "%s: setup stopped: %s", cases[i].what,
		    stop.error.message)) {
			febi_rig_fini(&rig);
			continue;
		}
		TEST_CHECK(context, febi_rig_credit(&rig) == cases[i].credit,
		    "%s: credit %u, expected %u", cases[i].what,
		    febi_rig_credit(&rig), cases[i].credit);
		febi_rig_fini(&rig);
	}
}

/*
 * A post that is not an aligned D32 write without a master deadline in
 * the posting window is the funnel's bug: febi_post() fails as the
 * FEBI's failure (code 0x03ffffff), changing nothing, for a misaligned
 * offset, for one outside the window and for a post with a deadline.
 */
static void
test_malformed_posts_fail(test_context_t *context)
{
	static const uint32_t offsets[] = { UCFIFO + 1, UCFIFO + 2,
	    UCFIFO + 0x3fe, UCFIFO + 0x400, CSR };
	febi_rig_params_t params;
	febi_state_t before, after;
	fe_cycle_t cycle = { 0 };
	febi_stop_t stop;
	bool accepted = true;
	febi_rig_t rig;

	febi_rig_default_params(&params, context->fastpaths);
	if (!setup(context, &rig, &params, CSR_HBUS_ENABLE))
		return;
	febi_state(rig.febi, &before);
	for (size_t i = 0; i < CM2_NITEMS(offsets); i++) {
		accepted = true;
		TEST_CHECK(context, !post(&rig, 1000, offsets[i], 1, &accepted,
		    &stop) && stop.raised && stop.code == 0x03ffffffu &&
		    !accepted,
		    "a post at 0x%04x: expected a failure, got %s", offsets[i],
		    stop.error.message);
	}
	cycle.stamp_ns = 1000;
	cycle.offset = UCFIFO;
	cycle.width = 4;
	cycle.write = true;
	cycle.has_deadline = true;
	cycle.deadline_ns = 50000;
	TEST_CHECK(context, !febi_post(rig.febi, &cycle, &accepted, &stop) &&
	    stop.raised && stop.code == 0x03ffffffu && !accepted, "a post "
	    "with a master deadline: expected a failure, got %s",
	    stop.error.message);
	febi_state(rig.febi, &after);
	TEST_CHECK(context, febi_rig_state_equal(&rig, &before, &after) &&
	    rig.pushes == 0, "a malformed post changed the unit");
	febi_rig_fini(&rig);
}

/*
 * The adapter, not a fixed FIFO, decides the credit, the input-ready
 * line and when a push lands: a 7-word FIFO ready at 3 free and a
 * 600-word FIFO ready at 1 free. Once full, a push completes at its stamp
 * and is dropped (febi-ififo-full); the consuming slot at tick 1,400
 * starts on the whole nanosecond 50,000, so a push at 50,000 is still
 * dropped and one at 50,001 lands.
 */
static void
test_adapters_decide_capacity(test_context_t *context)
{
	static const struct {
		uint32_t	capacity;
		uint32_t	ready_room;
	} adapters[] = {
		{ 7, 3 },
		{ 600, 1 },
	};

	for (size_t a = 0; a < CM2_NITEMS(adapters); a++) {
		uint32_t capacity = adapters[a].capacity;
		uint32_t ready_room = adapters[a].ready_room;
		febi_rig_params_t params;
		fe_cycle_result_t result;
		febi_registers_t registers;
		febi_stop_t stop;
		febi_rig_t rig;
		bool accepted = false;

		febi_rig_default_params(&params, context->fastpaths);
		params.input_capacity = capacity;
		params.ready_room = ready_room;
		if (!setup(context, &rig, &params, CSR_HBUS_ENABLE |
		    0x0000000fu))
			continue;
		febi_rig_consume_at(&rig, 1400, 1);
		for (uint32_t n = 0; n < capacity; n++) {
			uint32_t room = capacity - n;

			if (febi_rig_credit(&rig) != room) {
				TEST_CHECK(context, false, "capacity %u: "
				    "credit %u at room %u", capacity,
				    febi_rig_credit(&rig), room);
				break;
			}
			febi_inspect(rig.febi, &registers);
			if (((registers.hstat & HSTAT_INPUT_READY) != 0) !=
			    (room >= ready_room)) {
				TEST_CHECK(context, false, "capacity %u: HSTAT "
				    "bit 0 wrong at room %u", capacity, room);
				break;
			}
			if (!post(&rig, 1000 + n, UCFIFO, n, &accepted,
			    &stop) || !accepted)
				break;
		}
		TEST_CHECK(context, accepted && rig.input_count == capacity,
		    "capacity %u: every post accepted", capacity);
		febi_inspect(rig.febi, &registers);
		TEST_CHECK(context, febi_rig_credit(&rig) == 0 &&
		    (registers.hstat & HSTAT_INPUT_READY) == 0, "capacity %u: "
		    "full, no credit, not ready", capacity);
		febi_rig_clear_record(&rig);
		for (uint64_t stamp = 2000; stamp <= 50000; stamp += 48000) {
			TEST_CHECK(context, febi_rig_cycle(&rig, stamp, UCFIFO,
			    4, true, 0xdeadu, NULL, &result, &stop) &&
			    result.status == FE_OK &&
			    result.completion_ns == stamp, "capacity %u: a "
			    "full push at %llu completes at its stamp",
			    capacity, (unsigned long long)stamp);
		}
		TEST_CHECK(context, rig.pushes == capacity &&
		    rig.input_count == capacity &&
		    febi_rig_recorded(&rig, CM2_INFERENCE_FEBI_IFIFO_FULL),
		    "capacity %u: both dropped under febi-ififo-full",
		    capacity);
		TEST_CHECK(context, febi_rig_cycle(&rig, 50001, UCFIFO, 4, true,
		    0xabcdu, NULL, &result, &stop) && result.status == FE_OK &&
		    result.completion_ns == 50001 && rig.pushes == capacity + 1,
		    "capacity %u: the push after the slot lands", capacity);
		TEST_CHECK(context, rig.input_count == capacity &&
		    rig.input[(rig.input_first + capacity - 1) %
		    FEBI_RIG_FIFO_WORDS].data == 0xabcdu, "capacity %u: it "
		    "joined the FIFO last", capacity);
		febi_rig_fini(&rig);
	}
}

/*
 * The second half of a run, on the original and the restored unit in
 * step: an access to every kind of target, each giving both units the
 * same data, status and completion and leaving both rigs equal.
 */
static bool
continuation(test_context_t *context, febi_rig_t *original,
    febi_rig_t *restored)
{
	static const struct {
		uint64_t	stamp;
		uint32_t	offset;
		uint32_t	data;
		bool		write;
	} accesses[] = {
		{ 10000, UCFIFO, 0x11111111u, true },
		{ 10100, HSTAT, 0, false },
		{ 10200, UCSR1, 0x5au, true },
		{ 10300, UCSR1, 0, false },
		{ 10400, CSR, 0, false },
		{ 10500, EEPROM + 0x20 + 3, 0x77u, true },
		{ 10000 + EEPROM_WRITE_NS, EEPROM + 0x10 + 3, 0, false },
		{ 20000 + EEPROM_WRITE_NS, EEPROM + 0x20 + 3, 0, false },
		{ 30000 + EEPROM_WRITE_NS, UCFIFO, 0, false },
	};

	for (size_t i = 0; i < CM2_NITEMS(accesses); i++) {
		uint8_t width = accesses[i].offset >= EEPROM ? 1 : 4;
		fe_cycle_result_t ro, rr;
		febi_stop_t so, sr;

		if (!TEST_REQUIRE(context, febi_rig_cycle(original,
		    accesses[i].stamp, accesses[i].offset, width,
		    accesses[i].write, accesses[i].data, NULL, &ro, &so) &&
		    febi_rig_cycle(restored, accesses[i].stamp,
		    accesses[i].offset, width, accesses[i].write,
		    accesses[i].data, NULL, &rr, &sr), "continuation access "
		    "%zu stopped", i))
			return (false);
		TEST_CHECK(context, ro.data == rr.data &&
		    ro.status == rr.status &&
		    ro.completion_ns == rr.completion_ns, "continuation "
		    "access %zu: replies differ", i);
		TEST_CHECK(context, febi_rig_equal(original, restored),
		    "continuation access %zu: the rigs differ", i);
	}
	return (true);
}

/*
 * A state saved with an EEPROM write pending, words in both FIFOs, a
 * vector and an R0 value restores into a fresh unit; given the same
 * sequencer, the continuation equals the original's.
 */
static void
test_save_restore_continuation(test_context_t *context)
{
	febi_rig_params_t params;
	fe_cycle_result_t result;
	febi_state_t saved;
	febi_rig_t original, restored;
	febi_stop_t stop;
	cm2_error_t error;

	febi_rig_default_params(&params, context->fastpaths);
	if (!setup(context, &original, &params, CSR_HBUS_ENABLE |
	    CSR_EEPROM_WRITE))
		return;
	febi_rig_produce_at(&original, 20, 0xfeedfaceu, true);
	febi_rig_consume_at(&original, 500, 1);
	(void)febi_rig_cycle(&original, 1000, VECTOR, 4, true, 0x4d, NULL,
	    &result, &stop);
	(void)febi_rig_cycle(&original, 1100, NEXUS_R0, 4, true, 0x00000010u,
	    NULL, &result, &stop);
	(void)febi_rig_cycle(&original, 1200, UCFIFO, 4, true, 0x2222u, NULL,
	    &result, &stop);
	(void)febi_rig_cycle(&original, 1300, EEPROM + 0x10 + 3, 1, true,
	    0x99u, NULL, &result, &stop);
	febi_state(original.febi, &saved);
	if (!TEST_REQUIRE(context, saved.units[0].eeprom.pending &&
	    saved.units[0].vector == 0x4d && original.output_count == 1 &&
	    original.input_count == 1,
	    "the saved state holds the pending write, the vector and a word "
	    "in each FIFO"))
		goto out;

	if (!TEST_REQUIRE_STATUS(context, febi_rig_clone(&restored, &original,
	    &error), CM2_OK, &error))
		goto out;
	TEST_CHECK(context, febi_rig_equal(&original, &restored), "restored "
	    "state equals the saved");
	febi_rig_clear_record(&original);
	febi_rig_clear_record(&restored);
	if (continuation(context, &original, &restored))
		TEST_CHECK(context, febi_rig_equal(&original, &restored),
		    "the continuations differ");
	febi_rig_fini(&restored);
out:
	febi_rig_fini(&original);
}

/*
 * The saved form's layout, the order in which src/febi/state.schema
 * declares the fields, pinned here byte for byte for the breakages below
 * and the layout's golden test. Integers are least significant byte
 * first. The Nexus part:
 */
#define SAVED_R0		0u
#define SAVED_R1		4u
#define SAVED_R2		8u
#define SAVED_R3		12u
#define SAVED_PARITY_EVENTS	16u
#define SAVED_NEXUS_LISTS	17u	/* R0's to R3's */

/* The unit part, from its first byte, after the Nexus part's lists: */
#define SAVED_CSR		0u
#define SAVED_VECTOR		4u
#define SAVED_LAST_DATA		8u
#define SAVED_SELECT		12u
#define SAVED_PARITY		13u	/* the retained parity bit, 0 or 1 */
#define SAVED_PARITY_VALID	14u	/* its validity, 0 or 1 */
#define SAVED_DISABLED		15u	/* HSTAT's disabled indication */
#define SAVED_EEPROM		16u	/* the EEPROM's 2,048 bytes */
#define SAVED_EMPTY_LOG		2064u	/* bit i of byte i / 8 */
#define SAVED_DIGEST		2320u	/* the initial EEPROM's SHA-256 */
#define SAVED_PENDING		2352u
#define SAVED_PENDING_INDEX	2353u
#define SAVED_PENDING_BYTE	2355u
#define SAVED_PENDING_DUE	2356u
#define SAVED_UNIT_LISTS	2364u	/* CSR bit 0's to the disabled's */

/* The EEPROM's part of the layout is the generated EEPROM owner's form. */
_Static_assert(SAVED_UNIT_LISTS - SAVED_EEPROM ==
    FEBI_EEPROM_STATE_SAVED_BYTES, "the unit part's EEPROM members are "
    "the EEPROM owner's saved form");

/*
 * A saved form, for the breakages below: a buffer with room past the
 * largest form for a trailing byte.
 */
typedef struct form {
	uint8_t	bytes[FEBI_RIG_SAVED_BYTES + 16];
	size_t	length;
} form_t;

/* The rig's unit's saved form. */
static void
form_save(form_t *form, const febi_rig_t *rig)
{
	form->length = febi_save(rig->febi, form->bytes, sizeof(form->bytes));
}

static void
form_put32(form_t *form, size_t at, uint32_t value)
{
	for (uint32_t i = 0; i < 4; i++)
		form->bytes[at + i] = (uint8_t)(value >> (8 * i));
}

static void
form_put64(form_t *form, size_t at, uint64_t value)
{
	for (uint32_t i = 0; i < 8; i++)
		form->bytes[at + i] = (uint8_t)(value >> (8 * i));
}

/*
 * The lists in the form's order: the Nexus part's four, R0 to R3, then
 * the unit part's 44 after its fixed members, from CSR bit 0 to the
 * disabled indication.
 */
#define LIST_R0			0u
#define LIST_R1			1u
#define LIST_R3			3u
#define LIST_UNIT		4u	/* CSR bit 0's */
#define LIST_LAST		47u	/* the disabled indication's */

/* The length of the list at at: its count and its identifiers. */
static size_t
list_length(const form_t *form, size_t at)
{
	return (2 + 2 * ((size_t)form->bytes[at] |
	    (size_t)form->bytes[at + 1] << 8));
}

/* Where list index starts, walking the lists and the parts before it. */
static size_t
form_list_offset(const form_t *form, uint32_t index)
{
	size_t at = SAVED_NEXUS_LISTS;

	for (uint32_t i = 0; i < index; i++) {
		at += list_length(form, at);
		if (i + 1 == LIST_UNIT)
			at += SAVED_UNIT_LISTS;
	}
	return (at);
}

/* Where the unit part starts: after the Nexus part's lists. */
static size_t
form_unit(const form_t *form)
{
	return (form_list_offset(form, LIST_UNIT) - SAVED_UNIT_LISTS);
}

/* Replace list index with count raw identifiers. */
static void
form_replace_list(form_t *form, uint32_t index, const uint32_t *ids,
    uint32_t count)
{
	uint8_t tail[FEBI_RIG_SAVED_BYTES];
	size_t at = form_list_offset(form, index);
	size_t old_end = at + list_length(form, at);
	size_t tail_length = form->length - old_end;

	bcopy(form->bytes + old_end, tail, tail_length);
	form->bytes[at] = (uint8_t)count;
	form->bytes[at + 1] = (uint8_t)(count >> 8);
	at += 2;
	for (uint32_t i = 0; i < count; i++, at += 2) {
		form->bytes[at] = (uint8_t)ids[i];
		form->bytes[at + 1] = (uint8_t)(ids[i] >> 8);
	}
	bcopy(tail, form->bytes + at, tail_length);
	form->length = at + tail_length;
}

/* A unit member's first byte. */
static uint8_t *
unit_member(form_t *form, size_t member)
{
	return (form->bytes + form_unit(form) + member);
}

/*
 * The time of the snapshot the breakages are restored as: setup()'s CSR
 * write leaves the rig there.
 */
#define SNAPSHOT_NS		100u

/* Ways to put one member of a saved form out of its range, one each. */
static void
break_truncated_nexus(form_t *form)
{
	form->length = SAVED_NEXUS_LISTS - 1;
}

static void
break_r0_bit29(form_t *form)
{
	form->bytes[SAVED_R0 + 3] |= 0x20;
}

static void
break_r0_claim_break(form_t *form)
{
	form->bytes[SAVED_R0 + 3] |= 0x40;
}

static void
break_r0_channel_error(form_t *form)
{
	form->bytes[SAVED_R0 + 3] |= 0x80;
}

static void
break_r2(form_t *form)
{
	form_put32(form, SAVED_R2, 0);	/* both enables active */
}

static void
break_r3_unstored(form_t *form)
{
	form->bytes[SAVED_R3] |= 0x01;	/* host 0's parity error */
}

static void
break_r3_clock(form_t *form)
{
	form->bytes[SAVED_R3 + 1] |= 0x80;	/* clock code 1 */
}

static void
break_parity_event_without_unit(form_t *form)
{
	form->bytes[SAVED_PARITY_EVENTS] = 0x02;	/* host 1 */
}

static void
break_nexus_list(form_t *form)
{
	static const uint32_t ids[] = { CM2_INFERENCE_COUNT };

	form_replace_list(form, LIST_R3, ids, CM2_NITEMS(ids));
}

static void
break_truncated_unit(form_t *form)
{
	form->length = form_unit(form) + SAVED_UNIT_LISTS - 1;
}

static void
break_soft_reset(form_t *form)
{
	unit_member(form, SAVED_CSR)[2] |= 0x80;	/* bit 23 */
}

static void
break_csr_bit21(form_t *form)
{
	unit_member(form, SAVED_CSR)[2] |= 0x20;
}

static void
break_select(form_t *form)
{
	*unit_member(form, SAVED_SELECT) = 16;
}

/* Each flag is a byte of its own, 0 or 1. */
static void
break_parity_flag(form_t *form)
{
	*unit_member(form, SAVED_PARITY) = 2;
}

static void
break_parity_valid_flag(form_t *form)
{
	*unit_member(form, SAVED_PARITY_VALID) = 2;
}

static void
break_disabled_flag(form_t *form)
{
	*unit_member(form, SAVED_DISABLED) = 2;
}

static void
break_empty_log(form_t *form)
{
	/* Byte 17 is still marked as the empty log's. */
	unit_member(form, SAVED_EEPROM)[17] = 1;
}

static void
break_pending_flag(form_t *form)
{
	*unit_member(form, SAVED_PENDING) = 2;
}

static void
break_pending_index(form_t *form)
{
	*unit_member(form, SAVED_PENDING) = 1;
	unit_member(form, SAVED_PENDING_INDEX)[0] =
	    FEBI_EEPROM_BYTES & 0xff;
	unit_member(form, SAVED_PENDING_INDEX)[1] =
	    FEBI_EEPROM_BYTES >> 8;
	form_put64(form, form_unit(form) + SAVED_PENDING_DUE,
	    SNAPSHOT_NS + 1);
}

static void
break_idle_index(form_t *form)
{
	unit_member(form, SAVED_PENDING_INDEX)[0] = 1;
}

static void
break_idle_byte(form_t *form)
{
	*unit_member(form, SAVED_PENDING_BYTE) = 1;
}

static void
break_idle_due(form_t *form)
{
	unit_member(form, SAVED_PENDING_DUE)[0] = 5;
}

static void
break_due_at_snapshot(form_t *form)
{
	*unit_member(form, SAVED_PENDING) = 1;
	form_put64(form, form_unit(form) + SAVED_PENDING_DUE,
	    SNAPSHOT_NS);
}

static void
break_due_past_time(form_t *form)
{
	*unit_member(form, SAVED_PENDING) = 1;
	form_put64(form, form_unit(form) + SAVED_PENDING_DUE,
	    CM2_TIME_MAX_NS + 1);
}

static void
break_list_none(form_t *form)
{
	static const uint32_t ids[] = { CM2_INFERENCE_NONE };

	form_replace_list(form, LIST_LAST, ids, CM2_NITEMS(ids));
}

static void
break_list_unknown(form_t *form)
{
	static const uint32_t ids[] = { CM2_INFERENCE_COUNT };

	form_replace_list(form, LIST_LAST, ids, CM2_NITEMS(ids));
}

static void
break_list_repeated(form_t *form)
{
	static const uint32_t ids[] = { CM2_INFERENCE_FEBI_HBUS_DIRTY,
	    CM2_INFERENCE_FEBI_HBUS_DIRTY };

	form_replace_list(form, LIST_LAST, ids, CM2_NITEMS(ids));
}

static void
break_list_decreasing(form_t *form)
{
	static const uint32_t ids[] = { CM2_INFERENCE_FEBI_LOCAL_RESET,
	    CM2_INFERENCE_FEBI_IRQ_LATCHED };

	form_replace_list(form, LIST_LAST, ids, CM2_NITEMS(ids));
}

static void
break_list_count(form_t *form)
{
	size_t at = form_list_offset(form, LIST_LAST);

	form->bytes[at] = 0xff;		/* more than the bytes that remain */
	form->bytes[at + 1] = 0xff;
}

static void
break_list_bit21(form_t *form)
{
	static const uint32_t ids[] = { CM2_INFERENCE_FEBI_HBUS_DIRTY };

	form_replace_list(form, LIST_UNIT + 21, ids, CM2_NITEMS(ids));
}

static void
break_list_bit23(form_t *form)
{
	static const uint32_t ids[] = { CM2_INFERENCE_FEBI_LOCAL_RESET };

	form_replace_list(form, LIST_UNIT + 23, ids, CM2_NITEMS(ids));
}

static void
break_truncated_list(form_t *form)
{
	form->length--;
}

static void
break_trailing_byte(form_t *form)
{
	form->bytes[form->length++] = 0;
}

/*
 * The saved form round-trips, and each refusal of design-febi.md 5.6,
 * made alone, fails with CM2_ERR_INVALID naming its member and changes
 * nothing.
 */
static void
test_restore_refuses_bad_state(test_context_t *context)
{
	static const struct {
		const char	*what;
		void		(*apply)(form_t *);
		const char	*member;	/* in the message */
	} breakages[] = {
		{ "a form ending inside the Nexus registers",
		    break_truncated_nexus, "febi_state.nexus.parity_events:" },
		{ "R0 bit 29", break_r0_bit29, "febi_state.nexus.r0 =" },
		{ "R0 bit 30", break_r0_claim_break, "febi_state.nexus.r0 =" },
		{ "R0 bit 31", break_r0_channel_error,
		    "febi_state.nexus.r0 =" },
		{ "R2 with both NVRAM enables active", break_r2,
		    "febi_state.nexus.r2 =" },
		{ "an R3 bit it does not store", break_r3_unstored,
		    "febi_state.nexus.r3 =" },
		{ "an R3 clock code the profile refuses", break_r3_clock,
		    "febi_state.nexus.r3 =" },
		{ "a parity event for a port without a unit",
		    break_parity_event_without_unit,
		    "febi_state.nexus.parity_events =" },
		{ "a Nexus list naming an unknown entry", break_nexus_list,
		    "febi_state.nexus.r3_prov:" },
		{ "a form ending inside the unit's members",
		    break_truncated_unit,
		    "febi_state.units[0].eeprom.pending_due_ns:" },
		{ "CSR bit 23", break_soft_reset, "febi_state.units[0].csr =" },
		{ "CSR bit 21", break_csr_bit21, "febi_state.units[0].csr =" },
		{ "a select above 15", break_select,
		    "febi_state.units[0].last_select =" },
		{ "a parity flag of 2", break_parity_flag,
		    "febi_state.units[0].last_parity:" },
		{ "a validity flag of 2", break_parity_valid_flag,
		    "febi_state.units[0].last_parity_valid:" },
		{ "a disabled flag of 2", break_disabled_flag,
		    "febi_state.units[0].hbus_disabled_error:" },
		{ "a written byte marked as the empty log's",
		    break_empty_log, "febi_state.units[0].eeprom.empty_log:" },
		{ "a pending flag of 2", break_pending_flag,
		    "febi_state.units[0].eeprom.pending:" },
		{ "a pending write past the EEPROM", break_pending_index,
		    "febi_state.units[0].eeprom.pending_index =" },
		{ "an idle EEPROM with an index", break_idle_index,
		    "febi_state.units[0].eeprom.pending_index =" },
		{ "an idle EEPROM with a byte", break_idle_byte,
		    "febi_state.units[0].eeprom.pending_byte =" },
		{ "an idle EEPROM with a commit time", break_idle_due,
		    "febi_state.units[0].eeprom.pending_due_ns =" },
		{ "a pending write due at the snapshot",
		    break_due_at_snapshot,
		    "febi_state.units[0].eeprom.pending_due_ns =" },
		{ "a pending write due past the latest time",
		    break_due_past_time,
		    "febi_state.units[0].eeprom.pending_due_ns =" },
		{ "a list naming no inference", break_list_none,
		    "febi_state.units[0].disabled_prov:" },
		{ "a list naming an entry past the registry",
		    break_list_unknown, "febi_state.units[0].disabled_prov:" },
		{ "a list naming an entry twice", break_list_repeated,
		    "febi_state.units[0].disabled_prov:" },
		{ "a list out of order", break_list_decreasing,
		    "febi_state.units[0].disabled_prov:" },
		{ "a count larger than the bytes that remain",
		    break_list_count, "febi_state.units[0].disabled_prov:" },
		{ "a list for CSR bit 21", break_list_bit21,
		    "febi_state.units[0].csr_prov[21]:" },
		{ "a list for CSR bit 23", break_list_bit23,
		    "febi_state.units[0].csr_prov[23]:" },
		{ "a truncated last list", break_truncated_list,
		    "febi_state.units[0].disabled_prov:" },
		{ "a byte after the form's end", break_trailing_byte,
		    "febi_state: 1 bytes left over" },
	};
	febi_rig_params_t params;
	febi_state_t good, after;
	form_t form, resaved;
	cm2_error_t error;
	febi_rig_t rig;

	febi_rig_default_params(&params, context->fastpaths);
	if (!setup(context, &rig, &params, CSR_HBUS_ENABLE))
		return;
	if (!TEST_REQUIRE(context, rig.now_ns == SNAPSHOT_NS, "the rig is at "
	    "%llu ns", (unsigned long long)rig.now_ns))
		goto out;
	febi_state(rig.febi, &good);
	form_save(&form, &rig);
	TEST_CHECK_STATUS(context, febi_restore(rig.febi, form.bytes,
	    form.length, SNAPSHOT_NS, &error), CM2_OK, &error);
	form_save(&resaved, &rig);
	TEST_CHECK(context, resaved.length == form.length &&
	    bcmp(resaved.bytes, form.bytes, form.length) == 0,
	    "the form does not round-trip");

	for (size_t i = 0; i < CM2_NITEMS(breakages); i++) {
		form_t bad = form;

		breakages[i].apply(&bad);
		cm2_error_clear(&error);
		TEST_CHECK(context, febi_restore(rig.febi, bad.bytes,
		    bad.length, SNAPSHOT_NS, &error) == CM2_ERR_INVALID &&
		    strstr(error.message, breakages[i].member) != NULL,
		    "%s: expected a refusal naming \"%s\", got %s",
		    breakages[i].what, breakages[i].member, error.message);
		febi_state(rig.febi, &after);
		TEST_CHECK(context, febi_rig_state_equal(&rig, &good, &after),
		    "%s changed the unit", breakages[i].what);
	}
out:
	febi_rig_fini(&rig);
}

/*
 * No run leaves febi-local-reset on a control the CSR holds set, so
 * restore refuses it on each stored control in turn, naming the bit's
 * list and changing nothing, and accepts it on the same control held
 * clear, as construction leaves it (design-febi.md 5.6). The harm it
 * prevents: limit code 5 whose lane still carries the mark would put H
 * after the set-up word's code 2, so a wait accepted between the two
 * would rest on the entry unrecorded (design-febi.md 6.1).
 */
static void
test_restore_refuses_marked_held_controls(test_context_t *context)
{
	static const uint32_t marked[] = { CM2_INFERENCE_FEBI_LOCAL_RESET };
	febi_rig_params_t params;
	febi_state_t good, after;
	form_t form, bad;
	cm2_error_t error;
	febi_rig_t rig;
	char member[40];

	febi_rig_default_params(&params, context->fastpaths);
	if (!setup(context, &rig, &params, CSR_HBUS_ENABLE))
		return;
	febi_state(rig.febi, &good);
	form_save(&form, &rig);

	for (uint32_t bit = 0; bit < 32; bit++) {
		if ((FEBI_CSR_STORED_CONTROLS >> bit & 1) == 0)
			continue;
		bad = form;
		unit_member(&bad, SAVED_CSR)[bit / 8] |=
		    (uint8_t)(1u << (bit % 8));
		form_replace_list(&bad, LIST_UNIT + bit, marked,
		    CM2_NITEMS(marked));
		(void)snprintf(member, sizeof(member), "units[0].csr_prov[%u]:",
		    bit);
		cm2_error_clear(&error);
		TEST_CHECK(context, febi_restore(rig.febi, bad.bytes,
		    bad.length, SNAPSHOT_NS, &error) == CM2_ERR_INVALID &&
		    strstr(error.message, member) != NULL, "bit %u held set "
		    "and marked: expected a refusal naming \"%s\", got %s",
		    bit, member, error.message);
		febi_state(rig.febi, &after);
		TEST_CHECK(context, febi_rig_state_equal(&rig, &good, &after),
		    "bit %u: the refusal changed the unit", bit);

		if ((CSR_HBUS_ENABLE >> bit & 1) != 0)
			continue;
		bad = form;
		form_replace_list(&bad, LIST_UNIT + bit, marked,
		    CM2_NITEMS(marked));
		TEST_CHECK_STATUS(context, febi_restore(rig.febi, bad.bytes,
		    bad.length, SNAPSHOT_NS, &error), CM2_OK, &error);
		(void)febi_restore(rig.febi, form.bytes, form.length,
		    SNAPSHOT_NS, &error);
	}
	febi_rig_fini(&rig);
}

/*
 * Restored provenance is the unit's: a form whose R0 rests on an
 * inference makes every decision R0 routes or selects record it, a
 * sequencer register read, an R0 read and a shadow read alike, and an R0
 * write gives R0 a fresh value that rests on nothing.
 */
static void
test_restored_provenance_is_recorded(test_context_t *context)
{
	static const uint32_t r0_rests_on[] = {
	    CM2_INFERENCE_NEXUS_ACCESS_CONTROL };
	static const uint32_t offsets[] = { UCSR1, NEXUS_R0, NEXUS_SHADOW };
	febi_rig_params_t params;
	fe_cycle_result_t result;
	febi_stop_t stop;
	cm2_error_t error;
	febi_rig_t rig;
	form_t form;
	uint64_t stamp = 1000;

	febi_rig_default_params(&params, context->fastpaths);
	if (!setup(context, &rig, &params, CSR_HBUS_ENABLE))
		return;
	if (!TEST_REQUIRE(context, febi_rig_cycle(&rig, 200, NEXUS_R0, 4,
	    true, 1u << 26, NULL, &result, &stop), "R0 write stopped"))
		goto out;
	form_save(&form, &rig);
	form_replace_list(&form, LIST_R0, r0_rests_on,
	    CM2_NITEMS(r0_rests_on));
	if (!TEST_REQUIRE_STATUS(context, febi_restore(rig.febi, form.bytes,
	    form.length, rig.now_ns, &error), CM2_OK, &error))
		goto out;
	for (size_t i = 0; i < CM2_NITEMS(offsets); i++) {
		febi_rig_clear_record(&rig);
		TEST_CHECK(context, febi_rig_cycle(&rig, stamp++, offsets[i], 4,
		    false, 0, NULL, &result, &stop) &&
		    febi_rig_recorded(&rig, CM2_INFERENCE_NEXUS_ACCESS_CONTROL),
		    "0x%04x: R0's restored provenance recorded", offsets[i]);
	}
	(void)febi_rig_cycle(&rig, stamp++, NEXUS_R0, 4, true, 1u << 26, NULL,
	    &result, &stop);
	febi_rig_clear_record(&rig);
	TEST_CHECK(context, febi_rig_cycle(&rig, stamp++, UCSR1, 4, false, 0,
	    NULL, &result, &stop) && !febi_rig_recorded(&rig,
	    CM2_INFERENCE_NEXUS_ACCESS_CONTROL), "an R0 write rests on "
	    "nothing restored");
out:
	febi_rig_fini(&rig);
}

/* The operations of test_every_decision_reads_its_controls(). */
static bool
run_collect_irq(febi_rig_t *rig)
{
	febi_stop_t stop;
	uint8_t levels;

	return (febi_collect_irq(rig->febi, 1000, &levels, &stop));
}

static bool
run_cycle(febi_rig_t *rig, uint64_t stamp, uint32_t offset, uint8_t width,
    bool write, uint32_t data)
{
	fe_cycle_result_t result;
	febi_stop_t stop;

	return (febi_rig_cycle(rig, stamp, offset, width, write, data, NULL,
	    &result, &stop));
}

static bool
run_noop_expiry(febi_rig_t *rig)
{
	return (run_cycle(rig, 1000, NOOP, 4, false, 0));
}

/* A master deadline in the stamp's own tick wins before any preparation. */
static bool
run_noop_master_expiry(febi_rig_t *rig)
{
	const uint64_t deadline = 1000;
	fe_cycle_result_t result;
	febi_stop_t stop;

	return (febi_rig_cycle(rig, 1000, NOOP, 4, false, 0, &deadline,
	    &result, &stop) && result.status == FE_TIMEOUT);
}

static bool
run_input_push(febi_rig_t *rig)
{
	return (run_cycle(rig, 1000, UCFIFO, 4, true, 1));
}

static bool
run_register_read(febi_rig_t *rig)
{
	return (run_cycle(rig, 1000, UCSR1, 4, false, 0));
}

static bool
run_register_write(febi_rig_t *rig)
{
	return (run_cycle(rig, 1000, UCCSA, 4, true, 1));
}

/*
 * The parity bit a write's launch retains, read through HSTAT's lane 2
 * (bits 15:8). The write's own decisions read bit 11 too, so the record
 * is cleared between the two: only what the retained bit carries counts.
 */
static bool
run_retained_parity_bit(febi_rig_t *rig)
{
	if (!run_register_write(rig))
		return (false);
	febi_rig_clear_record(rig);
	return (run_cycle(rig, 2000, HSTAT + 2, 1, false, 0));
}

static bool
run_eeprom_write(febi_rig_t *rig)
{
	return (run_cycle(rig, 1000, EEPROM, 4, true, 0x5a));
}

static bool
run_read_only_write(febi_rig_t *rig)
{
	return (run_cycle(rig, 1000, HSTAT, 4, true, 0));
}

static bool
run_csr_read(febi_rig_t *rig)
{
	return (run_cycle(rig, 1000, CSR, 4, false, 0));
}

static bool
run_csr_lane_2_read(febi_rig_t *rig)
{
	return (run_cycle(rig, 1000, CSR + 2, 1, false, 0));
}

/* An access error applies disable-on-error; the next read reads it. */
static bool
run_disable_on_error(febi_rig_t *rig)
{
	return (run_read_only_write(rig) &&
	    run_cycle(rig, 2000, UCSR1, 4, false, 0));
}

/*
 * The control decisions of design-febi.md 5.2, one operation each, and
 * the CSR control bits each reads, as literals (design-febi.md 11.1):
 * a sentinel entry planted on control bit b through the saved form is
 * recorded by an operation exactly when b is among the bits its
 * decisions read. The sentinel, febi-vme-am, is one no FEBI path records
 * of its own. The base unit's controls hold a written HBUS enable, with
 * the operation's extra controls, and rest on nothing else; a bad-parity
 * read runs against a sequencer whose register reads fail parity.
 */
static void
test_every_decision_reads_its_controls(test_context_t *context)
{
	static const struct {
		const char	*what;
		bool		(*run)(febi_rig_t *);
		uint32_t	reads;		/* control bits */
		uint32_t	extra_controls;	/* written with the enable */
		bool		bad_read_parity;
	} operations[] = {
		/* level, master enable, the seven condition enables */
		{ .what = "the interrupt request", .run = run_collect_irq,
		    .reads = 0x0000f7f0u },
		/* HBUS enable; limit code, async HBUS, bus error on timeout */
		{ .what = "a no-op's expiry", .run = run_noop_expiry,
		    .reads = 0x0019000fu },
		/* the same decision when the master wins at the first cut */
		{ .what = "a no-op's master expiry",
		    .run = run_noop_master_expiry, .reads = 0x0019000fu },
		/* HBUS enable; force and check parity */
		{ .what = "a register read", .run = run_register_read,
		    .reads = 0x00120800u },
		/* the same, and bit 16 for the parity error's reply */
		{ .what = "a bad-parity read", .run = run_register_read,
		    .reads = 0x00130800u, .extra_controls = CSR_CHECK_PARITY,
		    .bad_read_parity = true },
		/* the same, and force parity again for the parity bit sent */
		{ .what = "a register write", .run = run_register_write,
		    .reads = 0x00120800u },
		/* force parity alone, through the bit the launch retained */
		{ .what = "a write's retained parity bit",
		    .run = run_retained_parity_bit, .reads = 0x00000800u },
		/* HBUS enable; the FIFO's forced-parity flag, then parity */
		{ .what = "an input push", .run = run_input_push,
		    .reads = 0x00120800u },
		/* the EEPROM write enable */
		{ .what = "an EEPROM write", .run = run_eeprom_write,
		    .reads = 0x00400000u },
		/* bus error on timeout */
		{ .what = "a read-only write", .run = run_read_only_write,
		    .reads = 0x00010000u },
		/* every stored control */
		{ .what = "a CSR read", .run = run_csr_read,
		    .reads = 0x005fffffu },
		/* bits 15:8 */
		{ .what = "a CSR read of lane 2", .run = run_csr_lane_2_read,
		    .reads = 0x0000ff00u },
		/* bit 16; bits 18 and 20 into the enable; the read's */
		{ .what = "disable-on-error", .run = run_disable_on_error,
		    .reads = 0x00170800u },
	};
	static const uint32_t sentinel[] = { CM2_INFERENCE_FEBI_VME_AM };
	febi_rig_params_t params;
	cm2_error_t error;
	febi_rig_t rig;
	form_t form;

	for (size_t i = 0; i < CM2_NITEMS(operations); i++) {
		febi_rig_default_params(&params, context->fastpaths);
		params.bad_read_parity = operations[i].bad_read_parity;
		for (uint32_t bit = 0; bit < 24; bit++) {
			bool expected = (operations[i].reads >> bit & 1) != 0;

			if ((FEBI_CSR_STORED_CONTROLS >> bit & 1) == 0)
				continue;
			if (!setup(context, &rig, &params, CSR_HBUS_ENABLE |
			    operations[i].extra_controls))
				return;
			form_save(&form, &rig);
			form_replace_list(&form, LIST_UNIT + bit, sentinel,
			    CM2_NITEMS(sentinel));
			if (!TEST_REQUIRE_STATUS(context, febi_restore(rig.febi,
			    form.bytes, form.length, rig.now_ns, &error), CM2_OK,
			    &error)) {
				febi_rig_fini(&rig);
				return;
			}
			febi_rig_clear_record(&rig);
			TEST_CHECK(context, operations[i].run(&rig), "%s with "
			    "bit %u planted stopped", operations[i].what, bit);
			TEST_CHECK(context, febi_rig_recorded(&rig,
			    CM2_INFERENCE_FEBI_VME_AM) == expected, "%s: bit %u "
			    "%s", operations[i].what, bit, expected ?
			    "not recorded" : "recorded");
			febi_rig_fini(&rig);
		}
	}
}

/*
 * The saved form is laid out as the SAVED_ offsets above say: a form with
 * a distinct value in every fixed member, a written EEPROM byte and the
 * lists of R1 and of vector lane 2 restores into exactly those members,
 * holds the machine's initial EEPROM digest where the layout puts it,
 * and saves back to the same bytes.
 */
static void
test_saved_form_layout(test_context_t *context)
{
	static const uint32_t r1_rests_on[] = {
	    CM2_INFERENCE_NEXUS_POWER_UP };
	static const uint32_t lane_2_rests_on[] = {
	    CM2_INFERENCE_FEBI_HBUS_METADATA };
	const febi_unit_state_t *restored;
	febi_rig_params_t params;
	febi_state_t state;
	form_t form, resaved;
	cm2_error_t error;
	febi_rig_t rig;
	size_t unit;

	febi_rig_default_params(&params, context->fastpaths);
	if (!setup(context, &rig, &params, CSR_HBUS_ENABLE))
		return;
	form_save(&form, &rig);
	form_put32(&form, SAVED_R0, 0x05001234u);
	form_put32(&form, SAVED_R1, 0xdeadbeefu);
	form_put32(&form, SAVED_R2, 0xc0000100u);
	form_put32(&form, SAVED_R3, 0x00020924u);
	form.bytes[SAVED_PARITY_EVENTS] = 0x1;
	form_replace_list(&form, LIST_R1, r1_rests_on,
	    CM2_NITEMS(r1_rests_on));
	unit = form_unit(&form);
	form_put32(&form, unit + SAVED_CSR, 0x20100030u);
	form_put32(&form, unit + SAVED_VECTOR, 0x0102034du);
	form_put32(&form, unit + SAVED_LAST_DATA, 0xfeedfaceu);
	form.bytes[unit + SAVED_SELECT] = 13;
	form.bytes[unit + SAVED_PARITY] = 1;
	form.bytes[unit + SAVED_PARITY_VALID] = 0;
	form.bytes[unit + SAVED_DISABLED] = 1;
	/* EEPROM byte 5 written, so no longer the empty log's. */
	form.bytes[unit + SAVED_EEPROM + 5] = 0x5a;
	form.bytes[unit + SAVED_EMPTY_LOG] = 0xdf;
	form.bytes[unit + SAVED_PENDING] = 1;
	form.bytes[unit + SAVED_PENDING_INDEX] = 0x11; /* index 0x411 */
	form.bytes[unit + SAVED_PENDING_INDEX + 1] = 0x04;
	form.bytes[unit + SAVED_PENDING_BYTE] = 0x99;
	form.bytes[unit + SAVED_PENDING_DUE + 1] = 0x42; /* 0x4200 ns */
	form_replace_list(&form, LIST_UNIT + 32 + 2, lane_2_rests_on,
	    CM2_NITEMS(lane_2_rests_on));
	TEST_CHECK(context, bcmp(form.bytes + unit + SAVED_DIGEST,
	    febi_eeprom_initial_digest(rig.febi), 32) == 0, "the initial "
	    "EEPROM digest at its offset");
	if (!TEST_REQUIRE_STATUS(context, febi_restore(rig.febi, form.bytes,
	    form.length, rig.now_ns, &error), CM2_OK, &error))
		goto out;
	febi_state(rig.febi, &state);
	restored = &state.units[0];
	TEST_CHECK(context, restored->csr == 0x20100030u &&
	    restored->vector == 0x0102034du &&
	    restored->last_data == 0xfeedfaceu &&
	    restored->last_select == 13, "CSR, vector, last data and select");
	TEST_CHECK(context, restored->last_parity &&
	    !restored->last_parity_valid && restored->hbus_disabled_error,
	    "the three flags");
	TEST_CHECK(context, restored->eeprom.bytes[5] == 0x5a &&
	    restored->eeprom.empty_log[0] == 0xdf, "the EEPROM byte and its "
	    "mark");
	TEST_CHECK(context, state.nexus.r0 == 0x05001234u &&
	    state.nexus.r1 == 0xdeadbeefu && state.nexus.r2 == 0xc0000100u &&
	    state.nexus.r3 == 0x00020924u && state.nexus.parity_events == 1,
	    "the Nexus registers and parity events");
	TEST_CHECK(context, restored->eeprom.pending &&
	    restored->eeprom.pending_index == 0x411 &&
	    restored->eeprom.pending_byte == 0x99 &&
	    restored->eeprom.pending_due_ns == 0x4200, "the pending write");
	TEST_CHECK(context, febi_prov_has(state.nexus.r1_prov,
	    CM2_INFERENCE_NEXUS_POWER_UP) &&
	    febi_prov_empty(state.nexus.r0_prov), "R1's list");
	TEST_CHECK(context, febi_prov_equal(restored->vector_prov[2],
	    febi_prov_of(CM2_INFERENCE_FEBI_HBUS_METADATA)) &&
	    !febi_prov_has(restored->vector_prov[1],
	    CM2_INFERENCE_FEBI_HBUS_METADATA), "vector lane 2's list");
	form_save(&resaved, &rig);
	TEST_CHECK(context, resaved.length == form.length &&
	    bcmp(resaved.bytes, form.bytes, form.length) == 0,
	    "the form saves back unchanged");
out:
	febi_rig_fini(&rig);
}

/*
 * A modeled stop is a decision like any other: what it rests on is
 * recorded, or in strict mode stopped on, before the stop is published.
 * Each unit here holds an R0 value restored with R0 resting on
 * nexus-access-control; every stop R0's fields lead to (loopback, no
 * shadow selection, the NVRAM, a clock change, an R3 pulse that would
 * write the NVRAM, and gang-skew) records that provenance when lenient,
 * with what the Nexus register rule applied rests on (an R2 write on
 * nexus-nvram-enable, an R3 write on nexus-r3-storage, an R3 pulse on
 * R2's own provenance, planted here as nexus-power-up), and stops naming
 * R0's provenance when strict.
 */
static void
test_stops_record_what_they_rest_on(test_context_t *context)
{
	static const uint32_t r0_rests_on[] = {
	    CM2_INFERENCE_NEXUS_ACCESS_CONTROL };
	static const uint32_t r2_rests_on[] = {
	    CM2_INFERENCE_NEXUS_POWER_UP };
	static const struct {
		const char	*what;
		uint32_t	r0;
		uint32_t	r2;	/* 0: the setup's */
		uint32_t	offset;
		bool		write;
		uint32_t	data;
		bool		skew;
		uint32_t	code;	/* source << 24 | reason */
		cm2_inference_t	rule;	/* also recorded when lenient */
	} stops[] = {
		{ "loopback", 0x10000000u, 0, UCSR1, false, 0, false,
		    0x03000005u, CM2_INFERENCE_NONE },
		{ "no shadow selection", 0, 0, NEXUS_SHADOW, false, 0,
		    false, 0x03000004u, CM2_INFERENCE_NONE },
		{ "the NVRAM", 2u << 26, 0, NEXUS_SHADOW, true, 0x00000100u,
		    false, 0x03000006u, CM2_INFERENCE_NEXUS_NVRAM_ENABLE },
		{ "a clock change", 3u << 26, 0, NEXUS_SHADOW, true,
		    0x00008924u, false, 0x03000007u,
		    CM2_INFERENCE_NEXUS_R3_STORAGE },
		{ "an R3 pulse", 3u << 26, 0x80000100u, NEXUS_SHADOW, true,
		    0x80000924u, false, 0x03000006u,
		    CM2_INFERENCE_NEXUS_POWER_UP },
		{ "gang-skew", 0, 0, NEXUS_R0, true, 1, true, 0x0100000cu,
		    CM2_INFERENCE_NONE },
	};

	for (size_t i = 0; i < CM2_NITEMS(stops); i++) {
		for (int strict = 0; strict < 2; strict++) {
			febi_rig_params_t params;
			fe_cycle_result_t result;
			febi_stop_t stop;
			cm2_error_t error;
			febi_rig_t rig;
			form_t form;

			febi_rig_default_params(&params, context->fastpaths);
			if (!setup(context, &rig, &params, CSR_HBUS_ENABLE))
				return;
			form_save(&form, &rig);
			febi_rig_fini(&rig);
			form_put32(&form, SAVED_R0, stops[i].r0);
			form_replace_list(&form, LIST_R0, r0_rests_on,
			    CM2_NITEMS(r0_rests_on));
			if (stops[i].r2 != 0) {
				form_put32(&form, SAVED_R2, stops[i].r2);
				form_replace_list(&form, LIST_R0 + 2,
				    r2_rests_on, CM2_NITEMS(r2_rests_on));
			}
			params.strict = strict != 0;
			if (!TEST_REQUIRE_STATUS(context, febi_rig_init(&rig,
			    &params, &error), CM2_OK, &error))
				return;
			if (!TEST_REQUIRE_STATUS(context, febi_restore(rig.febi,
			    form.bytes, form.length, SNAPSHOT_NS, &error),
			    CM2_OK, &error))
				goto next;
			/* The groups the restored R0 forms are in step. */
			rig.params.skew = stops[i].skew;
			TEST_CHECK(context, !febi_rig_cycle(&rig, 1000,
			    stops[i].offset, 4, stops[i].write, stops[i].data,
			    NULL, &result, &stop), "%s: no stop",
			    stops[i].what);
			if (strict != 0)
				TEST_CHECK(context, stop.raised &&
				    stop.code == 0x03000000u &&
				    stop.inference ==
				    CM2_INFERENCE_NEXUS_ACCESS_CONTROL,
				    "%s, strict: a stop naming R0's "
				    "provenance, got %s", stops[i].what,
				    stop.error.message);
			else
				TEST_CHECK(context, stop.raised &&
				    stop.code == stops[i].code &&
				    febi_rig_recorded(&rig,
				    CM2_INFERENCE_NEXUS_ACCESS_CONTROL) &&
				    (stops[i].rule == CM2_INFERENCE_NONE ||
				    febi_rig_recorded(&rig, stops[i].rule)),
				    "%s: the stop with R0's provenance and "
				    "its rule's recorded, got %s",
				    stops[i].what, stop.error.message);
next:
			febi_rig_fini(&rig);
		}
	}
}

/*
 * Rig equality sees everything a later access can observe: a recording
 * difference past the log's 256 kept entries, with the same call count,
 * and a difference in modeled time.
 */
static void
test_rig_equality_is_complete(test_context_t *context)
{
	febi_rig_params_t params;
	febi_rig_t a, b;
	cm2_error_t error;
	bool stopped;

	febi_rig_default_params(&params, context->fastpaths);
	if (!setup(context, &a, &params, CSR_HBUS_ENABLE))
		return;
	if (!TEST_REQUIRE_STATUS(context, febi_rig_clone(&b, &a, &error),
	    CM2_OK, &error))
		goto out_a;
	for (int i = 0; i < FEBI_RIG_LOG_ENTRIES + 10; i++) {
		(void)febi_rig_machine_ops.record_inference(&a,
		    CM2_INFERENCE_FEBI_HBUS_DIRTY, &error);
		(void)febi_rig_machine_ops.record_inference(&b,
		    CM2_INFERENCE_FEBI_HBUS_DIRTY, &error);
	}
	TEST_CHECK(context, febi_rig_equal(&a, &b), "the same recording");
	(void)febi_rig_machine_ops.record_inference(&a,
	    CM2_INFERENCE_FEBI_VME_AM, &error);
	(void)febi_rig_machine_ops.record_inference(&b,
	    CM2_INFERENCE_FEBI_IFIFO_FULL, &error);
	TEST_CHECK(context, !febi_rig_equal(&a, &b), "entries past the "
	    "log's end differ");
	febi_rig_fini(&b);

	if (!TEST_REQUIRE_STATUS(context, febi_rig_clone(&b, &a, &error),
	    CM2_OK, &error))
		goto out_a;
	(void)febi_rig_machine_ops.advance(&b, 5000, &stopped, &error);
	TEST_CHECK(context, !febi_rig_equal(&a, &b), "modeled times differ");
	febi_rig_fini(&b);
out_a:
	febi_rig_fini(&a);
}

static const test_case_t cases[] = {
	TEST_CASE(test_posted_equals_synchronous),
	TEST_CASE(test_posted_records_in_order),
	TEST_CASE(test_refused_posts_change_nothing),
	TEST_CASE(test_credit_follows_the_admission),
	TEST_CASE(test_malformed_posts_fail),
	TEST_CASE(test_adapters_decide_capacity),
	TEST_CASE(test_save_restore_continuation),
	TEST_CASE(test_restore_refuses_bad_state),
	TEST_CASE(test_restore_refuses_marked_held_controls),
	TEST_CASE(test_restored_provenance_is_recorded),
	TEST_CASE(test_every_decision_reads_its_controls),
	TEST_CASE(test_saved_form_layout),
	TEST_CASE(test_stops_record_what_they_rest_on),
	TEST_CASE(test_rig_equality_is_complete),
};

int
main(void)
{
	return (test_main("febi_differential", cases, CM2_NITEMS(cases)));
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Front-end funnel tests, against the stub machine: the time rules at and
 * one nanosecond beyond each bound, the bus timer, interrupt levels at the
 * completion, posting and its credit, pause requests, the end of a run
 * (every later call answers DISCONNECT, END written once), the checks
 * of what the machine returns, and the funnel's part in a snapshot: the
 * rest point, the saved form's round trip and refusals, and beginning a
 * restored stream.
 *
 * Every case uses one stream: it starts at 1,000 ns, with a quantum of
 * 10,000 ns and a bus timeout of 2,000 ns, posting on, over a stub of two
 * units. The snapshot cases also save a native API stream, which has no
 * quantum and no bus timer.
 */

#include <sys/stat.h>

#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/error.h>

#include "frontend/frontend.h"
#include "frontend/port.h"
#include "frontend/recording.h"
#include "support/fe_stub.h"
#include "support/machine_drive.h"
#include "harness.h"

#define START_NS	1000
#define QUANTUM_NS	10000
#define TIMEOUT_NS	2000
#define INSTRUCTION_NS	64		/* a sample front-end rate */
#define FIFO_OFFSET	0x4000u
#define CSR_OFFSET	0x0000u
#define MAX_RECORDS	64

typedef struct fixture {
	fe_stub_t	 stub;
	fe_funnel_t	*funnel;
	char		 record_path[PATH_MAX];	/* "" when not recording */
} fixture_t;

/* A recording read back: its header and records. */
typedef struct recording {
	fe_record_header_t	header;
	fe_record_t		records[MAX_RECORDS];
	size_t			count;
	bool			truncated;	/* a partial record at the end */
} recording_t;

static fe_stream_t
standard_stream(void)
{
	return ((fe_stream_t){ .start_ns = START_NS, .quantum_ns = QUANTUM_NS,
	    .bus_timeout_ns = TIMEOUT_NS, .instruction_ns = INSTRUCTION_NS,
	    .route = FE_ROUTE_FULL_SYSTEM, .posting = true });
}

static fe_record_ident_t
test_ident(void)
{
	fe_record_ident_t ident;

	machine_drive_config_ident(&ident);
	ident.cost_model_version = 1;
	ident.felink_major = 1;
	ident.felink_minor = 1;
	memcpy(ident.version, "test", 4);
	return (ident);
}

static void	fixture_destroy(fixture_t *fixture);

/*
 * Build the stub and the funnel and, when record is set, start a
 * recording into a fresh temporary file. Does not begin the stream. On
 * failure nothing of the fixture is left to destroy.
 */
static bool
fixture_create(test_context_t *context, fixture_t *fixture,
    const fe_stub_params_t *params, bool record)
{
	fe_record_ident_t ident = test_ident();
	cm2_error_t error;
	fe_port_t port;
	int fd;

	bzero(fixture, sizeof(*fixture));
	fe_stub_init(&fixture->stub, params);
	fe_stub_port(&fixture->stub, &port);
	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, fe_funnel_create(&port,
	    &fixture->funnel, &error), CM2_OK, &error))
		return (false);
	if (!record)
		return (true);

	if (!test_write_temp_file(context, "", 0, fixture->record_path)) {
		fixture_destroy(fixture);
		return (false);
	}
	fd = open(fixture->record_path, O_WRONLY | O_TRUNC);
	if (!TEST_REQUIRE(context, fd >= 0, "cannot open the recording")) {
		fixture_destroy(fixture);
		return (false);
	}
	/* fe_record_start() owns fd from the call, even when it fails. */
	if (!TEST_REQUIRE_STATUS(context, fe_record_start(fixture->funnel, fd,
	    &ident, &error), CM2_OK, &error)) {
		fixture_destroy(fixture);
		return (false);
	}
	return (true);
}

/* fixture_create() and fe_begin() with the standard stream. */
static bool
fixture_begin(test_context_t *context, fixture_t *fixture,
    const fe_stub_params_t *params, bool record)
{
	fe_stream_t stream = standard_stream();
	fe_reply_t initial;
	cm2_error_t error;

	if (!fixture_create(context, fixture, params, record))
		return (false);
	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, fe_begin(fixture->funnel, &stream,
	    &initial, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE(context, initial.status == FE_OK,
	    "the stream began ended")) {
		fixture_destroy(fixture);
		return (false);
	}
	return (true);
}

static void
fixture_destroy(fixture_t *fixture)
{
	fe_funnel_free(fixture->funnel);
	fixture->funnel = NULL;
	if (fixture->record_path[0] != '\0')
		(void)unlink(fixture->record_path);
	fixture->record_path[0] = '\0';
}

static bool
read_recording(test_context_t *context, const char *path,
    recording_t *recording)
{
	uint8_t header[FE_RECORD_HEADER_BYTES], bytes[FE_RECORD_BYTES];
	cm2_error_t error;
	ssize_t got;
	int fd;

	bzero(recording, sizeof(*recording));
	fd = open(path, O_RDONLY);
	if (!TEST_REQUIRE(context, fd >= 0, "cannot reopen the recording"))
		return (false);
	got = read(fd, header, sizeof(header));
	cm2_error_clear(&error);
	if (!TEST_REQUIRE(context, got == (ssize_t)sizeof(header),
	    "recording header: read %zd bytes", got) ||
	    !TEST_REQUIRE_STATUS(context, fe_record_header_decode(header,
	    &recording->header, NULL, &error), CM2_OK, &error)) {
		(void)close(fd);
		return (false);
	}
	while (recording->count < MAX_RECORDS) {
		got = read(fd, bytes, sizeof(bytes));
		if (got == 0)
			break;
		if (got != (ssize_t)sizeof(bytes)) {
			recording->truncated = true;
			break;
		}
		if (!TEST_REQUIRE_STATUS(context, fe_record_decode(bytes,
		    &recording->records[recording->count], &error), CM2_OK,
		    &error))
			break;
		recording->count++;
	}
	(void)close(fd);
	return (true);
}

static fe_access_t
read_access(uint64_t stamp_ns, uint8_t unit, uint32_t offset)
{
	return ((fe_access_t){ .stamp_ns = stamp_ns, .kind = FE_READ,
	    .width = 4, .unit = unit, .offset = offset });
}

static fe_access_t
write_access(uint64_t stamp_ns, uint32_t offset, uint32_t data, bool posted)
{
	return ((fe_access_t){ .stamp_ns = stamp_ns, .kind = FE_WRITE,
	    .width = 4, .offset = offset, .data = data, .posted = posted });
}

/* The run ended for this reason, and the call answered DISCONNECT. */
static void
check_ended(test_context_t *context, const fixture_t *fixture,
    const fe_reply_t *reply, uint64_t stamp_ns, fe_end_t why,
    uint32_t stop_code)
{
	const fe_end_info_t *end = fe_ended(fixture->funnel);

	TEST_CHECK(context, reply->status == FE_DISCONNECT &&
	    reply->completion_ns == stamp_ns && reply->irq_levels == 0 &&
	    reply->credit == 0 && reply->data == 0,
	    "reply status %s at %llu, expected DISCONNECT at %llu",
	    fe_status_name(reply->status),
	    (unsigned long long)reply->completion_ns,
	    (unsigned long long)stamp_ns);
	if (!TEST_REQUIRE(context, end != NULL, "the run did not end"))
		return;
	TEST_CHECK(context, end->why == why && end->stop_code == stop_code,
	    "ended %s (stop code 0x%x), expected %s (0x%x): %s",
	    fe_end_name(end->why), end->stop_code, fe_end_name(why),
	    stop_code, end->error.message);
}

static void
test_stamp_at_last_completion_is_accepted(test_context_t *context)
{
	fe_stub_params_t params;
	fixture_t fixture;
	fe_access_t access;
	fe_reply_t reply;

	fe_stub_default_params(&params, 2);
	params.stall_window = CSR_OFFSET;
	params.stall_ns = 500;
	if (!fixture_begin(context, &fixture, &params, false))
		return;

	/* At the start, which is the first last completion. */
	access = read_access(START_NS, 0, CSR_OFFSET);
	TEST_CHECK(context, fe_access(fixture.funnel, &access, &reply) ==
	    CM2_OK && reply.status == FE_OK &&
	    reply.completion_ns == START_NS + 500,
	    "first read: %s at %llu", fe_status_name(reply.status),
	    (unsigned long long)reply.completion_ns);
	TEST_CHECK(context, fe_last_completion(fixture.funnel) ==
	    START_NS + 500 && fe_last_reply(fixture.funnel) == START_NS + 500,
	    "the two times did not move to the completion");

	/* Again exactly at the completion. */
	access.stamp_ns = START_NS + 500;
	TEST_CHECK(context, fe_access(fixture.funnel, &access, &reply) ==
	    CM2_OK && reply.status == FE_OK,
	    "a stamp equal to the last completion was refused");
	fixture_destroy(&fixture);
}

static void
test_stamp_before_last_completion_ends_run(test_context_t *context)
{
	fe_stub_params_t params;
	fixture_t fixture;
	fe_access_t access;
	fe_reply_t reply;

	fe_stub_default_params(&params, 2);
	params.stall_window = CSR_OFFSET;
	params.stall_ns = 500;
	if (!fixture_begin(context, &fixture, &params, false))
		return;
	access = read_access(START_NS, 0, CSR_OFFSET);
	(void)fe_access(fixture.funnel, &access, &reply);

	access.stamp_ns = START_NS + 499;
	TEST_CHECK(context, fe_access(fixture.funnel, &access, &reply) ==
	    CM2_ERR_INVALID, "an early stamp did not end the run");
	check_ended(context, &fixture, &reply, START_NS + 499,
	    FE_END_PROTOCOL_ERROR, 0);
	TEST_CHECK(context, strstr(fe_ended(fixture.funnel)->error.message,
	    "before the last completion") != NULL, "message \"%s\"",
	    fe_ended(fixture.funnel)->error.message);
	fixture_destroy(&fixture);
}

static void
test_quantum_bound(test_context_t *context)
{
	fe_stub_params_t params;
	fixture_t fixture;
	fe_access_t access;
	fe_reply_t reply;

	fe_stub_default_params(&params, 2);
	if (!fixture_begin(context, &fixture, &params, false))
		return;

	/* Exactly one quantum after the last reply is allowed... */
	access = read_access(START_NS + QUANTUM_NS, 1, CSR_OFFSET);
	TEST_CHECK(context, fe_access(fixture.funnel, &access, &reply) ==
	    CM2_OK, "a stamp one quantum after the last reply was refused");

	/* ...and one nanosecond more is not. */
	access.stamp_ns = START_NS + 2 * QUANTUM_NS + 1;
	(void)fe_access(fixture.funnel, &access, &reply);
	check_ended(context, &fixture, &reply, access.stamp_ns,
	    FE_END_PROTOCOL_ERROR, 0);
	fixture_destroy(&fixture);
}

static void
test_yield_time(test_context_t *context)
{
	const int64_t offsets[] = { -1, 1 };
	fe_stub_params_t params;
	fixture_t fixture;
	fe_reply_t reply;

	fe_stub_default_params(&params, 2);
	if (!fixture_begin(context, &fixture, &params, false))
		return;
	TEST_CHECK(context, fe_yield(fixture.funnel, START_NS + QUANTUM_NS,
	    false, false, &reply) == CM2_OK && reply.status == FE_OK &&
	    reply.completion_ns == START_NS + QUANTUM_NS,
	    "a yield on time was refused");
	TEST_CHECK(context, fe_last_reply(fixture.funnel) ==
	    START_NS + QUANTUM_NS, "a yield did not move the last reply");
	fixture_destroy(&fixture);

	for (size_t i = 0; i < CM2_NITEMS(offsets); i++) {
		uint64_t stamp_ns = (uint64_t)((int64_t)(START_NS +
		    QUANTUM_NS) + offsets[i]);

		if (!fixture_begin(context, &fixture, &params, false))
			return;
		(void)fe_yield(fixture.funnel, stamp_ns, false, false, &reply);
		check_ended(context, &fixture, &reply, stamp_ns,
		    FE_END_PROTOCOL_ERROR, 0);
		fixture_destroy(&fixture);
	}
}

static void
test_stall_beyond_bus_timer_times_out_at_deadline(test_context_t *context)
{
	fe_stub_params_t params;
	fixture_t fixture;
	fe_access_t access;
	fe_reply_t reply;

	fe_stub_default_params(&params, 2);
	params.stall_window = CSR_OFFSET;
	params.stall_ns = TIMEOUT_NS + 1;
	if (!fixture_begin(context, &fixture, &params, false))
		return;
	access = write_access(START_NS + 10, CSR_OFFSET, 0x55, false);
	TEST_CHECK(context, fe_access(fixture.funnel, &access, &reply) ==
	    CM2_OK, "a timed-out access ended the run");
	TEST_CHECK(context, reply.status == FE_TIMEOUT &&
	    reply.completion_ns == START_NS + 10 + TIMEOUT_NS,
	    "%s at %llu, expected TIMEOUT at %llu",
	    fe_status_name(reply.status),
	    (unsigned long long)reply.completion_ns,
	    (unsigned long long)(START_NS + 10 + TIMEOUT_NS));
	TEST_CHECK(context, fixture.stub.words[0][0] == 0,
	    "the aborted write took effect");
	TEST_CHECK(context, fixture.stub.time_ns == START_NS + 10 + TIMEOUT_NS,
	    "the machine was not advanced to the deadline");
	fixture_destroy(&fixture);

	/* A stall of exactly the timeout still completes. */
	params.stall_ns = TIMEOUT_NS;
	if (!fixture_begin(context, &fixture, &params, false))
		return;
	(void)fe_access(fixture.funnel, &access, &reply);
	TEST_CHECK(context, reply.status == FE_OK &&
	    reply.completion_ns == START_NS + 10 + TIMEOUT_NS,
	    "a stall of the timeout itself: %s",
	    fe_status_name(reply.status));
	fixture_destroy(&fixture);
}

static void
test_levels_are_those_at_completion(test_context_t *context)
{
	fe_stub_params_t params;
	fixture_t fixture;
	fe_access_t access;
	fe_reply_t reply;

	fe_stub_default_params(&params, 2);
	params.stall_window = CSR_OFFSET;
	params.stall_ns = 300;
	params.irq_levels = 0x04;
	params.irq_at_ns = START_NS + 200;	/* between stamp and completion */
	if (!fixture_begin(context, &fixture, &params, false))
		return;
	access = read_access(START_NS, 0, CSR_OFFSET);
	(void)fe_access(fixture.funnel, &access, &reply);
	TEST_CHECK(context, reply.irq_levels == 0x04,
	    "levels 0x%02x at the completion, expected 0x04",
	    reply.irq_levels);
	fixture_destroy(&fixture);

	params.irq_at_ns = START_NS + 301;	/* after the completion */
	if (!fixture_begin(context, &fixture, &params, false))
		return;
	(void)fe_access(fixture.funnel, &access, &reply);
	TEST_CHECK(context, reply.irq_levels == 0,
	    "levels 0x%02x raised after the completion", reply.irq_levels);
	fixture_destroy(&fixture);
}

/*
 * design-frontend.md 7.2: the funnel collects the levels for a reply with
 * the stamp of the cycle whose reply carries them (start_ns for
 * fe_begin(), an access's stamp even when it completes later, a yield's
 * stamp), and a stop collecting them ends the run at that stamp with the
 * machine's code.
 */
static void
test_levels_stop_carries_the_reply_stamp(test_context_t *context)
{
	fe_stream_t stream = standard_stream();
	fe_stub_params_t params;
	fixture_t fixture;
	fe_access_t access;
	fe_reply_t reply;
	cm2_error_t error;

	fe_stub_default_params(&params, 1);
	params.irq_stop_at_ns = START_NS;
	if (!fixture_create(context, &fixture, &params, false))
		return;
	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, fe_begin(fixture.funnel, &stream, &reply,
	    &error), CM2_OK, &error);
	check_ended(context, &fixture, &reply, START_NS, FE_END_STOP,
	    FE_STUB_STOP_CODE);
	TEST_CHECK(context, fixture.stub.levels_stamp_ns == START_NS,
	    "the initial levels collected for %llu ns",
	    (unsigned long long)fixture.stub.levels_stamp_ns);
	fixture_destroy(&fixture);

	params.irq_stop_at_ns = START_NS + 100;
	params.stall_window = CSR_OFFSET;
	params.stall_ns = 300;
	if (!fixture_begin(context, &fixture, &params, false))
		return;
	access = read_access(START_NS + 100, 0, CSR_OFFSET);
	(void)fe_access(fixture.funnel, &access, &reply);
	check_ended(context, &fixture, &reply, START_NS + 100, FE_END_STOP,
	    FE_STUB_STOP_CODE);
	TEST_CHECK(context, fixture.stub.levels_stamp_ns == START_NS + 100 &&
	    fixture.stub.time_ns == START_NS + 400, "an access's levels "
	    "collected for %llu ns with the machine at %llu ns",
	    (unsigned long long)fixture.stub.levels_stamp_ns,
	    (unsigned long long)fixture.stub.time_ns);
	fixture_destroy(&fixture);

	fe_stub_default_params(&params, 1);
	params.irq_stop_at_ns = START_NS + QUANTUM_NS;
	if (!fixture_begin(context, &fixture, &params, false))
		return;
	(void)fe_yield(fixture.funnel, START_NS + QUANTUM_NS, false, false,
	    &reply);
	check_ended(context, &fixture, &reply, START_NS + QUANTUM_NS,
	    FE_END_STOP, FE_STUB_STOP_CODE);
	TEST_CHECK(context, fixture.stub.levels_stamp_ns ==
	    START_NS + QUANTUM_NS, "a yield's levels collected for %llu ns",
	    (unsigned long long)fixture.stub.levels_stamp_ns);
	fixture_destroy(&fixture);
}

/* The run ended in the stub's credit failure, an internal error. */
static void
check_credit_failure(test_context_t *context, const fixture_t *fixture,
    const fe_reply_t *reply, uint64_t stamp_ns)
{
	const fe_end_info_t *end = fe_ended(fixture->funnel);

	check_ended(context, fixture, reply, stamp_ns, FE_END_STOP,
	    FE_STUB_CREDIT_FAILURE_CODE);
	TEST_CHECK(context, end != NULL && end->time_ns == stamp_ns &&
	    end->error.status == CM2_ERR_INTERNAL, "the end at %llu ns with "
	    "an internal error, expected %llu ns", end != NULL ?
	    (unsigned long long)end->time_ns : 0ull,
	    (unsigned long long)stamp_ns);
}

/*
 * design-frontend.md 6.5 step 9 and 7.2: computing the credit can fail,
 * with an internal error, and the funnel ends the run with that failure
 * at the stamp of the reply that collects the credit (start_ns for
 * fe_begin(), an access's stamp even when it completes later, a yield's
 * stamp), never reading it as zero credit. With posting off the funnel
 * collects no credit, so nothing fails.
 */
static void
test_credit_failure_carries_the_reply_stamp(test_context_t *context)
{
	fe_stream_t stream = standard_stream();
	fe_stub_params_t params;
	fixture_t fixture;
	fe_access_t access;
	fe_reply_t reply;
	cm2_error_t error;

	fe_stub_default_params(&params, 1);
	params.credit = 4;
	params.credit_fails_at_ns = START_NS;
	if (!fixture_create(context, &fixture, &params, false))
		return;
	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, fe_begin(fixture.funnel, &stream, &reply,
	    &error), CM2_OK, &error);
	check_credit_failure(context, &fixture, &reply, START_NS);
	fixture_destroy(&fixture);

	params.credit_fails_at_ns = START_NS + 400;
	params.stall_window = CSR_OFFSET;
	params.stall_ns = 300;
	if (!fixture_begin(context, &fixture, &params, false))
		return;
	access = read_access(START_NS + 100, 0, CSR_OFFSET);
	(void)fe_access(fixture.funnel, &access, &reply);
	check_credit_failure(context, &fixture, &reply, START_NS + 100);
	TEST_CHECK(context, fixture.stub.time_ns == START_NS + 400, "the "
	    "credit failed with the machine at %llu ns",
	    (unsigned long long)fixture.stub.time_ns);
	fixture_destroy(&fixture);

	fe_stub_default_params(&params, 1);
	params.credit = 4;
	params.credit_fails_at_ns = START_NS + QUANTUM_NS;
	if (!fixture_begin(context, &fixture, &params, false))
		return;
	(void)fe_yield(fixture.funnel, START_NS + QUANTUM_NS, false, false,
	    &reply);
	check_credit_failure(context, &fixture, &reply,
	    START_NS + QUANTUM_NS);
	fixture_destroy(&fixture);

	stream.posting = false;
	params.credit_fails_at_ns = START_NS;
	if (!fixture_create(context, &fixture, &params, false))
		return;
	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, fe_begin(fixture.funnel, &stream, &reply,
	    &error), CM2_OK, &error);
	TEST_CHECK(context, reply.status == FE_OK && reply.credit == 0 &&
	    fe_ended(fixture.funnel) == NULL, "posting off: no credit is "
	    "computed, so none fails");
	fixture_destroy(&fixture);
}

static void
test_acknowledge_and_reset(test_context_t *context)
{
	fe_stub_params_t params;
	fixture_t fixture;
	fe_access_t access;
	fe_reply_t reply;

	fe_stub_default_params(&params, 2);
	params.irq_levels = 0x04;
	params.irq_at_ns = 0;
	params.vector = 0x83;
	if (!fixture_begin(context, &fixture, &params, false))
		return;

	access = (fe_access_t){ .stamp_ns = START_NS, .kind = FE_IACK,
	    .width = 1, .level = 3 };
	(void)fe_access(fixture.funnel, &access, &reply);
	TEST_CHECK(context, reply.status == FE_OK && reply.data == 0x83 &&
	    reply.completion_ns == START_NS,
	    "IACK at the requested level: %s 0x%x",
	    fe_status_name(reply.status), reply.data);

	access.level = 2;
	(void)fe_access(fixture.funnel, &access, &reply);
	TEST_CHECK(context, reply.status == FE_PASS && reply.data == 0,
	    "IACK at a level nobody requests: %s",
	    fe_status_name(reply.status));

	access = (fe_access_t){ .stamp_ns = START_NS, .kind = FE_RESET };
	(void)fe_access(fixture.funnel, &access, &reply);
	TEST_CHECK(context, reply.status == FE_OK && fixture.stub.resets == 1,
	    "RESET: %s, %llu resets", fe_status_name(reply.status),
	    (unsigned long long)fixture.stub.resets);
	fixture_destroy(&fixture);
}

/*
 * A posted write completes at its stamp and moves the last completion,
 * but not the last reply: it is not a delivery point. The next
 * synchronous reply's credit replaces what is left.
 */
static void
test_posted_write_within_credit(test_context_t *context)
{
	fe_stub_params_t params;
	fixture_t fixture;
	fe_access_t access;
	fe_reply_t reply;

	fe_stub_default_params(&params, 2);
	params.credit = 2;
	params.accept_posts = true;
	if (!fixture_begin(context, &fixture, &params, false))
		return;
	TEST_CHECK(context, fe_credit(fixture.funnel) == 2,
	    "initial credit %u", fe_credit(fixture.funnel));

	access = write_access(START_NS + 100, FIFO_OFFSET, 1, true);
	TEST_CHECK(context, fe_access(fixture.funnel, &access, &reply) ==
	    CM2_OK && reply.status == FE_OK &&
	    reply.completion_ns == START_NS + 100,
	    "posted write: %s", fe_status_name(reply.status));
	TEST_CHECK(context, fe_last_completion(fixture.funnel) ==
	    START_NS + 100 && fe_last_reply(fixture.funnel) == START_NS &&
	    fe_credit(fixture.funnel) == 1 && fixture.stub.fifo_writes == 1,
	    "after a posted write: completion %llu, reply %llu, credit %u",
	    (unsigned long long)fe_last_completion(fixture.funnel),
	    (unsigned long long)fe_last_reply(fixture.funnel),
	    fe_credit(fixture.funnel));

	/* The yield still counts from the last reply. */
	TEST_CHECK(context, fe_yield(fixture.funnel, START_NS + QUANTUM_NS,
	    true, false, &reply) == CM2_OK && reply.credit == 2,
	    "the yield after a posted write: %s, credit %u",
	    fe_status_name(reply.status), reply.credit);
	TEST_CHECK(context, fe_credit(fixture.funnel) == 2,
	    "the reply's credit did not replace the rest");
	fixture_destroy(&fixture);
}

static void
test_posted_write_breaches(test_context_t *context)
{
	struct {
		const char	*name;
		uint32_t	 offset;
		uint32_t	 credit;
		uint8_t		 width;
		bool		 posting;
		const char	*message;
	} cases[] = {
		{ "outside the posting range", CSR_OFFSET, 4, 4, true,
		    "outside the registers" },
		{ "just past the range", FIFO_OFFSET + 0x400, 4, 4, true,
		    "outside the registers" },
		{ "beyond the credit", FIFO_OFFSET, 0, 4, true,
		    "beyond the credit" },
		{ "posting off", FIFO_OFFSET, 4, 4, false, "without posting" },
		{ "a 2-byte write", FIFO_OFFSET, 4, 2, true, "4-byte" },
		{ "a 1-byte write", FIFO_OFFSET + 3, 4, 1, true, "4-byte" },
	};
	fe_stub_params_t params;
	fe_stream_t stream;
	fe_reply_t initial, reply;
	fixture_t fixture;
	fe_access_t access;
	cm2_error_t error;

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		fe_stub_default_params(&params, 2);
		params.credit = cases[i].credit;
		params.accept_posts = true;
		if (!fixture_create(context, &fixture, &params, false))
			return;
		stream = standard_stream();
		stream.posting = cases[i].posting;
		(void)fe_begin(fixture.funnel, &stream, &initial, &error);

		access = write_access(START_NS, cases[i].offset, 1, true);
		access.width = cases[i].width;
		(void)fe_access(fixture.funnel, &access, &reply);
		check_ended(context, &fixture, &reply, START_NS,
		    FE_END_PROTOCOL_ERROR, 0);
		TEST_CHECK(context, fe_ended(fixture.funnel) == NULL ||
		    strstr(fe_ended(fixture.funnel)->error.message,
		    cases[i].message) != NULL, "%s: message \"%s\"",
		    cases[i].name, fe_ended(fixture.funnel)->error.message);
		TEST_CHECK(context, fixture.stub.operations == 0,
		    "%s: the write reached the machine", cases[i].name);
		fixture_destroy(&fixture);
	}
}

/*
 * A posted write the machine would not accept at once ends the run in the
 * stop that names posting, is recorded, and leaves the yield's time where
 * it was.
 */
static void
test_posted_write_that_would_stall_stops(test_context_t *context)
{
	fe_stub_params_t params;
	recording_t recording;
	fixture_t fixture;
	fe_access_t access;
	fe_reply_t reply;

	fe_stub_default_params(&params, 2);
	params.credit = 4;
	params.accept_posts = false;
	if (!fixture_begin(context, &fixture, &params, true))
		return;
	access = write_access(START_NS + 50, FIFO_OFFSET, 7, true);
	TEST_CHECK(context, fe_access(fixture.funnel, &access, &reply) ==
	    CM2_ERR_UNSUPPORTED, "the posting stop's status");
	check_ended(context, &fixture, &reply, START_NS + 50, FE_END_STOP,
	    FE_STOP_POSTING);
	TEST_CHECK(context, fe_last_reply(fixture.funnel) == START_NS &&
	    fe_last_completion(fixture.funnel) == START_NS,
	    "the refused write moved the times");
	TEST_CHECK(context, fixture.stub.fifo_writes == 0,
	    "the refused write took effect");

	if (read_recording(context, fixture.record_path, &recording)) {
		TEST_CHECK(context, recording.count == 2 &&
		    recording.records[0].type == FE_RECORD_ACCESS &&
		    recording.records[0].u.access.posted &&
		    recording.records[1].type == FE_RECORD_END &&
		    recording.records[1].u.end.why == FE_END_STOP &&
		    recording.records[1].u.end.stop_code == FE_STOP_POSTING &&
		    recording.records[1].u.end.records == 1,
		    "recording of a posting stop: %zu records",
		    recording.count);
	}
	fixture_destroy(&fixture);
}

static void
test_pause_needs_pausable(test_context_t *context)
{
	fe_stub_params_t params;
	recording_t recording;
	fixture_t fixture;
	fe_reply_t reply;
	uint64_t yield_ns = START_NS + QUANTUM_NS;

	fe_stub_default_params(&params, 2);
	if (!fixture_begin(context, &fixture, &params, true))
		return;
	(void)fe_yield(fixture.funnel, yield_ns, false, true, &reply);
	TEST_CHECK(context, reply.status == FE_OK && !reply.pause,
	    "a pause at a yield that is not pausable");
	(void)fe_yield(fixture.funnel, yield_ns + QUANTUM_NS, true, true,
	    &reply);
	TEST_CHECK(context, reply.pause, "a pause at a pausable yield");
	fe_end(fixture.funnel, FE_END_EXIT, yield_ns + QUANTUM_NS);

	if (read_recording(context, fixture.record_path, &recording) &&
	    TEST_REQUIRE(context, recording.count == 5, "%zu records",
	    recording.count)) {
		TEST_CHECK(context, recording.records[0].u.yield.pause &&
		    !recording.records[0].u.yield.pausable &&
		    !recording.records[1].u.reply.pause,
		    "the first yield's inputs are not both recorded");
		TEST_CHECK(context, recording.records[2].u.yield.pause &&
		    recording.records[2].u.yield.pausable &&
		    recording.records[3].u.reply.pause,
		    "the second yield's inputs are not both recorded");
	}
	fixture_destroy(&fixture);
}

/*
 * After the end every call answers DISCONNECT and records nothing; END is
 * written once, whatever ends the run and whatever tries to end it again.
 */
static void
test_end_is_written_once(test_context_t *context)
{
	fe_stub_params_t params;
	recording_t recording;
	fixture_t fixture;
	fe_access_t access;
	fe_reply_t reply;

	fe_stub_default_params(&params, 2);
	params.stop_at_ns = START_NS + 500;
	if (!fixture_begin(context, &fixture, &params, true))
		return;
	access = read_access(START_NS + 100, 0, CSR_OFFSET);
	TEST_CHECK(context, fe_access(fixture.funnel, &access, &reply) ==
	    CM2_OK, "a read before the stop");

	/* The machine stops on its way to the stamp. */
	access.stamp_ns = START_NS + 600;
	TEST_CHECK(context, fe_access(fixture.funnel, &access, &reply) ==
	    CM2_ERR_UNSUPPORTED, "the stub stop's status");
	check_ended(context, &fixture, &reply, START_NS + 600, FE_END_STOP,
	    FE_STUB_STOP_CODE);

	fe_end(fixture.funnel, FE_END_EXIT, START_NS + 700);
	fe_end(fixture.funnel, FE_END_LOST, START_NS + 800);
	access.stamp_ns = START_NS + 900;
	TEST_CHECK(context, fe_access(fixture.funnel, &access, &reply) ==
	    CM2_ERR_UNSUPPORTED && reply.status == FE_DISCONNECT,
	    "an access after the end");
	(void)fe_yield(fixture.funnel, START_NS + 100 + QUANTUM_NS, true,
	    false, &reply);
	TEST_CHECK(context, reply.status == FE_DISCONNECT,
	    "a yield after the end");
	TEST_CHECK(context, fe_ended(fixture.funnel)->why == FE_END_STOP &&
	    fe_ended(fixture.funnel)->time_ns == START_NS + 600,
	    "a later end replaced the first");

	if (read_recording(context, fixture.record_path, &recording)) {
		TEST_CHECK(context, !recording.truncated &&
		    recording.count == 4 &&
		    recording.records[2].type == FE_RECORD_ACCESS &&
		    recording.records[3].type == FE_RECORD_END &&
		    recording.records[3].u.end.records == 3 &&
		    recording.records[3].u.end.time_ns == START_NS + 600,
		    "the recording holds %zu records", recording.count);
	}
	fixture_destroy(&fixture);
}

/*
 * After the end a posted write still uses up the credit the front end last
 * received; the session closes the channel once none is left.
 */
static void
test_posted_writes_after_end_use_credit(test_context_t *context)
{
	fe_stub_params_t params;
	fixture_t fixture;
	fe_access_t access;
	fe_reply_t reply;

	fe_stub_default_params(&params, 2);
	params.credit = 2;
	if (!fixture_begin(context, &fixture, &params, false))
		return;
	fe_end(fixture.funnel, FE_END_INTERRUPTED, START_NS);
	access = write_access(START_NS, FIFO_OFFSET, 1, true);
	(void)fe_access(fixture.funnel, &access, &reply);
	TEST_CHECK(context, reply.status == FE_DISCONNECT &&
	    fe_credit(fixture.funnel) == 1, "credit %u after one dropped write",
	    fe_credit(fixture.funnel));
	TEST_CHECK(context, fixture.stub.operations == 0,
	    "a dropped write reached the machine");
	fixture_destroy(&fixture);
}

/*
 * The header and the two records kept ahead are admitted before anything
 * is written. With an allowance just short of them, on a recorded
 * stream, the run ends as it begins in the allowance's stop, the
 * recording stays empty (no header, no END: it never outgrows the
 * allowance), the end says why the recording is not whole, and the
 * failed charge draws nothing.
 */
static void
test_trace_allowance_admits_the_header_first(test_context_t *context)
{
	const uint64_t allowances[] = { 0, FE_RECORD_HEADER_BYTES,
	    FE_RECORD_HEADER_BYTES + 2 * FE_RECORD_BYTES - 1 };
	fe_stream_t stream = standard_stream();
	const fe_end_info_t *end;
	fe_stub_params_t params;
	fixture_t fixture;
	cm2_error_t error;
	fe_reply_t reply;
	struct stat st;

	for (size_t i = 0; i < CM2_NITEMS(allowances); i++) {
		fe_stub_default_params(&params, 2);
		params.trace_allowance = allowances[i];
		if (!fixture_create(context, &fixture, &params, true))
			return;
		cm2_error_clear(&error);
		TEST_CHECK_STATUS(context, fe_begin(fixture.funnel, &stream,
		    &reply, &error), CM2_OK, &error);
		check_ended(context, &fixture, &reply, START_NS, FE_END_STOP,
		    FE_STOP_TRACE_ALLOWANCE);
		end = fe_ended(fixture.funnel);
		TEST_CHECK(context, end != NULL &&
		    end->recording.status != CM2_OK &&
		    strstr(end->recording.message, "header") != NULL,
		    "allowance %llu: the end calls the recording whole: %s",
		    (unsigned long long)allowances[i],
		    end != NULL ? end->recording.message : "");
		TEST_CHECK(context, fixture.stub.trace_used == 0,
		    "allowance %llu: the failed charge drew %llu bytes",
		    (unsigned long long)allowances[i],
		    (unsigned long long)fixture.stub.trace_used);
		TEST_CHECK(context, stat(fixture.record_path, &st) == 0 &&
		    st.st_size == 0, "allowance %llu: a recording of %lld "
		    "bytes", (unsigned long long)allowances[i],
		    (long long)st.st_size);
		fixture_destroy(&fixture);
	}
}

static void
test_trace_allowance_stops_the_run(test_context_t *context)
{
	fe_stub_params_t params;
	fixture_t fixture;
	fe_access_t access;
	fe_reply_t reply;

	/*
	 * The header, the two records kept ahead (the access that finds the
	 * allowance exhausted, and END), and one access with its reply.
	 */
	fe_stub_default_params(&params, 2);
	params.trace_allowance = FE_RECORD_HEADER_BYTES + 4 * FE_RECORD_BYTES;
	if (!fixture_begin(context, &fixture, &params, false))
		return;
	access = read_access(START_NS, 0, CSR_OFFSET);
	TEST_CHECK(context, fe_access(fixture.funnel, &access, &reply) ==
	    CM2_OK, "the access that fits");
	(void)fe_access(fixture.funnel, &access, &reply);
	check_ended(context, &fixture, &reply, START_NS, FE_END_STOP,
	    FE_STOP_TRACE_ALLOWANCE);
	TEST_CHECK(context, fixture.stub.operations == 1,
	    "the access beyond the allowance was performed");
	fixture_destroy(&fixture);

	/* Not even the header fits: the run ends as it begins. */
	params.trace_allowance = FE_RECORD_HEADER_BYTES;
	if (!fixture_create(context, &fixture, &params, false))
		return;
	{
		fe_stream_t stream = standard_stream();
		cm2_error_t error;

		TEST_CHECK_STATUS(context, fe_begin(fixture.funnel, &stream,
		    &reply, &error), CM2_OK, &error);
		check_ended(context, &fixture, &reply, START_NS, FE_END_STOP,
		    FE_STOP_TRACE_ALLOWANCE);
		/* The stream had begun on the full-system route. */
		TEST_CHECK(context, fixture.stub.image_selections == 1,
		    "a stop inside fe_begin() selected the image %llu times",
		    (unsigned long long)fixture.stub.image_selections);
	}
	fixture_destroy(&fixture);
}

static void
test_recording_write_failure_stops(test_context_t *context)
{
	fe_record_ident_t ident = test_ident();
	fe_stream_t stream = standard_stream();
	fe_stub_params_t params;
	fe_reply_t reply;
	fixture_t fixture;
	cm2_error_t error;
	int fd;

	fe_stub_default_params(&params, 2);
	if (!fixture_create(context, &fixture, &params, false))
		return;
	fd = open("/dev/null", O_RDONLY);
	if (!TEST_REQUIRE(context, fd >= 0, "cannot open /dev/null")) {
		fixture_destroy(&fixture);
		return;
	}
	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, fe_record_start(fixture.funnel, fd, &ident,
	    &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, fe_begin(fixture.funnel, &stream, &reply,
	    &error), CM2_OK, &error);
	check_ended(context, &fixture, &reply, START_NS, FE_END_STOP,
	    FE_STOP_RECORDING_WRITE);
	/*
	 * The header write failed inside fe_begin(), on a full-system
	 * stream: the image is selected although no END can be written.
	 */
	TEST_CHECK(context, fixture.stub.image_selections == 1,
	    "a failed recording selected the image %llu times",
	    (unsigned long long)fixture.stub.image_selections);
	fixture_destroy(&fixture);
}

/* A route's bad access ends the run before it reaches the machine. */
static void
test_invalid_access_is_a_breach(test_context_t *context)
{
	const fe_access_t cases[] = {
		{ .stamp_ns = START_NS, .kind = FE_READ, .width = 4,
		    .unit = 2 },
		{ .stamp_ns = START_NS, .kind = FE_READ, .width = 4,
		    .offset = FE_UNIT_BYTES },
		{ .stamp_ns = START_NS, .kind = FE_READ, .width = 2,
		    .offset = 1 },
		{ .stamp_ns = START_NS, .kind = FE_WRITE, .width = 1,
		    .data = 0x100 },
		{ .stamp_ns = START_NS, .kind = FE_IACK, .width = 1,
		    .level = 8 },
		{ .stamp_ns = START_NS, .kind = (fe_kind_t)9, .width = 4 },
	};
	fe_stub_params_t params;
	fixture_t fixture;
	fe_reply_t reply;

	fe_stub_default_params(&params, 2);
	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		if (!fixture_begin(context, &fixture, &params, false))
			return;
		(void)fe_access(fixture.funnel, &cases[i], &reply);
		check_ended(context, &fixture, &reply, START_NS,
		    FE_END_PROTOCOL_ERROR, 0);
		TEST_CHECK(context, fixture.stub.operations == 0,
		    "case %zu reached the machine", i);
		fixture_destroy(&fixture);
	}
}

/* Machines that break their side of the port. */
static bool
late_cycle(void *machine CM2_UNUSED, const fe_cycle_t *cycle,
    fe_cycle_result_t *result, fe_stop_t *stop CM2_UNUSED)
{
	bzero(result, sizeof(*result));
	result->completion_ns = cycle->deadline_ns + 1;
	result->status = FE_OK;
	return (true);
}

static bool
early_timeout(void *machine CM2_UNUSED, const fe_cycle_t *cycle,
    fe_cycle_result_t *result, fe_stop_t *stop CM2_UNUSED)
{
	bzero(result, sizeof(*result));
	result->completion_ns = cycle->deadline_ns - 1;
	result->status = FE_TIMEOUT;
	return (true);
}

static bool
wide_data(void *machine CM2_UNUSED, const fe_cycle_t *cycle,
    fe_cycle_result_t *result, fe_stop_t *stop CM2_UNUSED)
{
	bzero(result, sizeof(*result));
	result->completion_ns = cycle->stamp_ns;
	result->status = FE_OK;
	result->data = (uint32_t)1 << (8 * cycle->width);
	return (true);
}

/* A stop with nothing said about it, and one that says it is no error. */
static bool
silent_stop(void *machine CM2_UNUSED, uint64_t stamp_ns CM2_UNUSED,
    fe_stop_t *stop CM2_UNUSED)
{
	return (false);
}

static bool
stop_without_error(void *machine CM2_UNUSED, uint64_t stamp_ns CM2_UNUSED,
    fe_stop_t *stop)
{
	cm2_error_clear(&stop->error);
	stop->code = 7;
	return (false);
}

static bool
bad_levels(void *machine CM2_UNUSED, uint64_t stamp_ns CM2_UNUSED,
    uint8_t *levels, fe_stop_t *stop CM2_UNUSED)
{
	*levels = 0x80;
	return (true);
}

static bool
silent_levels(void *machine CM2_UNUSED, uint64_t stamp_ns CM2_UNUSED,
    uint8_t *levels CM2_UNUSED, fe_stop_t *stop CM2_UNUSED)
{
	return (false);
}

static bool
silent_credit(void *machine CM2_UNUSED, uint32_t *credit CM2_UNUSED,
    fe_stop_t *stop CM2_UNUSED)
{
	return (false);
}

static bool
excessive_credit(void *machine CM2_UNUSED, uint32_t *credit,
    fe_stop_t *stop CM2_UNUSED)
{
	*credit = FE_CREDIT_MAX + 1;
	return (true);
}

static void
test_machine_contract_is_checked(test_context_t *context)
{
	fe_stream_t stream = standard_stream();
	const fe_end_info_t *ended;
	fe_port_ops_t ops;
	fe_stub_params_t params;
	fe_funnel_t *funnel;
	fe_access_t access;
	fe_reply_t reply;
	cm2_error_t error;
	fe_stub_t stub;
	fe_port_t port;
	bool silent;

	for (int variant = 0; variant < 9; variant++) {
		fe_stub_default_params(&params, 1);
		fe_stub_init(&stub, &params);
		fe_stub_port(&stub, &port);
		ops = *port.ops;
		switch (variant) {
		case 0:
			ops.cycle = late_cycle;
			break;
		case 1:
			ops.cycle = early_timeout;
			break;
		case 2:
			ops.cycle = wide_data;
			break;
		case 3:
			ops.bus_reset = silent_stop;
			break;
		case 4:
			ops.bus_reset = stop_without_error;
			break;
		case 5:
			ops.irq_levels = bad_levels;
			break;
		case 6:
			ops.irq_levels = silent_levels;
			break;
		case 7:
			ops.credit = silent_credit;
			break;
		default:
			ops.credit = excessive_credit;
			break;
		}
		port.ops = &ops;
		cm2_error_clear(&error);
		if (!TEST_REQUIRE_STATUS(context, fe_funnel_create(&port,
		    &funnel, &error), CM2_OK, &error))
			return;
		(void)fe_begin(funnel, &stream, &reply, &error);
		/*
		 * Bad or silently stopped levels, and a silently failed
		 * or excessive credit, show at the start; the others need
		 * a cycle or a reset.
		 */
		access = read_access(START_NS, 0, CSR_OFFSET);
		access.width = 2;
		if (variant == 3 || variant == 4)
			access = (fe_access_t){ .stamp_ns = START_NS,
			    .kind = FE_RESET };
		if (variant < 5)
			(void)fe_access(funnel, &access, &reply);
		TEST_CHECK(context, reply.status == FE_DISCONNECT &&
		    fe_ended(funnel) != NULL &&
		    fe_ended(funnel)->stop_code == FE_STOP_MACHINE_CONTRACT &&
		    fe_ended(funnel)->error.status == CM2_ERR_INTERNAL,
		    "variant %d: the machine's breach was not caught", variant);
		/* A machine that stops silently leaves the preset stop. */
		silent = variant == 3 || variant == 6 || variant == 7;
		ended = fe_ended(funnel);
		if (silent && ended != NULL)
			TEST_CHECK(context, strcmp(ended->error.message,
			    "the machine stopped without saying why") == 0,
			    "variant %d: the silent stop reads \"%s\"", variant,
			    ended->error.message);
		fe_funnel_free(funnel);
	}
}

/*
 * Every time stays at most FE_TIME_MAX: a stream with a time above it does
 * not begin; an access or a yield whose time plus the quantum plus the bus
 * timeout (the next yield's latest time after the cycle's deadline), or
 * whose time plus the port's reach where that is the larger, would pass
 * it is a breach, one nanosecond earlier is not; a stream whose quantum
 * plus bus timeout alone passes it admits no stamp; and without a bus
 * timer a completion above it is the machine breaking the port.
 */
static void
test_time_range(test_context_t *context)
{
	const uint64_t last_stamp = FE_TIME_MAX - QUANTUM_NS - TIMEOUT_NS;
	fe_stream_t stream = standard_stream();
	fe_stub_params_t params;
	fixture_t fixture;
	fe_access_t access;
	fe_reply_t reply;
	cm2_error_t error;

	fe_stub_default_params(&params, 1);
	if (!fixture_create(context, &fixture, &params, false))
		return;
	cm2_error_clear(&error);
	stream.bus_timeout_ns = FE_TIME_MAX + 1;
	TEST_CHECK_STATUS(context, fe_begin(fixture.funnel, &stream, &reply,
	    &error), CM2_ERR_INVALID, &error);
	stream = standard_stream();
	stream.start_ns = last_stamp - 1;
	TEST_CHECK_STATUS(context, fe_begin(fixture.funnel, &stream, &reply,
	    &error), CM2_OK, &error);
	access = read_access(last_stamp, 0, CSR_OFFSET);
	TEST_CHECK(context, fe_access(fixture.funnel, &access, &reply) ==
	    CM2_OK && reply.status == FE_OK, "the latest stamp was refused");
	access.stamp_ns = last_stamp + 1;
	(void)fe_access(fixture.funnel, &access, &reply);
	check_ended(context, &fixture, &reply, last_stamp + 1,
	    FE_END_PROTOCOL_ERROR, 0);
	fixture_destroy(&fixture);

	/* The quantum plus the bus timeout alone passes the range. */
	if (!fixture_create(context, &fixture, &params, false))
		return;
	stream = standard_stream();
	stream.quantum_ns = FE_TIME_MAX;
	stream.bus_timeout_ns = FE_TIME_MAX;
	TEST_CHECK_STATUS(context, fe_begin(fixture.funnel, &stream, &reply,
	    &error), CM2_OK, &error);
	access = read_access(START_NS, 0, CSR_OFFSET);
	(void)fe_access(fixture.funnel, &access, &reply);
	check_ended(context, &fixture, &reply, START_NS,
	    FE_END_PROTOCOL_ERROR, 0);
	fixture_destroy(&fixture);

	/* A quantum plus a bus timeout of exactly the range admits stamp 0. */
	if (!fixture_create(context, &fixture, &params, false))
		return;
	stream = standard_stream();
	stream.start_ns = 0;
	stream.bus_timeout_ns = FE_TIME_MAX - QUANTUM_NS;
	TEST_CHECK_STATUS(context, fe_begin(fixture.funnel, &stream, &reply,
	    &error), CM2_OK, &error);
	access = read_access(0, 0, CSR_OFFSET);
	TEST_CHECK(context, fe_access(fixture.funnel, &access, &reply) ==
	    CM2_OK && reply.status == FE_OK, "stamp 0 was refused");
	access.stamp_ns = 1;
	(void)fe_access(fixture.funnel, &access, &reply);
	check_ended(context, &fixture, &reply, 1, FE_END_PROTOCOL_ERROR, 0);
	fixture_destroy(&fixture);

	params.reach_ns = 2 * (QUANTUM_NS + TIMEOUT_NS);
	if (!fixture_create(context, &fixture, &params, false))
		return;
	stream = standard_stream();
	stream.start_ns = FE_TIME_MAX - params.reach_ns - 1;
	TEST_CHECK_STATUS(context, fe_begin(fixture.funnel, &stream, &reply,
	    &error), CM2_OK, &error);
	access = read_access(FE_TIME_MAX - params.reach_ns, 0, CSR_OFFSET);
	TEST_CHECK(context, fe_access(fixture.funnel, &access, &reply) ==
	    CM2_OK && reply.status == FE_OK, "the latest stamp the reach "
	    "allows was refused");
	access.stamp_ns++;
	(void)fe_access(fixture.funnel, &access, &reply);
	check_ended(context, &fixture, &reply, access.stamp_ns,
	    FE_END_PROTOCOL_ERROR, 0);
	fixture_destroy(&fixture);

	/* A yield keeps the same bound. */
	if (!fixture_create(context, &fixture, &params, false))
		return;
	stream = (fe_stream_t){ .start_ns = FE_TIME_MAX - params.reach_ns,
	    .route = FE_ROUTE_NATIVE_API };
	TEST_CHECK_STATUS(context, fe_begin(fixture.funnel, &stream, &reply,
	    &error), CM2_OK, &error);
	(void)fe_yield(fixture.funnel, stream.start_ns + 1, false, false,
	    &reply);
	check_ended(context, &fixture, &reply, stream.start_ns + 1,
	    FE_END_PROTOCOL_ERROR, 0);
	fixture_destroy(&fixture);
	params.reach_ns = 0;

	params.stall_window = CSR_OFFSET;
	params.stall_ns = UINT64_MAX;
	if (!fixture_create(context, &fixture, &params, false))
		return;
	stream = (fe_stream_t){ .start_ns = 0, .route = FE_ROUTE_NATIVE_API };
	(void)fe_begin(fixture.funnel, &stream, &reply, &error);
	access = read_access(1000, 0, CSR_OFFSET);
	(void)fe_access(fixture.funnel, &access, &reply);
	check_ended(context, &fixture, &reply, 1000, FE_END_STOP,
	    FE_STOP_MACHINE_CONTRACT);
	fixture_destroy(&fixture);
}

/*
 * The native API's stream: no quantum and no bus timer. An access may come
 * at any distance, a stall may last any time, and a yield comes at any
 * stamp at or after the last reply, where it sets the last reply; one
 * before the last reply ends the run (design-frontend.md 6.5).
 */
static void
test_stream_without_quantum(test_context_t *context)
{
	uint64_t far_ns = (UINT64_C(1) << 40) + 1000000;
	fe_stub_params_t params;
	fe_stream_t stream = { .start_ns = 0, .route = FE_ROUTE_NATIVE_API };
	fe_reply_t reply;
	fixture_t fixture;
	fe_access_t access;
	cm2_error_t error;

	fe_stub_default_params(&params, 1);
	params.stall_window = CSR_OFFSET;
	params.stall_ns = 1000000;
	if (!fixture_create(context, &fixture, &params, false))
		return;
	(void)fe_begin(fixture.funnel, &stream, &reply, &error);
	access = read_access(UINT64_C(1) << 40, 0, CSR_OFFSET);
	TEST_CHECK(context, fe_access(fixture.funnel, &access, &reply) ==
	    CM2_OK && reply.status == FE_OK &&
	    reply.completion_ns == (UINT64_C(1) << 40) + 1000000,
	    "a far stamp and a long stall without quantum or timer: %s",
	    fe_status_name(reply.status));
	TEST_CHECK(context, fe_yield(fixture.funnel, far_ns, false, false,
	    &reply) == CM2_OK && reply.status == FE_OK &&
	    reply.completion_ns == far_ns && fe_last_reply(fixture.funnel) ==
	    far_ns, "a yield at the last reply: %s",
	    fe_status_name(reply.status));
	TEST_CHECK(context, fe_yield(fixture.funnel, far_ns + 12345, false,
	    false, &reply) == CM2_OK && reply.status == FE_OK &&
	    fe_last_reply(fixture.funnel) == far_ns + 12345,
	    "a yield after the last reply: %s", fe_status_name(reply.status));
	(void)fe_yield(fixture.funnel, far_ns + 12344, false, false, &reply);
	check_ended(context, &fixture, &reply, far_ns + 12344,
	    FE_END_PROTOCOL_ERROR, 0);
	fixture_destroy(&fixture);
}

static void
test_end_before_begin(test_context_t *context)
{
	fe_stream_t stream = standard_stream();
	fe_stub_params_t params;
	fixture_t fixture;
	fe_reply_t reply;
	cm2_error_t error;

	fe_stub_default_params(&params, 1);
	if (!fixture_create(context, &fixture, &params, false))
		return;
	fe_end(fixture.funnel, FE_END_INTERRUPTED, 0);
	TEST_CHECK_STATUS(context, fe_begin(fixture.funnel, &stream, &reply,
	    &error), CM2_OK, &error);
	check_ended(context, &fixture, &reply, START_NS, FE_END_INTERRUPTED,
	    0);
	TEST_CHECK(context, fe_begin(fixture.funnel, &stream, &reply,
	    &error) == CM2_ERR_INVALID, "a stream began twice");
	fixture_destroy(&fixture);

	/*
	 * A recording of a run that ended before its stream began holds
	 * nothing: there is no header to write, and END is never written
	 * without one.
	 */
	if (!fixture_create(context, &fixture, &params, true))
		return;
	fe_end(fixture.funnel, FE_END_INTERRUPTED, 0);
	(void)fe_begin(fixture.funnel, &stream, &reply, &error);
	fe_funnel_free(fixture.funnel);
	fixture.funnel = NULL;
	{
		struct stat status;

		TEST_CHECK(context, stat(fixture.record_path, &status) == 0 &&
		    status.st_size == 0, "the recording of a run that never "
		    "began holds %lld bytes", (long long)status.st_size);
	}
	fixture_destroy(&fixture);
}

/*
 * HELLO_REPLY's interrupt levels and credit are those at the stream's
 * start, so fe_begin() runs the machine there first: levels raised at
 * 500 ns show at a start of 1,000 ns, and a stop at 800 ns ends the run
 * before it begins, with END after the header and nothing else.
 */
static void
test_begin_runs_the_machine_to_the_start(test_context_t *context)
{
	fe_stream_t stream = standard_stream();
	fe_stub_params_t params;
	recording_t recording;
	fixture_t fixture;
	fe_reply_t initial;
	cm2_error_t error;

	fe_stub_default_params(&params, 2);
	params.irq_levels = 0x04;
	params.irq_at_ns = 500;
	if (!fixture_create(context, &fixture, &params, false))
		return;
	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, fe_begin(fixture.funnel, &stream, &initial,
	    &error), CM2_OK, &error);
	TEST_CHECK(context, initial.status == FE_OK &&
	    initial.irq_levels == 0x04 && fixture.stub.time_ns == START_NS,
	    "the initial levels 0x%02x were read with the machine at %llu ns",
	    initial.irq_levels, (unsigned long long)fixture.stub.time_ns);
	fixture_destroy(&fixture);

	fe_stub_default_params(&params, 2);
	params.stop_at_ns = 800;
	if (!fixture_create(context, &fixture, &params, true))
		return;
	TEST_CHECK(context, fe_begin(fixture.funnel, &stream, &initial,
	    &error) == CM2_OK, "fe_begin failed");
	check_ended(context, &fixture, &initial, START_NS, FE_END_STOP,
	    FE_STUB_STOP_CODE);
	if (read_recording(context, fixture.record_path, &recording))
		TEST_CHECK(context, recording.count == 1 &&
		    recording.records[0].type == FE_RECORD_END &&
		    recording.records[0].u.end.records == 0,
		    "a stop before the start: %zu records", recording.count);
	fixture_destroy(&fixture);
}

/*
 * A recording whose END cannot be written is reported as incomplete, and
 * the run keeps the end it had, with the reading end of the recording's
 * pipe gone: the front end's exit, which selects no image, and a lost
 * channel, which selects it although END is never written.
 */
static void
test_end_write_failure_is_reported(test_context_t *context)
{
	const struct {
		fe_end_t	why;
		uint64_t	selections;
	} cases[] = {
		{ FE_END_EXIT, 0 },
		{ FE_END_LOST, 1 },
	};
	fe_record_ident_t ident = test_ident();
	fe_stream_t stream = standard_stream();
	void (*saved_handler)(int);
	const fe_end_info_t *end;
	fe_stub_params_t params;
	fixture_t fixture;
	fe_reply_t reply;
	cm2_error_t error;
	int fds[2];

	fe_stub_default_params(&params, 2);
	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		const char *name = fe_end_name(cases[i].why);

		if (!fixture_create(context, &fixture, &params, false))
			return;
		if (!TEST_REQUIRE(context, pipe(fds) == 0, "pipe failed")) {
			fixture_destroy(&fixture);
			return;
		}
		saved_handler = signal(SIGPIPE, SIG_IGN);
		cm2_error_clear(&error);
		TEST_CHECK_STATUS(context, fe_record_start(fixture.funnel,
		    fds[1], &ident, &error), CM2_OK, &error);
		TEST_CHECK_STATUS(context, fe_begin(fixture.funnel, &stream,
		    &reply, &error), CM2_OK, &error);
		(void)close(fds[0]);
		fe_end(fixture.funnel, cases[i].why, START_NS);
		(void)signal(SIGPIPE, saved_handler);

		end = fe_ended(fixture.funnel);
		if (TEST_REQUIRE(context, end != NULL, "%s: the run did not "
		    "end", name)) {
			TEST_CHECK(context, end->why == cases[i].why,
			    "%s: the run ended %s", name,
			    fe_end_name(end->why));
			TEST_CHECK(context, end->recording.status ==
			    CM2_ERR_IO && strstr(end->recording.message,
			    "END") != NULL, "%s: the failed END is not "
			    "reported: status %d \"%s\"", name,
			    (int)end->recording.status,
			    end->recording.message);
		}
		TEST_CHECK(context, fixture.stub.image_selections ==
		    cases[i].selections, "%s: the image was selected %llu "
		    "times", name,
		    (unsigned long long)fixture.stub.image_selections);
		fixture_destroy(&fixture);
	}
}

/*
 * What the funnel had done when it recorded the selection of the
 * disconnected image: the end it had fixed, and the recording's size.
 */
typedef struct selection_seen {
	const fixture_t	*fixture;
	fe_end_info_t	 end;
	off_t		 recording_bytes;
	bool		 ended;
} selection_seen_t;

static void
note_selection(void *context)
{
	selection_seen_t *seen = context;
	const fe_end_info_t *end = fe_ended(seen->fixture->funnel);
	struct stat status;

	seen->ended = end != NULL;
	if (end != NULL)
		seen->end = *end;
	seen->recording_bytes = stat(seen->fixture->record_path,
	    &status) == 0 ? status.st_size : -1;
}

/*
 * End a begun run for why: a stop collecting the interrupt levels of a
 * read at START_NS + 100, which is how strict mode refuses a request,
 * or an end found outside the funnel at the stream's start.
 */
static void
end_run_for(fixture_t *fixture, fe_end_t why)
{
	fe_access_t access = read_access(START_NS + 100, 0, CSR_OFFSET);
	fe_reply_t reply;

	if (why == FE_END_STOP)
		(void)fe_access(fixture->funnel, &access, &reply);
	else
		fe_end(fixture->funnel, why, START_NS);
}

/*
 * The selection of the disconnected image (design-frontend.md 6.5,
 * "Ending a run"): on a full-system stream every end but the front end's
 * exit records it once, after the end is fixed and before END, and the
 * end keeps its reason, code and time; an exit, a user-mode or native
 * stream, and later attempts to end the run again record nothing more.
 */
static void
test_end_selects_the_image(test_context_t *context)
{
	const struct {
		fe_route_t	route;
		fe_end_t	why;
		bool		selects;
	} cases[] = {
		{ FE_ROUTE_FULL_SYSTEM, FE_END_STOP, true },
		{ FE_ROUTE_FULL_SYSTEM, FE_END_DETACHED, true },
		{ FE_ROUTE_FULL_SYSTEM, FE_END_LOST, true },
		{ FE_ROUTE_FULL_SYSTEM, FE_END_INTERRUPTED, true },
		{ FE_ROUTE_FULL_SYSTEM, FE_END_PROTOCOL_ERROR, true },
		{ FE_ROUTE_FULL_SYSTEM, FE_END_EXIT, false },
		{ FE_ROUTE_USER_MODE, FE_END_STOP, false },
		{ FE_ROUTE_USER_MODE, FE_END_LOST, false },
		{ FE_ROUTE_NATIVE_API, FE_END_STOP, false },
		{ FE_ROUTE_NATIVE_API, FE_END_LOST, false },
	};
	fe_stub_params_t params;
	selection_seen_t seen;
	recording_t recording;
	const fe_end_info_t *end;
	fe_stream_t stream;
	fixture_t fixture;
	fe_reply_t reply;
	cm2_error_t error;

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		const char *name = fe_end_name(cases[i].why);
		uint64_t end_ns = cases[i].why == FE_END_STOP ?
		    START_NS + 100 : START_NS;
		uint32_t stop_code = cases[i].why == FE_END_STOP ?
		    FE_STUB_STOP_CODE : 0;

		bzero(&seen, sizeof(seen));
		seen.fixture = &fixture;
		fe_stub_default_params(&params, 2);
		params.irq_stop_at_ns = START_NS + 100;
		params.on_image_selection = note_selection;
		params.hook_context = &seen;
		if (!fixture_create(context, &fixture, &params, true))
			return;
		stream = standard_stream();
		stream.route = cases[i].route;
		cm2_error_clear(&error);
		if (!TEST_REQUIRE_STATUS(context, fe_begin(fixture.funnel,
		    &stream, &reply, &error), CM2_OK, &error)) {
			fixture_destroy(&fixture);
			return;
		}
		end_run_for(&fixture, cases[i].why);
		/* Nothing that comes after the end selects the image again. */
		fe_end(fixture.funnel, FE_END_LOST, START_NS + 200);
		(void)fe_yield(fixture.funnel, START_NS + QUANTUM_NS, false,
		    false, &reply);

		end = fe_ended(fixture.funnel);
		if (!TEST_REQUIRE(context, end != NULL, "case %zu: the run "
		    "did not end", i)) {
			fixture_destroy(&fixture);
			continue;
		}
		TEST_CHECK(context, end->why == cases[i].why &&
		    end->stop_code == stop_code && end->time_ns == end_ns,
		    "case %zu: ended %s (0x%x) at %llu, expected %s (0x%x) at "
		    "%llu", i, fe_end_name(end->why), end->stop_code,
		    (unsigned long long)end->time_ns, name, stop_code,
		    (unsigned long long)end_ns);
		TEST_CHECK(context, fixture.stub.image_selections ==
		    (cases[i].selects ? 1u : 0u), "case %zu (%s): the image "
		    "was selected %llu times", i, name,
		    (unsigned long long)fixture.stub.image_selections);

		/*
		 * The end was fixed first and END written last: at the
		 * selection the recording held every record but END.
		 */
		if (fixture.stub.image_selections == 1 &&
		    TEST_REQUIRE(context, seen.ended, "case %zu: the image "
		    "was selected before the end was fixed", i)) {
			TEST_CHECK(context, seen.end.why == end->why &&
			    seen.end.stop_code == end->stop_code &&
			    seen.end.time_ns == end->time_ns,
			    "case %zu: the end changed after the selection", i);
			TEST_CHECK(context, seen.recording_bytes ==
			    (off_t)(FE_RECORD_HEADER_BYTES + end->records *
			    FE_RECORD_BYTES), "case %zu: the recording held "
			    "%lld bytes at the selection", i,
			    (long long)seen.recording_bytes);
		}
		if (read_recording(context, fixture.record_path, &recording))
			TEST_CHECK(context, !recording.truncated &&
			    recording.count == end->records + 1 &&
			    recording.records[recording.count - 1].type ==
			    FE_RECORD_END, "case %zu: %zu records, the last "
			    "not END", i, recording.count);
		fixture_destroy(&fixture);
	}
}

/*
 * A run that ends before its stream begins has no route and no front end
 * that reached the machine: it records no selection, whatever stream
 * fe_begin() then names.
 */
static void
test_end_before_begin_selects_nothing(test_context_t *context)
{
	fe_stream_t stream = standard_stream();
	fe_stub_params_t params;
	fixture_t fixture;
	fe_reply_t reply;
	cm2_error_t error;

	fe_stub_default_params(&params, 2);
	if (!fixture_create(context, &fixture, &params, false))
		return;
	fe_end(fixture.funnel, FE_END_LOST, 0);
	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, fe_begin(fixture.funnel, &stream, &reply,
	    &error), CM2_OK, &error);
	TEST_CHECK(context, reply.status == FE_DISCONNECT &&
	    fixture.stub.image_selections == 0, "a run ended before its "
	    "stream began selected the image %llu times",
	    (unsigned long long)fixture.stub.image_selections);
	fixture_destroy(&fixture);
}

/*
 * A port without the operation that records the image's selection is
 * refused, as a port missing any other operation is.
 */
static void
test_port_needs_the_selection_operation(test_context_t *context)
{
	fe_stub_params_t params;
	fe_funnel_t *funnel;
	fe_port_ops_t ops;
	cm2_error_t error;
	fe_stub_t stub;
	fe_port_t port;

	fe_stub_default_params(&params, 1);
	fe_stub_init(&stub, &params);
	fe_stub_port(&stub, &port);
	ops = *port.ops;
	ops.record_image_selection = NULL;
	port.ops = &ops;
	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, fe_funnel_create(&port, &funnel, &error),
	    CM2_ERR_INVALID, &error);
	TEST_CHECK(context, funnel == NULL, "a refused port made a funnel");
}

/* A stream's route is one of fe_route_t's, or the stream does not begin. */
static void
test_stream_route_is_checked(test_context_t *context)
{
	const int routes[] = { 0, FE_ROUTE_NATIVE_API + 1 };
	fe_stub_params_t params;
	fe_stream_t stream;
	fixture_t fixture;
	fe_reply_t reply;
	cm2_error_t error;

	fe_stub_default_params(&params, 2);
	for (size_t i = 0; i < CM2_NITEMS(routes); i++) {
		if (!fixture_create(context, &fixture, &params, false))
			return;
		stream = standard_stream();
		stream.route = (fe_route_t)routes[i];
		cm2_error_clear(&error);
		TEST_CHECK_STATUS(context, fe_begin(fixture.funnel, &stream,
		    &reply, &error), CM2_ERR_INVALID, &error);
		stream.route = FE_ROUTE_FULL_SYSTEM;
		TEST_CHECK_STATUS(context, fe_begin(fixture.funnel, &stream,
		    &reply, &error), CM2_OK, &error);
		fixture_destroy(&fixture);
	}
}

/* The recording header's route is the stream's. */
static void
test_header_route_is_the_stream_route(test_context_t *context)
{
	const fe_route_t routes[] = { FE_ROUTE_FULL_SYSTEM, FE_ROUTE_USER_MODE,
	    FE_ROUTE_NATIVE_API };
	fe_stub_params_t params;
	recording_t recording;
	fe_stream_t stream;
	fixture_t fixture;
	fe_reply_t reply;
	cm2_error_t error;

	fe_stub_default_params(&params, 2);
	for (size_t i = 0; i < CM2_NITEMS(routes); i++) {
		if (!fixture_create(context, &fixture, &params, true))
			return;
		stream = standard_stream();
		stream.route = routes[i];
		cm2_error_clear(&error);
		(void)fe_begin(fixture.funnel, &stream, &reply, &error);
		fe_end(fixture.funnel, FE_END_EXIT, START_NS);
		if (read_recording(context, fixture.record_path, &recording))
			TEST_CHECK(context, recording.header.stream.route ==
			    routes[i], "the header names route %d for a "
			    "stream of route %d",
			    (int)recording.header.stream.route,
			    (int)routes[i]);
		fixture_destroy(&fixture);
	}
}

/*
 * fe_begin() begins a stream at power-up, and the funnel, not the caller,
 * writes the header's starting snapshot digest from that: zero, even
 * under an identification whose EEPROM digest is all ones.
 */
static void
test_power_up_stream_names_no_snapshot(test_context_t *context)
{
	fe_stream_t stream = standard_stream();
	fe_record_ident_t ident;
	fe_stub_params_t params;
	recording_t recording;
	fe_funnel_t *funnel;
	char path[PATH_MAX];
	cm2_error_t error;
	fe_reply_t reply;
	fe_stub_t stub;
	fe_port_t port;
	int fd;

	ident = test_ident();
	memset(ident.febi_eeprom_sha256, 0xff,
	    sizeof(ident.febi_eeprom_sha256));

	fe_stub_default_params(&params, 2);
	fe_stub_init(&stub, &params);
	fe_stub_port(&stub, &port);
	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, fe_funnel_create(&port, &funnel,
	    &error), CM2_OK, &error))
		return;
	if (!test_write_temp_file(context, "", 0, path)) {
		fe_funnel_free(funnel);
		return;
	}
	fd = open(path, O_WRONLY | O_TRUNC);
	if (TEST_REQUIRE(context, fd >= 0, "cannot open the recording") &&
	    TEST_REQUIRE_STATUS(context, fe_record_start(funnel, fd, &ident,
	    &error), CM2_OK, &error)) {
		TEST_CHECK_STATUS(context, fe_begin(funnel, &stream, &reply,
		    &error), CM2_OK, &error);
		fe_end(funnel, FE_END_EXIT, START_NS);
	}
	fe_funnel_free(funnel);

	if (read_recording(context, path, &recording)) {
		TEST_CHECK(context, fe_record_header_from_power_up(
		    &recording.header),
		    "a power-up stream's header names a starting snapshot");
		TEST_CHECK(context, memcmp(&recording.header.ident, &ident,
		    sizeof(ident)) == 0,
		    "the header does not hold the identification");
	}
	(void)unlink(path);
}

/*
 * Offsets in the funnel's saved form (src/frontend/funnel.schema): the
 * stream's start, quantum and bus timeout, 8 bytes each; its
 * instruction time, 4 bytes; the posting flag; the last completion, the
 * last reply and the two times before the latest delivery point, 8 bytes
 * each; the credit.
 */
#define SAVED_INSTRUCTION	24
#define SAVED_POSTING		28
#define SAVED_LAST_COMPLETION	29
#define SAVED_CREDIT		61
#define SAVED_MAX		128

typedef struct saved {
	uint8_t	bytes[SAVED_MAX];
	size_t	length;
	bool	overflow;
} saved_t;

static void
saved_sink(void *self, const uint8_t *bytes, size_t length)
{
	saved_t *saved = self;

	if (length > sizeof(saved->bytes) - saved->length) {
		saved->overflow = true;
		return;
	}
	bcopy(bytes, saved->bytes + saved->length, length);
	saved->length += length;
}

/* The little-endian u32 at offset of a saved form. */
static uint32_t
saved_u32(const saved_t *saved, size_t offset)
{
	return ((uint32_t)saved->bytes[offset] |
	    (uint32_t)saved->bytes[offset + 1] << 8 |
	    (uint32_t)saved->bytes[offset + 2] << 16 |
	    (uint32_t)saved->bytes[offset + 3] << 24);
}

/* A fresh funnel over a stub granting four posted writes, not begun. */
static bool
fresh_funnel(test_context_t *context, fixture_t *fixture, bool record)
{
	fe_stub_params_t params;

	fe_stub_default_params(&params, 2);
	params.credit = 4;
	params.accept_posts = true;
	return (fixture_create(context, fixture, &params, record));
}

/*
 * A stream of route at a rest point a quantum after its start, with one
 * of its four credits used by a write posted at that time, saved into
 * *saved, with its state digest in *digest. The native API's stream has
 * no quantum rule, no bus timer and no instruction time.
 */
static bool
saved_funnel(test_context_t *context, fe_route_t route, saved_t *saved,
    uint64_t *digest)
{
	fe_stream_t stream = standard_stream();
	cm2_schema_writer_t writer = { saved_sink, saved };
	fe_access_t posted = write_access(START_NS + QUANTUM_NS, FIFO_OFFSET,
	    7, true);
	fixture_t fixture;
	fe_reply_t reply;
	cm2_error_t error;

	if (!fresh_funnel(context, &fixture, false))
		return (false);
	stream.route = route;
	if (route == FE_ROUTE_NATIVE_API) {
		stream.quantum_ns = 0;
		stream.bus_timeout_ns = 0;
		stream.instruction_ns = 0;
	}
	bzero(saved, sizeof(*saved));
	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, fe_begin(fixture.funnel, &stream,
	    &reply, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, fe_yield(fixture.funnel,
	    START_NS + QUANTUM_NS, false, false, &reply), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, fe_access(fixture.funnel, &posted,
	    &reply), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, fe_check_rest(fixture.funnel, route,
	    &error), CM2_OK, &error)) {
		fixture_destroy(&fixture);
		return (false);
	}
	fe_save(fixture.funnel, &writer);
	*digest = fe_state_digest(fixture.funnel);
	fixture_destroy(&fixture);
	if (!TEST_REQUIRE(context, !saved->overflow &&
	    saved->length == fe_saved_max_bytes() &&
	    saved->length >= SAVED_CREDIT + 2, "a saved form of %zu bytes, "
	    "longest %zu", saved->length, fe_saved_max_bytes()))
		return (false);

	/* The instruction time, a little-endian u32, at its offset. */
	return (TEST_REQUIRE(context, saved_u32(saved, SAVED_INSTRUCTION) ==
	    stream.instruction_ns, "the saved form holds instruction time %u "
	    "at offset %d, not %u", saved_u32(saved, SAVED_INSTRUCTION),
	    SAVED_INSTRUCTION, stream.instruction_ns));
}

/*
 * fe_check_rest() requires a begun stream of the route, not ended, at a
 * delivery point.
 */
static void
test_rest_point_is_checked(test_context_t *context)
{
	fe_stream_t stream = standard_stream();
	fe_access_t posted = write_access(START_NS + 10, FIFO_OFFSET, 7, true);
	fixture_t fixture;
	fe_reply_t reply;
	cm2_error_t error;

	if (!fresh_funnel(context, &fixture, false))
		return;
	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, fe_check_rest(fixture.funnel,
	    FE_ROUTE_FULL_SYSTEM, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK(context, strstr(error.message, "not begun") != NULL,
	    "not begun: \"%s\"", error.message);
	(void)fe_begin(fixture.funnel, &stream, &reply, &error);
	TEST_CHECK_STATUS(context, fe_check_rest(fixture.funnel,
	    FE_ROUTE_FULL_SYSTEM, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, fe_check_rest(fixture.funnel,
	    FE_ROUTE_NATIVE_API, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK(context, strstr(error.message, "route") != NULL,
	    "another route: \"%s\"", error.message);

	/*
	 * A write posted after the last reply completes at its stamp, which
	 * no reply delivers: the stream is between delivery points.
	 */
	TEST_CHECK_STATUS(context, fe_access(fixture.funnel, &posted, &reply),
	    CM2_OK, &error);
	TEST_CHECK_STATUS(context, fe_check_rest(fixture.funnel,
	    FE_ROUTE_FULL_SYSTEM, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK(context, strstr(error.message, "delivery point") != NULL,
	    "between delivery points: \"%s\"", error.message);

	fe_end(fixture.funnel, FE_END_EXIT, fe_last_completion(fixture.funnel));
	TEST_CHECK_STATUS(context, fe_check_rest(fixture.funnel,
	    FE_ROUTE_FULL_SYSTEM, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK(context, strstr(error.message, "ended") != NULL,
	    "ended: \"%s\"", error.message);
	fixture_destroy(&fixture);
}

/*
 * A saved form restores into a fresh funnel, for each route with
 * snapshots, to the same state digest, the stream's route the header's,
 * which the form does not hold. fe_begin() then refuses the funnel, and
 * fe_begin_restored() refuses it until fe_restore_finish() has recorded
 * the snapshot's digest; then begins it, once, and writes the
 * recording's header naming that snapshot and the restored stream.
 */
static void
test_restore_round_trip(test_context_t *context)
{
	const fe_route_t routes[] = { FE_ROUTE_FULL_SYSTEM,
	    FE_ROUTE_NATIVE_API };
	fe_stream_t restored, any = standard_stream();
	cm2_sha256_digest_t snapshot, held;
	recording_t recording;
	fixture_t fixture;
	fe_reply_t reply;
	cm2_error_t error;
	uint64_t digest;
	saved_t saved;

	for (size_t i = 0; i < sizeof(snapshot.bytes); i++)
		snapshot.bytes[i] = (uint8_t)(0xa0 + i);
	for (size_t r = 0; r < CM2_NITEMS(routes); r++) {
		if (!saved_funnel(context, routes[r], &saved, &digest) ||
		    !fresh_funnel(context, &fixture, true))
			return;
		cm2_error_clear(&error);
		TEST_CHECK(context, !fe_restored_stream(fixture.funnel,
		    &restored, &held), "a fresh funnel holds a restored "
		    "stream");
		TEST_CHECK_STATUS(context, fe_restore_state(fixture.funnel,
		    routes[r], saved.bytes, saved.length, &error), CM2_OK,
		    &error);
		TEST_CHECK(context, fe_state_digest(fixture.funnel) == digest,
		    "route %d: the restored state digest differs",
		    (int)routes[r]);
		TEST_CHECK(context, !fe_restored_stream(fixture.funnel,
		    &restored, &held), "an unfinished restore holds a "
		    "restored stream");
		TEST_CHECK_STATUS(context, fe_begin_restored(fixture.funnel,
		    &error), CM2_ERR_INVALID, &error);
		fe_restore_finish(fixture.funnel, &snapshot);
		if (TEST_REQUIRE(context, fe_restored_stream(fixture.funnel,
		    &restored, &held), "no restored stream"))
			TEST_CHECK(context, restored.route == routes[r] &&
			    restored.start_ns == START_NS && restored.posting &&
			    restored.quantum_ns == (routes[r] ==
			    FE_ROUTE_NATIVE_API ? 0 : QUANTUM_NS) &&
			    restored.instruction_ns == (routes[r] ==
			    FE_ROUTE_NATIVE_API ? 0 : INSTRUCTION_NS) &&
			    bcmp(&held, &snapshot, sizeof(held)) == 0,
			    "the restored stream is not the saved one");
		TEST_CHECK(context, fe_last_completion(fixture.funnel) ==
		    START_NS + QUANTUM_NS && fe_credit(fixture.funnel) == 3,
		    "restored at %llu ns with credit %u",
		    (unsigned long long)fe_last_completion(fixture.funnel),
		    fe_credit(fixture.funnel));
		TEST_CHECK_STATUS(context, fe_begin(fixture.funnel, &any,
		    &reply, &error), CM2_ERR_INVALID, &error);
		TEST_CHECK_STATUS(context, fe_begin_restored(fixture.funnel,
		    &error), CM2_OK, &error);
		TEST_CHECK(context, !fe_restored_stream(fixture.funnel,
		    &restored, &held), "a begun funnel holds a restored "
		    "stream");
		TEST_CHECK_STATUS(context, fe_begin_restored(fixture.funnel,
		    &error), CM2_ERR_INVALID, &error);
		TEST_CHECK_STATUS(context, fe_check_rest(fixture.funnel,
		    routes[r], &error), CM2_OK, &error);
		fe_end(fixture.funnel, FE_END_EXIT,
		    fe_last_completion(fixture.funnel));
		if (read_recording(context, fixture.record_path, &recording))
			TEST_CHECK(context, memcmp(
			    recording.header.start_snapshot, snapshot.bytes,
			    sizeof(snapshot.bytes)) == 0 &&
			    recording.header.stream.route == routes[r] &&
			    recording.header.stream.start_ns == START_NS,
			    "the recording's header does not name the "
			    "snapshot and the restored stream");
		fixture_destroy(&fixture);
	}
}

/*
 * Restore length bytes of a form into a fresh funnel and require a
 * refusal whose message holds needle, leaving the funnel unfilled.
 */
static void
restore_refused(test_context_t *context, const char *what,
    const saved_t *saved, size_t length, const char *needle)
{
	cm2_sha256_digest_t held;
	fe_stream_t restored;
	fixture_t fixture;
	cm2_error_t error;
	cm2_status_t status;

	if (!fresh_funnel(context, &fixture, false))
		return;
	cm2_error_clear(&error);
	status = fe_restore_state(fixture.funnel, FE_ROUTE_FULL_SYSTEM,
	    saved->bytes, length, &error);
	TEST_CHECK(context, status == CM2_ERR_INVALID &&
	    strstr(error.message, needle) != NULL, "%s: status %d, \"%s\", "
	    "wanted INVALID with \"%s\"", what, (int)status, error.message,
	    needle);
	TEST_CHECK(context, !fe_restored_stream(fixture.funnel, &restored,
	    &held), "%s: a refusal left a restored stream", what);
	fixture_destroy(&fixture);
}

/*
 * fe_restore_state() refuses a begun funnel, a second restore, and the
 * forms no rest point saves: a credit with posting off, a last
 * completion after the last reply, a time before the one the funnel's
 * order puts first, a cut or a lengthened form. A refusal leaves the
 * funnel unfilled, so a valid form still restores into it.
 */
static void
test_restore_refusals(test_context_t *context)
{
	fe_stream_t stream = standard_stream();
	fixture_t fixture;
	fe_reply_t reply;
	cm2_error_t error;
	uint64_t digest;
	saved_t saved, edited;

	if (!saved_funnel(context, FE_ROUTE_FULL_SYSTEM, &saved, &digest))
		return;
	cm2_error_clear(&error);

	if (fresh_funnel(context, &fixture, false)) {
		(void)fe_begin(fixture.funnel, &stream, &reply, &error);
		TEST_CHECK_STATUS(context, fe_restore_state(fixture.funnel,
		    FE_ROUTE_FULL_SYSTEM, saved.bytes, saved.length, &error),
		    CM2_ERR_INVALID, &error);
		fixture_destroy(&fixture);
	}
	if (fresh_funnel(context, &fixture, false)) {
		edited = saved;
		edited.bytes[SAVED_POSTING] = 0;
		TEST_CHECK_STATUS(context, fe_restore_state(fixture.funnel,
		    FE_ROUTE_FULL_SYSTEM, edited.bytes, edited.length, &error),
		    CM2_ERR_INVALID, &error);
		TEST_CHECK_STATUS(context, fe_restore_state(fixture.funnel,
		    FE_ROUTE_FULL_SYSTEM, saved.bytes, saved.length, &error),
		    CM2_OK, &error);
		TEST_CHECK_STATUS(context, fe_restore_state(fixture.funnel,
		    FE_ROUTE_FULL_SYSTEM, saved.bytes, saved.length, &error),
		    CM2_ERR_INVALID, &error);
		TEST_CHECK(context, fe_state_digest(fixture.funnel) == digest,
		    "a second restore changed the funnel");
		fixture_destroy(&fixture);
	}

	edited = saved;
	edited.bytes[SAVED_POSTING] = 0;
	restore_refused(context, "a credit with posting off", &edited,
	    edited.length, "posting");
	edited = saved;
	edited.bytes[SAVED_LAST_COMPLETION] ^= 0x01;
	restore_refused(context, "a last completion after the last reply",
	    &edited, edited.length, "rest point");
	edited = saved;
	bzero(edited.bytes + SAVED_LAST_COMPLETION, 8);
	restore_refused(context, "a last completion before the start",
	    &edited, edited.length, "before");
	restore_refused(context, "a cut form", &saved, saved.length - 1, "");
	edited = saved;
	edited.bytes[edited.length] = 0;
	restore_refused(context, "a lengthened form", &edited,
	    edited.length + 1, "");
}

/*
 * fe_begin_restored() refuses a funnel no restore filled. A recording's
 * header it cannot write fails with CM2_ERR_IO, closes the recording and
 * leaves the stream not begun, so it begins again, unrecorded.
 */
static void
test_begin_restored_failures(test_context_t *context)
{
	fe_record_ident_t ident = test_ident();
	cm2_sha256_digest_t snapshot = { { 0 } }, held;
	fe_stream_t restored;
	fixture_t fixture;
	cm2_error_t error;
	uint64_t digest;
	saved_t saved;
	int fd;

	if (!saved_funnel(context, FE_ROUTE_FULL_SYSTEM, &saved, &digest) ||
	    !fresh_funnel(context, &fixture, false))
		return;
	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, fe_begin_restored(fixture.funnel, &error),
	    CM2_ERR_INVALID, &error);
	if (!test_write_temp_file(context, "", 0, fixture.record_path)) {
		fixture_destroy(&fixture);
		return;
	}
	/* Opened read-only, so the header's write fails. */
	fd = open(fixture.record_path, O_RDONLY);
	if (TEST_REQUIRE(context, fd >= 0, "cannot open the recording") &&
	    TEST_REQUIRE_STATUS(context, fe_record_start(fixture.funnel, fd,
	    &ident, &error), CM2_OK, &error) &&
	    TEST_REQUIRE_STATUS(context, fe_restore_state(fixture.funnel,
	    FE_ROUTE_FULL_SYSTEM, saved.bytes, saved.length, &error), CM2_OK,
	    &error)) {
		fe_restore_finish(fixture.funnel, &snapshot);
		TEST_CHECK_STATUS(context, fe_begin_restored(fixture.funnel,
		    &error), CM2_ERR_IO, &error);
		TEST_CHECK(context, fe_restored_stream(fixture.funnel,
		    &restored, &held), "a failed header began the stream");
		TEST_CHECK_STATUS(context, fe_begin_restored(fixture.funnel,
		    &error), CM2_OK, &error);
	}
	fixture_destroy(&fixture);
}

static const test_case_t cases[] = {
	TEST_CASE(test_rest_point_is_checked),
	TEST_CASE(test_restore_round_trip),
	TEST_CASE(test_restore_refusals),
	TEST_CASE(test_begin_restored_failures),
	TEST_CASE(test_power_up_stream_names_no_snapshot),
	TEST_CASE(test_end_selects_the_image),
	TEST_CASE(test_end_before_begin_selects_nothing),
	TEST_CASE(test_port_needs_the_selection_operation),
	TEST_CASE(test_stream_route_is_checked),
	TEST_CASE(test_header_route_is_the_stream_route),
	TEST_CASE(test_begin_runs_the_machine_to_the_start),
	TEST_CASE(test_end_write_failure_is_reported),
	TEST_CASE(test_stamp_at_last_completion_is_accepted),
	TEST_CASE(test_stamp_before_last_completion_ends_run),
	TEST_CASE(test_quantum_bound),
	TEST_CASE(test_yield_time),
	TEST_CASE(test_stall_beyond_bus_timer_times_out_at_deadline),
	TEST_CASE(test_levels_are_those_at_completion),
	TEST_CASE(test_levels_stop_carries_the_reply_stamp),
	TEST_CASE(test_credit_failure_carries_the_reply_stamp),
	TEST_CASE(test_acknowledge_and_reset),
	TEST_CASE(test_posted_write_within_credit),
	TEST_CASE(test_posted_write_breaches),
	TEST_CASE(test_posted_write_that_would_stall_stops),
	TEST_CASE(test_pause_needs_pausable),
	TEST_CASE(test_end_is_written_once),
	TEST_CASE(test_posted_writes_after_end_use_credit),
	TEST_CASE(test_trace_allowance_admits_the_header_first),
	TEST_CASE(test_trace_allowance_stops_the_run),
	TEST_CASE(test_recording_write_failure_stops),
	TEST_CASE(test_invalid_access_is_a_breach),
	TEST_CASE(test_machine_contract_is_checked),
	TEST_CASE(test_time_range),
	TEST_CASE(test_stream_without_quantum),
	TEST_CASE(test_end_before_begin),
};

int
main(void)
{
	return (test_main("frontend_funnel", cases, CM2_NITEMS(cases)));
}

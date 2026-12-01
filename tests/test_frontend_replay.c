/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Recording and replay tests. A scripted run on the stub machine is
 * recorded, then replayed into a fresh stub built with the same script:
 * replay must reproduce every reply and END. Changing any one field of any
 * one REPLY must make replay name that record and that field; truncation,
 * trailing bytes, another configuration, cost model or initial EEPROM, a
 * starting snapshot and another format version are each reported as such;
 * a run that stopped replays to the same stop; the posted writes of a
 * recording replay as synchronous ones with posting off; and a recording
 * made from a restored funnel replays into one restored from the same
 * saved form, every other starting point refused. The front end's
 * instruction time is data the header carries: runs that differ only in
 * it record the same records and replay alike. A short golden
 * recording pins the format byte for byte, and every rule of the header
 * has a malformed header that breaks it alone.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/budget.h>
#include <cm2/error.h>

#include "frontend/frontend.h"
#include "frontend/le.h"
#include "frontend/port.h"
#include "frontend/recording.h"
#include "support/fe_stub.h"
#include "harness.h"

#define START_NS	1000
#define QUANTUM_NS	10000
#define TIMEOUT_NS	2000
#define INSTRUCTION_NS	64		/* a sample front-end rate */
#define CSR_OFFSET	0x0000u
#define FIFO_OFFSET	0x4000u
#define VECTOR_OFFSET	0x0400u
#define MAX_BYTES	8192
#define COST_MODEL	7

/* A recording held in memory. */
typedef struct recording_bytes {
	uint8_t		bytes[MAX_BYTES];
	size_t		length;
} recording_bytes_t;

/*
 * The configuration every recording here names: the canonical text of
 * tests/data/cm2-8k.conf, written out, and the SHA-256 of that text.
 */
#define CONFIG_LINE_MODEL	"model cm-2\n"
#define CONFIG_LINE_CLOCK	"clock-hz 7000000\n"
#define CONFIG_LINES_REST \
	"processors 8192\n" \
	"sequencers 1\n" \
	"memory-bits 65536\n" \
	"chip beta\n" \
	"sprint version-1\n" \
	"fpu none\n" \
	"io none\n" \
	"microcontroller rev-4\n" \
	"nexus rev-3\n" \
	"febi sun-vme-rev-2\n" \
	"febi-units 1\n" \
	"febi-vme-base 8388608\n" \
	"febi-vme-am 61\n"
#define CONFIG_TEXT	CONFIG_LINE_MODEL CONFIG_LINE_CLOCK CONFIG_LINES_REST
static const char config_text[] = CONFIG_TEXT;
static const uint8_t config_hash[32] = {
	0x41, 0x41, 0x8a, 0x88, 0x7c, 0x4a, 0x56, 0xdf,
	0xfd, 0x29, 0x5b, 0x24, 0x0c, 0xcc, 0x4c, 0x84,
	0x5d, 0x8a, 0x72, 0xe8, 0x79, 0x1a, 0xc4, 0x6d,
	0x57, 0xa1, 0x8e, 0x3b, 0x84, 0xac, 0xd7, 0x4a,
};
#define CONFIG_HASH_HEX \
	"41418a887c4a56dffd295b240ccc4c845d8a72e8791ac46d57a18e3b84acd74a"

/*
 * The budget limits test_ident() names: 4 GiB of host memory, a million
 * microcycles and no trace limit, so each limit's place in the header
 * shows in the golden recording.
 */
static cm2_budget_limits_t
test_limits(void)
{
	cm2_budget_limits_t limits;

	limits.limit[CM2_RESOURCE_HOST_MEMORY] = UINT64_C(1) << 32;
	limits.limit[CM2_RESOURCE_MICROCYCLES] = 1000000;
	limits.limit[CM2_RESOURCE_TRACE_BYTES] = CM2_BUDGET_UNLIMITED;
	return (limits);
}

static fe_record_ident_t
test_ident(void)
{
	fe_record_ident_t ident;

	bzero(&ident, sizeof(ident));
	bcopy(config_hash, ident.config_sha256, sizeof(ident.config_sha256));
	bcopy(config_text, ident.config_text, sizeof(config_text));
	memset(ident.febi_eeprom_sha256, 0xee,
	    sizeof(ident.febi_eeprom_sha256));
	ident.cost_model_version = COST_MODEL;
	ident.felink_major = 1;
	ident.felink_minor = 1;
	memcpy(ident.version, "QEMU 11.1.2 test", 16);
	ident.run.limits = test_limits();
	return (ident);
}

static fe_replay_options_t
test_options(void)
{
	fe_replay_options_t options;

	bzero(&options, sizeof(options));
	bcopy(config_hash, options.config_sha256,
	    sizeof(options.config_sha256));
	memset(options.febi_eeprom_sha256, 0xee,
	    sizeof(options.febi_eeprom_sha256));
	options.cost_model_version = COST_MODEL;
	options.run.limits = test_limits();
	return (options);
}

/*
 * The machine every run and replay uses: two units, a CSR that stalls
 * 300 ns, interrupt level 3 from 1,500 ns with vector 0x83, a credit of
 * two accepted posted writes.
 */
static void
script_params(fe_stub_params_t *params)
{
	fe_stub_default_params(params, 2);
	params->stall_window = CSR_OFFSET;
	params->stall_ns = 300;
	params->irq_levels = 0x04;
	params->irq_at_ns = 1500;
	params->vector = 0x83;
	params->credit = 2;
	params->accept_posts = true;
}

static fe_funnel_t *
make_funnel(test_context_t *context, fe_stub_t *stub,
    const fe_stub_params_t *params)
{
	fe_funnel_t *funnel;
	cm2_error_t error;
	fe_port_t port;

	fe_stub_init(stub, params);
	fe_stub_port(stub, &port);
	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, fe_funnel_create(&port, &funnel,
	    &error), CM2_OK, &error))
		return (NULL);
	return (funnel);
}

/*
 * Recordings go through pipes, not files: they are at most MAX_BYTES,
 * which a pipe holds without a reader, and a pipe costs no file system
 * work.
 */
static bool
read_recording_pipe(test_context_t *context, int fd,
    recording_bytes_t *recording)
{
	ssize_t got;

	recording->length = 0;
	do {
		got = read(fd, recording->bytes + recording->length,
		    sizeof(recording->bytes) - recording->length);
		if (got > 0)
			recording->length += (size_t)got;
	} while (got > 0 && recording->length < sizeof(recording->bytes));
	return (TEST_REQUIRE(context, got == 0 && recording->length > 0,
	    "recording of %zu bytes", recording->length));
}

/* The calls a recorded run makes after fe_begin(). */
typedef void	script_t(fe_funnel_t *funnel);

/*
 * Every kind of input: a reset, reads that stall and cross the
 * interrupt's time, a write, two posted writes, an acknowledge, a yield
 * with a pause request it cannot honor and one it can, and the front
 * end's exit.
 */
static void
full_script(fe_funnel_t *funnel)
{
	fe_reply_t reply;
	uint64_t t;

	t = START_NS;
	(void)fe_access(funnel, &(fe_access_t){ .stamp_ns = t,
	    .kind = FE_RESET }, &reply);
	(void)fe_access(funnel, &(fe_access_t){ .stamp_ns = t + 100,
	    .kind = FE_READ, .width = 4, .offset = CSR_OFFSET }, &reply);
	t = reply.completion_ns;
	(void)fe_access(funnel, &(fe_access_t){ .stamp_ns = t + 50,
	    .kind = FE_WRITE, .width = 2, .unit = 1, .offset = VECTOR_OFFSET,
	    .data = 0x83 }, &reply);
	t = reply.completion_ns;
	(void)fe_access(funnel, &(fe_access_t){ .stamp_ns = t + 10,
	    .kind = FE_WRITE, .width = 4, .offset = FIFO_OFFSET,
	    .data = 0x11111111, .posted = true }, &reply);
	(void)fe_access(funnel, &(fe_access_t){ .stamp_ns = t + 20,
	    .kind = FE_WRITE, .width = 4, .unit = 1, .offset = FIFO_OFFSET,
	    .data = 0x22222222, .posted = true }, &reply);
	(void)fe_access(funnel, &(fe_access_t){ .stamp_ns = t + 30,
	    .kind = FE_READ, .width = 1, .unit = 1, .offset = VECTOR_OFFSET + 1 },
	    &reply);
	(void)fe_access(funnel, &(fe_access_t){ .stamp_ns = t + 60,
	    .kind = FE_IACK, .width = 1, .level = 3 }, &reply);
	t = fe_last_reply(funnel) + QUANTUM_NS;
	(void)fe_yield(funnel, t, false, true, &reply);
	(void)fe_yield(funnel, t + QUANTUM_NS, true, true, &reply);
	fe_end(funnel, FE_END_EXIT, t + QUANTUM_NS + 5);
}

static fe_stream_t
script_stream(bool posting)
{
	return ((fe_stream_t){ .start_ns = START_NS, .quantum_ns = QUANTUM_NS,
	    .bus_timeout_ns = TIMEOUT_NS, .instruction_ns = INSTRUCTION_NS,
	    .route = FE_ROUTE_FULL_SYSTEM, .posting = posting });
}

/*
 * Record script in stream on the machine params describes. The
 * machine's state at the end goes to *final, unless final is NULL.
 */
static bool
record_stream(test_context_t *context, const fe_stub_params_t *params,
    const fe_stream_t *stream, script_t *script,
    recording_bytes_t *recording, fe_stub_t *final)
{
	fe_record_ident_t ident = test_ident();
	fe_funnel_t *funnel;
	fe_reply_t reply;
	cm2_error_t error;
	fe_stub_t stub;
	bool complete;
	int fds[2];

	funnel = make_funnel(context, &stub, params);
	if (funnel == NULL)
		return (false);
	if (!TEST_REQUIRE(context, pipe(fds) == 0, "pipe failed")) {
		fe_funnel_free(funnel);
		return (false);
	}
	cm2_error_clear(&error);
	(void)fe_record_start(funnel, fds[1], &ident, &error);
	(void)fe_begin(funnel, stream, &reply, &error);
	script(funnel);
	fe_funnel_free(funnel);		/* closes fds[1] */
	if (final != NULL)
		*final = stub;

	complete = read_recording_pipe(context, fds[0], recording);
	(void)close(fds[0]);
	return (complete);
}

/* Record script in the script's stream, with posting on. */
static bool
record_with(test_context_t *context, const fe_stub_params_t *params,
    script_t *script, recording_bytes_t *recording, fe_stub_t *final)
{
	const fe_stream_t stream = script_stream(true);

	return (record_stream(context, params, &stream, script, recording,
	    final));
}

/* The full script on the machine params describes. */
static bool
record_run(test_context_t *context, const fe_stub_params_t *params,
    recording_bytes_t *recording)
{
	return (record_with(context, params, full_script, recording, NULL));
}

/* The script on the script's machine, which stops at stop_at_ns. */
static bool
record_script(test_context_t *context, uint64_t stop_at_ns,
    recording_bytes_t *recording)
{
	fe_stub_params_t params;

	script_params(&params);
	params.stop_at_ns = stop_at_ns;
	return (record_run(context, &params, recording));
}

/*
 * Replay bytes into a fresh stub with the machine params describes, and
 * leave the machine's state at the end in *final.
 */
static cm2_status_t
replay_into(test_context_t *context, const recording_bytes_t *recording,
    const fe_stub_params_t *params, const fe_replay_options_t *options,
    fe_divergence_t *divergence, fe_stub_t *final)
{
	fe_funnel_t *funnel;
	cm2_status_t status;
	fe_stub_t stub;
	int fds[2];

	bzero(final, sizeof(*final));
	if (!TEST_REQUIRE(context, pipe(fds) == 0, "pipe failed"))
		return (CM2_ERR_INTERNAL);
	if (!TEST_REQUIRE(context, write(fds[1], recording->bytes,
	    recording->length) == (ssize_t)recording->length,
	    "cannot fill the pipe")) {
		(void)close(fds[0]);
		(void)close(fds[1]);
		return (CM2_ERR_INTERNAL);
	}
	(void)close(fds[1]);
	funnel = make_funnel(context, &stub, params);
	if (funnel == NULL) {
		(void)close(fds[0]);
		return (CM2_ERR_INTERNAL);
	}
	status = fe_replay(funnel, fds[0], options, divergence);
	(void)close(fds[0]);
	fe_funnel_free(funnel);
	*final = stub;
	return (status);
}

static cm2_status_t
replay_bytes(test_context_t *context, const recording_bytes_t *recording,
    const fe_stub_params_t *params, const fe_replay_options_t *options,
    fe_divergence_t *divergence)
{
	fe_stub_t final;

	return (replay_into(context, recording, params, options, divergence,
	    &final));
}

/* The machine state a write leaves: every register word and FIFO count. */
static bool
same_machine_state(const fe_stub_t *a, const fe_stub_t *b)
{
	return (memcmp(a->words, b->words, sizeof(a->words)) == 0 &&
	    a->fifo_writes == b->fifo_writes && a->resets == b->resets);
}

/*
 * A recording made by hand: the test's identification, stream and
 * records, so a case can hold what no run of the funnel writes.
 */
static void
build_recording(recording_bytes_t *recording, const fe_stream_t *stream,
    const fe_record_t *records, size_t count)
{
	fe_record_header_t header = { .ident = test_ident(),
	    .stream = *stream };

	fe_record_header_encode(&header, recording->bytes);
	recording->length = FE_RECORD_HEADER_BYTES;
	for (size_t i = 0; i < count; i++) {
		fe_record_encode(&records[i], recording->bytes +
		    recording->length);
		recording->length += FE_RECORD_BYTES;
	}
}

static fe_record_t
access_record(fe_access_t access)
{
	return ((fe_record_t){ .type = FE_RECORD_ACCESS, .u.access = access });
}

static fe_record_t
reply_record(fe_reply_t reply)
{
	return ((fe_record_t){ .type = FE_RECORD_REPLY, .u.reply = reply });
}

static fe_record_t
end_record(fe_end_t why, uint64_t time_ns, uint64_t records)
{
	return ((fe_record_t){ .type = FE_RECORD_END, .u.end = { .why = why,
	    .time_ns = time_ns, .records = records } });
}

/* The script machine's reset at the start and its reply. */
static fe_record_t
start_reset(void)
{
	return (access_record((fe_access_t){ .stamp_ns = START_NS,
	    .kind = FE_RESET }));
}

static fe_record_t
start_reset_reply(bool posting)
{
	return (reply_record((fe_reply_t){ .completion_ns = START_NS,
	    .status = FE_OK, .credit = posting ? 2 : 0 }));
}

static size_t
record_count(const recording_bytes_t *recording)
{
	return ((recording->length - FE_RECORD_HEADER_BYTES) / FE_RECORD_BYTES);
}

static uint8_t *
record_at(recording_bytes_t *recording, size_t index)
{
	return (recording->bytes + FE_RECORD_HEADER_BYTES +
	    index * FE_RECORD_BYTES);
}

static void
test_replay_reproduces_the_run(test_context_t *context)
{
	fe_replay_options_t options = test_options();
	recording_bytes_t recording;
	fe_record_header_t header;
	fe_divergence_t divergence;
	fe_stub_params_t params;
	cm2_error_t error;

	if (!record_script(context, UINT64_MAX, &recording))
		return;
	script_params(&params);
	TEST_CHECK(context, replay_bytes(context, &recording, &params,
	    &options, &divergence) == CM2_OK, "replay: %s",
	    divergence.error.message);

	/* The header holds the whole stream and the felink version. */
	cm2_error_clear(&error);
	if (TEST_REQUIRE_STATUS(context, fe_record_header_decode(
	    recording.bytes, &header, NULL, &error), CM2_OK, &error)) {
		TEST_CHECK(context, header.stream.start_ns == START_NS &&
		    header.stream.quantum_ns == QUANTUM_NS &&
		    header.stream.bus_timeout_ns == TIMEOUT_NS &&
		    header.stream.instruction_ns == INSTRUCTION_NS &&
		    header.stream.posting && header.ident.felink_major == 1 &&
		    header.ident.felink_minor == 1 &&
		    strcmp(header.ident.config_text, config_text) == 0 &&
		    header.stream.route == FE_ROUTE_FULL_SYSTEM,
		    "the header does not hold the stream");
	}
	/* 7 synchronous accesses and yields with replies, 2 posted, END. */
	TEST_CHECK(context, record_count(&recording) == 2 * 7 + 2 + 1,
	    "%zu records", record_count(&recording));
}

/*
 * The instruction time is data: runs of the same script whose streams
 * differ only in it, at 0, 16 and 64 ns, record the same records, each
 * header keeps its own instruction time, and each replays, leaving the
 * machine as the run did.
 */
static void
test_instruction_time_is_data(test_context_t *context)
{
	static const uint32_t instruction_times_ns[] = { 0, 16, 64 };
	fe_replay_options_t options = test_options();
	recording_bytes_t first, recording;
	fe_stub_t recorded, replayed;
	fe_divergence_t divergence;
	fe_record_header_t header;
	fe_stub_params_t params;
	fe_stream_t stream;
	cm2_error_t error;

	script_params(&params);
	for (size_t i = 0; i < CM2_NITEMS(instruction_times_ns); i++) {
		uint32_t instruction_ns = instruction_times_ns[i];
		recording_bytes_t *made = i == 0 ? &first : &recording;

		stream = script_stream(true);
		stream.instruction_ns = instruction_ns;
		if (!record_stream(context, &params, &stream, full_script,
		    made, &recorded))
			return;

		cm2_error_clear(&error);
		if (TEST_REQUIRE_STATUS(context, fe_record_header_decode(
		    made->bytes, &header, NULL, &error), CM2_OK, &error))
			TEST_CHECK(context, header.stream.instruction_ns ==
			    instruction_ns, "the header of a run at %" PRIu32
			    " ns holds %" PRIu32 " ns", instruction_ns,
			    header.stream.instruction_ns);
		TEST_CHECK(context, made->length == first.length &&
		    memcmp(made->bytes + FE_RECORD_HEADER_BYTES,
		    first.bytes + FE_RECORD_HEADER_BYTES,
		    made->length - FE_RECORD_HEADER_BYTES) == 0,
		    "the run at %" PRIu32 " ns records other records than the "
		    "run at %" PRIu32 " ns", instruction_ns,
		    instruction_times_ns[0]);
		TEST_CHECK(context, replay_into(context, made, &params,
		    &options, &divergence, &replayed) == CM2_OK &&
		    same_machine_state(&recorded, &replayed),
		    "the run at %" PRIu32 " ns does not replay to its machine "
		    "state: %s", instruction_ns, divergence.error.message);
	}
}

/* Each field of each REPLY, changed alone, is reported where it is. */
static void
test_every_reply_field_is_compared(test_context_t *context)
{
	const struct {
		const char	*field;
		size_t		 offset;
		uint32_t	 change;	/* XORed into the field */
	} fields[] = {
		{ "completion_ns", 16, 1 },
		{ "status", 2, 1 },		/* OK and BERR swap */
		{ "data", 8, 1 },
		{ "irq_levels", 3, 1 },
		{ "credit", 12, 1 },
		{ "pause", 1, 1 },
	};
	fe_replay_options_t options = test_options();
	recording_bytes_t original, changed;
	fe_divergence_t divergence;
	fe_stub_params_t params;
	unsigned int replies;
	uint8_t *record;

	if (!record_script(context, UINT64_MAX, &original))
		return;
	script_params(&params);
	replies = 0;
	for (size_t index = 0; index < record_count(&original); index++) {
		if (record_at(&original, index)[0] != FE_RECORD_REPLY)
			continue;
		replies++;
		for (size_t f = 0; f < CM2_NITEMS(fields); f++) {
			changed = original;
			record = record_at(&changed, index) + fields[f].offset;
			if (fields[f].offset >= 8)
				le32_put(record, le32_get(record) ^
				    fields[f].change);
			else
				record[0] ^= (uint8_t)fields[f].change;

			(void)replay_bytes(context, &changed, &params,
			    &options, &divergence);
			TEST_CHECK(context, divergence.failure ==
			    FE_REPLAY_DIVERGED && divergence.record == index &&
			    divergence.field != NULL &&
			    strcmp(divergence.field, fields[f].field) == 0,
			    "record %zu, %s changed: %s", index,
			    fields[f].field, divergence.error.message);
		}
	}
	TEST_CHECK(context, replies == 7, "%u replies", replies);
}

static void
test_truncation_is_reported(test_context_t *context)
{
	fe_replay_options_t options = test_options();
	recording_bytes_t recording, cut;
	fe_divergence_t divergence;
	fe_stub_params_t params;
	size_t whole;

	if (!record_script(context, UINT64_MAX, &recording))
		return;
	script_params(&params);
	whole = record_count(&recording);

	/* Without END, and with half a record after the last whole one. */
	for (size_t lost = FE_RECORD_BYTES; lost >= FE_RECORD_BYTES / 2;
	    lost -= FE_RECORD_BYTES / 2) {
		cut = recording;
		cut.length -= lost;
		TEST_CHECK(context, replay_bytes(context, &cut, &params,
		    &options, &divergence) == CM2_ERR_INVALID &&
		    divergence.failure == FE_REPLAY_TRUNCATED &&
		    divergence.record == whole - 1,
		    "%zu bytes lost: %s", lost, divergence.error.message);
	}

	/* Inside the header. */
	cut = recording;
	cut.length = FE_RECORD_HEADER_BYTES - 1;
	TEST_CHECK(context, replay_bytes(context, &cut, &params, &options,
	    &divergence) == CM2_ERR_INVALID &&
	    divergence.failure == FE_REPLAY_TRUNCATED,
	    "a cut header: %s", divergence.error.message);

	/* Bytes after END. */
	cut = recording;
	cut.bytes[cut.length++] = 0;
	TEST_CHECK(context, replay_bytes(context, &cut, &params, &options,
	    &divergence) == CM2_ERR_INVALID &&
	    divergence.failure == FE_REPLAY_INVALID,
	    "trailing bytes: %s", divergence.error.message);
}

/* The golden recording's run: a bus reset at the start, then the exit. */
static void
golden_script(fe_funnel_t *funnel)
{
	fe_reply_t reply;

	(void)fe_access(funnel, &(fe_access_t){ .stamp_ns = START_NS,
	    .kind = FE_RESET }, &reply);
	fe_end(funnel, FE_END_EXIT, START_NS);
}

/*
 * The golden recording, written out from the layout of the header and
 * the records, not from the writer: test_ident()'s identification and
 * the script's stream (start 1,000 ns, quantum 10,000 ns, bus timeout
 * 2,000 ns, instruction time 64 ns, full system, posting on), then the
 * reset, its reply (no level requested yet, a credit of 2) and END (EXIT
 * after 2 records).
 * The header's fields up to its configuration text are golden_fields;
 * the text, config_text, follows at 224, NUL-padded to the header's
 * end, and golden_records follow the header.
 */
#define GOLDEN_BYTES	(FE_RECORD_HEADER_BYTES + 3 * FE_RECORD_BYTES)

static const uint8_t golden_fields[FE_RECORD_CONFIG_TEXT_OFFSET] = {
	/* 0: magic, format version 3, header size 1,248 */
	'C', 'M', '2', 'F', 'R', 'E', 'C', 0x00,
	0x03, 0x00, 0x00, 0x00, 0xe0, 0x04, 0x00, 0x00,
	/* 16: configuration hash */
	0x41, 0x41, 0x8a, 0x88, 0x7c, 0x4a, 0x56, 0xdf,
	0xfd, 0x29, 0x5b, 0x24, 0x0c, 0xcc, 0x4c, 0x84,
	0x5d, 0x8a, 0x72, 0xe8, 0x79, 0x1a, 0xc4, 0x6d,
	0x57, 0xa1, 0x8e, 0x3b, 0x84, 0xac, 0xd7, 0x4a,
	/* 48: cost model 7, route 1, posting 1, felink 1.1, not strict,
	 * reserved, instruction time 64 ns */
	0x07, 0x00, 0x00, 0x00, 0x01, 0x01, 0x01, 0x00,
	0x01, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00,
	/* 64: start 1,000 ns, quantum 10,000 ns, bus timeout 2,000 ns */
	0xe8, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x10, 0x27, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0xd0, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	/* 88: front-end version string, NUL-padded to 48 bytes */
	'Q', 'E', 'M', 'U', ' ', '1', '1', '.',
	'1', '.', '2', ' ', 't', 'e', 's', 't',
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	/* 136: initial FEBI EEPROM digest */
	0xee, 0xee, 0xee, 0xee, 0xee, 0xee, 0xee, 0xee,
	0xee, 0xee, 0xee, 0xee, 0xee, 0xee, 0xee, 0xee,
	0xee, 0xee, 0xee, 0xee, 0xee, 0xee, 0xee, 0xee,
	0xee, 0xee, 0xee, 0xee, 0xee, 0xee, 0xee, 0xee,
	/* 168: starting snapshot digest, zero from power-up */
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	/* 200: limits: 2^32 bytes, 1,000,000 microcycles, no trace limit */
	0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
	0x40, 0x42, 0x0f, 0x00, 0x00, 0x00, 0x00, 0x00,
	0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
};

static const uint8_t golden_records[3 * FE_RECORD_BYTES] = {
	/* 1,248: ACCESS, a RESET stamped 1,000 ns */
	0x01, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0xe8, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	/* 1,280: REPLY, OK at 1,000 ns with a credit of 2 */
	0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00,
	0xe8, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	/* 1,312: END, EXIT with stop code 0, after 2 records, at 1,000 ns */
	0x04, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0xe8, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

/* Assemble the golden recording from its three parts. */
static void
golden_recording(recording_bytes_t *recording)
{
	bzero(recording->bytes, GOLDEN_BYTES);
	bcopy(golden_fields, recording->bytes, sizeof(golden_fields));
	bcopy(config_text, recording->bytes + FE_RECORD_CONFIG_TEXT_OFFSET,
	    strlen(config_text));
	bcopy(golden_records, recording->bytes + FE_RECORD_HEADER_BYTES,
	    sizeof(golden_records));
	recording->length = GOLDEN_BYTES;
}

/*
 * The recorder writes the golden recording byte for byte, its header
 * decodes to the identification and stream it was written from, and it
 * replays.
 */
static void
test_golden_recording(test_context_t *context)
{
	const fe_record_ident_t ident = test_ident();
	const fe_stream_t stream = script_stream(true);
	fe_replay_options_t options = test_options();
	recording_bytes_t recording, golden;
	fe_divergence_t divergence;
	fe_record_header_t header;
	fe_stub_params_t params;
	cm2_error_t error;

	golden_recording(&golden);
	script_params(&params);
	if (!record_stream(context, &params, &stream, golden_script,
	    &recording, NULL))
		return;
	TEST_CHECK(context, recording.length == golden.length,
	    "the recording has %zu bytes, not %zu", recording.length,
	    golden.length);
	for (size_t i = 0; i < recording.length && i < golden.length; i++) {
		if (!TEST_REQUIRE(context, recording.bytes[i] ==
		    golden.bytes[i], "byte %zu is 0x%02x, not 0x%02x", i,
		    recording.bytes[i], golden.bytes[i]))
			break;
	}

	cm2_error_clear(&error);
	if (TEST_REQUIRE_STATUS(context, fe_record_header_decode(
	    golden.bytes, &header, NULL, &error), CM2_OK, &error))
		TEST_CHECK(context, memcmp(&header.ident, &ident,
		    sizeof(ident)) == 0 && fe_streams_equal(&header.stream,
		    &stream) && fe_record_header_from_power_up(&header),
		    "the golden header decodes to another identification, "
		    "stream or starting snapshot");

	TEST_CHECK(context, replay_bytes(context, &golden, &params,
	    &options, &divergence) == CM2_OK, "the golden recording does not "
	    "replay: %s", divergence.error.message);
}

/*
 * The header's fields take every value their rule allows: digests of any
 * bytes, the longest felink version, posting off, the strict switch on
 * and an instruction time of 2^32 - 1 ns decode to what was encoded.
 */
static void
test_header_round_trip(test_context_t *context)
{
	fe_record_header_t written, read;
	uint8_t bytes[FE_RECORD_HEADER_BYTES];
	cm2_error_t error;

	bzero(&written, sizeof(written));
	written.ident = test_ident();
	written.ident.cost_model_version = UINT32_MAX;
	written.ident.felink_major = UINT16_MAX;
	written.ident.felink_minor = UINT16_MAX;
	written.ident.run.limits.limit[CM2_RESOURCE_HOST_MEMORY] = 0;
	written.ident.run.limits.limit[CM2_RESOURCE_MICROCYCLES] =
	    UINT64_MAX - 1;
	written.ident.run.limits.limit[CM2_RESOURCE_TRACE_BYTES] = 1;
	written.ident.run.strict = true;
	for (size_t i = 0; i < sizeof(written.ident.febi_eeprom_sha256); i++) {
		written.ident.febi_eeprom_sha256[i] = (uint8_t)(0x80 + i);
		written.start_snapshot[i] = (uint8_t)(0xff - i);
	}
	written.stream = (fe_stream_t){ .start_ns = FE_TIME_MAX,
	    .quantum_ns = 0, .bus_timeout_ns = FE_TIME_MAX,
	    .instruction_ns = UINT32_MAX, .route = FE_ROUTE_NATIVE_API,
	    .posting = false };

	fe_record_header_encode(&written, bytes);
	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, fe_record_header_decode(bytes, &read,
	    NULL, &error), CM2_OK, &error))
		return;
	TEST_CHECK(context, memcmp(&read.ident, &written.ident,
	    sizeof(read.ident)) == 0, "the identification differs");
	TEST_CHECK(context, fe_streams_equal(&read.stream, &written.stream),
	    "the stream differs");
	TEST_CHECK(context, memcmp(read.start_snapshot, written.start_snapshot,
	    sizeof(read.start_snapshot)) == 0 &&
	    !fe_record_header_from_power_up(&read),
	    "the starting snapshot differs");
}

/* changed, which differs from base in member alone, is named by it. */
static void
check_stream_difference(test_context_t *context, const fe_stream_t *base,
    const fe_stream_t *changed, const char *member)
{
	const char *differing = fe_stream_difference(base, changed);

	TEST_CHECK(context, differing != NULL && strcmp(differing, member) == 0 &&
	    !fe_streams_equal(changed, base), "a stream changed in its %s: "
	    "difference %s", member, differing != NULL ? differing : "none");
}

/*
 * Two streams differ exactly where a member differs, and the difference
 * names that member: a stream changed in one member alone is unequal
 * to the base and named by its field, so a member the header's encoding
 * missed would compare equal here and fail. Streams equal member by
 * member are equal whatever their padding bytes hold.
 */
static void
test_stream_difference_names_each_field(test_context_t *context)
{
	fe_stream_t base = script_stream(true), changed, padded;

	changed = base;
	changed.start_ns++;
	check_stream_difference(context, &base, &changed, "start");
	changed = base;
	changed.quantum_ns++;
	check_stream_difference(context, &base, &changed, "quantum");
	changed = base;
	changed.bus_timeout_ns++;
	check_stream_difference(context, &base, &changed, "bus timeout");
	changed = base;
	changed.instruction_ns++;
	check_stream_difference(context, &base, &changed, "instruction time");
	changed = base;
	changed.route = FE_ROUTE_USER_MODE;
	check_stream_difference(context, &base, &changed, "route");
	changed = base;
	changed.posting = false;
	check_stream_difference(context, &base, &changed, "posting switch");

	memset(&padded, 0xa5, sizeof(padded));
	padded.start_ns = base.start_ns;
	padded.quantum_ns = base.quantum_ns;
	padded.bus_timeout_ns = base.bus_timeout_ns;
	padded.instruction_ns = base.instruction_ns;
	padded.route = base.route;
	padded.posting = base.posting;
	TEST_CHECK(context, fe_stream_difference(&base, &padded) == NULL &&
	    fe_streams_equal(&padded, &base), "streams equal member by member "
	    "differ in their padding");
}

/*
 * A recording that says it is of the old format version 1: the magic,
 * version 1 and that format's header size, 256, with zero fields, then
 * END, an exit at the start: 288 bytes, shorter than a version-3 header.
 * Replay reads the version before anything else, so it names the
 * version and never calls the recording truncated.
 */
static void
version_1_recording(recording_bytes_t *recording)
{
	const fe_record_t end = { .type = FE_RECORD_END, .u.end = {
	    .why = FE_END_EXIT, .time_ns = START_NS } };

	bzero(recording->bytes, sizeof(recording->bytes));
	bcopy(golden_fields, recording->bytes, 8);	/* the magic */
	le32_put(recording->bytes + 8, 1);
	le32_put(recording->bytes + 12, 256);
	fe_record_encode(&end, recording->bytes + 256);
	recording->length = 256 + FE_RECORD_BYTES;
}

/*
 * Decode the golden header with text in place of its configuration text
 * (cut to the field, NUL-padded) and, when rehash is set, the text's
 * own hash in place of the configuration hash; the status, and the
 * diagnostic in *error.
 */
static cm2_status_t
decode_with_text(const char *text, bool rehash, cm2_error_t *error)
{
	recording_bytes_t golden;
	fe_record_header_t header;
	cm2_sha256_digest_t digest;
	size_t length;

	golden_recording(&golden);
	length = strnlen(text, CM2_CONFIG_TEXT_MAX);
	bzero(golden.bytes + FE_RECORD_CONFIG_TEXT_OFFSET,
	    CM2_CONFIG_TEXT_MAX);
	bcopy(text, golden.bytes + FE_RECORD_CONFIG_TEXT_OFFSET, length);
	if (rehash) {
		cm2_sha256(text, length, cm2_fastpath_set_default(), &digest);
		bcopy(digest.bytes, golden.bytes + 16, sizeof(digest.bytes));
	}
	cm2_error_clear(error);
	return (fe_record_header_decode(golden.bytes, &header, NULL, error));
}

/*
 * Each rule of the header, broken alone in the golden header: the status
 * and the diagnostic that name it. A version other than 3 is
 * CM2_ERR_UNSUPPORTED, so replay refuses it rather than calling it
 * malformed; every other break is CM2_ERR_INVALID.
 */
static void
test_header_refusals(test_context_t *context)
{
	static const struct {
		const char	*description;
		size_t		 offset;
		uint8_t		 value;		/* stored at offset */
		cm2_status_t	 status;
		const char	*message;
	} refusals[] = {
		{ "magic", 0, 'X', CM2_ERR_INVALID,
		    "not a cm2 recording: wrong magic" },
		{ "magic's NUL", 7, ' ', CM2_ERR_INVALID,
		    "not a cm2 recording: wrong magic" },
		{ "format version 1", 8, 1, CM2_ERR_UNSUPPORTED,
		    "recording format version 1 is not the version 3 this cm2 "
		    "reads; record the run again" },
		{ "format version 4", 8, 4, CM2_ERR_UNSUPPORTED,
		    "recording format version 4 is not the version 3" },
		{ "format version 3 + 2^24", 11, 1, CM2_ERR_UNSUPPORTED,
		    "recording format version 16777219 is not" },
		{ "header size 1,024", 12, 0x00, CM2_ERR_INVALID,
		    "recording header: size 1024 is not 1248" },
		{ "header size 1,248 + 2^24", 15, 0x01, CM2_ERR_INVALID,
		    "recording header: size 16778464 is not 1248" },
		{ "a configuration hash of other bytes", 16, 0x77,
		    CM2_ERR_INVALID, "recording header: the configuration "
		    "hash is not the SHA-256 of the configuration text" },
		{ "route 0", 52, 0, CM2_ERR_INVALID,
		    "recording header: stream: route 0 is not 1, 2 or 3" },
		{ "route 4", 52, 4, CM2_ERR_INVALID,
		    "recording header: stream: route 4 is not 1, 2 or 3" },
		{ "posting 2", 53, 2, CM2_ERR_INVALID,
		    "recording header: posting 2 is not 0 or 1" },
		{ "felink minor without a major", 54, 0, CM2_ERR_INVALID,
		    "recording header: felink minor 1 without a major" },
		{ "start above 2^63 - 1", 71, 0x80, CM2_ERR_INVALID,
		    "recording header: stream: a time is above 2^63 - 1 ns" },
		{ "quantum above 2^63 - 1", 79, 0x80, CM2_ERR_INVALID,
		    "recording header: stream: a time is above 2^63 - 1 ns" },
		{ "bus timeout above 2^63 - 1", 87, 0x80, CM2_ERR_INVALID,
		    "recording header: stream: a time is above 2^63 - 1 ns" },
		{ "a control byte in the version string", 92, 0x09,
		    CM2_ERR_INVALID, "recording header: front-end version is "
		    "not printable ASCII padded with NUL bytes" },
		{ "a byte after the version string's NUL", 128, 'x',
		    CM2_ERR_INVALID, "recording header: front-end version is "
		    "not printable ASCII padded with NUL bytes" },
		{ "a version byte above 0x7e", 88, 0x7f, CM2_ERR_INVALID,
		    "recording header: front-end version is not printable" },
		{ "an empty configuration text", 224, 0x00, CM2_ERR_INVALID,
		    "recording header: the configuration text is empty" },
		{ "a byte after the configuration text's NUL", 1247, 'x',
		    CM2_ERR_INVALID, "recording header: a nonzero byte follows "
		    "the configuration text's NUL" },
		{ "a configuration text that does not parse", 224, 'M',
		    CM2_ERR_INVALID, "recording header: the configuration text "
		    "does not parse: " },
	};
	static const struct {
		const char	*description;
		const char	*text;
		const char	*message;
	} texts[] = {
		{ "a comment", "# a comment\n" CONFIG_TEXT,
		    "is not canonical" },
		{ "a trailing blank line", CONFIG_TEXT "\n",
		    "is not canonical" },
		{ "a blank before a line feed",
		    "model cm-2 \n" CONFIG_LINE_CLOCK CONFIG_LINES_REST,
		    "is not canonical" },
		{ "two lines swapped", CONFIG_LINE_CLOCK CONFIG_LINE_MODEL
		    CONFIG_LINES_REST, "is not canonical" },
		{ "a key missing", CONFIG_LINE_CLOCK CONFIG_LINES_REST,
		    "does not parse" },
	};
	char text[CM2_CONFIG_TEXT_MAX + 1];
	recording_bytes_t old, golden;
	fe_record_header_t header;
	cm2_error_t error;
	cm2_status_t status;

	for (size_t i = 0; i < CM2_NITEMS(refusals); i++) {
		golden_recording(&golden);
		golden.bytes[refusals[i].offset] = refusals[i].value;
		cm2_error_clear(&error);
		status = fe_record_header_decode(golden.bytes, &header, NULL,
		    &error);
		TEST_CHECK(context, status == refusals[i].status &&
		    strstr(error.message, refusals[i].message) != NULL,
		    "%s: %s, \"%s\"", refusals[i].description,
		    cm2_status_name(status), error.message);
	}

	/*
	 * Texts that mean the configuration but are not its canonical
	 * bytes, each with its own hash, so only the rendering refuses
	 * them; and a text that is not a whole configuration.
	 */
	for (size_t i = 0; i < CM2_NITEMS(texts); i++) {
		status = decode_with_text(texts[i].text, true, &error);
		TEST_CHECK(context, status == CM2_ERR_INVALID &&
		    strstr(error.message, texts[i].message) != NULL,
		    "%s: %s, \"%s\"", texts[i].description,
		    cm2_status_name(status), error.message);
	}

	/* A text of 1,024 bytes fills the field and leaves no NUL. */
	memset(text, 'x', CM2_CONFIG_TEXT_MAX);
	text[CM2_CONFIG_TEXT_MAX] = '\0';
	status = decode_with_text(text, false, &error);
	TEST_CHECK(context, status == CM2_ERR_INVALID &&
	    strstr(error.message, "the configuration text fills its "
	    "1024-byte field, leaving no NUL") != NULL,
	    "a text that fills the field: %s, \"%s\"",
	    cm2_status_name(status), error.message);

	/* The canonical text itself, through the same path, is accepted. */
	TEST_CHECK_STATUS(context, decode_with_text(config_text, true,
	    &error), CM2_OK, &error);

	/*
	 * A version-1 header, whose size word is 256: the version is
	 * checked first, so it is refused as another version, never as a
	 * malformed header.
	 */
	version_1_recording(&old);
	cm2_error_clear(&error);
	status = fe_record_header_decode(old.bytes, &header, NULL, &error);
	TEST_CHECK(context, status == CM2_ERR_UNSUPPORTED &&
	    strstr(error.message, "recording format version 1 is not the "
	    "version 3 this cm2 reads; record the run again") != NULL,
	    "a version-1 header: %s, \"%s\"", cm2_status_name(status),
	    error.message);

	/*
	 * A version-2 header: the layout of this version but for the
	 * instruction time, whose bytes 60 to 63 that version kept zero. It
	 * is refused by its version, never read as a stream whose front end
	 * counted no instructions.
	 */
	golden_recording(&golden);
	golden.bytes[8] = 2;
	bzero(golden.bytes + 60, 4);
	cm2_error_clear(&error);
	status = fe_record_header_decode(golden.bytes, &header, NULL, &error);
	TEST_CHECK(context, status == CM2_ERR_UNSUPPORTED &&
	    strstr(error.message, "recording format version 2 is not the "
	    "version 3 this cm2 reads; record the run again") != NULL,
	    "a version-2 header: %s, \"%s\"", cm2_status_name(status),
	    error.message);

	/* A cost model is a version: 0 is none. */
	golden_recording(&golden);
	bzero(golden.bytes + 48, 4);
	cm2_error_clear(&error);
	status = fe_record_header_decode(golden.bytes, &header, NULL, &error);
	TEST_CHECK(context, status == CM2_ERR_INVALID &&
	    strstr(error.message, "cost model 0 is no version") != NULL,
	    "cost model 0: %s, \"%s\"", cm2_status_name(status), error.message);

	/* The strict switch is 0 or 1. */
	golden_recording(&golden);
	golden.bytes[58] = 0x02;
	cm2_error_clear(&error);
	status = fe_record_header_decode(golden.bytes, &header, NULL, &error);
	TEST_CHECK(context, status == CM2_ERR_INVALID &&
	    strstr(error.message, "strict 2 is not 0 or 1") != NULL,
	    "strict 2: %s, \"%s\"", cm2_status_name(status), error.message);

	/* The one reserved byte, set alone. */
	golden_recording(&golden);
	golden.bytes[59] = 0x01;
	cm2_error_clear(&error);
	status = fe_record_header_decode(golden.bytes, &header, NULL, &error);
	TEST_CHECK(context, status == CM2_ERR_INVALID &&
	    strstr(error.message, "reserved byte 59 is not zero") != NULL,
	    "reserved byte 59: %s, \"%s\"", cm2_status_name(status),
	    error.message);
}

/*
 * Replay recording, which options must refuse with expected in the
 * message, on a funnel and stub the test keeps: the refusal comes before
 * any of the machine's work (no operation, no time, no trace allowance
 * drawn), and the stream never began, so fe_begin() then succeeds.
 */
static void
check_refused_untouched(test_context_t *context, const char *description,
    const recording_bytes_t *recording, const fe_replay_options_t *options,
    const char *expected)
{
	const fe_stream_t stream = script_stream(true);
	fe_divergence_t divergence;
	fe_stub_params_t params;
	fe_funnel_t *funnel;
	cm2_status_t status;
	cm2_error_t error;
	fe_reply_t reply;
	fe_stub_t stub;
	int fds[2];

	script_params(&params);
	funnel = make_funnel(context, &stub, &params);
	if (funnel == NULL)
		return;
	if (!TEST_REQUIRE(context, pipe(fds) == 0, "pipe failed")) {
		fe_funnel_free(funnel);
		return;
	}
	if (!TEST_REQUIRE(context, write(fds[1], recording->bytes,
	    recording->length) == (ssize_t)recording->length,
	    "cannot fill the pipe")) {
		(void)close(fds[0]);
		(void)close(fds[1]);
		fe_funnel_free(funnel);
		return;
	}
	(void)close(fds[1]);
	status = fe_replay(funnel, fds[0], options, &divergence);
	(void)close(fds[0]);

	TEST_CHECK(context, status == CM2_ERR_MISMATCH &&
	    divergence.failure == FE_REPLAY_REFUSED &&
	    strstr(divergence.error.message, expected) != NULL,
	    "%s: %s, \"%s\"", description, cm2_status_name(status),
	    divergence.error.message);
	TEST_CHECK(context, fe_ended(funnel) == NULL && stub.operations == 0 &&
	    stub.time_ns == 0 && stub.trace_used == 0,
	    "%s: the refused replay reached the machine", description);
	cm2_error_clear(&error);
	TEST_CHECK(context, fe_begin(funnel, &stream, &reply, &error) ==
	    CM2_OK && reply.status == FE_OK,
	    "%s: the refused replay began the stream: %s", description,
	    error.message);
	fe_funnel_free(funnel);
}

static void
test_other_machine_is_refused(test_context_t *context)
{
	fe_replay_options_t options;
	recording_bytes_t recording, changed;
	fe_divergence_t divergence;
	fe_stub_params_t params;

	if (!record_script(context, UINT64_MAX, &recording))
		return;
	script_params(&params);

	/* The configuration hash: both values named, recorded first. */
	options = test_options();
	options.config_sha256[0] ^= 1;
	check_refused_untouched(context, "another configuration", &recording,
	    &options, "configuration hash " CONFIG_HASH_HEX ", but this "
	    "machine's is "
	    "40418a887c4a56dffd295b240ccc4c845d8a72e8791ac46d57a18e3b84acd74a");

	options = test_options();
	options.cost_model_version = COST_MODEL + 1;
	check_refused_untouched(context, "another cost model", &recording,
	    &options, "cost model 7, not 8");

	/* The initial EEPROM digest: both values named, recorded first. */
	options = test_options();
	options.febi_eeprom_sha256[31] = 0x01;
	check_refused_untouched(context, "another EEPROM", &recording,
	    &options, "initial FEBI EEPROM sha256 "
	    "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee,"
	    " but this machine's is "
	    "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee01");

	/* A recording from a snapshot, which a power-up replay refuses. */
	options = test_options();
	changed = recording;
	changed.bytes[168] = 0x5a;
	check_refused_untouched(context, "a starting snapshot", &changed,
	    &options, "starts from snapshot "
	    "5a00000000000000000000000000000000000000000000000000000000000000,"
	    " but no restore filled the funnel");

	/* A whole recording of the old format version 1. */
	version_1_recording(&changed);
	check_refused_untouched(context, "format version 1", &changed,
	    &options, "version 1 is not the version 3 this cm2 reads; record "
	    "the run again");

	/*
	 * Other budget limits, the recording's or the machine's: both
	 * named, recorded first. Every value is a limit, so a changed one
	 * decodes and only the comparison refuses it.
	 */
	options = test_options();
	options.run.limits.limit[CM2_RESOURCE_MICROCYCLES] = 999999;
	check_refused_untouched(context, "another microcycle limit",
	    &recording, &options, "a microcycle limit of 1000000, but this "
	    "machine's is 999999");
	options = test_options();
	changed = recording;
	changed.bytes[216] = 0xfe;	/* the trace limit's low byte */
	check_refused_untouched(context, "another trace limit", &changed,
	    &options, "a trace byte limit of 18446744073709551614, but this "
	    "machine's is 18446744073709551615");

	/* The strict switch, the recording's or the machine's. */
	options = test_options();
	changed = recording;
	changed.bytes[58] = 1;
	check_refused_untouched(context, "a strict recording", &changed,
	    &options, "the strict switch on, but this machine's is off");
	options.run.strict = true;
	check_refused_untouched(context, "a strict machine", &recording,
	    &options, "the strict switch off, but this machine's is on");

	options = test_options();
	changed = recording;
	changed.bytes[59] = 1;		/* reserved */
	TEST_CHECK(context, replay_bytes(context, &changed, &params,
	    &options, &divergence) == CM2_ERR_INVALID &&
	    divergence.failure == FE_REPLAY_INVALID &&
	    strstr(divergence.error.message, "reserved byte 59")
	    != NULL, "a bad header byte: %s", divergence.error.message);

	/* The start (offset 64), quantum and bus timeout above 2^63 - 1. */
	for (size_t field = 64; field <= 80; field += 8) {
		changed = recording;
		changed.bytes[field + 7] |= 0x80;
		TEST_CHECK(context, replay_bytes(context, &changed, &params,
		    &options, &divergence) == CM2_ERR_INVALID &&
		    divergence.failure == FE_REPLAY_INVALID,
		    "header time at offset %zu above 2^63 - 1: %s", field,
		    divergence.error.message);
	}

	/* A record time above 2^63 - 1: the first access's stamp. */
	changed = recording;
	changed.bytes[FE_RECORD_HEADER_BYTES + 16 + 7] |= 0x80;
	TEST_CHECK(context, replay_bytes(context, &changed, &params,
	    &options, &divergence) == CM2_ERR_INVALID &&
	    divergence.failure == FE_REPLAY_INVALID && divergence.record == 0,
	    "record time above 2^63 - 1: %s", divergence.error.message);
}

/* A run that stopped replays to the same stop, and only where it stops. */
static void
test_stop_replays(test_context_t *context)
{
	fe_replay_options_t options = test_options();
	recording_bytes_t recording;
	fe_divergence_t divergence;
	fe_stub_params_t params;
	size_t count;

	if (!record_script(context, 1500, &recording))
		return;
	count = record_count(&recording);
	TEST_CHECK(context, record_at(&recording, count - 1)[0] ==
	    FE_RECORD_END && record_at(&recording, count - 1)[1] ==
	    FE_END_STOP && record_at(&recording, count - 2)[0] ==
	    FE_RECORD_ACCESS, "the stop is not ACCESS then END STOP");

	script_params(&params);
	params.stop_at_ns = 1500;
	TEST_CHECK(context, replay_bytes(context, &recording, &params,
	    &options, &divergence) == CM2_OK, "replay of a stop: %s",
	    divergence.error.message);

	/* A machine that does not stop there goes on where the run stopped. */
	params.stop_at_ns = UINT64_MAX;
	TEST_CHECK(context, replay_bytes(context, &recording, &params,
	    &options, &divergence) == CM2_ERR_MISMATCH &&
	    divergence.failure == FE_REPLAY_DIVERGED &&
	    divergence.record == count - 1 &&
	    strcmp(divergence.field, "run") == 0,
	    "a machine that does not stop: %s", divergence.error.message);

	/* One that stops earlier stops where the recording goes on. */
	params.stop_at_ns = 1200;
	TEST_CHECK(context, replay_bytes(context, &recording, &params,
	    &options, &divergence) == CM2_ERR_MISMATCH &&
	    divergence.failure == FE_REPLAY_DIVERGED,
	    "a machine that stops earlier: %s", divergence.error.message);
}

/*
 * A run that exhausts its trace allowance stops at the request that
 * exhausted it, and replays to the same stop: the request is recorded
 * before END, so replay makes it too. Every allowance from the header
 * and the two records kept ahead up puts the stop at another record, and
 * the recording never outgrows the allowance. (A smaller allowance leaves
 * the recording empty: test_frontend_funnel covers it.) The synchronous
 * transform stops at the same point: the write that stands in for a
 * posted one draws what the posted write drew.
 */
static void
test_trace_allowance_stop_replays(test_context_t *context)
{
	fe_replay_options_t options = test_options();
	recording_bytes_t recording;
	fe_divergence_t divergence;
	fe_stub_params_t params;
	const uint8_t *end;
	size_t count;

	for (uint64_t records = 2; records <= 20; records++) {
		script_params(&params);
		params.trace_allowance = FE_RECORD_HEADER_BYTES +
		    records * FE_RECORD_BYTES;
		if (!record_run(context, &params, &recording))
			return;
		count = record_count(&recording);
		end = record_at(&recording, count - 1);
		TEST_CHECK(context, recording.length <= params.trace_allowance,
		    "allowance %llu: a recording of %zu bytes",
		    (unsigned long long)params.trace_allowance,
		    recording.length);
		TEST_CHECK(context, end[0] == FE_RECORD_END &&
		    (end[1] == FE_END_EXIT || (end[1] == FE_END_STOP &&
		    le32_get(end + 4) == FE_STOP_TRACE_ALLOWANCE)),
		    "allowance %llu: the run ends in neither EXIT nor the "
		    "allowance's stop",
		    (unsigned long long)params.trace_allowance);
		for (int synchronous = 0; synchronous < 2; synchronous++) {
			options.synchronous = synchronous == 1;
			TEST_CHECK(context, replay_bytes(context, &recording,
			    &params, &options, &divergence) == CM2_OK,
			    "allowance %llu, %s replay: %s",
			    (unsigned long long)params.trace_allowance,
			    synchronous ? "synchronous" : "plain",
			    divergence.error.message);
		}
	}
}

/*
 * The END of a stop is the funnel's own and is compared whole. The END of
 * an end found outside the funnel (here the front end's exit) is applied
 * from the record, so its reason and time are inputs, but its count of
 * records is still the funnel's.
 */
static void
test_end_is_compared(test_context_t *context)
{
	fe_replay_options_t options = test_options();
	recording_bytes_t recording;
	fe_divergence_t divergence;
	fe_stub_params_t params;
	uint8_t *end;

	if (!record_script(context, 1500, &recording))
		return;
	script_params(&params);
	params.stop_at_ns = 1500;
	end = record_at(&recording, record_count(&recording) - 1);
	le64_put(end + 16, le64_get(end + 16) + 1);
	TEST_CHECK(context, replay_bytes(context, &recording, &params,
	    &options, &divergence) == CM2_ERR_MISMATCH &&
	    divergence.field != NULL &&
	    strcmp(divergence.field, "end_time_ns") == 0,
	    "END's time changed: %s", divergence.error.message);
	le32_put(end + 4, le32_get(end + 4) ^ 1);
	le64_put(end + 16, le64_get(end + 16) - 1);
	TEST_CHECK(context, replay_bytes(context, &recording, &params,
	    &options, &divergence) == CM2_ERR_MISMATCH &&
	    divergence.field != NULL &&
	    strcmp(divergence.field, "stop_code") == 0,
	    "END's stop code changed: %s", divergence.error.message);

	/*
	 * END's count is the number of records before it, whichever way the
	 * recording is replayed.
	 */
	if (!record_script(context, UINT64_MAX, &recording))
		return;
	params.stop_at_ns = UINT64_MAX;
	end = record_at(&recording, record_count(&recording) - 1);
	le64_put(end + 8, le64_get(end + 8) + 1);
	for (int synchronous = 0; synchronous < 2; synchronous++) {
		options.synchronous = synchronous == 1;
		TEST_CHECK(context, replay_bytes(context, &recording, &params,
		    &options, &divergence) == CM2_ERR_INVALID &&
		    divergence.failure == FE_REPLAY_INVALID &&
		    divergence.record == record_count(&recording) - 1,
		    "END's count changed, %s replay: %s", synchronous ?
		    "synchronous" : "plain", divergence.error.message);
	}
}

/*
 * A request that breaks the contract is never recorded (its run ends
 * with END and nothing of its own), so replay refuses one as invalid,
 * in either mode: a read before the stream's start, answered by a
 * DISCONNECT and an END at its stamp that counts no records.
 */
static void
test_recorded_breach_is_invalid(test_context_t *context)
{
	const fe_stream_t stream = script_stream(true);
	const fe_record_t records[] = {
		access_record((fe_access_t){ .stamp_ns = START_NS - 1,
		    .kind = FE_READ, .width = 4, .offset = 0x800 }),
		reply_record((fe_reply_t){ .completion_ns = START_NS - 1,
		    .status = FE_DISCONNECT }),
		end_record(FE_END_PROTOCOL_ERROR, START_NS - 1, 0),
	};
	fe_replay_options_t options = test_options();
	recording_bytes_t recording;
	fe_divergence_t divergence;
	fe_stub_params_t params;

	script_params(&params);
	build_recording(&recording, &stream, records, CM2_NITEMS(records));
	for (int synchronous = 0; synchronous < 2; synchronous++) {
		options.synchronous = synchronous == 1;
		TEST_CHECK(context, replay_bytes(context, &recording, &params,
		    &options, &divergence) == CM2_ERR_INVALID &&
		    divergence.failure == FE_REPLAY_INVALID &&
		    divergence.record == 0, "a recorded breach, %s replay: %s",
		    synchronous ? "synchronous" : "plain",
		    divergence.error.message);
	}
}

/*
 * The funnel records no reply after the run has ended: a REPLY record
 * with DISCONNECT is invalid, and a REPLY after a request at which the
 * replayed run stopped is where the two runs part.
 */
static void
test_reply_after_the_end_is_refused(test_context_t *context)
{
	const fe_stream_t stream = script_stream(true);
	fe_record_t records[] = {
		start_reset(),
		reply_record((fe_reply_t){ .completion_ns = START_NS,
		    .status = FE_DISCONNECT }),
		end_record(FE_END_EXIT, START_NS, 2),
	};
	fe_replay_options_t options = test_options();
	recording_bytes_t recording;
	fe_divergence_t divergence;
	fe_stub_params_t params;

	script_params(&params);
	build_recording(&recording, &stream, records, CM2_NITEMS(records));
	TEST_CHECK(context, replay_bytes(context, &recording, &params,
	    &options, &divergence) == CM2_ERR_INVALID &&
	    divergence.failure == FE_REPLAY_INVALID && divergence.record == 1,
	    "a recorded DISCONNECT: %s", divergence.error.message);

	/*
	 * A machine that stops inside a read of the CSR, which stalls
	 * 300 ns, against the REPLY the recording holds for it.
	 */
	records[0] = access_record((fe_access_t){ .stamp_ns = START_NS,
	    .kind = FE_READ, .width = 4, .offset = CSR_OFFSET });
	records[1] = reply_record((fe_reply_t){ .completion_ns =
	    START_NS + 300, .status = FE_OK, .credit = 2 });
	build_recording(&recording, &stream, records, CM2_NITEMS(records));
	params.stop_at_ns = START_NS + 100;
	TEST_CHECK(context, replay_bytes(context, &recording, &params,
	    &options, &divergence) == CM2_ERR_MISMATCH &&
	    divergence.failure == FE_REPLAY_DIVERGED &&
	    divergence.record == 1 && divergence.field != NULL &&
	    strcmp(divergence.field, "run") == 0,
	    "a REPLY after a stop: %s", divergence.error.message);
}

/*
 * An end found outside the funnel is applied from END only at a time that
 * end can have: EXIT within the bounds of every frame, DETACHED within
 * them as they stood before the latest reply, LOST and INTERRUPTED at the
 * last completion. After the reset at 1,000 ns, each case below is one
 * nanosecond outside, and the one after it exactly at the edge.
 */
static void
test_external_end_times_are_checked(test_context_t *context)
{
	const struct {
		fe_end_t	why;
		uint64_t	time_ns;
		bool		valid;
	} cases[] = {
		{ FE_END_EXIT, START_NS - 1, false },
		{ FE_END_EXIT, START_NS + QUANTUM_NS, true },
		{ FE_END_EXIT, START_NS + QUANTUM_NS + 1, false },
		{ FE_END_DETACHED, START_NS + QUANTUM_NS + 1, false },
		{ FE_END_DETACHED, START_NS + QUANTUM_NS, true },
		{ FE_END_LOST, START_NS + 1, false },
		{ FE_END_LOST, START_NS, true },
		{ FE_END_INTERRUPTED, START_NS - 1, false },
		{ FE_END_INTERRUPTED, START_NS, true },
	};
	const fe_stream_t stream = script_stream(true);
	fe_replay_options_t options = test_options();
	recording_bytes_t recording;
	fe_divergence_t divergence;
	fe_stub_params_t params;
	fe_record_t records[3];
	cm2_status_t status;

	script_params(&params);
	records[0] = start_reset();
	records[1] = start_reset_reply(true);
	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		records[2] = end_record(cases[i].why, cases[i].time_ns, 2);
		build_recording(&recording, &stream, records,
		    CM2_NITEMS(records));
		status = replay_bytes(context, &recording, &params, &options,
		    &divergence);
		TEST_CHECK(context, cases[i].valid ? status == CM2_OK :
		    status == CM2_ERR_INVALID &&
		    divergence.failure == FE_REPLAY_INVALID &&
		    divergence.record == 2, "END %s at %llu ns: %s",
		    fe_end_name(cases[i].why),
		    (unsigned long long)cases[i].time_ns,
		    status == CM2_OK ? "accepted" : divergence.error.message);
	}
}

/*
 * A posted write that breaks the posting rules is a breach in either
 * mode: the synchronous write that stands in for it is checked as the
 * posted write was. Each case is the reset, its reply, one such write
 * and the END of a breach at its stamp.
 */
static void
test_stand_in_keeps_the_posting_rules(test_context_t *context)
{
	const struct {
		const char	*name;
		uint32_t	 offset;
		uint8_t		 width;
		bool		 posting;
		unsigned int	 writes;
	} cases[] = {
		{ "a 1-byte write", FIFO_OFFSET, 1, true, 1 },
		{ "outside the posting range", CSR_OFFSET, 4, true, 1 },
		{ "a stream without posting", FIFO_OFFSET, 4, false, 1 },
		{ "beyond the credit of 2", FIFO_OFFSET, 4, true, 3 },
	};
	fe_replay_options_t options = test_options();
	recording_bytes_t recording;
	fe_divergence_t divergence;
	fe_stub_params_t params;
	fe_record_t records[8];
	fe_stream_t stream;
	uint64_t stamp_ns;
	size_t count;

	script_params(&params);
	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		stream = script_stream(cases[i].posting);
		count = 0;
		records[count++] = start_reset();
		records[count++] = start_reset_reply(cases[i].posting);
		stamp_ns = START_NS;
		for (unsigned int w = 0; w < cases[i].writes; w++) {
			stamp_ns += 10;
			records[count++] = access_record((fe_access_t){
			    .stamp_ns = stamp_ns, .kind = FE_WRITE,
			    .width = cases[i].width, .offset = cases[i].offset,
			    .posted = true });
		}
		records[count] = end_record(FE_END_PROTOCOL_ERROR, stamp_ns,
		    count);
		count++;
		build_recording(&recording, &stream, records, count);
		for (int synchronous = 0; synchronous < 2; synchronous++) {
			options.synchronous = synchronous == 1;
			TEST_CHECK(context, replay_bytes(context, &recording,
			    &params, &options, &divergence) ==
			    CM2_ERR_INVALID &&
			    divergence.failure == FE_REPLAY_INVALID &&
			    divergence.record == count - 2,
			    "%s, %s replay: %s", cases[i].name, synchronous ?
			    "synchronous" : "plain", divergence.error.message);
		}
	}
}

/*
 * Posted against synchronous: every posted write is sent as a synchronous
 * write that must complete at its stamp with OK, every reply and END
 * match, and the machine ends in the state the posted writes left.
 */
static void
test_posted_replays_as_synchronous(test_context_t *context)
{
	fe_replay_options_t options = test_options();
	fe_stub_t recorded, replayed;
	recording_bytes_t recording;
	fe_divergence_t divergence;
	fe_stub_params_t params;

	script_params(&params);
	if (!record_with(context, &params, full_script, &recording,
	    &recorded))
		return;
	for (int synchronous = 0; synchronous < 2; synchronous++) {
		options.synchronous = synchronous == 1;
		TEST_CHECK(context, replay_into(context, &recording, &params,
		    &options, &divergence, &replayed) == CM2_OK,
		    "%s replay: %s", synchronous ? "synchronous" : "plain",
		    divergence.error.message);
		TEST_CHECK(context, same_machine_state(&recorded, &replayed) &&
		    recorded.fifo_writes == 2, "%s replay left another "
		    "machine state", synchronous ? "synchronous" : "plain");
	}

	/*
	 * A FIFO that fails makes the first posted write, record 6, differ
	 * when it is sent synchronously.
	 */
	params.berr_window = FIFO_OFFSET;
	TEST_CHECK(context, replay_bytes(context, &recording, &params,
	    &options, &divergence) == CM2_ERR_MISMATCH &&
	    divergence.record == 6 && divergence.field != NULL &&
	    strcmp(divergence.field, "status") == 0,
	    "a failing FIFO: %s", divergence.error.message);
}

/*
 * A reset, a posted write at 1,500 ns and the yield one quantum after the
 * reset's reply, at 11,000 ns: the front end does not count a posted write
 * as a delivery point, and neither does the synchronous write that stands
 * in for it in replay.
 */
static void
yield_after_post_script(fe_funnel_t *funnel)
{
	fe_reply_t reply;

	(void)fe_access(funnel, &(fe_access_t){ .stamp_ns = START_NS,
	    .kind = FE_RESET }, &reply);
	(void)fe_access(funnel, &(fe_access_t){ .stamp_ns = 1500,
	    .kind = FE_WRITE, .width = 4, .offset = FIFO_OFFSET, .data = 5,
	    .posted = true }, &reply);
	(void)fe_yield(funnel, START_NS + QUANTUM_NS, false, false, &reply);
	fe_end(funnel, FE_END_EXIT, START_NS + QUANTUM_NS);
}

static void
test_yield_after_posted_write_replays(test_context_t *context)
{
	fe_replay_options_t options = test_options();
	fe_stub_t recorded, replayed;
	recording_bytes_t recording;
	fe_divergence_t divergence;
	fe_stub_params_t params;
	uint8_t *end;

	script_params(&params);
	if (!record_with(context, &params, yield_after_post_script,
	    &recording, &recorded))
		return;
	end = record_at(&recording, record_count(&recording) - 1);
	if (!TEST_REQUIRE(context, record_count(&recording) == 6 &&
	    end[0] == FE_RECORD_END && end[1] == FE_END_EXIT,
	    "the recorded run did not exit after 5 records"))
		return;
	for (int synchronous = 0; synchronous < 2; synchronous++) {
		options.synchronous = synchronous == 1;
		TEST_CHECK(context, replay_into(context, &recording, &params,
		    &options, &divergence, &replayed) == CM2_OK,
		    "%s replay: %s", synchronous ? "synchronous" : "plain",
		    divergence.error.message);
		TEST_CHECK(context, same_machine_state(&recorded, &replayed),
		    "%s replay left another machine state", synchronous ?
		    "synchronous" : "plain");
	}
}

/*
 * A posted write that stops the replayed run where the recorded one went
 * on is reported at the posted write's own record, record 6.
 */
static void
test_posted_stop_is_reported_at_its_record(test_context_t *context)
{
	fe_replay_options_t options = test_options();
	recording_bytes_t recording;
	fe_divergence_t divergence;
	fe_stub_params_t params;

	if (!record_script(context, UINT64_MAX, &recording))
		return;
	script_params(&params);
	params.accept_posts = false;
	TEST_CHECK(context, replay_bytes(context, &recording, &params,
	    &options, &divergence) == CM2_ERR_MISMATCH &&
	    divergence.failure == FE_REPLAY_DIVERGED &&
	    divergence.record == 6 && divergence.field != NULL &&
	    strcmp(divergence.field, "run") == 0,
	    "a posted write the replayed machine refuses: %s",
	    divergence.error.message);
}

/* A REPLY with no access or yield before it, and an access without one. */
static void
test_record_order_is_checked(test_context_t *context)
{
	fe_replay_options_t options = test_options();
	recording_bytes_t recording, changed;
	fe_divergence_t divergence;
	fe_stub_params_t params;

	if (!record_script(context, UINT64_MAX, &recording))
		return;
	script_params(&params);

	/* Record 0 is the reset; make record 1, its REPLY, the first. */
	changed = recording;
	memmove(record_at(&changed, 0), record_at(&changed, 1),
	    changed.length - FE_RECORD_HEADER_BYTES - FE_RECORD_BYTES);
	changed.length -= FE_RECORD_BYTES;
	TEST_CHECK(context, replay_bytes(context, &changed, &params,
	    &options, &divergence) == CM2_ERR_INVALID &&
	    divergence.failure == FE_REPLAY_INVALID &&
	    divergence.record == 0, "a leading REPLY: %s",
	    divergence.error.message);

	/* Drop the reset's REPLY, so the next ACCESS follows it. */
	changed = recording;
	memmove(record_at(&changed, 1), record_at(&changed, 2),
	    changed.length - FE_RECORD_HEADER_BYTES - 2 * FE_RECORD_BYTES);
	changed.length -= FE_RECORD_BYTES;
	TEST_CHECK(context, replay_bytes(context, &changed, &params,
	    &options, &divergence) == CM2_ERR_INVALID &&
	    divergence.record == 1, "an ACCESS without its REPLY: %s",
	    divergence.error.message);
}

/* A reset, then the front end detaches at the reset's completion. */
static void
detach_script(fe_funnel_t *funnel)
{
	fe_reply_t reply;

	(void)fe_access(funnel, &(fe_access_t){ .stamp_ns = START_NS,
	    .kind = FE_RESET }, &reply);
	fe_end(funnel, FE_END_DETACHED, START_NS);
}

/* A reset and a read, then the channel ends at the read's completion. */
static void
lost_script(fe_funnel_t *funnel)
{
	fe_reply_t reply;

	(void)fe_access(funnel, &(fe_access_t){ .stamp_ns = START_NS,
	    .kind = FE_RESET }, &reply);
	(void)fe_access(funnel, &(fe_access_t){ .stamp_ns = START_NS + 100,
	    .kind = FE_READ, .width = 4, .offset = CSR_OFFSET }, &reply);
	fe_end(funnel, FE_END_LOST, reply.completion_ns);
}

/*
 * Replaying a recording leaves the machine's record as the recorded run
 * left it, the selection of the disconnected image included: a stop, a
 * detach and a lost channel on a full-system stream select it once, an
 * exit and every end of a native stream not at all, and the replayed
 * stream, whose route the header gives, does the same.
 */
static void
test_replay_selects_the_image_as_recorded(test_context_t *context)
{
	const struct {
		const char	*name;
		script_t	*script;
		fe_route_t	 route;
		uint64_t	 stop_at_ns;
		uint64_t	 selections;
	} cases[] = {
		{ "a stop", full_script, FE_ROUTE_FULL_SYSTEM, 1500, 1 },
		{ "a detach", detach_script, FE_ROUTE_FULL_SYSTEM, UINT64_MAX,
		    1 },
		{ "a lost channel", lost_script, FE_ROUTE_FULL_SYSTEM,
		    UINT64_MAX, 1 },
		{ "an exit", full_script, FE_ROUTE_FULL_SYSTEM, UINT64_MAX,
		    0 },
		{ "a native stop", full_script, FE_ROUTE_NATIVE_API, 1500, 0 },
		{ "a native lost channel", lost_script, FE_ROUTE_NATIVE_API,
		    UINT64_MAX, 0 },
	};
	fe_replay_options_t options = test_options();
	fe_stub_t recorded, replayed;
	recording_bytes_t recording;
	fe_divergence_t divergence;
	fe_stub_params_t params;
	fe_stream_t stream;

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		script_params(&params);
		params.stop_at_ns = cases[i].stop_at_ns;
		stream = script_stream(true);
		stream.route = cases[i].route;
		if (!record_stream(context, &params, &stream, cases[i].script,
		    &recording, &recorded))
			return;
		TEST_CHECK(context, recorded.image_selections ==
		    cases[i].selections, "%s: recorded with %llu selections",
		    cases[i].name,
		    (unsigned long long)recorded.image_selections);
		TEST_CHECK(context, replay_into(context, &recording, &params,
		    &options, &divergence, &replayed) == CM2_OK,
		    "%s: replay: %s", cases[i].name, divergence.error.message);
		TEST_CHECK(context, replayed.image_selections ==
		    recorded.image_selections, "%s: replayed with %llu "
		    "selections, recorded with %llu", cases[i].name,
		    (unsigned long long)replayed.image_selections,
		    (unsigned long long)recorded.image_selections);
	}
}

/* A header whose route is none of fe_route_t's is invalid. */
static void
test_header_route_is_checked(test_context_t *context)
{
	const uint8_t routes[] = { 0, FE_ROUTE_NATIVE_API + 1, 0xff };
	fe_replay_options_t options = test_options();
	recording_bytes_t recording, changed;
	fe_divergence_t divergence;
	fe_stub_params_t params;

	if (!record_script(context, UINT64_MAX, &recording))
		return;
	script_params(&params);
	for (size_t i = 0; i < CM2_NITEMS(routes); i++) {
		changed = recording;
		changed.bytes[52] = routes[i];
		TEST_CHECK(context, replay_bytes(context, &changed, &params,
		    &options, &divergence) == CM2_ERR_INVALID &&
		    divergence.failure == FE_REPLAY_INVALID &&
		    strstr(divergence.error.message, "route") != NULL,
		    "route %u: %s", routes[i], divergence.error.message);
	}
}

/* Offsets in a recording's header. */
#define HEADER_POSTING		53
#define HEADER_INSTRUCTION_NS	60
#define HEADER_START_NS		64
#define HEADER_QUANTUM_NS	72
#define HEADER_BUS_TIMEOUT_NS	80
#define HEADER_START_SNAPSHOT	168

/* A funnel's saved form, which a restore reads (fe_save()). */
typedef struct saved_form {
	uint8_t	bytes[128];
	size_t	length;
	bool	overflow;
} saved_form_t;

static void
saved_form_sink(void *self, const uint8_t *bytes, size_t length)
{
	saved_form_t *form = self;

	if (length > sizeof(form->bytes) - form->length) {
		form->overflow = true;
		return;
	}
	bcopy(bytes, form->bytes + form->length, length);
	form->length += length;
}

/* The digest every snapshot of these cases has: no snapshot is written. */
static void
test_snapshot(cm2_sha256_digest_t *snapshot)
{
	for (size_t i = 0; i < sizeof(snapshot->bytes); i++)
		snapshot->bytes[i] = (uint8_t)(0x30 + i);
}

/* The script's stream, begun on the script's machine and saved at once. */
static bool
saved_start(test_context_t *context, saved_form_t *form)
{
	const fe_stream_t stream = script_stream(true);
	cm2_schema_writer_t writer = { saved_form_sink, form };
	fe_stub_params_t params;
	fe_funnel_t *funnel;
	cm2_error_t error;
	fe_reply_t reply;
	fe_stub_t stub;

	script_params(&params);
	funnel = make_funnel(context, &stub, &params);
	if (funnel == NULL)
		return (false);
	bzero(form, sizeof(*form));
	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, fe_begin(funnel, &stream, &reply,
	    &error), CM2_OK, &error)) {
		fe_funnel_free(funnel);
		return (false);
	}
	fe_save(funnel, &writer);
	fe_funnel_free(funnel);
	return (TEST_REQUIRE(context, !form->overflow, "the saved form "
	    "overflows"));
}

/*
 * A funnel over a fresh stub of the script's machine, filled from form
 * with route as the snapshot header's, by a restore of the snapshot
 * whose digest is snapshot, as machine_restore_finish() records it.
 */
static fe_funnel_t *
restored_funnel(test_context_t *context, fe_stub_t *stub,
    const saved_form_t *form, fe_route_t route,
    const cm2_sha256_digest_t *snapshot)
{
	fe_stub_params_t params;
	fe_funnel_t *funnel;
	cm2_error_t error;

	script_params(&params);
	funnel = make_funnel(context, stub, &params);
	if (funnel == NULL)
		return (NULL);
	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, fe_restore_state(funnel, route,
	    form->bytes, form->length, &error), CM2_OK, &error)) {
		fe_funnel_free(funnel);
		return (NULL);
	}
	fe_restore_finish(funnel, snapshot);
	return (funnel);
}

/* The full script recorded from the restored start. */
static bool
record_from_snapshot(test_context_t *context, const saved_form_t *form,
    recording_bytes_t *recording)
{
	fe_record_ident_t ident = test_ident();
	cm2_sha256_digest_t snapshot;
	fe_funnel_t *funnel;
	cm2_error_t error;
	fe_stub_t stub;
	bool complete;
	int fds[2];

	test_snapshot(&snapshot);
	funnel = restored_funnel(context, &stub, form, FE_ROUTE_FULL_SYSTEM,
	    &snapshot);
	if (funnel == NULL)
		return (false);
	if (!TEST_REQUIRE(context, pipe(fds) == 0, "pipe failed")) {
		fe_funnel_free(funnel);
		return (false);
	}
	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, fe_record_start(funnel, fds[1],
	    &ident, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, fe_begin_restored(funnel, &error),
	    CM2_OK, &error)) {
		fe_funnel_free(funnel);
		(void)close(fds[0]);
		return (false);
	}
	full_script(funnel);
	fe_funnel_free(funnel);		/* closes fds[1] */
	complete = read_recording_pipe(context, fds[0], recording);
	(void)close(fds[0]);
	return (complete);
}

/*
 * Replay recording from the snapshot options names into a funnel over a
 * fresh stub, restored from form with route by a restore of snapshot
 * restored_from, or not restored when form is NULL. With expected, the
 * replay must be refused with a message holding it, before the machine
 * is reached or the stream begun.
 */
static void
replay_from_snapshot(test_context_t *context, const char *description,
    const recording_bytes_t *recording, const saved_form_t *form,
    fe_route_t route, const cm2_sha256_digest_t *restored_from,
    const fe_replay_options_t *options, const char *expected)
{
	fe_divergence_t divergence;
	fe_stub_params_t params;
	cm2_sha256_digest_t held;
	fe_stream_t restored;
	fe_funnel_t *funnel;
	cm2_status_t status;
	fe_stub_t stub;
	int fds[2];

	script_params(&params);
	funnel = form != NULL ? restored_funnel(context, &stub, form, route,
	    restored_from) : make_funnel(context, &stub, &params);
	if (funnel == NULL)
		return;
	if (!TEST_REQUIRE(context, pipe(fds) == 0, "pipe failed")) {
		fe_funnel_free(funnel);
		return;
	}
	if (!TEST_REQUIRE(context, write(fds[1], recording->bytes,
	    recording->length) == (ssize_t)recording->length,
	    "cannot fill the pipe")) {
		(void)close(fds[0]);
		(void)close(fds[1]);
		fe_funnel_free(funnel);
		return;
	}
	(void)close(fds[1]);
	status = fe_replay(funnel, fds[0], options, &divergence);
	(void)close(fds[0]);
	if (expected == NULL) {
		TEST_CHECK(context, status == CM2_OK, "%s: %s, \"%s\"",
		    description, cm2_status_name(status),
		    divergence.error.message);
	} else {
		TEST_CHECK(context, status == CM2_ERR_MISMATCH &&
		    divergence.failure == FE_REPLAY_REFUSED &&
		    strstr(divergence.error.message, expected) != NULL,
		    "%s: %s, \"%s\"", description, cm2_status_name(status),
		    divergence.error.message);
		TEST_CHECK(context, fe_ended(funnel) == NULL &&
		    stub.operations == 0 && stub.trace_used == 0 &&
		    (form == NULL || fe_restored_stream(funnel, &restored,
		    &held)),
		    "%s: the refused replay reached the machine or began the "
		    "stream", description);
	}
	fe_funnel_free(funnel);
}

/*
 * A replay from a snapshot that records itself into a descriptor that
 * cannot be written, a pipe's read end, fails with CM2_ERR_IO when it
 * writes the header, a failure of the host, not of the recording.
 */
static void
replay_unrecordable(test_context_t *context,
    const recording_bytes_t *recording, const saved_form_t *form,
    const cm2_sha256_digest_t *snapshot, const fe_replay_options_t *options)
{
	fe_record_ident_t ident = test_ident();
	fe_divergence_t divergence;
	fe_funnel_t *funnel;
	cm2_status_t status;
	cm2_error_t error;
	fe_stub_t stub;
	int input[2], output[2];

	funnel = restored_funnel(context, &stub, form, FE_ROUTE_FULL_SYSTEM,
	    snapshot);
	if (funnel == NULL)
		return;
	if (!TEST_REQUIRE(context, pipe(output) == 0, "pipe failed")) {
		fe_funnel_free(funnel);
		return;
	}
	(void)close(output[1]);
	cm2_error_clear(&error);
	/* fe_record_start() owns output[0] from the call. */
	if (!TEST_REQUIRE_STATUS(context, fe_record_start(funnel, output[0],
	    &ident, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE(context, pipe(input) == 0, "pipe failed")) {
		fe_funnel_free(funnel);
		return;
	}
	if (TEST_REQUIRE(context, write(input[1], recording->bytes,
	    recording->length) == (ssize_t)recording->length,
	    "cannot fill the pipe")) {
		(void)close(input[1]);
		input[1] = -1;
		status = fe_replay(funnel, input[0], options, &divergence);
		TEST_CHECK(context, status == CM2_ERR_IO &&
		    divergence.failure == FE_REPLAY_IO, "an unwritable "
		    "recording: %s, \"%s\"", cm2_status_name(status),
		    divergence.error.message);
	}
	if (input[1] >= 0)
		(void)close(input[1]);
	(void)close(input[0]);
	fe_funnel_free(funnel);
}

/*
 * A recording made from a restored stream names its snapshot and
 * replays into a funnel restored from the same form, the funnel being
 * the starting point. The replay refuses, untouched: a funnel a restore
 * of another snapshot filled, for that snapshot even when the machine's
 * strict switch differs too, a power-up recording into a restored
 * funnel, a recording from a snapshot into a funnel no restore filled, a
 * restored stream of another route, and a header whose stream differs
 * from the restored one in any other field, the refusal naming it.
 */
static void
test_replay_from_snapshot(test_context_t *context)
{
	fe_replay_options_t options = test_options(), other_machine;
	recording_bytes_t recording, power_up, changed;
	cm2_sha256_digest_t snapshot, other;
	saved_form_t form;
	static const struct {
		size_t		 offset;
		const char	*refusal;
	} stream_fields[] = {
		{ HEADER_START_NS, "differs from the snapshot's in its start" },
		{ HEADER_QUANTUM_NS,
		    "differs from the snapshot's in its quantum" },
		{ HEADER_BUS_TIMEOUT_NS,
		    "differs from the snapshot's in its bus timeout" },
		{ HEADER_INSTRUCTION_NS,
		    "differs from the snapshot's in its instruction time" },
		{ HEADER_POSTING,
		    "differs from the snapshot's in its posting switch" },
	};

	test_snapshot(&snapshot);
	other = snapshot;
	other.bytes[0] ^= 0xff;
	if (!saved_start(context, &form) ||
	    !record_from_snapshot(context, &form, &recording) ||
	    !record_script(context, UINT64_MAX, &power_up))
		return;
	TEST_CHECK(context, memcmp(recording.bytes + HEADER_START_SNAPSHOT,
	    snapshot.bytes, sizeof(snapshot.bytes)) == 0,
	    "the recording does not name its snapshot");
	TEST_CHECK(context, record_count(&recording) ==
	    record_count(&power_up), "%zu records from the snapshot, %zu "
	    "from power-up", record_count(&recording),
	    record_count(&power_up));

	replay_from_snapshot(context, "the same snapshot", &recording, &form,
	    FE_ROUTE_FULL_SYSTEM, &snapshot, &options, NULL);

	replay_from_snapshot(context, "a restore of another snapshot",
	    &recording, &form, FE_ROUTE_FULL_SYSTEM, &other, &options,
	    "starts from snapshot 3031");

	/*
	 * A machine restored from another snapshot carries that snapshot's
	 * strict switch, and is refused for being the wrong snapshot, not
	 * for the switch.
	 */
	other_machine = options;
	other_machine.run.strict = true;
	replay_from_snapshot(context, "another snapshot's strict machine",
	    &recording, &form, FE_ROUTE_FULL_SYSTEM, &other, &other_machine,
	    "starts from snapshot 3031");
	replay_from_snapshot(context, "a power-up recording", &power_up,
	    &form, FE_ROUTE_FULL_SYSTEM, &snapshot, &options, "the recording "
	    "starts at power-up, but a restore of snapshot 3031");
	replay_from_snapshot(context, "no restore", &recording, NULL,
	    FE_ROUTE_FULL_SYSTEM, NULL, &options, "no restore filled the "
	    "funnel, so this replay starts at power-up");
	replay_from_snapshot(context, "another route", &recording, &form,
	    FE_ROUTE_NATIVE_API, &snapshot, &options, "the recording's stream "
	    "is of route 1, the snapshot's of route 3");

	for (size_t i = 0; i < CM2_NITEMS(stream_fields); i++) {
		changed = recording;
		changed.bytes[stream_fields[i].offset] ^= 0x01;
		replay_from_snapshot(context, stream_fields[i].refusal,
		    &changed, &form, FE_ROUTE_FULL_SYSTEM, &snapshot, &options,
		    stream_fields[i].refusal);
	}
	replay_unrecordable(context, &recording, &form, &snapshot, &options);
}

static const test_case_t cases[] = {
	TEST_CASE(test_replay_from_snapshot),
	TEST_CASE(test_replay_selects_the_image_as_recorded),
	TEST_CASE(test_header_route_is_checked),
	TEST_CASE(test_golden_recording),
	TEST_CASE(test_header_round_trip),
	TEST_CASE(test_stream_difference_names_each_field),
	TEST_CASE(test_header_refusals),
	TEST_CASE(test_replay_reproduces_the_run),
	TEST_CASE(test_instruction_time_is_data),
	TEST_CASE(test_every_reply_field_is_compared),
	TEST_CASE(test_truncation_is_reported),
	TEST_CASE(test_other_machine_is_refused),
	TEST_CASE(test_stop_replays),
	TEST_CASE(test_trace_allowance_stop_replays),
	TEST_CASE(test_end_is_compared),
	TEST_CASE(test_recorded_breach_is_invalid),
	TEST_CASE(test_reply_after_the_end_is_refused),
	TEST_CASE(test_external_end_times_are_checked),
	TEST_CASE(test_stand_in_keeps_the_posting_rules),
	TEST_CASE(test_posted_replays_as_synchronous),
	TEST_CASE(test_yield_after_posted_write_replays),
	TEST_CASE(test_posted_stop_is_reported_at_its_record),
	TEST_CASE(test_record_order_is_checked),
};

int
main(void)
{
	return (test_main("frontend_replay", cases, CM2_NITEMS(cases)));
}

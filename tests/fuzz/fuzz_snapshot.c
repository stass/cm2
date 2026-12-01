/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Fuzz target for the machine snapshot's restore (design-snapshot.md
 * 6.2, 11.6): edit lists applied to seed snapshots of the two routes
 * that have snapshots, restored through machine_snapshot_read().
 *
 * A snapshot of the smallest configuration, 8,192 processors of 65,536
 * bits, is about 35 MB, too large for a fuzzer's input. So the input is
 * a list of edits of a seed the target makes once, in-process: a machine
 * of the test configuration brought up with a program and run a little,
 * with a span of memory check bits cleared so that a run header and a
 * value of the array's section cross block boundaries, saved on the
 * native API route and on the full-system route; and the same machine
 * with a framebuffer, number 1 in backplane 1, saved on the native API
 * route. Each edit
 * addresses a region of the seed, so that every decoder sees inputs a
 * few bytes away from valid ones: the header, a section's id and first
 * block length, a section's first data block, the identity's
 * configuration text among them, a section's last data block and end
 * marker, where the array's part forms lie, any byte of the seed, any
 * block length, the bytes around one, where a run header or a value
 * that crosses the boundary between two blocks lies, or the I/O
 * system's form, the array's last.
 *
 * Input layout (missing bytes are zero):
 *	byte 0		bit 0 the seed: 0 the native API's, 1 the full
 *			system's; bit 1 restores it as the other route;
 *			bit 2 takes the seed with a board instead of the
 *			one bit 0 names
 *	then		edits of 8 bytes, at most EDITS_MAX:
 *			byte 0 the kind, modulo 4: 0 write the value, 1 xor
 *			  the value, 2 cut the file there, 3 insert the
 *			  value there;
 *			byte 1 the region, modulo 26: 0 the header; 1 to 7
 *			  section 1 to 7's id and first block length, 8
 *			  bytes; 8 to 14 section 1 to 7's first data block;
 *			  15 to 21 section 1 to 7's last data block and
 *			  its end marker; 22 the whole seed; 23 the block
 *			  lengths, every data block's and every end
 *			  marker's in file order, 4 bytes each; 24 the
 *			  windows around those, each the 16 bytes before
 *			  a block length, its 4 bytes and the 16 after;
 *			  25 the I/O system's form and the length before
 *			  it, the last bytes of the array's payload, in
 *			  payload order, which skips the block lengths;
 *			bytes 2-5 the offset in the region, modulo its
 *			  length, little-endian;
 *			byte 6 the value; byte 7 unused
 *
 * Regions are the seed's: an edit that lengthens or cuts the file moves
 * the later edits' bytes, which is one more way of reaching odd inputs.
 *
 * The properties:
 * - no host crash and no sanitizer report: every input is restored or
 *   refused with a diagnostic, and a refusal leaves no machine;
 * - a restored machine begins its stream and runs;
 * - a seed restored unedited, on its own route, saves to the same
 *   snapshot digest again.
 */

#include <inttypes.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/cdefs.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/machine.h>
#include <cm2/sha256.h>

#include "array/snapshot.h"
#include "core/machine_impl.h"
#include "frontend/frontend.h"
#include "fuzz.h"
#include "io/io_state_gen.h"
#include "snap/snap.h"
#include "support/machine_drive.h"
#include "support/seq_loops.h"

#define HEADER_BYTES	1
#define EDIT_BYTES	8
#define EDITS_MAX	8
#define SECTIONS	7

/*
 * The regions: the header and three per section, each contiguous;
 * then the whole seed; then the block lengths, and the windows around
 * them, which are spread over the seed; then the I/O system's form,
 * which may span block lengths.
 */
#define CONTIGUOUS_REGIONS	(1 + 3 * SECTIONS)
#define REGION_SEED		CONTIGUOUS_REGIONS
#define REGION_LENGTHS		(CONTIGUOUS_REGIONS + 1)
#define REGION_WINDOWS		(CONTIGUOUS_REGIONS + 2)
#define REGION_IO		(CONTIGUOUS_REGIONS + 3)
#define REGIONS			(CONTIGUOUS_REGIONS + 4)

/* The array's section, the fourth, whose last part form is the I/O's. */
#define ARRAY_SECTION		3

/*
 * A window: BOUNDARY_REACH bytes on each side of a block length, a run
 * header's 16, so a header that crosses the boundary lies in it whole.
 */
#define BOUNDARY_REACH		16
#define WINDOW_BYTES		(2 * BOUNDARY_REACH + SNAP_LENGTH_BYTES)

/* Header bits. */
#define FULL_SYSTEM_SEED	0x01u
#define OTHER_ROUTE		0x02u
#define BOARD_SEED		0x04u

/* The seeds, by index. */
#define SEED_NATIVE		0
#define SEED_FULL_SYSTEM	1
#define SEED_BOARD		2
#define SEEDS			3

/* The budget of every machine, which bounds a restored run's slots. */
#define MICROCYCLES	UINT64_C(300000)

/*
 * The full-system seed's quantum and bus timeout, and the time a yield
 * moves on by on a stream without a quantum rule.
 */
#define SEED_QUANTUM_NS		UINT64_C(10000)
#define SEED_BUS_TIMEOUT_NS	UINT64_C(2000)
#define SEED_YIELDS		5

/*
 * A run header and a value that cross a block boundary. The array's
 * section is mostly the memory's check bits, chip by chip and row by
 * row, one byte each, in runs of ARRAY_SNAP_RUN_MAX values: the run
 * headers fall 65,552 bytes apart, none of them on a boundary, and a
 * single byte crosses none. The seed sets SPAN_ROWS check bits to 0 from
 * chip 0's row SPAN_ROW on, which moves both:
 * - the run before the span ends at SPAN_ROW, so every later run header
 *   falls SPAN_ROW + 16 bytes later. The fifteenth after the span's own
 *   starts HEADER_BEFORE bytes before the end of the array's first data
 *   block, so its count is split across block length HEADER_CROSSING;
 * - the span's bytes leave the stream, so the walk's last value, the
 *   8-byte count of section 0's clocked bundles, starts VALUE_BEFORE
 *   bytes before the end of the array's second-to-last data block, and
 *   is split across block length VALUE_CROSSING.
 * Block lengths count from the identity's first, and the identity, the
 * funnel and the timing state have one data block each, so block length
 * HEADER_CROSSING + k lies (k + 1) MiB into the array's payload. A
 * cleared check byte is a memory fault, which the machine models.
 *
 * The derivation, in offsets into the array's payload:
 * - without the span, the walk opens with the cycle counter's run, a
 *   16-byte header and an 8-byte value, so the check bits' run headers
 *   lie at 24 + 65,552 j; after the 512 runs of check bits comes the
 *   clocked count's run, whose 8-byte value, the walk's last, lies at
 *   33,562,664;
 * - with the span from chip 0's row r, the run before it holds r values,
 *   and at 40 + r one header carries the span's skip and the next run's
 *   count; later headers lie at 40 + r + 65,552 b. For b = 15,
 *   983,320 + r = 1 MiB - HEADER_BEFORE gives r = SPAN_ROW;
 * - the span's z bytes leave the stream while the runs of check bits
 *   stay 512, so the last value moves to 33,562,664 - z, and
 *   32 MiB - VALUE_BEFORE gives z = SPAN_ROWS.
 * A change to the walk moves the two offsets of the seed without the
 * span, 24 and 33,562,664; check_crossings() confirms both crossings on
 * each seed and stops the target, printing what it found, rather than
 * leaving the corpus's crossing edits on single bytes. The corpus script
 * reads HEADER_CROSSING, HEADER_BEFORE, VALUE_CROSSING, VALUE_BEFORE and
 * BOUNDARY_REACH from this file.
 */
#define SPAN_ROW		65245u
#define SPAN_ROWS		8236u
#define HEADER_CROSSING		7
#define HEADER_BEFORE		11
#define VALUE_CROSSING		38
#define VALUE_BEFORE		4
#define RUN_HEADER_BYTES	16

enum { EDIT_WRITE, EDIT_XOR, EDIT_CUT, EDIT_INSERT };

/* A seed snapshot and where its regions lie in it. */
typedef struct seed {
	fe_route_t	 route;
	uint8_t		*bytes;
	size_t		 length;
	size_t		 region_at[CONTIGUOUS_REGIONS];
	size_t		 region_length[CONTIGUOUS_REGIONS]; /* never 0 */
	/* The offset of every block length, in file order. */
	size_t		*length_at;
	size_t		 lengths;			/* never 0 */
	/*
	 * The array's first block length, by index into length_at; the
	 * bytes of its payload; and the I/O system's form with its length
	 * before it, the payload's last io_bytes.
	 */
	size_t		 array_first_length;
	size_t		 array_payload;
	size_t		 io_bytes;			/* never 0 */
} seed_t;

static seed_t	seeds[SEEDS];
static bool	seeds_made;

static uint32_t
read_le(const uint8_t *bytes, size_t count)
{
	uint32_t value = 0;

	for (size_t i = 0; i < count; i++)
		value |= (uint32_t)bytes[i] << (8 * i);
	return (value);
}

static CM2_NORETURN void
fail(const char *what)
{
	(void)fprintf(stderr, "fuzz_snapshot: %s\n", what);
	abort();
}

/* A temporary file, unlinked, open for reading and writing. */
static int
temp_file(void)
{
	const char *dir = getenv("TMPDIR");
	char path[PATH_MAX];
	int fd;

	if (dir == NULL || dir[0] == '\0')
		dir = "/tmp";
	if ((size_t)snprintf(path, sizeof(path), "%s/cm2-fuzz-XXXXXX",
	    dir) >= sizeof(path))
		fail("TMPDIR is too long");
	fd = mkstemp(path);
	if (fd < 0)
		fail("no temporary file");
	(void)unlink(path);
	return (fd);
}

/* Everything in fd, from offset 0, into memory. */
static void
read_all(int fd, uint8_t **bytes, size_t *length)
{
	off_t end = lseek(fd, 0, SEEK_END);
	size_t done = 0;

	if (end <= 0 || lseek(fd, 0, SEEK_SET) != 0)
		fail("the seed does not seek");
	*bytes = malloc((size_t)end);
	if (*bytes == NULL)
		fail("no memory for a seed");
	while (done < (size_t)end) {
		ssize_t got = read(fd, *bytes + done, (size_t)end - done);

		if (got <= 0)
			fail("the seed does not read back");
		done += (size_t)got;
	}
	*length = done;
}

/* bytes into a temporary file, at offset 0 for reading. */
static int
file_of(const uint8_t *bytes, size_t length)
{
	int fd = temp_file();
	size_t done = 0;

	while (done < length) {
		ssize_t put = write(fd, bytes + done, length - done);

		if (put <= 0)
			fail("an input does not write");
		done += (size_t)put;
	}
	if (lseek(fd, 0, SEEK_SET) != 0)
		fail("an input does not seek");
	return (fd);
}

/* Note the block length at offset at among the seed's block lengths. */
static void
add_length(seed_t *seed, size_t at)
{
	size_t *grown;

	grown = realloc(seed->length_at, (seed->lengths + 1) *
	    sizeof(*seed->length_at));
	if (grown == NULL)
		fail("no memory for a seed's block lengths");
	seed->length_at = grown;
	seed->length_at[seed->lengths++] = at;
}

/*
 * The regions of a seed the target wrote itself: the header, then for
 * each section its id and first block length, its first data block and
 * its last data block with the end marker after it, found by walking the
 * section's blocks; and the offset of every block length on the way. A
 * section of one block has the same first and last. A window reaches
 * BOUNDARY_REACH bytes before its block length, which always lies past
 * the header and a section id.
 */
static void
find_regions(seed_t *seed)
{
	size_t at = SNAP_HEADER_BYTES;

	_Static_assert(BOUNDARY_REACH <= SNAP_HEADER_BYTES + SNAP_ID_BYTES,
	    "a window starts inside the seed");
	seed->region_at[0] = 0;
	seed->region_length[0] = SNAP_HEADER_BYTES;
	for (int s = 0; s < SECTIONS; s++) {
		size_t first = 1 + SECTIONS + (size_t)s;
		size_t last = 1 + 2 * SECTIONS + (size_t)s;
		size_t *first_at = &seed->region_at[first];
		size_t *first_length = &seed->region_length[first];
		size_t *last_at = &seed->region_at[last];
		size_t *last_length = &seed->region_length[last];
		uint32_t length;

		if (at + SNAP_ID_BYTES + SNAP_LENGTH_BYTES > seed->length)
			fail("the seed ends inside its sections");
		seed->region_at[1 + s] = at;
		seed->region_length[1 + s] = SNAP_ID_BYTES + SNAP_LENGTH_BYTES;
		at += SNAP_ID_BYTES;
		*first_at = at + SNAP_LENGTH_BYTES;
		*first_length = read_le(seed->bytes + at, SNAP_LENGTH_BYTES);
		/* With no data block, the last region is the end marker. */
		*last_at = at;
		*last_length = 0;
		if (s == ARRAY_SECTION)
			seed->array_first_length = seed->lengths;
		for (;;) {
			if (at + SNAP_LENGTH_BYTES > seed->length)
				fail("the seed ends inside a section");
			add_length(seed, at);
			length = read_le(seed->bytes + at, SNAP_LENGTH_BYTES);
			if (length == 0)
				break;
			if (s == ARRAY_SECTION)
				seed->array_payload += length;
			*last_at = at + SNAP_LENGTH_BYTES;
			*last_length = length;
			at += SNAP_LENGTH_BYTES + length;
		}
		at += SNAP_LENGTH_BYTES;
		/* The end marker joins the last block; no region is empty. */
		*last_length += SNAP_LENGTH_BYTES;
		if (*first_length == 0)
			*first_length = 1;
	}
}

/*
 * The file offset of byte offset of the array's payload, past the block
 * lengths before it.
 */
static size_t
array_payload_at(const seed_t *seed, size_t offset)
{
	for (size_t k = seed->array_first_length; k < seed->lengths; k++) {
		size_t at = seed->length_at[k];
		uint32_t length = read_le(seed->bytes + at, SNAP_LENGTH_BYTES);

		if (length == 0)
			break;
		if (offset < length)
			return (at + SNAP_LENGTH_BYTES + offset);
		offset -= length;
	}
	fail("the array's payload has no such byte");
}

/*
 * count bytes of the seed's payload that start before bytes ahead of
 * block length pick and run on past it, leaving the length's own bytes
 * out.
 */
static void
payload_across(const seed_t *seed, size_t pick, size_t before,
    uint8_t *out, size_t count)
{
	size_t at;

	if (pick >= seed->lengths || before > seed->length_at[pick])
		fail("the seed has no such block boundary");
	at = seed->length_at[pick] - before;
	for (size_t i = 0; i < count; i++, at++) {
		if (at == seed->length_at[pick])
			at += SNAP_LENGTH_BYTES;
		if (at >= seed->length)
			fail("the seed ends at a block boundary");
		out[i] = seed->bytes[at];
	}
}

/*
 * The crossings SPAN_ROW and SPAN_ROWS make: at HEADER_CROSSING a run
 * header with a skip of 0 and a full count, a run of check bits after
 * another; at VALUE_CROSSING the count, 1, of the run that holds the
 * walk's last value, whose 8 bytes then cross the boundary.
 */
static void
check_crossings(const seed_t *seed)
{
	uint8_t header[RUN_HEADER_BYTES];
	uint64_t skip, count;
	char why[256];

	payload_across(seed, HEADER_CROSSING, HEADER_BEFORE, header,
	    sizeof(header));
	skip = read_le(header, 4) | (uint64_t)read_le(header + 4, 4) << 32;
	count = read_le(header + 8, 4) |
	    (uint64_t)read_le(header + 12, 4) << 32;
	if (skip != 0 || count != ARRAY_SNAP_RUN_MAX) {
		(void)snprintf(why, sizeof(why), "the 16 bytes from %d before "
		    "block length %d read skip %" PRIu64 ", count %" PRIu64
		    ", not a run header of 0 and %u; derive SPAN_ROW again "
		    "(see its comment)", HEADER_BEFORE, HEADER_CROSSING, skip,
		    count, ARRAY_SNAP_RUN_MAX);
		fail(why);
	}
	payload_across(seed, VALUE_CROSSING, VALUE_BEFORE + 8, header, 8);
	count = read_le(header, 4) | (uint64_t)read_le(header + 4, 4) << 32;
	if (count != 1) {
		(void)snprintf(why, sizeof(why), "the 8 bytes from %d before "
		    "block length %d read count %" PRIu64 ", not the last "
		    "run's 1; derive SPAN_ROWS again (see its comment)",
		    VALUE_BEFORE + 8, VALUE_CROSSING, count);
		fail(why);
	}
}

/*
 * Set SPAN_ROWS of m's memory check bits to 0 from chip 0's row
 * SPAN_ROW on, through the restore path, in the walk's order, each chip
 * having rows rows.
 */
static void
clear_check_span(cm2_machine_t *m, uint32_t rows)
{
	cm2_array_item_t item;
	cm2_error_t error;

	bzero(&item, sizeof(item));
	item.kind = CM2_ARRAY_ITEM_MEMORY;
	item.field = CM2_ARRAY_MEMORY_CHECK;
	item.chip = SPAN_ROW / rows;
	item.row = SPAN_ROW % rows;
	for (uint32_t i = 0; i < SPAN_ROWS; i++) {
		if (cm2_array_restore(machine_array(m), &item, 0,
		    &error) != CM2_OK)
			fail(error.message);
		if (++item.row == rows) {
			item.row = 0;
			item.chip++;
		}
	}
}

/*
 * The stamp of the next yield: a quantum after the stream's last reply
 * on a stream with a quantum rule, as a full-system front end yields,
 * and SEED_QUANTUM_NS after it otherwise. At rest the last completion is
 * the last reply.
 */
static uint64_t
next_yield(fe_funnel_t *funnel, uint64_t quantum_ns)
{
	return (fe_last_completion(funnel) + (quantum_ns != 0 ? quantum_ns :
	    SEED_QUANTUM_NS));
}

/*
 * A machine of the test configuration, with io's I/O system, with core 0
 * spinning at address 1 after loading a register, brought up on a stream
 * of route, run SEED_YIELDS yields further, its check span cleared, and
 * saved.
 */
static void
make_seed(seed_t *seed, fe_route_t route, const cm2_io_config_t *io)
{
	const bool full = route == FE_ROUTE_FULL_SYSTEM;
	const fe_stream_t stream = { .start_ns = 0,
	    .quantum_ns = full ? SEED_QUANTUM_NS : 0,
	    .bus_timeout_ns = full ? SEED_BUS_TIMEOUT_NS : 0,
	    .route = route, .posting = true };
	seq_loops_program_t program;
	cm2_machine_params_t params;
	cm2_config_t config;
	fe_funnel_t *funnel;
	cm2_machine_t *m;
	cm2_error_t error;
	fe_reply_t reply;
	int fd;

	machine_drive_config(&config);
	config.io = *io;
	machine_drive_params(&params, cm2_fastpath_set_default(),
	    MICROCYCLES);
	bzero(&program, sizeof(program));
	SEQ_LOOPS_PUT(&program, 0, 0, SEQ_LOOPS_LOAD(1, 7));
	SEQ_LOOPS_PUT(&program, 0, 1, SEQ_LOOPS_JUMP(1));
	if (machine_create_unbegun(&config, &params, &m, &funnel,
	    &error) != CM2_OK ||
	    fe_begin(funnel, &stream, &reply, &error) != CM2_OK ||
	    machine_drive_bring_up(machine_drive_funnel_write, funnel,
	    &program, &error) != CM2_OK)
		fail(error.message);
	for (int i = 0; i < SEED_YIELDS; i++)
		if (fe_yield(funnel, next_yield(funnel, stream.quantum_ns),
		    false, false, &reply) != CM2_OK)
			fail("the seed's run ended");
	clear_check_span(m, config.memory_bits);
	fd = temp_file();
	if (machine_snapshot_write(m, route, fd, NULL, &error) != CM2_OK)
		fail(error.message);
	cm2_machine_destroy(m);
	seed->route = route;
	read_all(fd, &seed->bytes, &seed->length);
	(void)close(fd);
	find_regions(seed);
	check_crossings(seed);
	/* The I/O system's form is the array's last, after its length. */
	seed->io_bytes = ARRAY_SNAP_PART_LENGTH_BYTES +
	    io_state_max_bytes(io) + (io->framebuffer ?
	    fb_board_max_bytes(io) : 0);
	if (seed->io_bytes > seed->array_payload)
		fail("the array's payload is shorter than the I/O form");
	for (size_t i = 0; i < ARRAY_SNAP_PART_LENGTH_BYTES; i++) {
		size_t at = array_payload_at(seed, seed->array_payload -
		    seed->io_bytes + i);
		uint32_t expected = (uint32_t)(seed->io_bytes -
		    ARRAY_SNAP_PART_LENGTH_BYTES);

		if (seed->bytes[at] != (uint8_t)(expected >> (8 * i)))
			fail("the I/O form's length is not where the seed "
			    "should hold it");
	}
}

/*
 * The seed offset an edit's region and offset field address: the offset
 * modulo the region's length, which for the block lengths and their
 * windows picks one of them and a byte in it.
 */
static size_t
edit_offset(const seed_t *seed, unsigned int region, uint32_t offset)
{
	size_t pick;

	switch (region) {
	case REGION_SEED:
		return (offset % seed->length);
	case REGION_LENGTHS:
		pick = (offset / SNAP_LENGTH_BYTES) % seed->lengths;
		return (seed->length_at[pick] + offset % SNAP_LENGTH_BYTES);
	case REGION_WINDOWS:
		pick = (offset / WINDOW_BYTES) % seed->lengths;
		return (seed->length_at[pick] - BOUNDARY_REACH +
		    offset % WINDOW_BYTES);
	case REGION_IO:
		return (array_payload_at(seed, seed->array_payload -
		    seed->io_bytes + offset % seed->io_bytes));
	default:
		return (seed->region_at[region] + offset %
		    seed->region_length[region]);
	}
}

/*
 * Apply one edit to the snapshot of *length bytes in *bytes, which has
 * room for one byte more. An edit past the end does nothing.
 */
static void
apply(const seed_t *seed, const uint8_t edit[EDIT_BYTES], uint8_t *bytes,
    size_t *length)
{
	size_t at = edit_offset(seed, edit[1] % REGIONS,
	    read_le(edit + 2, 4));

	if (at >= *length)
		return;
	switch (edit[0] % 4) {
	case EDIT_WRITE:
		bytes[at] = edit[6];
		break;
	case EDIT_XOR:
		bytes[at] ^= edit[6];
		break;
	case EDIT_CUT:
		*length = at;
		break;
	default:
		memmove(bytes + at + 1, bytes + at, *length - at);
		bytes[at] = edit[6];
		(*length)++;
		break;
	}
}

/*
 * Begin a restored machine's stream and run it one yield. With
 * save_again, the machine, restored from an unedited seed, must first
 * save to the snapshot digest it came from. The yield may end a fuzzed
 * stream at once, which is a modeled end, not a failure.
 */
static void
run_restored(cm2_machine_t *m, fe_route_t route,
    const cm2_sha256_digest_t *digest, bool save_again)
{
	fe_funnel_t *funnel = machine_funnel(m);
	cm2_sha256_digest_t again, restored;
	fe_stream_t stream;
	cm2_error_t error;
	fe_reply_t reply;
	int fd;

	if (!fe_restored_stream(funnel, &stream, &restored))
		fail("a restored funnel holds no restored stream");
	if (bcmp(&restored, digest, sizeof(restored)) != 0)
		fail("the funnel holds another digest than the restore gave");
	if (fe_begin_restored(funnel, &error) != CM2_OK)
		fail(error.message);
	if (save_again) {
		fd = temp_file();
		if (machine_snapshot_write(m, route, fd, &again,
		    &error) != CM2_OK)
			fail(error.message);
		(void)close(fd);
		if (bcmp(&again, digest, sizeof(again)) != 0)
			fail("a restored seed saves to another snapshot");
	}
	(void)fe_yield(funnel, next_yield(funnel, stream.quantum_ns), false,
	    false, &reply);
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	uint8_t flags = size >= HEADER_BYTES ? data[0] : 0;
	cm2_machine_restore_params_t params;
	cm2_machine_params_t built;
	cm2_sha256_digest_t digest;
	uint8_t *bytes, edit[EDIT_BYTES];
	const seed_t *seed;
	cm2_machine_t *m;
	cm2_status_t status;
	cm2_error_t error;
	fe_route_t route;
	size_t length;
	bool unedited;
	int fd;

	if (!seeds_made) {
		static const cm2_io_config_t io_none = { false, 0, 0 };
		static const cm2_io_config_t board = { true, 1, 1 };

		make_seed(&seeds[SEED_NATIVE], FE_ROUTE_NATIVE_API, &io_none);
		make_seed(&seeds[SEED_FULL_SYSTEM], FE_ROUTE_FULL_SYSTEM,
		    &io_none);
		make_seed(&seeds[SEED_BOARD], FE_ROUTE_NATIVE_API, &board);
		seeds_made = true;
	}
	if ((flags & BOARD_SEED) != 0)
		seed = &seeds[SEED_BOARD];
	else if ((flags & FULL_SYSTEM_SEED) != 0)
		seed = &seeds[SEED_FULL_SYSTEM];
	else
		seed = &seeds[SEED_NATIVE];
	route = seed->route;
	if ((flags & OTHER_ROUTE) != 0)
		route = route == FE_ROUTE_NATIVE_API ? FE_ROUTE_FULL_SYSTEM :
		    FE_ROUTE_NATIVE_API;

	/* Each insertion lengthens the file by one byte. */
	bytes = malloc(seed->length + EDITS_MAX);
	if (bytes == NULL)
		fail("no memory for an input");
	bcopy(seed->bytes, bytes, seed->length);
	length = seed->length;
	for (size_t i = 0, at = HEADER_BYTES; i < EDITS_MAX && at < size;
	    i++, at += EDIT_BYTES) {
		bzero(edit, sizeof(edit));
		bcopy(data + at, edit, size - at < EDIT_BYTES ? size - at :
		    EDIT_BYTES);
		apply(seed, edit, bytes, &length);
	}
	unedited = route == seed->route && length == seed->length &&
	    bcmp(bytes, seed->bytes, length) == 0;
	fd = file_of(bytes, length);
	free(bytes);

	machine_drive_params(&built, cm2_fastpath_set_default(), MICROCYCLES);
	bzero(&params, sizeof(params));
	params.limits = built.limits;
	params.fastpaths = built.fastpaths;
	m = NULL;
	status = machine_snapshot_read(fd, route, NULL, &params, &m, &digest,
	    &error);
	(void)close(fd);
	if (status != CM2_OK) {
		if (m != NULL || error.message[0] == '\0')
			fail("a refusal left a machine or no diagnostic");
		if (unedited)
			fail(error.message);
		return (0);
	}
	run_restored(m, route, &digest, unedited);
	cm2_machine_destroy(m);
	return (0);
}

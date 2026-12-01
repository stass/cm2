/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Fuzz target for the router's saved form (src/net/router.schema;
 * design-router.md 5.3, 11.6): arbitrary bytes restored into the routers
 * of a machine the input describes.
 *
 * An input is three bytes naming the destination machine, then the
 * bytes router_state_restore() is given as a saved form:
 * - byte 0: the chip kind, modulo the kinds' count;
 * - bytes 1-2: the chip count less one, little-endian, of which bits
 *   11:0 count (1 to 4096 chips).
 * The destination holds the power-up state of that machine. The
 * properties:
 * - a refused form fails with CM2_ERR_INVALID or CM2_ERR_MISMATCH and a
 *   diagnostic, and leaves every byte of the destination as it was, as
 *   does a restore that cannot allocate its copy (CM2_ERR_NOMEM, which
 *   allocator_may_return_null makes possible);
 * - an accepted form passes router_state_check() and is canonical:
 *   router_state_encode() of the restored state gives back exactly its
 *   bytes.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/cdefs.h>
#include <cm2/config.h>
#include <cm2/error.h>

#include "core/schema.h"
#include "net/router_state_gen.h"
#include "fuzz.h"

#define HEADER_BYTES	3
#define KIND_COUNT	((uint32_t)CM2_CHIP_STUD + 1)

/* A sink that compares what is written with the input's saved form. */
typedef struct comparing_sink {
	const uint8_t	*expected;
	size_t		 length;
	size_t		 offset;
	bool		 differs;
} comparing_sink_t;

/* The destination and its copy are large, so they are not on a stack. */
static router_state_t	destination;
static router_state_t	before;

static void	compare_bytes(void *self, const uint8_t *bytes,
		    size_t length);
static void	fail_input(const char *what) CM2_NORETURN;

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	router_context_t rcontext;
	comparing_sink_t compared;
	cm2_schema_writer_t writer = { compare_bytes, &compared };
	const uint8_t *form;
	size_t length;
	cm2_error_t error;
	cm2_status_t status;

	if (size < HEADER_BYTES)
		return (0);
	rcontext.kind = (cm2_chip_kind_t)(data[0] % KIND_COUNT);
	rcontext.chips = 1 + (((uint32_t)data[1] |
	    (uint32_t)data[2] << 8) & (CM2_ARRAY_PHYSICAL_CHIPS - 1));
	form = data + HEADER_BYTES;
	length = size - HEADER_BYTES;

	router_state_reset(&destination, &rcontext,
	    ROUTER_STATE_RESET_POWER_UP);
	destination.kind = rcontext.kind;
	destination.chips = rcontext.chips;
	before = destination;
	cm2_error_clear(&error);
	status = router_state_restore(&destination, &rcontext, form, length,
	    &error);
	if (status != CM2_OK) {
		if ((status != CM2_ERR_INVALID && status != CM2_ERR_MISMATCH &&
		    status != CM2_ERR_NOMEM) || error.message[0] == '\0')
			fail_input("a refusal without status or diagnostic");
		if (memcmp(&destination, &before, sizeof(destination)) != 0)
			fail_input("a refused form changed the destination");
		return (0);
	}

	if (router_state_check(&destination, &rcontext, &error) != CM2_OK)
		fail_input(error.message);
	compared.expected = form;
	compared.length = length;
	compared.offset = 0;
	compared.differs = false;
	router_state_encode(&destination, &rcontext, &writer);
	if (compared.differs || compared.offset != length)
		fail_input("an accepted form is not canonical");
	return (0);
}

static void
compare_bytes(void *self, const uint8_t *bytes, size_t length)
{
	comparing_sink_t *compared = self;

	if (length > compared->length - compared->offset ||
	    bcmp(compared->expected + compared->offset, bytes, length) != 0) {
		compared->differs = true;
		return;
	}
	compared->offset += length;
}

static void
fail_input(const char *what)
{
	fprintf(stderr, "fuzz_router_restore: %s\n", what);
	abort();
}

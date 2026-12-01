/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Inspection of a machine for test cases (see machine_inspect.h).
 */

#include <stdbool.h>
#include <stdint.h>

#include <cm2/error.h>
#include <cm2/machine.h>

#include "core/machine_impl.h"
#include "seq/seq.h"
#include "seq/seq_units.h"
#include "support/machine_inspect.h"
#include "harness.h"

uint64_t
machine_inspect_register(test_context_t *context, const cm2_machine_t *m,
    uint32_t core, const char *name, uint32_t index)
{
	cm2_status_t status;
	cm2_error_t error;
	uint64_t value;

	status = cm2_machine_seq_read(m, core, name, index, &value, &error);
	if (!TEST_REQUIRE(context, status == CM2_OK, "core %u, %s %u does "
	    "not read: %s", core, name, index, error.message))
		return (UINT64_MAX);
	return (value);
}

uint64_t
machine_inspect_output_word(test_context_t *context, const cm2_machine_t *m,
    uint32_t core, uint32_t offset)
{
	const seq_t *seq = machine_seq(m);
	seq_memories_view_t memories;
	seq_ofifo_word_t word;

	if (!TEST_REQUIRE(context, core < seq_core_count(seq), "the machine "
	    "has no core %u", core))
		return (UINT64_MAX);
	seq_memories_view(seq, core, &memories);
	if (!TEST_REQUIRE(context, seq_ofifo_peek(memories.ofifo, offset,
	    &word), "core %u's output FIFO holds no word %u", core, offset))
		return (UINT64_MAX);
	return (word.data);
}

void
machine_inspect_output_words(test_context_t *context, const cm2_machine_t *m,
    uint32_t count, uint32_t (*expected)(uint32_t index), const char *when)
{
	cm2_machine_route_t route;

	cm2_machine_route(m, &route);
	for (uint32_t x = 0; x < route.sequencers; x++) {
		uint64_t held = machine_inspect_register(context, m, x,
		    "ofifo-count", 0);

		TEST_CHECK(context, held == count, "%s: sequencer %u holds "
		    "%llu output words, expected %u", when, x,
		    (unsigned long long)held, count);
		for (uint32_t i = 0; i < count; i++) {
			uint64_t word = machine_inspect_output_word(context, m,
			    x, i);

			TEST_CHECK(context, word == expected(i), "%s: "
			    "sequencer %u's output word %u is 0x%llx, "
			    "expected 0x%08x", when, x, i,
			    (unsigned long long)word, expected(i));
		}
	}
}

void
machine_inspect_same_digest(test_context_t *context, cm2_machine_t *original,
    cm2_machine_t *copy, const char *what)
{
	uint64_t original_digest, copy_digest;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, machine_state_digest(original,
	    false, &original_digest, &error), CM2_OK, &error))
		return;
	if (!TEST_REQUIRE_STATUS(context, machine_state_digest(copy, false,
	    &copy_digest, &error), CM2_OK, &error))
		return;
	TEST_CHECK(context, copy_digest == original_digest, "the %s "
	    "machine's state digest %016llx, the original's %016llx", what,
	    (unsigned long long)copy_digest,
	    (unsigned long long)original_digest);
}

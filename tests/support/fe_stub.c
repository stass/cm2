/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The stand-in machine of support/fe_stub.h. Every operation follows the
 * port's contract (frontend/port.h): advancing is idempotent for past
 * times, a stalled cycle that outlives the bus timer ends in FE_TIMEOUT
 * exactly at the deadline and changes nothing, and posted writes are
 * accepted only when the script says so.
 */

#include <stdbool.h>
#include <stdint.h>
#include <strings.h>

#include <cm2/error.h>

#include "frontend/frontend.h"
#include "frontend/port.h"
#include "support/fe_stub.h"

/* The FEBI's input FIFO window, in every unit's block. */
#define FIFO_WINDOW_FIRST	0x4000u
#define FIFO_WINDOW_BYTES	0x400u

/* Offsets of the registers the disconnected image does not read as 0. */
#define CSR_WINDOW		0x0000u
#define HSTAT_WINDOW		0x0c00u
#define WINDOW_MASK		0xfc00u
#define DISCONNECTED_CSR	0xf0200000u
#define DISCONNECTED_HSTAT	0x00000034u

static bool	stub_acknowledge(void *machine, uint8_t level,
		    uint64_t stamp_ns, fe_iack_result_t *result,
		    fe_stop_t *stop);
static bool	stub_advance(void *machine, uint64_t time_ns, fe_stop_t *stop);
static bool	stub_bus_reset(void *machine, uint64_t stamp_ns,
		    fe_stop_t *stop);
static bool	stub_charge_trace(void *machine, uint64_t bytes);
static bool	stub_credit(void *machine, uint32_t *credit, fe_stop_t *stop);
static bool	stub_cycle(void *machine, const fe_cycle_t *cycle,
		    fe_cycle_result_t *result, fe_stop_t *stop);
static bool	stub_irq_levels(void *machine, uint64_t stamp_ns,
		    uint8_t *levels, fe_stop_t *stop);
static bool	stub_post(void *machine, const fe_cycle_t *cycle,
		    bool *accepted, fe_stop_t *stop);
static void	stub_record_image_selection(void *machine);
static void	begin_operation(fe_stub_t *stub);
static bool	in_window(uint32_t offset, uint32_t window);
static uint32_t	read_lanes(const fe_stub_t *stub, const fe_cycle_t *cycle);
static uint8_t	requested_levels(const fe_stub_t *stub);
static void	write_lanes(fe_stub_t *stub, const fe_cycle_t *cycle);

static const fe_port_ops_t stub_ops = {
	.advance = stub_advance,
	.cycle = stub_cycle,
	.acknowledge = stub_acknowledge,
	.bus_reset = stub_bus_reset,
	.post = stub_post,
	.irq_levels = stub_irq_levels,
	.credit = stub_credit,
	.charge_trace = stub_charge_trace,
	.record_image_selection = stub_record_image_selection,
};

void
fe_stub_default_params(fe_stub_params_t *params, uint8_t units)
{
	bzero(params, sizeof(*params));
	params->stop_at_ns = UINT64_MAX;
	params->irq_at_ns = UINT64_MAX;
	params->irq_stop_at_ns = UINT64_MAX;
	params->credit_fails_at_ns = UINT64_MAX;
	params->trace_allowance = UINT64_MAX;
	params->stall_window = FE_STUB_NONE;
	params->berr_window = FE_STUB_NONE;
	params->units = units;
}

void
fe_stub_init(fe_stub_t *stub, const fe_stub_params_t *params)
{
	bzero(stub, sizeof(*stub));
	stub->params = *params;
}

void
fe_stub_port(fe_stub_t *stub, fe_port_t *port)
{
	bzero(port, sizeof(*port));
	port->ops = &stub_ops;
	port->machine = stub;
	port->units = stub->params.units;
	port->reach_ns = stub->params.reach_ns;
	port->posting.first = FIFO_WINDOW_FIRST;
	port->posting.size = FIFO_WINDOW_BYTES;
	port->disconnected.default_value = 0;
	port->disconnected.entries[0] = (fe_image_entry_t){
	    .mask = WINDOW_MASK, .match = CSR_WINDOW,
	    .value = DISCONNECTED_CSR };
	port->disconnected.entries[1] = (fe_image_entry_t){
	    .mask = WINDOW_MASK, .match = HSTAT_WINDOW,
	    .value = DISCONNECTED_HSTAT };
	port->disconnected.count = 2;
}

static bool
stub_advance(void *machine, uint64_t time_ns, fe_stop_t *stop)
{
	fe_stub_t *stub = machine;

	if (time_ns >= stub->params.stop_at_ns) {
		if (stub->time_ns < stub->params.stop_at_ns)
			stub->time_ns = stub->params.stop_at_ns;
		cm2_error_clear(&stop->error);
		cm2_error_set(&stop->error, CM2_ERR_UNSUPPORTED,
		    "stub machine: scripted stop at %llu ns",
		    (unsigned long long)stub->params.stop_at_ns);
		stop->code = FE_STUB_STOP_CODE;
		return (false);
	}
	if (time_ns > stub->time_ns)
		stub->time_ns = time_ns;
	return (true);
}

/*
 * A cycle in the bus-error window fails at once; one in the stall window
 * ends stall_ns after its stamp, or in a timeout at the deadline, with no
 * effect, if that is later. Every other cycle completes at its stamp.
 */
static bool
stub_cycle(void *machine, const fe_cycle_t *cycle, fe_cycle_result_t *result,
    fe_stop_t *stop CM2_UNUSED)
{
	fe_stub_t *stub = machine;
	uint64_t completion_ns;

	begin_operation(stub);
	bzero(result, sizeof(*result));

	if (in_window(cycle->offset, stub->params.berr_window)) {
		result->completion_ns = cycle->stamp_ns;
		result->status = FE_BERR;
		return (true);
	}

	completion_ns = cycle->stamp_ns;
	if (in_window(cycle->offset, stub->params.stall_window)) {
		completion_ns = cycle->stamp_ns > UINT64_MAX -
		    stub->params.stall_ns ? UINT64_MAX :
		    cycle->stamp_ns + stub->params.stall_ns;
	}
	if (cycle->has_deadline && completion_ns > cycle->deadline_ns) {
		result->completion_ns = cycle->deadline_ns;
		result->status = FE_TIMEOUT;
		return (true);
	}

	result->completion_ns = completion_ns;
	result->status = FE_OK;
	if (cycle->write)
		write_lanes(stub, cycle);
	else
		result->data = read_lanes(stub, cycle);
	return (true);
}

static bool
stub_acknowledge(void *machine, uint8_t level,
    uint64_t stamp_ns CM2_UNUSED, fe_iack_result_t *result,
    fe_stop_t *stop CM2_UNUSED)
{
	fe_stub_t *stub = machine;
	uint8_t level_bit = (uint8_t)(1u << (level - 1));

	begin_operation(stub);
	result->claimed = (requested_levels(stub) & level_bit) != 0;
	result->vector = result->claimed ? stub->params.vector : 0;
	return (true);
}

static bool
stub_bus_reset(void *machine, uint64_t stamp_ns CM2_UNUSED,
    fe_stop_t *stop CM2_UNUSED)
{
	fe_stub_t *stub = machine;

	begin_operation(stub);
	bzero(stub->words, sizeof(stub->words));
	stub->resets++;
	return (true);
}

static bool
stub_post(void *machine, const fe_cycle_t *cycle, bool *accepted,
    fe_stop_t *stop CM2_UNUSED)
{
	fe_stub_t *stub = machine;

	begin_operation(stub);
	*accepted = stub->params.accept_posts;
	if (*accepted)
		write_lanes(stub, cycle);
	return (true);
}

static bool
stub_irq_levels(void *machine, uint64_t stamp_ns, uint8_t *levels,
    fe_stop_t *stop)
{
	fe_stub_t *stub = machine;

	stub->levels_stamp_ns = stamp_ns;
	if (stamp_ns >= stub->params.irq_stop_at_ns) {
		cm2_error_clear(&stop->error);
		cm2_error_set(&stop->error, CM2_ERR_UNSUPPORTED,
		    "stub machine: scripted stop collecting the interrupt "
		    "levels of the reply at %llu ns",
		    (unsigned long long)stamp_ns);
		stop->code = FE_STUB_STOP_CODE;
		return (false);
	}
	*levels = requested_levels(stub);
	return (true);
}

/* The levels the units request at the machine's current time. */
static uint8_t
requested_levels(const fe_stub_t *stub)
{
	if (stub->time_ns < stub->params.irq_at_ns)
		return (0);
	return (stub->params.irq_levels);
}

/*
 * The scripted credit, or from credit_fails_at_ns on the machine's
 * internal error, as when a FEBI's sequencer gives a push an outcome it
 * cannot have.
 */
static bool
stub_credit(void *machine, uint32_t *credit, fe_stop_t *stop)
{
	const fe_stub_t *stub = machine;

	if (stub->time_ns >= stub->params.credit_fails_at_ns) {
		cm2_error_clear(&stop->error);
		cm2_error_set(&stop->error, CM2_ERR_INTERNAL,
		    "stub machine: scripted failure computing the credit at "
		    "%llu ns", (unsigned long long)stub->time_ns);
		stop->code = FE_STUB_CREDIT_FAILURE_CODE;
		return (false);
	}
	*credit = stub->params.credit;
	return (true);
}

static bool
stub_charge_trace(void *machine, uint64_t bytes)
{
	fe_stub_t *stub = machine;

	if (bytes > stub->params.trace_allowance - stub->trace_used)
		return (false);
	stub->trace_used += bytes;
	return (true);
}

static void
stub_record_image_selection(void *machine)
{
	fe_stub_t *stub = machine;

	stub->image_selections++;
	if (stub->params.on_image_selection != NULL)
		stub->params.on_image_selection(stub->params.hook_context);
}

static void
begin_operation(fe_stub_t *stub)
{
	if (stub->params.on_operation != NULL)
		stub->params.on_operation(stub->params.hook_context,
		    stub->operations);
	stub->operations++;
}

static bool
in_window(uint32_t offset, uint32_t window)
{
	return (window != FE_STUB_NONE && (offset & WINDOW_MASK) == window);
}

/*
 * The byte lanes of a narrow access, big-endian within the 32-bit word:
 * the byte at offset 0 of a word is its most significant.
 */
static uint32_t
read_lanes(const fe_stub_t *stub, const fe_cycle_t *cycle)
{
	uint32_t word, shift, mask;

	word = stub->words[cycle->unit][cycle->offset >> 10];
	shift = 8 * (4 - (cycle->offset & 3) - cycle->width);
	mask = cycle->width == 4 ? UINT32_MAX :
	    ((uint32_t)1 << (8 * cycle->width)) - 1;
	return ((word >> shift) & mask);
}

static void
write_lanes(fe_stub_t *stub, const fe_cycle_t *cycle)
{
	uint32_t *word, shift, mask;

	word = &stub->words[cycle->unit][cycle->offset >> 10];
	shift = 8 * (4 - (cycle->offset & 3) - cycle->width);
	mask = cycle->width == 4 ? UINT32_MAX :
	    ((uint32_t)1 << (8 * cycle->width)) - 1;
	*word = (*word & ~(mask << shift)) | ((cycle->data & mask) << shift);
	if (cycle->offset >= FIFO_WINDOW_FIRST &&
	    cycle->offset - FIFO_WINDOW_FIRST < FIFO_WINDOW_BYTES)
		stub->fifo_writes++;
}
